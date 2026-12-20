# SPDX-License-Identifier: GPL-2.0-only
"""OS4 parameter registration, hint lifetime and secured guest failure paths."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]
BOARD = ROOT / 'drivers/platform/xiaomi/vermeer'


def extract(name, start, end):
    text = (BOARD / name).read_text()
    first = text.index(start)
    return text[first:text.index(end, first)]


def run_c(body, fdt=False):
    args = ['cc', '-Wall', '-Werror']
    if fdt:
        lib = ROOT / 'scripts/dtc/libfdt'
        args += ['-I', lib, *[lib / (stem + '.c') for stem in
                 ('fdt', 'fdt_ro', 'fdt_rw', 'fdt_wip', 'fdt_empty_tree', 'fdt_sw')]]
    with tempfile.TemporaryDirectory() as temp:
        exe = Path(temp) / 'test'
        subprocess.run([*args, '-o', exe, '-x', 'c', '-'], input=body, text=True, check=True)
        subprocess.run([exe], check=True)


class TurboSchedTests(unittest.TestCase):
    def test_os402_init_paths(self):
        migt = extract('migt.c', 'static struct attribute *game_attrs', 'static const struct attribute_group')
        metis = extract('metis.c', 'static struct attribute *metis_attrs', 'static struct attribute *mist_attrs')
        mist = extract('metis.c', 'static struct attribute *mist_attrs', 'const struct attribute *vermeer_migt_aliases')
        aliases = extract('metis.c', 'const struct attribute *vermeer_migt_aliases', 'static int __init install_group')
        for name in ('force_reset_runtime force_stask_to_big fps_variance_ratio glk_fbreak_enable '
                     'glk_freq_limit_walt stask_candidate_num super_task_max_num target_delta').split():
            self.assertIn('&' + name + '.attr.attr', migt)
        for name in ('mi_freq_enable', 'mi_viptask'):
            self.assertIn('ATTR_PTR(' + name + ')', aliases)
        pairs = re.findall(r'PAIR_PTR\((\w+)\)', metis)
        self.assertEqual(set(pairs), set(('lclus_affinity_uidlist mclus_affinity_uidlist '
            'bclus_affinity_uidlist rebind_task_lit rebind_task_mid rebind_task_big '
            'mi_viptask_enqueue_boost mi_viptask_sched_priority mi_viptask_sched_lit_core').split()))
        for name in ('reset_clus_affinity_uidlist common_persist_vip_task clear_persist_vip_task '
                     'mi_lock_blocked_pid minor_window_app mi_viptask mi_boost_duration '
                     'mi_fboost_enable vip_link_enable is_break_enable').split():
            self.assertIn('ATTR_PTR(' + name + ')', metis)
        for name in ('dflt_bw_enable', 'dflt_lat_enable'):
            self.assertIn('ATTR_PTR(' + name + ')', mist)

    def test_hint_lifetime_and_input(self):
        code = r'''
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned long long u64;
struct rcu_head { int x; };
struct task_struct { unsigned pid, flags; u64 start_boottime; };
static struct task_struct a = {42, 0, 7}, b = {43, 0, 5};
static unsigned long jiffies = 100;
#define guard(x) noop
#define noop(...) do {} while(0)
#define current (&a)
#define PF_KTHREAD 1
#define same_thread_group(p,q) ((p) == (q))
#define find_task_by_vpid(n) ((n)==42 ? &a : (n)==43 ? &b : NULL)
#define task_pid_nr(p) ((p)->pid)
#define task_uid(p) 1000
#define __kuid_val(x) (x)
#define msecs_to_jiffies(x) (x)
#define time_before(x,y) ((long)((x)-(y)) < 0)
static int kstrtouint(char *s, int base, unsigned *value)
{
    char *end;
    unsigned long n = strtoul(s, &end, base);
    if (end == s || *end || n > UINT_MAX) return -1;
    *value = n;
    return 0;
}
'''
        code += extract('metis.c', '#define MAX_HINTS', 'static DEFINE_MUTEX')
        code += extract('metis.c', 'static bool live(', '/* Called under')
        code += extract('metis.c', 'static bool stale(', '/* Publish')
        code += extract('metis.c', 'static int parse_hint_list(', 'static ssize_t hint_store(')
        run_c(code + r'''
#define parse(kind,s) parse_hint_list(&set,kind,false,(char[]){s})
int main(void)
{
    struct hints set = {};
    assert(!parse(VIP,"42-20:43") && set.count == 2);
    assert(!stale(&set.items[0]));
    jiffies += 20;
    assert(stale(&set.items[0]) && !stale(&set.items[1]));
    b.start_boottime++;
    assert(stale(&set.items[1]));
    assert(!parse(VIP,"0") && !set.count);
    assert(parse(VIP,"42-5001") == -EINVAL);
    assert(parse(VIP,"42-") == -EINVAL);
    assert(parse(VIP,"99") == -ESRCH);
    assert(change_hint(&set, BOOST, 43, 20, false, true) == -EPERM);
    assert(!parse(UID_MID,"1000") && !parse(UID_BIG,"1000"));
    assert(set.count == 1 && set.items[0].type == UID_BIG);
    assert(!parse(RESET_UID,"1") && !set.count);
    for (int i = 1; i <= MAX_HINTS; i++)
        assert(!change_hint(&set, UID_LIT, i, 0, false, false));
    assert(parse(UID_BIG,"1000") == -ENOSPC);
}
''')

    def test_ioctl_abi(self):
        code = r'''
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
typedef int s32;
struct hints { int dummy; };
struct file {};
enum hint_type { BOOST, CLUSTER, TOKEN };
static unsigned caller_uid, boost_ms = 40, last_boost, last_ms, last_id;
static bool enabled, removed;
static enum hint_type last_type;
#define admin() (caller_uid == 1000)
#define __kuid_val(x) caller_uid
#define guard(x) noop
#define noop(...) ((void)0)
#define __user
#define copy_from_user(d,s,n) ((s) ? (memcpy(d,s,n),0) : 1)
#define task_pid_nr(p) 77
#define READ_ONCE(x) (x)
#define min_t(t,a,b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define MAX_BOOST_MS 5000
#define clone_hints() calloc(1,sizeof(struct hints))
#define kfree free
static int publish(struct hints *set) { free(set); return 0; }
static int boost(unsigned ms) { last_boost = ms; return 0; }
static int change_hint(struct hints *set, enum hint_type type, unsigned id,
                       unsigned ms, bool remove, bool own)
{
    if (own && id != 77) return -EPERM;
    last_id = id; last_ms = ms; last_type = type; removed = remove;
    return 0;
}
''' + extract('metis.c', 'struct boost_request {', 'static const struct file_operations metis_fops')
        run_c(code + r'''
int main(void)
{
    struct boost_request req = {42, INT_MAX};
    assert(metis_ioctl(NULL,0x5506,0) == -EPERM);
    caller_uid = 1000;
    assert(!metis_ioctl(NULL,0x5506,0) && !last_boost);
    enabled = true;
    assert(!metis_ioctl(NULL,0x5506,0) && last_boost == 40);
    assert(metis_ioctl(NULL,0x40085507,0) == -EFAULT);
    assert(metis_ioctl(NULL,0x40045507,0) == -ENOTTY);
    assert(!metis_ioctl(NULL,0x40085507,(unsigned long)&req));
    assert(last_type == BOOST && !last_ms && !removed && last_id == 42);
    req.ms = 7000;
    assert(!metis_ioctl(NULL,0x4008550c,(unsigned long)&req));
    assert(last_type == CLUSTER && last_ms == 5000 && last_boost == 40);
    assert(!metis_ioctl(NULL,0x4008550d,(unsigned long)&req) && removed);
    caller_uid = 1003;
    assert(metis_ioctl(NULL,0x40085507,(unsigned long)&req) == -EPERM);
    assert(!metis_ioctl(NULL,0x550f,0) && last_type == TOKEN && last_id == 77);
    assert(!metis_ioctl(NULL,0x5511,0) && removed);
}
''')

    def test_mist_expiry_and_failed_release(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stddef.h>
struct work_struct {};
static unsigned long jiffies, vote_end, delay;
static unsigned int freq[8], bw, latency, bw_enable = 1, lat_enable = 1;
static bool voting, release_pending, fail, vermeer_mi_freq_enable = true;
#define ddr 1
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v) = (x))
#define guard(x) noop
#define noop(...) ((void)0)
#define for_each_possible_cpu(i) for (i=0; i<8; i++)
#define freq_qos_request_active(p) true
#define freq_qos_update_request(p,v) (freq[cpu] = (v))
#define cpu_latency_qos_request_active(p) (*(p) != 0)
#define cpu_latency_qos_add_request(p,x) (*(p) = (x))
#define cpu_latency_qos_remove_request(p) (*(p) = 0)
#define pr_warn_ratelimited(...) ((void)0)
#define mod_delayed_work(w,q,d) (delay = (d))
#define msecs_to_jiffies(x) (x)
#define time_after_eq(a,b) ((a) >= (b))
#define time_before_eq(a,b) ((a) <= (b))
static int icc_set_bw(int path, unsigned avg, unsigned peak)
{
    if (fail) return -EIO;
    bw = peak;
    return 0;
}
''' + extract('metis.c', 'static int update_vote(', 'static int policy_event(')
        run_c(code + r'''
int main(void)
{
    assert(!boost(40) && voting && delay == 40 && latency == 100 && bw == 2929000);
    assert(freq[0] == 1324800 && freq[3] == 1785600 && freq[7] == 1708800);
    jiffies = 10;
    assert(!boost(5) && vote_end == 40);
    assert(!boost(50) && vote_end == 60);
    jiffies = 40;
    expire_vote(NULL);
    assert(voting);
    jiffies = 60;
    fail = true;
    expire_vote(NULL);
    assert(!voting && !latency && !freq[3] && release_pending && delay == 1000);
    assert(boost(1) == -EIO && !voting);
    fail = false;
    expire_vote(NULL);
    assert(!bw && !release_pending);
    bw_enable = lat_enable = vermeer_mi_freq_enable = 0;
    assert(!boost(40) && !latency && !freq[0] && !bw);
}
''')
