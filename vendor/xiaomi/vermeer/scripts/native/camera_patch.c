// SPDX-License-Identifier: GPL-2.0-only
/* Host-side ARM64 binary patcher. Locations are discovered from instructions. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void fail(const char *s) { fprintf(stderr, "camera patch: %s\n", s); exit(1); }

static size_t find_one(const unsigned char *p, size_t n,
                       const unsigned char *needle, size_t m, size_t start)
{
    size_t found = SIZE_MAX, i;
    if (!m || start > n || m > n - start) fail("invalid pattern");
    for (i = start; i + m <= n; ++i)
        if (!memcmp(p + i, needle, m)) {
            if (found != SIZE_MAX) fail("ambiguous instruction pattern");
            found = i;
        }
    if (found == SIZE_MAX) fail("instruction pattern not found");
    return found;
}

static void put(unsigned char *p, size_t n, size_t at,
                const void *data, size_t len)
{
    if (at > n || len > n - at) fail("patch outside binary");
    memcpy(p + at, data, len);
}

static void patch_allocator(unsigned char *p, size_t n)
{
    static const unsigned char marker[] = {0xfb,0x03,0x70,0x37,0x09,0x60,0x83,0x52};
    static const unsigned char old_check[] = {
        0x7f,0xd8,0x00,0x71,0x60,0x00,0x00,0x54,0x7f,0x44,0x00,0x71,
        0x61,0x00,0x00,0x54,0x9f,0x02,0x00,0x39};
    static const unsigned char old_log[] =
        "K70SEC: protected allocation requested fmt=0x%x %dx%d usage=0x%llx";
    /* Both callers have the descriptor in x1. Keep the protected path and
     * mask 0x1b00 unchanged. isSupported uses the same mask shifted down
     * from w9 so bit 24 identifies its return paths. allocate has w9=0x1b00.
     * Reuse the removed log call and its unused string for code and literals.
     */
    static const uint32_t support[] = {
        0x52a36009, /* mov w9, #0x1b000000 */
        0x6a4940bf, /* tst w5, w9, lsr #16 */
        0x540000e0, /* b.eq supported */
        0x7100d87f, /* cmp w3, #0x36 (P010) */
        0x54ffb4a0, /* b.eq check */
    };
    static const uint32_t check[] = {
        0xf940482a, /* ldr x10, [x1, #144] (usage) */
        0x58f938eb, /* ldr x11, camera */
        0xeb0b015f, /* cmp x10, x11 */
        0x9274f94a, /* and x10, x10, #~0x800 (playback only) */
        0x58f938cb, /* ldr x11, playback */
        0xfa4b1144, /* ccmp x10, x11, #4, ne */
        0x54000060, /* b.eq accepted */
        0x37c04ae9, /* tbnz w9, #24, unsupported */
        0x17ffffe1, /* b reject_allocation */
        0x37c04ae9, /* accepted: tbnz w9, #24, supported; else allocate */
    };
    static const uint64_t usages[] = {0x10000040430322ULL, 0x10000020410300ULL};
    const uint32_t protected_path = 0x3770053b; /* tbnz w27, #14, allocate */
    const uint32_t p010 = 0x54000340; /* b.eq check */
    size_t base = find_one(p, n, marker, sizeof(marker), 0);
    size_t query = find_one(p, n, old_check, sizeof(old_check), base + 0x400);
    size_t literals = find_one(p, n, old_log, sizeof(old_log), 0) + 5;

    /* PC-relative branches and literals are specific to the pinned ELF. */
    if (base != 0x18684 || query != 0x19068 || literals != 0xbe20)
        fail("unexpected allocator layout");
    put(p, n, base, &protected_path, sizeof(protected_path));
    put(p, n, base + 0x14, &p010, sizeof(p010));
    put(p, n, base + 0x7c, check, sizeof(check));
    put(p, n, query - 12, support, sizeof(support));
    put(p, n, literals, usages, sizeof(usages));
}

static void patch_qnn(unsigned char *p, size_t n)
{
    /* Match B.NE, MOV w8, #1 and LDAXRB w9, [x21] together. */
    static const unsigned char old[] = {0x41,0x02,0x00,0x54,0xe8,0x03,0x00,0x32,0xa9,0xfe,0x5f,0x08};
    /* Skip the reopen path's identical unlock. Target the one after cleanup. */
    static const unsigned char target[] = {0xb7,0x08,0x00,0x94,0xbf,0xfe,0x9f,0x08};
    size_t at = find_one(p, n, old, sizeof(old), 0) + 4;
    size_t to = find_one(p, n, target, sizeof(target), at + 4) + 4;
    int64_t delta = (int64_t)to - (int64_t)at;
    uint32_t insn;
    if ((delta & 3) || delta <= 0 || delta / 4 > 0x03ffffff) fail("QNN branch target");
    insn = 0x14000000U | (uint32_t)(delta / 4);
    put(p, n, at, &insn, sizeof(insn));
}

