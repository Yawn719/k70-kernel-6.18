#!/usr/bin/env python3
"""Patch Vermeer Route-B composer3-service to expose 60/90/120 Hz modes.

The panel is a command-mode DSC panel whose three stock timings (60/90/120 Hz)
share one DSI link timing; the DDIC switches its internal scan rate through a
DCS timing-switch sequence.  The kernel panel driver exposes that sequence via
/sys/class/mi_display/disp-DSI-0/disp_param ("60"/"90"/"120").

This patch rewires the AIDL IComposerClient display-configuration methods to
report three configurations (configId 0=120Hz, 1=90Hz, 2=60Hz), accept
setActiveConfig / setActiveConfigWithConstraints for all three, write the
requested rate to the panel sysfs node, update the cached vsync period and
return matching getActiveConfig / getDisplayAttribute values.
"""
import struct
import sys

ORIGINAL_SHA256 = "b5047a511ee588205383bfd19d5766b24aa2b0fb1d88599a7450a09e77a24e6b"
# The scale patch (patch_composer3_scale.py) may already be applied; it only
# touches 0x2f0a8/0x2f0bc, so validate the regions we modify instead of the
# whole-file hash.
EXPECTED_TABLE_STR = b"(base != 0) && \"DW_EH_PE_datarel is invalid with a base of 0\"\x00"
EXPECTED_PATH_STR = b"DW_EH_PE_funcrel pointer encoding not supported\x00"
EXPECTED_CAVE_HEAD = bytes.fromhex("3f2303d5ff8302d1fd7b04a9fc6f05a9fa6706a9f85f07a9f65708a9f44f09a9")

TEXT_BIAS = 0x1000
TABLE_VA = 0xdd81
PATH_VA = 0xdf86
CAVE_VA = 0x51874
CAVE_SIZE = 0x1410

# 3 entries x 12 bytes: {vsyncPeriodNs, ascii little-endian, length}
CONFIG_TABLE = b"".join([
    struct.pack("<III", 8333333, 0x00303231, 3),   # configId 0: 120 Hz
    struct.pack("<III", 11111111, 0x00003039, 2),  # configId 1: 90 Hz
    struct.pack("<III", 16666667, 0x00003036, 2),  # configId 2: 60 Hz
])
PARAM_PATH = b"/sys/class/mi_display/disp-DSI-0/disp_param\x00"

CAVE_BLOB = bytes.fromhex(
    "fd7bbba9f35301a9f55b02a9f76303a9"
    "fd030091f40300aaf303012a7f0a0071"
    "e8030054e8fdff9008053691e903132a"
    "2905090b0a09098b550140b9570540b9"
    "580940b9f74300b9e0fdff9000183e91"
    "2100805202008052c15f00941f000071"
    "eb010054f603002ae003162ae1030191"
    "e203182a46600094f703002ae003162a"
    "b35f0094ff020071ab000054882a40f9"
    "158500b9000080520200001420008052"
    "f35341a9f55b42a9f76343a9fd7bc5a8"
    "c0035fd6fd7bbea9f30b00f9fd030091"
    "f30308aa810200b5082840f9098540b9"
    "eafdff904a0536914b0140b93f010b6b"
    "c00000544b0540b93f010b6ba0000054"
    "40008052040000140000805202000014"
    "20008052400000b919600094600200f9"
    "040000144000805211600094600200f9"
    "f30b40f9fd7bc2a8c0035fd6fd7bbda9"
    "f30b00f9f40f00f9fd030091f30308aa"
    "f40302aae10100b508008052e82300b9"
    "28008052e82700b948008052e82b00b9"
    "e00314aae1830091e2b3009163008052"
    "bb76ff97fe5f0094600200f904000014"
    "40008052f65f0094600200f9f40f40f9"
    "f30b40f9fd7bc3a8c0035fd6fd7bbda9"
    "f35301a9fd030091f30308aaf40304aa"
    "010600b55f08007108060054082840f9"
    "7f040071a00100547f08007100020054"
    "7f0c0071600200547f10007100030054"
    "7f140071000300547f1c007180030054"
    "80008052220000140089407909b48052"
    "1f0000712001801a16000014009d4079"
    "099081521f0000712001801a11000014"
    "e9fdff9029053691ea03022a4a050a0b"
    "29090a8b200140b90a000014008940bd"
    "02000014008d40bd498fa8522101271e"
    "0008211e0000241e0200001400008052"
    "800200b9c25f0094600200f906000014"
    "400080520200001420008052b85f0094"
    "600200f9f35341a9fd7bc3a8c0035fd6"
    "fd7bbea9f30b00f9fd030091f30308aa"
    "e10000b5e103022a56ffff97c0000035"
    "af5f0094600200f90600001440008052"
    "0200001420008052a55f0094600200f9"
    "f30b40f9fd7bc2a8c0035fd6fd7bbba9"
    "f35301a9f51300f9fd030091f30308aa"
    "f40304aa210200b5e103022a41ffff97"
    "00020035e1c3009120008052b85f0094"
    "e82743a90a4099524a73a77208250a9b"
    "880200f99f2200399f0a00f9905f0094"
    "600200f9090000144000805202000014"
    "200080529f0200f99f2200399f0a00f9"
    "835f0094600200f9f51340f9f35341a9"
    "fd7bc5a8c0035fd6fd7bbea9f30b00f9"
    "fd030091f30308aac10000b55f080071"
    "c80000547a5f0094600200f906000014"
    "400080520200001420008052705f0094"
    "600200f9f30b40f9fd7bc2a8c0035fd6"
    "fd7ba4a9f35301a9f55b02a9fd030091"
    "f30308aaf40303aa810500b5e9030191"
    "2a01805200e4006f200181ac4a050071"
    "c1ffff54082840f91589407909b48052"
    "bf0200713501951a169d407909908152"
    "df0200713601961a014540fde9030191"
    "0b0080522b0100b9350500b9360900b9"
    "21c100fc2c0080522c510039edfdff90"
    "ad053691ee030b2ace050e0bad090e8b"
    "ac0140b92c1d00b9298101916b050011"
    "7f0d00710bfeff54e00314aae1030191"
    "e283059163008052f076ff97405f0094"
    "600200f90400001440008052385f0094"
    "600200f9f55b42a9f35341a9fd7bdca8"
    "c0035fd6"
)

