# SPDX-License-Identifier: GPL-2.0-only
"""Run the production RC0 and MHI transitions with host-side fault injection."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]

COMMON = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define READ_ONCE(x) (x)
#define smp_load_acquire(p) (*(p))
#define smp_store_release(p,v) (*(p)=(v))
#define irqs_disabled() false
#define EXPORT_SYMBOL_GPL(x)
"""

RC = r"""
typedef uint32_t u32;
struct device { int id; };
struct phy;
struct clk { int id; };
static struct device *owner;
static struct clk *votes[4];
static bool access_blocked, fault, verified, auto_handoff = true;
static int once, channel = 1, responses[4], calls[4], fail_clock, refs;
enum { DRV_ENABLE, DRV_SLEEP, DRV_WAKE, DRV_DISABLE };
#define __iomem
#define U32_MAX UINT32_MAX
#define PARF_CLKREQ_OVERRIDE 0
#define CLKREQ_ENABLE 2
#define CLKREQ_VALUE 8
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(*a))
#define guard(x) (void)
#define drv_lock channel
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define WRITE_ONCE(x,v) ((x)=(v))
#include <stdio.h>
#include <string.h>
static char logline[512], failure[512];
#define pr_info(fmt, ...) snprintf(strstr(fmt, "K70LinkFail:") ? failure : logline, \
                                   sizeof(logline), fmt, ##__VA_ARGS__)
static u32 generation, session, serial, ticket;
static bool acknowledged, armed, wake_seen, enable_first, probe_only, fast_asleep;
static bool keep_clocks;
static unsigned int keep_mask, keep_requested, votes_kept;
#define BIT(i) (1u << (i))
static struct phy *fast_phy;
#define vermeer_phy_votes(p,s) ((void)0)
static bool wrong_aux;
#define clk_is_match(a,b) (!wrong_aux)
#define __clk_get_enable_count(c) ((c)->id < 2 ? 2u : 1u)
#define lockdep_assert_held(x)
#define vermeer_pm_mark(x)
#define dev_err(...)
#define dev_info(d,...) do { if (0) printf(__VA_ARGS__); } while (0)
#define dev_dbg(...)
#define dev_warn(...)
typedef unsigned long long u64;
#define ktime_get_boottime_ns() ((u64)now * 1000)
typedef long long ktime_t;
static ktime_t now, ready_at, wake_at = -1;
static u32 ctrl, status = 256;
#define ktime_get() now
#define ktime_us_delta(a,b) ((a)-(b))
#define usleep_range(a,b) (now+=(b))
#define vermeer_mc_in_m3() true
#define pm_wakeup_pending() (wake_at >= 0 && now >= wake_at)
#define PARF_PM_CTRL 1
#define PARF_PM_STTS 2
#define PARF_IN_L1SS 256
#define PARF_REQ_NOT_ENTR_L1 32
static u32 mock_read(void *p) {
    if (probe_only && armed) assert(!access_blocked);
    switch ((uintptr_t)p & 3) {
    case 1: return ctrl;
    case 2: return now >= ready_at ? status : 0;
    default: return *(u32 *)p;
    }
}
static struct clk phy_votes[] = {{1}, {2}, {3}};
static unsigned dropped, restored;
#define vermeer_pcie_phy_clks(phy,a,b,c) \
    (*(a)=phy_votes, *(b)=phy_votes+1, *(c)=phy_votes+2, 0)
#define readl(p) mock_read(p)
#define writel(v,p) (*(u32 *)(p)=(v))
#define xchg(p,v) __atomic_exchange_n(p,v,__ATOMIC_RELAXED)
static int clk_prepare_enable(struct clk *clk) {
    if (fail_clock && clk == votes[0]) return -EIO;
    restored |= BIT(clk->id);
    ++refs;
    return 0;
}
#define clk_disable_unprepare(c) (dropped |= BIT((c)->id), --refs)
static int drv_send(int cmd, bool *submitted) {
    assert(access_blocked);
    ++calls[cmd];
    if (submitted) *submitted = responses[cmd] != -EBUSY;
    return responses[cmd];
}
"""

RC_TEST = r"""
int main(void) {
    struct device dev = {0};
    struct clk aux = {0};
    u32 id, reg = 0;
    ready_at = 400;
    assert(drv_link_ready(&reg, true, "pre", true) && now == 400);
    assert(strstr(logline, "first=0 stts=0x100"));
    ready_at = 2000;
    assert(!drv_link_ready(&reg, true, "enabled", false) && now == 400);
    assert(!drv_link_ready(&reg, false, "pre", true) && now == 400);
    assert(!drv_link_ready(&reg, true, "pre", true) && now == 1400);
    assert(strstr(logline, "reason=no-l1ss"));
    assert(strstr(failure, "sampled=1 l1ss=0"));
    wake_at = 1600;
    assert(!drv_link_ready(&reg, true, "pre", true) && now == 1600);
    assert(strstr(logline, "reason=wake"));
    wake_at = -1;
    ready_at = 1800;
    assert(drv_link_ready(&reg, true, "enabled", true) && now == 1800);
    ready_at = 5000;
    assert(!drv_link_ready(&reg, true, "enabled", true) && now == 2800);
    wake_at = 2900;
    assert(!drv_link_ready(&reg, true, "enabled", true) && now == 2900);
    wake_at = -1;
    ready_at = 0;
    channel = 0;
    assert(vermeer_drv_prepare(&id) == -EOPNOTSUPP);
    fault = true;
    assert(vermeer_drv_prepare(&id) == -EAGAIN);
    fault = false;
    channel = 1;
    assert(!vermeer_drv_wow_gate(false) && !vermeer_drv_wow_gate(true));
    assert(!vermeer_drv_prepare(&id) && !vermeer_drv_wow_gate(false));
    wake_at = 0;
    vermeer_drv_ack(id, 0x70);
    assert(strstr(logline, "ack=0 valid=0 wake_seen=1"));
    wake_at = -1;
    vermeer_drv_ack(id, 0x70);
    assert(vermeer_drv_wow_gate(true) == -EAGAIN);
    assert(vermeer_drv_validate(id, true) == -EAGAIN);
    vermeer_drv_finish(id);
    assert(!vermeer_drv_prepare(&id) && id && vermeer_drv_request() == id);
    assert(vermeer_drv_prepare(&id) == -EAGAIN);
    vermeer_drv_ack(id + 1, 0x70);
    assert(vermeer_drv_validate(id, true) < 0);
    vermeer_drv_ack(id, 0x60);
    assert(strstr(logline, "ack=0 valid=1 wake_seen=0"));
    assert(vermeer_drv_validate(id, false) < 0);
    vermeer_drv_ack(id, 0x70);
    assert(strstr(logline, "ack=1 valid=1 wake_seen=0"));
    vermeer_drv_ack(id + 1, 0x70);
    assert(strstr(logline, "ack=0 valid=0 wake_seen=0"));
    assert(!vermeer_drv_validate(id, false) && !vermeer_drv_armed());
    assert(!vermeer_drv_validate(id, true) && vermeer_drv_armed());
    wrong_aux = true;
    assert(vermeer_pcie_suspend(&dev, &reg, NULL, &aux) == -EAGAIN);
    assert(!calls[DRV_ENABLE] && !access_blocked && !dropped);
    wrong_aux = false;
    for (int i = 0; i < 5; i++) {
        ctrl = i == 0 ? 32 : i == 1 ? U32_MAX : 0;
        reg = i == 2 ? 2 : i == 3 ? U32_MAX : 0;
        status = i == 4 ? U32_MAX : 256;
        assert(!vermeer_pcie_suspend(&dev, &reg, NULL, &aux));
        assert(!calls[DRV_ENABLE] && !access_blocked && !owner && !refs);
        assert(strstr(logline, i == 0 ? "reason=l1-inhibit" :
                      i == 2 ? "reason=override" : "reason=invalid"));
    }
    status = 256;
    ++generation;
    assert(vermeer_pcie_suspend(&dev, &reg, NULL, &aux) == -EAGAIN);
    assert(!calls[DRV_ENABLE]);
    vermeer_drv_finish(id);
    assert(!vermeer_drv_armed() && !vermeer_drv_request());
    assert(!vermeer_drv_prepare(&id));
    vermeer_drv_ack(id, 0x70);
    assert(!vermeer_drv_validate(id, true));
    assert(!vermeer_pcie_suspend(&dev, &reg, NULL, &aux));
    assert(owner == &dev && calls[DRV_SLEEP] == 1 && vermeer_fast_handoff());
    reg = 0x10;
    ktime_t begin = now;
    assert(!vermeer_pcie_resume(&dev, &reg));
    assert(now - begin == 5000);
    reg = 0x20;
    assert(!vermeer_pcie_suspend(&dev, &reg, NULL, &aux));
    begin = now;
    assert(!vermeer_pcie_resume(&dev, &reg));
    assert(now - begin == 400);
    assert(calls[DRV_WAKE] == 2 && calls[DRV_DISABLE] == 3 && !refs);
    vermeer_drv_finish(id);
    keep_clocks = enable_first = true;
    assert(vermeer_drv_prepare(&id) == -EINVAL);
    keep_mask = 1;
    keep_clocks = false;
    assert(vermeer_drv_prepare(&id) == -EINVAL);
    enable_first = false;
    keep_clocks = true;
    assert(vermeer_drv_prepare(&id) == -EINVAL);
    keep_clocks = false;
    for (int mask = 0; mask <= 16; mask++)
    for (int i = 0; i < 3; i++) {
        fault = access_blocked = false;
        keep_clocks = mask == 16;
        keep_mask = mask & 15;
        unsigned expected = keep_clocks ? 15 : keep_mask;
        dropped = restored = 0;
        assert(!vermeer_drv_prepare(&id));
        keep_mask = 0;
        keep_clocks = false;
        vermeer_drv_ack(id, 0x70);
        assert(!vermeer_drv_validate(id, true));
        responses[DRV_SLEEP] = i == 1 ? -ETIMEDOUT : 0;
        responses[DRV_WAKE] = i == 2 ? -ETIMEDOUT : 0;
        int ret = vermeer_pcie_suspend(&dev, &reg, NULL, &aux);
        assert(vermeer_fast_handoff() == (i != 1));
        assert(votes_kept == expected && dropped == (15 ^ expected));
        assert(refs == (i == 1 ? 0 : __builtin_popcount(expected) - 4));
        if (i == 1) assert(ret == -ETIMEDOUT && !owner);
        else {
            assert(!ret && owner);
            assert(vermeer_pcie_resume(&dev, &reg) == responses[DRV_WAKE]);
        }
        assert(!vermeer_fast_handoff());
        assert(restored == dropped);
        assert(!refs && !owner && access_blocked == (i == 2));
        vermeer_drv_finish(id);
    }
    for (unsigned f = 0; f < 32; ++f) {
        u32 reg = 0;
        verified = true;
        fault = access_blocked = false;
        fail_clock = f & 2;
        responses[DRV_WAKE] = f & 1 ? -ETIMEDOUT : 0;
        responses[DRV_DISABLE] = f & 4 ? -EREMOTEIO : 0;
        responses[DRV_SLEEP] = f & 8 ? -ETIMEDOUT : 0;
        calls[DRV_DISABLE] = refs = 0;
        if (f & 16) {
            /* Override becomes inaccessible after SLEEP is submitted. */
            responses[DRV_SLEEP] = 0;
        }
        int r = vermeer_pcie_suspend(&dev, &reg, NULL, &aux);
        if (responses[DRV_SLEEP]) {
            assert(r == -ETIMEDOUT);
        } else {
            assert(!r && owner == &dev && !vermeer_pcie_clocks_restored());
            if (f & 16) reg = U32_MAX;
            r = vermeer_pcie_resume(&dev, &reg);
            assert(!!r == !!(f & 23));
        }
        assert(!owner && vermeer_pcie_clocks_restored() == !(f & 23));
        assert(calls[DRV_DISABLE] == !(f & 18));
        int before = refs;
        vermeer_pcie_resume(&dev, &reg);
        assert(refs == before && vermeer_pcie_clocks_restored() == !(f & 23));
    }
    for (int i = 0; i < 3; ++i) {
        u32 reg = 0;
        fault = access_blocked = false;
        calls[DRV_DISABLE] = 0;
        responses[DRV_ENABLE] = i ? -ETIMEDOUT : -EBUSY;
        responses[DRV_DISABLE] = i == 2 ? -ETIMEDOUT : 0;
        assert(vermeer_pcie_suspend(&dev, &reg, NULL, &aux) < 0);
        assert(calls[DRV_DISABLE] == !!i && access_blocked == (i == 2));
    }
    /* Active link, L1SS, invalid/inhibited/overridden, and wake pending.
     * Exercise the actual handshake and ensure no clock or SLEEP fallback.
     */
    for (unsigned state = 0; state < 6; ++state) {
        for (unsigned f = 0; f < 8; ++f) {
            fault = access_blocked = false;
            verified = f & 1;
            enable_first = true;
            refs = 0;
            memset(calls, 0, sizeof(calls));
            responses[DRV_ENABLE] = (int[]){0,-EBUSY,-ETIMEDOUT,-EREMOTEIO}[f & 3];
            responses[DRV_DISABLE] = f & 4 ? -ETIMEDOUT : 0;
            assert(!vermeer_drv_prepare(&id));
            enable_first = false; /* parameter changed after prepare */
            vermeer_drv_ack(id, 0x70);
            assert(!vermeer_drv_validate(id, true));
            reg = state == 4 ? 2 : 0;
            ctrl = state == 3 ? 32 : 0;
            status = state == 2 ? U32_MAX : state == 1 ? 256 : 0;
            wake_at = state == 5 ? now : -1;
            int r = vermeer_pcie_suspend(&dev, &reg, NULL, &aux);
            bool sent = state < 2 && (f & 3) != 1;
            assert(r < 0 && !owner && !refs && !calls[DRV_SLEEP] && !calls[DRV_WAKE]);
            assert(calls[DRV_ENABLE] == (state < 2) && calls[DRV_DISABLE] == sent);
            assert(access_blocked == (sent && (f & 4)));
            if (state < 2) assert(!verified && fault == !!f);
            if (state < 2 && !f) assert(r == -EAGAIN);
            vermeer_drv_finish(id);
            wake_at = -1;
            if (fault) assert(vermeer_drv_prepare(&id) == -EAGAIN);
        }
    }
    return 0;
}
"""

MHI = r"""
#define pr_info(...) do { if (0) printf(__VA_ARGS__); } while (0)
#include <stdio.h>
enum mhi_pm_state { MHI_PM_M0=4, MHI_PM_M2=8, MHI_PM_M3_ENTER=16, MHI_PM_M3=32 };
enum mhi_state { MHI_STATE_M0=2, MHI_STATE_M2=4, MHI_STATE_M3_FAST=6 };
enum mhi_ee_type { MHI_EE_AMSS=2, MHI_EE_RDDM=3 };
enum mhi_callback { MHI_CB_LPM_ENTER, MHI_CB_LPM_EXIT };
struct mhi_event { int task, data_type, offload_ev, cl_manage; };
struct mhi_chan { int mutex, mhi_dev; };
struct mhi_controller {
    int cntrl_dev, mhi_ctxt, bhi, total_ev_rings, pending_pkts, dev_wake;
    struct mhi_event *mhi_event;
    enum mhi_state dev_state;
    enum mhi_pm_state pm_state;
    enum mhi_ee_type ee;
    void (*wake_get)(struct mhi_controller *, bool);
    void (*wake_put)(struct mhi_controller *, bool);
};
static struct mhi_chan ch = {.mhi_dev=1};
static int locked, blocked, awake, replay, notify[2], mock_ee, busy_after_wait;
static enum mhi_pm_state fail;
#define MHI_ER_CTRL 1
#define in_interrupt() false
#define vermeer_pcie_is_kiwi_cnss(d) (d)
#define vermeer_pcie_rc0_blocked() blocked
#define vermeer_pcie_clocks_restored() true
#define list_for_each_entry(c,l,n) for (c=&ch;c;c=NULL)
#define mutex_lock(m) assert(!locked)
#define mutex_unlock(m)
#define mhi_notify(d,r) (++notify[r])
#define atomic_read(p) (*(p))
#define wait_event_timeout(...) do { if (busy_after_wait) ctrl->dev_wake++; } while (0)
#define MHI_PM_IN_ERROR_STATE(pm) ((pm)>=128)
#define tasklet_disable(t) do { assert(!locked); ++*(t); } while (0)
#define tasklet_enable(t) do { assert(!locked); --*(t); } while (0)
#define write_lock_irq(l) assert(++locked == 1)
#define write_unlock_irq(l) assert(--locked == 0)
#define read_lock_bh(l) write_lock_irq(l)
#define read_unlock_bh(l) write_unlock_irq(l)
#define mhi_irq_handler(n,e) assert(!(e)->task && !locked)
#define mhi_get_exec_env(c) mock_ee
#define mhi_pm_m0_transition(c) (++replay,0)
static void wake(struct mhi_controller *c, bool force) {
    assert(locked && force && c->pm_state == MHI_PM_M2);
    ++awake;
}
static enum mhi_pm_state mhi_tryset_pm_state(struct mhi_controller *c, enum mhi_pm_state p) {
    assert(locked);
    if (fail != p) c->pm_state = p;
    return c->pm_state;
}
"""

MHI_TEST = r"""
int main(void) {
    struct mhi_event ev = {.data_type=MHI_ER_CTRL};
    struct mhi_controller c = {.cntrl_dev=1,.mhi_ctxt=1,.bhi=1,.total_ev_rings=1,
        .mhi_event=&ev,.wake_get=wake,.wake_put=wake,.ee=MHI_EE_AMSS};
    for (int m2=0; m2<2; ++m2) {
        for (int i=0; i<12; ++i) {
            struct vermeer_mhi_snapshot s = {0};
            enum mhi_pm_state pm = m2 ? MHI_PM_M2 : MHI_PM_M0;
            enum mhi_state state = m2 ? MHI_STATE_M2 : MHI_STATE_M0;
            c.pm_state=pm; c.dev_state=state; c.dev_wake=0;
            c.pending_pkts = i==1;
            blocked = i==2;
            busy_after_wait = i==3;
            fail = i==4 ? MHI_PM_M3_ENTER : i==5 ? MHI_PM_M3 :
                   i==6 && m2 ? MHI_PM_M0 : 0;
            mock_ee = MHI_EE_AMSS;
            notify[0]=notify[1]=awake=replay=0;
            int r = vermeer_mhi_fast_suspend(&c,&s);
            assert(!locked && !ev.task);
            if (i==1 || i==2 || i==3 || fail) {
                assert(r<0 && !s.controller && c.pm_state==pm && c.dev_state==state);
                assert(!notify[0]);
                continue;
            }
            assert(!r && c.dev_state==MHI_STATE_M3_FAST && c.pm_state==MHI_PM_M3);
            assert(notify[0]==1 && vermeer_mhi_fast_suspend(&c,&s)<0);
            if (i==7) mock_ee=MHI_EE_RDDM;
            if (i==8) mock_ee=0;
            if (i==9) c.pm_state=128;
            if (i==10) blocked=1;
            if (i==11) c.dev_state=MHI_STATE_M0;
            r = vermeer_mhi_fast_resume(&c,&s);
            assert(!locked && !ev.task);
            if (i>=7) {
                assert(r<0 && !notify[1] && !replay && !awake);
                if (i==7) assert(r==-EHOSTDOWN);
            } else {
                assert(!r && !s.controller && notify[1]==1);
                assert(c.pm_state==pm && c.dev_state==state);
                assert(awake==2*m2 && replay==!m2);
            }
            assert(vermeer_mhi_fast_resume(&c,&s)<0);
        }
    }
    return 0;
}
"""


