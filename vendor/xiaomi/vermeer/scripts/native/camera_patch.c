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

static size_t find_after(const unsigned char *p, size_t n,
                         const unsigned char *needle, size_t m, size_t start)
{
    size_t i;
    if (!m || start > n || m > n - start) fail("invalid pattern");
    for (i = start; i + m <= n; ++i)
        if (!memcmp(p + i, needle, m)) return i;
    fail("instruction pattern not found");
    return 0;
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
    static const unsigned char branch[] = {
        0x09,0x01,0x00,0x58,0x7f,0x03,0x09,0xeb,0xe1,0xfc,0xff,0x54,
        0x07,0x00,0x00,0x14,0x89,0x00,0x00,0x58,0xbf,0x00,0x09,0xeb,
        0x01,0x4b,0x00,0x54,0x59,0x02,0x00,0x14};
    static const unsigned char first[] = {0x3b,0x05,0x70,0x37};
    static const unsigned char b1[] = {0x40,0x03,0x00,0x54};
    static const unsigned char b2_old[] = {0x7f,0xd8,0x00,0x71,0x60,0x00,0x00,0x54,
                                           0x7f,0x44,0x00,0x71,0x61,0x00,0x00,0x54,
                                           0x9f,0x02,0x00,0x39};
    static const unsigned char b2[] = {0x20,0xb5,0xff,0x54};
    uint64_t usage = 0x10000040430322ULL;
    size_t base = find_one(p, n, marker, sizeof(marker), 0);
    size_t check_at;
    put(p, n, base, first, sizeof(first));
    put(p, n, base + 0x14, b1, sizeof(b1));
    put(p, n, base + 0x7c, branch, sizeof(branch));
    put(p, n, base + 0x9c, &usage, sizeof(usage));
    check_at = find_one(p, n, b2_old, sizeof(b2_old), base + 0x400);
    put(p, n, check_at + 4, b2, sizeof(b2));
}

static void patch_qnn(unsigned char *p, size_t n)
{
    static const unsigned char old[] = {0xe8,0x03,0x00,0x32};
    static const unsigned char target[] = {0xbf,0xfe,0x9f,0x08};
    size_t at = find_one(p, n, old, sizeof(old), 0);
    size_t to = find_after(p, n, target, sizeof(target), at + 4);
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
    else fail("unknown mode");
    f = fopen(argv[3], "wb");
    if (!f || fwrite(p, 1, n, f) != n || fclose(f)) fail("write output");
    free(p);
    return 0;
}
