#!/usr/bin/env python3
"""Patch the Route-B composer3-service to upscale sub-panel client targets.

The Vermeer panel is natively 1440x3200. When the logical resolution is
switched to 1080x2400, SurfaceFlinger renders a 1080x2400 client target and
the Route-B composer programs the DRM plane with
SRC_W/H = CRTC_W/H = min(panel, fb), so the 1440x3200 DPU CRTC receives a
1080x2400 plane and the physical panel shows corrupted output.

Rewrite the plane property helper at virtual address 0x2efa8 so that:
  SRC_W/H  = framebuffer size << 16
  CRTC_W/H = panel mode size (default 1440x3200)
The DPU SSPP scaler then upscales the client target to the full panel.
"""
import hashlib
import struct
import sys

EXPECTED_SHA256 = "b5047a511ee588205383bfd19d5766b24aa2b0fb1d88599a7450a09e77a24e6b"
TEXT_BIAS = 0x1000  # .text vaddr 0x27380, file offset 0x26380

BASE = 0x2efbc
ORIGINAL_SETUP = [
    0x79408808, 0x5280b409, 0xaa0103f4, 0xb9403801,
    0xaa0003f5, 0x2a0503f3, 0x7100011f, 0x1a880128,
    0x79409c09, 0x6b03011f, 0x1a833117, 0x7100013f,
    0x52819008, 0x1a890109, 0xb940b008, 0x2a0203e3,
    0x6b04013f, 0xaa1403e0, 0x2a0803e2, 0x1a843136,
]
PATCHED_SETUP = [
    0xaa0103f4,  # mov  x20, x1
    0xaa0003f5,  # mov  x21, x0
    0x2a0503f3,  # mov  w19, w5
    0x2a0303f7,  # mov  w23, w3            ; src_w = fb width
    0x2a0403f6,  # mov  w22, w4            ; src_h = fb height
    0x2a0203ea,  # mov  w10, w2            ; save fb_id
    0x79408808,  # ldrh w8, [x0, #0x44]    ; panel mode width
    0x5280b409,  # mov  w9, #0x5a0
    0x7100011f,  # cmp  w8, #0
    0x1a880128,  # csel w8, w9, w8, eq
    0xb9001be8,  # str  w8, [sp, #0x18]    ; crtc_w
    0x79409c09,  # ldrh w9, [x0, #0x4e]    ; panel mode height
    0x5281900b,  # mov  w11, #0xc80
    0x7100013f,  # cmp  w9, #0
    0x1a890169,  # csel w9, w11, w9, eq
    0xb9001fe9,  # str  w9, [sp, #0x1c]    ; crtc_h
    0xb9403801,  # ldr  w1, [x0, #0x38]    ; plane object id
    0xb940b002,  # ldr  w2, [x0, #0xb0]    ; FB_ID property id
    0x2a0a03e3,  # mov  w3, w10            ; fb_id value
    0xaa1403e0,  # mov  x0, x20            ; atomic property list
]

CRTC_W_ADDR = 0x2f0a8
CRTC_W_OLD = 0xaa1703e3  # mov x3, w23
CRTC_W_NEW = 0xb9401be3  # ldr w3, [sp, #0x18]

CRTC_H_ADDR = 0x2f0bc
CRTC_H_OLD = 0xaa1603e3  # mov x3, w22
CRTC_H_NEW = 0xb9401fe3  # ldr w3, [sp, #0x1c]


def off(addr):
    return addr - TEXT_BIAS


def read_words(data, addr, count):
    base = off(addr)
    return list(struct.unpack_from("<%dI" % count, data, base))


def write_words(buf, addr, words):
    base = off(addr)
    struct.pack_into("<%dI" % len(words), buf, base, *words)


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: %s <composer3-service>" % sys.argv[0])
    path = sys.argv[1]
    data = bytearray(open(path, "rb").read())
    digest = hashlib.sha256(data).hexdigest()
    if digest != EXPECTED_SHA256:
        sys.exit("unexpected composer3-service sha256 %s (expected %s)" %
                 (digest, EXPECTED_SHA256))

    if read_words(data, BASE, len(ORIGINAL_SETUP)) != ORIGINAL_SETUP:
        sys.exit("composer3-service plane setup code does not match")
    if read_words(data, CRTC_W_ADDR, 1)[0] != CRTC_W_OLD:
        sys.exit("composer3-service CRTC_W code does not match")
    if read_words(data, CRTC_H_ADDR, 1)[0] != CRTC_H_OLD:
        sys.exit("composer3-service CRTC_H code does not match")

    write_words(data, BASE, PATCHED_SETUP)
    write_words(data, CRTC_W_ADDR, [CRTC_W_NEW])
    write_words(data, CRTC_H_ADDR, [CRTC_H_NEW])

    with open(path, "wb") as f:
        f.write(data)
    print("patched composer3-service: %s" % path)


if __name__ == "__main__":
    main()
