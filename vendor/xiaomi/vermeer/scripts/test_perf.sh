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
#define min(a,b) ((a) < (b) ? (a) : (b))
#define DIV_ROUND_UP(n,d) (((n) + (d) - 1) / (d))
static unsigned int migrate_up, migrate_down;
#define nr_cpu_ids 8
#define cpu_present(n) ((n) < nr_cpu_ids)
#define FREQ_QOS_MAX_DEFAULT_VALUE INT_MAX
#define arch_scale_cpu_capacity(cpu) 377UL
#define max(a,b) ((a) > (b) ? (a) : (b))
struct task_struct { const char *group; bool leader; };
#define vermeer_game_vip(p) false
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
#define NR_CPUS 8
#define HZ 100
#define TASK_COMM_LEN 16
#define FREQ_QOS_MIN_DEFAULT_VALUE 0
#define guard(lock) (void)
static int perf_lock;
#define __free(x) __attribute__((cleanup(drop_copy)))
static void drop_copy(char **s) { free(*s); }
#define kstrdup(s, flags) strdup(s)
#define for_each_present_cpu(i) for ((i) = 0; (i) < 8; (i)++)
#define time_before(a,b) ((a) < (b))
#define get_task_comm(s, t) strcpy(s, writer)
#define DECLARE_DELAYED_WORK(name, fn) bool name
#define delayed_work_pending(p) (*(p))
#define mod_delayed_work(q,p,d) do { assert((d) == 500); *(p) = true; } while (0)
static unsigned long jiffies;
static const char *writer = "PERFD-SERVER";
static struct { int pid; } server = {42}, *current = &server;
struct work_struct;
struct kobject;
struct kobj_attribute { int dummy; };
struct freq_qos_request { struct { int prio; } pnode; bool active; };
#define freq_qos_request_active(r) ((r)->active)
static int freq_qos_update_request(struct freq_qos_request *r, int v)
{
    r->pnode.prio = v;
    return 0;
}
#include <ctype.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#include <stdio.h>
#define PAGE_SIZE 4096
#define proc_first_pos_non_zero_ignore(pos,table) (*(pos) != 0)
struct ctl_table { void *data; int maxlen; };
static int strtoul_lenient(const char *s, char **end, unsigned int base, unsigned long *v)
{
    errno = 0;
    *v = strtoul(s, end, base);
    return -errno;
}
C
# Exercise the actual ACK vector parser, including partial writes and offsets.
sed -n '
    /^static void proc_skip_spaces(/,/^}/p
    /^#define TMPBUFLEN 22/,/^#undef TMPBUFLEN/p
    /^static void proc_put_char(/,/^}/p
    /^static int do_proc_dointvec_conv(/,/^}/p
    /^static const char proc_wspace_sep/p
    /^static int __do_proc_dointvec(/,/^}/p
    /^static int do_proc_dointvec(/,/^}/p
    /^int proc_dointvec(/,/^}/ { p; /^}/q; }
