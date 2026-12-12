import struct
import sys
from pathlib import Path


header_path, kernel_path, output_path = map(Path, sys.argv[1:])
header = bytearray(header_path.read_bytes())
kernel = kernel_path.read_bytes()
if (len(header) != 4096 or header[:8] != b'ANDROID!'
        or struct.unpack_from('<I', header, 40)[0] != 4):
    raise SystemExit('Expected an Android boot v4 header page')
if struct.unpack_from('<I', header, 12)[0] or struct.unpack_from('<I', header, 1580)[0]:
    raise SystemExit('Expected embedded ramdisk and unsigned Android boot container')

struct.pack_into('<I', header, 8, len(kernel))
with output_path.open('wb') as output:
    output.write(header)
    output.write(kernel)
    output.write(bytes((-len(kernel)) % 4096))
