import argparse
import struct
from pathlib import Path


PAGE_SIZE = 4096
INIT_BOOT_PARTITION_SIZE = 8 * 1024 * 1024

parser = argparse.ArgumentParser(description='Pack Vermeer boot or init_boot (Android header v4)')
parser.add_argument('header', type=Path)
parser.add_argument('kernel', help='Path to Image, or - for init_boot')
parser.add_argument('output', type=Path)
parser.add_argument('--ramdisk', type=Path)
parser.add_argument('--max-size', type=int, help='maximum boot image length including header')
parser.add_argument('--pad-to', type=int, default=0, help='pad boot image to this size in bytes')
args = parser.parse_args()

if (args.kernel == '-') != bool(args.ramdisk):
    parser.error('Supply either a kernel or - with --ramdisk')

header = bytearray(args.header.read_bytes())
if (len(header) != PAGE_SIZE or header[:8] != b'ANDROID!'
        or struct.unpack_from('<I', header, 40)[0] != 4):
    parser.error('Expected an Android boot v4 header page')
if struct.unpack_from('<I', header, 12)[0] or struct.unpack_from('<I', header, 1580)[0]:
    parser.error('Expected a template with an empty ramdisk and boot signature')

kernel = Path(args.kernel).read_bytes() if args.kernel != '-' else b''
ramdisk = args.ramdisk.read_bytes() if args.ramdisk else b''
payload = ramdisk if args.ramdisk else kernel
if not payload:
    parser.error('Image payload is empty')
if args.ramdisk:
    padding = INIT_BOOT_PARTITION_SIZE - PAGE_SIZE - len(ramdisk)
    if padding < 0:
        parser.error('Image exceeds the Vermeer init_boot partition size')
    header[44:1580] = bytes(1536)
else:
    if args.pad_to:
        if args.pad_to % PAGE_SIZE:
            parser.error('Boot image size must be page-aligned')
        padding = args.pad_to - PAGE_SIZE - len(kernel)
        if padding < 0:
            parser.error(f'Kernel exceeds the {args.pad_to} byte boot image size')
    else:
        padding = -len(kernel) % PAGE_SIZE

    if args.max_size is not None and PAGE_SIZE + len(kernel) + padding > args.max_size:
        parser.error(f'Boot image exceeds {args.max_size} bytes')

struct.pack_into('<II', header, 8, len(kernel), len(ramdisk))
with args.output.open('wb') as output:
    output.write(header)
    output.write(payload)
    output.write(bytes(padding))
