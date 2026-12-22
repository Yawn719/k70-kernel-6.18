# SPDX-License-Identifier: GPL-2.0-only
"""Run the Vermeer WLAN firmware policy and PM cleanup paths with host stubs."""
from pathlib import Path
import subprocess
import tempfile
import unittest

WLAN = Path(__file__).resolve().parents[1] / 'modules/wlan'


def run_c(source, *flags):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'test'
        subprocess.run(['cc', '-Wall', '-Werror', *flags, '-x', 'c', '-', '-o', exe],
                       input=source, text=True, check=True)
        subprocess.run([exe], check=True)


class Kiwi(unittest.TestCase):
    def test_kiwi_endpoint_recovery_reset(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        start = src.index('int cnss_suspend_pci_link(')
        body = src[start:src.index('\n}', start) + 2]
        self.assertIn('vermeer_pcie_reset_endpoint(pci_priv->pci_dev)', body)
        self.assertIn('CNSS_DRIVER_RECOVERY', body)
        self.assertIn('pci_is_enabled(pci_priv->pci_dev)', body)
        self.assertIn('pci_priv->pci_link_state = PCI_LINK_DOWN;', body)
        self.assertLess(body.index('pci_set_power_state'),
                        body.index('vermeer_pcie_reset_endpoint'))
        self.assertLess(body.index('vermeer_pcie_reset_endpoint'),
                        body.index('cnss_set_pci_link(pci_priv, PCI_LINK_DOWN)'))

        start = src.index('static int cnss_pci_suspend(')
        body = src[start:src.index('\n}', start) + 2]
        self.assertIn('CNSS_DRIVER_RECOVERY', body)
        self.assertLess(body.index('CNSS_DRIVER_RECOVERY'),
                        body.index('cnss_pci_suspend_driver('))
        start = src.index('static int cnss_pci_resume(')
        body = src[start:src.index('\n}', start) + 2]
        self.assertIn('CNSS_DRIVER_RECOVERY', body)
        self.assertLess(body.index('CNSS_DRIVER_RECOVERY'),
                        body.index('cnss_pci_resume_bus('))

        start = src.index('static int cnss_qca6290_ramdump(')
        body = src[start:src.index('\n}', start) + 2]
        self.assertIn('link_ret = cnss_suspend_pci_link(pci_priv)', body)
        self.assertIn('return link_ret ?: dump_ret;', body)

    def test_cfg80211_closed_suspend(self):
        src = (WLAN / 'qcacld-3.0/core/hdd/src/wlan_hdd_power.c').read_text()
        start = src.index('int wlan_hdd_cfg80211_suspend_wlan(')
        body = src[start:src.index('\n}', start) + 2]
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdbool.h>
struct device { int unused; };
struct wiphy { struct device dev; };
struct cfg80211_wowlan { int unused; };
struct hdd_context {
    int driver_status;
    struct device *parent_dev;
};
struct osif_psoc_sync { int unused; };
enum {
    DRIVER_MODULES_UNINITIALIZED,
    DRIVER_MODULES_ENABLED,
    DRIVER_MODULES_CLOSED,
};
static struct hdd_context ctx;
static struct wiphy phy;
static int validate_rc, start_rc, inner_rc;
static int validate_calls, stop_calls, start_calls, inner_calls, sync_stop_calls;
#define wiphy_priv(w) ((w) == &phy ? &ctx : NULL)
#define wiphy_dev(w) (&(w)->dev)
#define hdd_err_rl(...)
#define hdd_debug(...)
#define wlan_hdd_validate_context(c) (validate_calls++, validate_rc)
#define pld_is_low_power_mode(d) false
#define hdd_psoc_idle_timer_stop(c) (stop_calls++)
#define osif_psoc_sync_op_start(d, s) (start_calls++, *(s) = (void *)1, start_rc)
#define _wlan_hdd_cfg80211_suspend_wlan(w, wow) (inner_calls++, inner_rc)
#define osif_psoc_sync_op_stop(s) (sync_stop_calls++)
""" + body + r"""
int main(void)
{
    assert(wlan_hdd_cfg80211_suspend_wlan(NULL, NULL) == -ENODEV);

    ctx.driver_status = DRIVER_MODULES_CLOSED;
    assert(!wlan_hdd_cfg80211_suspend_wlan(&phy, NULL));
    assert(!validate_calls && !stop_calls && !start_calls &&
           !inner_calls && !sync_stop_calls);

    ctx.driver_status = DRIVER_MODULES_UNINITIALIZED;
    assert(!wlan_hdd_cfg80211_suspend_wlan(&phy, NULL));
    assert(!validate_calls && !stop_calls && !start_calls &&
           !inner_calls && !sync_stop_calls);

    ctx.driver_status = DRIVER_MODULES_ENABLED;
    validate_rc = 0;
    start_rc = 0;
    inner_rc = 0;
    assert(!wlan_hdd_cfg80211_suspend_wlan(&phy, NULL));
    assert(validate_calls == 1 && stop_calls == 1 && start_calls == 1 &&
           inner_calls == 1 && sync_stop_calls == 1);

    validate_calls = stop_calls = start_calls = inner_calls = sync_stop_calls = 0;
    validate_rc = -EAGAIN;
    assert(wlan_hdd_cfg80211_suspend_wlan(&phy, NULL) == -EAGAIN);
    assert(validate_calls == 1 && !stop_calls && !start_calls);

    validate_calls = stop_calls = start_calls = inner_calls = sync_stop_calls = 0;
    validate_rc = 0;
    start_rc = -EBUSY;
    assert(wlan_hdd_cfg80211_suspend_wlan(&phy, NULL) == -EBUSY);
    assert(validate_calls == 1 && stop_calls == 1 && start_calls == 1 &&
           !inner_calls && !sync_stop_calls);

    validate_calls = stop_calls = start_calls = inner_calls = sync_stop_calls = 0;
    start_rc = 0;
    inner_rc = -EAGAIN;
    assert(wlan_hdd_cfg80211_suspend_wlan(&phy, NULL) == -EAGAIN);
    assert(validate_calls == 1 && stop_calls == 1 && start_calls == 1 &&
           inner_calls == 1 && sync_stop_calls == 1);
}
""")

    def test_kiwi_recovery_event_dedup(self):
        src = (WLAN / 'platform/cnss2/main.c').read_text()
        start = src.index('static bool cnss_kiwi_recovery_claim(')
        end = src.index('static void cnss_kiwi_recovery_failed(', start)
        helpers = src[start:end]
        self.assertIn('cnss_kiwi_recovery_claim(plat_priv)',
                      src[src.index('void cnss_schedule_recovery('):
                          src.index('EXPORT_SYMBOL(cnss_schedule_recovery)')])
        driver = src[src.index('static int cnss_driver_recovery_hdlr('):
                     src.index('int cnss_self_recovery(')]
        self.assertIn('cnss_kiwi_recovery_release(plat_priv);', driver)
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
struct cnss_plat_data {
    bool pwrseq_managed;
    bool kiwi_recovery_pending;
    int event_lock;
};
#define spin_lock_irqsave(lock, flags) ((void)(lock), (void)(flags))
#define spin_unlock_irqrestore(lock, flags) ((void)(lock), (void)(flags))
""" + helpers + r"""
int main(void)
{
    struct cnss_plat_data p = {0};

    assert(cnss_kiwi_recovery_claim(&p));
    assert(cnss_kiwi_recovery_claim(&p));
    assert(!p.kiwi_recovery_pending);
    cnss_kiwi_recovery_release(&p);

    p.pwrseq_managed = true;
    assert(cnss_kiwi_recovery_claim(&p));
    assert(p.kiwi_recovery_pending);
    assert(!cnss_kiwi_recovery_claim(&p));
    cnss_kiwi_recovery_release(&p);
    assert(!p.kiwi_recovery_pending);
    assert(cnss_kiwi_recovery_claim(&p));
}
""")

    def test_cfg80211_closed_resume(self):
        src = (WLAN / 'qcacld-3.0/core/hdd/src/wlan_hdd_power.c').read_text()
        start = src.index('int wlan_hdd_cfg80211_resume_wlan(')
        body = src[start:src.index('\n}', start) + 2]
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stddef.h>
struct device { int unused; };
struct wiphy { struct device dev; };
struct hdd_context { int driver_status; };
struct osif_psoc_sync { int unused; };
enum {
    DRIVER_MODULES_UNINITIALIZED,
    DRIVER_MODULES_ENABLED,
    DRIVER_MODULES_CLOSED,
};
static struct hdd_context ctx;
static struct wiphy phy;
static int start_rc, inner_rc, stop_calls, start_calls, inner_calls;
#define wiphy_priv(w) ((w) == &phy ? &ctx : NULL)
#define wiphy_dev(w) (&(w)->dev)
#define hdd_err_rl(...)
#define osif_psoc_sync_op_start(d, s) \
    (start_calls++, *(s) = (void *)1, start_rc)
