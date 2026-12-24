# SPDX-License-Identifier: GPL-2.0-only
"""OS4.0.2.0.XNKCNXM HDR10+ cross-process metadata and Composer3 HDR caps.

Shared 4 KiB meta_fd layout (vermeer_gralloc_handle::meta_fd):
  0x000..0x0ff  existing Vermeer base metadata (DATASPACE +0x88, SMPTE2086 +0xa0, CTA861_3 +0xcc)
  0x100..0x15f  existing QTIM block (+0x128 colorspace, +0x150 std status, +0x158 vendor status)
  0x160..0x163  magic 'CMD1' (0x434d4431)
  0x164..0xc57  ColorMetaData payload (0xaf4 = 2804 bytes)
  0xc58..0xc5b  magic '4094' (0x34303934)
  0xc5c..0xc5f  SMPTE2094_40 length (0..0x3a0 = 928 bytes)
  0xc60..0xfff  SMPTE2094_40 dynamic metadata payload
"""
import hashlib
import struct
import subprocess

MAPPER4_LIB = "lib64/hw/android.hardware.graphics.mapper@4.0-impl-qti-display.so"
MAPPER5_LIB = "lib64/hw/mapper.vermeer.so"
CHI_SELECTOR_LIB = "com.qti.chiusecaseselector.so"
CHI_SELECTOR_PATH = "/lib64/" + CHI_SELECTOR_LIB

MAPPER4_STOCK_SHA256 = "f1feec2dbdd7aef3f5fdea5479e65585435270ad8119e4e2008330b01ce8c89e"
MAPPER4_HDR_SHA256 = "9b99b2b035ad0d6d05030920b1e7f0cdabdd86311f1dc40acd337d6565b340c9"
MAPPER5_STOCK_SHA256 = "08661240354b0c54d2d2efcf326e423752e279e02c647be6541bc28389e814e7"
MAPPER5_HDR_SHA256 = "9f1f5308c355563d19fb8bc531a97b63a24b10f08d1016f15ddc7b85662c70f6"
COMPOSER3_STOCK_SHA256 = "576ea1d57b2bee12dc0613430e56d8a53fbb12036517b71d7b85c3f5d4607049"
COMPOSER3_HDR_SHA256 = "5602fc84301a6032e18dc57f0fce025ff0a144ef9b01d9c4a39704b9eaaa07fa"
CHI_SELECTOR_STOCK_SHA256 = "ea29dac0fc06fa75beb18740623f6379e0a1424820eb49b74b1d6e815b3a2edb"
CHI_SELECTOR_HDR_SHA256 = "bbcd6ef7e2679d1862a5b66dba94b2295d5ea55db8c722477cfb5e7ccff94aa1"
# Video4kEIS3PreviewEIS2OfflineWithHdr10plus link[19]: IPE1:p9 -> memcpy:p6.
# Stock keeps CamX::Format UBWCTP10 (12), while camera.qcom.so rewrites only
# Video4kEIS3PreviewEIS2Offline to linear P010 (22). memcpy then copies TP10
# bytes into the encoder's 0x36 linear P010 surface.
CHI_SELECTOR_4K_HDR10P_LINK19_FMT_OFF = 0x965e8
CAMX_FMT_UBWCTP10 = 12
CAMX_FMT_P010 = 22

COLOR_METADATA_MAGIC = 0x434d4431  # 'CMD1'
COLOR_METADATA_OFFSET = 0x160
COLOR_METADATA_SIZE = 0xaf4
SMPTE2094_40_MAGIC = 0x34303934  # '4094'
SMPTE2094_40_OFFSET = 0xc58
SMPTE2094_40_MAX_LEN = 0x3a0

# VA = file_offset + 0x1000 in all three OS4.0.2.0 RX segments.
_RX_VA_DELTA = 0x1000

