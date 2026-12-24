#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the real log filter and renderer with synthetic printk records.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
bin=$(mktemp)
trap 'rm -f -- "$bin"' EXIT
src=drivers/platform/xiaomi/vermeer/bootscreen.c
{
cat <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint8_t u8;
typedef uint64_t u64;
typedef int64_t s64;
#define UTS_RELEASE "6.18.68-android17-6-4k-vermeer-v1"
#define NSEC_PER_SEC 1000000000ULL
#define NSEC_PER_MSEC 1000000ULL
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define strscpy(d, s) snprintf(d, sizeof(d), "%s", s)
#define scnprintf snprintf
static u64 ktime_get_boottime_ns(void) { return 5 * NSEC_PER_SEC; }
static void memset32(u32 *p, u32 color, int n) { while (n--) *p++ = color; }
static const struct { u8 data[4096]; } font_vga_8x16 = {{
C
sed -n '/^[[:space:]]*0x[0-9a-fA-F][0-9a-fA-F],/p' lib/fonts/font_8x16.c
cat <<'C'
}};
static const char *records[] = {
        "[    0.000000][    T0] Booting Linux on physical CPU 0x123456",
        "[    0.001234][    T0] Vermeer: using Vermeer board DTB",
        "[    0.567890][    T1] smp: Bringing up secondary CPUs ...",
        "[    0.789012][    T1] SMP: Total of 8 processors activated.",
        "[    1.000000][    T1] Run /init as init process",
        "[    1.002345][    T1] Vermeer: unknown Skyward fstab",
        "[    1.123456][    T1] Buffer I/O error on device private",
        "[ 1234.234567][    T1] init: Entering shutdown mode",
        "[ 1235.888000][    T1] init: sync() after umount took 12ms",
        "[ 1235.890000][    T1] init: Reboot ending, jumping to kernel",
        "Kernel command line: androidboot.serialno=private",
};
static bool kmsg_dump_get_line(unsigned int *i, bool syslog, char *buf, size_t size, size_t *len)
{
        assert(!syslog);
        if (*i == ARRAY_SIZE(records)) return false;
        *len = snprintf(buf, size, "%s", records[(*i)++]);
        return true;
}
C
sed -n '/^#define WIDTH/,/^struct boot_screen {/p' "$src"
echo 'unsigned int iter;'
sed -n '/struct boot_line lines\[/,/^static DECLARE_COMPLETION(/{ /^static DECLARE_COMPLETION(/!p; }' "$src"
cat <<'C'
int main(int argc, char **argv)
{
        enum { pitch = WIDTH + 32, size = pitch * HEIGHT };
        static u32 storage[size + 2];
        struct boot_screen s = {0};
        u32 *p = storage + 1;
        assert(collect(&s) && s.count == 7 && !collect(&s));
        assert(!strcmp(s.lines[0].text, "Booting Linux"));
        assert(s.lines[0].timed && !s.lines[0].stamp_ns && !s.lines[0].delta_ns);
        assert(!strcmp(s.lines[1].text, "Vermeer: using Vermeer board DTB"));
        assert(s.lines[1].timed && s.lines[1].stamp_ns == 1234000);
        assert(s.lines[1].delta_ns == 1234000);
        assert(s.lines[2].stamp_ns == 567890000 && s.lines[2].delta_ns == 566656000);
        assert(s.lines[6].state == FAILED);
        assert(!strstr(s.lines[6].text, "private"));
        memset(storage, 0xff, sizeof(storage));
        render(&s, p, pitch);
        assert(storage[0] == UINT32_MAX && storage[size + 1] == UINT32_MAX);
        for (int y = 0; y < HEIGHT; y++)
                for (int x = WIDTH; x < pitch; x++) assert(!p[y * pitch + x]);
        assert(p[341 * pitch + 72] == 0x59baff);
        assert(p[401 * pitch + 72] == 0x48dfa2);
        assert(p[641 * pitch + 72] == 0xffbb47);
        assert(p[701 * pitch + 72] == 0xff626b);
        if (argc >= 2) {
                FILE *f = fopen(argv[1], "wb");
                assert(f && fwrite(p, sizeof(*p), size, f) == size);
                fclose(f);
        }
        for (int i = 0; i < ROWS; i++) {
                s.iter = 0;
                assert(collect(&s));
        }
        render(&s, p, pitch);
        assert(p[(341 + (ROWS - 1) * 60) * pitch + 72] == 0xff626b);
        assert(storage[0] == UINT32_MAX && storage[size + 1] == UINT32_MAX);
        s = (struct boot_screen){.shutdown = true};
        assert(collect(&s) && s.count == 3);
        assert(!strcmp(s.lines[0].text, "Entering shutdown mode"));
        assert(s.lines[0].timed && s.lines[0].stamp_ns == 1234234567000ULL);
        assert(!s.lines[0].delta_ns && s.lines[1].delta_ns == 1653433000ULL);
        assert(s.lines[2].delta_ns == 2000000ULL);
        assert(s.lines[1].state == READY && s.lines[2].state == READY);
        render(&s, p, pitch);
        assert(p[341 * pitch + 72] == 0x59baff);
        if (argc == 3) {
                FILE *f = fopen(argv[2], "wb");
                assert(f && fwrite(p, sizeof(*p), size, f) == size);
                fclose(f);
        }
        assert(storage[0] == UINT32_MAX && storage[size + 1] == UINT32_MAX);
}
C
} | "${HOSTCC:-cc}" -std=gnu11 -Wall -Werror -x c - -o "$bin"
"$bin" "$@"
echo 'Vermeer boot screen tests passed'
