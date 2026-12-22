# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the board's retained PM records without suspending a device."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]


class VermeerPM(unittest.TestCase):
    def test_standby_defaults(self):
        config = (ROOT / 'arch/arm64/configs/vermeer/board.config').read_text()
        cmdline = next(line for line in config.splitlines() if line.startswith('CONFIG_CMDLINE='))
        self.assertIn('mem_sleep_default=s2idle', cmdline)
        self.assertNotIn('icc_bcm_voter.vermeer_allow_', cmdline)

    def test_pcie_drv_l1ss_timeout(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/pcie-qcom-vermeer.c').read_text()
        start = src.index('static u32 vermeer_drv_l1ss_timeout_ms(')
        helper = src[start:src.index('\n}', start) + 2]
        self.assertIn('DRV_L1SS_TIMEOUT_US\t100000', src)
        self.assertIn('drv_send(DRV_SLEEP, l1ss_timeout_ms)', src)
        test = r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
struct node { int unused; } node;
struct device { struct node *of_node; };
static int prop_ret;
static u32 prop_value;
#define DRV_L1SS_TIMEOUT_US 100000
static int of_property_read_u32(const struct node *np, const char *name, u32 *out)
{
    assert(np == &node);
    assert(!strcmp(name, "qcom,drv-l1ss-timeout-us"));
    if (!prop_ret)
        *out = prop_value;
    return prop_ret;
}
""" + helper + r"""
int main(void)
{
    struct device dev = { &node };
    prop_ret = -EINVAL;
    assert(vermeer_drv_l1ss_timeout_ms(&dev) == 100);
    prop_ret = 0;
    prop_value = 250000;
    assert(vermeer_drv_l1ss_timeout_ms(&dev) == 250);
    prop_value = 999;
    assert(vermeer_drv_l1ss_timeout_ms(&dev) == 0);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'l1ss'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=test, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_pcie_perst_recovery(self):
        src = (ROOT / 'drivers/pci/controller/dwc/pcie-qcom.c').read_text()
        start = src.index('static int vermeer_pcie_reinit_rc0(')
        helper = src[start:src.index('\n}', start) + 2]
        self.assertIn('int vermeer_pcie_reset_endpoint(', src)
        self.assertIn('pci_dev->vendor != 0x17cb', src)
        self.assertIn('pci_dev->device != 0x1107', src)
        self.assertIn('pci_domain_nr(pci_dev->bus) != 0', src)
        self.assertIn('pci_find_host_bridge(pci_dev->bus)', src)
        self.assertIn('vermeer_pcie_resume(dev, pcie->parf)', src)
        self.assertIn('vermeer_wlan_power_cycle(pci_dev)', src)
        self.assertIn('vermeer_pcie_reinit_rc0(pci_dev, pcie)', src)
        self.assertLess(src.index('vermeer_pcie_resume(dev, pcie->parf)'),
                        src.index('vermeer_pcie_reinit_rc0(pci_dev, pcie)'))
        test = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
struct device { int unused; };
struct pci_dev { int unused; };
struct dw_pcie_rp { int unused; };
struct dw_pcie { struct device *dev; struct dw_pcie_rp pp; };
struct qcom_pcie { struct dw_pcie *pci; bool suspended; };
static int seq[16], nseq;
static int power_rc, host_rc, setup_rc, start_rc, wait_rc;
static void record(int code) { seq[nseq++] = code; }
#define vermeer_wlan_power_cycle(pci_dev) \
    (record(0), (void)(pci_dev), power_rc)
#define qcom_pcie_host_deinit(pp) record(1)
#define qcom_pcie_host_init(pp) (record(2), host_rc)
#define dw_pcie_setup_rc(pp) (record(3), setup_rc)
#define dw_pcie_start_link(pci) (record(4), (void)(pci), start_rc)
#define dw_pcie_wait_for_link(pci) (record(5), (void)(pci), wait_rc)
#define qcom_pcie_icc_opp_update(pcie) record(6)
#define dev_warn(dev, ...) ((void)(dev))
#define usleep_range(min, max) do { \
    assert((min) == 10000 && (max) == 11000); \
} while (0)
""" + helper + r"""
int main(void)
{
    struct device dev = {0};
    struct pci_dev pdev = {0};
    struct dw_pcie pci = { .dev = &dev };
    struct qcom_pcie pcie = { .pci = &pci };
    static const int init_seq[] = {1, 0, 2, 3, 4, 5, 6};
    static const int resumed_seq[] = {0, 2, 3, 4, 5, 6};
    static const int wait_fail_seq[] = {1, 0, 2, 3, 4, 5, 1};
    static const int init_fail_seq[] = {1, 0, 2};
    static const int setup_fail_seq[] = {1, 0, 2, 3, 1};
    static const int no_pwrseq_seq[] = {1, 0, 2, 3, 4, 5, 6};

    nseq = 0;
    pcie.suspended = false;
    power_rc = 0;
    host_rc = setup_rc = start_rc = wait_rc = 0;
    assert(!vermeer_pcie_reinit_rc0(&pdev, &pcie));
    assert(nseq == 7 && !memcmp(seq, init_seq, sizeof(init_seq)));
    assert(!pcie.suspended);

    nseq = 0;
    pcie.suspended = true;
    assert(!vermeer_pcie_reinit_rc0(&pdev, &pcie));
    assert(nseq == 6 && !memcmp(seq, resumed_seq, sizeof(resumed_seq)));
    assert(!pcie.suspended);

    nseq = 0;
    pcie.suspended = false;
    power_rc = -ENODEV;
    assert(!vermeer_pcie_reinit_rc0(&pdev, &pcie));
    assert(nseq == 7 && !memcmp(seq, no_pwrseq_seq, sizeof(no_pwrseq_seq)));
    assert(!pcie.suspended);

    nseq = 0;
    pcie.suspended = false;
    power_rc = -EIO;
    assert(vermeer_pcie_reinit_rc0(&pdev, &pcie) == -EIO);
    assert(nseq == 2 && seq[0] == 1 && seq[1] == 0);
    assert(pcie.suspended);

    nseq = 0;
    pcie.suspended = false;
    power_rc = 0;
    wait_rc = -ETIMEDOUT;
    assert(vermeer_pcie_reinit_rc0(&pdev, &pcie) == -ETIMEDOUT);
    assert(nseq == 7 && !memcmp(seq, wait_fail_seq, sizeof(wait_fail_seq)));
    assert(pcie.suspended);

    nseq = 0;
    pcie.suspended = false;
    host_rc = -EIO;
    setup_rc = start_rc = wait_rc = 0;
    assert(vermeer_pcie_reinit_rc0(&pdev, &pcie) == -EIO);
    assert(nseq == 3 && !memcmp(seq, init_fail_seq, sizeof(init_fail_seq)));
    assert(pcie.suspended);

    nseq = 0;
    pcie.suspended = false;
    host_rc = 0;
    setup_rc = -EINVAL;
    start_rc = wait_rc = 0;
    assert(vermeer_pcie_reinit_rc0(&pdev, &pcie) == -EINVAL);
    assert(nseq == 5 && !memcmp(seq, setup_fail_seq, sizeof(setup_fail_seq)));
    assert(pcie.suspended);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'perst'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=test, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_pci_pwrseq_power_cycle(self):
        src = (ROOT / 'drivers/pci/pwrctrl/pci-pwrctrl-pwrseq.c').read_text()
        start = src.index('int pci_pwrctrl_pwrseq_power_cycle(')
        helper = src[start:src.index('\n}', start) + 2]
        self.assertIn('EXPORT_SYMBOL_GPL(pci_pwrctrl_pwrseq_power_cycle)', src)
        self.assertIn('platform_set_drvdata(pdev, data)', src)
        test = r"""
#include <assert.h>
#include <errno.h>
#include <stddef.h>
struct device { int unused; };
struct pwrseq_desc { int unused; };
struct pci_pwrctrl_pwrseq_data { struct pwrseq_desc *pwrseq; };
static struct device pwr_dev, other_dev;
static struct pwrseq_desc desc;
static struct pci_pwrctrl_pwrseq_data cycle_data = { .pwrseq = &desc };
static int off_rc, on_rc, off_calls, on_calls, sleep_ms;
#define dev_get_drvdata(d) ((d) == &pwr_dev ? &cycle_data : NULL)
#define pwrseq_power_off(p) (++off_calls, assert((p) == &desc), off_rc)
#define pwrseq_power_on(p) (++on_calls, assert((p) == &desc), on_rc)
#define msleep(ms) (sleep_ms = (ms))
""" + helper + r"""
int main(void)
{
    assert(pci_pwrctrl_pwrseq_power_cycle(NULL, 20) == -EINVAL);
    assert(pci_pwrctrl_pwrseq_power_cycle(&other_dev, 20) == -ENODEV);

    off_calls = on_calls = sleep_ms = 0;
    off_rc = -EIO;
    assert(pci_pwrctrl_pwrseq_power_cycle(&pwr_dev, 20) == -EIO);
    assert(off_calls == 1 && !on_calls && !sleep_ms);

    off_calls = on_calls = sleep_ms = 0;
    off_rc = on_rc = 0;
    assert(!pci_pwrctrl_pwrseq_power_cycle(&pwr_dev, 20));
    assert(off_calls == 1 && on_calls == 1 && sleep_ms == 20);

    off_calls = on_calls = sleep_ms = 0;
    off_rc = 0;
    on_rc = -EAGAIN;
    assert(pci_pwrctrl_pwrseq_power_cycle(&pwr_dev, 20) == -EAGAIN);
    assert(off_calls == 1 && on_calls == 1 && sleep_ms == 20);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'pwrseq_cycle'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=test, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_retained_phases(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/suspend.c').read_text()
        helper = src[src.index('#define VERMEER_PM_MAGIC'):src.index('static void vermeer_suspend_resume')]
        test = r"""
#include <assert.h>
static unsigned int reports;
#define pr_info(...) (reports++)
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
typedef int32_t s32;
#define __iomem
#define NSEC_PER_SEC 1000000000ULL
#define div_u64(x,y) ((x)/(y))
#define ktime_get_boot_fast_ns() (seconds_now * NSEC_PER_SEC)
#define wmb() ((void)0)
#define memcpy_toio memcpy
#define memcpy_fromio memcpy
#define writel(v,p) (*(u32 *)(p) = (v))
static u32 seconds_now;
""" + helper + r"""
int main(void)
{
    u32 page[1024] = {0}, code, seconds;
    struct vermeer_pm_record *odd = vermeer_pm_slot(page, 1);
    struct vermeer_pm_record *even = vermeer_pm_slot(page, 0);
    assert(!vermeer_pm_previous(page, 28, &code, &seconds));
    vermeer_pm_counts(1, 2, 3);
    seconds_now = 233;
    vermeer_pm_save(page, 17);
    assert(pm_readback == 1);
    seconds_now++;
    vermeer_pm_save(page, 16);
    memset(page, 0xff, 128); /* damaged legacy ring cursors */
    assert(vermeer_pm_previous(page, 28, &code, &seconds));
    assert(code == 16 && seconds == 234 && reports == 1);
    assert(previous_counts && previous.ddr == 3);
    assert(!vermeer_pm_previous(page, 28, &code, &seconds));

    vermeer_pm_save(page, 17);
    vermeer_pm_save(page, 16);
    odd->magic = even->magic = 0; /* only the header cache line survived */
    assert(vermeer_pm_previous(page, 28, &code, &seconds) && code == 16);
    assert(!vermeer_pm_previous(page, 28, &code, &seconds));
    vermeer_pm_save(page, 17);
    vermeer_pm_save(page, 16);
    page[4] = 0;
    even->magic = 0; /* reset before commit */
    assert(vermeer_pm_previous(page, 28, &code, &seconds) && code == 17);
    vermeer_pm_save(page, 17);
    vermeer_pm_save(page, 28);
    odd->seconds_inv ^= 1;
    assert(!vermeer_pm_previous(page, 28, &code, &seconds));
    pm_sequence = UINT32_MAX - 1;
    vermeer_pm_save(page, 17);
    vermeer_pm_save(page, 16);
    assert(vermeer_pm_previous(page, 28, &code, &seconds) && code == 16);
    assert(page[0] == UINT32_MAX && page[1023] == 0);
    vermeer_pm_save(page, 17);
    page[4] = 0;
    odd->ddr ^= 1;
    reports = 0;
    assert(vermeer_pm_previous(page, 28, &code, &seconds) && code == 17);
    assert(!reports && !previous_counts);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'pm'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=test, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_cdsp_lifetime(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/cdsp.c').read_text()
        helper = src[src.index('static struct rproc *cdsp;'):]
        test = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <sys/types.h>
struct device { struct device *parent; void *of_node; };
struct rproc { struct device dev; };
struct work_struct {};
struct kobject {};
struct attribute {};
struct kobj_attribute { struct attribute attr; };
struct attribute_group { const char *name; struct attribute **attrs; };
static bool board, recovery;
static int result, calls, delay, group_error;
#define of_machine_is_compatible(n) board
#define of_device_is_compatible(n,c) ((n) != NULL)
#define vermeer_in_recovery() recovery
#define rproc_boot(r) (calls++, result)
#define WRITE_ONCE(p,v) ((p) = (v))
#define READ_ONCE(p) (p)
#define cmpxchg(p,a,b) __sync_val_compare_and_swap(p,a,b)
#define dev_info(...) ((void)0)
#define DECLARE_DELAYED_WORK(w,f) struct work_struct w
#define sysfs_streq(a,b) (!strcmp(a,b))
#define mod_delayed_work(q,w,d) (delay = (d))
#define queue_delayed_work(q,w,d) do { if (delay < 0) delay = (d); } while (0)
#define cancel_delayed_work_sync(w) (delay = -1)
#define HZ 100
#define __ATTR_WO(n) {}
#define sysfs_create_group(k,g) ((void)(g), group_error)
#define sysfs_remove_group(k,g) ((void)(g))
""" + helper + r"""
int main(void)
{
    struct device parent = { .of_node = &parent };
    struct rproc a = { .dev.parent = &parent }, b = { .dev.parent = &parent };
    delay = -1;
    assert(!vermeer_cdsp_register(&a) && !cdsp);
    board = recovery = true;
    assert(!vermeer_cdsp_register(&a) && !cdsp);
    recovery = false;
    parent.of_node = NULL;
    assert(!vermeer_cdsp_register(&a) && !cdsp);
    parent.of_node = &parent;
    group_error = -ENOMEM;
    assert(vermeer_cdsp_register(&a) == -ENOMEM && !cdsp);
    group_error = 0;
    assert(!vermeer_cdsp_register(&a) && cdsp == &a && delay == 90 * HZ);
    assert(vermeer_cdsp_register(&b) == -EBUSY);
    assert(boot_store(NULL, NULL, "0", 1) == -EINVAL);
    assert(boot_store(NULL, NULL, "1", 1) == 1 && delay == 0);
    result = -EIO;
    vermeer_cdsp_start(&cdsp_work);
    assert(!started && calls == 1);
    result = 0;
    assert(boot_store(NULL, NULL, "1", 1) == 1);
    vermeer_cdsp_start(&cdsp_work);
    vermeer_cdsp_start(&cdsp_work);
    assert(started && calls == 2);
    vermeer_cdsp_unregister(&b);
    assert(cdsp == &a);
    vermeer_cdsp_unregister(&a);
    assert(!cdsp && delay == -1);
    assert(!vermeer_cdsp_register(&a));
    vermeer_cdsp_start(&cdsp_work);
    assert(started && !requested && calls == 3);
    vermeer_cdsp_unregister(&a);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'cdsp'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=test, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_unplugged_gadget(self):
        source = (ROOT / 'drivers/usb/dwc3/dwc3-qcom.c').read_text()
        start = source.index('static int dwc3_qcom_usb_online(')
        online = source[start:source.index('\n}', start) + 2]
        start = source.index('static void dwc3_qcom_gadget_suspended(')
        gate = source[start:source.index('\n}', start) + 2]
        core = (ROOT / 'drivers/usb/dwc3/core.c').read_text()
        call = core.index('dwc->glue_ops->gadget_suspended(dwc)')
        self.assertLess(core.index('synchronize_irq(dwc->irq_gadget);',
                                   core.index('static int dwc3_suspend_common')), call)
        self.assertLess(call, core.index('dwc3_core_exit(dwc);',
                                         core.index('static int dwc3_suspend_common')))
        test = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
struct power_supply { int value; } supply;
union power_supply_propval { int intval; };
static int writes, refs, traces;
static bool present = true, vermeer = true;
#define POWER_SUPPLY_PROP_ONLINE 1
static struct power_supply *power_supply_get_by_name(const char *name)
{
    if (!present) return 0;
    refs++;
    return &supply;
}
static int power_supply_get_property(struct power_supply *s, int prop,
                                     union power_supply_propval *val)
{
    val->intval = s->value;
    return s->value < 0 ? s->value : 0;
}
#define power_supply_put(s) (refs--)
#define IS_ENABLED(x) 1
#define of_machine_is_compatible(x) vermeer
#define PM_SUSPEND_TO_IDLE 1
#define USB_ROLE_HOST 1
#define DWC3_GCTL_PRTCAP_DEVICE 2
#define UTMI_OTG_VBUS_VALID 1
#define LANE0_PWR_PRESENT 2
#define DWC3_GUSB2PHYCFG_ENBLSLPM 4
#define DWC3_GUSB2PHYCFG_SUSPHY 8
#define PWR_EVNT_LPM_IN_L2_MASK 1
#define PWR_EVNT_LPM_OUT_L2_MASK 2
#define __iomem
typedef unsigned int u32;
struct dwc3 { int current_dr_role, num_usb2_ports; };
struct dwc3_qcom { bool is_suspended; int current_role, num_ports; void *qscratch_base; };
static struct dwc3_qcom q;
static int pm_suspend_target_state, event, pwr_evnt_irq_stat_reg[1];
#define to_dwc3_qcom(d) (&q)
#define dwc3_qcom_clrbits(base,reg,bits) (writes |= (bits))
#define dwc3_qcom_setbits(base,reg,bits) (writes |= (bits))
#define writel(v,p) (*(int *)(p) = (v))
#define readl(p) 0
#define readl_poll_timeout(p,v,cond,delay,limit) \
    (assert(*(int *)(p) == 3 && writes == 15 && limit == 5000), (v) = 1, (cond) ? 0 : -1)
#define dev_info_ratelimited(dev,fmt,...) ((void)printf(fmt, __VA_ARGS__))
#define TPS(x) x
#define trace_suspend_resume(...) (traces++)
#include <stdio.h>
""" + online + gate + r"""
static void check(int state, bool asleep, int role, int core, int expected)
{
    struct dwc3 dwc = {core, 1};
    q = (struct dwc3_qcom){asleep, role, 1, &event};
    pm_suspend_target_state = state;
    event = writes = traces = 0;
    dwc3_qcom_gadget_suspended(&dwc);
    assert(event == (expected ? 3 : 0));
    assert(writes == expected && refs == 0);
    assert(traces == (expected ? 2 : 0));
}
int main(void)
{
    check(1, false, 2, 2, 15);
    check(1, false, 0, 2, 15);
    check(1, true, 2, 2, 0);
    check(1, false, 1, 2, 0);
    check(1, false, 2, 1, 0);
    check(0, false, 2, 2, 0);
    vermeer = false;
    check(1, false, 2, 2, 0);
    vermeer = true;
    supply.value = 1;
    check(1, false, 2, 2, 0);
    supply.value = -EIO;
    check(1, false, 2, 2, 0);
    present = false;
    check(1, false, 2, 2, 0);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'unplug'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=test, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_interconnect_boot_handoff(self):
        voter = (ROOT / 'drivers/interconnect/qcom/bcm-voter.c').read_text()
        rpmh = (ROOT / 'drivers/interconnect/qcom/icc-rpmh.c').read_text()
        sm8550 = (ROOT / 'drivers/interconnect/qcom/sm8550.c').read_text()

        self.assertNotIn('vermeer_allow_', voter)
        self.assertIn('voter->init = true', voter)
        self.assertIn('qcom_icc_bcm_voter_clear_init', voter)
        self.assertIn('provider->get_bw = vermeer_icc_get_bw_stub', rpmh)
        self.assertIn('void qcom_icc_rpmh_sync_state(struct device *dev)', rpmh)
        self.assertIn('qcom_icc_bcm_voter_clear_init(qp->voter)', rpmh)
        self.assertEqual(rpmh.count('!bcm->keepalive && !bcm->keepalive_early'), 2)
        self.assertIn('ret = qcom_icc_bcm_init(bcm, dev);', rpmh)
        self.assertLess(rpmh.index('ret = qcom_icc_bcm_init(bcm, dev);'),
                        rpmh.index('(!bcm->keepalive && !bcm->keepalive_early)'))
        self.assertLess(rpmh.index('icc_sync_state(dev);'),
                        rpmh.index('if (!vermeer_qnoc())'))
        self.assertIn('.keepalive_early = true', sm8550)
        self.assertIn('.sync_state = qcom_icc_rpmh_sync_state', sm8550)

        div = voter[voter.index('static u64 bcm_div'):
                    voter.index('/* BCMs with enable_mask')]
        mask = voter[voter.index('static void bcm_aggregate_mask'):
                     voter.index('\nstatic void bcm_aggregate(')]
        aggregate = voter[voter.index('static void bcm_aggregate('):
                          voter.index('\nstatic void bcm_apply_vermeer_keepalive(')]
        keepalive = voter[voter.index('static void bcm_apply_vermeer_keepalive('):
                          voter.index('\nstatic inline void tcs_cmd_gen')]
        get_bw = rpmh[rpmh.index('static int vermeer_icc_get_bw_stub'):
                      rpmh.index('\n}', rpmh.index('static int vermeer_icc_get_bw_stub')) + 2]
        test = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint64_t u64;
#define QCOM_ICC_NUM_BUCKETS 5
#define QCOM_ICC_BUCKET_AMC 0
#define QCOM_ICC_BUCKET_WAKE 1
#define QCOM_ICC_BUCKET_SLEEP 2
#define max(a, b) ((a) > (b) ? (a) : (b))
#define do_div(n, b) ((n) /= (b))
struct bcm_db { u32 unit; u16 width; };
struct qcom_icc_node {
    u64 sum_avg[QCOM_ICC_NUM_BUCKETS];
    u64 max_peak[QCOM_ICC_NUM_BUCKETS];
    u16 channels;
    u16 buswidth;
};
struct qcom_icc_bcm {
    bool keepalive;
    bool keepalive_early;
    u32 enable_mask;
    u64 vote_scale;
    u64 vote_x[QCOM_ICC_NUM_BUCKETS];
    u64 vote_y[QCOM_ICC_NUM_BUCKETS];
    struct bcm_db aux_data;
    size_t num_nodes;
    struct qcom_icc_node *nodes[1];
};
struct bcm_voter { bool init; };
struct icc_node { int unused; };
""" + div + '\n' + mask + '\n' + aggregate + '\n' + keepalive + '\n' + get_bw + r"""
static void init_bcm(struct qcom_icc_bcm *bcm, struct qcom_icc_node *node)
{
    memset(bcm, 0, sizeof(*bcm));
    memset(node, 0, sizeof(*node));
    bcm->num_nodes = 1;
    bcm->nodes[0] = node;
    bcm->vote_scale = 1;
    bcm->aux_data.width = 1;
    bcm->aux_data.unit = 1;
    node->buswidth = 1;
    node->channels = 1;
}

static void votes(const struct qcom_icc_bcm *bcm, int bucket, u64 x, u64 y)
{
    assert(bcm->vote_x[bucket] == x);
    assert(bcm->vote_y[bucket] == y);
}

int main(void)
{
    struct qcom_icc_node node;
    struct qcom_icc_bcm bcm;
    struct bcm_voter voter = { .init = true };
    struct icc_node inode = {0};
    u32 avg = 123, peak = 456;

    assert(!vermeer_icc_get_bw_stub(&inode, &avg, &peak));
    assert(!avg && !peak);

    init_bcm(&bcm, &node);
    bcm.keepalive = true;
    bcm_aggregate(&bcm, false);
    bcm_apply_vermeer_keepalive(&voter, &bcm);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 16000, 16000);
    votes(&bcm, QCOM_ICC_BUCKET_SLEEP, 16000, 16000);

    voter.init = false;
    memset(bcm.vote_x, 0, sizeof(bcm.vote_x));
    memset(bcm.vote_y, 0, sizeof(bcm.vote_y));
    bcm_aggregate(&bcm, false);
    bcm_apply_vermeer_keepalive(&voter, &bcm);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 1, 1);
    votes(&bcm, QCOM_ICC_BUCKET_SLEEP, 0, 0);

    node.sum_avg[QCOM_ICC_BUCKET_AMC] = 100;
    node.max_peak[QCOM_ICC_BUCKET_AMC] = 200;
    bcm_aggregate(&bcm, false);
    bcm_apply_vermeer_keepalive(&voter, &bcm);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 100, 200);

    init_bcm(&bcm, &node);
    bcm.keepalive_early = true;
    bcm_aggregate(&bcm, false);
    bcm_apply_vermeer_keepalive(&voter, &bcm);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 1, 1);
    bcm.keepalive_early = false;
    memset(bcm.vote_x, 0, sizeof(bcm.vote_x));
    memset(bcm.vote_y, 0, sizeof(bcm.vote_y));
    bcm_aggregate(&bcm, false);
    bcm_apply_vermeer_keepalive(&voter, &bcm);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 0, 0);
    votes(&bcm, QCOM_ICC_BUCKET_SLEEP, 0, 0);

    init_bcm(&bcm, &node);
    bcm.keepalive = true;
    bcm.enable_mask = 1;
    node.sum_avg[QCOM_ICC_BUCKET_AMC] = 1;
    node.sum_avg[QCOM_ICC_BUCKET_WAKE] = 1;
    bcm_aggregate_mask(&bcm, false);
    bcm_apply_vermeer_keepalive(&voter, &bcm);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 0, 1);
    votes(&bcm, QCOM_ICC_BUCKET_WAKE, 0, 1);
    votes(&bcm, QCOM_ICC_BUCKET_SLEEP, 0, 0);

    memset(&node, 0, sizeof(node));
    bcm_aggregate_mask(&bcm, false);
    bcm_apply_vermeer_keepalive(&voter, &bcm);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 1, 1);
    votes(&bcm, QCOM_ICC_BUCKET_SLEEP, 0, 0);

    voter.init = true;
    bcm_aggregate_mask(&bcm, false);
    bcm_apply_vermeer_keepalive(&voter, &bcm);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 16000, 16000);
    votes(&bcm, QCOM_ICC_BUCKET_SLEEP, 16000, 16000);

    /* ACK behavior for non-Vermeer targets stays unchanged. */
    voter.init = false;
    node.sum_avg[QCOM_ICC_BUCKET_AMC] = 1;
    bcm_aggregate_mask(&bcm, true);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 1, 1);
    memset(&node, 0, sizeof(node));
    node.buswidth = node.channels = 1;
    bcm_aggregate(&bcm, true);
    votes(&bcm, QCOM_ICC_BUCKET_AMC, 1, 1);
    votes(&bcm, QCOM_ICC_BUCKET_SLEEP, 0, 0);
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'icc'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=test, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_clock_sync_state(self):
        core = (ROOT / 'drivers/base/core.c').read_text()
        self.assertIn('void fw_devlink_sync_state_timeout(void)', core)
        self.assertIn('fw_devlink_sync_state = FW_DEVLINK_SYNC_STATE_TIMEOUT;', core)
        self.assertLess(core.index('#ifdef CONFIG_XIAOMI_VERMEER'),
                        core.index('void fw_devlink_sync_state_timeout(void)'))

        drivers = {
            'gcc-sm8550.c': ('gcc_vermeer_sync_state',
                             'qcom_cc_really_probe(&pdev->dev'),
            'gpucc-sm8550.c': ('gpu_cc_vermeer_sync_state',
                               'qcom_cc_really_probe(&pdev->dev'),
            'camcc-sm8550.c': ('cam_cc_vermeer_sync_state',
                               'ret = qcom_cc_probe(pdev'),
            'videocc-sm8550.c': ('video_cc_vermeer_sync_state',
                                 'int ret = qcom_cc_probe(pdev'),
            'dispcc-sm8550.c': ('disp_cc_vermeer_sync_state',
                                'qcom_cc_really_probe(&pdev->dev'),
        }
        for name, (callback, probe) in drivers.items():
            with self.subTest(driver=name):
                src = (ROOT / 'drivers/clk/qcom' / name).read_text()
                start = src.index(f'static void {callback}(struct device *dev)')
                end = src.index('\n}', start) + 2
                fn = src[start:end]
                self.assertLess(fn.index('clk_sync_state(dev);'),
                                fn.index('of_genpd_sync_state(dev->of_node);'))
                self.assertIn('IS_ENABLED(CONFIG_XIAOMI_VERMEER)', src)
                self.assertIn('of_machine_is_compatible("xiaomi,vermeer")', src)
                probe_pos = src.index(probe, start)
                install = src.rfind('dev_set_drv_sync_state', start, probe_pos)
                self.assertGreater(install, start)
        gcc = (ROOT / 'drivers/clk/qcom/gcc-sm8550.c').read_text()
        self.assertLess(gcc.index('fw_devlink_sync_state_timeout();'),
                        gcc.index('dev_set_drv_sync_state(&pdev->dev,'))