#define _wlan_hdd_cfg80211_resume_wlan(w) (inner_calls++, inner_rc)
#define osif_psoc_sync_op_stop(s) (stop_calls++)
""" + body + r"""
int main(void)
{
    assert(wlan_hdd_cfg80211_resume_wlan(NULL) == -ENODEV);

    ctx.driver_status = DRIVER_MODULES_CLOSED;
    assert(!wlan_hdd_cfg80211_resume_wlan(&phy));
    assert(!start_calls && !inner_calls && !stop_calls);

    ctx.driver_status = DRIVER_MODULES_UNINITIALIZED;
    assert(!wlan_hdd_cfg80211_resume_wlan(&phy));
    assert(!start_calls && !inner_calls && !stop_calls);

    ctx.driver_status = DRIVER_MODULES_ENABLED;
    start_rc = inner_rc = 0;
    assert(!wlan_hdd_cfg80211_resume_wlan(&phy));
    assert(start_calls == 1 && inner_calls == 1 && stop_calls == 1);

    start_calls = inner_calls = stop_calls = 0;
    start_rc = -EBUSY;
    assert(wlan_hdd_cfg80211_resume_wlan(&phy) == -EBUSY);
    assert(start_calls == 1 && !inner_calls && !stop_calls);

    start_calls = inner_calls = stop_calls = 0;
    start_rc = 0;
    inner_rc = -EAGAIN;
    assert(wlan_hdd_cfg80211_resume_wlan(&phy) == -EAGAIN);
    assert(start_calls == 1 && inner_calls == 1 && stop_calls == 1);
}
""")

    def test_tsf_resume_state(self):
        src = (WLAN / 'qcacld-3.0/core/hdd/src/wlan_hdd_tsf.c').read_text()
        start = src.index('void hdd_restart_tsf_sync_post_wlan_resume(')
        body = src[start:src.index('\n}', start) + 2]
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
typedef int QDF_STATUS;
#define QDF_STATUS_SUCCESS 0
typedef struct { int state; } qdf_mc_timer_t;
struct hdd_tsf {
    qdf_mc_timer_t host_target_sync_timer;
    bool host_target_sync_force;
    bool enable_dynamic_tsf_sync;
};
struct hdd_adapter { struct hdd_tsf tsf; };
static int ready, errors, debugs;
#define QDF_TIMER_STATE_RUNNING 1
#define hdd_get_th_sync_status(a) ((void)(a), ready)
#define hdd_err(...) (errors++)
#define hdd_debug(...) (debugs++)
#define qdf_mc_timer_get_current_state(t) ((void)(t), 0)
#define qdf_mc_timer_stop_sync(t) ((void)(t), QDF_STATUS_SUCCESS)
#define qdf_mc_timer_start(t, delay) ((void)(t), (void)(delay), QDF_STATUS_SUCCESS)
""" + body + r"""
int main(void)
{
    struct hdd_adapter adapter = {0};
    ready = 0;
    adapter.tsf.enable_dynamic_tsf_sync = false;
    hdd_restart_tsf_sync_post_wlan_resume(&adapter);
    assert(!errors && debugs == 1 && !adapter.tsf.host_target_sync_force);

    errors = debugs = 0;
    adapter.tsf.enable_dynamic_tsf_sync = true;
    hdd_restart_tsf_sync_post_wlan_resume(&adapter);
    assert(errors == 1 && !debugs);

    errors = debugs = 0;
    ready = 1;
    hdd_restart_tsf_sync_post_wlan_resume(&adapter);
    assert(!errors && !debugs && !adapter.tsf.host_target_sync_force);
}
""")

    def test_action_range(self):
        base = WLAN / 'qcacld-3.0/components/action_oui'
        header = (base / 'dispatcher/inc/wlan_action_oui_public_struct.h').read_text()
        policy = (base / 'core/inc/wlan_action_oui_main.h').read_text()
        start = header.index('enum action_oui_id {')
        end = policy.index('wlan_action_oui_max_ext_num(')
        src = """
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define ACTION_OUI_MAX_EXT_TO_FW 10
#define ACTION_OUI_MAX_EXT_HOST_ONLY 100
""" + header[start:header.index('};', start)+2] + '\n' + policy[
            policy.index('static inline bool action_oui_to_firmware'):policy.index('}', end)+1] + """
int main(void)
{
    for (int i = 0; i < ACTION_OUI_MAXIMUM_ID; ++i) {
        assert(action_oui_to_firmware(i) == (i < LIMIT));
        assert(wlan_action_oui_max_ext_num(i) == (i < LIMIT ? 10 : 100));
    }
}
"""
        run_c(src, '-DCONFIG_XIAOMI_VERMEER', '-DLIMIT=11')
        run_c(src, '-DLIMIT=ACTION_OUI_HOST_ONLY')

    def test_timestamp_vote(self):
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        body = pci[pci.index('static int cnss_pci_update_timestamp('):
                   pci.index('static void cnss_pci_time_sync_work_hdlr(')]
        run_c("""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
typedef uint64_t u64;
typedef uint32_t u32;
struct device { int unused; };
struct cnss_plat_data { u64 pcie_time_sync_offset; };
struct cnss_pci_data {
    struct cnss_plat_data *plat_priv;
    struct { struct device dev; } *pci_dev;
    struct { int mhi_dev; } *mhi_ctrl;
};
static int fail, votes, l1, locked, writes;
#define __cnss_pci_prevent_l1(dev) ((void)(dev), fail == 1 ? -EIO : (l1++, 0))
#define __cnss_pci_allow_l1(dev) l1--
#define cnss_pci_force_wake_request_sync(dev,t) (assert(!locked && !(t)), fail == 2 ? -EIO : (votes++, 0))
#define mhi_device_put(dev) do { assert(!locked && votes == 1); votes--; } while (0)
#define spin_lock_irqsave(lock,f) do { (void)(f); locked++; } while (0)
#define spin_unlock_irqrestore(lock,f) locked--
#define cnss_pci_clear_time_sync_counter(p) assert(locked && votes)
#define cnss_pci_enable_time_sync_counter(p) assert(locked && votes)
#define cnss_get_host_timestamp(p) 42
#define cnss_pci_get_device_timestamp(p,t) (*(t) = fail == 4 ? 43 : 12, fail == 3 ? -EIO : 0)
#define cnss_pci_time_sync_reg_update(p,l,h) do { assert((l)==30 && !(h)); writes++; } while (0)
#define cnss_pr_dbg(...)
#define cnss_pr_err(...)
""" + body + """
int main(void)
{
    struct cnss_plat_data plat = {0};
    struct cnss_pci_data pci = { .plat_priv = &plat };
    typeof(*pci.pci_dev) dev = {0};
    pci.pci_dev = &dev;
    for (fail = 4; fail >= 0; fail--) {
        int ret = cnss_pci_update_timestamp(&pci);
        assert(ret == (fail == 4 ? -EINVAL : fail ? -EIO : 0));
        assert(!votes && !l1 && !locked && writes == !fail);
    }
}
""")

    def test_board_file_request(self):
        src = (WLAN / 'platform/cnss2/qmi.c').read_text()
        names = src[src.index('#define BDF_FILE_NAME_PREFIX'):src.index('#ifdef OPLUS_FEATURE_WIFI_BDF', src.index('#define BDF_FILE_NAME_PREFIX'))]
        body = src[src.index('static int cnss_get_bdf_file_name('):
                   src.index('int cnss_wlfw_bdf_dnld_send_sync(')]
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
typedef unsigned u32;
enum { CNSS_BDF_ELF, CNSS_BDF_BIN, CNSS_BDF_REGDB, CNSS_BDF_HDS };
struct cnss_plat_data {
    struct { unsigned board_id; } board_info;
    struct { unsigned chip_id; } chip_info;
};
#define MAX_FIRMWARE_NAME_LEN 64
#define cnss_pr_err(...)
#define cnss_bus_add_fw_prefix_name(p, out, name) strcpy(out, name)
#define strscpy(dst, src, n) (strlen(src) >= (n) ? -1 : (strcpy(dst, src), 0))
#define of_property_read_string(np, key, out) prop(key, out)
static int selected;
static int prop(const char *key, const char **out) {
    if (!selected) return -EINVAL;
    if (!strcmp(key, "bdf-names")) *out = "bd_n11.elf";
    else { assert(!strcmp(key, "xiaomi,regdb-name")); *out = "regdb_xiaomi.bin"; }
    return 0;
}
""" + names + body + r"""
int main(void) {
    struct cnss_plat_data p = { .board_info.board_id = 255 };
    char buf[64];
    for (selected = 0; selected <= 1; selected++) {
        assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_ELF, buf, sizeof(buf)));
        assert(!strcmp(buf, selected ? "bd_n11.elf" : "bdwlan.elf"));
        assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_REGDB, buf, sizeof(buf)));
        assert(!strcmp(buf, selected ? "regdb_xiaomi.bin" : "regdb.bin"));
    }
    p.board_info.board_id = 1;
    assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_ELF, buf, sizeof(buf)));
    assert(!strcmp(buf, "bdwlan.e01"));
}
""")

    def test_state_commands(self):
        hdd = WLAN / 'qcacld-3.0/core/hdd'
        hdr = (hdd / 'inc/wlan_hdd_main.h').read_text()
        src = (hdd / 'src/wlan_hdd_main.c').read_text()
        i = hdr.index('enum wlan_state_ctrl_str_id {')
        j = src.index('static int hdd_validate_wlan_string(')
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <string.h>
#define __user
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*a))
static size_t available;
#define copy_from_user(dst, src, len) ((len) > available ? 1 : (memcpy(dst, src, len), 0))
""" + hdr[i:hdr.index('};', i)+2] + '\n' + src[j:src.index('\n}', j)+2] + r"""
int main(void) {
    available = 2;
    assert(hdd_validate_wlan_string("ON", 2) == WLAN_ON_STR);
    assert(hdd_validate_wlan_string("OFF", 3) == -EFAULT);
    available = 15;
    assert(hdd_validate_wlan_string("OFF\n", 4) == WLAN_OFF_STR);
    assert(hdd_validate_wlan_string("WAIT_FOR_READY", 15) == WLAN_WAIT_FOR_READY_STR);
    assert(hdd_validate_wlan_string("ONLY", 4) == -EINVAL);
    assert(hdd_validate_wlan_string("", 0) == -EINVAL);
}
""")

    def test_nonblocking_on_during_idle_shutdown(self):
        src = (WLAN / 'qcacld-3.0/core/hdd/src/wlan_hdd_main.c').read_text()
        start = src.index('static void hdd_psoc_idle_timeout_callback(void *priv)\n{')
        worker = src[start:src.index('\n}', start)+2]
        start = src.index('static int hdd_try_stop_idle_shutdown(')
        cancel = src[start:src.index('\n}', start)+2]
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdatomic.h>
#include <stddef.h>
struct hdd_context {
    atomic_int idle_shutdown_busy;
    int is_wiphy_suspended;
    void *parent_dev;
};
static struct hdd_context ctx;
static int stops, shutdowns, resumes, rearmed, result;
static int atomic_cmpxchg(atomic_int *p, int old, int val) {
    atomic_compare_exchange_strong(p, &old, val);
    return old;
}
#define atomic_set_release(p, v) atomic_store_explicit(p, v, memory_order_release)
#define wlan_hdd_validate_context(c) 0
#define cds_get_context(id) (&ctx)
#define hdd_info(...)
#define hdd_debug(...)
#define pld_get_bus_type(dev) 0
#define PLD_BUS_TYPE_PCIE 1
#define cds_set_recovery_in_progress(v)
#define hdd_psoc_idle_timer_start(c) (++rearmed)
static void hdd_psoc_idle_timeout_callback(void *);
static void hdd_psoc_idle_timer_stop(struct hdd_context *c) {
    ++stops;
    /* The worker was dequeued just before synchronous cancellation. */
    hdd_psoc_idle_timeout_callback(c);
}
""" + cancel + r"""
static void qdf_rtpm_sync_resume(void) {
    ++resumes;
    assert(hdd_try_stop_idle_shutdown(&ctx) == -EAGAIN);
}
static int shutdown(void) {
    ++shutdowns;
    assert(hdd_try_stop_idle_shutdown(&ctx) == -EAGAIN);
    return result;
}
#define pld_idle_shutdown(dev, fn) shutdown()
""" + worker + r"""
int main(void) {
    assert(hdd_try_stop_idle_shutdown(NULL) == -EAGAIN);
    assert(!hdd_try_stop_idle_shutdown(&ctx));
    assert(stops == 1 && !resumes && !shutdowns);
    int results[] = {0, -EAGAIN, -EBUSY, -EIO};
    for (int i = 0; i < 4; ++i) {
        result = results[i];
        hdd_psoc_idle_timeout_callback(&ctx);
        assert(!hdd_try_stop_idle_shutdown(&ctx));
        assert(stops == i + 2 && resumes == i + 1 && shutdowns == i + 1);
        assert(!ctx.idle_shutdown_busy);
    }
    assert(rearmed == 1);
}
""")

    def test_cnss_pwrseq_ownership(self):
        src = (WLAN / 'platform/cnss2/main.c').read_text()
        start = src.index('static bool cnss_pwrseq_managed(')
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <string.h>
typedef unsigned int u32;
struct device_node { int mode; };
struct platform_device { struct { struct device_node *of_node; } dev; };
struct cnss_plat_data {
    struct platform_device *plat_dev;
    int device_id;
    bool is_fw_managed_pwr;
};
#define KIWI_DEVICE_ID 0x1107
static bool vermeer;
#define of_machine_is_compatible(s) (vermeer && !strcmp(s, "xiaomi,vermeer"))
static int of_property_read_u32(struct device_node *np, const char *key, u32 *mode) {
    assert(!strcmp(key, "power-ctrl-mode"));
    if (np->mode < 0) return -1;
    *mode = np->mode;
    return 0;
}
""" + src[start:src.index('\n}', start)+2] + r"""
int main(void) {
    struct device_node node = { .mode = 2 };
    struct platform_device dev = { .dev.of_node = &node };
    struct cnss_plat_data p = { .plat_dev = &dev, .device_id = KIWI_DEVICE_ID };
    assert(!cnss_pwrseq_managed(&p));
    vermeer = true;
    for (node.mode = -1; node.mode <= 3; node.mode++)
        assert(cnss_pwrseq_managed(&p) == (node.mode == 2));
    node.mode = 2;
    p.is_fw_managed_pwr = true;
    assert(!cnss_pwrseq_managed(&p));
    p.is_fw_managed_pwr = false;
    p.device_id++;
    assert(!cnss_pwrseq_managed(&p));
}
""")

    def test_cnss_boot_status(self):
        base = WLAN / 'platform/cnss2'
        hdr = (base / 'main.h').read_text()
        src = (base / 'main.c').read_text()
        enum = hdr[hdr.index('enum cnss_boot_step {'):hdr.index('void cnss_boot_result(')]
        body = src[src.index('static int boot_results['):
                   src.index('static const struct kernel_param_ops cnss_boot_status_ops')]
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
struct kernel_param;
#define PAGE_SIZE 4096
#define scnprintf snprintf
#define WRITE_ONCE(a,b) ((a) = (b))
#define READ_ONCE(a) (a)
""" + enum + body + r"""
int main(void) {
    char buf[PAGE_SIZE];
    cnss_boot_result(CNSS_BOOT_MSI, -ENOSPC);
    cnss_boot_result(CNSS_BOOT_PCI, -ENOSPC);
    cnss_boot_result(CNSS_BOOT_REGISTER, -EAGAIN);
    cnss_boot_status_get(buf, NULL);
    assert(!strcmp(buf, "pci=-28 msi=-28 register=-11\n"));
    for (int i = 0; i < CNSS_BOOT_COUNT; i++)
        cnss_boot_result(i, 0);
    int n = cnss_boot_status_get(buf, NULL);
    assert(n == strlen(buf) && n < PAGE_SIZE);
    assert(strstr(buf, "pci=0 msi=0 controller=0 register=0 mhi=0"));
    assert(strstr(buf, "bdf=0 m3=0 hdd=0\n"));
}
""")

    def test_mhi_irq_failure(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        start = src.index('static int cnss_pci_get_mhi_msi(')
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
typedef unsigned int u32;
struct pci_dev { int dev; };
struct controller { int *irq; int nr_irqs; };
struct cnss_pci_data { struct pci_dev *pci_dev; struct controller *mhi_ctrl; };
static int fail, released;
#define cnss_get_user_msi_assignment(dev,name,n,data,base) \
    (*(n) = 3, *(data) = 0, *(base) = 0, 0)
#define kcalloc(n,s,f) calloc(n,s)
#define kfree(p) (released++, free(p))
#define cnss_pr_dbg(...)
static int cnss_get_msi_irq(int *dev, int i) {
    return i == fail ? -ENXIO : i + 50;
}
""" + src[start:src.index('\n}', start)+2] + r"""
int main(void) {
    struct pci_dev pci = {0};
    struct controller ctrl = {0};
    struct cnss_pci_data p = {&pci, &ctrl};
    for (fail = 0; fail < 3; fail++) {
        assert(cnss_pci_get_mhi_msi(&p) == -ENXIO);
        assert(!ctrl.irq && !ctrl.nr_irqs && released == fail + 1);
    }
    assert(!cnss_pci_get_mhi_msi(&p));
    assert(ctrl.nr_irqs == 3 && ctrl.irq[0] == 50 && ctrl.irq[2] == 52);
    free(ctrl.irq);
}
""")

    def test_on_status(self):
        hdd = WLAN / 'qcacld-3.0/core/hdd'
        src = (hdd / 'src/wlan_hdd_main.c').read_text()
        hdr = (hdd / 'inc/wlan_hdd_main.h').read_text()
        i = hdr.index('enum wlan_state_ctrl_str_id {')
        j = src.index('static ssize_t wlan_hdd_state_ctrl_param_write(')
        busy_start = src.index('bool hdd_kiwi_runtime_pm_busy(')
        guard = src[busy_start:src.index('\n}', busy_start)+2]
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <sys/types.h>
#define __user
#define hdd_enter()
#define hdd_exit()
#define hdd_err(...)
#define hdd_info(...)
#define hdd_err_rl(...)
#define hdd_nofl_debug(...)
#define pr_info(...)
#define hdd_wlan_soft_driver_load() 0
#define hdd_get_wlan_driver_status() false
#define hdd_wlan_soft_driver_unload()
#define hdd_disable_wifi(c) 0
#define hdd_inform_wifi_off()
#define hdd_inform_wifi_on() (++accepted)
#define hdd_psoc_idle_timer_stop(c) (++stops)
#define wait_for_completion_timeout(c,t) (++waits)
#define WRITE_ONCE(dst, val) ((dst) = (val))
#define hdd_validate_wlan_string(buf, size) ((size) == 3 ? WLAN_OFF_STR : WLAN_ON_STR)
#define READ_ONCE(val) (val)
static bool hdd_keep_fw, hdd_wifi_requested, interface_open;
#define hdd_is_any_interface_open(c) interface_open
struct file { int f_flags; };
struct hdd_context { bool is_wlan_disabled; };
enum cds_driver_state { CDS_DRIVER_STATE_LOADED = 1, CDS_DRIVER_STATE_RECOVERING = 8 };
static enum cds_driver_state flags;
static const char *hdd_last_on;
static struct hdd_context *ctx;
static int accepted, waits, busy, stops;
#define cds_get_context(id) ctx
#define cds_get_driver_state() flags
#define cds_is_driver_loaded() (flags & CDS_DRIVER_STATE_LOADED)
#define cds_is_driver_recovering() (flags & CDS_DRIVER_STATE_RECOVERING)
#define hdd_try_stop_idle_shutdown(c) (!(c) || busy ? -EAGAIN : 0)
""" + hdr[i:hdr.index('};', i)+2] + '\n' + guard + '\n' + src[j:src.index('\n}', j)+2] + r"""
static void check(const char *reason, int result) {
    struct file f = {O_NONBLOCK};
    assert(wlan_hdd_state_ctrl_param_write(&f, "ON", 2, NULL) == result);
    assert(!strcmp(hdd_last_on, reason) && !waits && !stops);
}
int main(void) {
    struct hdd_context h = {0};
    check("not_loaded", -EAGAIN);
    flags = CDS_DRIVER_STATE_LOADED | CDS_DRIVER_STATE_RECOVERING;
    check("recovering", -EAGAIN);
    flags = CDS_DRIVER_STATE_LOADED;
    check("no_context", -EAGAIN);
    ctx = &h;
    busy = 1;
    check("idle_busy", -EAGAIN);
    assert(!accepted && !hdd_wifi_requested);
    busy = 0;
    hdd_keep_fw = true;
    assert(!hdd_kiwi_runtime_pm_busy(ctx));
    check("accepted", 2);
    assert(accepted == 1 && hdd_kiwi_runtime_pm_busy(ctx));
    hdd_keep_fw = false;
    assert(!hdd_kiwi_runtime_pm_busy(ctx));
    hdd_keep_fw = true;
    flags = 0;
    struct file f = {0};
    assert(wlan_hdd_state_ctrl_param_write(&f, "ON", 2, NULL) == 2);
    assert(accepted == 2 && waits == 1 && stops == 1);
    assert(hdd_kiwi_runtime_pm_busy(ctx));
    interface_open = true;
    assert(wlan_hdd_state_ctrl_param_write(&f, "OFF", 3, NULL) == 3);
    assert(!hdd_wifi_requested && hdd_kiwi_runtime_pm_busy(ctx));
    interface_open = false;
    assert(!hdd_kiwi_runtime_pm_busy(ctx));
}
""")

    def test_idle_shutdown_policy(self):
        src = (WLAN / 'qcacld-3.0/core/hdd/src/wlan_hdd_main.c').read_text()
        start = src.index('static bool hdd_keep_kiwi_firmware(')
        apply = src.index('WRITE_ONCE(hdd_keep_fw,')
        timer = src.index('void hdd_psoc_idle_timer_start(')
        code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef unsigned int u32;
struct device_node { int mode; } node;
bool vermeer, present, enabled, managed, hdd_keep_fw;
int refs;
#define of_machine_is_compatible(s) (vermeer && !strcmp(s, "xiaomi,vermeer"))
#define of_find_compatible_node(a,b,s) \
    (present && !strcmp(s,"qcom,cnss-kiwi") ? (++refs, &node) : NULL)
#define of_device_is_available(n) enabled
#define of_property_read_bool(n,s) (managed && !strcmp(s,"firmware-managed-resources"))
#define of_property_read_u32(n,s,m) \
    ((n)->mode < 0 || strcmp(s,"power-ctrl-mode") ? -1 : (*(m)=(n)->mode,0))
#define of_node_put(n) (--refs)
#define WRITE_ONCE(a,b) ((a)=(b))
#define READ_ONCE(a) (a)
""" + src[start:src.index('\n}', start)+2] + r"""
struct hdd_config { int shutdown_bootskip, iface_change_wait_time; };
struct hdd_context {
    struct hdd_config *config;
    int current_pcie_gen_speed, psoc_idle_timeout_work;
};
static int active_ms;
#define HDD_PCIE_GEN_SPEED_CHANGE_TIMEOUT_MS 100
#define hdd_info(...)
#define hdd_debug(...)
#define qdf_delayed_work_start(work,ms) (*(work) = (ms))
#define hdd_idle_timer_in_active(ms) (active_ms = (ms))
""" + src[timer:src.index('\n}', timer)+2] + r"""
int main(void) {
    for (int flags = 0; flags < 16; flags++)
    for (node.mode = -1; node.mode <= 3; node.mode++) {
        vermeer = flags & 1;
        present = flags & 2;
        enabled = flags & 4;
        managed = flags & 8;
        struct hdd_config cfg = {0, 200}, *config = &cfg;
""" + src[apply:src.index('\n\n', apply)] + r"""
        bool keep = EXPECT_BOARD && flags == 7 && node.mode == 2;
        assert(!refs && hdd_keep_fw == keep && cfg.shutdown_bootskip == keep);
        assert(cfg.iface_change_wait_time == (keep ? 0 : 200));
        for (int speed = 0; speed <= 1; speed++) {
            struct hdd_context ctx = {config, speed, 0};
            int expected = keep ? 0 : (speed ? 100 : 200);
            active_ms = 0;
            hdd_psoc_idle_timer_start(&ctx);
            assert(ctx.psoc_idle_timeout_work == expected && active_ms == expected);
        }
    }
}
"""
        run_c(code, '-DEXPECT_BOARD=0')
        run_c(code, '-DEXPECT_BOARD=1', '-DCONFIG_XIAOMI_VERMEER', '-DQCA_WIFI_KIWI_V2')

    def test_kiwi_recovery(self):
        base = WLAN / 'platform/cnss2'
        src = (base / 'main.c').read_text()
        hdr = (base / 'main.h').read_text()
        i = hdr.index('enum cnss_driver_state {')

        def function(signature):
            start = src.index(signature)
            return src[start:src.index('\n}', start)+2] + '\n'

        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#define BIT(b) (1UL << (b))
