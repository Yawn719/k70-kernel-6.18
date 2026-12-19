#!/usr/bin/env python3
"""Make Vermeer's generic init_boot ramdisk without replacing Android init."""

import argparse
from dataclasses import dataclass, replace
import gzip
import hashlib
import re
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile


PAGE_SIZE = 4096
LZ4_LEGACY = b'\x02\x21\x4c\x18'
LZ4_FRAME = b'\x04\x22\x4d\x18'
FIRST_STAGE = (
    b'first_stage_ramdisk',
    b'first_stage_ramdisk/fstab.qcom',
    b'first_stage_ramdisk/fstab.vermeer',
)
VENDOR_MODULE_LISTS = (
    b'lib/modules/modules.dep',
    b'lib/modules/modules.load',
    b'lib/modules/modules.load.recovery',
    b'lib/modules/modules.load.charger',
)


def align(value, boundary):
    return (value + boundary - 1) // boundary * boundary


def decompress(data):
    if data.startswith(b'\x1f\x8b'):
        return gzip.decompress(data)
    if data[:4] in (LZ4_LEGACY, LZ4_FRAME):
        return subprocess.run(['lz4', '-dqc'], input=data, check=True, stdout=subprocess.PIPE).stdout
    if data[:6] in (b'070701', b'070702'):
        return data
    raise ValueError('Expected gzip, LZ4 or newc ramdisk')


@dataclass(frozen=True)
class Entry:
    name: bytes
    fields: tuple
    body: bytes

    @property
    def key(self):
        return self.name.removeprefix(b'./')

    def append_to(self, output):
        fields = (*self.fields[:6], len(self.body), *self.fields[7:11], len(self.name) + 1, 0)
        output.extend(b'070701' + b''.join(f'{field:08x}'.encode() for field in fields))
        output.extend(self.name + b'\0')
        output.extend(bytes(-len(output) % 4))
        output.extend(self.body)
        output.extend(bytes(-len(output) % 4))


def archive_entry(name, content, mode, inode):
    links = 2 if stat.S_ISDIR(mode) else 1
    fields = (inode, mode, 0, 0, links, 0, len(content), 0, 0, 0, 0, 0, 0)
    return Entry(name, fields, content)


def parse_cpio(data):
    entries = {}
    offset = 0
    while offset + 110 <= len(data):
        header = data[offset:offset + 110]
        if header[:6] not in (b'070701', b'070702'):
            break
        fields = tuple(int(header[index:index + 8], 16) for index in range(6, 110, 8))
        name_start = offset + 110
        name_end = name_start + fields[11]
        content_start = align(name_end, 4)
        content_end = content_start + fields[6]
        if (fields[11] < 2 or content_end > len(data) or
                data[name_end - 1:name_end] != b'\0'):
            raise ValueError('Invalid or truncated newc entry')

        entry = Entry(data[name_start:name_end - 1], fields, data[content_start:content_end])
        offset = align(content_end, 4)
        if entry.name == b'TRAILER!!!':
            if entry.body or data[offset:].strip(b'\0'):
                raise ValueError('Expected a single newc archive in init_boot')
            return entries, entry
        if entry.key in entries or entry.key.startswith(b'/') or b'..' in entry.key.split(b'/'):
            raise ValueError(f'Invalid or duplicate ramdisk path {entry.key!r}')
        entries[entry.key] = entry
    raise ValueError('Missing newc trailer')


def read_init_boot(path):
    image = path.read_bytes()
    if len(image) < PAGE_SIZE or image[:8] != b'ANDROID!':
        raise ValueError('Expected Android init_boot image')
    kernel, ramdisk = struct.unpack_from('<II', image, 8)
    version = struct.unpack_from('<I', image, 40)[0]
    if kernel or version != 4 or not 0 < ramdisk <= len(image) - PAGE_SIZE:
        raise ValueError('Expected an Android v4 ramdisk-only init_boot image')
    return parse_cpio(decompress(image[PAGE_SIZE:PAGE_SIZE + ramdisk]))


def require_init(entries, name):
    entry = entries[name]
    if not stat.S_ISREG(entry.fields[1]) or not (entry.fields[1] & 0o111):
        raise ValueError(f'{name!r} must be an executable regular file')
    if entry.body[:6] != b'\x7fELF\x02\x01' or entry.body[18:20] != b'\xb7\0':
        raise ValueError(f'{name!r} must be an ARM64 executable')
    return entry


# This prebuilt's vermagic omits the KMI generation. Its distribution name
# android17-6.18-kg6_kernelsu.ko supplies the identity for these exact bytes.
KSU_KMI = '6.18-android17-6'
KSU_MODULE_SHA256 = '2ce49ce752bf338145145b0f8d40743c5653254750239a5d0e10333a739da3c2'
KSU_INIT_SHA256 = 'a14cd615a93127cb82f8d7f94cd0006b90729fd01a8613f4a60e18d0194ef153'


def kmi(release):
    match = re.match(r'^(\d+\.\d+)\.\d+-(android\d+-\d+)(?:-|$)', release)
    return '-'.join(match.groups()) if match else None