# (relocation r_offset, expected original addend, new addend)
VTABLE_REWRITES = [
    (0x6b2b8, 0x2bfac, 0x51928),  # getActiveConfig
    (0x6b2d0, 0x2c0a8, 0x51a10),  # getDisplayAttribute
    (0x6b2e0, 0x2c1ec, 0x519a0),  # getDisplayConfigs
    (0x6b368, 0x2c9ac, 0x51b04),  # setActiveConfig
    (0x6b370, 0x2c9f0, 0x51b50),  # setActiveConfigWithConstraints
    (0x6b378, 0x2ca70, 0x51bdc),  # setBootDisplayConfig
    (0x6b3f8, 0x2d0a4, 0x51c24),  # getDisplayConfigurations
]


def patch(path):
    data = bytearray(open(path, "rb").read())

    if data[TABLE_VA:TABLE_VA + len(EXPECTED_TABLE_STR)] != EXPECTED_TABLE_STR:
        raise SystemExit("unexpected rodata at table slot")
    if data[PATH_VA:PATH_VA + len(EXPECTED_PATH_STR)] != EXPECTED_PATH_STR:
        raise SystemExit("unexpected rodata at path slot")
    cave_off = CAVE_VA - TEXT_BIAS
    if data[cave_off:cave_off + len(EXPECTED_CAVE_HEAD)] != EXPECTED_CAVE_HEAD:
        raise SystemExit("unexpected code cave contents (already patched?)")
    if len(CAVE_BLOB) > CAVE_SIZE:
        raise SystemExit("cave blob too large")

    # 1. configuration table (overwrite old libunwind message + clear tail)
    old_len = len(EXPECTED_TABLE_STR)
    data[TABLE_VA:TABLE_VA + old_len] = CONFIG_TABLE + b"\x00" * (old_len - len(CONFIG_TABLE))

    # 2. sysfs path (overwrite old libunwind message + clear tail)
    old_len = len(EXPECTED_PATH_STR)
    if len(PARAM_PATH) > old_len:
        raise SystemExit("path too long for rodata slot")
    data[PATH_VA:PATH_VA + old_len] = PARAM_PATH + b"\x00" * (old_len - len(PARAM_PATH))

    # 3. code cave
    data[cave_off:cave_off + len(CAVE_BLOB)] = CAVE_BLOB

    # 4. rewrite vtable relocations in .rela.dyn
    rela_off = 0x20a0
    rela_size = 0xa998
    want = {off: (old, new) for off, old, new in VTABLE_REWRITES}
    seen = set()
    for pos in range(rela_off, rela_off + rela_size, 24):
        r_offset, r_info, r_addend = struct.unpack_from("<QQq", data, pos)
        if r_offset in want:
            old, new = want[r_offset]
            if r_addend != old:
                raise SystemExit(f"unexpected addend at reloc {r_offset:#x}: {r_addend:#x} != {old:#x}")
            struct.pack_into("<q", data, pos + 16, new)
            seen.add(r_offset)
    if seen != set(want):
        raise SystemExit(f"missing vtable relocations: {sorted(set(want) - seen)}")

    with open(path, "wb") as f:
        f.write(data)
    print(f"patched composer3-service refresh rates: {path}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: patch_composer3_rates.py <composer3-service>")
    patch(sys.argv[1])
