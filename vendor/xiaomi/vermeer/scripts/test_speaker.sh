#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/../../../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
{
cat <<'C'
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
typedef short s16;
typedef long long s64;
#define ARRAY_SIZE(x) (sizeof(x) / sizeof(*(x)))
#define max(a, b) ((a) > (b) ? (a) : (b))
C
sed -n '/^struct vermeer_eq_state {/,/^};/p' include/sound/vermeer.h
sed -n '/^static const int eq/,/^void vermeer_process_pcm/{ /^void vermeer_process_pcm/!p; }' \
    drivers/platform/xiaomi/vermeer/audio.c
cat <<'C'
static void tone(int hz, double target, double balance)
{
    struct vermeer_eq_state state = {0};
    double power[2] = {0};

    for (int i = 0; i < 96000; i++) {
        s16 x = round(8192 * sin(2 * M_PI * hz * i / 48000));
        s16 frame[] = {x, x};

        tune_speakers(&state, frame, 1);
        if (i >= 48000)
            for (int ch = 0; ch < 2; ch++)
                power[ch] += frame[ch] * frame[ch];
    }
    assert(fabs(10 * log10(power[0] / (24000.0 * 8192 * 8192)) - target) < .1);
    assert(fabs(10 * log10(power[1] / power[0]) - balance) < .05);
}

int main(void)
{
    struct vermeer_eq_state a = {0}, b = {0};
    s16 block[2048], single[2048];

    tone(50, -16.59, 4.32);
    tone(150, -.32, 5.85);
    tone(180, 1.17, 5.89);
    tone(215, 1.53, 5.26);
    tone(285, .56, 4.64);
    tone(400, -.39, 4.40);
    tone(600, -.09, 4.28);
    tone(1000, .79, 4.22);
    tone(1200, .90, 4.22);
    tone(2000, -.17, 4.20);
    tone(3500, -2.81, 4.19);
    tone(8000, .87, 4.20);
    /* Repeated peaks must remain protected as the first hold expires. */
    struct vermeer_eq_state limiter = {0};
    for (int i = 0; i < 512; i++) {
        s16 pair[2];
        int x = i % 31 ? 1000 : 60000;
        limit_pair(&limiter, x, -x, pair);
        if (i < 32)
            assert(!pair[0] && !pair[1]);
        else if ((i - 32) % 31 == 0)
            assert(pair[0] >= 29198 && pair[0] <= 29200);
        assert(abs(pair[0] + pair[1]) <= 1);
    }
    for (int n = 0; n < 100; n++) {
        for (int i = 0; i < 2048; i++)
            block[i] = single[i] = rand() % 65536 - 32768;
        tune_speakers(&a, block, 1024);
        for (int i = 0; i < 2048; i += 2)
            tune_speakers(&b, single + i, 1);
        assert(!memcmp(block, single, sizeof(block)));
        for (int i = 0; i < 2048; i++)
            assert(abs(block[i]) <= 29200);
    }
}
C
} >"$tmp/test.c"
cc -O2 "$tmp/test.c" -lm -o "$tmp/test"
"$tmp/test"
echo 'Vermeer speaker EQ tests passed'