MAPPER4_PATCHES = (
    # getMetadataInternal(10001): pass handle (x21) instead of buffer_id (x20) to 0x172e8.
    (0x1675c, (0xaa1503e0,)),
    # getMetadataInternal(21 / SMPTE2094_40): map_meta_rw(x19, x21), validate '4094' + len <= 0x3a0.
    (0x15b4c, (
        0x3900a3ff, 0xaa1303e0, 0xaa1503e1, 0x94000604, 0xaa0003f4, 0xaa0103f8,
        0xb4005494, 0xb94c5a88, 0x52872689, 0x72a68609, 0x6b09011f, 0x540053e1,
        0xd50339bf, 0xb94c5e88, 0x710e811f, 0x54005368, 0x14000295,
    )),
    # get21 continuation: point std::optional<std::vector<uint8_t>> directly at meta_fd,
    # call encodeSmpte2094_40, munmap if fallback-mapped, and branch past _ZdlPv to 0x168fc.
    (0x165e0, (
        0x91318289, 0x8b08012a, 0xa9012be9, 0x52800029, 0x3900a3e9, 0xf85f83a1,
        0x910043e0, 0x9400234d, 0x2a0003f3, 0xb4000098, 0xaa1403e0, 0x52820001,
        0x94002248, 0x2a1303e0, 0x140000b9,
    )),
    # Common unmap/epilogue tail (0x16780) + set(21) length/magic stamp (0x167a0).
    (0x16780, (
        0xb4000095, 0xaa1403e0, 0x52820001, 0x940021e9, 0xa9424ff4, 0xa94157f6,
        0xa8c37bfd, 0xd65f03c0, 0xb90c5e96, 0xd5033abf, 0x52872688, 0x72a68608,
        0xb90c5a88, 0x17fffff3,
    )),
    # get(10001) at 0x172e8 (mmap PROT_READ, check 'CMD1', dmb ishld, memcpy 0xaf4, munmap)
    # + map_meta_rw(buffer, handle) at 0x17368 (cached lookup 0x12cc0 with mmap RW fallback).
    (0x172e8, (
        0xa9be7bfd, 0xa9014ff4, 0x910003fd, 0xaa0103f3, 0xb4000320, 0xb9401004,
        0x37f802e4, 0xaa1f03e0, 0x52820001, 0x52800022, 0x52800023, 0xaa1f03e5,
        0x94001eea, 0xb100041f, 0x540001e0, 0xaa0003f4, 0xb9416288, 0x52888629,
        0x72a869a9, 0x6b09011f, 0x540000c1, 0xd50339bf, 0xf9400260, 0x91059281,
        0x52815e82, 0x94001ecd, 0xaa1403e0, 0x52820001, 0x94001ef6, 0xa9414ff4,
        0xa8c27bfd, 0xd65f03c0, 0xa9be7bfd, 0xf9000bf3, 0x910003fd, 0xaa0103f3,
        0xb4000060, 0x97ffee51, 0xb50001c0, 0xb40001f3, 0xb9401264, 0x37f801a4,
        0xaa1f03e0, 0x52820001, 0x52800062, 0x52800023, 0xaa1f03e5, 0x94001ec7,
        0xb100041f, 0x540000a0, 0xd2800021, 0x14000005, 0xaa1f03e1, 0x14000003,
        0xaa1f03e0, 0xaa1f03e1, 0xf9400bf3, 0xa8c27bfd, 0xd65f03c0,
    )),
    # set(21 / SMPTE2094_40) at 0x1b69c: clear magic/len, validate engaged + len <= 0x3a0, copy, stamp.
    (0x1b69c, (
        0xa9bd7bfd, 0xa90157f6, 0xa9024ff4, 0x910003fd, 0xf9400033, 0xf9400c20,
        0xf9400821, 0x97ffef2c, 0xb4000240, 0xaa0003f4, 0xaa0103f5, 0xb90c5a9f,
        0xb90c5e9f, 0xd5033abf, 0x39406268, 0x34fd8548, 0xa9400a61, 0xeb010056,
        0x54fd84e3, 0xf10e82df, 0x54fd84a8, 0xb4fd8596, 0x91318280, 0xaa1603e2,
        0x94000de1, 0x17ffec28, 0xaa1f03f5, 0x17ffec1e,
    )),
    # set(10001 / QTI_COLOR_METADATA) at 0x1ba24: clear 'CMD1', dmb ishst, memcpy 0xaf4, dmb ishst, stamp.
    (0x1ba24, (
        0xa9bd7bfd, 0xa90157f6, 0xa9024ff4, 0x910003fd, 0xf9400033, 0xf9401020,
        0xf9400c21, 0x97ffee4a, 0xb40001c0, 0xaa0003f4, 0xaa0103f5, 0xb901629f,
        0xd5033abf, 0x91059280, 0xaa1303e1, 0x52815e82, 0x94000d07, 0xd5033abf,
        0x52888628, 0x72a869a8, 0xb9016288, 0x17ffeb42, 0xaa1f03f5, 0x17ffeb40,
    )),
)