def same_ksu_kmi(body, release):
    target = kmi(release)
    if hashlib.sha256(body).hexdigest() == KSU_MODULE_SHA256:
        return target == KSU_KMI
    magic = re.search(rb'(?:^|\0)vermagic=([^ \0]+)', body)
    if not magic or not target:
        raise ValueError('Unknown KernelSU KMI, refusing to replace the installed module')
    version = magic[1].decode('ascii')
    identity = kmi(version)
    if identity:
        return identity == target
    if version.split('.')[:2] == release.split('.')[:2]:
        raise ValueError('Ambiguous KernelSU KMI generation, leaving init_boot unchanged')
    return False


def check_kernelsu(entries, release, symvers, skip_symbols=False, system_map=None):
    if b'kernelsu.ko' not in entries:
        return
    require_init(entries, b'init.real')
    with tempfile.TemporaryDirectory() as directory:
        module = Path(directory) / 'kernelsu.ko'
        module.write_bytes(entries[b'kernelsu.ko'].body)
        vermagic = subprocess.check_output(['modinfo', '-F', 'vermagic', module], text=True).split()
        series = release.split('.')[:2]
        if not vermagic or vermagic[0].split('.')[:2] != series or 'aarch64' not in vermagic:
            raise ValueError(f'KernelSU module vermagic {" ".join(vermagic)!r} does not match {release}')
        if system_map is not None and vermagic[0] != release:
            raise ValueError(f'SukiSU module must be built for the exact kernel release {release}')
        if skip_symbols:
            print('init_boot: skipping the KernelSU symbol check for this image', file=sys.stderr)
            return
        versions = subprocess.check_output(['modprobe', '--show-modversions', module], text=True)
        symbols = subprocess.check_output(['readelf', '-Ws', module], text=True)

    exports = {symbol: int(crc, 16) for crc, symbol, owner, *_ in
               (line.split() for line in symvers.read_text().splitlines()) if owner == 'vmlinux'}
    imports = {fields[7] for line in symbols.splitlines()
               if len(fields := line.split()) >= 8 and fields[4] == 'GLOBAL' and fields[6] == 'UND'}
    available = set(exports)
    if system_map is not None:
        for row in system_map.read_text().splitlines():
            _, _, name = row.split()
            # ksuinit strips compiler-generated symbol suffixes when reading kallsyms.
            available.add(name.partition('$' if '$' in name else '.llvm.')[0])
    missing = sorted(imports - available)
    bundled = (system_map is None and kmi(release) == KSU_KMI and
               hashlib.sha256(entries[b'kernelsu.ko'].body).hexdigest() == KSU_MODULE_SHA256 and
               hashlib.sha256(entries[b'init'].body).hexdigest() == KSU_INIT_SHA256)
    if missing and bundled:
        print(f'KernelSU: supplied kg6 pair has {len(missing)} imports outside vmlinux exports; '
              'packaging only, runtime loading is unverified', file=sys.stderr)
    elif missing:
        raise ValueError(f'KernelSU requires {len(missing)} unavailable symbols: {", ".join(missing[:8])}')
    recorded = {symbol: int(crc, 16) for crc, symbol in map(str.split, versions.splitlines())}
    if system_map is not None:
        missing_crcs = sorted(((imports & exports.keys()) | {'module_layout'}) - recorded.keys())
        if missing_crcs:
            raise ValueError(f'SukiSU module lacks symbol CRCs: {", ".join(missing_crcs[:8])}')
    if not recorded:
        print('init_boot: no KernelSU symbol CRC records to check; device validation is still required',
              file=sys.stderr)
    incompatible = [symbol for symbol, crc in recorded.items() if exports.get(symbol) != crc]
    if incompatible:
        raise ValueError(f'KernelSU ABI differs for {len(incompatible)} symbols: {", ".join(incompatible[:8])}')


def ota_fstab(vendor_boot):
    from pack_vendor_boot import ENTRY, unpack

    _, ramdisk, _, table, _ = unpack(vendor_boot.read_bytes())
    # This OTA has a single platform ramdisk, with the stock fs_mgr policy.
    (length, offset, kind, *_), = ENTRY.iter_unpack(table)
    if kind not in (0, 1):
        raise ValueError("Expected an OTA platform ramdisk")
    files, _ = parse_cpio(decompress(ramdisk[offset:offset + length]))
    stock = files[FIRST_STAGE[1]].body
    return first_stage_fstab(stock)


