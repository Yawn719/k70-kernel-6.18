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
#define hdd_validate_wlan_string(buf, size) WLAN_ON_STR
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
""" + hdr[i:hdr.index('};', i)+2] + '\n' + src[j:src.index('\n}', j)+2] + r"""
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
    assert(!accepted);
    busy = 0;
    check("accepted", 2);
    assert(accepted == 1);
    flags = 0;
    struct file f = {0};
    assert(wlan_hdd_state_ctrl_param_write(&f, "ON", 2, NULL) == 2);
    assert(accepted == 2 && waits == 1 && stops == 1);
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

    def test_idle_restart_failure(self):
        src = (WLAN / 'platform/cnss2/main.c').read_text()
        start = src.index('if (!plat_priv->recovery_enabled)', src.index('void cnss_recovery_handler('))
        run_c(r"""
#include <assert.h>
#include <errno.h>
struct platform {
    int recovery_enabled, pwrseq_managed, driver_state, power_up_error, power_up_complete;
};
#define cnss_pr_err(...)
#define cnss_bus_dev_shutdown(p) (++step)
#define cnss_bus_dev_ramdump(p) assert(++step == 2)
#define test_bit(b,p) (*(p) & 1)
#define clear_bit(b,p) (*(p) &= ~2)
#define complete_all(p) do { assert(step == 2 && plat_priv->power_up_error == -EIO); ++*(p); } while (0)
int step;
void fail(struct platform *plat_priv) {
""" + src[start:src.index('\n\t}', start)+3] + r"""
}
int main(void) {
    for (int i = 0; i < 4; ++i) {
        struct platform p = {0, i >> 1, 2 | (i & 1)};
        step = 0;
        fail(&p);
        assert(step == 2 && p.driver_state == (i & 1));
        assert(p.power_up_complete == (i == 3));
        assert(p.power_up_error == (i == 3 ? -EIO : 0));
    }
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
