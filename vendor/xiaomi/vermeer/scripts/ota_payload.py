# SPDX-License-Identifier: GPL-2.0-only
"""Read the subset of update_engine v2 used by full Vermeer OTAs."""
import bz2
import hashlib
import io
import lzma
import struct


def take(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise ValueError("Truncated OTA payload")
    return data


def varint(stream):
    value = 0
    for shift in range(0, 64, 7):
        byte = take(stream, 1)[0]
        value |= (byte & 127) << shift
        if byte < 128:
            return value
    raise ValueError("Invalid protobuf varint")


def fields(data):
    # DeltaArchiveManifest, PartitionUpdate, InstallOperation and Extent
    # use varints and length-delimited fields. Skip unknown fixed fields.
    stream = io.BytesIO(data)
    result = {}
    while stream.tell() < len(data):
        tag = varint(stream)
        number, wire = divmod(tag, 8)
        if wire == 0:
            value = varint(stream)
        elif wire == 2:
            value = take(stream, varint(stream))
        elif wire in (1, 5):
            take(stream, 8 if wire == 1 else 4)
            continue
        else:
            raise ValueError("Invalid OTA protobuf field")
        result.setdefault(number, []).append(value)
    return result


def extract_payload(source, stage, names):
    try:
        _extract_payload(source, stage, names)
    except (KeyError, TypeError, IndexError, OverflowError, lzma.LZMAError) as error:
        raise ValueError(f"Malformed full OTA payload: {error}") from error


def _extract_payload(source, stage, names):
    magic, version, length, signatures = struct.unpack(">4sQQI", take(source, 24))
    if magic != b"CrAU" or version != 2 or length > 32 << 20:
        raise ValueError("Expected v2 OTA payload")
    manifest = fields(take(source, length))
    base = source.tell() + signatures
    if manifest.get(12, [0]) != [0] or manifest.get(3, [4096]) != [4096]:
        raise ValueError("Expected full OTA with 4096-byte blocks")
    pending = {name.removesuffix(".img").encode(): stage / name for name in names}
    for raw in manifest[13]:
        part = fields(raw)
        name, = part[1]
        if name not in pending:
            continue
        path = pending.pop(name)
        info = fields(part[7][0])
        size, = info[1]
        limit = {b"vendor": 2 << 30, b"system": 2 << 30, b"odm": 3 << 30}
        if not 0 < size <= limit.get(name, 128 << 20):
            raise ValueError(f"Invalid {name!r} partition size")
        with path.open("w+b") as image:
            for record in part[8]:
                op = fields(record)
                kind, = op[1]
                length, = op[3]
                if kind not in (0, 1, 8) or length > 16 << 20:
                    raise ValueError(f"Unsupported OTA operation {kind} or size")
                source.seek(base + op.get(2, [0])[0])
                data = take(source, length)
                if op.get(8) != [hashlib.sha256(data).digest()]:
                    raise ValueError(f"Bad operation digest in {path.name}")
                if kind:
                    decoder = (bz2.BZ2Decompressor() if kind == 1 else
                               lzma.LZMADecompressor(memlimit=256 << 20))
                    data = decoder.decompress(data, max_length=16 << 20)
                    if not decoder.eof:
                        raise ValueError("Invalid compressed OTA operation")
                offset = 0
                for extent in op[6]:
                    dest = fields(extent)
                    start = dest[1][0] * 4096
                    count = dest[2][0] * 4096
                    if start + count > size or offset + count > len(data):
                        raise ValueError("Invalid OTA extent")
                    image.seek(start)
                    image.write(data[offset:offset + count])
                    offset += count
                if offset != len(data):
                    raise ValueError("Invalid OTA operation length")
            if image.seek(0, 2) != size:
                raise ValueError(f"Wrong size for {path.name}")
            image.seek(0)
            if info[2] != [hashlib.file_digest(image, "sha256").digest()]:
                raise ValueError(f"Wrong SHA-256 for {path.name}")
    if pending:
        raise ValueError(f"Missing OTA partitions: {list(pending)}")