#define test_bit(b,p) (!!(*(p) & BIT(b)))
#define set_bit(b,p) (*(p) |= BIT(b))
#define clear_bit(b,p) (*(p) &= ~BIT(b))
#define READ_ONCE(a) (a)
#define cnss_pr_err(...)
#define cnss_pr_info(...)
#define cnss_pr_dbg(...)
#define __pm_relax(ws) (++relaxed)
#define complete_all(p) (++*(p))
#define cnss_timer_delete(t) (++cancelled)
#define cnss_bus_dev_shutdown(p) shutdown_bus()
#define cnss_bus_dev_ramdump(p) (++dumps)
#define cnss_bus_dev_powerup(p) (++starts, power_error)
#define msleep(ms) do { if (unloading) set_bit(CNSS_DRIVER_UNLOADING, &plat_priv->driver_state); } while (0)
int shutdowns, dumps, starts, shutdown_error, power_error, relaxed, cancelled, unloading;
static int shutdown_bus(void) { ++shutdowns; return shutdown_error; }
struct cnss_plat_data {
    unsigned long driver_state;
    int pwrseq_managed, recovery_enabled, kiwi_recovery_used, kiwi_restarting;
    int pm_suspend_in_progress, power_up_error, power_up_complete, recovery_complete;
};
enum cnss_recovery_reason { CNSS_REASON_RDDM, CNSS_REASON_FATAL_ERROR, CNSS_REASON_TIMEOUT,
                            CNSS_REASON_DEFAULT, CNSS_REASON_FW_ASSERTION_FAIL };