def first_stage_fstab(stock):
    # Keep the OTA's mount order. In particular, persist and qmcs use the
    # bootdevice alias and belong to second-stage mount_all, after ueventd.
    result = []
    has_system = False
    for line in stock.splitlines():
        fields = line.partition(b"#")[0].split()
        if not fields:
            result.append(line)
            continue
        if len(fields) != 5:
            raise ValueError(f"Malformed vendor_boot fstab entry: {fields[0]!r}")
        flags = fields[4].split(b",")
        if b"logical" in flags:
            avb = [flag for flag in flags if flag.startswith(b"avb=")]
            if len(avb) != 1 or avb[0] == b"avb=":
                raise ValueError(f"Missing or ambiguous AVB policy for {fields[0]!r}")
            if b"slotselect" not in flags or b"slotselect_other" in flags:
                raise ValueError(f"Expected current slot for {fields[0]!r}")
            if fields[1] == b"/system":
                has_system = True
        if fields[1] in (b"/data", b"/metadata", b"/mnt/vendor/qmcs"):
            clean = b",".join(x for x in flags if x != b"formattable")
            line = line.replace(fields[4], clean, 1)
        result.append(line)
    if not has_system:
        raise ValueError("Missing logical /system in vendor_boot fstab")
    return b"\n".join(result) + b"\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--legacy', type=Path, required=True)
    parser.add_argument('--base-init-boot', type=Path)
    parser.add_argument('--vendor-boot', type=Path)
    parser.add_argument('--stock-init', action='store_true',
                        help='restore Android init from a ROM with a KernelSU wrapper')
    parser.add_argument('--ksu-init', type=Path)
    parser.add_argument('--ksu-module', type=Path)
    parser.add_argument('--skip-ksu-symbol-check', action='store_true',
                        help='skip the KernelSU import and CRC checks for this image')
    parser.add_argument('--kernel-release', required=True)
    parser.add_argument('--symvers', type=Path, required=True)
    parser.add_argument('--ksu-system-map', type=Path,
                        help='check symbols resolved by SukiSU ksuinit against this build')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if bool(args.ksu_init) != bool(args.ksu_module):
        parser.error('--ksu-init and --ksu-module must be supplied together')

    legacy, trailer = parse_cpio(decompress(args.legacy.read_bytes()))
    legacy_init = require_init(legacy, b'init.real')
    preserve = False
    if args.base_init_boot:
        entries, trailer = read_init_boot(args.base_init_boot)
        if b'kernelsu.ko' in entries:
            preserve = same_ksu_kmi(entries[b'kernelsu.ko'].body, args.kernel_release)
        if args.stock_init and b'kernelsu.ko' in entries and not preserve:
            android_init = require_init(entries, b'init.real')
            entries[b'init'] = replace(android_init, name=b'init')
            del entries[b'init.real'], entries[b'kernelsu.ko']
            entries.pop(b'ksu_config', None)
            print('Restored ROM init.real without the bundled KernelSU module')
        for name in FIRST_STAGE:
            if name == b'first_stage_ramdisk' and name in entries:
                if not stat.S_ISDIR(entries[name].fields[1]):
                    raise ValueError('first_stage_ramdisk must be a directory')
                continue
            entries[name] = legacy[name]
        if args.vendor_boot:
            body = ota_fstab(args.vendor_boot)
            for name in FIRST_STAGE[1:]:
                entries[name] = replace(entries[name], body=body)
    else:
        entries = {name: entry for name, entry in legacy.items()
                   if name not in (b'init.real', b'vermeer-raminit', b'heap-test')}
        entries = {b'init': replace(legacy_init, name=b'init'), **entries}

    inode = max(entry.fields[0] for entry in entries.values()) + 1
    # The stock vendor_boot lists 5.15 modules. Core boot drivers are built in here.
    for name in (b'lib', b'lib/modules'):
        if name in entries:
            if not stat.S_ISDIR(entries[name].fields[1]):
                raise ValueError(f'{name!r} must be a ramdisk directory')
        else:
            entries[name] = archive_entry(name, b'', stat.S_IFDIR | 0o755, inode)
            inode += 1
    for name in VENDOR_MODULE_LISTS:
        if name not in entries:
            entries[name] = archive_entry(name, b'', stat.S_IFREG | 0o644, inode)
            inode += 1

    if args.ksu_init and not preserve:
        if b'init.real' in entries or b'kernelsu.ko' in entries:
            raise ValueError('Supply a clean init_boot when adding a new KernelSU LKM')
        entries[b'init.real'] = replace(require_init(entries, b'init'), name=b'init.real')
        entries[b'init'] = archive_entry(b'init', args.ksu_init.read_bytes(), stat.S_IFREG | 0o755, inode)
        entries[b'kernelsu.ko'] = archive_entry(b'kernelsu.ko', args.ksu_module.read_bytes(),
                                               stat.S_IFREG | 0o644, inode + 1)

    require_init(entries, b'init')
    if preserve:
        print('Preserved existing same-KMI KernelSU files')
    else:
        check_kernelsu(entries, args.kernel_release, args.symvers, args.skip_ksu_symbol_check, args.ksu_system_map)
    cpio = bytearray()
    for entry in entries.values():
        entry.append_to(cpio)
    trailer.append_to(cpio)
    # Reject stale newc sizes before publishing a ramdisk.
    parse_cpio(bytes(cpio))
    with args.output.open('wb') as output:
        subprocess.run(['lz4', '-l', '-12', '-qc'], input=cpio, check=True, stdout=output)


if __name__ == '__main__':
    try:
        main()
    except (KeyError, ValueError, OSError, subprocess.CalledProcessError) as error:
        raise SystemExit(f'init_boot: {error}')
