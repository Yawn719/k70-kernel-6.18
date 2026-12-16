#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the actual scheduler arithmetic on the host, without a device.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
bin=$(mktemp)
trap 'rm -f -- "$bin"' EXIT
{
cat <<'C'
#include <assert.h>
#include <limits.h>
#define min(a,b) ((a) < (b) ? (a) : (b))
#define clamp(a,l,h) ((a) < (l) ? (l) : min(a,h))
C
sed -n '/^#define WALT_MARGIN_MAX /p; /^static unsigned int walt_downshift_margin(/,/^}/p; /^static unsigned long walt_energy_budget(/,/^}/p' kernel/sched/fair.c
cat <<'C'
int main(void)
{
        assert(!walt_downshift_margin(16, 400, 0, 800, 800));
        assert(!walt_downshift_margin(16, 400, 600, 800, 0));
        assert(walt_downshift_margin(16, 400, 600, 800, 800) == 16);
        assert(walt_downshift_margin(16, 440, 600, 800, 800) == 24);
        assert(walt_downshift_margin(16, 480, 600, 800, 800) == 32);
        assert(walt_downshift_margin(16, 440, 600, 700, 800) == 21);
        for (unsigned int m = 0; m <= 64; m++) {
                unsigned int last = 0;
                for (unsigned long i = 0; i <= 1024; i++) {
                        unsigned int n = walt_downshift_margin(m, i, 600, 800, 800);
                        assert(n >= last && n <= 64 && n <= 2 * m);
                        last = n;
                        unsigned long d = ULONG_MAX - i;
                        assert(walt_energy_budget(d, m) == (__uint128_t)d * m / 256);
                        assert(walt_energy_budget(i, m) == i * m / 256);
                        assert(walt_energy_budget(d, 16) == d / 16);
                }
        }
}
C
} | "${HOSTCC:-cc}" -Wall -Wextra -Werror -std=gnu11 -x c - -o "$bin"
"$bin"
echo 'WALT margin and budget tests passed'