MAPPER5_PATCHES = (
    # get(21 / SMPTE2094_40): default disengaged, branch to cave at 0x56d8c.
    (0x2eb6c, (0x3900a3ff, 0x1400a087)),
    # Skip _ZdlPv (0x2ef9c) because begin_/end_ point into the mapped meta_fd page.
    (0x2eb80, (0x17fffec2,)),
    # Redirect duplicate 100-byte tail 0x56d88 -> 0x55768; read '4094' + len <= 0x3a0 at 0x56d8c.
    (0x56d88, (
        0x17fffa78, 0xb4ebef56, 0xb94c5ac8, 0x52872689, 0x72a68609, 0x6b09011f,
        0x54ebeea1, 0xd50339bf, 0xb94c5ec8, 0x710e811f, 0x54ebee28, 0x913182c9,
        0x8b08012a, 0xa9012be9, 0x52800029, 0x3900a3e9, 0x17ff5f6b,
    )),
)

COMPOSER3_PATCHES = (
    # getHdrCapabilities(display=0): branch to 0x2c67c.
    (0x2c5e0, (0x14000027,)),
    # Redirect duplicate UNSUPPORTED stubs 0x2c678/0x2c6a0 -> 0x2c538; preserve stock
    # (500.0, 250.0, 0.01) luminance and assign Hdr types {HDR10=2, HLG=3, HDR10_PLUS=4}.
    (0x2c678, (
        0x17ffffb0, 0xb0ffff09, 0xfd453520, 0x529ae148, 0x72a78468, 0xfd000c40,
        0xb9002048, 0xaa0203e0, 0x10000101, 0x14000002, 0x17ffffa6, 0x91003022,
        0x52800063, 0x94000bda, 0x17ffffd4, 0x00000000, 0x00000002, 0x00000003,
        0x00000004,
    )),
)


def _apply_patches(data, input_sha256, output_sha256, patches, label):
    if hashlib.sha256(data).hexdigest() != input_sha256:
        raise ValueError(f"Unexpected OS4 {label}")
    result = bytearray(data)
    for va, words in patches:
        off = va - _RX_VA_DELTA
        struct.pack_into(f"<{len(words)}I", result, off, *words)
    if hashlib.sha256(result).hexdigest() != output_sha256:
        raise ValueError(f"Unexpected patched OS4 {label}")
    return bytes(result)


def patch_mapper4_hdr(data):
    """Share QTI_COLOR_METADATA (10001) and SMPTE2094_40 (21) through meta_fd."""
    return _apply_patches(data, MAPPER4_STOCK_SHA256, MAPPER4_HDR_SHA256,
                          MAPPER4_PATCHES, "mapper@4.0-impl-qti-display.so")


def patch_mapper5_hdr(data):
    """Read SMPTE2094_40 (21) dynamic HDR10+ metadata from meta_fd in AIMapper 5."""
    return _apply_patches(data, MAPPER5_STOCK_SHA256, MAPPER5_HDR_SHA256,
                          MAPPER5_PATCHES, "mapper.vermeer.so")


def patch_composer3_hdr(data):
    """Advertise HDR10, HLG and HDR10+ in Composer3 getHdrCapabilities."""
    return _apply_patches(data, COMPOSER3_STOCK_SHA256, COMPOSER3_HDR_SHA256,
                          COMPOSER3_PATCHES, "composer3-service")


def read_chi_selector(image):
    return subprocess.check_output(["dump.erofs", "--cat",
                                    "--path=" + CHI_SELECTOR_PATH, image])


def chi_selector_input(vendor_image):
    cached = vendor_image.with_name(CHI_SELECTOR_LIB)
    if cached.is_file():
        return cached.read_bytes()
    odm = vendor_image.with_name("odm.img")
    return read_chi_selector(odm) if odm.is_file() else None


def patch_chi_selector_hdr(data):
    """Switch 4K HDR10+ video link[19] (IPE1:p9 -> memcpy:p6) from UBWCTP10 to P010."""
    if hashlib.sha256(data).hexdigest() != CHI_SELECTOR_STOCK_SHA256:
        raise ValueError("Unexpected OS4 com.qti.chiusecaseselector.so")
    off = CHI_SELECTOR_4K_HDR10P_LINK19_FMT_OFF
    if off + 4 > len(data) or struct.unpack_from("<I", data, off)[0] != CAMX_FMT_UBWCTP10:
        raise ValueError("Unexpected OS4 4K HDR10+ link[19] format")
    result = bytearray(data)
    struct.pack_into("<I", result, off, CAMX_FMT_P010)
    if hashlib.sha256(result).hexdigest() != CHI_SELECTOR_HDR_SHA256:
        raise ValueError("Unexpected patched OS4 com.qti.chiusecaseselector.so")
    return bytes(result)