""" + hdr[i:hdr.index('};', i)+2] + '\n' +
              function('static void cnss_kiwi_recovery_failed(') +
              function('static void cnss_kiwi_abort_restart(') +
              function('static bool cnss_kiwi_can_restart(') +
              function('void cnss_recovery_handler(') + r"""
int main(void) {
    unsigned long ready = BIT(CNSS_DRIVER_REGISTER) | BIT(CNSS_DRIVER_REGISTERED) |
                          BIT(CNSS_DRIVER_PROBED) | BIT(CNSS_FW_READY);
    struct cnss_plat_data p = {ready, 1, 1};
    assert(cnss_kiwi_can_restart(&p, CNSS_REASON_RDDM));
    assert(cnss_kiwi_can_restart(&p, CNSS_REASON_FATAL_ERROR));
    assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_TIMEOUT));
    assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_DEFAULT));
    assert(cnss_kiwi_can_restart(&p, CNSS_REASON_FW_ASSERTION_FAIL));
    p.recovery_enabled = 0;
    assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_FW_ASSERTION_FAIL));
    p.recovery_enabled = 1;
    p.pwrseq_managed = 0;
    assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_FW_ASSERTION_FAIL));
    p.pwrseq_managed = 1;
    int blocked[] = {CNSS_DRIVER_PROBED, CNSS_FW_READY, CNSS_DRIVER_REGISTER,
        CNSS_DRIVER_REGISTERED, CNSS_DRIVER_LOADING, CNSS_DRIVER_UNLOADING,
        CNSS_DRIVER_IDLE_RESTART, CNSS_DRIVER_IDLE_SHUTDOWN, CNSS_IN_SUSPEND_RESUME,
        CNSS_IN_REBOOT, CNSS_IN_COLD_BOOT_CAL, CNSS_FW_BOOT_RECOVERY};
    for (unsigned i = 0; i < sizeof(blocked)/sizeof(*blocked); i++) {
        p.driver_state = ready ^ BIT(blocked[i]);
        assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_RDDM));
        assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_FW_ASSERTION_FAIL));
    }
    for (int i = 0; i < 4; i++) {
        p = (struct cnss_plat_data){(i & 1) ? BIT(CNSS_DRIVER_IDLE_RESTART) : 0, i >> 1};
        cnss_recovery_handler(&p);
        assert(p.power_up_complete == (i == 3));
        assert(p.power_up_error == (i == 3 ? -EIO : 0));
        assert(!test_bit(CNSS_DRIVER_RECOVERY, &p.driver_state) && !starts);
    }
    for (int i = 0; i < 4; i++) {
        p = (struct cnss_plat_data){ready, 1, 1, 1, 1};
        assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_RDDM));
        assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_FW_ASSERTION_FAIL));
        relaxed = starts = shutdowns = dumps = 0;
        shutdown_error = i == 0 ? -EBUSY : 0;
        unloading = i == 1;
        power_error = i == 2 ? -EIO : 0;
        cnss_recovery_handler(&p);
        assert(shutdowns == 1 && dumps == 1 && starts == (i >= 2));
        if (i == 3) {
            assert(p.kiwi_restarting && !p.recovery_complete && !relaxed);
            cnss_kiwi_abort_restart(&p, -ETIMEDOUT);
            assert(shutdowns == 2 && cancelled == 1);
        }
        assert(!test_bit(CNSS_DRIVER_RECOVERY, &p.driver_state));
        assert(!test_bit(CNSS_FW_BOOT_RECOVERY, &p.driver_state));
        assert(!p.kiwi_restarting && p.recovery_complete == 1 && relaxed == 1);
        assert(p.power_up_error == ((int[]){-EBUSY, -ESHUTDOWN, -EIO, -ETIMEDOUT})[i]);
    }
}
""")

    def test_rx_batch_wake_lock(self):
        src = (WLAN / 'qcacld-3.0/components/dp/core/src/wlan_dp_txrx.c').read_text()
        i = src.index('static bool dp_is_rx_wake_lock_needed(')
        helper = src[i:src.index('\n}', i) + 2]
        cb = src[src.index('QDF_STATUS dp_rx_packet_cbk('):]
        i = cb.index('while (next) {')
        locals_ = cb[i + len('while (next) {'):cb.index('nbuf = next;', i)]
        i = cb.index('if (!dp_is_current_high_throughput(dp_ctx)', i)
        hold = cb[i:cb.index('/* Remove SKB', i)]
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
struct wlan_dp_intf { int ipv4_addr; };
typedef struct { bool multicast, broadcast, local; } *qdf_nbuf_t;
#define qdf_unlikely(x) (x)
#define qdf_likely(x) (x)
#define qdf_nbuf_is_arp_local(b,addr) ((b)->local)
#define qdf_nbuf_pkt_type_is_mcast(b) ((b)->multicast)
#define qdf_nbuf_pkt_type_is_bcast(b) ((b)->broadcast)
#define dp_is_current_high_throughput(ctx) ((ctx)->high)
#define cds_host_diag_log_work(...) ((void)0)
#define qdf_wake_lock_timeout_acquire(lock,ms) do { assert((ms) == 50); holds++; } while (0)
""" + helper + r"""
int main(void)
{
    struct { struct { unsigned rx_wakelock_timeout; } dp_cfg; bool high; } ctx, *dp_ctx = &ctx;
    struct { struct { bool is_authenticated; } conn_info; } link, *dp_link = &link;
    struct wlan_dp_intf *dp_intf = 0;
    unsigned holds = 0;
    for (int i = 0; i < 9; i++) {
""" + locals_ + r"""
        assert(!track_arp && pkt_type == 0);
        track_arp = true;
        pkt_type = 7;
        bool is_ip_mcast = i == 1, is_arp_req = i == 4 || i == 5;
        qdf_nbuf_t nbuf = &(typeof(*nbuf)){i == 2, i >= 3 && i <= 5, i == 5};
        ctx.dp_cfg.rx_wakelock_timeout = i == 8 ? 0 : 50;
        ctx.high = i == 6;
        link.conn_info.is_authenticated = i != 7;
""" + hold + r"""
        assert(holds == (i < 5 ? 1 : 2));
    }
}
""")

    def test_pending_peer_unmap(self):
        src = (WLAN / 'qca-wifi-host-cmn/dp/wifi3.0/dp_peer.c').read_text()
        types = src[src.index('#define K618_EARLY_KEEP'):src.index('static uint32_t k618_early_seq')]
        drop = src[src.index('static bool dp_k618_map_drop('):src.index('/* the vdev (or, K618_ALL_VDEVS')]
        i = src.index('void\ndp_rx_peer_unmap_handler(')
        handler = src[i:src.index('vdev = peer->vdev;', i)]
        run_c(r"""
#include <stdint.h>
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#define QDF_MAC_ADDR_SIZE 6
#define qdf_mem_cmp memcmp
#define spin_lock_bh(p) assert(++locked == 1)
#define spin_unlock_bh(p) assert(--locked == 0)
#define dp_k618_addba_flush(s,id,apply) do { assert(!locked); flushed++; } while (0)
#define DP_STATS_INC(s,name,n) ((s)->name += (n))
#define dp_err(...) ((void)0)
#define __dp_peer_get_ref_by_id(s,id,mod) ((s)->live)
struct dp_soc {
    struct { int peer_unmap, invalid_peer_unmap; } t2h_msg_stats;
    int ast_offload_support, host_ast_db_enable;
    struct dp_peer *live;
};
static int locked, flushed, released;
""" + types + drop + handler + r"""
    (void)vdev;
    released++;
}
int main(void)
{
    struct dp_soc s = {0}, other = {0};
    uint8_t a[6] = {1}, b[6] = {2}, zero[6] = {0};
    struct k618_early_map *e = &k618_early_maps[1];
    e->soc = &s;
    e->peer_id = 7;
    e->vdev_id = 2;
    memcpy(e->mac, a, sizeof(a));
    dp_rx_peer_unmap_handler(&other, 7, 2, a, 0, 0);
    assert(other.t2h_msg_stats.invalid_peer_unmap == 1);
    dp_rx_peer_unmap_handler(&s, 7, 3, a, 0, 0);
    dp_rx_peer_unmap_handler(&s, 7, 2, b, 0, 0);
    dp_rx_peer_unmap_handler(&s, 7, 2, a, 1, 0);
    assert(e->soc == &s && flushed == 1);
    dp_rx_peer_unmap_handler(&s, 7, 2, a, 0, 0);
    assert(!e->soc && flushed == 2 && s.t2h_msg_stats.invalid_peer_unmap == 3);
    dp_rx_peer_unmap_handler(&s, 7, 2, a, 0, 0);
    assert(s.t2h_msg_stats.invalid_peer_unmap == 4);
    e->soc = &s;
    dp_rx_peer_unmap_handler(&s, 7, 2, zero, 0, 0);
    assert(!e->soc && s.t2h_msg_stats.invalid_peer_unmap == 4);
    e->soc = &s;
    s.live = (struct dp_peer *)&s;
    dp_rx_peer_unmap_handler(&s, 7, 2, a, 0, 0);
    assert(!locked && released == 1 && s.t2h_msg_stats.peer_unmap == 7);
}
""")

    def test_peer_delete_order(self):
        dp = WLAN / 'qca-wifi-host-cmn/dp/wifi3.0'
        hdr = (dp / 'dp_peer.h').read_text()
        types = (dp / 'dp_types.h').read_text()
        start = types.index('enum dp_peer_state {')
        i = hdr.index('static inline void dp_peer_mark_deleting(')
        j = hdr.index('\n}', hdr.index('\ndp_peer_update_state(', i))
        run_c(r"""
#include <assert.h>
#include <stdint.h>
#define qdf_spin_lock_bh(p) assert(++*(p) == 1)
#define qdf_spin_unlock_bh(p) assert(--*(p) == 0)
#define IS_MLO_DP_MLD_PEER(p) ((p)->mld)
#define DP_PEER_STATE_ASSERT(p,s,cond) assert(cond)
#define dp_info(...)
#define dp_alert(...) assert(0)
struct dp_soc;
struct dp_peer { int peer_state, peer_state_lock, sta_self_peer, mld; };
""" + types[start:types.index('};', start)+2] + '\n' + hdr[i:j+2] + r"""
int main(void) {
    for (int mapped = 0; mapped <= 1; mapped++) {
        struct dp_peer p = {mapped ? DP_PEER_STATE_ACTIVE : DP_PEER_STATE_INIT};
        dp_peer_mark_deleting(&p);
        assert(p.peer_state == DP_PEER_STATE_LOGICAL_DELETE);
        if (mapped) {
            dp_peer_update_state(0, &p, DP_PEER_STATE_ACTIVE);
            assert(p.peer_state == DP_PEER_STATE_LOGICAL_DELETE);
            dp_peer_update_state(0, &p, DP_PEER_STATE_INACTIVE);
            dp_peer_mark_deleting(&p);
            assert(p.peer_state == DP_PEER_STATE_INACTIVE);
        }
        dp_peer_update_state(0, &p, DP_PEER_STATE_FREED);
        assert(!p.peer_state_lock);
    }
    struct dp_peer self = {DP_PEER_STATE_INIT, 0, 1, 0};
    dp_peer_mark_deleting(&self);
    dp_peer_update_state(0, &self, DP_PEER_STATE_FREED);
    struct dp_peer mld = {DP_PEER_STATE_ACTIVE, 0, 0, 1};
    dp_peer_mark_deleting(&mld);
    dp_peer_update_state(0, &mld, DP_PEER_STATE_INACTIVE);
}
""")

    def test_rx_thread_napi_lifetime(self):
        src = (WLAN / 'qcacld-3.0/components/dp/core/src/wlan_dp_rx_thread.c').read_text()
        start = src.index('static QDF_STATUS dp_rx_tm_thread_napi_init(')
        end = src.index('\n}', src.index('static void dp_rx_tm_thread_napi_deinit(', start))
        run_c(r"""
#include <assert.h>
#include <stddef.h>
#define LINUX_VERSION_CODE 618
#define KERNEL_VERSION(a,b,c) ((a)*100+(b))
typedef int QDF_STATUS;
#define QDF_STATUS_SUCCESS 0
#define QDF_IS_STATUS_SUCCESS(s) (!(s))
#define qdf_net_if net_device
struct net_device { int dummy; } dev;
struct dp_rx_thread { struct net_device *netdev; int napi; };
int step, fail;
#define dp_rx_thread_get_dummy_netdev_ptr(t) ((t)->netdev)
int qdf_net_if_create_dummy_if(struct net_device **p) {
    if (fail) return 1;
    *p = &dev;
    return 0;
}
#define qdf_netif_napi_add(d,n,p,w) assert((d)==&dev && ++step==1)
#define qdf_napi_enable(n) assert(++step==2)
#define qdf_napi_disable(n) assert(++step==3)
#define qdf_netif_napi_del(n) assert(++step==4)
#define qdf_net_if_destroy_dummy_if(d) assert((d)==&dev && ++step==5)
""" + src[start:end+2] + r"""
int main(void) {
    struct dp_rx_thread t = {0};
    fail = 1;
    assert(dp_rx_tm_thread_napi_init(&t) == 1);
    dp_rx_tm_thread_napi_deinit(&t);
    assert(!step && !t.netdev);
    fail = 0;
    assert(!dp_rx_tm_thread_napi_init(&t) && t.netdev == &dev);
    dp_rx_tm_thread_napi_deinit(&t);
    dp_rx_tm_thread_napi_deinit(&t);
    assert(step == 5 && !t.netdev);
}
""")

    def test_qrtr_m3_callbacks(self):
        root = WLAN.parents[4]
        board = (root / 'drivers/platform/xiaomi/vermeer/pwrctrl.c').read_text()
        qrtr = (root / 'net/qrtr/mhi.c').read_text()
        i = board.index('bool vermeer_pcie_mhi_suspended(')
        j = qrtr.index('static int __maybe_unused qcom_mhi_qrtr_pm_suspend_late(')
        end = qrtr.index('\n}', qrtr.index('qcom_mhi_qrtr_pm_resume_early(', j))
        run_c(r"""
#include <stdbool.h>
#include <assert.h>
#include <string.h>
enum mhi_state { MHI_STATE_M0, MHI_STATE_M3 };
struct device { int pci; };
struct pci_dev { struct device dev; int vendor, device; };
struct mhi_controller { struct device *cntrl_dev; enum mhi_state dev_state; };
struct mhi_device { struct device dev; struct mhi_controller *mhi_cntrl; };
int vermeer, reads, stops, starts, queues;
#define __maybe_unused
#define container_of(p,t,m) ((t *)(p))
#define dev_is_pci(d) ((d)->pci)
#define to_pci_dev(d) ((struct pci_dev *)(d))
#define of_machine_is_compatible(s) (vermeer && !strcmp(s,"xiaomi,vermeer"))
#define READ_ONCE(x) (x)
#define mhi_get_mhi_state(c) (++reads, MHI_STATE_M0)
#define mhi_unprepare_from_transfer(d) (++stops)
#define mhi_prepare_for_transfer(d) (++starts, 0)
#define qcom_mhi_qrtr_queue_dl_buffers(d) (++queues, 0)
#define dev_err(...)
""" + board[i:board.index('\n}', i)+2] + '\n' + qrtr[j:end+2] + r"""
int main(void) {
    for (int flags = 0; flags < 32; flags++) {
        vermeer = flags & 1;
        struct pci_dev pci = {{flags & 2}, flags & 4 ? 0x17cb : 0, flags & 8 ? 0x1107 : 0};
        struct mhi_controller ctrl = {&pci.dev, flags & 16 ? MHI_STATE_M3 : MHI_STATE_M0};
        struct mhi_device mhi = {{0}, &ctrl};
        reads = stops = starts = queues = 0;
        assert(!qcom_mhi_qrtr_pm_suspend_late(&mhi.dev));
        assert(!qcom_mhi_qrtr_pm_resume_early(&mhi.dev));
        int expected = flags != 31;
        assert(reads == 2 * expected && stops == expected);
        assert(starts == expected && queues == expected);
    }
}
""")

    def test_wlan_power_cycle_helper(self):
        root = WLAN.parents[4]
        board = (root / 'drivers/platform/xiaomi/vermeer/pwrctrl.c').read_text()
        start = board.index('int vermeer_wlan_power_cycle(')
        body = board[start:board.index('\n}', start) + 2]
        self.assertIn('pci_pwrctrl_pwrseq_power_cycle(&pwrctrl->dev, 100)', body)
        self.assertIn('put_device(&pwrctrl->dev)', body)
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
struct device_node { int unused; };
struct device { struct device_node *of_node; };
struct pci_dev { struct device dev; int vendor, device; };
struct platform_device { struct device dev; };
static struct device_node node;
static struct platform_device platform_dev;
static int vermeer = 1, present = 1, put_calls, cycle_calls;
static int cycle_rc, cycle_delay, err_calls, info_calls;
#define of_machine_is_compatible(s) \
    (vermeer && !strcmp((s), "xiaomi,vermeer"))
