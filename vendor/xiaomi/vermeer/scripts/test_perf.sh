#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the board's vote, placement and parsing logic with a simulated K70.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
bin=$(mktemp)
trap 'rm -f -- "$bin"' EXIT
{
cat <<'C'
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define WRITE_ONCE(x, y) ((x) = (y))
#define READ_ONCE(x) (x)
#define CONFIG_CPUSETS 1
#define nr_cpu_ids 8
#define cpu_present(n) ((n) < nr_cpu_ids)
#define FREQ_QOS_MAX_DEFAULT_VALUE INT_MAX
#define arch_scale_cpu_capacity(cpu) 377UL
#define max(a,b) ((a) > (b) ? (a) : (b))
struct task_struct { const char *group; bool leader; };
#define thread_group_leader(p) ((p)->leader)
#define task_cgroup(p, id) ((p)->group)
static int cgroup_name(const char *group, char *name, size_t len)
{
    if (strlen(group) >= len) return -E2BIG;
    strcpy(name, group);
    return strlen(group);
}
static int kstrtouint(char *s, int base, unsigned int *out)
{
    char *end;
    unsigned long v = strtoul(s, &end, base);
    if (s == end || *s == '-' || *end || v > UINT_MAX) return -EINVAL;
    *out = v;
    return 0;
}
static int boost_mode;
C
sed -n '
    /^static unsigned int votes/p
    /^static int update_boost(/,/^}/p
    /^unsigned long vermeer_boost_demand(/,/^}/p
    /^static int parse_limits(/,/^}/p
' drivers/platform/xiaomi/vermeer/perf.c
cat <<'C'
#define parse(s, upper) parse_limits((char[]){s}, upper, values)
int main(void)
{
    struct task_struct app = {"top-app", true}, bg = {"background", true};
    int values[8] = {0};
    assert(!parse("0:2016000 3:2803200 7:2956800 \n", false));
    assert(values[0] == 2016000 && values[3] == 2803200 && values[7] == 2956800);
    assert(!parse("3:0", false) && !values[3] && values[7] == 2956800);
    assert(!parse("0:0 7:4294967295", true) && values[0] == INT_MAX && values[7] == INT_MAX);
    assert(parse("0:0 8:100", false) < 0);
    assert(parse("7:4294967295", false) < 0);
    assert(parse("3:100:2", true) < 0 && parse("3", true) < 0);
    assert(parse("", false) < 0 && parse("7:-1", false) < 0);
    assert(!update_boost(3) && vermeer_boost_demand(&app, 0) == 377);
    app.leader = false;
    assert(!vermeer_boost_demand(&app, 0));
    assert(!update_boost(2) && !vermeer_boost_demand(&app, 0));
    assert(vermeer_boost_demand(&app, 1) == 377);
    assert(!update_boost(1) && !update_boost(1));
    assert(vermeer_boost_demand(&app, 0) == 377 && vermeer_boost_demand(&app, 550) == 550);
    assert(vermeer_boost_demand(&bg, 10) == 10);
    assert(update_boost(INT_MIN) < 0 && update_boost(4) < 0);
    assert(!update_boost(-1) && boost_mode == 1);
    assert(!update_boost(-1) && boost_mode == 2);
    assert(!update_boost(-2) && boost_mode == 3);
    assert(!update_boost(0) && !boost_mode && !update_boost(-3));
    assert(!vermeer_boost_demand(&app, 0));
}
C
} | "${HOSTCC:-cc}" -Wall -Wextra -Werror -std=gnu11 -x c - -o "$bin"
"$bin"
echo 'Vermeer perf HAL tests passed'