class FastPM(unittest.TestCase):
    def execute(self, source):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'pm'
            subprocess.run(['cc', '-std=gnu11', '-Wall', '-Werror', '-x', 'c',
                            '-', '-o', exe], input=COMMON + source, text=True, check=True)
            subprocess.run([exe], cwd=tmp, check=True)

    def test_vermeer_unmap_fallback(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/adsprpc_compat.c').read_text()
        policy = src[src.index('static int fastrpc_compat_mmap_fd('):
                     src.index('struct vermeer_adsprpc_file {')]
        self.execute(r"""
struct fastrpc_user { int unused; };
struct fastrpc_req_mmap { int fd, flags, size; };
struct fastrpc_req_munmap { int unused; };
#define ADSPRPC_MMAP_ADD_PAGES 4096
static bool absent;
static int result, fallback;
#define fastrpc_compat_map_pages(f,r) 42
#define fastrpc_compat_unmap_buffer(f,r,m) (*(m) = absent, result)
#define fastrpc_compat_unmap_pages(f,r) (++fallback, -EBUSY)
""" + policy + r"""
int main(void) {
    struct fastrpc_req_mmap req = { 4, ADSPRPC_MMAP_ADD_PAGES, 4096 };
    assert(fastrpc_compat_mmap_fd(NULL, &req) == 42);
    req.fd = 0;
    assert(fastrpc_compat_mmap_fd(NULL, &req) == -EINVAL);
    req.fd = 4; req.size = 0;
    assert(fastrpc_compat_mmap_fd(NULL, &req) == -EINVAL);
    req.size = 4096; req.flags = 0;
    assert(fastrpc_compat_mmap_fd(NULL, &req) == -EINVAL);
    for (int i = 0; i <= 128; i++) {
        result = -i;
        assert(fastrpc_compat_munmap(NULL, NULL) == result && !fallback);
    }
    absent = true;
    result = -EINVAL;
    assert(fastrpc_compat_munmap(NULL, NULL) == -EBUSY && fallback == 1);
}
""")

    def test_vermeer_gt9916_coordinates(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/gt9916.c').read_text()
        start = src.index('void vermeer_touch_contact(')
        contact = src[start:src.index('\n}', start) + 2]
        hdr = (ROOT / 'drivers/input/touchscreen/goodix_berlin_internal.h').read_text()
        start = hdr.index('struct vermeer_touch_frame {')
        frame = hdr[start:hdr.index('};', start) + 2]
        self.execute(r"""
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
struct goodix_berlin_core { struct { u32 max_x, max_y; } props; };
struct goodix_berlin_touch { u16 x, y, w; };
static unsigned px, py;
#define __le16_to_cpu(x) (x)
#define U8_MAX 255
#define clamp_t(t,v,l,h) ((v)<(l)?(l):((v)>(h)?(h):(v)))
#define touchscreen_report_pos(dev,p,x,y,b) do {px=(x);py=(y);} while (0)
#define input_report_abs(...) ((void)0)
""" + frame + contact + r"""
int main(void) {
    struct goodix_berlin_core cd = {{14399,31999}};
    for (int i = 0; i < 3; ++i) {
        int scale = ((int[]){1,10,16})[i];
        struct goodix_berlin_touch t = {720*scale,2882*scale,0};
        struct vermeer_touch_frame f = {};
        vermeer_touch_contact(&cd,&f,&t,3);
        assert(px == 7200 && py == 28820 && f.tap_id == 3);
        assert(f.fod_hit && f.fod_w == 50);
        t.x = 400; t.y = 500;
        vermeer_touch_contact(&cd,&f,&t,4);
        assert(f.fod_hit && f.fod_x == 720 && f.tap_id == 4);
    }
    struct goodix_berlin_touch t = {65535,65535,0};
    struct vermeer_touch_frame f = {};
    vermeer_touch_contact(&cd,&f,&t,0);
    assert(!f.fod_hit && f.tap_id == U8_MAX);
}
""")

    def test_vermeer_clock_ids(self):
        import re
        for name, count in [('cam', 41), ('video', 2), ('g', 17)]:
            board = (ROOT / f'drivers/platform/xiaomi/vermeer/{name}cc.c').read_text()
            common = (ROOT / f'drivers/clk/qcom/{name}cc-sm8550.c').read_text()
            ids = board.split('static const unsigned int ids[] = {', 1)[1].split('};', 1)[0]
            ids = re.findall(r'\b[A-Z][A-Z0-9_]+', ids)
            self.assertEqual(len(ids), count)
            self.assertEqual(len(set(ids)), count)
            for clock in ids:
                match = re.search(r'\[' + clock + r'\]\s*=\s*&(\w+)\.clkr,', common)
                self.assertIsNotNone(match, clock)
                if name != 'g':
                    self.assertIn('static struct clk_rcg2 ' + match[1] + ' = {', common)
            if name == 'g':
                self.assertTrue(set(re.findall(r'set_bit\((GCC_\w+),', board)) <= set(ids))
                self.assertTrue(set(re.findall(r'\{ "\w+", (GCC_\w+) \}', board)) <= set(ids))

    def test_vermeer_ipa_mux(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/ipa.c').read_text()
        body = src[src.index('static int ipa_modem_add_mux('):src.index('int vermeer_ipa_ioctl(')]
        self.execute(r"""
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint16_t u16;
struct net_device { int unused; };
static int checked, exists, created;
#define IFNAMSIZ 16
#define ASSERT_RTNL_NET(net) (++checked)
#define __dev_get_by_name(net, name) (exists)
#define PTR_ERR_OR_ZERO(dev) ((dev) ? -EBUSY : 0)
#define ipa_modem_data_format(dev) 3
static struct net_device *rmnet_create_vnd_link(struct net_device *dev, u16 mux,
                                                const char *name, u32 format)
{
    assert(checked && format == 3 && mux == 2);
    assert(!strcmp(name, created ? "rmnet_data2" : "rmnet_data1"));
    created++;
    return dev;
}
""" + body + r"""
int main(void) {
    struct net_device dev;
    exists = 1;
    assert(!ipa_modem_add_mux(&dev, 2) && !created && checked == 1);
    exists = 0;
    assert(ipa_modem_add_mux(&dev, 2) == -EBUSY);
    assert(ipa_modem_add_mux(&dev, 0x102) == -EBUSY);
    assert(created == 2 && checked == 3);
    return 0;
}
""")

    def test_vermeer_dma_window(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/smmu-window.c').read_text()
        body = src[src.index('int vermeer_smmu_window('):src.index('void vermeer_smmu_reserve(')]
        self.execute(r"""
#include <string.h>
typedef uint32_t u32;
typedef uint64_t u64;
struct device { int of_node; };
struct iommu_domain { struct { u64 aperture_start, aperture_end; } geometry; };
static bool match, vmid, pixel;
static u32 values[2];
#define of_machine_is_compatible(name) match
#define of_device_is_compatible(np,name) ((np) == 1)
#define of_property_match_string(np,key,val) (!pixel)
#define of_property_present(np,key) vmid
#define of_property_read_u32_array(np,key,pool,n) (memcpy(pool,values,sizeof(values)), 0)
#define min_t(t,a,b) ((a) < (b) ? (a) : (b))
#define SZ_4K 4096
#define IS_ALIGNED(v,a) (!((v) % (a)))
""" + body + r"""
int main(void) {
    struct device dev = {1};
    struct iommu_domain d = {{0, UINT32_MAX}};
    assert(!vermeer_smmu_window(&dev, &d));
    match = true;
    assert(vermeer_smmu_window(&dev, &d) == -EINVAL);
    values[0] = 0x60000000;
    values[1] = 4096;
    assert(vermeer_smmu_window(&dev, &d) == -EINVAL);
    vmid = true;
    values[0] = 0xfffff000;
    values[1] = 8192;
    assert(vermeer_smmu_window(&dev, &d) == -EINVAL);
    values[0] = 1;
    assert(vermeer_smmu_window(&dev, &d) == -EINVAL);
    assert(!d.geometry.aperture_start && d.geometry.aperture_end == UINT32_MAX);
    values[0] = 4096;
    values[1] = 0x70000000;
    pixel = true;
    vmid = false;
    assert(!vermeer_smmu_window(&dev, &d) && d.geometry.aperture_end == 0x70000fff);
    pixel = false;
    assert(!vermeer_smmu_window(&dev, &d) && d.geometry.aperture_end == 0x5fffffff);
    return 0;
}
""")

    def test_sde_secure_planes(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/sde.c').read_text()
        code = src[src.index('int vermeer_sde_camera_iova('):src.index('void vermeer_sde_bind(')]
        self.execute(r"""
typedef uint64_t u64, phys_addr_t;
struct dma_buf { bool secure, camera; u64 phys; };
struct dma_buf_attachment { struct dma_buf *dmabuf; };
struct drm_gem_object { struct dma_buf_attachment *import_attach; u64 size; };
#define k70_dmabuf_is_secure(b) ((b)->secure)
#define k70_dmabuf_is_secure_cam(b) ((b)->camera)
#define k70_dmabuf_secure_phys(b) ((b)->phys)
#define BIT_ULL(n) (1ULL << (n))
""" + code + r"""
int main(void)
{
    struct dma_buf a = { true, true, 0xfffff000 }, b = { true, true, 4096 };
    struct dma_buf_attachment aa = { &a }, ab = { &b };
    struct drm_gem_object x = { &aa, 4096 }, y = { &ab, 8192 };
    struct drm_gem_object *planes[] = { &x, &y };
    u64 addr[2] = {};
    bool secure = false, camera = false;
    assert(!vermeer_sde_check_planes(planes, 2, &secure, &camera) && secure && camera);
    assert(!vermeer_sde_camera_iova(planes, 2, addr));
    assert(addr[0] == a.phys && addr[1] == b.phys);
    x.size++;
    assert(vermeer_sde_camera_iova(planes, 2, addr) == -ERANGE);
    a.phys = UINT64_MAX - 4095;
    assert(vermeer_sde_check_planes(planes, 2, &secure, &camera) == -ERANGE);
    a.phys = 0;
    assert(vermeer_sde_camera_iova(planes, 2, NULL) == -ERANGE);
    b.camera = false;
    assert(vermeer_sde_check_planes(planes, 2, &secure, &camera) == -EACCES);
    a.camera = false;
    assert(!vermeer_sde_check_planes(planes, 2, &secure, &camera) && secure && !camera);
    y.import_attach = NULL;
    assert(vermeer_sde_check_planes(planes, 2, &secure, &camera) == -EACCES);
    x.import_attach = NULL;
    assert(!vermeer_sde_check_planes(planes, 2, &secure, &camera) && !secure && !camera);
    return 0;
}
""")

    def test_usb_session_suspend_abort(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/usb-session.c').read_text()
        code = src[src.index('bool vermeer_usb_veto('):]
        self.execute(r"""
struct vermeer_usb_session { bool ws; unsigned int irq; };
struct device { bool active; };
static int pm_suspend_target_state, holds, arms, disarms, wakeups, paths, error;
static bool online;
#define PM_SUSPEND_TO_IDLE 1
#define CONFIG_PM_SLEEP 1
#define vermeer_usb_online(s) online
#define vermeer_usb_hold(s) (++holds)
#define pm_runtime_active(d) ((d)->active)
#define enable_irq_wake(i) (++arms, error)
#define disable_irq_wake(i) (assert((i)==42), ++disarms, error)
#define dev_err_probe(d,r,...) (r)
#define device_set_wakeup_path(d) (++paths)
#define pm_wakeup_irq() 42
#define __pm_wakeup_event(s,t) (assert((t)==1000), ++wakeups)
""" + code + r"""
int main(void)
{
    struct vermeer_usb_session s = { .ws = true };
    struct device d = {};
    assert(!vermeer_usb_veto(&s));
    online = true;
    assert(vermeer_usb_veto(&s) && holds == 1);
    pm_suspend_target_state = PM_SUSPEND_TO_IDLE;
    assert(!vermeer_usb_veto(&s));
    assert(vermeer_usb_suspend(&s, &d, false, 42) == -EBUSY);
    d.active = true;
    assert(vermeer_usb_suspend(&s, &d, true, 42) == -EBUSY);
    assert(vermeer_usb_suspend(&s, &d, false, -1) == -EBUSY && !arms);
    error = -EIO;
    assert(vermeer_usb_suspend(&s, &d, false, 42) == error && !s.irq && !paths);
    error = 0;
    assert(!vermeer_usb_suspend(&s, &d, false, 42) && s.irq == 42 && paths == 1);
    assert(!vermeer_usb_resume(&s) && !s.irq && disarms == 1 && wakeups == 1);
    online = false;
    assert(!vermeer_usb_suspend(&s, &d, false, 42) && !s.irq && arms == 2);
    return 0;
}
""")

    def test_fastrpc_freezer_policy(self):
        src = (ROOT / 'drivers/misc/fastrpc_vermeer_compat.h').read_text()
        code = src[src.index('static inline int vermeer_rpc_wait('):src.index('struct fastrpc_channel_ctx;')]
        self.execute(r"""
struct completion { int state; };
#define TASK_INTERRUPTIBLE 1
#define TASK_FREEZABLE 2
#define wait_for_completion_state(c,s) ((c)->state = (s), -EINTR)
#define wait_for_completion_interruptible(c) ((c)->state = 1, -EINTR)
""" + code + r"""
int main(void)
{
    struct completion c = {};
    assert(vermeer_rpc_wait(&c, false) == -EINTR && c.state == 1);
    assert(vermeer_rpc_wait(&c, true) == -EINTR && c.state == 3);
    return 0;
}
""")

    def test_vermeer_sde_unbind(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/sde.c').read_text()
        body = src[src.index('#define K70_VMID_CP_PIXEL'):src.index('bool k70_sde_sec_cam_is_active')]
        body = body[:body.index('/* Validate the entire scanout')] + body[body.index('void vermeer_sde_bind('):]
        body += src[src.index('void k70_sde_sec_cam_disable('):]
        self.execute(r"""
#include <string.h>
typedef uint32_t u32;
typedef uint64_t u64;
struct device { int unused; };
struct iommu_domain { int unused; };
static struct iommu_domain domain;
static int fail, rollback, detach;
#define DEFINE_MUTEX(x) int x
#define guard(x) (void)
#define mutex_lock(p) (*(p) = 1)
#define mutex_unlock(p) (*(p) = 0)
#define lockdep_assert_held(p) assert(*(p))
#define of_machine_is_compatible(s) true
#define WRITE_ONCE(a,b) ((a) = (b))
#define pr_info(...)
#define pr_err(...)
#define iommu_get_domain_for_dev(dev) (&domain)
#define iommu_attach_device(dom,dev) (-EBUSY)
#define iommu_detach_device(dom,dev) (++detach)
#define k70_arm_smmu_sid_switch(dev,on) (rollback += (on), 0)
#define k70_scm_mem_protect_sd_ctrl(vm,sids,n) ((void)(sids), fail)
""" + body + r"""
int main(void) {
    struct device dev;
    assert(k70_sde_sec_attach(true) == -ENODEV);
    vermeer_sde_bind(&dev);
    assert(k70_sde_sec_attach(true) == -EBUSY);
    fail = -EIO;
    mutex_lock(&k70_sde_sec_lock);
    assert(k70_sde_sec_cam_set_locked(true) == -EIO);
    assert(rollback == 1 && !k70_sde_sec_cam_active);
    fail = 0;
    assert(!k70_sde_sec_cam_set_locked(true));
    mutex_unlock(&k70_sde_sec_lock);
    k70_sde_sec_cam_disable();
    assert(!k70_sde_sec_cam_active && rollback == 2);
    assert(k70_sde_sec_attach(false) == -ENODEV && !detach);
    assert(!secure_dev && !k70_sde_sec_domain);
    return 0;
}
""")

    def test_vermeer_usb_online(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/usb-session.c').read_text()
        body = src[src.index('bool vermeer_usb_online('):src.index('/*\n * After the first veto')]
        self.execute(r"""
struct dwc3 { bool configured; };
struct vermeer_usb_session { struct dwc3 *dwc; bool (*configured)(struct dwc3 *); };
union power_supply_propval { int intval; };
static struct power_supply { int online; } supply;
static int err, puts_count;
static bool missing;
static bool configured(struct dwc3 *dwc) { return dwc->configured; }
#define power_supply_get_by_name(name) (missing ? NULL : &supply)
#define power_supply_get_property(usb,k,v) ((v)->intval = (usb)->online, err)
#define power_supply_put(usb) (++puts_count)
""" + body + r"""
int main(void) {
    struct dwc3 dwc = {};
    struct vermeer_usb_session s = { .configured = configured };
    assert(!vermeer_usb_online(&s));
    s.dwc = &dwc;
    supply.online = 1;
    assert(!vermeer_usb_online(&s));
    dwc.configured = true;
    missing = true;
    assert(!vermeer_usb_online(&s) && !puts_count);
    missing = false;
    assert(vermeer_usb_online(&s));
    err = -EIO;
    assert(!vermeer_usb_online(&s));
    err = 0;
    supply.online = 0;
    assert(!vermeer_usb_online(&s) && puts_count == 3);
    return 0;
}
""")

    def test_fastrpc_open_user(self):
        src = (ROOT / 'drivers/misc/fastrpc.c').read_text()
        body = src[src.index('static struct fastrpc_user *fastrpc_open_user('):
                   src.index('static int fastrpc_device_open(')]
        self.execute(r"""
#include <stdlib.h>
#define CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT 1
struct fastrpc_channel_ctx { int refs, users, lock; };
struct fastrpc_user {
    struct fastrpc_channel_ctx *cctx;
    int lock, mutex, pending, interrupted, maps, mmaps, user, refcount;
    bool is_secure_dev, vermeer_cdsp, sctx;
};
static bool available;
#define kzalloc(size,gfp) calloc(1,size)
#define kfree(p) free(p)
#define ERR_PTR(err) ((void *)(intptr_t)(err))
#define fastrpc_channel_ctx_get(c) (++(c)->refs)
#define fastrpc_channel_ctx_put(c) (--(c)->refs)
#define spin_lock_init(p)
#define mutex_init(p)
#define mutex_destroy(p)
#define INIT_LIST_HEAD(p)
#define fastrpc_session_alloc(fl) available
#define kref_init(p) (*(p) = 1)
#define spin_lock_irqsave(p,f) ((f) = 1)
#define spin_unlock_irqrestore(p,f) assert(f)
#define list_add_tail(p,h) do { assert(fl->refcount == 1 && flags); ++*(h); } while (0)
""" + body + r"""
int main(void) {
    struct fastrpc_channel_ctx c = {};
    assert(fastrpc_open_user(&c, false, false) == ERR_PTR(-EBUSY));
    assert(!c.refs && !c.users);
    available = true;
    struct fastrpc_user *fl = fastrpc_open_user(&c, true, true);
    assert(fl->vermeer_cdsp && fl->is_secure_dev && fl->cctx == &c);
    assert(c.refs == 1 && c.users == 1);
    free(fl);
    return 0;
}
""")

    def test_kiwi_rx_batch_wakelock(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0'
               '/components/dp/core/src/wlan_dp_txrx.c').read_text()
        start = src.index('/* hold configurable wakelock for unicast traffic */')
        gate = src[start:src.index('cds_host_diag_log_work', start)]
        self.execute(r"""
struct ctx { struct { int rx_wakelock_timeout; } dp_cfg; };
struct link { struct { bool is_authenticated; } conn_info; };
#define dp_is_current_high_throughput(ctx) (i == 3)
#define dp_is_rx_wake_lock_needed(dev, buf, arp) (i != 6)
int main(void)
{
    struct ctx ctx = { {50} }, *dp_ctx = &ctx;
    struct link link = { {true} }, *dp_link = &link;
    unsigned held = 0;
    /* Unicast, IP multicast, unicast, busy, unauthenticated, off, broadcast. */
    for (int i = 0; i < 7; ++i) {
        bool is_ip_mcast = i == 1;
        link.conn_info.is_authenticated = i != 4;
        ctx.dp_cfg.rx_wakelock_timeout = i == 5 ? 0 : 50;
""" + gate + r"""
            held |= 1U << i;
        }
    }
    assert(held == 5);
    return 0;
}
""")

    def test_vermeer_qmp_posted_message(self):
        src = (ROOT / 'drivers/soc/qcom/qcom_aoss.c').read_text()
        start = src.index('int __printf(2, 3) qmp_send')
        self.execute(r"""
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#define QMP_MSG_LEN 64
#define HZ 250
#define __printf(x,y)
typedef uint32_t u32;
struct device { int of_node; };
struct qmp { struct device *dev; void *msgram; int offset, tx_lock; };
static int enabled, board, signal_pending, ack, waits, result;
#define WARN_ON(x) (x)
#define IS_ERR_OR_NULL(x) (!(x))
#define IS_ENABLED(x) enabled
#define of_machine_is_compatible(x) (board && !strcmp(x, "xiaomi,vermeer"))
#define of_device_is_compatible(n,x) ((n) && !strcmp(x, "qcom,sm8550-aoss-qmp"))
#define mutex_lock(p) assert(!(*(p))++)
#define mutex_unlock(p) assert((*(p))-- == 1)
#define trace_aoss_send(buf)
#define trace_aoss_send_done(buf,ret) (result = (ret))
#define __iowrite32_copy(dst,src,n) memcpy(dst,src,(n)*4)
#define writel(v,p) (*(u32 *)(p) = (v))
#define readl(p) ((void)*(volatile u32 *)(p))
#define qmp_kick(q) assert((q)->tx_lock && *(u32 *)(q)->msgram == 64)
#define dev_err(...)
static bool qmp_message_empty(struct qmp *q) {
    assert(q->tx_lock);
    if (ack) *(u32 *)q->msgram = 0;
    return *(u32 *)q->msgram == 0;
}
#define wait_event_timeout(e,c,t) (waits++, (c) ? (t) : 0)
#define wait_event_interruptible_timeout(e,c,t) (signal_pending ? -EINTR : wait_event_timeout(e,c,t))
""" + src[start:src.index('EXPORT_SYMBOL_GPL(qmp_send)', start)] + r"""
int main(void) {
    u32 ram[17] = {};
    struct device dev = {};
    struct qmp q = {&dev, ram};
    ack = signal_pending = 1;
    for (int flags = 0; flags < 8; flags++) {
        enabled = flags & 1;
        board = flags & 2;
        dev.of_node = flags & 4;
        waits = 0;
        assert(!qmp_send(&q, "%s", "wlan_pdc"));
        assert(!q.tx_lock && !result && (waits == (flags == 7)));
        assert((ram[0] == 0) == (flags == 7));
        ram[0] = 0;
    }
    ack = 0;
    assert(qmp_send(&q, "wlan_pdc") == -ETIMEDOUT && result == -ETIMEDOUT);
    assert(!q.tx_lock && !ram[0]);
    return 0;
}
""")

    def test_vermeer_sleep_veto(self):
        src = (ROOT / 'drivers/soc/qcom/qcom_aoss.c').read_text()
        code = src[src.index('struct qmp_debugfs_entry {'):src.index('static ssize_t qmp_debugfs_write')]
        self.execute("""
#include <stdio.h>
#include <string.h>
#define QMP_DEBUGFS_FILES 4
#define IS_ENABLED(x) enabled
static bool enabled, board;
#define of_machine_is_compatible(name) (board && !strcmp(name, "xiaomi,vermeer"))
""" + code + """
int main(void)
{
    char buf[96];
    const struct qmp_debugfs_entry *sleep = &qmp_debugfs_entries[1];
    for (int flags = 0; flags < 4; flags++) {
        enabled = flags & 1;
        board = flags & 2;
        qmp_format_bool(buf, sizeof(buf), sleep, true);
        assert(!strcmp(buf, flags == 3 ? "{class: aoss_slp, res: sleep, val: disable}" :
                                        "{class: aoss_slp, res: sleep: enable}"));
        qmp_format_bool(buf, sizeof(buf), sleep, false);
        assert(!strcmp(buf, flags == 3 ? "{class: aoss_slp, res: sleep, val: enable}" :
                                        "{class: aoss_slp, res: sleep: disable}"));
        qmp_format_bool(buf, sizeof(buf), &qmp_debugfs_entries[2], true);
        assert(!strcmp(buf, "{class: cx_mol, res: cx, val: mol}"));
        qmp_format_bool(buf, sizeof(buf), &qmp_debugfs_entries[3], false);
        assert(!strcmp(buf, "{class: ddr_mol, res: ddr, val: off}"));
    }
    return 0;
}
""")

    def test_cdsp_rm(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/cdsprm.c').read_text()
        defs = src[src.index('#define RM_RX'):src.index('struct cdsprm {')]
        delay = src[src.index('static unsigned long cdsprm_delay'):src.index('static void cdsprm_update')]
        rx = src[src.index('static int cdsprm_rx'):src.index('static int cdsprm_probe')]
        self.execute("""
typedef uint32_t u32, __le32;
typedef uint64_t u64;
#define HZ 1000
#define MSEC_PER_SEC 1000
#define DIV_ROUND_UP_ULL(n,d) (((n)+(d)-1)/(d))
#define IS_ENABLED(x) 0
#define le32_to_cpu(x) (x)
#define dev_info_ratelimited(...) ((void)0)
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) ((void)(f))
#define dev_get_drvdata(dev) (&state)
#define mod_delayed_work(wq,w,d) (++queued)
struct rpmsg_device;
static struct cdsprm { bool stopping; u64 deadline; } state;
static int queued;
""" + defs + delay + rx + """
int main(void)
{
    struct cdsprm_msg msg = { 2, 1, 42, 1, 20 };
    u64 now = (1ULL << 32) - 20;
    assert(sizeof(msg) == 20);
    assert(cdsprm_rx(NULL, &msg, 19, NULL, 0) == -EINVAL);
    assert(!cdsprm_rx(NULL, &msg, 20, NULL, 0));
    assert(queued == 1 && state.deadline == now + 62);
    assert(cdsprm_delay(now, state.deadline, 19200000) == 1);
    assert(cdsprm_delay(now, now + 19*19200, 19200000) == 19);
    assert(!cdsprm_delay(now, now + 20*19200, 19200000));
    assert(!cdsprm_delay(now, now - 1, 19200000));
    assert(!cdsprm_delay(now, now + 1, 0));
    msg.value = 2;
    cdsprm_rx(NULL, &msg, 20, NULL, 0);
    assert(queued == 2 && !state.deadline);
    msg.feature = 12;
    cdsprm_rx(NULL, &msg, 20, NULL, 0);
    state.stopping = true;
    msg.feature = 2;
    cdsprm_rx(NULL, &msg, 20, NULL, 0);
    assert(queued == 2);
    return 0;
}
""")

    def test_bootlog_scm_filter(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/bootlog.c').read_text()
        body = src[src.index('static void vermeer_scm_done('):
                   src.index('static int __init vermeer_scm_trace_init(')]
        self.execute("""
#include <stdio.h>
#include <string.h>
typedef uint64_t u64;
struct arm_smccc_res { unsigned long a0, a1; };
#define QCOM_SCM_SVC_ES 0x10
#define QCOM_SCM_ES_CONFIG_SET_ICE_KEY_V2 5
#define QCOM_SCM_SVC_PIL 2
static char note[128];
#define vermeer_ice_note(...) snprintf(note, sizeof(note), __VA_ARGS__)
""" + body + """
int main(void)
{
    struct arm_smccc_res res = { -2UL, 3 };
    vermeer_scm_done(NULL, -EIO, 0x42001005, NULL);
    vermeer_scm_done(NULL, 0, 0x42001004, &res);
    vermeer_scm_done(NULL, 0, 0x42001105, &res);
    assert(!note[0]);
    vermeer_scm_done(NULL, 0, 0x42001005, &res);
    assert(!strcmp(note, "scm05(a0=-2,a1=3); "));
    vermeer_scm_done(NULL, 0, 0x82000207, &res);
    assert(!strcmp(note, "pil(c=7,a0=-2,a1=3); "));
    return 0;
}
""")

    def test_cdsp_transport_reference(self):
        src = (ROOT / 'drivers/misc/fastrpc.c').read_text()
        body = src[src.index('static bool fastrpc_claim_response('):
                   src.index('#endif', src.index('static int fastrpc_compat_send('))]
        self.execute("""
struct rpdev { int ept; };
struct fastrpc_channel_ctx { struct rpdev *rpdev; int compat_send; };
struct fastrpc_invoke_ctx {
    struct fastrpc_channel_ctx *cctx;
    bool response_pending;
    int msg, refs;
};
#define lockdep_assert_held(x) ((void)0)
#define guard(type) (void)
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) ((void)(f))
#define fastrpc_context_get(c) ((c)->refs++)
#define fastrpc_context_put(c) ((c)->refs--)
static int result;
static bool reply;
#define rpmsg_send(e,m,s) ({ if (reply) { assert(fastrpc_claim_response(ctx)); fastrpc_context_put(ctx); } result; })
""" + body + """
int main(void)
{
    struct rpdev dev = {};
    struct fastrpc_channel_ctx ch = {};
    struct fastrpc_invoke_ctx ctx = { .cctx = &ch, .refs = 1 };
    assert(fastrpc_compat_send(&ctx) == -EPIPE && ctx.refs == 1);
    ch.rpdev = &dev;
    result = -ETIMEDOUT;
    assert(fastrpc_compat_send(&ctx) == result && ctx.refs == 1);
    assert(!fastrpc_claim_response(&ctx));
    reply = true;
    assert(fastrpc_compat_send(&ctx) == result && ctx.refs == 1 && !ctx.response_pending);
    reply = false;
    result = 0;
    assert(!fastrpc_compat_send(&ctx) && ctx.refs == 2);
    fastrpc_context_put(&ctx);
    assert(ctx.refs == 1 && fastrpc_claim_response(&ctx));
    assert(!fastrpc_claim_response(&ctx));
    fastrpc_context_put(&ctx);
    assert(!ctx.refs);
    return 0;
}
""")

    def test_cdsp_release(self):
        src = (ROOT / 'drivers/misc/fastrpc.c').read_text()
        code = src[src.index('#define FASTRPC_BUILD_SCALARS'):
                   src.index('#define FASTRPC_CREATE_PROCESS_NARGS')]
        code += """
typedef uint32_t u32;
typedef uint64_t u64;
#define FASTRPC_INIT_HANDLE 1
#define FASTRPC_RMID_INIT_RELEASE 1
struct fastrpc_user { int client_id, pd; bool vermeer_cdsp; struct fastrpc_channel_ctx *cctx; };
struct fastrpc_invoke_args { u64 ptr, length; int fd, attr; };
"""
        code += """
struct fastrpc_session_ctx;
struct fastrpc_channel_ctx { int unused; };
struct fastrpc_msg { int client_id, tid, ctx, handle, sc, addr, size; };
struct fastrpc_invoke_ctx {
    struct fastrpc_user *fl;
    struct fastrpc_msg msg;
    u32 sc, ctxid;
    struct { int dma_addr; } *buf;
};
static struct { int pid; } task;
#define current (&task)
#define roundup(v,s) 0
#define rpmsg_send(e,m,s) ((void)cctx, 0)
#define fastrpc_compat_send(ctx) ((void)cctx, 0)
#define fastrpc_context_get(ctx)
#define fastrpc_context_put(ctx) ((void)0)
#ifdef CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT
"""
        code += src[src.index('static bool fastrpc_is_release('):
                    src.index('/* Reply, send failure')]
        code += '#endif\n'
        code += src[src.index('static int fastrpc_invoke_send('):
                    src.index('static int fastrpc_internal_invoke(', src.index('static int fastrpc_invoke_send('))]
        code += """
static int fastrpc_message_client_id(struct fastrpc_user *fl, bool kernel, u32 handle, u32 sc)
{
    struct fastrpc_invoke_ctx ctx = { .fl = fl, .sc = sc };
    assert(!fastrpc_invoke_send(NULL, &ctx, kernel, handle));
    return ctx.msg.client_id;
}
static int fastrpc_internal_invoke(struct fastrpc_user *fl, bool kernel,
        u32 handle, u32 sc, struct fastrpc_invoke_args *arg)
{
    assert(kernel && handle == 1 && sc == 0x01010000);
    assert(arg->fd == -1 && !arg->attr && arg->length == sizeof(int));
    assert(*(int *)(uintptr_t)arg->ptr == fl->client_id);
    return fastrpc_message_client_id(fl, kernel, handle, sc);
}
"""
        code += src[src.index('static int fastrpc_release_current_dsp_process('):
                    src.index('static void fastrpc_release_user(')]
        code += """
int main(void)
{
    struct fastrpc_user fl = { .client_id = 7 };
    assert(fastrpc_release_current_dsp_process(&fl) == 0);
    fl.vermeer_cdsp = true;
    assert(fastrpc_release_current_dsp_process(&fl) == EXPECTED);
    assert(fastrpc_message_client_id(&fl, true, 2, 0x01010000) == 0);
    assert(fastrpc_message_client_id(&fl, true, 1, 0x00010000) == 0);
    assert(fastrpc_message_client_id(&fl, false, 2, 0) == 7);
    return 0;
}
"""
        self.execute('#define EXPECTED 0\n' + code)
        self.execute('#define CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT 1\n#define EXPECTED 7\n' + code)

    def test_tcs_banks(self):
        src = (ROOT / 'drivers/soc/qcom/rpmh-rsc.c').read_text()
        body = src[src.index('bool vermeer_read_banks('):src.index('u32 vermeer_solver_config(')]
        self.execute(r"""
typedef uint32_t u32;
enum { SLEEP_TCS, WAKE_TCS, RSC_DRV_CMD_ENABLE=0, RSC_DRV_STATUS=1 };
struct tcs_group { int offset, num_tcs, ncpt; unsigned long slots[1]; };
struct rsc_drv { int id, num_tcs, regs[2]; struct tcs_group tcs[2]; };
struct vermeer_banks { u32 expected[2], enabled[2], busy; };
#define BIT(i) (1U << (i))
#define GENMASK(h,l) (BIT((h)+1)-1)
#define bitmap_read(map,pos,n) (((map)[0] >> (pos)) & (BIT(n)-1))
static u32 regs[] = {0,0,0,0x1fff,0,0xfff,0x80};
static u32 *tcs_reg_addr(struct rsc_drv *d, int reg, int id)
{ assert(id >= 3 && id < 7); return &regs[id]; }
#define readl(r) (*(r))
#define read_tcs_reg(d,r,id) ((id) != 5)
""" + body + r"""
int main(void) {
    struct rsc_drv d = {.id=2, .num_tcs=7, .tcs={{3,2,16,{0x1fff}}, {5,2,16,{0x1fff}}}};
    struct vermeer_banks a = {0};
    assert(vermeer_read_banks(&d,&a));
    assert(a.expected[0] == a.enabled[0] && a.busy == BIT(5));
    assert((a.expected[1] & ~a.enabled[1]) == 0x1000);
    assert((a.enabled[1] & ~a.expected[1]) == 0x800000);
    d.tcs[0].ncpt = 17;
    assert(!vermeer_read_banks(&d,&a));
    d.id = 1;
    assert(!vermeer_read_banks(&d,&a));
    return 0;
}
""")

    def test_wcn_address_property(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/compat.c').read_text()
        body = src[src.index('static void vermeer_bt_address('):
                   src.index('#ifdef CONFIG_BT_HCIUART_MODULE')]
        self.execute("""
#include <string.h>
typedef uint32_t u32;
typedef uint8_t u8;
#define EPROBE_DEFER 517
struct device { bool target, present, secondary; };
struct property_entry { const char *name; const u8 *addr; };
#define PROPERTY_ENTRY_U8_ARRAY(n, a) {n, a}
#define vermeer_is_wcn7850_bt(dev) ((dev)->target)
#define device_property_present(dev, name) ((dev)->present)
#define dev_fwnode(dev) (dev)
static int defer, calls;
#define vermeer_wait_for_overlays() defer
static const char *saved_command_line = "androidboot.serialno=test end";
static int device_create_managed_software_node(struct device *dev,
        struct property_entry *props, void *parent)
{
    const u8 expected[] = { 0xe5, 0x71, 0xd0, 0xaf, 0x4b, 0x02 };
    assert(!strcmp(props->name, "local-bd-address"));
    assert(!memcmp(props->addr, expected, sizeof(expected)));
    calls++;
    dev->secondary = true;
    return 0;
}
""" + body + """
int main(void)
{
    struct device dev = {};
    u8 addr[6];
    const u8 fallback[] = { 0xad, 0x5a, 0x70, 0x4b, 0x4b, 2 };
    vermeer_bt_address("", addr);
    assert(!memcmp(addr, fallback, sizeof(addr)));
    defer = 1;
    assert(!vermeer_bt_prepare(&dev));
    dev.target = true;
    assert(vermeer_bt_prepare(&dev) == -EPROBE_DEFER);
    defer = 0;
    dev.present = true;
    assert(!vermeer_bt_prepare(&dev) && !calls);
    dev.present = false;
    assert(!vermeer_bt_prepare(&dev) && calls == 1);
    assert(!vermeer_bt_prepare(&dev) && calls == 1);
    return 0;
}
""")

    def test_rc0_noirq_ownership(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/pcie-rc0.c').read_text()
        start = src.index('int vermeer_rc0_pm(')
        self.execute("""
struct qcom_pcie { int unused; };
struct device { bool target; struct qcom_pcie *host; };
static int owner, result, calls;
#define dev_get_drvdata(d) ((d)->host)
#define qcom_pcie_vermeer_rc0(d) ((d)->target)
#define vermeer_rc0_claim(o) (!owner && ++owner)
#define vermeer_rc0_release(o) assert(owner-- == 1)
#define vermeer_host_suspend(d,p,cb) cb(d)
#define vermeer_host_resume(d,p,cb) cb(d)
static int host(struct device *d) {
    assert(owner == d->target);
    calls++;
    return result;
}
""" + src[start:src.index('\n}', start)+2] + """
int main(void)
{
    struct qcom_pcie rc = {};
    struct device dev = { false, &rc };
    assert(!vermeer_rc0_pm(&dev, true, host) && !owner);
    dev.target = true;
    result = -ENOLINK;
    assert(vermeer_rc0_pm(&dev, true, host) == -ENOLINK && !owner);
    result = 0;
    assert(!vermeer_rc0_pm(&dev, true, host) && owner);
    assert(vermeer_rc0_pm(&dev, true, host) == -EBUSY && calls == 3);
    result = -EIO;
    assert(vermeer_rc0_pm(&dev, false, host) == -EIO && !owner);
    return 0;
}
""")

    def test_lent_heap_release(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/dma-heap.c').read_text()
        start = src.index('bool vermeer_heap_release(')
        self.execute("""
struct sg_table { int sgl; };
struct system_heap_buffer {
    struct sg_table sg_table;
    unsigned long len;
    bool cma_pages, is_contiguous;
};
static int reclaim_rc, cma, contiguous;
#define system_heap_reclaim_lent(b) reclaim_rc
#define pr_err(...)
#define cma_release(a,b,c) (++cma)
#define free_pages_exact(a,b) ((void)(table), ++contiguous)
""" + src[start:src.index('\n}', start)+2] + """
int main(void)
{
    struct system_heap_buffer b = {};
    assert(!vermeer_heap_release(&b));
    b.cma_pages = true;
    reclaim_rc = -EPERM;
    assert(vermeer_heap_release(&b) && !cma && !contiguous);
    reclaim_rc = 0;
    assert(vermeer_heap_release(&b) && cma == 1);
    b.cma_pages = false;
    b.is_contiguous = true;
    assert(vermeer_heap_release(&b) && contiguous == 1);
    return 0;
}
""")

    def test_bt_setup_vote(self):
        board = (ROOT / 'drivers/platform/xiaomi/vermeer/pcie-qcom-vermeer.c').read_text()
        body = board[board.index('struct pci_dev *vermeer_bt_setup_begin('):
                     board.index('bool vermeer_pcie_clocks_restored(')]
        self.execute(r"""
struct device { struct { bool runtime_auto; } power; };
struct pci_dev { struct device dev; };
static struct pci_dev mock_ep;
static int refs, locks, pins, fault, busy;
#define of_machine_is_compatible(x) (fault != 1)
#define pci_get_domain_bus_and_slot(...) (fault == 2 ? NULL : (++refs, &mock_ep))
#define device_trylock(d) (fault != 3 && ++locks)
#define device_unlock(d) (--locks)
#define vermeer_pcie_is_kiwi_cnss(d) (fault != 4)
#define device_is_bound(d) (fault != 5)
#define pci_is_enabled(p) (fault != 6)
#define pci_channel_offline(p) (fault == 7)
#define vermeer_pcie_rc0_blocked() (fault == 8)
#define spin_lock_irqsave(l,f) ((f)=1)
#define spin_unlock_irqrestore(l,f) assert(f)
#define pm_runtime_enabled(d) (fault != 9)
#define pm_runtime_resume_and_get(d) (fault == 11 ? -EIO : (++pins, 0))
#define dev_info(...)
#define pm_runtime_mark_last_busy(d) (++busy)
#define pm_runtime_put_autosuspend(d) (--pins)
#define pci_dev_put(p) (--refs)
""" + body + r"""
int main(void) {
    for (fault=0; fault<=11; fault++) {
        mock_ep.dev.power.runtime_auto = fault != 10;
        struct pci_dev *held = vermeer_bt_setup_begin();
        assert(!locks && !!held == !fault && pins == !fault && refs == !fault);
        vermeer_bt_setup_end(held);
        assert(!refs && !pins && busy == 1);
    }
}
""")

    def test_kiwi_crash_recovery(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/platform/cnss2/pci.c').read_text()
        body = src[src.index('static int cnss_rc0_restart_wlan('):
                   src.index('static int cnss_qca6290_ramdump(')]
        body += src[src.index('bool cnss_vermeer_wiphy_stopped('):
                    src.index('EXPORT_SYMBOL_GPL(cnss_vermeer_wiphy_stopped)')]
        self.execute(r"""
struct device { struct device *parent; struct {int runtime_error;} power; };
struct pci_dev { struct device dev; };
struct mhi_controller { int pending_pkts,dev_wake,st_worker; };
struct cnss_plat_data {
    int driver_state,event_work,pm_suspend_in_progress,kiwi_restarting,power_up_error,pwrseq_managed;
};
struct cnss_pci_data {
    struct pci_dev *pci_dev;
    struct cnss_plat_data *plat_priv;
    struct mhi_controller *mhi_ctrl;
    int default_state,vermeer_host_stopped,vermeer_isolated_sleep,vermeer_dma_pending;
    int qmi_send_usage_count,vermeer_l1_users,vermeer_ecam_wakes,vermeer_force_idle;
    int mhi_state,remap_window,vermeer_rc0,pci_link_state;
};
enum { CNSS_SHUTDOWN_DEVICE, CNSS_PCI_PROBE_DONE, CNSS_IN_REBOOT,
       CNSS_IN_SUSPEND_RESUME, CNSS_DRIVER_RECOVERY, CNSS_DRIVER_UNLOADING,
       CNSS_FW_READY, CNSS_MHI_POWER_ON };
static struct cnss_plat_data board;
static struct cnss_pci_data p;
static int fault,refs,parent_refs,freeze_count,locks,bus,reset,gate,active,tries;
#define current_work() (&board.event_work)
#define test_bit(i,x) (*(x)&(1<<(i)))
#define cnss_rc0_restarting(priv) board.kiwi_restarting
#define pm_runtime_get_if_active(d) (!fault ? ++refs : (fault==1 ? -EINVAL : 0))
#define pm_runtime_resume_and_get(d) (fault==2 ? -EIO : (++parent_refs,0))
#define pm_runtime_get_noresume(d) (++refs)
#define __pm_runtime_disable(d,r) (assert(!(r) && parent_refs), ++freeze_count)
#define pm_runtime_enable(d) (--freeze_count)
#define pm_runtime_put_noidle(d) (--refs)
#define pm_runtime_put(d) (--parent_refs)
#define pci_dev_trylock(d) (++tries && fault!=3 && ++locks)
#define pci_dev_unlock(d) (--locks)
#define usleep_range(a,b) assert(tries<=3)
#define mutex_lock(m) (++bus)
#define mutex_unlock(m) (--bus)
#define atomic_read(p) (*(p))
#define completion_done(p) (*(p))
#define work_busy(w) (fault==4)
#define pci_is_enabled(p) (fault!=5)
#define cnss_rc0_inaccessible(p) (fault==6)
#define cnss_rc0_stop_dma(p) (assert(locks && bus && refs), fault==7 ? -EBUSY : 0)
#define vermeer_pcie_restart_wlan(d,s) (++reset, fault==8 ? -EIO : 0)
#define pm_runtime_set_active(d) (assert(freeze_count && reset), ++active, fault==9 ? -EIO : 0)
#define cnss_rc0_block_mhi_io(p,b) (gate=(b))
#define cnss_pr_info(...) ((void)stage)
#define vermeer_pcie_is_kiwi_cnss(d) true
#define pm_suspend_target_state 1
#define PM_SUSPEND_TO_IDLE 1
#define cnss_get_pci_priv(d) (&p)
#define PCI_LINK_DOWN 0
#define cnss_is_device_powered_on(pl) (fault!=0)
#define cnss_rc0_isolated_idle(p) (fault==2)
""" + body + r"""
int main(void) {
    struct device parent = {};
    struct pci_dev ep = {.dev.parent=&parent};
    struct mhi_controller mhi = {};
    board.driver_state=3;
    board.kiwi_restarting=board.pwrseq_managed=1;
    p = (struct cnss_pci_data){.pci_dev=&ep,.plat_priv=&board,.mhi_ctrl=&mhi,
         .default_state=1,.vermeer_host_stopped=1,.vermeer_force_idle=1,.vermeer_rc0=1};
    for (fault=0; fault<=11; fault++) {
        reset=active=tries=0;
        gate=1;
        mhi.pending_pkts=fault==10;
        int ret=cnss_rc0_restart_wlan(&p);
        assert(!bus && !locks && !refs && !parent_refs && !freeze_count);
        assert((!ret)==(fault<2 || fault==11));
        assert(!!ret==gate);
        assert(reset==(fault<2 || fault==8 || fault==9 || fault==11));
        assert(active==(fault==1 || fault==9 || fault==11));
    }
    fault=0;
    board.power_up_error=-EBUSY;
    assert(!cnss_vermeer_wiphy_stopped(&ep.dev));
    board.kiwi_restarting=0;
    assert(cnss_vermeer_wiphy_stopped(&ep.dev));
    p.vermeer_dma_pending=1;
    assert(!cnss_vermeer_wiphy_stopped(&ep.dev));
    fault=1;
    assert(!cnss_vermeer_wiphy_stopped(&ep.dev));
    fault=2;
    assert(cnss_vermeer_wiphy_stopped(&ep.dev));
    board.driver_state |= 1<<CNSS_DRIVER_RECOVERY;
    assert(!cnss_vermeer_wiphy_stopped(&ep.dev) && !bus);
}
""")

    def test_dal_reject_survives_unwind(self):
        wlan = ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0'
        src = (wlan / 'core/hdd/src/wlan_hdd_driver_ops.c').read_text()
        start = src.index('status = ucfg_dp_dal_notify_suspend(')
        end = src.index('if (hif_try_prevent_ep_vote_access', start)
        self.execute(r"""
#define ucfg_dp_dal_notify_suspend(...) injected
#define QDF_IS_STATUS_ERROR(status) ((status) != 0)
#define qdf_status_to_os_return(status) (-(status))
#define vermeer_wow_stage(...)
#define hdd_err(...)
static int suspend(int injected) {
    int err = 0, status;
""" + src[start:end] + r"""
    return 0;
resume_txrx:
    status = 0;
    return err;
}
int main(void) {
    assert(suspend(0) == 0);
    assert(suspend(EAGAIN) == -EAGAIN);
    assert(suspend(EBUSY) == -EBUSY);
    return 0;
}
""")

    def test_kiwi_wow_rx_window(self):
        wlan = ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0'
        header = (wlan / 'components/dp/core/inc/wlan_dp_rx_thread.h').read_text()
        hdd = (wlan / 'core/hdd/src/wlan_hdd_driver_ops.c').read_text()
        start = hdd.index('static int __wlan_hdd_bus_suspend(')
        wow = hdd.index('ucfg_pmo_psoc_bus_suspend_req(', start)
        park = hdd.index('dp_rx_suspend_after_wow(dp_soc)', wow)
        hif = hdd.index('hif_bus_suspend(hif_ctx)', wow)
        pending = hdd.index('pending = cdp_rx_get_pending(', hif)
        self.assertIn('goto late_hif_resume;', hdd[hdd.index('vermeer_drv_wow_gate(false)', start):wow])
        self.assertIn('goto resume_pmo;', hdd[hdd.index('vermeer_drv_wow_gate(true)', wow):park])
        self.assertLess(park, hif)
        self.assertIn('goto resume_pmo;', hdd[park:hif])
        self.assertIn('goto resume_txrx;', hdd[pending:hdd.index('ucfg_dp_dal_notify_suspend', pending)])
        enum = header.index('enum dp_rx_thread_state {')
        helpers = header.index('#if defined(CONFIG_XIAOMI_VERMEER_DEBUG)', header.index('dp_txrx_flush_pkts_by_vdev_id('))
        code = header[enum:header.index('};', enum)+2] + r"""
typedef void *ol_txrx_soc_handle;
typedef int QDF_STATUS;
enum { QDF_STATUS_SUCCESS, QDF_STATUS_E_BUSY, QDF_STATUS_E_INVAL, QDF_STATUS_E_FAULT };
#define QDF_IS_STATUS_ERROR(x) ((x) != 0)
struct dp_rx_refill_thread { bool enabled, parked; };
struct dp_rx_tm_handle { enum dp_rx_thread_state state; };
struct dp_txrx_handle {
    struct dp_rx_refill_thread refill_thread;
    struct dp_rx_tm_handle rx_tm_hdl;
};
#define cdp_soc_get_dp_txrx_handle(soc) (soc)
static int pending, delivered, fail, resumes;
static int dp_rx_refill_thread_suspend(struct dp_rx_refill_thread *r)
{
    assert(!r->parked);
    r->parked = true;
    return 0;
}
static int dp_rx_refill_thread_resume(struct dp_rx_refill_thread *r)
{
    assert(r->parked);
    r->parked = false;
    return 0;
}
static int dp_rx_tm_suspend(struct dp_rx_tm_handle *tm)
{
    if (fail) {
        tm->state = DP_RX_THREADS_RUNNING; /* native timeout unwind */
        return QDF_STATUS_E_BUSY;
    }
    delivered += pending;
    pending = 0;
    tm->state = DP_RX_THREADS_SUSPENDED;
    return 0;
}
static int dp_rx_tm_resume(struct dp_rx_tm_handle *tm)
{
    assert(tm->state == DP_RX_THREADS_SUSPENDED);
    tm->state = DP_RX_THREADS_RUNNING;
    resumes++;
    return 0;
}
""" + header[helpers:header.index('/**\n * dp_rx_enqueue_pkt()', helpers)] + r"""
int main(void)
{
    struct dp_txrx_handle dp = { .refill_thread.enabled = true,
                                 .rx_tm_hdl.state = DP_RX_THREADS_RUNNING };
    assert(!dp_txrx_suspend(&dp));
    assert(dp.refill_thread.parked);
    pending = 1; /* Frame arrives between cfg80211 and firmware ack. */
#ifdef EXPECT_DEFER
    assert(dp.rx_tm_hdl.state == DP_RX_THREADS_WAIT_WOW);
    assert(!dp_rx_suspend_after_wow(&dp));
    assert(delivered == 1 && pending == 0);
    pending++; /* A late packet must survive for the final busy check. */
    assert(dp_rx_suspend_after_wow(&dp) == QDF_STATUS_E_BUSY);
#else
    assert(delivered == 0);
#endif
    assert(pending == 1 && dp.rx_tm_hdl.state == DP_RX_THREADS_SUSPENDED);
    assert(!dp_txrx_resume(&dp));
    assert(resumes == 1 && !dp.refill_thread.parked);
#ifdef EXPECT_DEFER
    assert(!dp_txrx_suspend(&dp));
    assert(!dp_txrx_resume(&dp)); /* WoW failed before the park. */
    assert(resumes == 1 && !dp.refill_thread.parked);
    fail = 1;
    assert(!dp_txrx_suspend(&dp));
    assert(dp_rx_suspend_after_wow(&dp) == QDF_STATUS_E_BUSY);
    assert(!dp_txrx_resume(&dp));
    assert(resumes == 1 && !dp.refill_thread.parked);
    fail = 0;
    dp.refill_thread.enabled = false;
    assert(!dp_txrx_suspend(&dp));
    assert(!dp_rx_suspend_after_wow(&dp));
    assert(!dp_txrx_resume(&dp));
    assert(resumes == 2 && delivered == 2 && !pending);
#endif
    return 0;
}
"""
        debug = '#define CONFIG_XIAOMI_VERMEER_DEBUG\n#define QCA_WIFI_KIWI\n'
        self.execute(code)
        self.execute(debug + code)
        self.execute(debug + '#define VERMEER_KIWI_MODE1\n#define EXPECT_DEFER\n' + code)

        fast = debug + '#define VERMEER_KIWI_RX_AFTER_WOW\n'
        self.execute(fast + code)
        self.execute(fast + '#define CONFIG_PCIE_QCOM_VERMEER_DRV\n#define EXPECT_DEFER\n' + code)

    def test_cpuss_banks(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/cpuss-stats.c').read_text()
        body = src[src.index('#define APSS_SEQ_BASE'):src.index('static int cpuss_show')]
        self.execute(r"""
typedef uint32_t u32;
typedef uint64_t u64;
#define __iomem
#define U64_MAX UINT64_MAX
typedef int32_t s32;
struct arm_smccc_res { unsigned long a0; };
#define current ((void *)1)
#define in_interrupt() false
#define ARM_SMCCC_OWNER_NUM(id) (((id) >> 24) & 0x3f)
#define ARM_SMCCC_FUNC_NUM(id) ((id) & 0xffff)
#define ARM_SMCCC_OWNER_SIP 2
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(*a))
static unsigned char regs[65536];
static int reads;
#define readq_relaxed(p) (++reads, (uintptr_t)(p) - (uintptr_t)regs)
""" + body + r"""
int main(void) {
    struct cpuss_sample s;
    struct arm_smccc_res res = {.a0 = -3UL};
    scm_target = &scm_status[8][0];
    cpuss_smc_done(NULL, 0, 0xc2000501, &res);
    cpuss_smc_done(current, 0, 0xc2000502, &res);
    cpuss_smc_done(current, -1, 0xc2000501, &res);
    assert(!scm_target->seen);
    cpuss_smc_done(current, 0, 0xc2000501, &res);
    assert(scm_target->seen && scm_target->status == -3);
    seq_base = regs;
    configs[7] = (struct cpuss_cfg){8, 16, 0, 0};
    cpuss_read(7, &s);
    assert(reads == 2 && s.count[3] == 0x8110 && s.ticks[2] == 0xc108);
    configs[8] = (struct cpuss_cfg){8, 5, 0, 0};
    cpuss_read(8, &s);
    assert(reads == 5 && s.count[3] == 0x8118 && s.ticks[2] == 0xc110);
    assert(s.ticks[0] == 0xc080 && !s.ticks[1]);
    configs[8].count_rc = configs[8].residency_rc = -1;
    cpuss_read(8, &s);
    assert(reads == 5 && !s.count[3] && !s.ticks[2]);
    u64 raw;
    assert(!cpuss_raw_count(8, &raw) && !cpuss_raw_count(7, &raw) && reads == 5);
    configs[8].count_rc = configs[0].count_rc = -EINVAL;
    assert(cpuss_raw_count(8, &raw) && raw == 0x8118);
    assert(cpuss_raw_count(0, &raw) && raw == 0x80d8 && reads == 7);
    return 0;
}
""")

    def test_tcs_execution_evidence(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/rpmh-debug.c').read_text()
        header = (ROOT / 'drivers/soc/qcom/rpmh-internal.h').read_text()
        slot = header[header.index('struct vermeer_slot {'):header.index('void vermeer_read_slot')]
        match = src[src.index('static bool vermeer_same_command'):src.index('/* Sample before genpd resume')]
        mock = r"""
#define BIT(n) (1U << (n))
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define CMD_STATUS_ISSUED BIT(8)
#define CMD_STATUS_COMPL BIT(16)
struct rsc_drv { u32 status; };
struct vermeer_flush {
    struct vermeer_slot xo[2];
    u32 xo_valid, xo_issued, xo_complete;
};
enum { ARC_XO };
static u32 arc_addr[] = {0x300c0};
static struct { struct fabric_snapshot fabric; } last_tcs;
static void vermeer_read_slot(struct rsc_drv *d, bool wake, int tcs, int slot,
                              struct vermeer_slot *out)
{
    out->sampled = out->enabled = true;
    out->addr = arc_addr[0];
    out->data = wake ? 3 : 0;
    out->status = d->status;
}
"""
        types = src[src.index('struct fabric_vote {'):src.index('static struct fabric_snapshot programmed_votes')]
        types = types.replace('ARRAY_SIZE(fabric_names)', '6')
        self.execute('typedef uint32_t u32;\n' + slot + types + mock + match + r"""
int main(void) {
    struct vermeer_flush f = {};
    struct rsc_drv d = {.status=BIT(8)};
    struct fabric_snapshot *v = &last_tcs.fabric;
    v->sleep_count = v->wake_count = 1;
    v->sleep[0].addr = v->wake[0].addr = arc_addr[0];
    v->wake[0].data = 3;
    vermeer_xo_edge(&d, &f, false);
    d.status |= BIT(16);
    vermeer_xo_edge(&d, &f, true);
    assert(f.xo_valid == 3 && f.xo_complete == 3 && !f.xo_issued);
    f.xo_valid = 0;
    v->sleep_count = 2;
    v->sleep[1] = v->sleep[0];
    v->wake[0].data = 1;
    vermeer_xo_edge(&d, &f, true);
    assert(!f.xo_valid);
    struct vermeer_slot a = {.addr = 0x50060, .data = 0x60000000, .matched = true};
    struct vermeer_slot b = a;
    b.status = 0x10100;
    assert(vermeer_same_command(&a, &b));
    b.msgid++;
    assert(!vermeer_same_command(&a, &b));
    b = a; b.data++;
    assert(!vermeer_same_command(&a, &b));
    b = a; b.addr++;
    assert(!vermeer_same_command(&a, &b));
    b = a; b.matched = false;
    assert(!vermeer_same_command(&a, &b));
}
""")

    def test_tcs_votes(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/rpmh-debug.c').read_text()
        self.execute(r"""
typedef uint32_t u32;
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define RPMH_WAKE_ONLY_STATE 1
#define RPMH_SLEEP_STATE 0
struct rsc_drv { int client; };
static int *k70_apps_ctrlr;
struct tcs_request { unsigned num_cmds, state; struct {u32 addr, data;} cmds[3]; };
""" + src[src.index('static const char * const fabric_names'):src.index('static struct vermeer_tcs_status')] + r"""
int main(void) {
    struct rsc_drv a, b;
    struct tcs_request m = {3, 0, {{0,42}, {2,0}, {2,17}}};
    k70_apps_ctrlr = &a.client;
    fabric_addr[1] = 2;
    vermeer_record_tcs(&b, &m, 5, 3);
    vermeer_record_tcs(&a, &m, 5, 3);
    assert(!programmed_votes.votes[0][0].count);
    struct fabric_vote *v = programmed_votes.votes[1];
    assert(v[0].count == 2 && v[0].data == 17 && v[0].slot == 5);
    m.state = 1; m.num_cmds = 2;
    vermeer_record_tcs(&a, &m, 6, 1);
    assert(v[0].order == 3 && v[1].order == 5);
    assert(programmed_votes.writes == 5 && programmed_votes.sleep_writes == 3);
    assert(programmed_votes.other_nonzero == 1);
    assert(programmed_votes.sleep[0].data == 42 && programmed_votes.sleep[0].order == 1);
    assert(programmed_votes.wake_count == 1 && programmed_votes.wake[0].order == 4);
    m.state = 0; m.num_cmds = 1; m.cmds[0].addr = 9;
    m.cmds[0].data = 0;
    vermeer_record_tcs(&a, &m, 3, 1);
    assert(programmed_votes.other_nonzero == 1);
    assert(programmed_votes.sleep_count == 2 && programmed_votes.sleep[1].data == 0);
    m.cmds[0].data = 0x40000000;
    for (int n = 0; n < 16; n++)
        vermeer_record_tcs(&a, &m, 3, n);
    assert(programmed_votes.other_nonzero == 17);
    assert(programmed_votes.sleep[7].slot == 5 && programmed_votes.sleep[7].addr == 9);
    assert(programmed_votes.sleep[7].data == 0x40000000);
    m.state = 1;
    for (int n = 0; n < 16; n++)
        vermeer_record_tcs(&a, &m, 5, n);
    assert(programmed_votes.wake_count == 17 && programmed_votes.wake[11].slot == 10);
    assert(v[1].count == 1 && !v[1].data && v[1].tcs == 6 && v[0].data == 17);
    programmed_votes = (struct fabric_snapshot){0};
    fabric_addr[4] = 0x50060;
    fabric_addr[5] = 0x50064;
    m.num_cmds = 2;
    for (int j = 0; j < 2; ++j) {
        m.state = j;
        for (int i = 0; i < 2; ++i)
            m.cmds[i].addr = fabric_addr[4 + i];
        vermeer_record_tcs(&a, &m, 3 + 2*j, 10);
        for (int i = 0; i < 2; ++i) {
            v = &programmed_votes.votes[4 + i][j];
            assert(v->count == 1 && v->slot == 10 + i && v->tcs == 3 + 2*j);
        }
    }
    assert(programmed_votes.sleep_count == 2 && programmed_votes.wake_count == 2);
    assert(programmed_votes.sleep[0].addr == 0x50060 && programmed_votes.wake[1].addr == 0x50064);
}
""")

    def test_fast_mc_window(self):
        src = (ROOT / 'drivers/soc/qcom/rpmh.c').read_text()
        gates = src[src.index('static bool vermeer_mc_floor_only'):src.index('void k70_rpmh_register_ctrlr')]
        gates = gates[:gates.rindex('#endif')]
        batch = src[src.index('static int vermeer_write_idle'):src.index('static int rpmh_do_batch')]
        flush = src[src.index('int rpmh_flush('):src.index(' * rpmh_invalidate:')]
        self.execute(r"""
#include <limits.h>
#include <string.h>
#define CONFIG_QCOM_RPMH 1
#define CONFIG_XIAOMI_VERMEER 1
#define IS_BUILTIN(c) 1
#define IS_ENABLED(c) 1
#define RPMH_SLEEP_STATE 1
#define RPMH_WAKE_ONLY_STATE 2
#define MAX_RPMH_PAYLOAD 16
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define BCM_TCS_CMD(c,v,x,y) (((c)<<30)|((v)<<29)|((x)<<14)|(y))
#define FLOOR BCM_TCS_CMD(true,true,0,1)
#define EMPTY BCM_TCS_CMD(true,false,0,0)
struct tcs_cmd { unsigned addr, data; };
struct tcs_request { int state; unsigned num_cmds; struct tcs_cmd *cmds; };
struct rpmh_request { struct tcs_request msg; };
struct list { void *first; };
struct batch_cache_req {
    struct batch_cache_req *next;
    int count;
    bool mc_floor;
    struct rpmh_request rpm_msgs[1];
};
struct cache_req { struct cache_req *next; unsigned addr, sleep_val, wake_val; };
struct rpmh_ctrlr { struct list cache, batch_cache; bool dirty; };
struct rsc_drv {};
static struct rpmh_ctrlr apps, *k70_apps_ctrlr = &apps;
static unsigned vermeer_mc_addr = 42, k70_mc_drops, k70_mc_failures, written;
static bool handoff, entering, mc_fault, mc_auto, mc_idle_m3, mc_programmed;
static bool mc_fast_window, mc_window, fail;
#define list_for_each_entry(p,h,l) for(p=(h)->first; p; p=p->next)
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) ((void)(f))
#define vermeer_fast_handoff() handoff
#define vermeer_s2idle_entering() entering
#define lockdep_assert_irqs_disabled()
#define spin_trylock(l) true
#define spin_unlock(l)
#define ctrlr_to_drv(c) NULL
#define rpmh_rsc_invalidate(d)
#define rpmh_rsc_write_next_wakeup(d)
#define is_req_valid(r) false
#define send_single(...) 0
#define pr_debug(...)
#define system_state 0
#define SYSTEM_SUSPEND 1
#define atomic_inc(p) ((void)0)
#define k70_format_rpmh_locked(...)
static int rpmh_rsc_write_ctrl_data(struct rsc_drv *d, const struct tcs_request *m)
{
    written = m->cmds[0].data;
    assert(m->cmds[1].data == FLOOR);
    return fail ? -EIO : 0;
}
""" + gates + batch + flush.split('/**')[0] + r"""
int main(void)
{
    struct tcs_cmd cmd[] = {{42,FLOOR},{43,FLOOR}};
    struct batch_cache_req b = {.count=1,.mc_floor=true};
    struct cache_req real = {.addr=42,.sleep_val=1};
    b.rpm_msgs[0].msg = (struct tcs_request){RPMH_SLEEP_STATE,2,cmd};
    apps.batch_cache.first = &b;
    for (int i=0;i<9;i++) {
        handoff = i != 0;
        mc_auto = i != 1;
        mc_fault = i == 2;
        b.mc_floor = i != 3;
        cmd[0].data = i == 4 ? FLOOR+1 : FLOOR;
        cmd[1].addr = i == 5 ? 42 : 43;
        apps.cache.first = i == 6 ? &real : NULL;
        b.rpm_msgs[0].msg.state = i == 7 ? RPMH_WAKE_ONLY_STATE : RPMH_SLEEP_STATE;
        vermeer_mc_window(true);
        assert(mc_fast_window == (i == 8) && mc_window == mc_fast_window);
    }
    assert(!rpmh_flush(&apps, false) && !mc_programmed);
    entering = true;
    assert(!rpmh_flush(&apps, false) && mc_programmed && written == EMPTY);
    assert(cmd[0].data == FLOOR && k70_mc_drops == 1);
    assert(!rpmh_flush(&apps, false) && k70_mc_drops == 1);
    b.mc_floor = false;
    assert(!rpmh_flush(&apps, false) && !mc_window && !mc_programmed && written == FLOOR);
    b.mc_floor = true;
    vermeer_mc_window(true);
    handoff = false;
    assert(!rpmh_flush(&apps, false) && !mc_window && !mc_programmed);
    mc_idle_m3 = true;
    vermeer_mc_window(true);
    assert(mc_window && !mc_fast_window);
    apps.cache.first = &real;
    assert(!rpmh_flush(&apps, false) && !mc_window && !mc_programmed);
    apps.cache.first = NULL;
    vermeer_mc_window(true);
    mc_idle_m3 = false;
    assert(!rpmh_flush(&apps, false) && !mc_window && !mc_programmed);
    handoff = true;
    vermeer_mc_window(true);
    assert(!rpmh_flush(&apps, false) && mc_programmed);
    vermeer_mc_window(false);
    assert(!mc_fast_window && apps.dirty);
    assert(!rpmh_flush(&apps, false) && written == FLOOR);
    vermeer_mc_window(true);
    fail = true;
    assert(rpmh_flush(&apps, false) == -EIO && mc_fault && !mc_window && !mc_fast_window);
    fail = false;
    vermeer_mc_window(true);
    assert(!mc_window && !rpmh_flush(&apps, false) && written == FLOOR && k70_mc_failures == 1);
    return 0;
}
""")

    def test_cn0_decoder(self):
        script = Path(__file__).with_name('decode_cn0.py')
        samples = [
            '0 1 0 0 0', '1 1 0 0 0', '1 0 0 0 0', '1 1 1 0x20000000000001 0',
            '1 1 1 0 1', '1 1 1 0x40000000000000 0',
        ]
        lines = ['K70CN0: seen={} floor={} demand={} nodes={} truncated={}'.format(*x.split())
                 for x in samples]
        result = subprocess.run(['python3', script], input='\n'.join(lines), text=True,
                                capture_output=True, check=True)
        self.assertEqual(result.stdout.splitlines(), [
            '1 unobserved', '2 floor-only', '3 idle', '4 demand qsm_cfg,xs_pcie_1',
            '5 incomplete', '6 incomplete',
        ])

    def test_icc_sync_identity(self):
        src = (ROOT / 'drivers/interconnect/core.c').read_text()
        start = src.index('static struct {', src.index('static int sync_callbacks;'))
        self.execute(r"""
#include <stdio.h>
#include <string.h>
typedef int atomic_t;
struct device_node { const char *path; };
#define snprintf(buf, len, fmt, np) snprintf(buf, len, "%s", (np)->path)
""" + src[start:src.index('#endif', start)] + r"""
int main(void) {
    struct device_node n = {"/soc/a/interconnect"};
    char overlong[150];
    memset(overlong, 'x', sizeof(overlong) - 1);
    overlong[sizeof(overlong) - 1] = 0;
    strcpy(sync_nodes[0].path, "/soc/b/interconnect");
    strcpy(sync_nodes[1].path, n.path);
    sync_expected = 2;
    assert(sync_index(&n) == 1);
    assert(sync_index(NULL) < 0);
    n.path = "/soc/c/interconnect";
    assert(sync_index(&n) < 0);
    n.path = overlong;
    memset(sync_nodes[0].path, 'x', sizeof(sync_nodes[0].path) - 1);
    assert(sync_index(&n) < 0);
    return 0;
}
""")

    def test_source_decoder(self):
        script = Path(__file__).with_name('decode_cn0.py')
        sample = 'K70ICC: votes=11/11 observed=0x3fffffffffffff initial=1 init_bw=7 clients=0xc'
        result = subprocess.run(['python3', script], text=True, capture_output=True, check=True,
                                input=sample + '\n' + sample.replace('initial=1', 'initial=4'))
        self.assertIn('initial[1]=qsm_cfg init-only[1]=qhs_ahb2phy0', result.stdout)
        self.assertIn('mixed[1]=qhs_ahb2phy1 clients-only[1]=qhs_apss', result.stdout)
        self.assertIn('2 inconsistent', result.stdout)

    def test_cn0_sources(self):
        src = (ROOT / 'drivers/interconnect/qcom/bcm-voter-vermeer.c').read_text()
        self.execute(r"""
#include <string.h>
typedef unsigned long long u64;
#define ktime_get_boottime_ns() 123ULL
#define BIT_ULL(i) (1ULL << (i))
#define WRITE_ONCE(x,v) ((x)=(v))
#define QCOM_ICC_TAG_SLEEP 4
#define QCOM_ICC_TAG_WAKE 2
#define QCOM_ICC_BUCKET_AMC 0
#define QCOM_ICC_BUCKET_WAKE 1
#define CONFIG_INTERCONNECT_QCOM_RPMH 1
#define hlist_for_each_entry(r,h,f) for (r = *(h); r; r = r->next)
struct icc_req { int enabled, avg_bw, peak_bw, tag; struct icc_req *next; char *dev; };
struct qcom_icc_bcm { char *name; size_t num_nodes; struct qcom_icc_node *nodes[54]; u64 vote_x[3], vote_y[3], vote_scale; struct {unsigned width, unit;} aux_data; };
typedef uint32_t u32;
#define QCOM_ICC_BUCKET_SLEEP 2
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define DEFINE_RAW_SPINLOCK(x) int x
#define raw_spin_lock_irqsave(l,f) ((f) = *(l))
#define raw_spin_unlock_irqrestore(l,f) ((void)(f))
#define dev_name(x) (x)
#define strscpy(d,s) strncpy(d,s,sizeof(d)-1)
#define pr_info(...) do { if (0) printf(__VA_ARGS__); } while (0)
#include <stdio.h>
struct qcom_icc_node { size_t num_bcms; struct qcom_icc_bcm *bcms[1]; unsigned channels, buswidth; u64 max_peak[3]; };
static void qcom_icc_aggregate(void) {}
struct provider { void (*aggregate)(void); };
struct icc_node {
    void *data; struct provider *provider; struct icc_req *req_list;
    unsigned init_avg, init_peak;
};
""" + src[src.index('struct fabric_request {'):src.index('/* Serialized by platform')] + r"""
int main(void) {
    struct qcom_icc_bcm b = {.name = "CN0", .num_nodes = 54};
    struct qcom_icc_node q = {1, {&b}};
    struct provider p = {qcom_icc_aggregate};
    struct icc_req r = {1, 100, 0, 0, NULL};
    struct icc_node n = {&q, &p, &r, 0, INT32_MAX};
    u64 bit = BIT_ULL(53);
    b.nodes[53] = &q;
    assert(!cn0_votes && !saved_votes && !saved.observed);
    vermeer_icc_sample(&n, true);
    assert(!sources.observed);
    track_cn0 = true;
    vermeer_icc_sample(&n, true);
    assert(sources.observed == bit && sources.initial == bit);
    assert(sources.floor == bit && !sources.clients);
    vermeer_icc_sample(&n, false);
    assert(!sources.initial && sources.floor == bit && sources.clients == bit);
    n.init_peak = 0;
    r.tag = 3;
    vermeer_icc_sample(&n, false);
    assert(!sources.floor && !sources.clients);
    r.tag = 4; r.peak_bw = 1; r.avg_bw = 0;
    vermeer_icc_sample(&n, false);
    assert(sources.clients == bit);
    r.enabled = 0;
    vermeer_icc_sample(&n, false);
    assert(!sources.clients);
    b.name = "SH0";
    struct icc_req a[8] = {0};
    for(int i=0;i<8;i++)
        a[i] = (struct icc_req){i!=0, 11, 22, i==1 ? 3 : i==2 ? 0 : 4,
                                i==7 ? NULL : &a[i+1], "device"};
    n.req_list = a;
    vermeer_icc_sample(&n, false);
    b.vote_x[2] = 7;
    record_fabric_vote(&b, false);
    b.name = "SN0";
    b.vote_x[2] = 0;
    n.req_list = NULL;
    vermeer_icc_sample(&n, false);
    record_fabric_vote(&b, true);
    fabric_s2idle(true);
    assert(prepared[0].count==6 && prepared[0].x==7 && !prepared[0].floor);
    assert(!strcmp(prepared[0].requests[3].device,"device"));
    assert(!prepared[0].requests[0].tag && prepared[0].requests[1].tag==4);
    assert(prepared[1].floor && !prepared[1].count && !prepared[1].y);
    n.req_list = a;
    vermeer_icc_sample(&n, false);
    assert(!prepared[1].count && fabrics[1].count==6);
    b.name = "MC0"; b.num_nodes = 1; b.nodes[0] = &q;
    b.aux_data.width = 4; b.aux_data.unit = 1050000; b.vote_scale = 1000;
    q.channels = q.buswidth = 4; q.max_peak[1] = 2086000; b.vote_y[1] = 1986;
    a[0].peak_bw = 9000000; /* disabled */
    a[1].peak_bw = 2086000; a[1].dev = "pmu";
    a[1].avg_bw = 7000;
    a[3].peak_bw = 9000000; /* sleep only */
    vermeer_icc_sample(&n, false);
    record_mc_vote(&b);
    fabric_s2idle(true);
    assert(mc_entry.ties == 1 && mc_entry.owner.tag == 3);
    assert(mc_entry.sample_ns == 123 && mc_entry.largest_avg.avg == 7000);
    assert(mc_entry.avg_sum >= 7000 && !strcmp(mc_entry.largest_avg.device, "pmu"));
    assert(!strcmp(mc_entry.owner.device, "pmu") && mc_entry.owner.peak == 2086000);
    assert(mc_entry.wake_y == 1986 && mc_entry.voted == mc_entry.updates);
    a[2].peak_bw = 2086000; /* untagged includes wake */
    vermeer_icc_sample(&n, false);
    assert(mc_entry.ties == 1 && mc_latest.ties == 2);
    assert(mc_latest.voted != mc_latest.updates);
    vermeer_icc_sample(&n, true);
    assert(!mc_latest.ties);
    fabric_s2idle(false);
    return 0;
}
""")

    def test_cn0_snapshot(self):
        src = (ROOT / 'drivers/interconnect/qcom/bcm-voter-vermeer.c').read_text()
        self.execute(r"""
typedef uint64_t u64;
#define BIT_ULL(i) (1ULL << (i))
#define GENMASK_ULL(h,l) ((BIT_ULL((h)+1)-1) & ~(BIT_ULL(l)-1))
#define WRITE_ONCE(x,v) ((x)=(v))
#define QCOM_ICC_BUCKET_SLEEP 2
struct qcom_icc_node { int sum_avg[3], max_peak[3]; };
struct qcom_icc_bcm {
    int vote_y[3]; size_t num_nodes; struct qcom_icc_node *nodes[62];
};
""" + src[src.index('#define CN0_SEEN'):src.index('/* ICC serializes aggregation')] + r"""
int main(void) {
    struct qcom_icc_node n[62] = {0};
    struct qcom_icc_bcm b = {.num_nodes = 54};
    for (int i=0; i<62; ++i) b.nodes[i] = &n[i];
    assert(!cn0_entry && !cn0_latest);
    vermeer_record_cn0(&b);
    assert(cn0_latest == CN0_SEEN);
    b.vote_y[2] = n[53].max_peak[2] = n[3].sum_avg[2] = n[4].sum_avg[1] = 1;
    vermeer_record_cn0(&b);
    assert(cn0_latest == (CN0_SEEN | CN0_DEMAND | BIT_ULL(53) | 8));
    b.num_nodes = 62;
    n[61].max_peak[2] = 1;
    vermeer_record_cn0(&b);
    assert(cn0_latest & CN0_TRUNCATED);
    return 0;
}
""")

    def test_first_attempt(self):
        import runpy
        summarize = runpy.run_path(str(Path(__file__).with_name('screen_delay.py')))['summarize']
        lines = ['K70Time: ms=' + x for x in (
            '90 usb_online=0', '100 screen=0', '220 attempt=1 off=1 first=110 last=160',
            '300 attempt=1 off=1', '310 screen=1', '400 screen=0', '410 screen=1',
            '500 screen=0', '20 attempt=1 off=1')]
        reports = list(summarize(lines))
        self.assertEqual(len(reports), 3)
        self.assertIn('delay_ms=120 usb_offline_to_attempt_ms=130', reports[0])
        self.assertIn('last_zero_to_attempt_ms=60', reports[0])
        self.assertIn('no observed attempt', reports[1])
        self.assertIn('regression', reports[2])

    def test_quiet_period(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/suspend.c').read_text()
        self.execute(r"""
#include <stdio.h>
#include <string.h>
typedef unsigned long long u64;
static long long fake_ms;
static bool off;
static char line[256];
#define DEFINE_RAW_SPINLOCK(x) int x
#define raw_spin_lock_irqsave(l,f) ((f)=*(l))
#define raw_spin_unlock_irqrestore(l,f) ((void)(f))
#define strscpy(d,s) strncpy(d,s,sizeof(d)-1)
#define pr_info(...) snprintf(line,sizeof(line),__VA_ARGS__)
#define ktime_to_ms(x) (x)
#define ktime_get_boottime() fake_ms
#define vermeer_screen_off() off
typedef int pid_t;
static struct { int tgid; } actor = {42};
static struct { unsigned fail; } suspend_stats;
#define current (&actor)
#define in_task() true
#define ktime_get_boottime_ns() (fake_ms * 1000000ULL)
#define div_u64(a,b) ((a)/(b))
""" + src[src.index('struct quiet_period {'):src.index('#endif')] + r"""
int main(void) {
    vermeer_quiet(NULL,"screen-on",0);
    assert(!quiet.count);
    off=true;
    vermeer_screen_transition(false);
    vermeer_quiet(NULL,"still-active",0x10001);
    assert(!quiet.count);
    fake_ms=12;
    vermeer_quiet(NULL,"a",0x10000);
    fake_ms=17;
    vermeer_quiet(NULL,"b",0x20000);
    fake_ms=42;
    vermeer_attempt();
    assert(strstr(line,"zeros=2 first=12 last=17 first_ws=a last_ws=b"));
    vermeer_early_phase("sync_filesystems",true);
    fake_ms++;
    vermeer_activate(NULL,"[timerfd]",1);
    vermeer_activate(NULL,"eventpoll",2);
    assert(!strcmp(early.source,"[timerfd]") && early.epoll_tgid==42);
    assert(!strcmp(early.phase,"sync_filesystems") && early.first-early.start==1000000);
    suspend_stats.fail++;
    vermeer_attempt();
    suspend_stats.fail++;
    vermeer_activate(NULL,"late",1);
    assert(!early.first);
    vermeer_attempt();
    vermeer_early_phase("freeze_processes",true);
    vermeer_early_phase("freeze_processes",false);
    vermeer_activate(NULL,"after-freeze",1);
    assert(!early.first);
    assert(!quiet.count);
    vermeer_quiet(NULL,"c",0);
    vermeer_screen_transition(true);
    assert(!quiet.count);
    return 0;
}
""")

    def test_ddr_delayed_publication(self):
        src = (ROOT / 'drivers/soc/qcom/qcom_stats.c').read_text()
        body = src[src.index('static int qcom_ddr_stats_show('):
                   src.index('DEFINE_SHOW_ATTRIBUTE(', src.index('static int qcom_ddr_stats_show('))]
        self.execute(r"""
#include <string.h>
typedef uint32_t u32;
#define __iomem
#define IS_ENABLED(x) 1
#define of_machine_is_compatible(x) board
#define readl(p) (*(u32 *)(p))
#define readl_relaxed readl
#define memcpy_fromio memcpy
""" + src[src.index('#define DDR_STATS_MAGIC_KEY'):src.index('#define DDR_STATS_CP_IDX')] + r"""
struct seq_file { void *private; };
struct ddr_stats_entry { u32 name, count; uint64_t duration; };
static struct { u32 magic, modes; struct ddr_stats_entry row; } table;
static bool board = true;
static int fault, waits, printed;
static void *qcom_stats_qmp = &table;
static int qmp_send(void *q, const char *msg) { return fault == 1 ? -EIO : 0; }
static void usleep_range(int min, int max)
{
    assert(min >= 500 && max >= min);
    waits++;
    table.row.count = 7;
    if (fault == 2) table.modes++;
    if (fault == 3) table.magic = 0;
}
static void qcom_ddr_stats_print(struct seq_file *s, struct ddr_stats_entry *row)
{
    assert(row->count == (board ? 7 : 0));
    printed++;
}
""" + body + r"""
int main(void)
{
    struct seq_file s = { &table };
    table.magic = DDR_STATS_MAGIC_KEY;
    table.modes = 1;
    assert(!qcom_ddr_stats_show(&s, NULL) && printed == 1);
    fault = 1;
    assert(qcom_ddr_stats_show(&s, NULL) == -EIO && waits == 1);
    fault = 2;
    assert(qcom_ddr_stats_show(&s, NULL) == -EAGAIN);
    table.modes = 1;
    fault = 3;
    assert(qcom_ddr_stats_show(&s, NULL) == -EAGAIN && printed == 1);
    board = false;
    table.row.count = 0;
    assert(!qcom_ddr_stats_show(&s, NULL) && waits == 3 && printed == 2);
    return 0;
}
""")

    def test_ddr_comparison(self):
        import runpy
        compare = runpy.run_path(str(Path(__file__).with_name('compare_ddr_sync.py')))['compare']
        before = """--- ACK ddr_stats ---
--- raw after (ddr_stats rc=0) ---
counter=1 soc=0x48
off=0x48 type=0x64736f61 count=0 entered=0 exited=0 accumulated=0
off=0x68 type=0x64737863 count=0 entered=0 exited=0 accumulated=0
off=0x88 type=0x20726464 count=0 entered=0 exited=0 accumulated=0
ddr=0xb8 magic=ok modes=2
ddr_lpm=0xd4 count=0 ticks=0
ddr_mhz=200 cp=1 count=1 ticks=100
"""
        after = before.replace('counter=1 ', 'counter=19200001 ').replace('ticks=100', 'ticks=19200100')
        self.assertIn('freq_s=1.000000', compare(before, after))
        raw = 'ddr_unknown index=1 type=0x2 name=0x200 raw4=0 raw8=0x2\n'
        self.assertIn('raw8=0x2->0x1', compare(before + raw, after + raw.replace('raw8=0x2', 'raw8=0x1')))
        for bad in [before, after.replace('rc=0', 'rc=1'), after.replace('cp=1', 'cp=2'),
                    after.replace('ticks=19200100', 'ticks=0'), after.replace('entered=0', 'entered=1')]:
            with self.assertRaises(ValueError):
                compare(before, bad)

    def test_ddr_sync_capture(self):
        script = Path(__file__).with_name('capture_ddr_sync.sh')
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / 'vermeer_sleep').write_text('raw snapshot\n')
            for available in (False, True):
                if available:
                    (Path(tmp) / 'ddr_stats').write_text('ACK snapshot\n')
                r = subprocess.run(['sh', script, tmp], text=True, capture_output=True)
                self.assertEqual(r.returncode == 0, available)
                self.assertEqual(r.stdout.count('raw snapshot'), 2)
                self.assertEqual('ACK snapshot' in r.stdout, available)
                self.assertEqual('ddr_stats rc=0' in r.stdout, available)

    def test_vermeer_idle_votes(self):
        src = (ROOT / 'drivers/interconnect/qcom/bcm-voter-vermeer.c').read_text()
        cfg = (ROOT / 'arch/arm64/configs/vermeer/board.config').read_text()
        self.assertIn('qcom_rpmh.mc_auto=1 ', cfg)
        for name in ('sn0', 'sh0', 'cn0', 'mc0'):
            param = f'vermeer_allow_{name}_idle'
            self.assertIn(f'bcm_voter_vermeer.{param}={int(name != "mc0")}', cfg)
            self.assertIn(f'module_param_named({param}, {param}, bool, 0644);', src)
        self.execute(r"""
#include <string.h>
#define QCOM_ICC_BUCKET_SLEEP 2
#define WRITE_ONCE(a, b) ((a) = (b))
struct bcm_voter { int id; };
static struct bcm_voter *mc_floor_voter;
struct qcom_icc_bcm {
    const char *name;
    int enable_mask, keepalive, vote_x[3], vote_y[3];
};
static bool vermeer_allow_sn0_idle, vermeer_allow_sh0_idle;
static bool vermeer_allow_cn0_idle, vermeer_allow_mc0_idle;
""" + src[src.index('static void vermeer_adjust_sleep'):src.index('static bool vermeer_use_sleep_cache')] + r"""
int main(void) {
    struct bcm_voter voter = {};
    const char *names[] = {"CN0", "SN0", "SH0", "MC0"};
    for (int enable = 0; enable <= 1; enable++) {
        vermeer_allow_sn0_idle = vermeer_allow_sh0_idle = vermeer_allow_cn0_idle = enable;
        for (int n = 0; n < 4; n++) {
            struct qcom_icc_bcm b = {.name=names[n], .enable_mask=!n, .keepalive=1,
                                     .vote_y={3, 5, 0}};
            vermeer_adjust_sleep(&voter, &b);
            assert(b.vote_y[2] == (!enable || n == 3));
            assert(b.vote_y[0] == 3 && b.vote_y[1] == 5);
            if (n == 3) assert(mc_floor_voter == &voter);
            b.vote_y[2] = n ? 27 : 1;
            vermeer_adjust_sleep(&voter, &b);
            assert(b.vote_y[2] == (n ? 27 : 1));
            if (n == 3) assert(!mc_floor_voter);
        }
    }
    return 0;
}
""")

    def test_psci_result(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/suspend.c').read_text()
        self.execute(r"""
typedef uint32_t u32;
typedef uint64_t u64;
typedef int atomic_t;
typedef u64 atomic64_t;
#define atomic64_set(p, v) (*(p) = (v))
#define arch_timer_read_counter() 99
#define atomic_set(p, v) (*(p) = (v))
#define atomic_inc(p) (++*(p))
#define DEFINE_PER_CPU(t, n) t n
#define this_cpu_ptr(p) (p)
#define __ro_after_init
""" + src[src.index('struct cluster_stats {'):src.index('static void vermeer_cluster_enter')] + r"""
int main(void) {
    vermeer_psci_result(0x4100c344, -EINVAL);
    cluster_enabled = true;
    vermeer_psci_result(0x41000044, -EINVAL);
    assert(!cluster_stats.calls);
    cluster_stats.begin = 75;
    vermeer_psci_result(0x4100c344, -EPERM);
    vermeer_psci_result(0x4100c344, 0);
    assert(cluster_stats.calls == 2 && cluster_stats.failed == 1);
    assert(cluster_stats.error_begin == 75 && cluster_stats.error_end == 99);
    assert(!cluster_stats.last_ret && cluster_stats.last_error == -EPERM);
    return 0;
}
""")

    def test_pdc_wake_routes(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/pdc.h').read_text()
        body = src[src.index('static void vermeer_pdc_routes('):src.index('void vermeer_pdc_snapshot(')]
        self.execute(r"""
typedef uint32_t u32;
#define BIT(n) (1U << (n))
#define U32_MAX UINT32_MAX
#define VERMEER_SPI_BYTES 100
#define PDC_MAX_GPIO_IRQS 256
#define PDC_LEVEL_LOW 0
#define PDC_LEVEL_HIGH 4
#define IRQ_i_CFG_TYPE_MASK 7
#define IRQ_i_CFG 1
#define IRQ_ENABLE_BANK 0
static struct pdc_pin_region { u32 pin_base, parent_base, cnt; } pdc_region[] = {
    {1,481,3}, {32,799,2}, {256,5,1}
};
static int pdc_region_cnt = 3;
static u32 pdc_version=0x30000, mirror[25], checked, mismatches, first_bad;
static void *vermeer_spi = mirror;
#define irq_find_mapping(domain, pin) ((pin) != 3)
#define readl(addr) (*(u32 *)(addr))
#define pr_info(fmt, phase, n, bad, first) do { checked=n; mismatches=bad; first_bad=first; } while (0)
static u32 pdc_reg_read(int reg, unsigned int id) {
    if (reg == IRQ_ENABLE_BANK) {
        assert(id < 2);
        return id ? 3 : 14;
    }
    assert(id == 1 || id == 2 || id == 32);
    return id == 1 ? 4 : id == 2 ? 6 : 0;
}
""" + body + r"""
int main(void) {
    mirror[15] = BIT(1);
    mirror[24] = BIT(31);
    vermeer_pdc_routes(true);
    assert(checked == 3 && !mismatches);
    mirror[15] = BIT(2);
    vermeer_pdc_routes(false);
    assert(checked == 3 && mismatches == 2 && first_bad == 1);
    return 0;
}
""")

    def test_vermeer_spi_mirror(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/pdc.h').read_text()
        self.execute(r"""
#define __iomem
typedef unsigned long irq_hw_number_t;
typedef uint32_t u32;
#define IRQ_TYPE_LEVEL_MASK 12
#define BIT(n) (1UL << (n))
#define raw_spin_lock_irqsave(l, f) ((f) = 0)
#define raw_spin_unlock_irqrestore(l, f) ((void)(f))
#define readl(p) (*(u32 *)(p))
#define writel(v, p) (*(u32 *)(p) = (v))
""" + src[src.index('#define VERMEER_SPI_BYTES'):src.index('static void vermeer_pdc_restore(')] + r"""
int main(void) {
    u32 bank[26] = { [15] = 0xa0 };
    vermeer_spi_type(513, 4);
    vermeer_spi = bank;
    vermeer_spi_type(513, 4);
    assert(bank[15] == 0xa2);
    vermeer_spi_type(513, 1);
    assert(bank[15] == 0xa0);
    vermeer_spi_type(31, 4);
    vermeer_spi_type(832, 4);
    vermeer_spi_type(831, 4);
    assert(bank[24] == BIT(31) && !bank[25]);
    return 0;
}
""")

    def test_rpmh_async_ownership(self):
        src = (ROOT / 'drivers/soc/qcom/rpmh.c').read_text()
        rsc = (ROOT / 'drivers/soc/qcom/rpmh-rsc.c').read_text()
        rsc += (ROOT / 'drivers/soc/qcom/rpmh-vermeer.c').read_text()
        copy = rsc[rsc.index('const struct tcs_request *rpmh_slot_copy('):].split('\n}', 1)[0]
        self.assertIn('rpmh_slot_copy(drv, tcs_id - tcs->offset, msg)', rsc)
        def body(name):
            start = src.index(name)
            return src[start:src.index('\n}', start) + 2]
        self.execute(r"""
#include <stdlib.h>
#include <string.h>
#define CONFIG_XIAOMI_VERMEER 1
#define IS_ENABLED(x) (x)
#define MAX_RPMH_PAYLOAD 16
typedef uint32_t u32;
enum rpmh_state { RPMH_SLEEP_STATE, RPMH_WAKE_ONLY_STATE, RPMH_ACTIVE_ONLY_STATE };
struct device { int x; };
struct rpmh_ctrlr { int x; };
struct tcs_cmd { u32 addr; };
struct tcs_request { enum rpmh_state state; struct tcs_cmd *cmds; int num_cmds; };
struct rpmh_request { struct tcs_request msg; struct tcs_cmd cmd[16]; struct completion *completion;
                      const struct device *dev; bool needs_free; };
struct rsc_drv { struct rpmh_request slot_copy[3]; int lock; };
static struct rsc_drv drv;
#define lockdep_assert_held(l) ((void)0)
struct cache_req { int x; };
static struct cache_req entry;
static struct rpmh_ctrlr ctrl;
static int fault,allocs;
static const struct tcs_request *pending;
static void drop(void *ptr) { assert(allocs==1); allocs--; free(ptr); }
#define container_of(m,t,f) ((t *)(m))
#define complete(c) abort()
#define get_rpmh_ctrlr(d) (&ctrl)
#define ctrlr_to_drv(c) (c)
#define kzalloc(n,f) (allocs++,calloc(1,n))
#define kfree(p) drop(p)
#define IS_ERR(p) (!(p))
#define PTR_ERR(p) (-ENOMEM)
#define cache_rpm_request(c,d,s,cmd) (fault==1 ? NULL : &entry)
""" + copy + "\n}" + body('void rpmh_tx_done(') + r"""
static int rpmh_rsc_send_data(struct rpmh_ctrlr *c,const struct tcs_request *m)
{
    assert(!pending && !allocs);
    if (fault==2) return -ETIMEDOUT;
    pending=rpmh_slot_copy(&drv,0,m);
    if (fault==3) pending=NULL;
    return 0;
}
""" + body('static int __rpmh_write(') + body('static int __fill_rpmh_msg(') +
        body('int rpmh_write_async(') + r"""
int main(void)
{
    struct device d={0};
    struct tcs_cmd cmd={1};
    assert(rpmh_write_async(&d,RPMH_ACTIVE_ONLY_STATE,&cmd,0)==-EINVAL && !allocs);
    assert(!rpmh_write_async(&d,RPMH_SLEEP_STATE,&cmd,1) && !allocs);
    for (fault=1;fault<=4;fault++) {
        int rc=rpmh_write_async(&d,RPMH_ACTIVE_ONLY_STATE,&cmd,1);
        assert(rc==(fault==1 ? -ENOMEM : fault==2 ? -ETIMEDOUT : 0));
        if (fault==4) {
            assert(!allocs && pending==&drv.slot_copy[0].msg);
            cmd.addr=2;
            assert(pending->cmds[0].addr==1);
            assert(!drv.slot_copy[0].needs_free && !drv.slot_copy[0].completion);
            pending=NULL;
        }
        assert(!allocs && !pending);
    }
    return 0;
}
""")

    def test_rpmh_batch_lifetime(self):
        src = (ROOT / 'drivers/soc/qcom/rpmh.c').read_text()
        def body(name):
            start = src.index(name)
            return src[start:src.index('\n}', start) + 2]
        self.execute(r"""
#include <stdlib.h>
#include <string.h>
#define CONFIG_XIAOMI_VERMEER 1
#define IS_ENABLED(x) (x)
#define MAX_RPMH_PAYLOAD 16
#define ACTIVE_TCS 0
#define RPMH_TIMEOUT_MS 10
typedef uint32_t u32;
enum rpmh_state { RPMH_SLEEP_STATE, RPMH_WAKE_ONLY_STATE, RPMH_ACTIVE_ONLY_STATE };
struct device { int x; };
struct list_head { struct batch_cache_req *first, *last; };
struct rpmh_ctrlr { struct { int ncpt; } tcs[1]; struct list_head batch_cache; bool dirty; };
#define LIST_HEAD(x) struct list_head x={0}
#define scoped_guard(t,l) for (int once=1;once;once=0)
#define list_splice_init(h,o) do { *(o)=*(h); (h)->first=(h)->last=NULL; } while(0)
#define list_add_tail(link,h) do { if (!(h)->first) (h)->first=(void *)(link); (h)->last=(void *)(link); } while(0)
#define list_for_each_entry_safe(i,tmp,h,m) for(i=(h)->first,tmp=(h)->last;i;i=tmp,tmp=NULL)
struct completion { int nr; };
struct tcs_cmd { u32 addr, data; };
struct tcs_request { enum rpmh_state state; struct tcs_cmd *cmds; int num_cmds; };
struct rpmh_request { struct tcs_request msg; struct tcs_cmd cmd[16]; struct completion *completion; };
struct batch_cache_req { int list; int count; bool mc_floor; struct rpmh_request rpm_msgs[]; };
static struct rpmh_ctrlr ctrl={.tcs={{4}}};
static int issued, fail, timeout, waited, detached, allocs;
#define get_rpmh_ctrlr(d) (&ctrl)
#define ctrlr_to_drv(c) (c)
static int fail_alloc;
#define kzalloc(n,f) (fail_alloc && !--fail_alloc ? NULL : (allocs++,calloc(1,n)))
#define kfree(p) do { assert(allocs>0); allocs--; free(p); } while(0)
#define init_completion(c) ((c)->nr=issued+1)
#define cache_batch(c,r) abort()
#define dev_err_ratelimited(...) ((void)0)
#define pr_err(...) ((void)0)
#define wait_for_completion_timeout(c,t) (waited++, (c)->nr==timeout ? 0 : (t))
#define rpmh_rsc_detach(c,m,n) do { assert(allocs==1); detached=(n); } while(0)
static int rpmh_rsc_send_data(struct rpmh_ctrlr *c,struct tcs_request *m)
{
    assert(m->num_cmds==1 && m->cmds->addr==(u32)issued);
    return ++issued==fail ? -EBUSY : 0;
}
""" + body('static int __fill_rpmh_msg(') + body('static int rpmh_do_batch(') + body('int vermeer_rpmh_replace_batch(') + r"""
int main(void)
{
    struct device d={0};
    struct tcs_cmd cmd[3]={{0},{1},{2}};
    u32 n[]={1,1,1,0};
    for (fail=0;fail<=3;fail++) {
        for (timeout=0;timeout<=3;timeout++) {
            issued=waited=detached=0;
            int sent=fail ? fail-1 : 3;
            int late=timeout && timeout<=sent;
            int rc=rpmh_do_batch(&d,RPMH_ACTIVE_ONLY_STATE,cmd,n,false,NULL);
            assert(rc==(late ? -ETIMEDOUT : fail ? -EBUSY : 0));
            assert(detached==(late ? timeout : 0));
            assert(!allocs && waited==(late ? sent-timeout+1 : sent));
        }
    }
    issued=0;
    for (int i=5;i<=17;i+=12) {
        n[2]=i;
        assert(rpmh_do_batch(&d,RPMH_ACTIVE_ONLY_STATE,cmd,n,false,NULL)==-EINVAL);
        assert(!issued && !allocs);
    }
    n[2]=1;
    assert(!vermeer_rpmh_replace_batch(&d,cmd,cmd,n,true));
    struct list_head old=ctrl.batch_cache;
    assert(allocs==2 && ctrl.dirty && !old.first->mc_floor && old.last->mc_floor);
    ctrl.dirty=false;
    for (int i=1;i<=2;i++) {
        fail_alloc=i;
        assert(vermeer_rpmh_replace_batch(&d,cmd,cmd,n,false)==-ENOMEM);
        assert(!ctrl.dirty && allocs==2 && ctrl.batch_cache.first==old.first && ctrl.batch_cache.last==old.last);
    }
    assert(!vermeer_rpmh_replace_batch(&d,cmd,cmd,n,false));
    assert(allocs==2 && ctrl.dirty && !ctrl.batch_cache.last->mc_floor);
    kfree(ctrl.batch_cache.first); kfree(ctrl.batch_cache.last);
    return 0;
}
""")

    def test_rpmh_active_cache_order(self):
        src = (ROOT / 'drivers/soc/qcom/rpmh.c').read_text()
        rsc = (ROOT / 'drivers/soc/qcom/rpmh-rsc.c').read_text()
        send = rsc[rsc.index('int rpmh_rsc_send_data('):].split('\n}', 1)[0]
        self.assertLess(send.index('set_bit(tcs_id'), send.index('rpmh_start_active('))
        start = rsc[rsc.index('static int rpmh_start_active('):].split('\n}', 1)[0]
        self.assertLess(start.index('return -EIO'), start.index('rpmh_commit_active('))
        self.assertLess(start.index('rpmh_commit_active('), start.index('write_tcs_reg('))
        code = src[src.index('static void rpmh_update_cache_locked'):src.index('/**\n * __rpmh_write:')]
        self.execute(r"""
#include <limits.h>
#define CONFIG_XIAOMI_VERMEER 1
#define IS_ENABLED(x) (x)
typedef uint32_t u32;
struct device { int x; };
enum rpmh_state { RPMH_SLEEP_STATE, RPMH_WAKE_ONLY_STATE, RPMH_ACTIVE_ONLY_STATE };
struct tcs_cmd { u32 addr, data; };
struct tcs_request { enum rpmh_state state; struct tcs_cmd *cmds; int num_cmds; };
struct rpmh_request { struct tcs_request msg; struct device *dev; };
struct cache_req { u32 addr,sleep_val,wake_val; };
struct rpmh_ctrlr { int cache_lock; bool dirty; };
static struct cache_req fake_entry={1,2,3};
#define lockdep_assert_held(l) ((void)0)
#define guard(t) (void)
#define __find_req(c,a) (&fake_entry)
#define container_of(m,t,f) ((const t *)(m))
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) assert(!(f))
#define kzalloc(n,f) NULL
#define ERR_PTR(e) NULL
#define list_add_tail(a,b) ((void)0)
#define WARN_ON_ONCE(x) (x)
""" + code + r"""
int main(void)
{
    struct device d={0};
    struct rpmh_ctrlr c={0};
    struct tcs_cmd a={1,4}, b={1,5};
    struct rpmh_request first={{RPMH_ACTIVE_ONLY_STATE,&a,1},&d};
    struct rpmh_request second={{RPMH_ACTIVE_ONLY_STATE,&b,1},&d};
    cache_rpm_request(&c,&d,RPMH_ACTIVE_ONLY_STATE,&a);
    cache_rpm_request(&c,&d,RPMH_ACTIVE_ONLY_STATE,&b);
    assert(fake_entry.wake_val==3 && !c.dirty);
    rpmh_commit_active(&c,&second.msg);
    assert(fake_entry.wake_val==5 && c.dirty);
    rpmh_commit_active(&c,&first.msg);
    assert(fake_entry.wake_val==4);
    second.dev=NULL; rpmh_commit_active(&c,&second.msg);
    assert(fake_entry.wake_val==4);
    cache_rpm_request(&c,&d,RPMH_WAKE_ONLY_STATE,&b);
    assert(fake_entry.wake_val==5);
    return 0;
}
""")

    def test_rpmh_clock_busy_recovery(self):
        src = (ROOT / 'drivers/clk/qcom/clk-rpmh.c').read_text()
        rsc = (ROOT / 'drivers/soc/qcom/rpmh-vermeer.c').read_text()
        deferred = rsc[rsc.index('bool vermeer_rpmh_defer_retry('):rsc.index('static void rpmh_wait_pm_unregister(')]
        def body(name):
            start = src.index(name)
            return src[start:src.index('\n}', start)+2]
        self.execute(r"""
typedef uint32_t u32;
enum rpmh_state { RPMH_SLEEP_STATE, RPMH_WAKE_ONLY_STATE, RPMH_ACTIVE_ONLY_STATE };
struct tcs_cmd { u32 addr, data; };
struct work_struct { int queued; };
struct notifier_block { int x; };
enum { PM_SUSPEND_PREPARE, PM_HIBERNATION_PREPARE, PM_RESTORE_PREPARE,
       PM_POST_SUSPEND, PM_POST_HIBERNATION, PM_POST_RESTORE, NOTIFY_OK, NOTIFY_DONE };
struct list_head { struct list_head *next; };
enum vermeer_rpmh_retry_action { VERMEER_RETRY_SUBMIT, VERMEER_RETRY_CHECK, VERMEER_RETRY_RESUBMIT, VERMEER_RETRY_CANCEL };
struct vermeer_rpmh_retry { struct list_head pending; struct work_struct work; u32 post_seq; bool stopped; };
struct rsc_drv { struct notifier_block wait_pm; struct list_head post_retries; u32 post_seq; bool freezing,cleanup; int lock; };
static struct rsc_drv rsc;
#define dev_get_drvdata(x) (&rsc)
#define list_empty(l) (!(l)->next)
#define list_add_tail(l,h) do { assert(!(h)->next); (h)->next=(l); (l)->next=(h); } while(0)
#define list_del_init(l) do { if ((l)->next) (l)->next->next=NULL; (l)->next=NULL; } while(0)
#define list_for_each_entry_safe(i,t,h,m) for ((i)=(void *)(h)->next,(t)=NULL;(i);(i)=(t))
#define lockdep_assert_held(x) ((void)0)
#define wake_up(x) ((void)0)
struct clk_hw { int dummy; };
struct clk_rpmh {
    struct clk_hw hw;
    struct clk_rpmh *peer;
    u32 state,aggr_state,last_sent_aggr_state,valid_state_mask,res_addr,res_on_val,unit;
    bool recover_busy,off_pending;
    struct vermeer_rpmh_retry retry_off;
};
#define BIT(x) (1U<<(x))
#define to_clk_rpmh(hw) ((struct clk_rpmh *)(hw))
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define mutex_lock(l) ((void)0)
#define mutex_unlock(l) ((void)0)
#define guard(t) (void)
#define dev_err(...) ((void)0)
#define dev_err_ratelimited(...) assert(0)
#define WARN(...) assert(0)
#define queue_work(q,w) do { assert(!rsc.freezing); (w)->queued++; } while(0)
#define BCM_TCS_CMD_VOTE_MASK 1023U
#define BCM_TCS_CMD(c,e,x,y) (y)
#define min(x,y) ((x)<(y)?(x):(y))
#define clk_hw_is_prepared(h) true
static int rpmh_clk_lock;
static u32 votes[3];
static bool busy;
static int clk_rpmh_send(struct clk_rpmh *c, enum rpmh_state state,
                         struct tcs_cmd *cmd, bool wait) {
    if (busy && state==RPMH_ACTIVE_ONLY_STATE) return -EBUSY;
    votes[state]=cmd->data;
    return 0;
}
""" + deferred + ''.join(body(n) for n in (
            'static inline bool has_state_changed(', 'static void clk_rpmh_restore_cache(',
            'static int clk_rpmh_send_aggregate_command(', 'static int clk_rpmh_aggregate_state_send_command(',
            'static int clk_rpmh_prepare(', 'static void clk_rpmh_unprepare(',
            'static int clk_rpmh_bcm_send_locked(', 'static int clk_rpmh_bcm_send_cmd(',
            'static void clk_rpmh_retry_off(', 'static int clk_rpmh_bcm_set_rate('
        )) + r"""
int main(void) {
    struct clk_rpmh c={.recover_busy=true,.valid_state_mask=7,.res_on_val=1};
    struct clk_rpmh peer={.recover_busy=true,.valid_state_mask=6,.res_on_val=1,.peer=&c};
    c.peer=&peer;
    busy=true;
    assert(clk_rpmh_prepare(&c.hw)==-EBUSY);
    assert(!c.state && !peer.aggr_state && !votes[0] && !votes[1] && !votes[2]);
    busy=false; assert(!clk_rpmh_prepare(&c.hw));
    rpmh_wait_pm_notify(&rsc.wait_pm,PM_SUSPEND_PREPARE,NULL);
    busy=true; clk_rpmh_unprepare(&c.hw);
    assert(!c.retry_off.work.queued && !list_empty(&c.retry_off.pending));
    clk_rpmh_retry_off(&c.retry_off.work);
    assert(!c.retry_off.work.queued && c.off_pending);
    rpmh_wait_pm_notify(&rsc.wait_pm,PM_POST_SUSPEND,NULL);
    assert(c.retry_off.work.queued==1 && list_empty(&c.retry_off.pending));
    assert(c.off_pending && votes[0] && votes[1] && votes[2]);
    busy=false; assert(!clk_rpmh_prepare(&c.hw));
    clk_rpmh_retry_off(&c.retry_off.work);
    assert(!c.off_pending && votes[2] && c.state==7);
    rpmh_wait_pm_notify(&rsc.wait_pm,PM_SUSPEND_PREPARE,NULL);
    busy=true; clk_rpmh_unprepare(&c.hw);
    busy=false; assert(!clk_rpmh_prepare(&c.hw));
    rpmh_wait_pm_notify(&rsc.wait_pm,PM_POST_SUSPEND,NULL);
    assert(c.retry_off.work.queued==1 && !c.off_pending);
    busy=true; clk_rpmh_unprepare(&c.hw);
    busy=false; assert(!clk_rpmh_prepare(&peer.hw));
    clk_rpmh_retry_off(&c.retry_off.work);
    assert(!votes[0] && votes[1] && votes[2] && peer.aggr_state==6);
    struct clk_rpmh bcm={.recover_busy=true,.aggr_state=4,.unit=1};
    assert(!clk_rpmh_bcm_send_cmd(&bcm,true));
    busy=true;
    assert(clk_rpmh_bcm_set_rate(&bcm.hw,8,0)==-EBUSY && bcm.aggr_state==4);
    assert(clk_rpmh_bcm_send_cmd(&bcm,false)==-EBUSY && bcm.off_pending);
    busy=false; clk_rpmh_retry_off(&bcm.retry_off.work);
    assert(!votes[2] && !bcm.off_pending);
    /* A second suspend can finish between the retry check and rejection. */
    assert(!vermeer_rpmh_defer_retry(&bcm.retry_off,VERMEER_RETRY_CHECK));
    assert(!vermeer_rpmh_defer_retry(&bcm.retry_off,VERMEER_RETRY_RESUBMIT));
    int queued=bcm.retry_off.work.queued;
    rpmh_wait_pm_notify(&rsc.wait_pm,PM_SUSPEND_PREPARE,NULL);
    rpmh_wait_pm_notify(&rsc.wait_pm,PM_POST_SUSPEND,NULL);
    assert(vermeer_rpmh_defer_retry(&bcm.retry_off,VERMEER_RETRY_RESUBMIT));
    assert(bcm.retry_off.work.queued==queued+1);
    return 0;
}
""")

    def test_rpmh_icc_rollback_continues(self):
        src = (ROOT / 'drivers/interconnect/core.c').read_text()
        start = src.index('static int apply_constraints(')
        self.assertIn('apply_constraints(path, true)', src)
        self.execute(r"""
struct icc_node;
struct icc_provider { bool inter_set; int (*set)(struct icc_node *,struct icc_node *); };
struct icc_node { struct icc_provider *provider; int error, calls; };
struct icc_path { int num_nodes; struct { struct icc_node *node; } reqs[4]; };
static int commit(struct icc_node *a,struct icc_node *b) {
    b->calls++;
    return b->error;
}
""" + src[start:src.index('\n}',start)+2] + r"""
int main(void) {
    struct icc_provider p[4]={{true,commit},{true,commit},{true,commit},{true,commit}};
    struct icc_node n[4]={{p},{p+1,-EBUSY},{p+2,-EIO},{p+3}};
    struct icc_path path={.num_nodes=4};
    for(int i=0;i<4;i++) path.reqs[i].node=&n[i];
    assert(apply_constraints(&path,false)==-EBUSY);
    assert(n[1].calls==1 && !n[2].calls && !n[3].calls);
    assert(apply_constraints(&path,true)==-EBUSY);
    assert(n[1].calls==2 && n[2].calls==1 && n[3].calls==1);
    return 0;
}
""")

    def test_rpmh_icc_reject_active(self):
        src = (ROOT / 'drivers/interconnect/qcom/bcm-voter.c').read_text()
        icc = (ROOT / 'drivers/interconnect/qcom/icc-rpmh.c').read_text()
        start = src.index('int qcom_icc_bcm_voter_commit(')
        set_start = icc.index('int qcom_icc_set(')
        self.execute(r"""
#define MAX_VCD 1
#define MAX_BCMS 1
#define CONFIG_XIAOMI_VERMEER 1
#define guard(t) (void)
static int hooks_lock;
enum { QCOM_ICC_BUCKET_AMC, QCOM_ICC_BUCKET_WAKE, QCOM_ICC_BUCKET_SLEEP };
struct qcom_icc_bcm { int enable_mask, vote_x[3], vote_y[3]; int *list, *ws_list; };
struct tcs_cmd { int value; };
struct bcm_voter { int commit_list,ws_list; bool preserve_cache; struct tcs_cmd wake_cmds[1]; int dev; };
struct qcom_icc_provider { struct bcm_voter *voter; };
struct icc_node { struct qcom_icc_provider *provider; };
struct hooks {
    void (*adjust_sleep)(struct bcm_voter *,struct qcom_icc_bcm *);
    bool (*use_sleep_cache)(struct bcm_voter *);
    int (*cache_sleep)(int,struct tcs_cmd *,int *);
};
static struct hooks *hooks;
static struct qcom_icc_bcm item;
static int invalidations, fail=-EBUSY, current_value, applied, pair_fail, wake=42, sleep_value=41;
#define mutex_lock(l) ((void)0)
#define mutex_unlock(l) ((void)0)
#define list_for_each_entry(b,h,m) for(b=*(h)?&item:NULL;b;b=NULL)
#define list_for_each_entry_safe(b,t,h,m) for(b=*(h)?&item:NULL,t=NULL;b;b=t)
#define list_del_init(l) (**(l)=0)
#define list_empty(h) (!*(h))
#define list_add_tail(l,h) (*(h)=1)
#define list_sort(...) ((void)0)
#define bcm_aggregate_mask(b) bcm_aggregate(b)
#define bcm_aggregate(b) (applied=current_value)
#define tcs_list_gen(v,b,c,n) do { (n)[0]=(v)->commit_list; (c)[0].value=item.vote_x[b]; } while(0)
#define rpmh_invalidate(d) (invalidations++)
#define rpmh_write_batch(d,s,c,n) ((void)(c),fail)
#define pr_err(...) ((void)0)
#define to_qcom_provider(p) (p)
#define IS_ENABLED(x) 1
#define of_machine_is_compatible(x) 1
static int vermeer_rpmh_replace_batch(int d,struct tcs_cmd *w,struct tcs_cmd *s,int *n,bool floor) {
    if (pair_fail) return -ENOMEM;
    wake=w->value; sleep_value=s->value;
    return 0;
}
""" + src[start:src.index('\n}', start)+2] + icc[set_start:icc.index('\n}',set_start)+2] + r"""
int main(void) {
    struct bcm_voter voter={1,1,true};
    struct qcom_icc_provider p={&voter};
    struct icc_node node={&p};
    item.list=&voter.commit_list; item.ws_list=&voter.ws_list;
    current_value=77;
    assert(qcom_icc_set(&node,NULL)==-EBUSY);
    assert(!invalidations && voter.commit_list && wake==42 && sleep_value==41);
    current_value=23; fail=0; pair_fail=1;
    item.vote_x[1]=23; item.vote_x[2]=4;
    assert(qcom_icc_set(&node,NULL)==-ENOMEM);
    assert(voter.commit_list && wake==42 && sleep_value==41);
    pair_fail=0;
    assert(!qcom_icc_set(&node,NULL));
    assert(applied==23 && !invalidations && !voter.commit_list && wake==23 && sleep_value==4);
    voter.commit_list=1; item.vote_x[2]=23;
    assert(!qcom_icc_set(&node,NULL));
    assert(invalidations==1 && !voter.ws_list && !voter.commit_list);
    return 0;
}
""")

    def test_rpmh_control_readback_budget(self):
        src = (ROOT / 'drivers/soc/qcom/rpmh-rsc.c').read_text()
        policy = (ROOT / 'drivers/soc/qcom/rpmh-vermeer.c').read_text()
        poll = policy[policy.index('static bool rpmh_poll_interrupted('):
                      policy.index('/* Return with drv->lock')]
        start = src.index('static bool rpmh_active_write(')
        end = src.index('static bool rpmh_disarm(', start)
        send = src[src.index('int rpmh_rsc_send_data('):]
        self.assertLess(send.index('!in_task() || irqs_disabled()'), send.index('might_sleep();'))
        self.assertLess(send.index('!preemptible()'), send.index('might_sleep();'))
        self.assertLess(send.index('rpmh_wait_for_tcs(drv, tcs, msg)'),
                        send.index('set_bit(tcs_id, drv->tcs_in_use)'))
        self.execute(r"""
typedef uint32_t u32;
struct rsc_drv { int unused; };
static unsigned int reads, writes, delays, sleeps, accept;
static u32 data;
#define __iomem
#define USEC_PER_SEC 1000000
#define CONFIG_FREEZER 1
#define IS_BUILTIN(c) 1
#define READ_ONCE(x) (x)
static bool pm_freezing, suspended, freeze_on_poll;
#define pm_suspend_in_progress() suspended
#define tcs_reg_addr(d,r,i) (&data)
#define writel(v,a) do { writes++; data=(v); } while(0)
#define readl(a) (++reads>=accept ? *(u32 *)(a) : 0)
#define udelay(n) (delays+=(n))
#define readl_poll_timeout(a,v,c,d,t) ({ assert((t)==USEC_PER_SEC && (d)>0); sleeps++; \
    pm_freezing=freeze_on_poll; (v)=readl(a); if (freeze_on_poll) assert(c); (c)?0:-1; })
""" + poll + src[start:end] + r"""
int main(void) {
    accept=12;
    assert(!rpmh_active_write(NULL,0,0,1,false));
    assert(reads==11 && delays==10 && !sleeps && writes==1);
    reads=0;
    assert(rpmh_active_write(NULL,0,0,1,true));
    assert(sleeps==1 && writes==2);
    accept=100;
    assert(!rpmh_active_write(NULL,0,0,1,true));
    assert(sleeps==2 && writes==3);
    freeze_on_poll=true;
    assert(!rpmh_active_write(NULL,0,0,1,true));
    assert(pm_freezing && sleeps==3);
    assert(!rpmh_active_write(NULL,0,0,1,true));
    pm_freezing=false; suspended=true;
    assert(!rpmh_active_write(NULL,0,0,1,true));
    assert(sleeps==3 && writes==6);
    accept=1;
    assert(rpmh_active_write(NULL,0,0,1,true) && sleeps==3);
    return 0;
}
""")

    def test_rpmh_reservation_and_late_irq(self):
        src = (ROOT / 'drivers/soc/qcom/rpmh-rsc.c').read_text()
        src += (ROOT / 'drivers/soc/qcom/rpmh-vermeer.c').read_text()
        busy = src[src.index('static bool rpmh_rsc_ctrlr_is_busy('):].split('\n}', 1)[0]
        self.assertNotIn('schedule_work', busy)
        self.assertIn('.resume_early = rpmh_reap_pm_pending,', src)
        self.assertIn('.suspend_late = rpmh_reap_pm_pending,', src)
        self.assertIn('queue_work(system_freezable_wq, &drv->reap_work)', src)
        self.assertNotIn('rpmh_check_stalled', busy)
        self.assertIn('timer_setup(&drv->reap_timer, rpmh_check_stalled, TIMER_DEFERRABLE)', src)
        self.assertLess(src.index('devm_work_autocancel('), src.index('rpmh_stop_reap_timer, drv'))
        def body(name):
            start = src.index(name)
            return src[start:src.index('\n}', start) + 2]
        self.execute(r"""
#define CONFIG_XIAOMI_VERMEER 1
typedef uint32_t u32;
typedef int irqreturn_t;
struct tcs_cmd { u32 addr; };
struct tcs_request { int num_cmds; struct tcs_cmd *cmds; };
#include <string.h>
struct rpmh_request { struct tcs_request msg; struct tcs_cmd cmd[16]; };
struct work_struct { int queued; bool pending; };
struct timer_list { bool pending; unsigned long expires; };
#define timer_container_of(v,t,m) container_of(t,typeof(*v),m)
#define timer_pending(t) ((t)->pending)
#define mod_timer(t,e) do { (t)->pending=true; (t)->expires=(e); } while (0)
static unsigned long jiffies;
static int reports, errors, commits;
#define time_before(a,b) ((long)((a)-(b))<0)
#define RPMH_TIMEOUT_MS 10
typedef uint64_t u64;
static u64 slept;
#define RPMH_TIMEOUT_NS 100ULL
#define ktime_get_boottime_ns() (jiffies*10ULL+slept)
#define timer_reduce(t,e) do { if (!(t)->pending || time_before(e,(t)->expires)) mod_timer(t,e); } while(0)
#define udelay(n) ((void)0)
#define nsecs_to_jiffies(n) ((n)/10)
struct device { struct rsc_drv *data; };
#define dev_get_drvdata(d) ((d)->data)
#define timer_delete_sync(t) do { assert(!drv->lock); (t)->pending=false; } while(0)
#define queue_work(q,w) do { assert(!drv->lock); (w)->queued++; (w)->pending=true; } while(0)
#define cancel_work_sync(w) do { assert(!drv->lock && drv->reap_paused && !drv->reap_timer.pending); (w)->pending=false; } while(0)
#define lockdep_assert_held(l) ((void)0)
#define CMD_STATUS_ISSUED (1U<<8)
#define CMD_STATUS_COMPL (1U<<16)
static void report(const char *f,int i,...) { assert(i==2); if (strstr(f,"deferred")) errors++; else reports++; }
#define dev_err_ratelimited(d,...) report(__VA_ARGS__)
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
struct tcs_group { int offset,num_tcs,type; u32 mask; const struct tcs_request *req[3]; };
struct notifier_block { int dummy; };
enum { PM_SUSPEND_PREPARE, PM_HIBERNATION_PREPARE, PM_RESTORE_PREPARE,
       PM_POST_SUSPEND, PM_POST_HIBERNATION, PM_POST_RESTORE, NOTIFY_DONE, NOTIFY_OK };
struct rsc_drv {
    struct notifier_block wait_pm;
    u32 post_seq;
    bool freezing;
    struct tcs_group tcs[2];
    unsigned long tcs_in_use;
    struct rpmh_request slot_copy[3];
    struct timer_list reap_timer; u32 reap_targets;
    struct work_struct reap_work;
    u64 deadline_ns[12]; bool reap_paused;
    u32 tcs_armed,stalled,cleanup,masked; int lock,tcs_base,regs[7],tcs_wait,num_tcs;
};
enum { ACTIVE_TCS, WAKE_TCS, RSC_DRV_IRQ_STATUS, RSC_DRV_IRQ_CLEAR, RSC_DRV_CMD_ENABLE, RSC_DRV_CONTROL, RSC_DRV_IRQ_ENABLE };
static unsigned long status, mask;
static int done,cleared,triggered,inject;
static struct rsc_drv drv;
#define IS_ERR(t) (!(t))
#define get_tcs_for_msg(d,m) ((d)->tcs)
#define test_bit(i,b) ((b)&(1UL<<(i)))
#define clear_bit(i,b) ((b)&=~(1UL<<(i)))
#define spin_lock(l) do { assert(!*(l)); *(l)=1; } while(0)
#define spin_unlock(l) do { assert(*(l)); *(l)=0; } while(0)
#define scoped_guard(t,l) for(int *s __attribute__((cleanup(release))) = acquire(l); *s; *s=0)
static int *acquire(int *l) { spin_lock(l); return l; }
static void release(int **l) { if (**l) spin_unlock(*l); }
#define guard(t) int *held __attribute__((cleanup(release))) = acquire
#define BIT(i) (1UL<<(i))
#define TCS_AMC_MODE_TRIGGER 2
#define TCS_AMC_MODE_ENABLE 1
#define for_each_set_bit_from(i,b,n) for (;i<(n);i++) if(test_bit(i,b))
#define for_each_set_bit(i,b,n) for (i=0;i<(n);i++) if(test_bit(i,*(b)))
#define MAX_CMDS_PER_TCS 16
#define MAX_TCS_NR 12
#define BITS_PER_TYPE(t) 32
#define read_tcs_reg(d,r,i) mask
#define read_tcs_cmd(d,r,i,j) 123
#define cmd_db_match_resource_addr(a,b) ((a)==(b))
static u32 irq_enable=28;
static bool block_irq, delay_mask;
#define readl(x) ((x)==RSC_DRV_IRQ_ENABLE ? irq_enable : status_read())
static u32 posted, stuck;
static u32 status_read(void) {
    assert(drv.lock);
    status &= ~(posted & ~stuck);
    posted=0;
    return status;
}
#define writel_relaxed(v,a) clear_status(v)
static void clear_status(u32 bits) { assert(drv.lock); posted |= bits; }
""" + body('enum rpmh_reap_source {') + r""";
static u32 rpmh_rsc_reap(struct rsc_drv *d,enum rpmh_reap_source source);
static void disarm(struct rsc_drv *d) {
    assert(!d->lock);
    if (inject) {
        unsigned long reserved=d->tcs_in_use;
        inject=0;
        rpmh_rsc_reap(d,RPMH_REAP_IRQ);
        assert(!posted && d->tcs_in_use==reserved);
    }
}
static int fail_write, slow_writes;
static bool rpmh_active_write(struct rsc_drv *d,int reg,int id,u32 val,bool slow) {
    if (slow) slow_writes++;
    disarm(d);
    if (fail_write && !--fail_write) return false;
    if (reg==RSC_DRV_CMD_ENABLE) { mask=0; cleared++; }
    return true;
}
#define __tcs_buffer_write(d,i,o,m) ((void)0)
#define rpmh_commit_active(c,m) do { assert(drv->lock); commits++; } while(0)
#define write_tcs_reg(d,r,i,v) do { assert((d)->lock); if (v) triggered++; else { mask=0; cleared++; } } while (0)
#define get_req_from_tcs(d,i) ((d)->tcs->req[(i)-(d)->tcs->offset])
#define trace_rpmh_tx_done(d,i,r) assert(r)

#define enable_tcs_irq(d,i,e) do { if (!(e)) { if (!delay_mask) irq_enable &= ~BIT(i); } else if (!block_irq) irq_enable |= BIT(i); } while(0)
static int wakes;
#define rpmh_dispatch_retries(d) assert(!(d)->freezing)
#define wake_up(x) (wakes++)
#define rpmh_tx_done(r) do { assert(drv->lock); done++; } while(0)
#define IRQ_HANDLED 1
""" + body('const struct tcs_request *rpmh_slot_copy(') +
        body('static bool rpmh_disarm(') + body('static bool rpmh_irq_matches(') +
        body('static void rpmh_mask_slot(') +
        body('static void rpmh_defer_cleanup(') + body('static int rpmh_start_active(') +
        body('static u32 rpmh_rsc_reap(') +
        body('u32 rpmh_pending_irqs(') + body('void rpmh_reap_pending(') +
        body('void rpmh_rsc_detach(') + body('static int check_for_req_inflight(') +
        body('static irqreturn_t tcs_tx_done(') + body('static void rpmh_scan_stalled(') +
        body('static void rpmh_check_stalled(') + body('static int rpmh_reap_prepare(') +
        body('static int rpmh_reap_pm_pending(') + body('static void rpmh_reap_complete(') +
        body('static void rpmh_reap_work(') + body('static int rpmh_wait_pm_notify(') + r"""
static int find_free_tcs(struct tcs_group *g) {
    for(int i=g->offset;i<g->offset+g->num_tcs;i++)
        if (!(drv.tcs_in_use & BIT(i))) return i;
    return -EBUSY;
}
static int during_wait;
static bool abort_on_unlock;
static void simulate_wait(void) {
    int before=wakes;
    assert(!drv.lock && during_wait);
    if (during_wait==1) {
        fail_write=1; status=4; tcs_tx_done(0,&drv);
    } else if (during_wait==3) {
        assert(!drv.freezing && drv.cleanup==4);
        jiffies++;
        rpmh_check_stalled(&drv.reap_timer);
        rpmh_reap_work(&drv.reap_work);
    } else {
        rpmh_wait_pm_notify(&drv.wait_pm,PM_SUSPEND_PREPARE,NULL);
    }
    assert(wakes>before);
    during_wait=0;
}
#define spin_unlock_irq(l) do { spin_unlock(l); if (abort_on_unlock) { \
    abort_on_unlock=false; rpmh_wait_pm_notify(&drv->wait_pm,PM_POST_SUSPEND,NULL); } } while (0)
#define spin_lock_irq(l) spin_lock(l)
#define wait_event_lock_irq_timeout(q,c,l,t) ({ long remain=(t); if (!(c)) { \
    spin_unlock(&(l)); simulate_wait(); spin_lock(&(l)); assert(c); remain--; } remain; })
""" + body('int rpmh_claim_tcs_for_req(') + body('int rpmh_wait_for_tcs(') + r"""
int main(void)
{
    struct tcs_group *g=drv.tcs;
    struct tcs_cmd a={123}, b={456};
    struct rpmh_request batch[2]={{{1,&a}},{{1,&b}}}, other={{1,&b}};
    drv.regs[RSC_DRV_IRQ_ENABLE]=RSC_DRV_IRQ_ENABLE;
    drv.regs[RSC_DRV_CMD_ENABLE]=RSC_DRV_CMD_ENABLE;
    g->offset=2; g->num_tcs=3; g->mask=28; g->req[0]=&batch[0].msg;
    drv.tcs_in_use=4; drv.num_tcs=5;
    /* Stale status must not complete a reservation before trigger. */
    status=4; tcs_tx_done(0,&drv);
    assert(!status && drv.tcs_in_use==4 && !done && !cleared);
    status=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    assert(!status && triggered==1 && drv.tcs_armed==4);
    assert(!mask && check_for_req_inflight(&drv,g,&batch[0].msg)==-EBUSY);
    assert(!check_for_req_inflight(&drv,g,&other.msg));
    g->req[1]=&batch[1].msg; g->req[2]=&other.msg; drv.tcs_in_use=28;
    drv.tcs_armed=28; rpmh_rsc_detach(&drv,batch,2);
    assert(g->req[0]==&drv.slot_copy[0].msg && g->req[1]==&drv.slot_copy[1].msg);
    assert(g->req[2]==&other.msg && !mask);
    batch[0].msg.cmds=NULL;
    assert(g->req[0]->cmds[0].addr==123);
    batch[0].msg.cmds=&a;
    assert(drv.tcs_in_use==28 && check_for_req_inflight(&drv,g,&batch[0].msg)==-EBUSY);
    inject=1; status=12; tcs_tx_done(0,&drv);
    assert(drv.tcs_in_use==16 && !done && cleared==2);
    status=16; tcs_tx_done(0,&drv); tcs_tx_done(0,&drv);
    assert(!drv.tcs_in_use && done==1 && cleared==3 && !drv.lock && !g->req[2]);
    /* Lost IRQ with a latched status is recoverable without another IRQ. */
    g->req[0]=&other.msg; status=drv.tcs_armed=drv.tcs_in_use=4;
    rpmh_rsc_detach(&drv,&other,1);
    assert(!status && !drv.tcs_in_use && !g->req[0] && done==2 && cleared==4);
    /* No IRQ and no completion: keep the slot, veto sleep, no polling loop. */
    g->req[0]=rpmh_slot_copy(&drv,0,&other.msg);
    drv.tcs_in_use=4; jiffies=100; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    jiffies=109; rpmh_check_stalled(&drv.reap_timer); assert(!drv.reap_work.queued);
    assert(drv.reap_timer.expires==110);
    jiffies=110; rpmh_check_stalled(&drv.reap_timer); assert(drv.reap_work.queued==1);
    rpmh_check_stalled(&drv.reap_timer); assert(drv.reap_work.queued==1);
    rpmh_reap_work(&drv.reap_work);
    assert(drv.tcs_in_use==4 && drv.tcs_armed==4 && reports==1 && done==2);
    for (int i=0;i<100;i++) rpmh_check_stalled(&drv.reap_timer);
    assert(drv.reap_work.queued==1 && reports==1 && !mask);
    assert(check_for_req_inflight(&drv,g,&other.msg)==-EBUSY);
    assert(!check_for_req_inflight(&drv,g,&batch[0].msg));
    status=4; rpmh_check_stalled(&drv.reap_timer); assert(drv.reap_work.queued==2);
    rpmh_reap_work(&drv.reap_work);
    assert(!drv.tcs_in_use && !g->req[0] && done==2 && cleared==5);
    /* Queued work from an older generation cannot retire a new vote. */
    g->req[0]=&other.msg; drv.tcs_in_use=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    rpmh_reap_work(&drv.reap_work);
    assert(!drv.stalled && drv.tcs_in_use==4 && reports==1);
    jiffies+=10; rpmh_check_stalled(&drv.reap_timer); assert(drv.reap_targets==4);
    status=4; tcs_tx_done(0,&drv); assert(done==3 && !drv.tcs_in_use);
    g->req[0]=&other.msg; drv.tcs_in_use=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    status=4; rpmh_reap_work(&drv.reap_work);
    assert(status==4 && drv.tcs_in_use==4 && done==3 && !drv.reap_targets);
    /* Only slot 2 is overdue. Slot 3 and the DCVS status must be untouched. */
    jiffies+=10; rpmh_check_stalled(&drv.reap_timer);
    g->req[1]=&batch[1].msg; drv.tcs_in_use|=8; assert(!rpmh_start_active(&drv,g,3,g->req[1]));
    status=12|128; rpmh_reap_work(&drv.reap_work);
    assert(status==(8|128) && drv.tcs_in_use==8 && done==4);
    tcs_tx_done(0,&drv); assert(status==128 && !drv.tcs_in_use && done==5);
    drv.reap_timer.pending=false;
    rpmh_check_stalled(&drv.reap_timer); assert(!drv.reap_timer.pending);
    struct device dev={&drv};
    int queued=drv.reap_work.queued;
    g->req[0]=&other.msg; drv.tcs_in_use=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    assert(drv.reap_timer.pending && !rpmh_reap_prepare(&dev));
    slept+=95;
    rpmh_check_stalled(&drv.reap_timer);
    assert(!drv.reap_timer.pending && drv.reap_work.queued==queued);
    rpmh_reap_complete(&dev);
    assert(drv.reap_timer.pending && drv.reap_timer.expires==jiffies+1);
    assert(!rpmh_reap_prepare(&dev));
    status=4; tcs_tx_done(0,&drv);
    assert(done==6 && !drv.tcs_in_use);
    g->req[0]=&other.msg; drv.tcs_in_use=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    assert(!drv.reap_timer.pending);
    assert(!rpmh_reap_pm_pending(&dev) && drv.tcs_in_use==4);
    slept+=1ULL<<40;
    status=4; rpmh_check_stalled(&drv.reap_timer);
    assert(!drv.reap_timer.pending && drv.reap_work.queued==queued);
    rpmh_reap_complete(&dev);
    assert(drv.reap_work.queued==queued && !drv.reap_targets && !drv.reap_timer.pending);
    assert(done==7 && !drv.tcs_in_use && reports==1);
    /* Cancel frozen work before suspend_late and slot reuse. */
    g->req[0]=&other.msg; drv.tcs_in_use=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    jiffies+=10; rpmh_check_stalled(&drv.reap_timer);
    assert(drv.reap_targets==4 && drv.reap_work.pending && !rpmh_reap_prepare(&dev));
    assert(!drv.reap_targets && !drv.reap_work.pending);
    status=4; assert(!rpmh_reap_pm_pending(&dev));
    assert(done==8 && !drv.reap_targets && !drv.tcs_in_use);
    g->req[0]=&other.msg; drv.tcs_in_use=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    rpmh_reap_complete(&dev);
    status=4; rpmh_reap_work(&drv.reap_work);
    assert(done==8 && drv.tcs_in_use==4 && status==4);
    /* Lost IRQ after suspend_late: resume_early drains before thaw. */
    status=0; assert(!rpmh_reap_prepare(&dev));
    assert(!rpmh_reap_pm_pending(&dev) && drv.tcs_in_use==4);
    slept+=1000; status=12; assert(!rpmh_reap_pm_pending(&dev));
    assert(status==8 && done==9);
    tcs_tx_done(0,&drv);
    rpmh_reap_complete(&dev);
    assert(done==9 && !drv.tcs_in_use && !drv.reap_work.pending && !drv.reap_timer.pending);
    /* An aborted suspend must reconstruct cancelled targets without an IRQ. */
    g->req[0]=&other.msg; drv.tcs_in_use=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    jiffies+=10; rpmh_check_stalled(&drv.reap_timer);
    assert(drv.reap_work.pending && !rpmh_reap_prepare(&dev));
    assert(!drv.reap_work.pending && !drv.reap_targets);
    rpmh_reap_complete(&dev);
    assert(drv.reap_work.pending && drv.reap_targets==4);
    status=4; rpmh_reap_work(&drv.reap_work);
    assert(done==10 && !drv.tcs_in_use);
    /* An IRQ interrupts resume_early disarm. A delayed IRQ then sees the
       next owner's reservation, before the new trigger. */
    assert(!rpmh_reap_prepare(&dev));
    g->req[0]=&other.msg; drv.tcs_in_use=4; assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    status=4; inject=1; assert(!rpmh_reap_pm_pending(&dev));
    assert(done==11 && !drv.tcs_in_use && !posted && !inject);
    g->req[0]=&batch[0].msg; drv.tcs_in_use=4;
    status=4; tcs_tx_done(0,&drv);
    assert(!posted && !status && done==11 && drv.tcs_in_use==4);
    assert(!rpmh_start_active(&drv,g,2,g->req[0]));
    tcs_tx_done(0,&drv);
    assert(done==11 && drv.tcs_armed==4);
    /* Completion after resume_early, still below the timeout. */
    status=4; rpmh_reap_complete(&dev);
    assert(done==12 && !drv.tcs_in_use && !drv.reap_timer.pending && !posted);
    /* A stale W1C that won't drain must not publish or trigger a vote. */
    g->req[0]=&other.msg; drv.tcs_in_use=4; stuck=status=4;
    int old=triggered;
    assert(rpmh_start_active(&drv,g,2,&other.msg)==-EIO);
    assert(triggered==old && commits==old && drv.cleanup==4 && drv.masked==4);
    assert(g->req[0]==&drv.slot_copy[0].msg && drv.tcs_in_use==4);
    tcs_tx_done(0,&drv); assert(done==12 && !drv.tcs_armed);
    stuck=0; jiffies+=10; rpmh_check_stalled(&drv.reap_timer);
    rpmh_reap_work(&drv.reap_work);
    assert(done==12 && !drv.cleanup && !drv.tcs_in_use && !status);
    /* Each disarm phase, command clear, and final W1C can fail separately. */
    for (int step=1;step<=4;step++) {
        g->req[0]=&other.msg; drv.tcs_in_use=4;
        assert(!rpmh_start_active(&drv,g,2,&other.msg) && !drv.masked);
        assert(!rpmh_reap_prepare(&dev));
        int before=wakes;
        status=4;
        if (step==4) stuck=4; else fail_write=step;
        rpmh_reap_complete(&dev);
        assert(drv.cleanup==4 && drv.tcs_in_use==4 && !drv.tcs_armed);
        assert(check_for_req_inflight(&drv,g,&other.msg)==-EBUSY);
        tcs_tx_done(0,&drv); assert(done==11+step && wakes==before);
        stuck=0; jiffies+=10; rpmh_check_stalled(&drv.reap_timer);
        rpmh_reap_work(&drv.reap_work);
        assert(done==12+step && !drv.cleanup && !drv.tcs_in_use && wakes==before+1);
        assert(triggered==old+step && commits==triggered);
    }
    assert(errors==5);
    block_irq=true;
    g->req[0]=&other.msg; drv.tcs_in_use=4;
    assert(rpmh_start_active(&drv,g,2,&other.msg)==-EIO);
    assert(errors==6 && triggered==old+4 && drv.cleanup==4 && drv.masked==4);
    assert(drv.reap_timer.expires==jiffies+1);
    /* The first cleanup retry must beat the synchronous caller timeout. */
    block_irq=false; jiffies++; rpmh_check_stalled(&drv.reap_timer);
    int slow=slow_writes;
    fail_write=1; rpmh_reap_work(&drv.reap_work);
    assert(slow_writes==slow && drv.cleanup==4 && !drv.reap_targets);
    assert(drv.reap_timer.expires==jiffies+10);
    assert(!rpmh_reap_pm_pending(&dev) && drv.cleanup==4);
    jiffies+=10; rpmh_check_stalled(&drv.reap_timer);
    rpmh_reap_work(&drv.reap_work);
    assert(!drv.tcs_in_use && done==16);
    /* An IRQ cannot sleep. Frozen timers cannot prevent a PM retry. */
    g->req[0]=&other.msg; drv.tcs_in_use=4;
    assert(!rpmh_start_active(&drv,g,2,&other.msg));
    slow=slow_writes;
    status=4; fail_write=1; tcs_tx_done(0,&drv);
    assert(slow_writes==slow && drv.cleanup==4 && drv.reap_timer.expires==jiffies+1);
    assert(!rpmh_reap_prepare(&dev) && !rpmh_reap_pm_pending(&dev));
    assert(done==17 && !drv.tcs_in_use && slow_writes==slow);
    rpmh_reap_complete(&dev);
    assert(!drv.reap_timer.pending);
    /* A disable posted after its readback must still be undone at reuse.
       Keep a second active vote live during the first slot's cleanup. */
    g->req[0]=&other.msg; drv.tcs_in_use=4;
    assert(!rpmh_start_active(&drv,g,2,&other.msg));
    g->req[1]=&batch[0].msg; drv.tcs_in_use|=8;
    assert(!rpmh_start_active(&drv,g,3,&batch[0].msg));
    delay_mask=true; fail_write=1; status=4;
    tcs_tx_done(0,&drv);
    assert((irq_enable&12)==12 && drv.masked==4 && drv.cleanup==4 && drv.tcs_armed==8);
    delay_mask=false; irq_enable &= ~4;
    jiffies++; rpmh_check_stalled(&drv.reap_timer);
    rpmh_reap_work(&drv.reap_work);
    assert(done==18 && drv.tcs_in_use==8 && (irq_enable&12)==8);
    g->req[0]=&other.msg; drv.tcs_in_use|=4;
    assert(!rpmh_start_active(&drv,g,2,&other.msg));
    assert(!drv.masked && (irq_enable&12)==12);
    status=12; tcs_tx_done(0,&drv);
    assert(done==20 && !drv.tcs_in_use);
    /* Cleanup appears after the sender goes to sleep. */
    rpmh_wait_pm_notify(&drv.wait_pm,PM_SUSPEND_PREPARE,NULL);
    g->req[0]=&other.msg; drv.tcs_in_use=4;
    assert(!rpmh_start_active(&drv,g,2,&other.msg));
    during_wait=1; spin_lock(&drv.lock);
    assert(rpmh_wait_for_tcs(&drv,g,&other.msg)==2 && drv.lock);
    spin_unlock(&drv.lock);
    assert(!during_wait && !drv.cleanup && done==21);
    rpmh_wait_pm_notify(&drv.wait_pm,PM_POST_SUSPEND,NULL);
    /* Freeze starts while a sender waits for deferred cleanup. */
    g->req[0]=&other.msg; drv.tcs_in_use=4;
    assert(!rpmh_start_active(&drv,g,2,&other.msg));
    fail_write=1; status=4; tcs_tx_done(0,&drv);
    assert(!drv.freezing && drv.cleanup==4);
    during_wait=2; fail_write=1; spin_lock(&drv.lock);
    assert(rpmh_wait_for_tcs(&drv,g,&other.msg)==-EBUSY && drv.lock);
    assert(!during_wait && drv.tcs_in_use==4 && drv.freezing);
    assert(rpmh_wait_for_tcs(&drv,g,&batch[0].msg)==3 && drv.lock);
    /* PM_POST races with the sender dropping the RSC lock to help cleanup.
       Recheck the current PM state and let the thawed worker make progress. */
    abort_on_unlock=true; during_wait=3; fail_write=1;
    assert(rpmh_wait_for_tcs(&drv,g,&other.msg)==2 && drv.lock);
    assert(!during_wait && !drv.freezing && !drv.tcs_in_use);
    spin_unlock(&drv.lock);
    /* Backoff elapsed during sleep, before the worker could run. */
    g->req[0]=&other.msg; drv.tcs_in_use=4;
    assert(!rpmh_start_active(&drv,g,2,&other.msg));
    fail_write=1; status=4; tcs_tx_done(0,&drv);
    jiffies++; rpmh_check_stalled(&drv.reap_timer);
    fail_write=1; rpmh_reap_work(&drv.reap_work);
    assert(drv.cleanup==4 && drv.deadline_ns[2]>ktime_get_boottime_ns());
    rpmh_wait_pm_notify(&drv.wait_pm,PM_SUSPEND_PREPARE,NULL);
    slept+=1000; spin_lock(&drv.lock);
    assert(rpmh_wait_for_tcs(&drv,g,&other.msg)==2 && drv.lock);
    assert(!drv.cleanup && !drv.tcs_in_use);
    g->req[0]=&other.msg;
    drv.cleanup=drv.tcs_in_use=28;
    assert(rpmh_claim_tcs_for_req(&drv,g,&batch[0].msg)==-EAGAIN);
    spin_unlock(&drv.lock);
    rpmh_wait_pm_notify(&drv.wait_pm,PM_POST_SUSPEND,NULL);
    assert(!drv.freezing && rpmh_claim_tcs_for_req(&drv,g,&other.msg)==-EBUSY);
    return 0;
}
""")

    def test_ufs_resume_reset_publication(self):
        src = (ROOT / 'drivers/ufs/core/ufshcd.c').read_text()
        fn = src[src.rindex('static int ufshcd_reset_and_restore('):]
        self.execute(r"""
typedef uint32_t u32;
enum { UFSHCD_STATE_RESET, UFSHCD_STATE_OPERATIONAL, UFSHCD_STATE_ERROR,
       UFSHCD_STATE_EH_SCHEDULED_NON_FATAL };
struct ufs_hba {
    u32 saved_err, saved_uic_err;
    bool force_reset, eh, active, powered, linked;
    int ufshcd_state;
};
static int locked, attempts, published, reported, fault;
#define MAX_HOST_RESET_RETRIES 3
#define spin_lock_irqsave(l,f) do { assert(!locked); locked=1; (f)=0; } while (0)
#define spin_unlock_irqrestore(l,f) do { assert(locked && !(f)); locked=0; } while (0)
#define ufshcd_eh_in_progress(h) ((h)->eh)
#define ufshcd_is_link_off(h) (!(h)->linked)
#define ufshcd_is_ufs_dev_poweroff(h) (!(h)->powered)
#define ufshcd_is_link_active(h) ((h)->active)
#define ufshcd_is_ufs_dev_active(h) ((h)->active)
#define ufshcd_device_reset(h,pm) (fault==1 ? -EIO : 0)
#define scsi_report_bus_reset(h,c) do { assert(locked); reported++; } while (0)
#define vermeer_ufs_reset_locked(d,h,b) do { assert(locked && reported && (b)); published++; } while (0)
static int ufshcd_host_reset_and_restore(struct ufs_hba *h)
{
    assert(!locked);
    attempts++;
    if ((fault==2 && attempts==1) || fault==3)
        return -EIO;
    h->active=fault!=4;
    h->ufshcd_state=UFSHCD_STATE_OPERATIONAL;
    if (fault==5)
        h->saved_uic_err=1;
    return 0;
}
""" + fn[:fn.index('\n}')+2] + r"""
int main(void)
{
    for (fault=0; fault<=12; fault++) {
        struct ufs_hba h={.force_reset=fault==6, .eh=fault==7, .saved_err=fault==8,
            .powered=fault==10, .linked=fault==11,
            .ufshcd_state=fault==12 ? UFSHCD_STATE_EH_SCHEDULED_NON_FATAL : UFSHCD_STATE_OPERATIONAL};
        attempts=published=reported=0;
        assert(ufshcd_reset_and_restore(&h,fault!=9)==(fault==3 ? -EIO : 0));
        assert(!locked && reported==1 && published==(fault==0));
    }
    return 0;
}
""")

    def test_ufs_recovery_revokes_before_reset(self):
        src = (ROOT / 'drivers/ufs/core/ufshcd.c').read_text()
        for name, action in (
                ('ufshcd_link_recovery', 'ufshcd_device_reset(hba, false)'),
                ('ufshcd_schedule_eh_work', 'queue_work('),
                ('ufshcd_eh_device_reset_handler', 'ufshcd_issue_tm_cmd(')):
            with self.subTest(name=name):
                fn = src[src.rindex(' ' + name + '(struct '):].split('\n}', 1)[0]
                self.assertLess(fn.index('vermeer_ufs_reset_locked('), fn.index(action))
                self.assertIn('false);', fn[:fn.index(action)])

    def test_ufs_rail_failures(self):
        src = (ROOT / 'drivers/ufs/core/ufshcd.c').read_text()
        low = src[src.index('static void ufshcd_vreg_set_lpm(struct ufs_hba *hba)\n{'):]
        host = src[src.index('static void ufshcd_hba_vreg_set_lpm(struct ufs_hba *hba)\n{'):]
        self.execute(r"""
struct rail { bool always_on; };
struct ufs_hba {
    struct { struct rail *vcc; } vreg_info;
    struct { bool is_lu_power_on_wp; } dev_info;
    int dev_quirks;
};
static int fault, calls, revoked;
static int rail(int n) { calls = calls * 10 + n; return fault == n ? -EIO : 0; }
#define ufshcd_is_link_active(h) false
#define ufshcd_is_link_off(h) true
#define ufshcd_is_link_hibern8(h) false
#define ufshcd_can_aggressive_pc(h) false
#define ufshcd_is_ufs_dev_active(h) false
#define ufshcd_is_ufs_dev_poweroff(h) true
#define UFS_DEVICE_QUIRK_DELAY_BEFORE_LPM 1
#define usleep_range(a,b) ((void)0)
#define ufshcd_setup_vreg(h,on) rail(1)
#define ufshcd_toggle_vreg(d,r,on) rail(2)
#define ufshcd_config_vreg_lpm(h,r) rail(calls == 2 ? 3 : 4)
#define ufshcd_setup_hba_vreg(h,on) rail((on) ? 6 : 5)
#define ufshcd_invalidate_pm_reset(h) ((void)(h),revoked++)
""" + low[:low.index('\n}')+2] + host[:host.index('static int __ufshcd_wl_suspend')] + r"""
int main(void)
{
    struct ufs_hba h={0};
    for (fault=0; fault<=6; fault++) {
        calls=revoked=0;
        h.dev_info.is_lu_power_on_wp=fault>=2 && fault<=4;
        ufshcd_vreg_set_lpm(&h);
        ufshcd_hba_vreg_set_lpm(&h);
        ufshcd_hba_vreg_set_hpm(&h);
        assert(calls==(h.dev_info.is_lu_power_on_wp ? 23456 : 156));
        assert(revoked==(fault!=0));
    }
    return 0;
}
""")

    def test_ufs_pm_error_window(self):
        src = (ROOT / 'drivers/ufs/core/ufshcd.c').read_text()
        for name, action in (
                ('ufshcd_device_reset', 'ufshcd_vops_device_reset('),
                ('ufshcd_link_startup', 'UFS_EVT_LINK_STARTUP_FAIL,'),
                ('__ufshcd_wl_suspend', 'UFS_EVT_WL_SUSP_ERR,'),
                ('__ufshcd_wl_resume', 'UFS_EVT_WL_RES_ERR,'),
                ('ufshcd_suspend', 'UFS_EVT_SUSPEND_ERR,'),
                ('ufshcd_resume', 'UFS_EVT_RESUME_ERR,')):
            with self.subTest(name=name):
                fn = src[src.rindex('static int ' + name + '('):].split('\n}', 1)[0]
                self.assertLess(fn.index('ufshcd_invalidate_pm_reset(hba);'), fn.index(action))
        uic = src[src.index('static irqreturn_t ufshcd_update_uic_error('):].split('\n}', 1)[0]
        revoke = 'vermeer_ufs_reset_locked(hba->dev, hba->host, false);'
        self.assertIn(revoke, uic.split('UIC_PHY_ADAPTER_LAYER_LANE_ERR_MASK')[1].split('}')[0])
        self.assertIn(revoke, uic.split('UFS_EVT_DL_ERR,')[1].split('PA_INIT)')[0])
        self.assertNotIn(revoke, uic.split('UIC_DME_QOS_MASK')[1])
        self.assertNotIn(revoke, uic.split('UIC_PHY_ADAPTER_LAYER_GENERIC_ERROR')[1]
                         .split('REG_UIC_ERROR_CODE_DATA_LINK_LAYER')[0])

    def test_ufs_resume_reset_notification(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/storage.c').read_text()
        policy = src[src.index('#define POR_CLOSED'):src.index('static int __init vermeer_por_init')]
        error = (ROOT / 'drivers/scsi/scsi_error.c').read_text()
        reset = error[error.index('static void __scsi_report_device_reset('):]
        self.execute(r"""
#define CONFIG_XIAOMI_VERMEER 1
#define CONFIG_SCSI_UFSHCD 1
typedef uint64_t u64;
typedef uint8_t u8;
#define __ro_after_init
#define BIT_ULL(n) (1ULL << (n))
#define TYPE_DISK 0
#define SAM_STAT_CHECK_CONDITION 2
#define SUBMITTED_BY_BLOCK_LAYER 0
#define UNIT_ATTENTION 6
#define NSEC_PER_SEC 1000000000ULL
#define WRITE_ONCE(x,v) ((x)=(v))
#define unlikely(x) (x)
#define try_cmpxchg(p,o,n) __atomic_compare_exchange_n(p,o,n,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)
#define cmpxchg(p,o,n) ({ u64 prev=(o); try_cmpxchg(p,&prev,n); prev; })
#define lockdep_assert_held(l) ((void)0)
#define __shost_for_each_device(s,h) for (s=(h)->disks; s<(h)->disks+3; ++s)
struct device { bool of_node; };
struct scsi_device {
    struct Scsi_Host *host;
    int type, silence_suspend, expecting_cc_ua, was_reset;
    u64 vermeer_por_cookie;
};
struct scsi_sense_hdr { int sense_key, asc, ascq, deferred; };
struct scsi_cmnd {
    struct scsi_device *device;
    int submitter, result, raw;
    u64 vermeer_por_cookie;
    struct scsi_sense_hdr sense;
};
typedef uint32_t u32;
struct Scsi_Host { bool recovery; u32 vermeer_ufs_pm_stage; int vermeer_vcc_owner;
                   struct scsi_device disks[3]; };
struct ufs_hba { struct Scsi_Host *host; struct device *dev; };
static int actor=1;
#define task_pid_nr(t) actor
#define guard(type) (void)
#define host_lock recovery
static u64 now;
static bool busy, held;
#define spin_trylock_irqsave(l,f) ((f)=0, held=!busy)
#define spin_unlock_irqrestore(l,f) do { assert(held && !(f)); held=false; } while (0)
#define ktime_get_coarse_boottime_ns() (now / 1000 * 1000)
#define of_device_is_compatible(n,s) (n)
#define scsi_host_in_recovery(h) ((h)->recovery)
#define ktime_get_boottime_ns() now
#define scsi_cmd_to_rq(c) (c)
#define blk_rq_is_passthrough(c) ((c)->raw)
#define scsi_command_normalize_sense(c,s) (*(s)=(c)->sense,true)
#define scsi_sense_is_deferred(s) ((s)->deferred)
""" + (ROOT / 'include/uapi/regulator/regulator.h').read_text() + policy + reset[:reset.index('\n}')+2] + r"""
#define START(c) vermeer_por_start(NULL,&(c))
#define DONE(c) vermeer_por_done(NULL,&(c))
#define MATCH(c) vermeer_ufs_expected_por(&(c),1,false)
#define SUSPEND(ok) vermeer_ufs_suspend_locked(&dev,&host,(ok))
#define RESUME() vermeer_ufs_reset_locked(&dev,&host,true)
#define RAIL(v,e) por_rail_event_locked(&dev,&host,(v),(e))
#define PRE() RAIL(true,REGULATOR_EVENT_PRE_DISABLE)
#define BEGIN(on) vermeer_ufs_vcc_begin(&hba,on)
#define END(on) vermeer_ufs_vcc_end(&hba,on)
#define DROP() do { PRE(); RAIL(true,REGULATOR_EVENT_DISABLE); } while (0)
#define OFF() do { BEGIN(false); DROP(); END(false); } while (0)
#define ON() do { BEGIN(true); RAIL(true,REGULATOR_EVENT_ENABLE); END(true); } while (0)
#define RESET() do { now++; SUSPEND(true); OFF(); ON(); RESUME(); } while (0)
int main(void)
{
    struct device dev={true};
    struct Scsi_Host host={0};
    struct ufs_hba hba={&host,&dev};
    struct scsi_device *d=host.disks;
    struct scsi_cmnd ua={.device=d,.result=2,.sense={6,0x29,1,0}};
    struct scsi_cmnd good={.device=d}, a, b;
    for (int i=0; i<3; i++) {
        d[i].host=&host;
        d[i].silence_suspend=1;
        __scsi_report_device_reset(d+i,NULL);
    }
    d[2].type=30;
    RESET();
    assert(!d->vermeer_por_cookie);
    por_tracking=true;
    RESET(); assert(!d->vermeer_por_cookie);
    host.vermeer_ufs_pm_stage=POR_IDLE;
    /* A different consumer cannot supply missing events on a shared rail. */
    SUSPEND(true); BEGIN(false); END(false); DROP(); ON(); RESUME();
    assert(!d->vermeer_por_cookie);
    SUSPEND(true); BEGIN(false); actor=2; DROP(); actor=1; END(false);
    ON(); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); OFF(); BEGIN(true); END(true); RAIL(true,REGULATOR_EVENT_ENABLE);
    RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); OFF(); BEGIN(true); actor=2; RAIL(true,REGULATOR_EVENT_ENABLE);
    actor=1; END(true); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); OFF(); actor=2; ON(); actor=1; RESUME();
    assert(d->vermeer_por_cookie && !host.vermeer_vcc_owner);
    SUSPEND(true); BEGIN(false); PRE(); RAIL(false,REGULATOR_EVENT_FAIL);
    RAIL(true,REGULATOR_EVENT_DISABLE); END(false); ON(); RESUME();
    assert(!d->vermeer_por_cookie && !host.vermeer_vcc_owner);
    SUSPEND(true); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); ON(); OFF(); ON(); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); OFF(); OFF(); ON(); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); OFF(); RAIL(false,REGULATOR_EVENT_UNDER_VOLTAGE);
    ON(); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); RAIL(true,REGULATOR_EVENT_FORCE_DISABLE|REGULATOR_EVENT_DISABLE);
    ON(); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); OFF(); RAIL(false,REGULATOR_EVENT_DISABLE);
    RAIL(false,REGULATOR_EVENT_ENABLE); ON(); RESUME(); assert(d->vermeer_por_cookie);
    RAIL(false,REGULATOR_EVENT_FAIL); assert(!d->vermeer_por_cookie);
    RESET(); a=ua; START(a); DONE(a);
    RAIL(false,REGULATOR_EVENT_UNDER_VOLTAGE_WARN); assert(!MATCH(a));
    RESET(); PRE(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); BEGIN(false); PRE(); RAIL(true,REGULATOR_EVENT_ABORT_DISABLE); END(false);
    OFF(); ON(); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); RAIL(true,REGULATOR_EVENT_DISABLE); ON(); RESUME();
    assert(!d->vermeer_por_cookie);
    now++;
    RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(false); RESUME(); assert(!d->vermeer_por_cookie);
    SUSPEND(true); vermeer_ufs_reset_locked(&dev,&host,false);
    RESUME(); assert(!d->vermeer_por_cookie);
    RESET(); assert(d->vermeer_por_cookie);
    RESUME(); assert(!d->vermeer_por_cookie);
    for (int i=0; i<14; i++) {
        a=ua;
        host.recovery=false;
        d->expecting_cc_ua=1;
        RESET();
        assert(!d[2].vermeer_por_cookie);
        START(a);
        switch (i) {
        case 0: now+=2*NSEC_PER_SEC; break;
        case 1: __scsi_report_device_reset(d,NULL); break;
        case 2: now+=5*NSEC_PER_SEC; break;
        case 3: host.recovery=true; break;
        case 4: d->expecting_cc_ua=0; break;
        case 5: vermeer_por_revoke(NULL,&a); break;
        case 6: vermeer_ufs_reset_locked(&dev,&host,false); break;
        case 7: a.submitter=1; break;
        case 8: a.result=0; break;
        case 9: a.raw=1; break;
        case 10: a.sense.ascq=3; break;
        case 11: a.sense.deferred=1; break;
        case 12: a.sense.asc=0x28; break;
        case 13: a.sense.sense_key=4; break;
        }
        DONE(a);
        assert(MATCH(a)==(i==0));
        assert(!MATCH(a));
    }
    /* A GOOD response can pass the UA before or after scsi_done(). */
    for (int order=0;order<2;order++) {
        RESET(); a=ua; START(a); START(good);
        if (order) DONE(good);
        DONE(a);
        if (!order) DONE(good);
        assert(MATCH(a) && !MATCH(good) && !MATCH(a));
    }
    /* A later dispatch cannot claim an earlier batch, even on tag reuse. */
    RESET(); START(good); DONE(good); START(a); DONE(a); assert(!MATCH(a));
    RESET(); START(a); DONE(a); START(a); DONE(a); assert(!MATCH(a));
    /* Old completions, timeouts and delayed sense must not consume a new reset. */
    RESET(); START(a); RESET(); b=ua; START(b);
    DONE(a); vermeer_por_revoke(NULL,&a); DONE(b);
    assert(!MATCH(a) && MATCH(b));
    RESET(); START(a); DONE(a); RESET(); START(b); DONE(b);
    assert(!MATCH(a) && MATCH(b));
    RESET(); START(a); DONE(a); __scsi_report_device_reset(d,NULL); assert(!MATCH(a));
    RESET(); START(a); START(b); DONE(a); DONE(b); assert(!MATCH(a) && !MATCH(b));
    RESET(); START(a); DONE(a); now+=5*NSEC_PER_SEC; assert(!MATCH(a));
    RESET(); START(a); DONE(a); busy=true; assert(!MATCH(a));
    busy=false; assert(!MATCH(a) && !held && !d->vermeer_por_cookie);
    RESET(); START(a); DONE(a); vermeer_ufs_reset_locked(&dev,&host,false);
    assert(!MATCH(a) && !held && !d[1].vermeer_por_cookie);
    RESET(); START(a); DONE(a); host.recovery=true; assert(!MATCH(a));
    host.recovery=false;
    RESET(); b.device=d+1; START(a); START(b); DONE(b); DONE(a);
    assert(MATCH(a) && MATCH(b));
    return 0;
}
""")

    def test_vermeer_timerfd_resume(self):
        src = (ROOT / 'fs/timerfd.c').read_text()
        board = (ROOT / 'drivers/platform/xiaomi/vermeer/suspend.c').read_text()
        policy = board[board.index('bool vermeer_timerfd_sleep_only'):
                       board.index('#ifdef CONFIG_XIAOMI_VERMEER_DEBUG')]
        helper = src[src.index('static bool timerfd_rebase_sleep'):]
        notify = src[src.index('static void timerfd_notify_clock_change'):
                     src.index('void timerfd_clock_was_set')]
        self.execute(r"""
#define CONFIG_XIAOMI_VERMEER 1
#define CONFIG_SUSPEND 1
#define CLOCK_REALTIME 0
#define TFD_TIMER_CANCEL_ON_SET 2
#define KTIME_MAX INT64_MAX
#define ktime_sub(a,b) ((a)-(b))
#define hrtimer_get_expires(p) (*(p))
#define ktime_mono_to_any(t,off) boot_now
#define ktime_mono_to_real(t) real
#define list_for_each_entry_rcu(ctx,list,node) for (ctx=&watch;ctx;ctx=NULL)
#define rcu_read_lock()
#define rcu_read_unlock()
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) ((void)(f))
#define wake_up_locked_poll(q,e) (++wakes)
typedef int64_t ktime_t, s64;
struct timerfd_ctx {
    int clockid, settime_flags, ticks, might_cancel;
    struct { ktime_t tmr; } t;
    ktime_t moffs, boot_offset;
};
static struct timerfd_ctx watch;
static bool vermeer_sleep_clock;
static int wakes;
static ktime_t boot_now, real;
""" + policy + helper[:helper.index('#endif')] + notify + r"""
int main(void)
{
    struct timerfd_ctx base = {.moffs=100, .boot_offset=10, .settime_flags=3, .might_cancel=1};
    real=120; boot_now=30;
    watch=base;
    timerfd_notify_clock_change(true);
    assert(wakes==1 && watch.moffs==KTIME_MAX);
    vermeer_sleep_clock=true;
    watch=base;
    timerfd_notify_clock_change(true);
    assert(wakes==1 && !watch.ticks && watch.moffs==120 && watch.boot_offset==30);
    real+=7; boot_now+=7;
    timerfd_notify_clock_change(true);
    assert(wakes==1 && watch.moffs==127 && watch.boot_offset==37);
    real++; /* clock step concurrent with resume */
    timerfd_notify_clock_change(true);
    assert(wakes==2 && watch.ticks==1 && watch.moffs==KTIME_MAX);
    real=120; boot_now=30;
    watch=base; watch.t.tmr=500;
    timerfd_notify_clock_change(true);
    assert(wakes==3);
    watch=base; watch.clockid=8;
    timerfd_notify_clock_change(true);
    assert(wakes==4);
    watch=base;
    timerfd_notify_clock_change(false);
    assert(wakes==5 && watch.moffs==KTIME_MAX);
    assert(!timerfd_rebase_sleep(&watch,real) && watch.moffs==KTIME_MAX);
    return 0;
}
""")

    def test_timer_source_generation(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/timerfd.c').read_text()
        self.execute(r"""
#include <stdio.h>
#include <string.h>
typedef int pid_t;
typedef unsigned long long u64;
typedef long long s64;
#define DEFINE_PER_CPU(type, name) type name
#define DEFINE_RAW_SPINLOCK(name) int name
#define this_cpu_ptr(p) (p)
#define raw_spin_lock_irqsave(l,f) ((void)(l), (f)=0)
#define raw_spin_unlock_irqrestore(l,f) ((void)(f))
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(*(a)))
#define pm_suspend_target_state 1
#define PM_SUSPEND_TO_IDLE 1
#define arch_timer_read_counter() 192000ULL
#define ktime_get_boottime_ns() 10000000ULL
#define div_u64(a,b) ((a)/(b))
#define NSEC_PER_MSEC 1000000
static char line[256];
#define pr_info_ratelimited(...) snprintf(line, sizeof(line), __VA_ARGS__)
""" + src[src.index('struct timer_origin {'):src.index('static int __init')] + r"""
int main(void) {
    timer_event(NULL, "fire", 17, 1, 11, 12, 7, 0, 0);
    timer_source_event(NULL, 9, true, 3);
    timer_event(NULL, "notified", 17, 1, 11, 12, 7, 0, 0);
    vermeer_timerfd_pending(9, 3);
    assert(strstr(line, "cookie=17 clock=1 creator=11 setter=12 fd=7 canceled=0"));
    vermeer_timerfd_pending(9, 4);
    assert(strstr(line, "unknown"));
    timer_source_event(NULL, 9, false, 3);
    vermeer_timerfd_pending(9, 3);
    assert(strstr(line, "unknown"));
    timer_event(NULL, "clock_change", 18, 0, 11, 12, 7, 0, 0);
    timer_source_event(NULL, 9, true, 4);
    vermeer_timerfd_pending(9, 4);
    assert(strstr(line, "canceled=1 resume_work=0"));
    timer_event(NULL, "notified", 18, 0, 11, 12, 7, 0, 0);
    timer_event(NULL, "resume_change", 18, 0, 11, 12, 7, 0, 0);
    timer_event(NULL, "resume_offsets", 18, 0, 11, 12, 7, 200, 198);
    timer_source_event(NULL, 10, true, 5);
    vermeer_timerfd_pending(10, 5);
    assert(strstr(line, "canceled=1 resume_work=1 tick=192000"));
    assert(strstr(line, "offsets=1 repeat=0 real_delta_ns=200 boot_delta_ns=198"));
    timer_event(NULL, "resume_change", 18, 0, 11, 12, 7, 0, 0);
    timer_event(NULL, "resume_repeat", 18, 0, 11, 12, 7, 0, 400);
    timer_source_event(NULL, 10, true, 6);
    vermeer_timerfd_pending(10, 6);
    assert(strstr(line, "offsets=0 repeat=1"));
    timer_source_event(NULL, 137, true, 4);
    vermeer_timerfd_pending(9, 4);
    assert(strstr(line, "unknown"));
    return 0;
}
""")

    def test_cdsp_event(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/sleep-stats.c').read_text()
        self.execute(r"""
#include <string.h>
typedef uint32_t u32;
""" + src[src.index('struct cdsp_event {'):src.index('/* Passive snapshots only.')] + r"""
int main(void)
{
    struct cdsp_event e;
    u32 data[] = {0x10040001, 0x201c0001, 800000, 2, 1, 3600000000U, 0, 70};
    assert(!cdsp_read_event(data, sizeof(data), &e));
    assert(e.khz == 800000 && e.ab_hi == 1 && e.ib_lo == 3600000000U && e.latency == 70);
    assert(cdsp_read_event(data, 4, &e) == -ENOENT);
    assert(cdsp_read_event(data, sizeof(data)-1, &e) == -EINVAL);
    data[1] = 0x20180001;
    assert(cdsp_read_event(data, sizeof(data), &e) == -EINVAL);
    data[0] = 0;
    assert(cdsp_read_event(data, sizeof(data), &e) == -EINVAL);
    data[0] = 0x10050001;
    assert(cdsp_read_event(data, sizeof(data), &e) == -EINVAL);
    return 0;
}
""")

    def test_kiwi_pdc_handoff(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/platform/cnss2/power.c').read_text()
        self.execute(r"""
#include <string.h>
#include <stdio.h>
typedef uint32_t u32;
#define CNSS_MBOX_MSG_MAX_LEN 64
#define MAX_PROP_SIZE 32
#define QMI_WLFW_PMU_PARAMS_MAX_V01 16
#define CNSS_PMIC_VOLTAGE_STEP 4
#define CNSS_PMIC_AUTO_HEADROOM 16
#define CNSS_IR_DROP_WAKE 30
#define CNSS_IR_DROP_SLEEP 10
#define roundup(v, s) (((v)+(s)-1)/(s)*(s))
#define strscpy(dst, src, n) snprintf(dst,n,"%s",src)
#define cnss_pr_dbg(...)
#define cnss_pr_info(...)
#define cnss_pr_err(...)
#define cnss_aop_pdc_disable_cx(p) 0
enum cnss_aop_vreg_param { CNSS_VREG_VOLTAGE, CNSS_VREG_MODE, CNSS_VREG_ENABLE, CNSS_VREG_PARAM_MAX };
enum cnss_aop_tcs_seq_param { CNSS_TCS_UP_SEQ, CNSS_TCS_DOWN_SEQ, CNSS_TCS_ENABLE_SEQ, CNSS_TCS_SEQ_MAX };
struct cnss_plat_data {
    const char **pdc_init_table, **vreg_pdc_map, **pmu_vreg_map;
    int pdc_init_table_len, vreg_pdc_map_len, pmu_vreg_map_len;
    bool mbox_chan, qmp, pdc_configured, pmu_configured;
};
struct wlfw_pmu_param_v01 {
    unsigned char pin_name[32];
    u32 wake_volt_valid, wake_volt, sleep_volt_valid, sleep_volt;
};
struct wlfw_pmu_cfg_v01 { struct wlfw_pmu_param_v01 pmu_param[16]; u32 pmu_param_len; };
static int sent, fail;
static char messages[16][64];
static int cnss_aop_send_msg(struct cnss_plat_data *p, char *buf) {
    assert(sent < 16 && strlen(buf) < 64);
    strcpy(messages[sent++], buf);
    return sent == fail ? -ETIMEDOUT : 0;
}
""" + src[src.index('int cnss_aop_pdc_reconfig('):src.index('#if IS_ENABLED(CONFIG_CNSS2_DIRECT_CX)', src.index('int cnss_aop_ol_cpr_cfg_setup('))] + r"""
int main(void) {
    const char *init[] = {"rf", "bb", "1234567890123456789012345678901234567890123456789012345678901234"};
    const char *rails[] = {"s4e","rf","s2g","bb"};
    const char *pins[] = {"MX","s2g","MX2","s2g"};
    struct cnss_plat_data p = {init, rails, pins, 3, 4, 4, false, true};
    struct wlfw_pmu_cfg_v01 cfg = {{{"MX",1,960,1,516},{"MX2",1,950,1,520}},2};
    assert(cnss_aop_pdc_reconfig(&p) == -EINVAL && sent == 0);
    p.pdc_init_table_len = 2;
    fail = 2;
    assert(cnss_aop_pdc_reconfig(&p) == -ETIMEDOUT && !p.pdc_configured);
    assert(cnss_aop_ol_cpr_cfg_setup(&p, &cfg) == -EIO && sent == 2);
    assert(!cnss_aop_pdc_reconfig(&p) && p.pdc_configured);
    fail = 5;
    assert(cnss_aop_ol_cpr_cfg_setup(&p, &cfg) == -ETIMEDOUT && sent == 5);
    assert(!p.pmu_configured && !cnss_aop_ol_cpr_cfg_setup(&p, &cfg));
    assert(sent == 7 && strstr(messages[5],"ss: bb, res: s2g.v, upval: 974"));
    assert(strstr(messages[6],"dwnval: 514"));
    assert(!cnss_aop_ol_cpr_cfg_setup(&p, &cfg) && sent == 7);
    struct cnss_plat_data other = p;
    other.pmu_configured = false;
    cfg.pmu_param_len = 17;
    assert(cnss_aop_ol_cpr_cfg_setup(&other, &cfg) == -EINVAL);
    cfg.pmu_param_len = 1;
    memset(cfg.pmu_param[0].pin_name, 'x', 32);
    assert(cnss_aop_ol_cpr_cfg_setup(&other, &cfg) == -EINVAL && sent == 7);
    return 0;
}
""")

    def test_aoss_blockers(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/sleep-stats.c').read_text()
        self.assertNotIn('lpm_mon', src)
        self.assertNotIn('"aoss_sample"', src)
        self.assertIn('debugfs_create_file("aoss_blockers", 0400', src)
        self.execute(r"""
#include <string.h>
#include <stdio.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define __iomem
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
struct seq_file { void *private; };
static char out[512];
#define seq_printf(s, ...) snprintf(out + strlen(out), sizeof(out) - strlen(out), __VA_ARGS__)
static int torn;
static u32 ram[9];
static u32 readl(void *p) {
    assert((u32 *)p >= ram && (u32 *)p < ram + 9);
    if (torn && p == ram + 8) ram[2]++;
    return *(u32 *)p;
}
""" + src[src.index('#define VX_BASE'):src.index('DEFINE_SHOW_ATTRIBUTE(rbsc)')] + r"""
int main(void) {
    struct vermeer_rbsc mon = {.base = ram};
    struct seq_file s = {&mon};
    assert(!rbsc_show(&s, NULL) && strstr(out, "state=idle samples=0"));
    ram[0] = 0x1bdb1bdb; ram[1] = 0x01320010;
    ram[2] = 0x013202d0; ram[3] = 0x01320320;
    assert(!rbsc_show(&s, NULL) && strstr(out, "state=ddr_dump samples=0"));
    for (int i = 0; i < 4; i++) {
        ram[i] ^= 4;
        out[0] = 0;
        assert(!rbsc_show(&s, NULL) && strstr(out, "state=busy samples=0"));
        ram[i] ^= 4;
    }
    torn = 1;
    assert(rbsc_show(&s, NULL) == -EAGAIN);
    torn = 0;
    memset(ram, 0, sizeof(ram));
    ram[0] = 0x24aa; ram[1] = 0x03001388; ram[2] = 123;
    ram[6] = 2U << 24; ram[7] = 1;
    assert(rbsc_show(&s, NULL) == -EAGAIN);
    ram[8] = 3; torn = 1;
    assert(rbsc_show(&s, NULL) == -EAGAIN);
    torn = 0;
    assert(!rbsc_show(&s, NULL));
    assert(strstr(out, "wlan_rf=2\nwlan_bb=1\n"));
    ram[2]++; ram[7] = 4;
    assert(rbsc_show(&s, NULL) == -EPROTO);
    ram[7] = 1; ram[0] = 0x24cc;
    out[0] = 0;
    assert(!rbsc_show(&s, NULL) && strstr(out, "state=busy"));
    return 0;
}
""")

    def test_kiwi_power_stats_lifetime(self):
        core = ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0/core'
        sme = (core / 'sme/src/common/sme_api.c').read_text()
        hdd = (core / 'hdd/src/wlan_hdd_sysfs.c').read_text()
        start = sme.index('void sme_reset_power_debug_stats_cb(')
        self.execute(r"""
#include <stdlib.h>
#include <string.h>
struct power_stats_response { uint32_t num_debug_register, *debug_registers; };
struct mac_context { struct {
    void *power_debug_stats_context;
    void (*power_stats_resp_callback)(struct power_stats_response *, void *);
} sme; };
typedef struct mac_context *mac_handle_t;
typedef int QDF_STATUS;
#define QDF_STATUS_SUCCESS 0
#define QDF_STATUS_E_FAILURE 1
#define QDF_STATUS_E_ALREADY 2
#define QDF_IS_STATUS_SUCCESS(x) (!(x))
#define MAC_CONTEXT(x) (x)
#define sme_acquire_global_lock(x) 0
#define sme_release_global_lock(x)
#define sme_err(...)
struct scheduler_msg { void *bodyptr; int type; };
#define WMA_POWER_DEBUG_STATS_REQ 7
static int error;
#define scheduler_post_message(a,b,c,m) ((m)->type == 7 ? error : -1)
#define hdd_enter()
#define hdd_exit()
#define hdd_err(...)
#define qdf_mem_malloc malloc
#define qdf_mem_free free
#define qdf_mem_copy memcpy
#define osif_request_get(x) (x)
#define osif_request_priv(x) ((void *)(x))
#define osif_request_complete(x)
#define osif_request_put(x)
""" + sme[start:sme.index('#endif', start)] +             hdd[hdd.index('struct power_stats_priv {'):hdd.index('static ssize_t __show_device_power_stats')] + r"""
int main(void) {
    struct mac_context mac = {0};
    struct power_stats_priv a = {0}, b = {0};
    uint32_t word = 17;
    struct power_stats_response resp = {0, &word};
    error = 3;
    assert(sme_power_debug_stats_req(&mac, hdd_power_debugstats_cb, &a) == 3);
    error = 0;
    assert(!sme_power_debug_stats_req(&mac, hdd_power_debugstats_cb, &b));
    sme_reset_power_debug_stats_cb(&mac, &a);
    assert(mac.sme.power_debug_stats_context == &b);
    mac.sme.power_stats_resp_callback(&resp, &b);
    assert(!b.power_stats.debug_registers);
    hdd_power_debugstats_dealloc(&b);
    sme_reset_power_debug_stats_cb(&mac, &b);
    assert(!mac.sme.power_stats_resp_callback && !mac.sme.power_debug_stats_context);
    resp.num_debug_register = 1;
    hdd_power_debugstats_cb(&resp, &a);
    assert(a.power_stats.debug_registers != &word && *a.power_stats.debug_registers == 17);
    hdd_power_debugstats_dealloc(&a);
    return 0;
}
""")

    def test_drv_votes(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/sleep-stats.c').read_text()
        self.execute(r"""
#include <stdio.h>
#include <string.h>
#define __iomem
typedef uint32_t u32;
struct seq_file { void *private; };
struct mutex { int dummy; };
#define guard(type) (void)
#define arch_timer_read_counter() 1ULL
static char output[2048];
#define seq_printf(s, ...) ((void)snprintf(output + strlen(output), sizeof(output) - strlen(output), __VA_ARGS__))
#define seq_puts(s, text) strcat(output, text)
#define BIT(i) (1u << (i))
#define pr_info(...) seq_printf(NULL, __VA_ARGS__)
static u32 mem[256];
typedef unsigned long long u64;
typedef long long s64;
static u64 mock_time;
#define NSEC_PER_SEC 1000000000LL
#define ktime_get_boottime_ns() mock_time
#define ktime_mono_to_any(mono, offs) mock_time
static u64 readq(void *p) { u64 v; memcpy(&v, p, 8); return v; }
static int calls, error, change, words, syncs, waits;
static void usleep_range(int lo, int hi) {
    assert(lo >= 500 && hi >= lo && waits < syncs);
    waits++;
    mem[0xc8/4]++;
}
static u32 readl(void *p) {
    assert((uintptr_t)p - (uintptr_t)mem <= sizeof(mem)-4);
    if ((u32 *)p >= mem + 0x1f0/4)
        ++words;
    return *(u32 *)p;
}
static int qmp_send(void *qmp, const char *msg) {
    if (!strcmp(msg, "{class: ddr, action: freqsync}")) {
        syncs++;
        mem[0xbc/4] += change;
        return error;
    }
    assert(!strcmp(msg, "{class: ddr, res: drvs_ddr_votes}"));
    calls++;
    mem[0xbc/4] += change;
    if (calls == 4) mem[0x1f8/4] = 0x200007c2;
    return error;
}
""" + src[src.index('#define MSG_BASE'):src.index('static void show_records')] + \
            src[src.index('static u32 msg_offset'):src.index('static int vermeer_sleep_show')] + \
            src[src.index('#define DRV_COUNT'):src.index('DEFINE_SHOW_ATTRIBUTE(vermeer_votes)')] + r"""
typedef unsigned long long u64;
""" + src[src.index('void vermeer_snapshot_votes'):src.index('struct vermeer_votes *\nvermeer_sleep_debugfs')] + r"""
int main(void) {
    struct vermeer_votes v = {.base = mem};
    struct seq_file s = {&v};
    mem[7] = ~0U;
    assert(vermeer_votes_show(&s, NULL) == -EINVAL);
    mem[7] = 0xf00b8;
    assert(vermeer_votes_show(&s, NULL) == -EINVAL);
    mem[0xb8/4] = 0xa1157a75;
    assert(vermeer_votes_show(&s, NULL) == -EINVAL);
    mem[0xbc/4] = 21;
    assert(vermeer_votes_show(&s, NULL) == -EINVAL && !calls);
    mem[0xbc/4] = 18;
    assert(vermeer_votes_show(&s, NULL) == -EOPNOTSUPP && !calls && !words);
    mem[0xbc/4] = 20;
    assert(vermeer_votes_show(&s, NULL) == -EOPNOTSUPP && !calls && !words);
    mem[0xbc/4] = 19;
    error = -ETIMEDOUT;
    assert(vermeer_votes_show(&s, NULL) == error);
    error = 0; change = 1;
    assert(vermeer_votes_show(&s, NULL) == -EAGAIN && !words && !output[0]);
    change = 0; mem[0xbc/4] = 19;
    mem[0x1f0/4] = 0xdeaddead;
    mem[0x1f4/4] = 0xffffdead;
    mem[0x23c/4] = 0xf0008003;
    assert(!vermeer_votes_show(&s, NULL) && words == 20 && calls == 3);
    assert(strstr(output, "offset=0x1f0 slots=20"));
    assert(strstr(output, "drv=0 raw=0xdeaddead sentinel"));
    assert(strstr(output, "drv=1 raw=0xffffdead sentinel"));
    assert(strstr(output, "drv=19 raw=0xf0008003 high14=2 low14=3"));
    output[0] = 0;
    vermeer_snapshot_votes(&v, true);
    assert(calls == 3);
    vermeer_snapshot_votes(&v, false);
    assert(v.pending && calls == 3 && strstr(output, "seq=1 phase=late passive=1"));
    assert(!strstr(output, "words="));
    mock_time++;
    vermeer_snapshot_votes(&v, true);
    assert(!v.pending && calls == 4 && strstr(output, "seq=1 phase=early"));
    assert(strstr(output, "changed=0x4 drv2=0/0x200007c2"));
    assert(strstr(output, "words=deaddeadffffdead") && strstr(output, "f0008003"));
    output[0] = 0;
    vermeer_snapshot_votes(&v, false);
    mock_time++;
    error = -ETIMEDOUT;
    vermeer_snapshot_votes(&v, true);
    assert(!v.pending && calls == 5 && strstr(output, "seq=2 phase=early"));
    assert(strstr(output, "err=-110") && !strstr(output, "words="));
    vermeer_snapshot_votes(&v, true);
    assert(calls == 5);
    vermeer_freqsync(&v, true);
    assert(!syncs);
    v.sync_due = true;
    vermeer_freqsync(&v, false);
    assert(!v.sync_due && !syncs);
    output[0] = 0;
    vermeer_snapshot_votes(&v, false);
    vermeer_snapshot_votes(&v, true);
    vermeer_freqsync(&v, true);
    assert(!v.pending && !v.sync_due && !syncs && calls == 5);
    assert(strstr(output, "skipped=no_sleep"));
    output[0] = 0;
    error = 0;
    mem[0xbc/4] = 2;
    mem[0xd0/4] = 0x10100;
    mem[1] = 0xf0048;
    mem[0x48/4] = 0x64736f61;
    mem[0x68/4] = 0x64737863;
    mem[0x88/4] = 0x20726464;
    mem[0x8c/4] = 7;
    vermeer_snapshot_votes(&v, false);
    mock_time += NSEC_PER_SEC;
    vermeer_snapshot_votes(&v, true);
    assert(!syncs && v.sync_due && calls == 5);
    vermeer_freqsync(&v, true);
    assert(strstr(output, "aosd=0 cxsd=0 ddr=7"));
    assert(syncs == 1 && waits == 1 && strstr(output, "durations=0x1 empty=0x2 lpm=1"));
    v.sync_due = true;
    vermeer_freqsync(&v, true);
    assert(syncs == 1);
    mock_time += 30 * NSEC_PER_SEC;
    v.sync_due = true;
    assert(!strstr(output, "K70DDRBetween"));
    output[0] = 0;
    mem[0xc0/4 + 1]++;
    vermeer_freqsync(&v, true);
    assert(strstr(output, "K70DDRBetween") && strstr(output, "lpm_changed=0x1"));
    mock_time += 30 * NSEC_PER_SEC;
    v.sync_due = true;
    change = 1;
    vermeer_freqsync(&v, true);
    assert(syncs == 3 && strstr(output, "ret=-11"));
    assert(v.next_sync == mock_time + 300 * NSEC_PER_SEC);
    return 0;
}
""")

    def test_soc_directory(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/sleep-stats.c').read_text()
        self.execute(r"""
#include <stdio.h>
#include <string.h>
#define __iomem
typedef uint32_t u32;
struct seq_file { void *private; };
#define seq_printf(s, ...) ((void)snprintf(NULL, 0, __VA_ARGS__))
#define seq_puts(s, text) ((void)0)
#define IS_ALIGNED(x,n) ((x) % (n) == 0)
#define arch_timer_read_counter() 1ULL
static uint32_t mem[256];
static int reads;
static u32 readl(void *p) {
    assert((uintptr_t)p - (uintptr_t)mem <= sizeof(mem)-4);
    ++reads;
    return *(u32 *)p;
}
static unsigned long long readq(void *p) {
    return readl(p) | ((unsigned long long)readl(p+4) << 32);
}
""" + src[src.index('#define MSG_BASE'):src.index('DEFINE_SHOW_ATTRIBUTE')] + r"""
int main(void) {
    struct seq_file s = {mem};
    mem[1] = 0x48; mem[7] = 0xb8;
    mem[0x48/4] = 0x64736f61; mem[0x68/4] = 0x64737863;
    mem[0x88/4] = 0x20726464; mem[0xb8/4] = 0xa1157a75;
    assert(!vermeer_sleep_show(&s, NULL) && reads == 28);
    reads = 0;
    mem[0xbc/4] = 2;
    mem[0xd0/4] = 0x100;
    show_ddr(&s, mem, 0xb8);
    assert(reads == 10);
    reads = 0;
    mem[0xd0/4] = 0x200;
    show_ddr(&s, mem, 0xb8);
    assert(reads == 10);
    reads = 0;
    mem[0xd0/4] = 0x300;
    show_ddr(&s, mem, 0xb8);
    assert(reads == 7);
    reads = 0;
    mem[0xbc/4] = 21;
    show_ddr(&s, mem, 0xb8);
    assert(reads == 2);
    mem[0xbc/4] = 0;
    reads = 0;
    mem[0x3f8/4] = 0xa1157a75;
    mem[0x3fc/4] = 1;
    show_ddr(&s, mem, 0x3f8);
    assert(reads == 2);
    reads = 0;
    mem[0x3f8/4] = mem[0x3fc/4] = 0;
    mem[1] = 0xf0048; mem[7] = 0xf00b8;
    assert(msg_offset(mem[1]) == 0x48 && msg_offset(mem[7]) == 0xb8);
    assert(msg_offset(0x400048) == 0x400048);
    assert(!vermeer_sleep_show(&s, NULL) && reads == 28);
    reads = 0;
    mem[1] = 0xfffffff8; mem[7] = 0xfffffffc;
    assert(!vermeer_sleep_show(&s, NULL) && reads == 28);
    reads = 0;
    mem[1] = 0x3a0; mem[7] = 0x3f8;
    assert(!vermeer_sleep_show(&s, NULL) && reads == 32);
}
""")

    def test_kiwi_pagefault_wow_mask(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0/'
               'components/pmo/core/src/wlan_pmo_wow.c').read_text()
        start = src.index('static bool pmo_wow_wakeup_event_enabled(')
        code = src[start:src.index('\n}', start) + 2]
        for defs in ('', '#define CONFIG_XIAOMI_VERMEER 1',
                     '#define QCA_WIFI_KIWI 1',
                     '#define CONFIG_XIAOMI_VERMEER 1\n#define QCA_WIFI_KIWI 1\n#define BOARD'):
            self.execute(defs + r"""
#define ASSERT assert
#define PMO_PF_HOST_ACTION_NO_OP 0
typedef enum { WOW_PATTERN_MATCH_EVENT, WOW_MAGIC_PKT_RECVD_EVENT,
               WOW_PAGE_FAULT_EVENT = 48 } WOW_WAKE_EVENT_TYPE;
struct pmo_psoc_cfg {
    uint32_t wow_wakeup_event_mask_h32, wow_wakeup_event_mask;
    int host_pf_action, ptrn_match_enable_all_vdev, magic_ptrn_enable;
};
""" + code + r"""
int main(void) {
    struct pmo_psoc_cfg cfg = {~0U, ~0U, 0, 1, 1};
    for (int event = 0; event < 50; ++event) {
        bool want = true;
#ifdef BOARD
        want = event != WOW_PAGE_FAULT_EVENT;
#endif
        assert(pmo_wow_wakeup_event_enabled(&cfg,event) == want);
    }
    for (int i = 1; i <= 2; ++i) {
        cfg.host_pf_action = i;
        cfg.wow_wakeup_event_mask_h32 = 1U << 16;
        assert(pmo_wow_wakeup_event_enabled(&cfg,48));
        cfg.wow_wakeup_event_mask_h32 = 0;
        assert(!pmo_wow_wakeup_event_enabled(&cfg,48));
    }
    return 0;
}
""")

    def test_kiwi_pagefault_accounting(self):
        root = ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0/core/wma'
        src = (root / 'src/wma_features.c').read_text()
        hdr = (root / 'inc/wma.h').read_text()
        start = hdr.index('#define WLAN_WMA_MAX_PF_SYM ')
        structs = hdr[start:hdr.index('\n};', hdr.index('struct wma_pf_sym_hist {')) + 3]
        start = src.index('static void\nwma_wow_pagefault_add_new_sym_from_event')
        funcs = src[start:src.index('static void\nwma_wow_wakeup_pagefault_notify', start)]
        self.execute(r"""
#include <stdlib.h>
#include <string.h>
typedef int QDF_STATUS, qdf_spinlock_t;
typedef uint64_t qdf_time_t;
struct wlan_objmgr_psoc;
typedef struct {
    uint32_t num_wow_packet_buffer;
    uint8_t *wow_packet_buffer;
} WMI_WOW_WAKEUP_HOST_EVENTID_param_tlvs;
#define QDF_STATUS_E_INVAL 1
#define QDF_STATUS_E_NOMEM 2
#define QDF_STATUS_SUCCESS 0
#define U8_MAX UINT8_MAX
#define min_t(t,a,b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define wma_err(...) ((void)0)
#define qdf_mem_malloc(n) calloc(1,n)
#define qdf_mem_move memmove
#define qdf_mem_zero(p,n) memset(p,0,n)
#define qdf_system_time_before(a,b) ((a)<(b))
#define qdf_system_time_after_eq(a,b) ((a)>=(b))
#define qdf_system_msecs_to_ticks(n) (n)
#define qdf_get_system_uptime() now
#define wlan_pmo_get_interval_for_pagefault_wakeup_counts(p) 10
#define wlan_pmo_get_min_pagefault_wakeups_for_action(p) 3
#define qdf_spinlock_acquire(p) do { assert(!*(p)); *(p) = 1; } while (0)
#define qdf_spinlock_release(p) do { assert(*(p)); *(p) = 0; } while (0)
""" + structs + r"""
typedef struct { struct wma_pf_sym_hist wma_pf_hist; } *tp_wma_handle;
static struct wma_pf_sym_hist *hist;
static unsigned int reports, recoveries;
static qdf_time_t now;
static void wma_wow_pagefault_add_sym_to_event(tp_wma_handle wma, struct wow_pf_sym *s)
{
    assert(s->symbol == 11 + reports);
    assert(s->count == (reports == 2 ? 255 : 3));
    reports++;
}
static void wma_wow_pagefault_action_cb(void *arg)
{
    assert(!hist->lock);
    recoveries++;
}
""" + funcs + r"""
int main(void) {
    uint32_t data[258] = {0, 0, 11, 12, 11, 12, 11, 12};
    WMI_WOW_WAKEUP_HOST_EVENTID_param_tlvs event = {sizeof(data), (uint8_t *)data};
    struct wow_pf_wakeup_ev_data list = {0};
    tp_wma_handle wma = calloc(1, sizeof(*wma));
    hist = &wma->wma_pf_hist;
    struct wma_pf_sym *entry = &hist->wma_pf_sym[0];
    qdf_time_t stamps[4] = {0, 0, 0, 999};
    entry->pf_ev_ts = stamps;
    for (int i = 0; i < 12; i++) {
        data[0] = i;
        if (i != 8)
            assert(wma_wow_pagefault_parse_event(NULL,&event,sizeof(data),&list) == 1);
    }
    data[0] = 257 * 4;
    assert(wma_wow_pagefault_parse_event(NULL,&event,sizeof(data),&list) == 1);
    data[0] = 7 * 4;
    assert(!wma_wow_pagefault_parse_event(NULL,&event,sizeof(data),&list));
    wma_wow_pagefault_add_new_sym_from_event(wma,&list,1);
    assert(reports == 2 && !list.pending_pf_syms);
    free(list.pf_sym);
    for (int i = 2; i < 257; ++i) data[i] = 13;
    data[0] = 256 * 4;
    memset(&list,0,sizeof(list));
    assert(!wma_wow_pagefault_parse_event(NULL,&event,sizeof(data),&list));
    entry->pf_sym = (struct wow_pf_sym){13, 1, 0};
    wma_wow_pagefault_process_existing_syms(wma,entry,&list,2);
    assert(reports == 3 && !entry->pf_sym.count);
    free(list.pf_sym);
    for (now = 20; now <= 24; now++)
        wma_wow_pagefault_handle_ssr_action(wma);
    assert(recoveries == 3 && entry->pf_sym.count == 2 && stamps[3] == 999);
    now = 34;
    wma_wow_pagefault_handle_ssr_action(wma);
    assert(entry->pf_sym.count == 1 && stamps[0] == 34 && !hist->lock);
    free(wma);
    return 0;
}
""")

    def test_deferred_wow_snapshot(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0/'
               'core/wma/src/wma_features.c').read_text()
        i = src.index('void wma_wow_log_deferred_wakeup(')
        log = src[i:src.index('\n}', i) + 2]
        i = src.index('int wma_wow_wakeup_host_event(')
        event = src[i:src.index('\n}', i)]
        self.assertLess(event.index('pmo_set_wow_suspend_type'),
                        event.index('ucfg_pmo_psoc_wakeup_host_event_received'))
        cache = event[event.index('suspend_type = pmo_get_wow_suspend_type'):
                      event.index('/* Non-logging actions')]
        self.execute(r"""
enum qdf_suspend_type { SYSTEM, RUNTIME, UNKNOWN };
struct wlan_objmgr_psoc { enum qdf_suspend_type type; } psoc;
struct wma_txrx_node { int type; };
struct state {
    struct wlan_objmgr_psoc *psoc;
    struct wma_txrx_node interfaces[2];
    int wow_wakeup_reason, wow_wakeup_vdev_id;
    enum qdf_suspend_type wow_wakeup_type;
    bool wow_wakeup_reason_valid;
} state = { .psoc = &psoc };
typedef struct state *tp_wma_handle;
static int locked, calls;
#define spin_lock_irqsave(lock, flags) do { assert(!locked); locked = 1; flags = 1; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { assert(locked && flags); locked = 0; } while (0)
#define pmo_get_wow_suspend_type(p) ((p)->type)
static void publish(int reason, int id) {
    struct info { int wake_reason, vdev_id; } info = {reason, id}, *wake_info = &info;
    tp_wma_handle wma = &state;
    unsigned long flags;
    enum qdf_suspend_type suspend_type;
""" + cache + r"""
    psoc.type = UNKNOWN;
}
static void report(int reason, int id, int type) {
    assert(!locked);
    if (!calls++) {
        assert(reason == 39 && id == 0 && type == SYSTEM);
        psoc.type = RUNTIME;
        publish(58, 1);
    } else {
        assert(reason == 58 && id == 1 && type == RUNTIME);
    }
}
#define cds_get_context(x) (&state)
#define WOW_REASON_UNSPECIFIED -1
#define wmi_get_runtime_pm_inprogress(x) false
#define wma_nofl_debug(...) ((void)0)
#define wma_suspend_type_str(x) (x)
#define wma_nofl_info(fmt, name, reason, id, mode, type) ((void)vdev, report(reason, id, type))
""" + log + r"""
int main(void) {
    publish(39, 0);
    for (int i = 0; i < 3; i++)
        wma_wow_log_deferred_wakeup(&psoc);
    assert(calls == 2 && !locked);
    return 0;
}
""")

    def test_bpf_header(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0/'
               'core/wma/src/wma_features.c').read_text()
        i = src.index('static void vermeer_bpf_packet(')
        self.execute(r"""
#include <string.h>
static int seen, proto, svc, icmp_type, bits, bytes;
#define NSEC_PER_MSEC 1000000ULL
#define ktime_get_boottime_ns() 123456789ULL
#define div_u64(n, d) ((n) / (d))
#define pr_info_ratelimited(fmt, type, proto, group, service, icmp, len, f, b, ms) (assert((ms) == 123), bits = (f), bytes = (b), icmp_type = (icmp), svc = (service))
static const char *kind;
static void vermeer_wow_stage(const char *name, unsigned type, int value, unsigned len) {
    kind = name; proto = value; ++seen;
}
""" + src[i:src.index('\n}', i)+2] + r"""
int main(void) {
    uint8_t p[74] = { [12]=8, [14]=0x45, [23]=17 };
    vermeer_bpf_packet(p, 13); assert(!seen);
    vermeer_bpf_packet(p, 33); assert(proto == -1);
    vermeer_bpf_packet(p, 34); assert(proto == 17 && !strcmp(kind,"bpf_unicast"));
    p[34]=1; p[35]=187;
    vermeer_bpf_packet(p, 37); assert(!svc);
    vermeer_bpf_packet(p, 38); assert(svc == 443);
    p[34]=0x36; p[35]=0xb0;
    vermeer_bpf_packet(p, 38); assert(svc == 14000);
    p[34]=1; p[35]=187;
    p[20]=0x20; vermeer_bpf_packet(p, 38); assert(!svc);
    p[20]=0; p[35]=188; vermeer_bpf_packet(p, 38); assert(!svc);
    p[23]=6; p[17]=40; p[46]=0x50; p[47]=16;
    vermeer_bpf_packet(p, 54); assert(bits == 16 && bytes == 0);
    p[17]=72; vermeer_bpf_packet(p, 54); assert(bytes == 32);
    vermeer_bpf_packet(p, 53); assert(bytes == -1);
    p[20]=0x20; vermeer_bpf_packet(p, 54); assert(bytes == -1);
    p[20]=0; p[46]=0xf0; vermeer_bpf_packet(p, 54); assert(bytes == -1);
    p[14] = 0x4f; vermeer_bpf_packet(p, 34); assert(proto == -1);
    p[0]=1; p[12]=0x86; p[13]=0xdd; p[14]=0x60; p[20]=58;
    vermeer_bpf_packet(p, 54); assert(proto == 58 && !strcmp(kind,"bpf_group"));
    assert(icmp_type == -1);
    p[54]=134; vermeer_bpf_packet(p, 55); assert(icmp_type == 134);
    p[20]=6; p[19]=24; p[66]=0x50; p[67]=24;
    vermeer_bpf_packet(p, 74); assert(bits == 24 && bytes == 4);
}
""")

    def test_rc0(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/pcie-qcom-vermeer.c').read_text()
        self.execute(RC + src[src.index('bool vermeer_pcie_clocks_restored('):
                              src.index('/* DLLLA')] + RC_TEST)

    def test_ipcr_runtime_refs(self):
        """No TX completions. A possible count, not an attribution of a live capture."""
        def function(path, signature):
            src = (ROOT / path).read_text()
            i = src.index(signature)
            return src[i:src.index('\n}', i)+2] + '\n'

        main = 'drivers/bus/mhi/host/main.c'
        hif = 'vendor/xiaomi/vermeer/modules/network/wlan/qca-wifi-host-cmn/hif/src/hif_runtime_pm.c'
        code = (function('drivers/base/power/runtime.c', 'void pm_runtime_forbid(') +
                function(hif, 'static void hif_rtpm_exit(struct device *dev)') +
                function(main, 'static bool mhi_is_ring_full(') +
                function(main, 'static int mhi_queue(') +
                function(main, 'static void mhi_reset_data_chan('))
        self.execute(r"""
struct device { struct {int usage_count; bool runtime_auto;} power; };
static struct device ep;
#define atomic_inc(p) (++*(p))
#define atomic_dec(p) (--*(p))
#define spin_lock_irq(p)
#define spin_unlock_irq(p)
#define rpm_resume(d,f) ((void)0)
#define pm_runtime_get_noresume(d) (++(d)->power.usage_count)
#define pm_runtime_set_active(d) ((void)0)
enum dma_data_direction {DMA_TO_DEVICE, DMA_FROM_DEVICE};
enum mhi_flags {MHI_EOT};
struct mhi_ring {void *base,*wp,*rp; size_t len,el_size;};
struct mhi_buf_info {int pre_mapped; void *cb_buf;};
struct mhi_result {int transaction_status,bytes_xferd; void *buf_addr;};
struct mhi_controller {
    int pending_pkts;
    void (*runtime_get)(struct mhi_controller *);
    void (*runtime_put)(struct mhi_controller *);
    void (*wake_toggle)(struct mhi_controller *);
    void (*unmap_single)(struct mhi_controller *,struct mhi_buf_info *);
};
struct mhi_chan {struct mhi_ring tre_ring,buf_ring; int dir,pre_alloc;
    void *mhi_dev; void (*xfer_cb)(void *,struct mhi_result *);};
struct mhi_device {struct mhi_controller *mhi_cntrl; struct mhi_chan *ul_chan,*dl_chan;};
#define unlikely(x) (x)
#define likely(x) (x)
#define MHI_PM_IN_ERROR_STATE(p) false
#define MHI_DB_ACCESS_VALID(c) false
#define mhi_ring_chan_db(c,ch) ((void)0)
#define read_lock_irqsave(p,f) ((f)=0)
#define read_unlock_irqrestore(p,f) ((void)(f))
#define kfree(p) assert(0)
#define mhi_del_ring_element(c,r) ((r)->rp+=(r)->el_size)
static void get(struct mhi_controller *c) {ep.power.usage_count++;}
static void put(struct mhi_controller *c) {ep.power.usage_count--;}
static void wake(struct mhi_controller *c) {}
static int done;
static void complete(void *d,struct mhi_result *r) {
    assert(r->transaction_status==-ENOTCONN); ++done;
}
static int mhi_gen_tre(struct mhi_controller *c,struct mhi_chan *ch,
                       struct mhi_buf_info *b,enum mhi_flags f) {
    *(struct mhi_buf_info *)ch->buf_ring.wp=*b;
    ch->buf_ring.wp+=ch->buf_ring.el_size;
    ch->tre_ring.wp+=ch->tre_ring.el_size;
    return 0;
}
""" + code + r"""
int main(void) {
    for(int n=35;n<=63;n+=28) {
        struct mhi_buf_info slots[64],b={1};
        char tre[64];
        struct mhi_controller c={0,get,put,wake};
        struct mhi_chan ch={{tre,tre,tre,sizeof(tre),1},
            {slots,slots,slots,sizeof(slots),sizeof(b)},DMA_TO_DEVICE,0,NULL,complete};
        struct mhi_device d={&c,&ch};
        done=ep.power.usage_count=0;
        ep.power.runtime_auto=true;
        for(int i=0;i<n;i++) assert(!mhi_queue(&d,&b,DMA_TO_DEVICE,MHI_EOT));
        if(n==63) assert(mhi_queue(&d,&b,DMA_TO_DEVICE,MHI_EOT)==-EAGAIN);
        hif_rtpm_exit(&ep);
        assert(c.pending_pkts==n && ep.power.usage_count==n+2);
        mhi_reset_data_chan(&c,&ch);
        assert(!c.pending_pkts && done==n && ep.power.usage_count==2);
    }
}
""")

    def test_ref_snapshot_does_not_drain(self):
        source = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/platform/cnss2/pci.c').read_text()
        i = source.index('static void cnss_kiwi_refs(')
        self.execute(r"""
#include <stdio.h>
#include <string.h>
#define RTPM_ID_MAX 2
#define atomic_read(x) (*(x))
struct pci_dev {struct {struct {int usage_count;} power;} dev;};
struct mhi_controller {int pending_pkts,dev_wake;};
struct cnss_pci_data {
    struct pci_dev *pci_dev;
    struct mhi_controller *mhi_ctrl;
    struct {int runtime_get, runtime_put, runtime_get_id[2], runtime_put_id[2];} pm_stats;
    unsigned qmi_send_usage_count,vermeer_l1_users,vermeer_force_wakes;
    int vermeer_ecam_wakes;
};
static char lines[4][180];
static int n;
#define cnss_pr_info(...) snprintf(lines[n++],180,__VA_ARGS__)
""" + source[i:source.index('\n}', i)+2] + r"""
int main(void) {
    struct pci_dev dev={{{65}}};
    struct mhi_controller ctrl={12,1};
    struct cnss_pci_data p={&dev,&ctrl,{120,108,{20,100},{20,88}}};
    cnss_kiwi_refs(&p,"drained");
    assert(n==3 && strstr(lines[0],"usage=65") && strstr(lines[1],"pending=12"));
    assert(strstr(lines[2],"id=1 get=100 put=88"));
    assert(dev.dev.power.usage_count==65 && ctrl.pending_pkts==12);
    p.mhi_ctrl=NULL;
    p.pm_stats.runtime_put_id[1]=100;
    cnss_kiwi_refs(&p,"finish");
    assert(n==4 && dev.dev.power.usage_count==65);
}
""")

    def test_posix_alarm_arming(self):
        src = (ROOT / 'kernel/time/alarmtimer.c').read_text()
        i = src.index('static bool alarm_timer_arm(')
        self.execute(r"""
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
typedef int64_t ktime_t;
struct alarm {int type; struct {ktime_t expires;} node;};
struct k_itimer {int it_id,it_clock; struct {struct {struct alarm alarmtimer;} alarm;} it;};
static ktime_t fake_time(void) {return 100;}
static struct alarm_base {ktime_t (*get_ktime)(void);} alarm_bases[]={{fake_time}};
#define ktime_add_safe(a,b) ((a)+(b))
static ktime_t deadline;
static int starts;
static bool notified;
static void trace_vermeer_posix_alarm(int id,int clock,ktime_t when,bool create,bool notify) {
    assert(id==3 && clock==9 && !create);
    deadline=when;
    notified=notify;
}
static void alarm_start(struct alarm *a,ktime_t when) {
    assert(notified && deadline==when);
    ++starts;
}
""" + src[i:src.index('\n}', i)+2] + r"""
int main(void) {
    struct k_itimer timer={3,9};
    assert(alarm_timer_arm(&timer,30,false,false));
    assert(deadline==130 && starts==1);
    assert(alarm_timer_arm(&timer,42,true,true));
    assert(!notified && deadline==42 && starts==1 && timer.it.alarm.alarmtimer.node.expires==42);
}
""")

    def test_dead_link_perst(self):
        source = (ROOT / 'drivers/platform/xiaomi/vermeer/pcie-rc0.c').read_text()
        i = source.index('static int vermeer_rc0_retrain(')
        self.execute(r"""
typedef uint32_t u32;
typedef uint16_t u16;
#define __iomem
#define U16_MAX UINT16_MAX
#define U32_MAX UINT32_MAX
#define PCI_D0 0
#define PCI_D3cold 4
#define PCI_VENDOR_ID_QCOM 1
#define PCI_EXP_LNKSTA 2
#define PCI_EXP_LNKSTA_DLLLA 0x2000
#define PCI_EXP_LNKSTA_LT 0x800
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define PCI_COMMAND_MEMORY 2
#define PCI_PM_CTRL 4
#define PCI_PM_CTRL_STATE_MASK 3
#define PCI_BASE_ADDRESS_MEM_MASK ~15u
#define PCI_BASE_ADDRESS_MEM_TYPE_MASK 6
#define PCI_BASE_ADDRESS_MEM_TYPE_64 4
#define lower_32_bits(a) 4096
#define upper_32_bits(a) 0
#define GENMASK(a,b) 63
#define LTSSM_EN 256
#define DW_PCIE_LTSSM_DETECT_QUIET 0
#define DW_PCIE_LTSSM_DETECT_ACT 1
#define DW_PCIE_LTSSM_DETECT_WAIT 6
#define DW_PCIE_LTSSM_PRE_DETECT_QUIET 5
static int samples, delays;
struct device {struct device *parent;};
struct pci_saved_state {int data;};
struct pci_dev {int vendor,device,current_state,pm_cap,saved_config_space[2],state_saved;};
struct pci_host_bridge {struct device dev;};
struct qcom_pcie_port {int reset;};
struct dw {struct {struct pci_host_bridge *bridge;} pp; char dbi_base[16];};
struct qcom_pcie {struct dw *pci;int suspended,vermeer_resume_incomplete,vermeer_perst_held;};
static struct device dev;
static struct pci_host_bridge bridge0={{&dev}};
static struct dw dw0={{&bridge0}};
static struct dw *vermeer_blocked_rc;
static struct qcom_pcie root={&dw0};
static struct qcom_pcie_port port0={1};
static int fault, asserted, releases, cycles, restored, claimed;
static u16 link;
#define pci_find_host_bridge(x) (&bridge0)
#define qcom_pcie_vermeer_rc0(d) true
#define pci_channel_offline(ep) false
#define vermeer_rc0_claim(o) (++claimed)
#define vermeer_rc0_release(o) (--claimed)
#define dev_get_drvdata(d) (&root)
#define vermeer_pcie_clocks_restored() (fault!=1)
#define list_is_singular(x) true
#define list_first_entry(a,b,c) (&port0)
#define dw_pcie_find_capability(p,c) 1
#define vermeer_pcie_rc0_blocked() (!!vermeer_blocked_rc)
#define gpiod_get_value_cansleep(g) (asserted && fault!=4)
#define readw(p) ((void)(p),link)
static u32 sample(void) {
    ++samples;
    if (fault==14 || fault==19 || fault==20 || (fault==15 && samples<5) || (fault==16 && samples>1))
        return 0x905;
    if (fault==17) return 0x805;
    if (fault==18) return 0x902;
    return fault==3 ? 260 : 256;
}
#define readl(p) sample()
#define writel(v,p) ((void)0)
#define msleep(n) do { if ((n)==20) ++delays; } while (0)
#define dev_info(...)
#define dev_err(...) ((void)stage)
#define PCIE_T_PVPERL_MS 100
#define dev_err_ratelimited(...)
#define pci_wait_for_pending_transaction(ep) (fault!=11)
#define readw_poll_timeout(p,v,cond,a,b) ({ (v)=link; (cond) ? 0 : -ETIMEDOUT; })
static int gpiod_set_value_cansleep(int pin,int v) {
    assert(vermeer_blocked_rc && claimed==1);
    asserted=v;
    if (!v) ++releases;
    link=v || fault==5 ? 0 : PCI_EXP_LNKSTA_DLLLA;
    return 0;
}
static int vermeer_wlan_cycle_power(struct pci_dev *ep) {
    assert(asserted && !link && vermeer_blocked_rc);
    ++cycles; return fault==12 ? -EIO : 0;
}
static int pci_read_config_word(struct pci_dev *ep,int reg,u16 *v) {
    assert(!vermeer_blocked_rc && !asserted && link==PCI_EXP_LNKSTA_DLLLA);
    *v=reg==PCI_COMMAND ? (fault==6 ? 4 : restored ? 2 : 0) : fault==7 ? 3 : 0;
    return 0;
}
#define pci_device_is_present(ep) (fault!=8)
#define pci_update_current_state(ep,s) ((ep)->current_state=0)
#define pci_load_saved_state(ep,s) 0
#define pci_restore_state(ep) (++restored)
#define pci_read_config_dword(ep,reg,v) (*(v)=fault==9 ? 0 : 4096,0)
""" + source[i:source.index('\n}', i)+2] + r"""
int main(void) {
    struct pci_saved_state image={0};
    for (fault=0;fault<=20;fault++) {
        samples=delays=0;
        struct pci_dev ep={1,0x1107,PCI_D3cold,64};
        asserted=cycles=releases=restored=root.vermeer_perst_held=0;
        vermeer_blocked_rc=fault==13 ? NULL : &dw0;
        link=fault==2 ? PCI_EXP_LNKSTA_LT : 0x9011;
        if (fault==10) ep.saved_config_space[1]=4;
        assert(vermeer_rc0_retrain(&ep,&image,true)<0);
        if (fault==19) { ep.current_state=PCI_D0; vermeer_blocked_rc=NULL; }
        if (fault==20) link=PCI_EXP_LNKSTA_DLLLA;
        int ret=vermeer_rc0_retrain(&ep,&image,false);
        assert(!claimed && !cycles);
        if (fault==14) {
            assert(!ret && samples==5 && delays==4 && !vermeer_blocked_rc && restored);
            assert(!vermeer_rc0_retrain(&ep,&image,true) && cycles==1);
        } else if (fault==0 || fault==11 || fault==12) {
            assert(!ret && !vermeer_blocked_rc && ep.current_state==0 && restored);
            ret=vermeer_rc0_retrain(&ep,&image,true);
            assert((ret==0)==(fault==0) && cycles==(fault!=11));
            assert(!claimed);
            if (fault==12) assert(asserted && vermeer_blocked_rc);
        } else {
            assert(ret<0 && !cycles);
            if (fault<=4 || fault>=13) assert(!releases);
            if (fault>=4 && fault<=10) assert(asserted && vermeer_blocked_rc);
            if (fault!=9) assert(!restored);
        }
    }
}
""")

    def test_link_loss_dma_guard(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/platform/cnss2/pci.c').read_text()
        i = src.index('static int cnss_rc0_isolate_link_loss(')
        self.execute(r"""
struct pci_dev {int dev;};
struct cnss_plat_data {int event_work,driver_state,pm_suspend_in_progress;};
struct cnss_pci_data {
    struct cnss_plat_data *plat_priv;
    struct pci_dev *pci_dev;
    int vermeer_host_stopped,default_state,pci_link_down_ind,vermeer_mhi_stopping;
    int vermeer_dma_pending,mhi_state,vermeer_isolated_sleep,pci_link_state;
    int qmi_send_usage_count,vermeer_l1_users,vermeer_ecam_wakes,vermeer_force_idle;
};
enum { CNSS_SHUTDOWN_DEVICE, CNSS_PCI_PROBE_DONE, CNSS_IN_REBOOT,
       CNSS_IN_SUSPEND_RESUME, CNSS_MHI_POWERING_OFF, CNSS_MHI_POWER_ON };
static struct cnss_plat_data board;
static int fault,refs,locked,bus,isolated,checked;
#define WRITE_ONCE(x,y) ((x)=(y))
#define test_bit(i,x) (*(x)&(1<<(i)))
#define cnss_rc0_restarting(p) (fault!=1)
#define current_work() (&board.event_work)
#define pm_runtime_get_if_active(d) (fault==2 ? 0 : ++refs)
#define pm_runtime_put_noidle(d) (--refs)
#define pci_dev_trylock(d) (fault==3 ? 0 : ++locked)
#define pci_dev_unlock(d) (--locked)
#define mutex_lock(m) (++bus)
#define mutex_unlock(m) (--bus)
#define atomic_read(p) (*(p))
#define completion_done(p) (*(p))
#define cnss_is_device_powered_on(p) (fault!=4)
#define pci_is_enabled(p) (fault!=5)
#define PCI_LINK_UP 1
#define spin_lock_irqsave(l,f) ((f)=1)
#define spin_unlock_irqrestore(l,f) assert(f)
#define cnss_pr_info(...)
static int vermeer_pcie_recover_link(struct pci_dev *p, int image) {
    assert(p && image && bus && locked && refs);
    ++isolated;
    return fault==6 ? -ETIMEDOUT : 0;
}
static int cnss_rc0_stop_dma(struct cnss_pci_data *p) {
    assert(!p->pci_link_down_ind && p->vermeer_dma_pending &&
           p->vermeer_mhi_stopping && isolated && locked && bus);
    ++checked;
    return fault==7 ? -EIO : 0;
}
""" + src[i:src.index('\n}', i)+2] + r"""
int main(void) {
    struct pci_dev dev={0};
    for (fault=0;fault<=15;fault++) {
        board.driver_state=3;
        board.pm_suspend_in_progress=fault==8;
        struct cnss_pci_data p={&board,&dev,1,1,1,1,1,48,0,1,0,0,0,1};
        if (fault==9) p.vermeer_l1_users=1;
        if (fault==10) p.vermeer_ecam_wakes=1;
        if (fault==11) p.vermeer_host_stopped=0;
        if (fault==12) p.vermeer_force_idle=0;
        if (fault==13) p.mhi_state=0;
        if (fault==14) board.driver_state|=4;
        if (fault==15) p.qmi_send_usage_count=1;
        isolated=checked=0;
        int ret=cnss_rc0_isolate_link_loss(&p);
        assert(!refs && !locked && !bus && p.vermeer_mhi_stopping);
        assert(!!ret==!!fault && !!p.vermeer_dma_pending==!!fault);
        assert(isolated==(!fault || fault==6 || fault==7));
        assert(checked==(!fault || fault==7));
    }
}
""")

    def test_l1ss_transaction(self):
        src = (ROOT / 'drivers/pci/pcie/aspm.c').read_text()
        core = src[src.index('static int vermeer_check_l1ss('):
                   src.index('EXPORT_SYMBOL_GPL(vermeer_pcie_l1ss)')]
        pci = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/platform/cnss2/pci.c').read_text()
        cnss = pci[pci.index('static bool cnss_l1_intact('):pci.index('static int cnss_l1_set(')]
        self.execute(r"""
typedef uint32_t u32;
typedef uint16_t u16;
struct pci_dev { int dev, current_state, ltr_path, l1ss; u32 ctl; };
struct cnss_pci_data { struct pci_dev *pci_dev; bool l1_active, l1_fault, l1_runtime_seen; };
struct pcie_link_state {
    struct pci_dev *pdev, *downstream;
    int aspm_support, aspm_default, aspm_capable, aspm_disable, aspm_enabled;
};
static struct pci_dev rc, ep;
static struct pcie_link_state mock_link;
static int blocked, missing, aspm_policy, aspm_disabled, writes, broken, locked, reads;
#define PCI_D0 0
#define PCIE_LINK_STATE_L1 4
#define PCIE_LINK_STATE_L1_1 8
#define PCIE_LINK_STATE_L1_2 16
#define PCIE_LINK_STATE_L1SS 120
#define PCI_L1SS_CTL1_ASPM_L1_1 8
#define PCI_L1SS_CTL1_ASPM_L1_2 4
#define PCI_L1SS_CTL1_L1SS_MASK 15
#define PCI_EXP_LNKCTL_ASPM_L1 2
#define PCI_EXP_DEVCTL2_LTR_EN 1024
#define PCI_EXP_DEVCTL2 40
#define PCI_EXP_LNKCTL 16
#define U16_MAX UINT16_MAX
#define U32_MAX UINT32_MAX
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(*(a)))
#define pci_dev_is_disconnected(d) false
#define pci_upstream_bridge(d) (&rc)
#define vermeer_pcie_rc0_blocked() blocked
#define vermeer_pcie_is_kiwi_cnss(d) true
#define cnss_rc0_inaccessible(p) blocked
#define cnss_l1_log(p,s) ((void)0)
#define cnss_pr_info(...)
#define pcie_aspm_get_link(d) (missing ? NULL : &mock_link)
#define POLICY_DEFAULT 0
#define down_read(p) assert(locked++ == 0)
#define up_read(p) assert(--locked == 0)
#define mutex_lock(p) assert(locked++ == 1)
#define mutex_unlock(p) assert(--locked == 1)
#define pci_info(...)
#define policy_to_aspm_state(l) ((l)->aspm_default)
#define pcie_capability_read_word(d,o,v) (*(v)=(o)==16 ? 3 : ((d)->ltr_path ? 1024 : 0),0)
#define pci_read_config_dword(d,o,v) (reads++, *(v)=(d)->ctl,broken==3)
static void pcie_config_aspm_link(struct pcie_link_state *l, int state) {
    assert(locked==2);
    ++writes;
    l->aspm_enabled=state;
    rc.ctl = state==31 ? 12 : 0;
    if (broken==2 && state==7) return;
    ep.ctl = broken && state==31 ? 4 : rc.ctl;
}
""" + core + cnss + r"""
int main(void) {
    for(int i=0;i<15;i++){
        struct cnss_pci_data priv = {.pci_dev=&ep};
        rc = ep = (struct pci_dev){.ltr_path=1,.l1ss=256};
        mock_link=(struct pcie_link_state){&rc,&ep,127,7,127,0,7};
        missing = i==1;
        blocked = i==2;
        aspm_policy = i==3;
        aspm_disabled = i==4;
        if(i==5) ep.l1ss=0;
        if(i==6) rc.ltr_path=0;
        if(i==7) ep.current_state=3;
        if(i==8) mock_link.aspm_disable=8;
        if(i==9) mock_link.aspm_capable=7;
        if(i==10) rc.ctl=UINT32_MAX;
        if(i==11) mock_link.aspm_enabled=3;
        broken=i>=12 ? i-11 : 0;
        reads=writes=0;
        int r=cnss_l1_change(&priv,true);
        assert(!locked);
        if(!i){
            assert(!r && priv.l1_active && ep.ctl==12 && rc.ctl==12);
            assert(!cnss_l1_change(&priv,false));
            assert(!priv.l1_active && !ep.ctl && !rc.ctl && writes==2);
        } else {
            assert(r<0 && !priv.l1_active);
            if(blocked) assert(!reads);
            assert(writes==((i==12 || i==13) ? 2 : 0));
            assert(priv.l1_fault==(i==13));
            if(i==13) assert(cnss_l1_change(&priv,true)==-EUCLEAN);
        }
        assert(mock_link.aspm_default==7);
    }
}
""")

    def test_l1ss_control(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/platform/cnss2/pci.c').read_text()
        setter = src[src.index('static int cnss_l1_set('):src.index('static const struct kernel_param_ops cnss_l1_ops')]
        self.execute(r"""
struct module { int state; };
struct kernel_param { struct module *mod; };
struct pci_dev { int dev; };
struct platform { int pm_suspend_in_progress; };
struct cnss_pci_data {
    struct platform *plat_priv;
    int vermeer_rc0, fast_id, vermeer_l1_users;
};
static struct platform plat;
static struct cnss_pci_data mock_priv = { &plat, 1 };
static struct pci_dev target;
static bool vermeer_l1ss;
static int f, refs, devlock, rpm, bus, writes;
#define MODULE_STATE_COMING 1
#define kstrtobool(v,p) (*(p)=(*(v)=='Y'),f==1 ? -EINVAL : 0)
#define param_set_bool(v,k) (vermeer_l1ss=true,0)
#define pci_get_domain_bus_and_slot(d,b,n) (f==2 ? NULL : (++refs,&target))
#define pci_dev_put(e) assert(refs--==1)
#define device_trylock(d) (f==3 ? 0 : ++devlock)
#define device_unlock(d) assert(devlock--==1)
#define vermeer_pcie_is_kiwi_cnss(d) (f!=4)
#define vermeer_pcie_rc0_blocked() (f==5)
#define cnss_get_pci_priv(e) (f==6 ? NULL : &mock_priv)
#define pm_runtime_resume_and_get(d) (f==7 ? -EIO : (++rpm,0))
#define pm_runtime_mark_last_busy(d) assert(!bus)
#define pm_runtime_put_autosuspend(d) assert(rpm--==1)
#define mutex_lock(m) assert(bus++==0 && rpm && devlock)
#define mutex_unlock(m) assert(bus--==1)
#define cnss_rc0_ready(p) (f!=8)
#define cnss_rc0_inaccessible(p) (f==9)
#define test_bit(b,p) (f==10)
#define cnss_pci_get_auto_suspended(p) (f==11)
#define cnss_l1_change(p,on) (writes++,f==12 ? -EUCLEAN : 0)
#define WRITE_ONCE(x,v) ((x)=(v))
""" + setter + r"""
int main(void) {
    struct module mod={1};
    struct kernel_param kp={&mod};
    assert(!cnss_l1_set("Y",&kp) && vermeer_l1ss && !writes);
    mod.state=0;
    for(f=0;f<=15;f++){
        writes=vermeer_l1ss=0;
        mock_priv.fast_id=f==13;
        mock_priv.vermeer_l1_users=f==14;
        plat.pm_suspend_in_progress=f==15;
        int r=cnss_l1_set("Y",&kp);
        assert(!refs && !bus && !rpm && !devlock);
        assert(!!r==!!f && vermeer_l1ss==!f);
        assert(writes==(!f || f==12));
        if(!f) assert(!cnss_l1_set("N",&kp) && !vermeer_l1ss);
    }
}
""")

    def test_pci_snapshot(self):
        src = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/platform/cnss2/pci.c').read_text()
        late = src.index('static int cnss_rc0_suspend_late(')
        body = src[late:src.index('\n}', late)]
        self.assertNotIn('cnss_fast_link_snapshot(', body)
        self.assertLess(body.index('pci_save_state(pdev)'), body.index('vermeer_drv_validate('))
        start = src.index('static void cnss_fast_link_snapshot(')
        self.execute(r"""
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint16_t u16;
struct pci_dev { u16 l1ss, ltr, ltr_path; };
enum { PCI_EXP_LNKCAP, PCI_EXP_LNKCTL, PCI_EXP_LNKSTA, PCI_EXP_DEVCTL2,
       PCI_L1SS_CAP=4, PCI_L1SS_CTL1=8, PCI_L1SS_CTL2=12, PCI_LTR_MAX_SNOOP_LAT=4 };
static char logline[2][256];
static int logs, reads, fail;
#define cnss_pr_info(...) snprintf(logline[logs++],256,__VA_ARGS__)
#define pci_name(d) "ep"
#define pci_find_ext_capability(d,id) ((d)->ltr)
#define pcie_capability_read_word(d,o,v) (*(v)=(o),0)
#define pcie_capability_read_dword pcie_capability_read_word
static int pci_read_config_dword(struct pci_dev *d, int off, u32 *v) {
    assert(off >= 0x100);
    *v = off;
    return ++reads == fail;
}
""" + src[start:src.index('#endif', start)] + r"""
int main(void) {
    struct pci_dev dev = {0};
    cnss_fast_link_snapshot(NULL, 1);
    assert(!logs);
    cnss_fast_link_snapshot(&dev, 2);
    assert(!reads && logs == 2 && strstr(logline[1], "pos=0 cap=0"));
    dev.l1ss = 0x100;
    dev.ltr = 0x200;
    for (fail = 0; fail <= 4; fail++) {
        reads = logs = 0;
        cnss_fast_link_snapshot(&dev, 3);
        assert(reads == 4 && logs == 2);
        assert(strstr(logline[0], fail ? "err=1" : "err=0"));
        assert(strstr(logline[0], "ltr=0x200/0x204"));
        assert(strstr(logline[1], "cap=0x104 ctl1=0x108 ctl2=0x10c"));
    }
}
""")

    def test_mhi(self):
        src = (ROOT / 'drivers/bus/mhi/host/vermeer.c').read_text()
        hdr = (ROOT / 'include/linux/soc/qcom/vermeer_mhi.h').read_text()
        self.execute(MHI + hdr[hdr.index('struct vermeer_mhi_snapshot {'):hdr.index('#endif')] +
                     src[src.index('static int fast_check('):] + MHI_TEST)

    def test_wow_flags_and_ack(self):
        pmo = (ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan/qcacld-3.0/'
               'components/pmo/core/src/wlan_pmo_suspend_resume.c').read_text()
        start = pmo.index('if (htc_can_suspend_link(', pmo.index('pmo_core_enable_wow_in_fw('))
        flags = pmo[start:pmo.index('if (wow_params->is_unit_test)', start)]
        ack = pmo.index('if (fast_id && !psoc_ctx->wow.target_suspend.force_set', start)
        self.assertLess(pmo.index('if (pmo_core_get_wow_nack(', start), ack)
        self.assertIn('goto out;', pmo[pmo.index('vermeer_wow_stage("wow_reject"', start):ack])
        self.execute(r"""
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define QCA_WIFI_KIWI 1
#define QDF_SYSTEM_SUSPEND 0
#define WMI_WOW_FLAG_ENABLE_DRV_PCIE_L1SS_SLEEP 16
#define PMO_WOW_REQUIRED_CREDITS 2
#define htc_can_suspend_link(x) (mask & 1)
#define qdf_is_drv_connected() false
#define vermeer_drv_request() ((mask & 16) ? 17 : 0)
#define vermeer_drv_ack(id, flags) (accepted=(id))
#define pmo_info(...)
#define pmo_debug(...)
#define hif_rtpm_print_prevent_list()
#define htc_log_link_user_votes()
int main(void) {
    for (unsigned mask=0; mask<128; mask++) {
        struct { bool can_suspend_link; unsigned flags; } param = {mask & 2, 0x60};
        struct { bool is_unit_test; } wow = {mask & 4}, *wow_params=&wow;
        struct { struct { struct { bool force_set; } target_suspend; } wow; } ctx = {0}, *psoc_ctx=&ctx;
        unsigned fast_id=0, accepted=0, type=mask & 8;
        int host_credits=mask & 32, hif_ctx=0;
        ctx.wow.target_suspend.force_set=mask & 64;
""" + flags + pmo[ack:pmo.index('#endif', ack)] + r"""
        bool requested = (mask & 31)==19;
        assert(param.flags==(requested ? 0x70 : 0x60));
        assert(accepted==(requested && (mask & 96)==32 ? 17 : 0));
    }
}
""")

    def test_noirq_skip_and_reclaim(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/pcie-rc0.c').read_text()
        start = src.index('smp_store_release(&vermeer_blocked_rc, pcie->pci);',
                          src.index('/* Child noirq is complete.'))
        end = src.index('\n\treturn ret;', start)
        self.execute(r"""
static void *vermeer_blocked_rc;
static int handoff, fast, local, link_failure, checks;
#define qcom_pcie_vermeer_suspend(p) handoff
#define vermeer_drv_armed() fast
#define vermeer_pcie_clocks_restored() local
#define qcom_pcie_vermeer_check_link(p) (checks++,link_failure)
#define dev_info(...)
static int noirq(void) {
    static struct host { void *pci; } h = {&h}; struct host *pcie = &h;
    int ret;
""" + src[start:end] + r"""
    return ret;
}
int main(void) {
    for (int m = 0; m < 16; m++) {
        fast = !!(m & 1);
        local = !!(m & 2);
        handoff = (m & 4) ? -EIO : 0;
        link_failure = !!(m & 8);
        checks = 0;
        int expected = handoff ? -EIO : fast && local ? -EAGAIN : 0;
        assert(noirq() == expected);
        assert(checks == (expected && local));
        assert(!!vermeer_blocked_rc == !(checks && !link_failure));
    }
}
""")