#define of_find_device_by_node(n) \
    (assert((n) == &node), present ? &platform_dev : NULL)
#define pci_pwrctrl_pwrseq_power_cycle(d, delay) \
    (assert((d) == &platform_dev.dev), cycle_calls++, \
     cycle_delay = (delay), cycle_rc)
#define put_device(d) (assert((d) == &platform_dev.dev), put_calls++)
#define dev_err(...) (err_calls++)
#define dev_info(...) (info_calls++)
""" + body + r"""
static void reset_counters(void)
{
    put_calls = cycle_calls = err_calls = info_calls = 0;
    cycle_delay = 0;
    cycle_rc = 0;
}

int main(void)
{
    struct pci_dev pdev = { .dev = { &node }, .vendor = 0x17cb,
                            .device = 0x1107 };

    reset_counters();
    vermeer = 0;
    assert(vermeer_wlan_power_cycle(&pdev) == -ENODEV);
    assert(!cycle_calls && !put_calls);
    vermeer = 1;

    reset_counters();
    pdev.dev.of_node = NULL;
    assert(vermeer_wlan_power_cycle(&pdev) == -ENODEV);
    pdev.dev.of_node = &node;
    pdev.vendor = 0;
    assert(vermeer_wlan_power_cycle(&pdev) == -ENODEV);
    pdev.vendor = 0x17cb;
    pdev.device = 0;
    assert(vermeer_wlan_power_cycle(&pdev) == -ENODEV);
    pdev.device = 0x1107;
    assert(!cycle_calls && !put_calls);

    reset_counters();
    present = 0;
    assert(vermeer_wlan_power_cycle(&pdev) == -ENODEV);
    assert(!cycle_calls && !put_calls);
    present = 1;

    reset_counters();
    assert(!vermeer_wlan_power_cycle(&pdev));
    assert(cycle_calls == 1 && cycle_delay == 100 && put_calls == 1);
    assert(info_calls == 1 && !err_calls);

    reset_counters();
    cycle_rc = -EIO;
    assert(vermeer_wlan_power_cycle(&pdev) == -EIO);
    assert(cycle_calls == 1 && put_calls == 1);
    assert(err_calls == 1 && !info_calls);
}
""")

    def test_runtime_pm_pairing(self):
        src = (WLAN / 'qca-wifi-host-cmn/hif/src/hif_runtime_pm.c').read_text()
        i = src.index('void hif_rtpm_start(')
        end = src.index('\n}', src.index('void hif_rtpm_stop(', i))
        run_c(r"""
