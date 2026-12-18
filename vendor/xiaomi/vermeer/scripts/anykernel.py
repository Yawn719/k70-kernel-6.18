# SPDX-License-Identifier: GPL-2.0-only
"""Package runtime patch inputs for the current build."""
import argparse
import hashlib
import tempfile
import zipfile
from pathlib import Path

TEMPLATE = Path(__file__).resolve().parents[1] / 'anykernel'
FILES = ('LICENSE', 'anykernel.sh', 'tools/ak3-core.sh', 'tools/busybox',
         'META-INF/com/google/android/update-binary', 'META-INF/com/google/android/updater-script')


def payloads(out, tmp, ksu):
    from pack_vendor_boot import ENTRY, PROP, FDT, trees, unpack
    from prepare_init_boot import read_init_boot
    import ctypes

    init = out / ('init_boot-kernelsu.img' if ksu else 'init_boot.img')
    entries, _ = read_init_boot(init)
    _, ramdisk, dtbs, table, _ = unpack((out / 'vendor_boot.img').read_bytes())
    size, offset, _, name, *_ = ENTRY.unpack(table[-ENTRY.size:])
    if name.rstrip(b'\0') != b'vermeer' or offset + size != len(ramdisk):
        raise ValueError('Missing Vermeer platform fragment')
    tree = next(trees(dtbs))
    length = ctypes.c_int()
    prop = FDT.fdt_getprop(tree, 0, PROP, ctypes.byref(length))
    if not prop or length.value <= 0:
        raise ValueError('Missing Vermeer board tree')
    data = {'overlay.lz4': ramdisk[offset:], 'vermeer.dtb': ctypes.string_at(prop, length.value)}
    for suffix in ('qcom', 'vermeer'):
        name = 'fstab.' + suffix
        data[name] = entries[b'first_stage_ramdisk/' + name.encode()].body
    stock = entries[b'init.real' if ksu else b'init'].body
    data['stock-init.sha256'] = (hashlib.sha256(stock).hexdigest() + '  saved-init\n').encode()
    if ksu:
        data.update({'ksuinit': entries[b'init'].body, 'kernelsu.ko': entries[b'kernelsu.ko'].body})
    for part, path in [('init_boot', init), ('boot', out / 'boot.img'), ('vendor_boot', out / 'vendor_boot.img')]:
        data[part + '.size'] = str(path.stat().st_size).encode()
    files = {'Image': out / 'arch/arm64/boot/Image', 'tools/patch-boot': out / 'patch-boot'}
    for name in ('tools/magiskboot', 'tools/patch.sh'):
        files[name] = TEMPLATE / name
    for name, body in data.items():
        files[name] = tmp / name
        files[name].write_bytes(body)
    return files


def package(out, mode, ksu):
    variant = mode + ('-ksu' if ksu else '')
    dest = out / f'AnyKernel3-vermeer-{variant}.zip'
    release = (out / 'include/config/kernel.release').read_text().strip()
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        path = Path(tmp) / dest.name
        sums = []
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as archive:
            for name in FILES:
                archive.write(TEMPLATE / name, name)
            archive.writestr('version', f'{release} {variant}\n')
            for name, image in payloads(out, Path(tmp), ksu).items():
                with image.open('rb') as stream:
                    digest = hashlib.file_digest(stream, 'sha256').hexdigest()
                sums.append(f'{digest}  {name}\n')
                archive.write(image, name)
            archive.writestr('SHA256SUMS', ''.join(sums))
        with zipfile.ZipFile(path) as archive:
            for line in sums:
                expected, name = line.split()
                with archive.open(name) as stream:
                    if hashlib.file_digest(stream, 'sha256').hexdigest() != expected:
                        raise ValueError(f'Image changed while packing {name}')
        path.replace(dest)
    print(dest)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    parser.add_argument('mode', choices=('release', 'debug'))
    parser.add_argument('--ksu', action='store_true')
    args = parser.parse_args()
    package(args.out, args.mode, args.ksu)
