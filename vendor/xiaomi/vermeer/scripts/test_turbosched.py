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

    def test_failed_vote_preserves_previous_hints(self):
        code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
struct hints { int count; };
static struct hints *active_hints;
static int error, freed, votes, hooks;
#define register_trace_android_rvh_select_task_rq_fair(fn,data) (++hooks, 0)
#define kfree(p) (++freed)
#define kfree_rcu(p,member) (++freed)
#define rcu_replace_pointer(dst,src,held) ({ struct hints *o = dst; dst = src; o; })
static int boost(unsigned ms) { votes++; return error; }
"""
        code += extract('metis.c', 'static int publish(', 'static struct miscdevice metis_dev;')
        run_c(code + r"""
int main(void)
{
    struct hints old = {1}, next = {2}, clear = {0};
    active_hints = &old;
    error = -5;
    assert(publish(&next, 40) == -5);
    assert(active_hints == &old && freed == 1 && hooks == 1);
    error = 0;
    assert(!publish(&next, 40));
    assert(active_hints == &next && freed == 2 && hooks == 1);
    assert(!publish(&clear, 0));
    assert(!active_hints && votes == 2 && freed == 4);
}
""")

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

    def test_abl_rm(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <libfdt.h>
#define __init
''' + extract('boot.c', 'static void __init vermeer_merge_rm', 'static int __init vermeer_merge_boot_params')
        run_c(code + r'''
int main(void)
{
    char outer[4096] __attribute__((aligned(8))), inner[4096] __attribute__((aligned(8)));
    for (int i = 0; i < 8; i++) {
        assert(!fdt_create_empty_tree(outer, sizeof(outer)));
        assert(!fdt_create_empty_tree(inner, sizeof(inner)));
        int n = fdt_add_subnode(outer, 0, "rm");
        fdt32_t reg[] = {0, cpu_to_fdt32(2), 0, cpu_to_fdt32(i == 3 ? 2 : 3)};
        fdt32_t ints[] = {0, cpu_to_fdt32(12), cpu_to_fdt32(4), 0,
                           cpu_to_fdt32(i == 4 ? 12 : 14), cpu_to_fdt32(1), 0, 0};
        if (i == 7) memmove(ints + 4, ints + 3, 3 * sizeof(*ints));
        if (i == 5) ints[0] = cpu_to_fdt32(1);
        if (i) assert(!fdt_setprop_string(outer,n,"compatible","qcom,resource-manager-1-0"));
        if (i != 1) assert(!fdt_setprop_empty(outer,n,"qcom,is-full-duplex"));
        if (i == 2) assert(!fdt_setprop_string(outer,n,"status","disabled"));
        assert(!fdt_setprop(outer,n,"reg",reg,sizeof(reg)));
        assert(!fdt_setprop(outer,n,"interrupts",ints,i == 7 ? 32 : 24));
        vermeer_merge_rm(inner, outer);
        int rm = fdt_path_offset(inner,"/hypervisor/resource-manager");
        if (i < 6) { assert(rm < 0); continue; }
        assert(rm >= 0 && !fdt_node_check_compatible(inner,rm,"gunyah-resource-manager"));
        int len;
        const fdt32_t *irq = fdt_getprop(inner,rm,"interrupts",&len);
        assert(irq && len == 32 && fdt32_to_cpu(irq[5]) == 14 && !irq[3] && !irq[7]);
        assert(!memcmp(reg,fdt_getprop(inner,rm,"reg",NULL),sizeof(reg)));
    }
}
''', fdt=True)

    def test_secure_guest_failures(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdlib.h>
struct device {};
struct gunyah_rm_hyp_resources {};
struct guest_image { bool assigned; };
static int legacy;
#define vermeer_legacy_rm() legacy
#define load_rm_guest(d,i) (assert((d) == &mock_device), (i)->assigned = scenario != PAS_INIT, \
                            scenario == AUTH || scenario == PAS_INIT ? -EACCES : 0)
#define release_rm_guest(i) (assert(legacy && (i)->assigned), ++stops, scenario == SHUTDOWN)
enum { PREPARING = 1, STARTING, ABANDONED };
enum { OK, ALLOC, PAS_INIT, AUTH, TIMEOUT, FAILED, RESOURCES, CANCEL, RESET, START, SHUTDOWN };
enum { GUEST_READY, GUEST_FAILED };
static int requested, result, guest_state, scenario, starts, stops, frees, registered, finished;
static struct device mock_device;
#define rm NULL
#define gunyah_rm_get(r) (&mock_device)
#define gunyah_rm_put(r) ((void)0)
#define gunyah_rm_notifier_register(r,b) (++registered,0)
#define gunyah_rm_notifier_unregister(r,b) (--registered)
#define alloc_legacy_vmid() (assert(legacy), scenario == ALLOC ? -EBUSY : 0)
#define gunyah_rm_alloc_vmid(r,v) (scenario == ALLOC ? -EBUSY : 0)
#define gunyah_rm_dealloc_vmid(r,v) (++frees, 0)
#define guest_phase(s) ((void)0)
#define guest_cleanup(s) ((void)0)
#define load_guest(d,p) (assert((d) == &mock_device), *(p) = scenario != PAS_INIT, \
                         scenario == AUTH || scenario == PAS_INIT ? -EACCES : 0)
#define wait_for_completion_timeout(c,t) (scenario != TIMEOUT)
#define READ_ONCE(v) (v)
#define atomic_read(p) (*(p))
#define atomic_cmpxchg(p,a,b) __sync_val_compare_and_swap(p,a,b)
#define gunyah_rm_get_hyp_resources(r,v,p) (scenario == RESOURCES ? -EBADMSG : 0)
#define kfree free
#define cpusys_wait_run() 0
#define cpusys_boot_complete(r) ((void)0)
#define set_time_base() do { if (scenario == CANCEL) requested = ABANDONED; if (scenario == RESET) guest_state = GUEST_FAILED; } while (0)
#define gunyah_rm_vm_start(r,v) (++starts, scenario == START ? -EIO : 0)
#define qcom_scm_pas_shutdown(p) (assert(!legacy), ++stops, scenario == SHUTDOWN)
#define pr_err(...) ((void)0)
#define pr_info(...) ((void)0)
#define complete(c) (++finished)
''' + extract('cpusys_vm.c', 'static int start_guest(', 'void cpusys_abandon(')
        run_c(code + r'''
int main(void)
{
    for (legacy = 0; legacy <= 1; legacy++)
    for (scenario = OK; scenario <= SHUTDOWN; scenario++) {
        guest_state = scenario == FAILED || scenario == SHUTDOWN ? GUEST_FAILED : GUEST_READY;
        requested = PREPARING;
        starts = stops = frees = finished = 0;
        start_guest(NULL);
        assert(registered == (legacy && scenario == OK) && finished == 1);
        registered = 0;
        assert((scenario == OK) == (result == 0));
        assert(starts == (scenario == OK || scenario == START));
        assert(stops == (scenario >= AUTH));
        assert(frees == (scenario >= PAS_INIT && scenario != SHUTDOWN));
    }
}
''')

        # Exercise the one-shot diagnostic after completion, with a retained VMID.
        run_c(r'''
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define WRITE_ONCE(v,x) ((v) = (x))
#define smp_store_release(p,v) (*(p) = (v))
static int queries, query_rc, shutdown_rc, dealloc_rc, signaled, reset_rc;
static void *guest_worker;
#define current ((void *)1)
static struct { unsigned id, error; } boot_reply, cleanup_reply;
#define query_guest_status() do { \
    assert(finished && signaled && !registered && !guest_worker && !frees); \
    assert(result == -EACCES && query_rc == -EINPROGRESS); \
    queries++; \
} while (0)
''' + code.replace('++finished', '++signaled').replace('++stops, scenario == SHUTDOWN',
                                                      '++stops, reset_rc') + r'''
int main(void)
{
    scenario = AUTH;
    for (int i = 0; i < 6; i++) {
        legacy = i != 0;
        requested = PREPARING;
        reset_rc = i == 1 ? 0 : -EOPNOTSUPP;
        boot_reply.id = i == 2 ? 0x56000009 : 0x5600000a;
        boot_reply.error = i == 3 ? 6 : 8;
        cleanup_reply.id = i == 4 ? 0 : 0x56000006;
        query_rc = shutdown_rc = -ENODATA;
        queries = finished = signaled = frees = 0;
        start_guest(NULL);
        assert(signaled == 1 && finished && result == -EACCES && !starts);
        assert(queries == (i == 5));
    }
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
static int boost(unsigned ms) { last_boost = ms; return 0; }
static int publish(struct hints *set, unsigned ms) { free(set); return ms ? boost(ms) : 0; }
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

    def test_legacy_rm_transport(self):
        source = (BOARD / 'gh_legacy.c').read_text()
        run_c(r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef uint64_t u64;
struct arm_smccc_res { u64 a0, a1, a2, a3; };
static struct arm_smccc_res uid, reply;
static int dt, hyp, calls, probes;
#define __init
#define vermeer_legacy_rm() dt
#define is_kernel_in_hyp_mode() hyp
#define arm_smccc_1_1_smc(fn,r) do { probes++; *(r) = uid; } while (0)
#define vermeer_gh_identify(a,b,c,d,r) do { calls++; *(r) = reply; } while (0)
#define vermeer_gh_send(cap,size,buf,flags,r) (*(r) = reply)
#define vermeer_gh_recv(cap,buf,size,flags,r) (*(r) = reply)
#define FIELD_GET(m,v) ((m) & (v))
#define GUNYAH_API_INFO_API_VERSION_MASK 0x3fff
#define GUNYAH_API_V1 1
#define GUNYAH_ERROR_ARG_SIZE 3
#define GUNYAH_ERROR_OK 0
#define pr_warn(...)
#define pr_info(...)
''' + source[source.index('static bool legacy_uid('):] + r'''
int main(void)
{
    bool ready = false;
    size_t len = 0;
    char buf[240] = {};
    assert(!vermeer_gh_probe() && !probes);
    dt = hyp = 1;
    assert(!vermeer_gh_probe() && !probes);
    hyp = 0;
    assert(!vermeer_gh_probe() && probes == 1 && !calls);
    uid = (struct arm_smccc_res){0x19bd54bd,0x0b37571b,0x946f609b,0x54539de6};
    reply.a0 = 2;
    assert(!vermeer_gh_probe() && calls == 1);
    reply.a0 = 0x4001;
    assert(vermeer_gh_probe() && calls == 2);
    reply = (struct arm_smccc_res){0,1,0};
    assert(!vermeer_gh_tx(1, 32, buf, 1, &ready) && ready);
    reply.a0 = 61;
    assert(vermeer_gh_tx(1, 32, buf, 1, &ready) == 61 && !ready);
    assert(vermeer_gh_rx(1, buf, 240, &len, &ready) == 61);
    reply = (struct arm_smccc_res){0,241,1};
    assert(vermeer_gh_rx(1, buf, 240, &len, &ready) == 3 && !len);
    reply.a1 = 240;
    assert(!vermeer_gh_rx(1, buf, 240, &len, &ready) && len == 240 && ready);
}
''')

    def test_guest_region_and_authentication(self):
        code = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#define __free(x)
#define SZ_4M 0x400000
#define CPUSYS_PAS 0x23
#define CPUSYS_MDT "cpusys_vm.mdt"
#define CPUSYS_BASE 0x80a00000
struct device {};
struct device_node {};
struct resource { unsigned long start, size; };
struct firmware {};
static struct device_node node;
static struct firmware image;
static struct resource region = {0x80a00000, SZ_4M};
static int available = 1, nomap = 1, bad_address, missing, mdt, auth, calls, releases;
#define of_find_node_by_path(p) (&node)
#define of_device_is_available(n) available
#define of_property_read_bool(n,k) (nomap && !strcmp(k, "no-map"))
#define of_address_to_resource(n,i,r) (*(r) = region, bad_address)
#define resource_size(r) ((r)->size)
#define request_firmware(f,n,d) (*(f) = &image, missing)
#define release_firmware(f) (assert((f) == &image), releases++)
#define memremap(a,s,t) (mapped = 1, &image)
static const char *stage;
static int mapped, published;
#define guest_phase(s) (stage = (s))
#define wmb() (published = 1)
#define memunmap(p) (mapped = 0)
struct qcom_scm_pas_metadata { int live; };
static int init_error, drops, guest_state;
enum { WAIT_READY = 1 };
#define atomic_set(p,v) (*(p) = (v))
#define qcom_mdt_pas_init(d,f,n,id,a,c) (assert((id) == 0x23 && (f) == &image), (c)->live = 1, init_error)
#define qcom_scm_pas_metadata_release(c) (assert((c)->live && mapped), (c)->live = 0, drops++)
#define qcom_mdt_load_no_init(d,f,n,b,a,s,c) (assert(metadata.live && *pas_initialized), mdt)
#define qcom_scm_pas_auth_and_reset(id) (assert((id) == 0x23 && mapped && published && metadata.live && guest_state == WAIT_READY), calls++, auth)
#define dev_err(...)
''' + extract('cpusys_vm.c', 'static bool guest_region(', 'static void set_time_base(')
        run_c(code + r'''
int main(void)
{
    bool initialized = false;
    available = 0;
    assert(load_guest(NULL, &initialized) == -ENODEV);
    available = 1;
    nomap = 0;
    assert(load_guest(NULL, &initialized) == -ENODEV);
    nomap = 1;
    bad_address = 1;
    assert(load_guest(NULL, &initialized) == -ENODEV);
    bad_address = 0;
    region.start++;
    assert(load_guest(NULL, &initialized) == -ENODEV);
    region.start--;
    region.size--;
    assert(load_guest(NULL, &initialized) == -ENODEV);
    region.size++;
    missing = -ENOENT;
    assert(load_guest(NULL, &initialized) == -ENOENT && !calls && !releases);
    assert(!strcmp(stage, "firmware"));
    missing = 0;
    init_error = -EIO;
    assert(load_guest(NULL, &initialized) == -EIO && !initialized && !calls && drops == 1);
    assert(!strcmp(stage, "pas_init") && !mapped);
    init_error = 0;
    mdt = -EINVAL;
    assert(load_guest(NULL, &initialized) == -EINVAL && !calls && releases == 2 && initialized && drops == 2);
    assert(!strcmp(stage, "mdt") && !mapped && !published);
    mdt = 0;
    auth = -EACCES;
    assert(load_guest(NULL, &initialized) == -EACCES && calls == 1 && releases == 3 && drops == 3);
    assert(!strcmp(stage, "auth") && !mapped);
    auth = 0;
    assert(!load_guest(NULL, &initialized) && calls == 2 && releases == 4 && drops == 4);
}
''')

    def test_guest_image_rpc_layout(self):
        # OS4 gh_rm_drv.ko memory lend, image configuration and authentication.
        # Check the serialized bytes, independently of the loader's mock calls.
        header = ROOT / 'drivers/virt/gunyah/rsc_mgr.h'
        rpc = header.with_name('rsc_mgr_rpc.c')
        run_c(r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16, __le16;
typedef uint32_t u32, __le32;
typedef uint64_t u64, __le64;
#define U32_MAX UINT32_MAX
#define U8_MAX UINT8_MAX
#define BIT(n) (1U << (n))
#define le32_to_cpu(x) (x)
#define flex_array_size(p,m,n) (sizeof((p)->m[0]) * (n))
#define struct_size(p,m,n) (sizeof(*(p)) + flex_array_size(p,m,n))
#define gunyah_rm_platform_pre_mem_share(r,p) 0
#define gunyah_rm_platform_post_mem_reclaim(r,p) abort()
#define gunyah_rm_mem_append(...) (abort(),-EINVAL)
#define gunyah_rm_mem_reclaim(...) abort()
#define __packed __attribute__((packed))
#define cpu_to_le16(x) (x)
#define cpu_to_le32(x) (x)
#define cpu_to_le64(x) (x)
#define kzalloc(n,f) calloc(1,n)
#define kfree free
#define pr_err(...) ((void)0)
''' + extract(ROOT / 'include/linux/gunyah.h', '#define GUNYAH_RM_ACL_X', 'enum gunyah_pagetable_access')
    + extract(rpc, '#define GUNYAH_RM_RPC_MEM_SHARE', '/* Message IDs: VM Management */')
    + extract(rpc, '/* Call: MEM_LEND, MEM_SHARE */', '/* Call: MEM_RELEASE */')
    + extract(header, '#define GUNYAH_MEM_HANDLE_INVAL', 'int gunyah_rm_notifier_register')
    + extract(header, 'enum gunyah_rm_vm_auth_mechanism {', 'int gunyah_rm_vm_authenticate(')
    + extract(rpc, '#define GUNYAH_RM_RPC_VM_AUTH_IMAGE', '#define GUNYAH_RM_RPC_VM_INIT')
    + extract(rpc, '/* Call: VM_AUTH_IMAGE */', '/* Call: VM_SET_BOOT_CONTEXT */')
    + extract('cpusys_vm.c', '#define CPUSYS_BASE', '#define CPUSYS_MDT') + r'''
static int calls;
static int gunyah_rm_call(struct gunyah_rm *rm, u32 id, const void *data, size_t len,
                          void **resp, size_t *size)
{
    static const unsigned char lend[40] = {
        [8] = 1, [12] = 50,0,7,0, [16] = 1,
        [20] = 0,0,0xa0,0x80, [28] = 0,0,0x40,0
    };
    static const unsigned char config[40] = {
        50,0, 1,0, 0x78,0x56,0x34,0x12, 0,0xb0,0x3f,0,
        [16] = 0x74,0x40
    };
    static const unsigned char auth[12] = {50,0, 1,0, 0,0,0,0, 35,0,0,0};
    if (++calls == 1) {
        assert(id == 0x51000012 && len == sizeof(lend));
        assert(!memcmp(data, lend, len));
        *size = sizeof(u32);
        *resp = malloc(*size);
        *(u32 *)*resp = 0x12345678;
        return 0;
    }
    if (calls == 2) {
        assert(id == 0x56000009 && len == sizeof(config));
        assert(!memcmp(data, config, len));
        return 0;
    }
    assert(id == 0x5600000a && len == sizeof(auth));
    assert(!memcmp(data, auth, len));
    *size = 0;
    *resp = NULL;
    return calls == 3 ? -EINVAL : 0;
}
''' + extract(rpc, 'int gunyah_rm_mem_share(', 'ALLOW_ERROR_INJECTION(gunyah_rm_mem_share')
    + extract(rpc, 'int gunyah_rm_vm_configure(', 'ALLOW_ERROR_INJECTION(gunyah_rm_vm_configure')
    + extract(rpc, 'int gunyah_rm_vm_authenticate(', 'ALLOW_ERROR_INJECTION(gunyah_rm_vm_authenticate') + r'''
int main(void)
{
    struct gunyah_rm_vm_authenticate_param_entry param = {
        .param_type = GUNYAH_VM_AUTH_PARAM_PAS_ID, .param = CPUSYS_PAS,
    };
    struct gunyah_rm_mem_acl_entry acl = {
        .vmid = CPUSYS_VMID, .perms = GUNYAH_RM_ACL_R | GUNYAH_RM_ACL_W | GUNYAH_RM_ACL_X,
    };
    struct gunyah_rm_mem_entry mem = { .phys_addr = CPUSYS_BASE, .size = 0x400000 };
    struct gunyah_rm_mem_parcel parcel = {
        .mem_type = GUNYAH_RM_MEM_TYPE_NORMAL, .mem_handle = GUNYAH_MEM_HANDLE_INVAL,
        .n_acl_entries = 1, .acl_entries = &acl, .n_mem_entries = 1, .mem_entries = &mem,
    };
    assert(!gunyah_rm_mem_share(NULL, &parcel));
    assert(!gunyah_rm_vm_configure(NULL, CPUSYS_VMID, GUNYAH_RM_VM_AUTH_QCOM_TRUSTED_VM,
                                   parcel.mem_handle, 0x3fb000, 16500, 0, 0));
    assert(gunyah_rm_vm_authenticate(NULL, CPUSYS_VMID, 1, &param) == -EINVAL);
    assert(!gunyah_rm_vm_authenticate(NULL, CPUSYS_VMID, 1, &param));
    assert(calls == 4);
}
''')

    def test_guest_reserved_vmid(self):
        code = r'''
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned int __le32;
#define CPUSYS_VMID 50
#define VM_ALLOC_VMID 0x56000001
#define cpu_to_le32(x) (x)
#define get_unaligned_le32(p) (*(__le32 *)(p))
#define guest_phase(s) assert(!strcmp(s, "vmid_reply"))
static int frees, error;
static size_t length;
static __le32 vmid;
#define kfree(p) do { frees += !!(p); free(p); } while (0)
#define gunyah_rm_call(r,id,q,n,p,s) alloc_reply(id,q,n,p,s)
static int alloc_reply(int id, __le32 *req, size_t n, void **p, size_t *size)
{
    assert(id == 0x56000001 && *req == 50 && n == 4);
    if (error) return error;
    *size = length;
    if (length) *p = memcpy(malloc(length), &vmid, length);
    return 0;
}
''' + extract('cpusys_vm.c', 'static int alloc_legacy_vmid(', 'static int start_guest(')
        run_c(code + r'''
int main(void)
{
    error = -EBUSY;
    assert(alloc_legacy_vmid() == error);
    error = 0;
    assert(!alloc_legacy_vmid() && !frees);
    length = 4;
    vmid = 50;
    assert(!alloc_legacy_vmid() && frees == 1);
    vmid = 49;
    assert(alloc_legacy_vmid() == -EPROTO && frees == 2);
    length = 1;
    assert(alloc_legacy_vmid() == -EPROTO && frees == 3);
}
''')

    def test_guest_split_mdt_layout(self):
        # Exercise the real MDT parser and loader without distributing OTA data.
        mdt = ROOT / 'drivers/soc/qcom/mdt_loader.c'
        header = ROOT / 'include/linux/soc/qcom/mdt_loader.h'
        loader = (extract(header, '#define QCOM_MDT_TYPE_MASK', 'struct device;')
                  + extract(mdt, 'static bool mdt_header_valid', '/**')
                  + extract(mdt, 'void *qcom_mdt_read_metadata', 'EXPORT_SYMBOL_GPL')
                  + extract(mdt, 'static bool qcom_mdt_bins_are_split', '/**')
                  + extract(mdt, 'int qcom_mdt_load_no_init', 'EXPORT_SYMBOL_GPL'))
        for kernel, host in [('hdr', 'Ehdr'), ('phdr', 'Phdr'), ('shdr', 'Shdr')]:
            loader = loader.replace('struct elf32_' + kernel, 'Elf32_' + host)
        run_c(r'''
#include <assert.h>
#include <elf.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define __free(fn) __attribute__((cleanup(free_name)))
static void free_name(char **ptr) { free(*ptr); }
#define size_add(a,b) ((a)+(b))
#define size_mul(a,b) ((a)*(b))
#define kstrdup(s,g) strdup(s)
#define kmalloc(n,g) malloc(n)
#define kfree free
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define ERR_PTR(x) ((void *)(intptr_t)(x))
#define PTR_ERR(x) ((intptr_t)(x))
#define BIT(n) (1U << (n))
#define dev_err(...) ((void)0)
#define PHYS_ADDR_MAX UINT64_MAX
#define guest_phase(...) ((void)0)
#define guest_metadata(...) ((void)0)
#define SZ_4M 0x400000
#define SZ_4K 4096
#define ALIGN(x,a) (((x)+(a)-1)&~((a)-1))
#define memremap(a,s,t) (assert((a)==0x80a00000 && (s)==SZ_4M), region)
#define memunmap(b) ((void)0)
#define wmb() ((void)0)
typedef uint64_t phys_addr_t;
struct device;
struct resource { phys_addr_t start; };
struct firmware { size_t size; const void *data; };
static unsigned char region[SZ_4M], expected[SZ_4M];
static struct {
    Elf32_Ehdr eh;
    Elf32_Phdr ph[4];
    unsigned char hashes[16320];
} image;
static const struct firmware mdt = {sizeof(image), &image};
#define request_firmware(f,n,d) (assert(!strcmp(n,"cpusys_vm.mdt")), *(f)=&mdt, 0)
#define release_firmware(f) ((void)0)
static int segments;
static bool truncated;
static int request_firmware_into_buf(const struct firmware **fw, const char *name,
                                     struct device *dev, void *ptr, size_t n)
{
    static struct firmware part;
    assert(++segments <= 2);
    assert(!strcmp(name, segments == 1 ? "cpusys_vm.b01" : "cpusys_vm.b02"));
    assert(n == (segments == 1 ? 0x7e000 : 0x120d));
    part.size = n - (truncated && segments == 2);
    memset(ptr, segments, part.size);
    *fw = &part;
    return 0;
}
''' + loader + extract('cpusys_vm.c', '#define CPUSYS_BASE', '#define VM_ALLOC_VMID')
      + extract('cpusys_vm.c', 'static int stage_image(', 'static int assign_image(') + r'''
int main(void)
{
    struct resource res = {0x80a00000};
    size_t off, len;
    memcpy(image.eh.e_ident, ELFMAG, SELFMAG);
    image.eh.e_phoff = sizeof(Elf32_Ehdr);
    image.eh.e_phentsize = sizeof(Elf32_Phdr);
    image.eh.e_phnum = 4;
    image.ph[0].p_filesz = 180;
    image.ph[1] = (Elf32_Phdr){ PT_LOAD, 0x200000, 0x80a00000, 0x80a00000,
                                0x7e000, 0x7e000, 6, 0x200000 };
    image.ph[2] = (Elf32_Phdr){ PT_LOAD, 0x400000, 0x80c00000, 0x80c00000,
                                0x120d, 0x120d, 6, 0x200000 };
    image.ph[3] = (Elf32_Phdr){ PT_NULL, 0x402000, 0, 0, 16320, 16320, 2 << 24, 4096 };
    memset(image.hashes, 0x73, sizeof(image.hashes));
    memset(region, 0xa5, sizeof(region));
    memset(expected, 1, 0x7e000);
    memset(expected + 0x200000, 2, 0x120d);
    memcpy(expected + 0x3fb000, &image, sizeof(image));
    assert(!stage_image(NULL, &res, &off, &len));
    assert(segments == 2 && off == 0x3fb000 && len == 16500);
    assert(!memcmp(region, expected, sizeof(region)));

    segments = 0;
    truncated = true;
    assert(stage_image(NULL, &res, &off, &len) == -EINVAL && segments == 2);
    segments = 0;
    truncated = false;
    /* The second segment's zero-fill would overwrite one byte of metadata. */
    image.ph[2].p_memsz = 0x1fb001;
    assert(stage_image(NULL, &res, &off, &len) == -EINVAL && segments == 1);
    return 0;
}
''')

    def test_guest_staged_readback(self):
        code = r'''
#include <assert.h>
#include <elf.h>
#include <string.h>
typedef unsigned char u8;
#define CPUSYS_BASE 0x80a00000
#define SZ_4M 4194304
#define SZ_2M 2097152
#define SZ_4K 4096
#define ALIGN(n,a) (((n)+(a)-1)&~((a)-1))
#define SHA384_DIGEST_SIZE 48
#define get_unaligned_le32(p) ((p)[0] | (p)[1]<<8 | (p)[2]<<16 | (p)[3]<<24)
static u8 region[SZ_4M], metadata[16500] __attribute__((aligned(4)));
static void sha384(const u8 *data, size_t size, u8 *digest)
{
    assert((data == metadata && size == 180) ||
           (data == region && size == 0x7e000) ||
           (data == region + SZ_2M && size == 0x120d));
    memset(digest, data[size-1], 48);
}
'''
        check = extract('cpusys_vm.c', 'static const char *check_staged_image', '#endif')
        check = check.replace('struct elf32_hdr', 'Elf32_Ehdr').replace('struct elf32_phdr', 'Elf32_Phdr')
        run_c(code + check + r'''
int main(void)
{
    Elf32_Ehdr *eh = (void *)metadata;
    Elf32_Phdr *ph = (void *)(eh + 1);
    u8 *copy = region + 0x3fb000;
    assert(!strcmp(check_staged_image(region, metadata, 1), "unknown"));
    eh->e_phoff = sizeof(*eh);
    eh->e_phnum = 4;
    eh->e_phentsize = sizeof(*ph);
    ph[0].p_filesz = 180;
    ph[1].p_paddr = CPUSYS_BASE;
    ph[1].p_filesz = 0x7e000;
    ph[2].p_paddr = CPUSYS_BASE + SZ_2M;
    ph[2].p_filesz = 0x120d;
    ph[3].p_filesz = 16320;
    metadata[184] = 7;
    memset(metadata + 180 + 512 + 48, 1, 48);
    memset(metadata + 180 + 512 + 96, 2, 48);
    memcpy(copy, metadata, sizeof(metadata));
#define CHECK(s) assert(!strcmp(check_staged_image(region, metadata, sizeof(metadata)), s))
    CHECK("b01");
    region[0x7dfff] = 1;
    CHECK("b02");
    region[SZ_2M + 0x120c] = 2;
    CHECK("match");
    copy[179] = 1;
    CHECK("metadata");
    metadata[179] = 1;
    CHECK("header");
    ph[2].p_paddr = 0xffffffff;
    memcpy(copy, metadata, sizeof(metadata));
    CHECK("unknown");
}
''')

    def test_guest_scm_owner_mask(self):
        source = (ROOT / 'drivers/firmware/qcom/qcom_scm.c').read_text()
        start = source.index('int qcom_scm_assign_mem(')
        run_c(r'''
#include <assert.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#define CONFIG_XIAOMI_VERMEER 1
typedef unsigned long long u64, phys_addr_t;
typedef unsigned int __le32;
typedef u64 __le64;
''' + extract(ROOT / 'drivers/firmware/qcom/qcom_scm.c',
              'struct qcom_scm_current_perm_info {', '/**') + r'''
struct qcom_scm_vmperm { int vmid, perm; };
#define hweight64 __builtin_popcountll
#define SZ_64 64
#define ALIGN(n,a) (((n)+(a)-1)&~((a)-1))
#define __free(x)
#define qcom_tzmem_alloc(pool,n,gfp) memset(malloc(n), 0xa5, n)
#define qcom_tzmem_to_phys(p) ((size_t)(p))
#define BITS_PER_TYPE(t) (sizeof(t)*8)
#define BIT(x) (1UL << (x))
#define cpu_to_le32(v) (v)
#define cpu_to_le64(v) (v)
#define ENOMEM 12
#define dev_err(...)
static int error, source, destinations;
static int assign(size_t m, size_t ms, size_t p, size_t ps, size_t t, size_t ts)
{
    const struct qcom_scm_mem_map_info *map = (void *)m;
    const struct qcom_scm_current_perm_info *dst = (void *)t;
    assert(ms == 16 && map->mem_addr == 0x80a00000 && map->mem_size == 0x400000);
    assert(ps == 4 && *(__le32 *)p == source);
    assert(sizeof(*dst) == 24 && ts == destinations * sizeof(*dst));
    for (size_t i = 0; i < ts / sizeof(*dst); i++) {
        assert(dst[i].vmid == (i ? 31 : source == 3 ? 50 : 3) && dst[i].perm == 7);
        assert(!dst[i].ctx && !dst[i].ctx_size && !dst[i].unused);
    }
    free((void *)p);
    return error;
}
#define __qcom_scm_assign_mem(d,m,ms,p,ps,t,ts) assign(m,ms,p,ps,t,ts)
''' + source[start:source.index('EXPORT_SYMBOL_GPL(qcom_scm_assign_mem)', start)] + r'''
int main(void)
{
    struct qcom_scm_vmperm dest[] = {{50,7},{31,7}};
    u64 owners = BIT(3);
    source = 3;
    destinations = 2;
    error = -5;
    assert(qcom_scm_assign_mem(0x80a00000, 0x400000, &owners, dest, 2) == -5 && owners == BIT(3));
    error = 0;
    assert(!qcom_scm_assign_mem(0x80a00000, 0x400000, &owners, dest, 2));
    assert(owners == (BIT(50) | BIT(31)));
    owners = BIT(3);
    destinations = 1;
    assert(!qcom_scm_assign_mem(0x80a00000, 0x400000, &owners, dest, 1));
    assert(owners == BIT(50));
    source = 50;
    dest[0].vmid = 3;
    assert(!qcom_scm_assign_mem(0x80a00000, 0x400000, &owners, dest, 1) && owners == BIT(3));
}
''')

    def test_legacy_guest_replies(self):
        mgr = ROOT / 'drivers/virt/gunyah'
        source = (mgr / 'rsc_mgr.c').read_text()
        start = source.index('static bool gunyah_rm_legacy_reply_valid(')
        ids = '\n'.join(line for line in (mgr / 'rsc_mgr.h').read_text().splitlines()
                        if line.startswith('#define GUNYAH_RM_RPC_'))
        run_c(r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
typedef unsigned int u32, __le32;
typedef unsigned long long __le64;
#define GUNYAH_MEM_HANDLE_INVAL 0xffffffffu
#define get_unaligned_le32(p) (*(const u32 *)(p))
''' + ids + '\n' + source[start:source.index('/* Only read-only', start)] + r'''
int main(void)
{
    u32 handle = 123;
    for (size_t n = 0; n <= 20; n++) {
        assert(gunyah_rm_legacy_reply_valid(0x51000012, &handle, n) == (n == 4));
        assert(!gunyah_rm_legacy_reply_valid(0x51000012, NULL, n));
        assert(gunyah_rm_legacy_reply_valid(0x56000009, &handle, n) == !n);
        assert(gunyah_rm_legacy_reply_valid(0x51000015, &handle, n) == !n);
        assert(gunyah_rm_legacy_reply_valid(5, &handle, n) == (n == 16));
        assert(!gunyah_rm_legacy_reply_valid(5, NULL, n));
        assert(gunyah_rm_legacy_reply_valid(0x56000017, &handle, n));
    }
    handle = GUNYAH_MEM_HANDLE_INVAL;
    assert(!gunyah_rm_legacy_reply_valid(0x51000012, &handle, 4));
}
''')

    def test_guest_status_timeout(self):
        source = (ROOT / 'drivers/virt/gunyah/rsc_mgr.c').read_text()
        start = source.index('static int gunyah_rm_wait_status(')
        run_c(r'''
#include <assert.h>
#include <errno.h>
#include <stddef.h>
struct gunyah_rm_message { struct { int seq; } reply; void *payload; };
struct gunyah_rm { struct gunyah_rm_message *active_rx_message; };
static int completed, disabled, pending, freed;
#define msecs_to_jiffies(t) (t)
#define wait_for_completion_timeout(c,t) (assert((t)==500), completed)
#define disable_irq(irq) (disabled++)
#define enable_irq(irq) (assert(disabled==1), disabled--)
#define xa_erase(x,s) (assert(disabled && (s)==7), __sync_lock_test_and_set(&pending,0))
#define kfree(p) (assert(disabled), freed++)
''' + source[start:source.index('/**', start)] + r'''
int main(void)
{
    struct gunyah_rm_message query = {{7}}, other = {{8}};
    struct gunyah_rm bus = {&query};
    completed = 1;
    assert(!gunyah_rm_wait_status(&bus,&query) && !disabled && !freed);
    completed = 0;
    bus.active_rx_message = NULL;
    assert(!gunyah_rm_wait_status(&bus,&query) && !disabled && !freed);
    pending = 1;
    bus.active_rx_message = &query;
    assert(gunyah_rm_wait_status(&bus,&query) == -ETIMEDOUT);
    assert(!disabled && !pending && !bus.active_rx_message && freed==1);
    pending = 1;
    bus.active_rx_message = &other;
    assert(gunyah_rm_wait_status(&bus,&query) == -ETIMEDOUT);
    assert(!disabled && !pending && bus.active_rx_message==&other && freed==2);
}
''')

    def test_rm_signed_guest(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned long long u64;
struct device {};
struct resource { unsigned long start; };
struct firmware {};
struct qcom_scm_vmperm { int vmid, perm; };
struct gunyah_rm_mem_acl_entry { int vmid, perms; };
struct gunyah_rm_mem_entry { u64 phys_addr, size; };
struct gunyah_rm_mem_parcel {
    int mem_type, mem_handle, n_acl_entries, n_mem_entries;
    struct gunyah_rm_mem_acl_entry *acl_entries;
    struct gunyah_rm_mem_entry *mem_entries;
};
struct gunyah_rm_vm_authenticate_param_entry { int param_type, param; };
#define CPUSYS_BASE 0x80a00000
#define CPUSYS_VMID 50
#define CPUSYS_PAS 35
#define SZ_4M 4194304
#define SZ_4K 4096
#define ALIGN(n,a) (((n)+(a)-1)&~((a)-1))
#define BIT_ULL(x) (1ULL << (x))
#define QCOM_SCM_VMID_HLOS 3
#define QCOM_SCM_PERM_RWX 7
#define GUNYAH_RM_ACL_R 4
#define GUNYAH_RM_ACL_W 2
#define GUNYAH_RM_ACL_X 1
#define GUNYAH_RM_MEM_TYPE_NORMAL 0
#define cpu_to_le16(x) (x)
#define cpu_to_le64(x) (x)
#define GUNYAH_MEM_HANDLE_INVAL -1
#define GUNYAH_RM_VM_AUTH_QCOM_TRUSTED_VM 1
#define GUNYAH_VM_AUTH_PARAM_PAS_ID 0
enum { PREPARING, WAIT_AUTH, WAIT_READY, WAIT_RESET, RESET_OK, GUEST_FAILED };
#define atomic_cmpxchg(p,a,b) __sync_val_compare_and_swap(p,a,b)
enum { OK, METADATA, ZERO, HUGE, OVERLAP, ASSIGN, LEND, BAD_LEND, LATE_LEND, CONFIGURE, BAD_CONFIG, LATE_CONFIG, CONFIG_FAIL_EVENT, AUTH, AUTH_FAIL_EVENT, INIT,
       RESET, TIMEOUT, FAILED, RECLAIM, RESTORE };
static int step, requested, guest_state, assigned, lent, configured, authenticated, mapped;
static unsigned char region[SZ_4M];
#define guest_phase(s) ((void)0)
#define guest_cleanup(s) ((void)0)
#define guest_metadata(o,l) assert((o) == 0x3fb000 && (l) == 16500)
#define IS_ENABLED(x) 0
#define atomic_read(p) (*(p))
#define atomic_set(p,v) (*(p) = (v))
#define guest_region(r) ((r)->start = CPUSYS_BASE, true)
#define request_firmware(f,n,d) (*(f) = NULL, 0)
#define release_firmware(f) assert((f) == NULL)
#define qcom_mdt_read_metadata(f,l,n,d) metadata_blob(l)
#define IS_ERR(p) (!(p))
#define PTR_ERR(p) (-EINVAL)
#define memremap(a,s,t) (mapped = 1, region)
#define memunmap(b) (mapped = 0)
#define wmb() assert(mapped)
#define kfree free
#define qcom_mdt_load_no_init(d,f,n,b,a,s,c) \
    (assert((s) == 0x3fb000 && region[0x3fb000] == 0x5a && !region[0]), \
     step == OVERLAP ? -EINVAL : 0)
static void *metadata_blob(size_t *len)
{
    *len = step == HUGE ? SZ_4M : step == ZERO ? 0 : 16500;
    return step == METADATA ? NULL : memset(malloc(*len + 1), 0x5a, *len + 1);
}
static int qcom_scm_assign_mem(u64 addr, size_t size, u64 *src, struct qcom_scm_vmperm *dst, int n)
{
    assert(!mapped && !lent && addr == CPUSYS_BASE && size == SZ_4M && n == 1);
    assert(dst->perm == 7 && dst->vmid == (assigned ? 3 : 50));
    assert(*src == BIT_ULL(assigned ? 50 : 3));
    if (step == (assigned ? RESTORE : ASSIGN)) return -EIO;
    *src = BIT_ULL(dst->vmid);
    assigned = !assigned;
    return 0;
}
static int lend(struct gunyah_rm_mem_parcel *p)
{
    assert(assigned && !lent && p->n_acl_entries == 1 && p->n_mem_entries == 1);
    assert(p->acl_entries->vmid == 50 && p->acl_entries->perms == 7);
    assert(p->mem_entries->phys_addr == CPUSYS_BASE && p->mem_entries->size == SZ_4M);
    assert(region[0x3fb000] == 0x5a && !region[SZ_4M-1] && !region[0x300000]);
    if (step == LEND) return -EIO;
    if (step == LATE_LEND) requested = 1;
    lent = 1;
    if (step == BAD_LEND) return -EPROTO;
    p->mem_handle = 123;
    return 0;
}
#define gunyah_rm_mem_share(r,p) lend(p)
#define gunyah_rm_vm_configure(r,v,a,h,o,l,x,y) (assert(lent && (h)==123 && (v)==50 && (a)==1 && \
    (o)==0x3fb000 && (l)==16500 && !(x) && !(y)), step==CONFIGURE ? -EIO : (configured=1,requested=step==LATE_CONFIG, \
    guest_state=step==CONFIG_FAIL_EVENT ? GUEST_FAILED : guest_state,step==BAD_CONFIG ? -EPROTO : 0))
#define gunyah_rm_vm_authenticate(r,v,n,a) (assert(configured && (n)==1 && (a)->param==35 && \
    !(a)->param_type), step==AUTH ? -EACCES : (authenticated=1, \
    guest_state=step==AUTH_FAIL_EVENT ? GUEST_FAILED : guest_state,0))
#define gunyah_rm_vm_init(r,v) (assert(authenticated && guest_state == WAIT_READY), step==INIT ? -EIO : 0)
#define gunyah_rm_vm_reset(r,v) (assert(configured && guest_state == WAIT_RESET), step==RESET ? -EIO : 0)
#define wait_for_completion_timeout(c,t) (guest_state=step==FAILED ? WAIT_RESET : RESET_OK, step!=TIMEOUT)
#define gunyah_rm_mem_reclaim(r,p) (assert(lent && (!configured || guest_state == RESET_OK)), \
    step==RECLAIM ? -EIO : (lent=0,0))
''' + extract('cpusys_vm.c', 'struct guest_image {', 'static int alloc_legacy_vmid(')
        run_c(code + r'''
int main(void)
{
    for (step = OK; step <= RESTORE; step++) {
        struct guest_image image = {};
        requested = PREPARING;
        assigned = lent = configured = authenticated = guest_state = 0;
        memset(region, 0xcc, sizeof(region));
        int rc = load_rm_guest(NULL, &image);
        if (step == LATE_LEND || step == LATE_CONFIG)
            assert(rc == -ECANCELED && configured == (step == LATE_CONFIG));
        assert(!mapped && (!rc == (step == OK || step >= RESET)));
        assert(authenticated == (step == OK || step >= AUTH_FAIL_EVENT));
        if (step == CONFIG_FAIL_EVENT || step == AUTH_FAIL_EVENT)
            assert(rc == -EIO && guest_state == GUEST_FAILED);
        if (step == BAD_LEND || step == BAD_CONFIG) assert(rc == -EPROTO);
        rc = release_rm_guest(&image);
        if (step == BAD_LEND) {
            assert(rc == -EPROTO && assigned && lent && !configured && !authenticated);
            continue;
        }
        assert((rc != 0) == (step >= RESET));
        assert(assigned == (step >= RESET));
        if (image.assigned) assert(image.owners == BIT_ULL(assigned ? 50 : 3));
        assert(lent == (step >= RESET && step < RESTORE));
    }
}
''')

    def test_cpusys_device(self):
        run_c(r'''
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <sys/ioctl.h>
struct file {};
struct inode {};
struct file_operations {
    long (*unlocked_ioctl)(struct file *, unsigned, unsigned long);
    int (*release)(struct inode *, struct file *);
};
struct miscdevice { int minor; char *name; const struct file_operations *fops; int mode; };
#define MISC_DYNAMIC_MINOR 255
#define misc_register(m) (assert((m)->mode == 0600 && !strcmp((m)->name,"gunyah")),0)
#define __user
#define copy_from_user(dst,src,n) ((src) ? (memcpy(dst,src,n),0) : 1)
static int uid, mock_fd, abandon, error, interrupted, launch;
#define uid_eq(a,b) (uid == 0)
#define anon_inode_getfd(n,ops,p,f) (assert((f) == (O_RDWR | O_CLOEXEC) && (ops)->unlocked_ioctl),mock_fd)
typedef int atomic_t;
#define ATOMIC_INIT(x) x
#define atomic_read(p) (*(p))
#define atomic_set(p,x) (*(p) = (x))
#define atomic_cmpxchg(p,a,b) __sync_val_compare_and_swap(p,a,b)
#define DECLARE_COMPLETION(c) int c
#define complete(c) (++*(c))
#define complete_all(c) (++*(c))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x) = (v))
#define cpusys_abandon() (++abandon)
#define wait_for_completion_timeout(p,t) wait_mock(p)
#define wait_for_completion_interruptible(p) (interrupted ? -EINTR : (assert(*(p)),0))
static int wait_mock(int *);
static int cpusys_prepare(void);
''' + (BOARD / 'cpusys_device.c').read_text().split('#include "cpusys_device.h"')[1] + r'''
#define VM(cmd,arg) vm_ioctl(NULL,cmd,(unsigned long)(arg))
#define RUN() vcpu_ioctl(NULL,GH_VCPU_RUN,0)
static char fw[16] = "cpusys_vm";
static int cpusys_prepare(void)
{
    if (error) cpusys_boot_complete(error);
    return 0;
}
static int wait_mock(int *gate)
{
    if (gate == &prepared && !error && !abandon) {
        assert(!transition(CREATED,LOADING));
        assert(transition(LOADING,PREPARED));
        complete(&prepared);
    }
    if (gate == &run && launch) {
        assert(VM(GH_GET_VCPUS,0) == 1);
        assert(VM(GH_CREATE_VCPU,1) == -EINVAL);
        mock_fd = -EMFILE;
        assert(VM(GH_CREATE_VCPU,0) == -EMFILE);
        mock_fd = 7;
        assert(VM(GH_CREATE_VCPU,0) == 7);
        assert(VM(GH_CREATE_VCPU,0) == -EAGAIN);
        vm_release(NULL,NULL);
        if (launch == 2) vcpu_release(NULL,NULL);
        else {
            interrupted = 1;
            assert(RUN() == -EINTR);
            interrupted = 0;
        }
    }
    return *gate;
}
int main(void)
{
    assert(!cpusys_device_register());
    assert(GH_CREATE_VM == 0xb201 && GH_SET_FW_NAME == 0x4010b241 &&
           GH_GET_VCPUS == 0xb243 && GH_CREATE_VCPU == 0xb240 && GH_VCPU_RUN == 0xb280);
    uid = 1;
    assert(control_ioctl(NULL,GH_CREATE_VM,0) == -EPERM);
    assert(VM(GH_SET_FW_NAME,fw) == -EPERM && RUN() == -EPERM);
    uid = 0;
    assert(control_ioctl(NULL,0,0) == -ENOTTY && VM(0,0) == -ENOTTY);
    mock_fd = -EMFILE;
    assert(control_ioctl(NULL,GH_CREATE_VM,0) == -EMFILE && state == FREE);
    mock_fd = 6;
    assert(control_ioctl(NULL,GH_CREATE_VM,0) == 6);
    assert(control_ioctl(NULL,GH_CREATE_VM,0) == -EBUSY);
    assert(VM(GH_GET_VCPUS,0) == -EAGAIN && VM(GH_CREATE_VCPU,0) == -EAGAIN);
    assert(VM(GH_SET_FW_NAME,0) == -EFAULT);
    fw[9] = 'x';
    assert(VM(GH_SET_FW_NAME,fw) == -EINVAL);
    fw[9] = 0;
    vm_release(NULL,NULL);
    assert(state == FREE);
    state = CREATED;
    error = -EINVAL;
    assert(VM(GH_SET_FW_NAME,fw) == -EINVAL && state == FAILED);
    assert(VM(GH_SET_FW_NAME,fw) == -EALREADY);
    state = CREATED;
    error = prepared = 0;
    abandon = 1;
    assert(VM(GH_SET_FW_NAME,fw) == -ETIMEDOUT && abandon == 2);
    assert(cpusys_wait_run() == -ECANCELED);
    abandon = 0;
    state = CREATED;
    assert(!VM(GH_SET_FW_NAME,fw));
    vm_release(NULL,NULL);
    assert(state == FAILED && run);
    for (launch = 0; launch <= 4; launch++) {
        state = LOADING;
        boot_error = prepared = run = stopped = 0;
        int rc = cpusys_wait_run();
        if (!launch || launch == 2) {
            assert(rc == -ECANCELED && state == FAILED);
            continue;
        }
        assert(!rc && state == RUN_REQUESTED && run == 1 && !stopped);
        if (launch >= 3) {
            cpusys_guest_exited();
            assert(state == EXIT_PENDING && !stopped);
        }
        cpusys_boot_complete(launch == 3 ? -EIO : 0);
        if (launch == 4) {
            assert(state == EXITED && stopped && !RUN());
            continue;
        }
        if (launch == 3) {
            assert(RUN() == -EIO && stopped);
            continue;
        }
        assert(state == RUNNING && !stopped);
        cpusys_guest_exited();
        assert(state == EXITED && stopped && !RUN() && run == 1);
    }
}
''')

    def test_guest_loader_registration(self):
        code = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#define EPROBE_DEFER 517
struct auxiliary_device { int dev; };
struct auxiliary_device_id {};
struct kobject {};
struct resource {};
static struct kobject dir_obj;
static int board, scm, valid, create_error, puts_count, files, legacy, misc;
#define vermeer_legacy_rm() legacy
#define cpusys_device_register() (misc++, create_error)
static void *rm, *platform_data;
#define of_machine_is_compatible(s) (board && !strcmp(s, "xiaomi,vermeer"))
#define qcom_scm_is_available() scm
#define guest_region(r) ((void)(r), valid)
#define dev_err_probe(dev,e,...) (e)
#define dev_get_platdata(d) platform_data
#define kobject_create_and_add(n,p) (!strcmp(n,"load_guestvm_cpusys_vm") ? &dir_obj : NULL)
#define sysfs_create_file(d,a) (assert((d) == &dir_obj), files++, create_error)
#define kobject_put(d) (puts_count++)
#define dev_info(...)
''' + extract('cpusys_vm.c', 'static int cpusys_probe(', 'static const struct auxiliary_device_id')
        run_c(code + r'''
int main(void)
{
    struct auxiliary_device dev = {};
    assert(cpusys_probe(&dev, NULL) == -ENODEV);
    board = 1;
    assert(cpusys_probe(&dev, NULL) == -EPROBE_DEFER);
    scm = 1;
    assert(cpusys_probe(&dev, NULL) == -EINVAL);
    valid = 1;
    assert(cpusys_probe(&dev, NULL) == -EINVAL && !files);
    platform_data = &dev;
    create_error = -ENOMEM;
    assert(cpusys_probe(&dev, NULL) == -ENOMEM && puts_count == 1);
    create_error = 0;
    assert(!cpusys_probe(&dev, NULL) && rm == &dev && files == 2 && puts_count == 1);
    legacy = 1;
    create_error = -EBUSY;
    assert(cpusys_probe(&dev, NULL) == -EBUSY && misc == 1 && files == 2 && puts_count == 2);
    create_error = 0;
    assert(!cpusys_probe(&dev, NULL) && misc == 2 && files == 2);
}
''')

    def test_guest_auth_log(self):
        code = r'''
#include <assert.h>
#include <libfdt.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32;
#define __init
#define __ro_after_init
#define __iomem
#define SZ_4K 4096
#define SZ_256K (256 * 1024)
#define IS_ALIGNED(a,b) (!((a) % (b)))
#define min_t(t,a,b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define kmalloc(n,f) malloc(n)
#define kfree_sensitive free
#include <errno.h>
typedef uint64_t u64;
struct gunyah_rm {};
static int log_ret;
static u64 reply_addr = 0x809ff000, reply_size = 4096;
static int gunyah_rm_get_log(struct gunyah_rm *rm, int id, u64 *addr, u64 *size)
{
    assert(!id);
    *addr = reply_addr;
    *size = reply_size;
    return log_ret;
}
static u32 data[1024];
static int mapped;
#define ioremap(a,n) (assert((a) == 0x809ff000 && (n) == sizeof(data)), mapped++, data)
#define iounmap(p) (assert((p) == data && mapped == 1), mapped--)
#define readl(p) (*(u32 *)(p))
static void memcpy_fromio(void *dst, const void *p, size_t n)
{
    assert(mapped && p >= (void *)(data + 2) && p + n <= (void *)(data + 1024));
    memcpy(dst, p, n);
}
''' + (BOARD / 'guest_log.c').read_text().split('#include "guest_log.h"')[1]
        run_c(code + r'''
static int hyp(void *tree, const char *name)
{
    assert(!fdt_create_empty_tree(tree, 4096));
    int parent = fdt_add_subnode(tree, 0, "reserved-memory");
    int n = fdt_add_subnode(tree, parent, name);
    fdt32_t reg[] = {0, cpu_to_fdt32(0x80000000), 0, cpu_to_fdt32(0xa00000)};
    assert(!fdt_setprop(tree, n, "reg", reg, sizeof(reg)));
    return n;
}
int main(void)
{
    char outer[4096] __attribute__((aligned(8))), inner[4096] __attribute__((aligned(8)));
    int a = hyp(outer, "gunyah_hyp_region@80000000");
    int b = hyp(inner, "hyp-region@80000000");
    assert(!fdt_setprop_empty(outer, a, "no-map"));
    int n = fdt_add_subnode(outer, 0, "tz-log");
    assert(!fdt_setprop_string(outer, n, "compatible", "qcom,tz-log"));
#define PROBE(s) do { vermeer_guest_log_init(outer, inner); vermeer_guest_log_begin(); \
    assert(!strcmp(vermeer_guest_log_end(), s) && !mapped); } while (0)
    PROBE("absent");
    assert(!fdt_setprop_u32(outer, n, "rmlog-address", 0xfffff000));
    PROBE("invalid");
    assert(!fdt_setprop_u32(outer, n, "rmlog-size", sizeof(data)));
    PROBE("outside");
    assert(!fdt_setprop_u32(outer, n, "rmlog-address", 0x809ff000));
    PROBE("outside");
    assert(!fdt_setprop_empty(inner, b, "no-map"));
    assert(!fdt_setprop_string(outer, n, "status", "disabled"));
    PROBE("invalid");
    assert(!fdt_delprop(outer, n, "status"));
    assert(!fdt_setprop_u32(outer, n, "rmlog-size", 8192));
    PROBE("outside");
    assert(!fdt_setprop_u32(outer, n, "rmlog-size", sizeof(data)));
    data[1] = sizeof(data);
    PROBE("header");
    data[0] = 0xdeadbeef;
    data[1] = 4;
    PROBE("quiet");
    vermeer_guest_log_begin();
    char *payload = (char *)(data + 2);
    memcpy(payload + 4, "pil_auth failed", 15);
    data[1] = 19;
    assert(!strcmp(vermeer_guest_log_end(), "pil") && !mapped);
    vermeer_guest_log_begin();
    data[1] = 22;
    assert(!strcmp(vermeer_guest_log_end(), "other") && !mapped);
    vermeer_guest_log_begin();
    data[1] = 0;
    assert(!strcmp(vermeer_guest_log_end(), "quiet") && !mapped);
    vermeer_guest_log_begin();
    data[1] = sizeof(data);
    assert(!strcmp(vermeer_guest_log_end(), "header") && !mapped);
    char msg[] = "abc\0Error: invalid dtb header at index 1";
    assert(!strcmp(classify_log(msg, sizeof(msg)-1), "dtb"));
#define QUERY(x) assert(!strcmp(vermeer_guest_log_query(NULL),x) && !mapped)
    hyp_reserved = false;
    QUERY("outside");
    hyp_reserved = true;
    log_ret = -EOPNOTSUPP;
    QUERY("unsupported");
    log_ret = -ETIMEDOUT;
    QUERY("timeout");
    log_ret = -EPROTO;
    QUERY("invalid");
    log_ret = 0;
    reply_addr += 1ULL << 32;
    QUERY("outside");
    reply_addr = 0x809ff000;
    reply_size = 8192;
    QUERY("outside");
    reply_size = 4096;
    QUERY("header");
    memset(data, 0, sizeof(data));
    data[1] = 256;
    data[0] = 256;
    QUERY("header");
    data[0] = 12;
    QUERY("unrelated");
    const char *line = "VM_AUTH_IMAGE: from:3 vmid:50 pil_auth failed: 1";
    size_t len = strlen(line);
    for (int pos = 0; pos < 256; pos++) {
        memset(payload, 0, 256);
        for (size_t i = 0; i < len; i++) payload[(pos+i)%256] = line[i];
        data[0] = (pos+len)%256;
        QUERY("pil");
    }
    char other[] = "VM_AUTH_IMAGE: from:3 vmid:500 pil_auth failed";
    assert(!strcmp(classify_ring(other, sizeof(other)-1), "unrelated"));
    char stale[] = "VM_AUTH_IMAGE: from:3 vmid:50 pil_auth failed VM_AUTH_IMAGE: from:3 vmid:49";
    assert(!strcmp(classify_ring(stale, sizeof(stale)-1), "unrelated"));
}
''', fdt=True)

    def test_guest_debug_status(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v) = (x))
#define smp_load_acquire(p) (*(p))
#define sysfs_emit(buf,...) snprintf(buf, 512, __VA_ARGS__)
typedef unsigned int u32;
struct task_struct { int id; };
static struct task_struct worker, other;
static struct task_struct *current = &worker;
struct kobject {};
struct kobj_attribute { int mode; void *store; };
#define __ATTR(n,m,r,w) {m,w}
static int result, completions;
typedef int atomic_t;
#define ATOMIC_INIT(v) (v)
#define atomic_read(p) (*(p))
#define atomic_set(p,v) (*(p) = (v))
#define atomic_cmpxchg(p,a,b) __sync_val_compare_and_swap(p,a,b)
#define complete(p) (++completions)
#define le16_to_cpu(v) (v)
#define CPUSYS_VMID 50
#define NOTIFY_DONE 0
#define GUNYAH_RM_NOTIFICATION_VM_STATUS 1
#define GUNYAH_RM_NOTIFICATION_VM_EXITED 2
#define cpusys_guest_exited() ((void)0)
enum { GUNYAH_RM_VM_STATUS_READY = 2, GUNYAH_RM_VM_STATUS_INIT_FAILED = 8,
       GUNYAH_RM_VM_STATUS_EXITED, GUNYAH_RM_VM_STATUS_RESETTING,
       GUNYAH_RM_VM_STATUS_RESET, GUNYAH_RM_VM_STATUS_RESET_FAILED };
struct notifier_block {};
struct gunyah_rm_vm_status_payload { int vmid, vm_status, os_status, app_status; };
struct gunyah_rm_vm_exited_payload { int vmid; };
#include <stdlib.h>
#define smp_store_release(p,v) (*(p) = (v))
typedef unsigned char u8;
typedef u32 __le32;
#define cpu_to_le32(x) (x)
#define get_unaligned_le16(p) ((p)[0] | ((p)[1] << 8))
#define kfree free
#define VERMEER_VM_GET_STATUS 0x56000017
static int log_calls;
#define vermeer_guest_log_query(r) (log_calls++, "unsupported")
#define rm NULL
static int mode;
static int gunyah_rm_call(void *bus, u32 id, u32 *req, size_t len, void **reply, size_t *size)
{
    assert(id == 0x56000017 && len == 4 && *req == 50);
    if (mode < 0) return mode;
    *size = mode;
    *reply = mode ? memcpy(malloc(mode), "\006\002\064\022\000", mode) : NULL;
    if (mode == 4 && log_calls) *(u8 *)*reply = 8;
    return 0;
}
''' + extract('cpusys_vm.c', 'enum guest_state', 'static struct notifier_block vm_nb')
        run_c(code + r'''
int main(void)
{
    char buf[512];
    struct gunyah_rm_vm_status_payload msg = {50, 2, 3, 65535};
    assert(boot_status.mode == 0400 && !boot_status.store);
    boot_status_show(NULL, NULL, buf);
    assert(strstr(buf, "stage=idle done=0") && strstr(buf, "vm_status=-1"));
    vermeer_guest_reply(1, 5, 0);
    assert(boot_reply.id == 0);
    guest_worker = current;
    readback = "match";
    guest_metadata(0x3fb000, 16500);
    guest_phase("auth");
    vermeer_guest_reply(0x56000009, 0, 0);
    vermeer_guest_reply(0x5600000a, 0, 4);
    boot_status_show(NULL, NULL, buf);
    assert(strstr(buf, "rpc=5600000a rm_error=00000000 reply_size=4"));
    vermeer_guest_reply(0x5600000a, 8, 0);
    current = &other;
    vermeer_guest_reply(0x5600000b, 0, 0);
    current = &worker;
    guest_cleanup("reset");
    vermeer_guest_reply(0x56000006, 0xffffffff, 0);
    boot_status_show(NULL, NULL, buf);
    assert(strstr(buf, "mdt_offset=3fb000 mdt_size=16500 rpc=5600000a rm_error=00000008 reply_size=0"));
    assert(strstr(buf, "cleanup=reset cleanup_rpc=56000006 cleanup_error=ffffffff cleanup_size=0 readback=match"));
    vm_event(NULL, 1, &msg);
    assert(!completions && vm_status == -1);
    for (mode = 0; mode <= 5; mode++) {
        query_guest_status();
        assert(query_rc == (mode == 4 ? 0 : -EPROTO));
        if (mode == 4) {
            boot_status_show(NULL, NULL, buf);
            assert(strstr(buf, "query_rc=0 query_vm=6 query_os=2 query_app=4660"));
        }
    }
    assert(!log_calls);
    mode = 4;
    log_calls = 1;
    query_guest_status();
    assert(log_calls == 1 && query_vm == 8);
    auth_log = "absent";
    query_guest_status();
    assert(log_calls == 2 && !strcmp(rm_log, "unsupported"));
    mode = -EOPNOTSUPP;
    query_guest_status();
    assert(query_rc == mode && boot_reply.error == 8 && cleanup_reply.error == 0xffffffff);
    guest_state = WAIT_AUTH;
    vm_event(NULL, 1, &msg);
    assert(!completions && guest_state == WAIT_AUTH && vm_status == 2);
    msg.vm_status = 8;
    vm_event(NULL, 1, &msg);
    msg.vm_status = 2;
    vm_event(NULL, 1, &msg);
    assert(!completions && guest_state == GUEST_FAILED && vm_status == 8);
    guest_state = WAIT_READY;
    msg.vmid++;
    vm_event(NULL, 1, &msg);
    msg.vmid--;
    vm_event(NULL, 0, &msg);
    assert(!completions);
    vm_event(NULL, 1, &msg);
    vm_event(NULL, 1, &msg);
    assert(completions == 1 && guest_state == GUEST_READY);
    msg.vm_status = 8;
    vm_event(NULL, 1, &msg);
    guest_phase("ready");
    msg.vm_status = 2;
    vm_event(NULL, 1, &msg);
    assert(completions == 2 && guest_state == GUEST_FAILED);
    guest_state = WAIT_RESET;
    vm_event(NULL, 1, &msg);
    assert(guest_state == WAIT_RESET && completions == 2);
    msg.vm_status = GUNYAH_RM_VM_STATUS_RESET;
    vm_event(NULL, 1, &msg);
    assert(guest_state == RESET_OK && completions == 3 && vm_status == 8);
    guest_state = WAIT_RESET;
    msg.vm_status = GUNYAH_RM_VM_STATUS_RESET_FAILED;
    vm_event(NULL, 1, &msg);
    assert(guest_state == GUEST_FAILED && completions == 4 && vm_status == 8);
    result = -EIO;
    writer_timeout = true;
    boot_status_show(NULL, NULL, buf);
    assert(strstr(buf, "stage=ready done=0") && !strstr(buf, "rc=-5 "));
    finished = true;
    shutdown_rc = dealloc_rc = 0;
    boot_status_show(NULL, NULL, buf);
    assert(strstr(buf, "stage=ready done=1 rc=-5 vm_status=8 writer_timeout=1"));
    assert(strstr(buf, "event_stage=auth os_status=3 app_status=65535 shutdown_rc=0 dealloc_rc=0"));
    for (int i = 8; i <= 12; i++) {
        guest_state = WAIT_READY;
        msg.vm_status = i;
        vm_event(NULL, 1, &msg);
        assert(guest_state == GUEST_FAILED && vm_status == i);
    }
    struct gunyah_rm_vm_exited_payload exit_msg = {49};
    guest_state = GUEST_READY;
    vm_event(NULL, GUNYAH_RM_NOTIFICATION_VM_EXITED, &exit_msg);
    assert(guest_state == GUEST_READY);
    exit_msg.vmid = 50;
    vm_event(NULL, GUNYAH_RM_NOTIFICATION_VM_EXITED, &exit_msg);
    assert(guest_state == GUEST_FAILED && vm_status == GUNYAH_RM_VM_STATUS_EXITED);
    assert(!os_status && !app_status);
}
''')
