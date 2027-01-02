# SPDX-License-Identifier: GPL-2.0-only
"""Stream the Vermeer fastboot or full OTA ZIP into an isolated build input directory."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import BadZipFile, ZipFile

from camera_compat import (OFFLINEPOSTPROC_LIB, QNN_LIB, STREAM_CONFIG,
                           fix_hdr_cleanup, fix_offlinepostproc_supernight,
                           read_offlinepostproc, read_qnn, read_stream_config,
                           use_sat_yuv_hdr)
from hdr_recording import CHI_SELECTOR_LIB, patch_chi_selector_hdr, read_chi_selector
from ota_payload import extract_payload
from overlay import (CITSENSOR_IMPL_LIB, CITSENSOR_IMPL_ODM_PATH, MIUI_EXT_RC,
                     PERFSERVICE_RC, fix_citsensor_impl, fix_miui_ext_rc,
                     fix_perfservice_rc)
from pack_vendor_boot import unpack
from prepare_init_boot import read_init_boot

BOOT = ('init_boot.img', 'vendor_boot.img')
SUPER = 'super.img.zst'
CHUNK = 4 << 20


def checked(data, offset):
    """LP geometry and header checksums cover the structure with a zeroed digest."""
    digest = data[offset:offset + 32]
    if hashlib.sha256(data[:offset] + bytes(32) + data[offset + 32:]).digest() != digest:
        raise ValueError('Invalid LP metadata checksum')


def vendor_extents(stream):
    # Android liblp metadata_format.h: reserved block, two geometry blocks,
    # then primary slot zero. Only raw, single-device super is supported.
    prefix = stream.read(12288)
    if len(prefix) != 12288 or prefix[4096:4100] != b'gDla':
        raise ValueError('Expected raw super with LP geometry (not Android sparse)')
    geometry = prefix[4096:4148]
    checked(geometry, 8)
    size, slots = struct.unpack_from('<II', geometry, 40)
    if not 128 <= size <= 16 << 20 or not 1 <= slots <= 32:
        raise ValueError('Invalid LP metadata dimensions')
    metadata = stream.read(size)
    magic, major, minor, header, length = struct.unpack_from('<4sHHI32xI', metadata)
    if (magic != b'0PLA' or major != 10 or minor > 2 or header not in (128, 256)
            or header + length > len(metadata)):
        raise ValueError('Unsupported LP metadata header')
    checked(metadata[:header], 12)
    tables = metadata[header:header + length]
    if hashlib.sha256(tables).digest() != metadata[48:80]:
        raise ValueError('Invalid LP table checksum')

    def table(index, width):
        off, count, stride = struct.unpack_from('<III', metadata, 80 + 12 * index)
        if stride != width or off + count * stride > len(tables):
            raise ValueError('Invalid LP table descriptor')
        return tables[off:off + count * stride]

    partitions = struct.iter_unpack('<36sIIII', table(0, 52))
    extents = table(1, 24)
    device = table(3, 64)
    if len(device) != 64:
        raise ValueError('Expected single-device super')
    first_sector, capacity = struct.unpack_from('<Q8xQ', device)
    matches = [(start, count) for name, _, start, count, _ in partitions
               if name.rstrip(b'\0') in (b'vendor_a', b'vendor') and count]
    if len(matches) != 1:
        raise ValueError('Expected one populated vendor_a or vendor partition')
    start, count = matches[0]
    if (start + count) * 24 > len(extents):
        raise ValueError('Invalid vendor extent range')
    result = []
    logical = 0
    for sectors, kind, sector, source in struct.iter_unpack(
            '<QIQI', extents[start * 24:(start + count) * 24]):
        if (kind or source or not sectors or sector < first_sector
                or (sector + sectors) * 512 > capacity or capacity > 64 << 30):
            raise ValueError('Invalid or unsupported vendor extent')
        result.append((sector * 512, sectors * 512, logical))
        logical += sectors * 512
    return sorted(result)


def transfer(stream, length, output=None):
    while length:
        data = stream.read(min(length, CHUNK))
        if not data:
            raise ValueError('Truncated super image')
        if output is not None:
            output.write(data)
        length -= len(data)


def extract_vendor(source, dest):
    try:
        from compression import zstd
    except ImportError:
        raise ValueError('ROM_ZIP needs Python 3.14+ with compression.zstd') from None
    with zstd.open(source, 'rb') as stream, dest.open('w+b') as output:
        for offset, length, logical in vendor_extents(stream):
            if offset < stream.tell():
                raise ValueError('Overlapping vendor extents')
            transfer(stream, offset - stream.tell())
            output.seek(logical)
            transfer(stream, length, output)
        output.seek(1024)
        if output.read(4) != b'\xe2\xe1\xf5\xe0':
            raise ValueError('Expected raw EROFS vendor image')
    # Complete the ZIP member CRC check without inflating unrelated partitions.
    while source.read(CHUNK):
        pass


def hashes(directory, ota):
    result = {}
    names = (*BOOT, 'vendor.img')
    if ota:
        names += ('system-init.rc',)
    for name in names:
        with (directory / name).open('rb') as image:
            result[name] = hashlib.file_digest(image, 'sha256').hexdigest()
    return result


def cache_hdr_input(rom, dest):
    metadata = rom.read('META-INF/com/android/metadata').splitlines()
    if b'post-build-incremental=OS4.0.2.0.XNKCNXM' not in metadata:
        return
    target = dest / QNN_LIB
    streams = dest / STREAM_CONFIG
    offline = dest / OFFLINEPOSTPROC_LIB
    selector = dest / CHI_SELECTOR_LIB
    citsensor = dest / CITSENSOR_IMPL_LIB
    if target.is_file():
        fix_hdr_cleanup(target.read_bytes())
    if streams.is_file():
        use_sat_yuv_hdr(streams.read_bytes())
    if offline.is_file():
        fix_offlinepostproc_supernight(offline.read_bytes())
    if selector.is_file():
        patch_chi_selector_hdr(selector.read_bytes())
    if citsensor.is_file():
        fix_citsensor_impl(citsensor.read_bytes())
    if (target.is_file() and streams.is_file() and offline.is_file() and
            selector.is_file() and citsensor.is_file()):
        return
    # Also populate pre-existing OTA caches without changing their manifest.
    with TemporaryDirectory(dir=dest.parent, prefix='.odm-') as tmp:
        stage = Path(tmp)
        with rom.open('payload.bin') as source:
            extract_payload(source, stage, ('odm.img',))
        library = read_qnn(stage / 'odm.img')
        fix_hdr_cleanup(library)
        config = read_stream_config(stage / 'odm.img')
        use_sat_yuv_hdr(config)
        plugin = read_offlinepostproc(stage / 'odm.img')
        fix_offlinepostproc_supernight(plugin)
        chi = read_chi_selector(stage / 'odm.img')
        patch_chi_selector_hdr(chi)
        cit = subprocess.check_output(
            ['dump.erofs', '--cat', '--path=' + CITSENSOR_IMPL_ODM_PATH, stage / 'odm.img'])
        fix_citsensor_impl(cit)
        for path, data in ((target, library), (streams, config), (offline, plugin),
                           (selector, chi), (citsensor, cit)):
            if not path.exists():
                temp = stage / path.name
                temp.write_bytes(data)
                temp.replace(path)


def cache_system_ext_rc(rom, dest):
    metadata = rom.read('META-INF/com/android/metadata').splitlines()
    if b'post-build-incremental=OS4.0.2.0.XNKCNXM' not in metadata:
        return
    items = (
        (MIUI_EXT_RC, '/etc/init/' + MIUI_EXT_RC, fix_miui_ext_rc),
        (PERFSERVICE_RC, '/etc/init/' + PERFSERVICE_RC, fix_perfservice_rc),
    )
    for name, _, fixer in items:
        path = dest / name
        if path.is_file():
            fixer(path.read_bytes())
    if all((dest / name).is_file() for name, _, _ in items):
        return
    with TemporaryDirectory(dir=dest.parent, prefix='.system_ext-') as tmp:
        stage = Path(tmp)
        with rom.open('payload.bin') as source:
            extract_payload(source, stage, ('system_ext.img',))
        image = stage / 'system_ext.img'
        for name, entry, fixer in items:
            path = dest / name
            if path.exists():
                continue
            data = subprocess.check_output(['dump.erofs', '--cat', '--path=' + entry, image])
            fixer(data)
            temp = stage / name
            temp.write_bytes(data)
            temp.replace(path)


def extract(archive, dest):
    with ZipFile(archive) as rom:
        members = {}
        ota = 'payload.bin' in rom.namelist()
        names = (('payload.bin', 'META-INF/com/android/metadata') if ota else
                 ('images/init_boot.img', 'images/vendor_boot.img', SUPER))
        for name in names:
            if rom.namelist().count(name) != 1:
                raise ValueError(f'Expected exactly one {name}')
            info = rom.getinfo(name)
            members[name] = [info.file_size, info.CRC]
        if dest.exists():
            manifest = dest / 'manifest.json'
            if not manifest.is_file() or json.loads(manifest.read_text()) != {
                    'members': members, 'sha256': hashes(dest, ota)}:
                raise ValueError(f'Inputs differ in {dest}. Use a separate OUT_DIR')
            if ota:
                cache_hdr_input(rom, dest)
                cache_system_ext_rc(rom, dest)
            print(f'Verified cached ROM inputs in {dest}')
            return
        dest.parent.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=dest.parent, prefix='.rom-') as tmp:
            stage = Path(tmp) / 'inputs'
            stage.mkdir()
            if ota:
                metadata = rom.read('META-INF/com/android/metadata').splitlines()
                if b'pre-device=vermeer' not in metadata:
                    raise ValueError('Expected Vermeer OTA')
                with rom.open('payload.bin') as source:
                    extract_payload(source, stage, (*BOOT, 'system.img', 'vendor.img'))
                system = stage / 'system.img'
                init = subprocess.check_output([
                    'dump.erofs', '--cat', '--path=/system/etc/init/hw/init.rc', system])
                if init.count(b'    wait_for_prop keystore.module_hash.sent true\n') != 1:
                    raise ValueError('Unsupported system init.rc')
                (stage / 'system-init.rc').write_bytes(init)
                system.unlink()
                cache_hdr_input(rom, stage)
                cache_system_ext_rc(rom, stage)
                with (stage / 'vendor.img').open('rb') as image:
                    image.seek(1024)
                    if image.read(4) != b'\xe2\xe1\xf5\xe0':
                        raise ValueError('Expected raw EROFS vendor image')
            else:
                for name in BOOT:
                    member = 'images/' + name
                    if members[member][0] > 128 << 20:
                        raise ValueError(f'Oversized {member}')
                    (stage / name).write_bytes(rom.read(member))
                with rom.open(SUPER) as source:
                    extract_vendor(source, stage / 'vendor.img')
            read_init_boot(stage / 'init_boot.img')
            unpack((stage / 'vendor_boot.img').read_bytes())
            digests = hashes(stage, ota)
            (stage / 'manifest.json').write_text(json.dumps(
                {'members': members, 'sha256': digests}, indent=2) + '\n')
            stage.rename(dest)
            for name, digest in digests.items():
                print(digest, dest / name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('dest', type=Path)
    args = parser.parse_args()
    try:
        extract(args.archive, args.dest)
    except (ValueError, OSError, EOFError, struct.error, BadZipFile, subprocess.CalledProcessError) as error:
        parser.error(str(error))