#include <stdint.h>
#include <assert.h>
struct hif_softc { struct { int runtime_pm_delay; } hif_config; };
struct pm { int enable_rpm, pm_state, cfg_delay, delay; } ctx, *gp_hif_rtpm_ctx = &ctx;
static int starts, stops, mode_id, single;
#define hif_get_conparam(s) mode_id
#define pld_is_one_msi(d) single
#define QDF_GLOBAL_FTM_MODE 1
#define QDF_GLOBAL_MONITOR_MODE 2
#define QDF_IS_EPPING_ENABLED(m) ((m) == 3)
#define hif_info_high(...)
#define hif_info(...)
#define HIF_RTPM_STATE_ON 1
#define HIF_RTPM_STATE_NONE 0
#define qdf_atomic_read(p) (*(p))
#define qdf_atomic_set(p,v) (*(p) = (v))
#define hif_rtpm_init(dev,delay) do { assert((delay) == 500); starts++; } while (0)
#define hif_rtpm_exit(dev) (++stops)
#define hif_rtpm_debugfs_create()
#define hif_rtpm_debugfs_remove()
#define hif_rtpm_sync_resume()
""" + src[i:end+2] + r"""
int main(void) {
    struct hif_softc scn = {{500}};
    for (int i = 0; i < 16; ++i) {
        mode_id = i >> 2;
        single = i & 2;
        ctx.enable_rpm = i & 1;
        starts = stops = 0;
        hif_rtpm_start(&scn);
        assert(starts == (i == 1));
        hif_rtpm_stop(&scn);
        hif_rtpm_stop(&scn);
        assert(starts == stops && !ctx.pm_state);
    }
}
""")