' kernel/sysctl.c
echo '#pragma GCC diagnostic pop'
sed -n '
    /^static int migration_handler(/,/^}/p
    /^static int set_migration(/,/^}/p
    /^unsigned long vermeer_fit_demand(/,/^}/p
    /^static unsigned int votes/p
    /^static bool release_pending/p
    /^struct perf_limit {/,/^static int policy_event(/{ /policy_event/!p; }
    /^static struct kobj_attribute cpu_min_freq, cpu_max_freq;/p
    /^static ssize_t limit_store(/,/^}/p
    /^static int update_boost(/,/^}/p
    /^unsigned long vermeer_boost_demand(/,/^}/p
    /^static int parse_limits(/,/^}/p
' drivers/platform/xiaomi/vermeer/perf.c
cat <<'C'
#define parse(s, upper) parse_limits((char[]){s}, upper, values)
#define vote(attr, s) assert(limit_store(NULL, &attr, s, strlen(s)) == (ssize_t)strlen(s))
static void test_launcher(void)
{
    for (int i = 0; i < 8; i++) {
        limits[i].req[0].active = limits[i].req[1].active = true;
        limits[i].req[1].pnode.prio = INT_MAX;
    }
    enum scenario { MATCH, OTHER_WRITER, NEW_THREAD, MAX_CAP, PRIME, BOOST, LATE,
                    NEW_FLOOR, NEW_BOOST, REQUEUED, END };
    for (enum scenario i = MATCH; i < END; i++) {
        writer = i == OTHER_WRITER ? "other" : "PERFD-SERVER";
        vote(cpu_min_freq, "0:1555200 1:1555200 2:1555200");
        assert(!release_pending);
        vote(cpu_min_freq, "3:1536000 4:1536000 5:1536000 6:1536000");
        if (i == NEW_THREAD) server.pid++;
        if (i == MAX_CAP) vote(cpu_max_freq, "7:2000000");
        if (i == PRIME) vote(cpu_min_freq, "7:500000");
        if (i == BOOST) assert(!update_boost(1));
        jiffies += i == LATE ? 200 : 72;
        vote(cpu_min_freq, "3:0 4:0 5:0 6:0");
        assert(release_pending == (i == MATCH || i >= NEW_FLOOR));
        if (i == NEW_FLOOR) vote(cpu_min_freq, "0:1555200");
        if (i == NEW_BOOST) assert(!update_boost(1));
        if (i != REQUEUED) launcher_work = false;
        release_launcher_floor(NULL);
        for (int cpu = 0; cpu < 3; cpu++)
            assert(limits[cpu].req[0].pnode.prio == (i == MATCH ? 0 : 1555200));
        assert(!update_boost(0));
        vote(cpu_max_freq, "7:0");
        vote(cpu_min_freq, "7:0");
    }
}
int main(void)
{
    test_launcher();
    struct ctl_table up = {.data = &migrate_up}, down = {.data = &migrate_down};
    char buf[32] = {};
    size_t len = sizeof(buf);
    loff_t pos = 0;
#define write_pair(table, s, off) migration_handler(&(table), 1, (char[]){s}, \
                                                    &(size_t){sizeof(s)-1}, &(loff_t){off})
    assert(!write_pair(up, "95 95\n", 0));
    assert(!write_pair(down, "85 85\n", 0));
    assert(!migration_handler(&up, 0, buf, &len, &pos));
    assert(len == 6 && !strcmp(buf, "95\t95\n"));
    assert(write_pair(up, "99", 0) < 0);
    assert(write_pair(up, "99 98 97", 0) < 0);
    assert(write_pair(up, "99 98", 1) < 0);
    assert(write_pair(up, "99 98\0", 0) < 0);
    assert(write_pair(up, "-1 98", 0) < 0);
    assert(write_pair(down, "75 0", 0) < 0);
    assert(set_migration(&migrate_up, 84, 90) < 0);
    assert(set_migration(&migrate_down, 75, 96) < 0);
    assert(set_migration(&migrate_down, 0, 80) < 0);
    assert(set_migration(&migrate_up, 95, 101) < 0);
    assert(migrate_down == 0x5555 && migrate_up == 0x5f5f);
    assert(!set_migration(&migrate_down, 85, 70));
    assert(!set_migration(&migrate_up, 95, 90));
    for (int prev = 0; prev < 8; ++prev)
        for (int cpu = 0; cpu < 8; ++cpu)
            for (unsigned long d = 0; d <= 1024; ++d) {
                unsigned long cap = cpu < 3 ? 377 : cpu < 7 ? 918 : 1024;
                unsigned long pct = cpu < 3 ? (prev < 3 ? 95 : 85) :
                                    cpu < 7 ? (prev < 7 ? 90 : 70) : 80;
                unsigned long fit = vermeer_fit_demand(d, cap, prev, cpu);
                assert((fit * 1280 < cap * 1024) == (d * 100 < cap * pct));
                if (!d || cpu == 7) assert(fit == d);
            }
    assert(vermeer_fit_demand(500, 0, 0, 0) == 500);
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
} | "${HOSTCC:-cc}" -Wall -Wextra -Werror -Wno-unused-parameter -std=gnu11 -x c - -o "$bin"
"$bin"
echo 'Vermeer perf HAL tests passed'