static void patch_snpe(unsigned char *p, size_t n)
{
    static const unsigned char old[] = {0x08,0x20,0x01,0xf9};
    static const unsigned char fixed[] = {0x1f,0x20,0x01,0xf9};
    size_t i, count = 0;
    for (i = 0; i + sizeof(old) <= n; ++i)
        if (!memcmp(p + i, old, sizeof(old))) {
            put(p, n, i, fixed, sizeof(fixed));
            ++count;
        }
    if (count != 2) fail("expected two SNPE timeout stores");
}

static void patch_camera(unsigned char *p, size_t n)
{
    static const unsigned char marker[] = {0xe2,0x43,0x00,0x91,0xe0,0x03,0x16,0xaa,
        0x88,0xfe,0xff,0x97,0x00,0x01,0x00,0x35};
    static const unsigned char route[] = {
        0xc1,0x00,0x80,0x52,0xe1,0x33,0xb0,0x72,0xe2,0x43,0x00,0x91,0xe0,0x03,0x16,0xaa,
        0x87,0xfe,0xff,0x97,0xe0,0x00,0x00,0x35,0xe8,0x17,0x40,0xf9,0xa8,0x00,0x00,0xb4,
        0x08,0x01,0x40,0xb9,0x68,0x00,0x00,0x34,0x97,0x00,0x90,0x52,0x1f,0x20,0x03,0xd5};
    size_t at = find_one(p, n, marker, sizeof(marker), 0);
    if (at < 4 || at + sizeof(route) > n) fail("camera route boundary");
    put(p, n, at - 4, route, sizeof(route));
}

static void patch_sat_hdr(unsigned char *p, size_t n)
{
    static const unsigned char old[] = "\"FeatureMask\" : 502,";
    static const unsigned char fixed[] = "\"FeatureMask\" : 374,";
    size_t at = find_one(p, n, old, sizeof(old) - 1, 0);
    put(p, n, at, fixed, sizeof(fixed) - 1);
}

static void patch_offlinepostproc(unsigned char *p, size_t n)
{
    /* ChiOfflinePlugin::isEnabled() IdealRaw2Yuv case reads
     * xiaomi.supernight.enabled even when xiaomi.mivi.supernight.mode is 0,
     * enabling IdealRaw2YuvInstance0 on 1.5x/1.9x/2x YUV420 SR bursts.
     * Clear the loaded flag (mov w21, wzr) while keeping mivi.supernight.mode,
     * raw HDR, bokeh SN and AIUR checks intact.
     */
    static const unsigned char old[] = {
        0xa8,0x03,0x5e,0xf8,0x48,0x08,0x00,0xb4,0x15,0x01,0x40,0x39,
        0x48,0x00,0x00,0xf0,0x08,0xd5,0x41,0xf9,0xa9,0x02,0x1a,0x2a,
    };
    static const unsigned char fixed[] = {0xf5,0x03,0x1f,0x2a};
    size_t at = find_one(p, n, old, sizeof(old), 0);
    put(p, n, at + 8, fixed, sizeof(fixed));
}

int main(int argc, char **argv)
{
    FILE *f;
    unsigned char *p;
    long end;
    size_t n;
    if (argc != 4) fail("usage: camera-patch MODE INPUT OUTPUT");
    f = fopen(argv[2], "rb");
    if (!f || fseek(f, 0, SEEK_END) || (end = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET)) fail("read input");
    n = (size_t)end;
    p = malloc(n);
    if (!p || fread(p, 1, n, f) != n || fclose(f)) fail("read input");
    if (!strcmp(argv[1], "allocator")) patch_allocator(p, n);
    else if (!strcmp(argv[1], "qnn")) patch_qnn(p, n);
    else if (!strcmp(argv[1], "snpe")) patch_snpe(p, n);
    else if (!strcmp(argv[1], "camera")) patch_camera(p, n);
    else if (!strcmp(argv[1], "sat-hdr")) patch_sat_hdr(p, n);
    else if (!strcmp(argv[1], "offlinepostproc")) patch_offlinepostproc(p, n);
    else fail("unknown mode");
    f = fopen(argv[3], "wb");
    if (!f || fwrite(p, 1, n, f) != n || fclose(f)) fail("write output");
    free(p);
    return 0;
}
