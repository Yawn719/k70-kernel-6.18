# SPDX-License-Identifier: GPL-2.0-only
"""Run the Vermeer WLAN firmware policy and PM cleanup paths with host stubs."""
from pathlib import Path
import subprocess
import tempfile
import unittest

WLAN = Path(__file__).resolve().parents[1] / 'modules/network/wlan'


def run_c(source, *flags):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'test'
        subprocess.run(['cc', '-Wall', '-Werror', *flags, '-x', 'c', '-', '-o', exe],
                       input=source, text=True, check=True)
        subprocess.run([exe], check=True)


class Kiwi(unittest.TestCase):
    def test_power_failure_votes(self):
        tool = Path(__file__).with_name('decode_kiwi_votes.py')
        result = subprocess.run(['python3', str(tool)], check=True, text=True,
                                capture_output=True, input=(
            'KiwiPwrFail reason=0 votes=00100001,00000001,00000011,80000000 event=0x4015\n'
            'KiwiPwrFail reason=4 votes=00000000,00000000,00000000,00000000 event=0x4015\n'
            'KiwiPwrFail reason=1 votes=00000001 event=0x4015\n'))
        self.assertEqual(result.stdout.splitlines(), [
            '0 (protocol) votes=0=WLAN_MODULE_INF, 20=WAL_MODULE_DE, '
            '32=WLAN_MODULE_WAL_VDEV, 64=WLAN_MODULE_NAN20, '
            '68=WAL_MODULE_ENQ, 127=WLAN_MODULE_PHYLIB_DACCAL',
            '4 (MAC1 locked) votes=bitmap-zero'])

    def test_power_failure_event(self):
        src = (WLAN / 'qcacld-3.0/core/wma/src/wma_utils.c').read_text()
        start = src.rindex('#if defined(CONFIG_XIAOMI_VERMEER_DEBUG)', 0,
                           src.index('static bool vermeer_pwr_fail_log'))
        end = src.index('int wma_roam_scan_stats_event_handler', start)
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define QCA_WIFI_KIWI 1
#define VERMEER_KIWI_MODE1 1
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define READ_ONCE(x) (x)
#define wma_debug(...)
#define wma_err(...)
#define WMI_PDEV_CHIP_POWER_SAVE_FAILURE_DETECTED_EVENTID 0x4015
static char logbuf[128];
#define pr_info_ratelimited(...) snprintf(logbuf, sizeof(logbuf), __VA_ARGS__)
typedef void *tp_wma_handle;
#define wma_validate_handle(wma) (!(wma))
typedef struct {
    unsigned power_save_failure_reason_code, protocol_wake_lock_bitmap[4];
} wmi_chip_power_save_failure_detected_fixed_param;
typedef struct {
    wmi_chip_power_save_failure_detected_fixed_param *fixed_param;
} WMI_PDEV_CHIP_POWER_SAVE_FAILURE_DETECTED_EVENTID_param_tlvs;
struct chip_pwr_save_fail_detected_params {
    unsigned failure_reason_code, wake_lock_bitmap[4];
};
struct mac_context {
    void *hdd_handle;
    struct {
        void (*chip_power_save_fail_cb)(void *, struct chip_pwr_save_fail_detected_params *);
    } sme;
} context;
#define cds_get_context(id) (&context)
static int calls;
static void cb(void *handle, struct chip_pwr_save_fail_detected_params *p)
{
    assert(p->failure_reason_code == 3 && p->wake_lock_bitmap[3] == 0x80000000);
    calls++;
}
""" + src[start:end] + r"""
int main(void)
{
    WMI_PDEV_CHIP_POWER_SAVE_FAILURE_DETECTED_EVENTID_param_tlvs tlv = {0};
    wmi_chip_power_save_failure_detected_fixed_param e = {3, {1, 2, 4, 0x80000000}};
#define deliver() wma_chip_power_save_failure_detected_handler(&context, (uint8_t *)&tlv, sizeof(e))
    assert(deliver() == -EINVAL && !logbuf[0]);
    tlv.fixed_param = &e;
    assert(deliver() == -EINVAL);
    assert(!strcmp(logbuf, "KiwiPwrFail reason=3 votes=00000001,00000002,00000004,80000000 event=0x4015\n"));
    context.sme.chip_power_save_fail_cb = cb;
    logbuf[0] = 0;
    vermeer_pwr_fail_log = false;
    assert(!deliver() && !logbuf[0] && calls == 1);
}
""")

    def test_kiwi_ce3_trace_synchronous_completion(self):
        src = (WLAN / 'qca-wifi-host-cmn/htc/htc_send.c').read_text()
        begin = src.rindex('#if defined(CONFIG_XIAOMI_VERMEER_DEBUG)', 0,
                           src.index('trace_vermeer_wmi("ce3"'))
        end = src.index('#endif', src.index('trace_vermeer_wmi("return"', begin))
        run_c(r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define QCA_WIFI_KIWI 1
#define WMI_CONTROL_SVC 1
typedef uint32_t u32;
static struct packet { u32 vermeer_seq, vermeer_cmd; } packet, *pPacket;
static struct endpoint { int service_id, UL_PipeID; } ep, *pEndpoint = &ep;
static int stage, result;
static void trace_vermeer_wmi(const char *name, u32 seq, u32 id, int rc, uint64_t base)
{
    assert(seq == 42 && id == 0x13011 && base == 0);
    assert(!strcmp(name, stage ? "return" : "ce3"));
    assert(rc == (stage ? result : 0));
    stage++;
}
static int complete(void)
{
    memset(pPacket, 0, sizeof(*pPacket));
    pPacket = NULL;
    return result;
}
#define hif_send_head(...) complete()
int main(void)
{
    u32 wmi_seq, wmi_cmd = 0;
    int status;
    for (int i = 0; i < 5; i++) {
        stage = 0;
        result = i;
        ep.service_id = i == 2 ? 0 : WMI_CONTROL_SVC;
        ep.UL_PipeID = i == 3 ? 2 : 3;
        pPacket = &packet;
        pPacket->vermeer_seq = i == 4 ? 0 : 42;
        pPacket->vermeer_cmd = 0x13011;
""" + src[begin:end+6] + r"""
        assert(status == i && stage == (i < 2 ? 2 : 0));
    }
}
""")

    def test_kiwi_diag_clock_header(self):
        src = (WLAN / 'qca-wifi-host-cmn/wmi/src/wmi_unified.c').read_text()
        start = src.index('static bool vermeer_diag_base(')
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint64_t u64;
#define LOAD(bits) static uint##bits##_t get_unaligned_le##bits(const u8 *p) { \
    uint##bits##_t v; memcpy(&v, p, sizeof(v)); return le##bits##toh(v); }
#include <endian.h>
LOAD(16)
LOAD(32)
LOAD(64)
""" + src[start:src.index('\n}', start)+2] + r"""
int main(void)
{
    u8 storage[53] = {0}, *b = storage + 1;
    u64 base = 0;
    b[4] = 44;
    b[6] = 0x11;
    b[16] = b[28] = 4;
    b[20] = 0x68;
    b[21] = 0x85;
    b[22] = 1;
    b[23] = 0x10;
    b[30] = 2;
    b[40] = 8;
    b[42] = 1;
    b[44] = 0x78;
    b[51] = 0x12;
    for (size_t n = 0; n < 52; n++)
        assert(!vermeer_diag_base(b, n, &base));
    assert(vermeer_diag_base(b, 52, &base));
    assert(base == 0x1200000000000078ULL);
    for (int i = 4; i < 44; i++) {
        if (i >= 32 && i < 36)
            continue;
        b[i] ^= 1;
        assert(!vermeer_diag_base(b, 52, &base));
        b[i] ^= 1;
    }
}
""")

    def test_caldb_rddm_reuse_requires_dt(self):
        src = (WLAN / 'platform/cnss2/main.c').read_text()
        def body(signature):
            start = src.index(signature)
            return src[start:src.index('\n}', start)+2]

        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
typedef uint32_t u32;
typedef uint8_t u8;
struct platform_device { struct { int of_node; } dev; };
struct cnss_plat_data {
    struct platform_device *plat_dev;
    struct { int quirks; } ctrl_params;
    int recovery_enabled;
    u32 cal_file_size;
};
static int advertised, accesses;
#define min(a,b) ((a) < (b) ? (a) : (b))
#define test_bit(b,p) (*(p))
#define of_property_read_bool(n,k) (assert(!strcmp(k,"caldb-rddm-reuse-supported")), (n))
#define cnss_set_feature_list(p,f) (advertised = 1)
#define cnss_clear_feature_list(p,f) (advertised = 0)
#define cnss_is_caldb_present(p) false
#define cnss_bus_collect_rddm_seg_info(p,n,l) (accesses++, (u8 **)0)
#define cnss_cal_db_mem_update(op,dir,size,p,n,l) (assert(0), -EIO)
#define cnss_pr_dbg(...)
#define vfree(p) ((void)0)
""" + '\n'.join(body(sig) for sig in (
            'static bool cnss_caldb_reuse_enabled(',
            'void cnss_get_caldb_rddm_reuse_info(',
            'int cnss_caldb_rddm_reuse(')) + r"""
int main(void) {
    struct platform_device dev = {};
    struct cnss_plat_data p = {.plat_dev = &dev, .recovery_enabled = 1};
    for (int i = 0; i < 8; i++) {
        dev.dev.of_node = i & 1;
        p.ctrl_params.quirks = i & 2;
        int enabled = (i & 3) == 1;
        accesses = 0;
        cnss_get_caldb_rddm_reuse_info(&p);
        assert(advertised == enabled);
        assert(cnss_caldb_rddm_reuse(&p, i & 4) == (enabled ? -EINVAL : 0));
        assert(accesses == enabled);
    }
}
""")

    def test_action_range(self):
        base = WLAN / 'qcacld-3.0/components/action_oui'
        header = (base / 'dispatcher/inc/wlan_action_oui_public_struct.h').read_text()
        policy = (base / 'core/src/wlan_action_oui_main.c').read_text()
        start = header.index('enum action_oui_id {')
        dynamic = policy.index('bool wlan_action_oui_is_dynamic(')
        end = policy.index('uint32_t\nwlan_action_oui_max_ext_num(')
        src = """
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define ACTION_OUI_MAX_EXT_TO_FW 10
#define ACTION_OUI_MAX_EXT_HOST_ONLY 100
""" + header[start:header.index('};', start)+2] + '\n' + policy[
            dynamic:policy.index('\n}', dynamic)+2] + """
#define TOTAL_NO_OUI_EXT 23
#define TOTAL_NO_BFORMER_OUI_EXT 24
#define ACTION_OUI_MAX_HOST_FW_EXT 30
""" + policy[end:policy.index('\n}', end)+2] + """
int main(void)
{
    for (int i = 0; i < ACTION_OUI_MAXIMUM_ID; ++i) {
        int expected = i < LIMIT ? 10 : 100;
        if (i == ACTION_OUI_ALLOW_NSS_GREATER_THAN_2 ||
            i == ACTION_OUI_DISALLOW_NSS_GREATER_THAN_2)
            expected = 23;
        if (i == ACTION_OUI_ALLOW_UL_TX_BEAMFORMER)
            expected = 24;
        assert(wlan_action_oui_max_ext_num(i) == expected);
    }
}
"""
        run_c(src, '-DLIMIT=ACTION_OUI_HOST_ONLY')

    def test_timestamp_vote(self):
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        body = pci[pci.index('static int cnss_pci_write_timestamp('):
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
#define IS_ENABLED(x) 0
#define mutex_lock(l) ((void)0)
#define mutex_unlock(l) ((void)0)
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

    def test_legacy_iova(self):
        src = (WLAN / 'platform/cnss2/pci_iova.c').read_text()
        i = src.index('static int cnss_pci_legacy_iova(')
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
#define U32_MAX UINT32_MAX
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*a))
struct cnss_pci_data { u32 smmu_iova_start, smmu_iova_len; };
struct device_node { u32 pool[2]; };
static int of_property_read_u32_array(struct device_node *np, const char *name,
                                      u32 *out, int n)
{
    assert(!strcmp(name, "qcom,iommu-dma-addr-pool") && n == 2);
    if (!np) return -ENOENT;
    memcpy(out, np->pool, sizeof(np->pool));
    return 0;
}
""" + src[i:src.index('\n}', i)+2] + r"""
int main(void)
{
    struct cnss_pci_data p = {0};
    struct device_node np = {{0xa0000000, 0x10000000}};
    assert(!cnss_pci_legacy_iova(&p, &np));
    assert(cnss_pci_legacy_iova(&p, NULL) == -ENOENT);
    np.pool[1] = 0;
    assert(cnss_pci_legacy_iova(&p, &np) == -EINVAL);
    np.pool[1] = 0x60000001;
    assert(cnss_pci_legacy_iova(&p, &np) == -EINVAL);
    assert(p.smmu_iova_start == 0xa0000000 && p.smmu_iova_len == 0x10000000);
}
""")

    def test_board_file_request(self):
        src = (WLAN / 'platform/cnss2/qmi.c').read_text()
        names = src[src.index('#define BDF_FILE_NAME_PREFIX'):src.index('#define QDSS_TRACE_CONFIG_FILE', src.index('#define BDF_FILE_NAME_PREFIX'))]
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
    unsigned device_id;
    char bdfname_dt[64];
#define cnss_pr_dbg(...)
    struct { unsigned board_id; } board_info;
    struct { unsigned chip_id; } chip_info;
};
#define KIWI_DEVICE_ID 0x1107
static char bdf_name[35], regdb_name[35];
#define MAX_FIRMWARE_NAME_LEN 64
#define cnss_pr_err(...)
#define cnss_bus_add_fw_prefix_name(p, out, name) strcpy(out, name)
""" + names + body + r"""
int main(void) {
    struct cnss_plat_data p = { .board_info.board_id = 255 };
    char buf[64];
    strcpy(bdf_name, "bd_n11.elf");
    strcpy(regdb_name, "regdb_xiaomi.bin");
    for (int selected = 0; selected <= 1; selected++) {
        p.device_id = selected ? KIWI_DEVICE_ID : 0;
        assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_ELF, buf, sizeof(buf)));
        assert(!strcmp(buf, selected ? "bd_n11.elf" : "bdwlan.elf"));
        assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_REGDB, buf, sizeof(buf)));
        assert(!strcmp(buf, selected ? "regdb_xiaomi.bin" : "regdb.bin"));
    }
    p.device_id = 0;
    p.board_info.board_id = 1;
    assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_ELF, buf, sizeof(buf)));
    assert(!strcmp(buf, "bdwlan.e01"));
    strcpy(bdf_name, "test.elf");
    strcpy(regdb_name, "region.bin");
    assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_ELF, buf, sizeof(buf)));
    assert(!strcmp(buf, "bdwlan.e01"));
    p.device_id = KIWI_DEVICE_ID;
    assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_ELF, buf, sizeof(buf)));
    assert(!strcmp(buf, "test.elf"));
    assert(!cnss_get_bdf_file_name(&p, CNSS_BDF_REGDB, buf, sizeof(buf)));
    assert(!strcmp(buf, "region.bin"));
    strcpy(bdf_name, "../test");
    assert(cnss_get_bdf_file_name(&p, CNSS_BDF_ELF, buf, sizeof(buf)) == -EINVAL);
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
    enum { CNSS_POWER_CTRL_HOST, CNSS_POWER_CTRL_SCMI, CNSS_POWER_CTRL_ALWAYS_ON } pwr_ctrl_mode;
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
    struct cnss_plat_data p = { .plat_dev = &dev, .device_id = KIWI_DEVICE_ID, .pwr_ctrl_mode = CNSS_POWER_CTRL_ALWAYS_ON };
    assert(!cnss_pwrseq_managed(&p));
    vermeer = true;
    for (node.mode = -1; node.mode <= 3; node.mode++)
        assert(cnss_pwrseq_managed(&p) == (node.mode == 2));
    node.mode = 2;
    p.pwr_ctrl_mode = CNSS_POWER_CTRL_SCMI;
    assert(!cnss_pwrseq_managed(&p));
    p.pwr_ctrl_mode = CNSS_POWER_CTRL_ALWAYS_ON;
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
#define WRITE_ONCE(a,v) ((a) = (v))
#define READ_ONCE(a) (a)
#define cnss_pr_err(...)
#define cnss_pr_dbg(...)
#define __pm_relax(ws) (++relaxed)
#define complete_all(p) (++*(p))
#define cnss_timer_delete(t) (++cancelled)
#define cnss_bus_dev_shutdown(p) shutdown_bus()
static int dump_error;
static int get_dump(void);
#define cnss_bus_dev_ramdump(p) get_dump()
#define cnss_bus_dev_powerup(p) (++starts, power_error)
#define msleep(ms) do { if (unloading) set_bit(CNSS_DRIVER_UNLOADING, &plat_priv->driver_state); } while (0)
int shutdowns, dumps, starts, shutdown_error, power_error, relaxed, cancelled, unloading;
static int get_dump(void) { ++dumps; return dump_error; }
static int shutdown_bus(void) { ++shutdowns; return shutdown_error; }
struct cnss_plat_data {
    unsigned long driver_state;
    int pwrseq_managed, recovery_enabled, kiwi_recovery_used, kiwi_restarting;
    int pm_suspend_in_progress, power_up_error, power_up_complete, recovery_complete;
};
enum cnss_recovery_reason { CNSS_REASON_RDDM, CNSS_REASON_FATAL_ERROR, CNSS_REASON_LINK_DOWN, CNSS_REASON_TIMEOUT };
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
    assert(cnss_kiwi_can_restart(&p, CNSS_REASON_LINK_DOWN));
    assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_TIMEOUT));
    int blocked[] = {CNSS_DRIVER_PROBED, CNSS_FW_READY, CNSS_DRIVER_REGISTER,
        CNSS_DRIVER_REGISTERED, CNSS_DRIVER_LOADING, CNSS_DRIVER_UNLOADING,
        CNSS_DRIVER_IDLE_RESTART, CNSS_DRIVER_IDLE_SHUTDOWN, CNSS_IN_SUSPEND_RESUME,
        CNSS_IN_REBOOT, CNSS_IN_COLD_BOOT_CAL, CNSS_FW_BOOT_RECOVERY};
    for (unsigned i = 0; i < sizeof(blocked)/sizeof(*blocked); i++) {
        p.driver_state = ready ^ BIT(blocked[i]);
        assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_RDDM));
        assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_LINK_DOWN));
    }
    for (int i = 0; i < 4; i++) {
        p = (struct cnss_plat_data){(i & 1) ? BIT(CNSS_DRIVER_IDLE_RESTART) : 0, i >> 1};
        cnss_recovery_handler(&p);
        assert(p.power_up_complete == (i == 3));
        assert(p.power_up_error == (i == 3 ? -EIO : 0));
        assert(!test_bit(CNSS_DRIVER_RECOVERY, &p.driver_state) && !starts);
    }
    p = (struct cnss_plat_data){ready, 1, 1, 1, 1};
    dump_error = -ENOLINK;
    cnss_recovery_handler(&p);
    assert(!starts && p.power_up_error == -ENOLINK && !p.kiwi_restarting);
    dump_error = 0;
    for (int i = 0; i < 4; i++) {
        p = (struct cnss_plat_data){ready, 1, 1, 1, 1};
        assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_RDDM));
        assert(!cnss_kiwi_can_restart(&p, CNSS_REASON_LINK_DOWN));
        relaxed = starts = shutdowns = dumps = 0;
        shutdown_error = i == 0 ? -EBUSY : 0;
        unloading = i == 1;
        power_error = i == 2 ? -EIO : 0;
        cnss_recovery_handler(&p);
        assert(shutdowns == 1 && dumps == (i != 0) && starts == (i >= 2));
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
#define dp_rx_thread_set_dummy_netdev_ptr(t,n) ((t)->netdev = (n))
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

    def test_rc0_system_wow_m0(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        start = src.index('static int cnss_pci_suspend(')
        end = src.index('static int cnss_pci_suspend_late(', start)
        for debug in (False, True):
            run_c(('#define CONFIG_XIAOMI_VERMEER_DEBUG 1\n' if debug else '') + r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
typedef unsigned u32;
struct device { int state_saved; struct { int wakeirq; } power; };
#define pci_dev device
struct mhi_controller { unsigned nr_irqs; void (*status_cb)(struct mhi_controller *, int); };
struct cnss_plat_data { int pwr_ctrl_mode, driver_state, rc_pm_control; };
struct cnss_pci_data {
    struct cnss_plat_data *plat_priv;
    struct mhi_controller *mhi_ctrl;
    int vermeer_rc0, vermeer_mhi_stopping, vermeer_isolated_sleep;
    int vermeer_sync_pending, mhi_state, drv_supported, drv_connected_last;
    unsigned fast_id;
    bool fast_enter, l1_active, l1_fault;
    struct { int controller, failed; } fast_saved;
    int disable_pc, vermeer_skip_m3, pci_link_down_ind, pci_link_state;
};
static struct cnss_pci_data priv;
static int suspended, resumed, fail, restart, bus, locked;
#define to_pci_dev(d) (d)
#define cnss_get_pci_priv(d) ((void)(d), &priv)
#define cnss_is_device_powered_on(p) true
#define CNSS_POWER_CTRL_SCMI 1
#define PCI_LINK_UP 1
#define CNSS_MHI_INIT 0
#define READ_ONCE(v) (v)
#define mutex_lock(l) assert(!locked++)
#define mutex_unlock(l) assert(locked-- == 1)
#define cnss_rc0_isolated_idle(p) false
#define synchronize_irq(i) ((void)0)
#define cnss_rc0_inaccessible(p) false
#define cnss_rc0_ready(p) true
#define cnss_pci_get_auto_suspended(p) false
#define test_bit(b,p) false
#define set_bit(b,p) (*(p) = 1)
#define clear_bit(b,p) (*(p) = 0)
#define cnss_should_suspend_pwroff(d) true
#define cnss_suspend_pci_link(p) (assert(0), -1)
#define cnss_power_off_device(p) assert(0)
#define cnss_pr_err(...)
#define cnss_pr_dbg(...)
#define cnss_pr_info(...)
#define cnss_pci_get_drv_connected(p) true
#define cancel_delayed_work_sync(w) true
#define cnss_pci_suspend_driver(p) (suspended++, fail)
static int cnss_pci_resume_driver(struct cnss_pci_data *p) { resumed++; return 0; }
#define vermeer_pm_mark(x) ((void)0)
#define cnss_pci_suspend_bus(p) (assert(locked), bus++, 0)
#define cnss_pci_resume_bus(p) (assert(locked), bus--, 0)
#define pci_save_state(d) (assert(0), -1)
#define cnss_pci_set_monitor_wake_intr(p,v) ((void)0)
#define cnss_rc0_restart_sync(p) (restart++)
#define cnss_rc0_clear_m3(p) ((void)0)
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
static bool vermeer_wow_m3, vermeer_wow_fast, vermeer_wow_delay, ack;
static bool vermeer_l1ss, intact = true;
#define cnss_l1_log(p,s) ((void)0)
#define cnss_l1_change(p,on) ((p)->l1_active=(on),0)
#define cnss_l1_intact(p,on) intact
#define WRITE_ONCE(x,v) ((x)=(v))
static int done, active;
#define pm_suspend_target_state 1
#define PM_SUSPEND_TO_IDLE 1
#define device_may_wakeup(d) true
static int prepare_error;
#define vermeer_drv_prepare(id) (prepare_error ? prepare_error : (*(id)=42,0))
#define cnss_kiwi_refs(priv, stage) ((void)0)
#define vermeer_drv_validate(id,a) (ack ? 0 : -EAGAIN)
#define cnss_fast_finish(p,r) do { if ((p)->fast_id) done++; (p)->fast_id=0; } while (0)
#define msleep(x) assert(0)
#define MHI_CB_EE_RDDM 4
#define CNSS_MHI_SUSPEND 42
#undef test_bit
#define test_bit(b,p) (active && sizeof(#b)==sizeof("CNSS_MHI_SUSPEND") && !__builtin_strcmp(#b,"CNSS_MHI_SUSPEND"))
#undef cnss_pci_suspend_bus
#define cnss_pci_suspend_bus(p) (assert(locked), active=(p)->fast_enter, (p)->fast_saved.controller=active, bus++, 0)
#undef cnss_pci_resume_bus
#define cnss_pci_resume_bus(p) (assert(locked), active=0, (p)->fast_saved.controller=0, bus--, 0)
#endif
""" + src[start:end] + r"""
int main(void) {
    struct device d = {};
    struct cnss_plat_data plat = {};
    priv.plat_priv = &plat;
    priv.mhi_state = 1;
    priv.vermeer_rc0 = 1;
    fail = -EBUSY;
    assert(cnss_pci_suspend(&d) == -EBUSY && !priv.disable_pc);
    assert(!bus && !plat.driver_state && restart == 1);
    fail = 0;
    assert(!cnss_pci_suspend(&d) && priv.vermeer_skip_m3 && !priv.disable_pc && !bus);
    assert(plat.driver_state && priv.vermeer_sync_pending && suspended == 2);
    assert(!cnss_pci_resume(&d) && !priv.disable_pc && !priv.vermeer_skip_m3 && !bus);
    assert(!plat.driver_state && resumed == 1 && restart == 2 && !locked);
    priv.disable_pc = 1;
    assert(!cnss_pci_suspend(&d) && priv.vermeer_skip_m3 && !bus);
    assert(!cnss_pci_resume(&d) && priv.disable_pc && !priv.vermeer_skip_m3 && !bus);
    priv.disable_pc = 0;
    priv.vermeer_rc0 = 0;
    bus = 0;
    assert(!cnss_pci_suspend(&d) && !priv.disable_pc && bus == 1);
    assert(!cnss_pci_resume(&d) && !bus && resumed == 3 && !locked);
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
    priv.vermeer_rc0 = 1;
    d.power.wakeirq = 1;
    vermeer_wow_m3 = vermeer_wow_fast = true;
    assert(cnss_pci_suspend(&d) == -EBUSY && !bus && !priv.fast_id);
    vermeer_wow_m3 = false;
    priv.l1_active = true;
    assert(cnss_pci_suspend(&d) == -EAGAIN && !bus && done==1 && resumed==4);
    ack = true;
    assert(!cnss_pci_suspend(&d) && active && bus==1 && !priv.fast_enter);
    vermeer_wow_fast = false;
    priv.disable_pc = 1;
    assert(!cnss_pci_resume(&d) && !bus && !active && done==2 && resumed==5);
    assert(!priv.fast_id && !plat.driver_state && !locked);
    priv.l1_active = vermeer_l1ss = true;
    intact = false;
    assert(cnss_pci_suspend(&d) == -EAGAIN && !bus && !locked);
    assert(!priv.l1_active && !vermeer_l1ss && !plat.driver_state);
    vermeer_wow_fast = true;
    intact = true;
    for (int i = 0; i < 4; i++) {
        priv.disable_pc = i == 0;
        priv.l1_active = i != 1;
        d.power.wakeirq = i != 2;
        prepare_error = i == 3 ? -EOPNOTSUPP : 0;
        assert(!cnss_pci_suspend(&d) && priv.vermeer_skip_m3 && !priv.fast_id && !bus);
        assert(!cnss_pci_resume(&d) && !bus && !locked);
    }
    prepare_error = -EAGAIN;
    assert(cnss_pci_suspend(&d) == -EAGAIN && !priv.fast_id && !bus);
    priv.l1_active = false;
    priv.l1_fault = true;
    assert(cnss_pci_suspend(&d) == -EUCLEAN && !bus && !locked);
#endif
}
""")

    def test_rc0_mhi_lock_order(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        def ordered(start, *steps):
            i = src.index(start)
            end = src.index('\n}', i)
            for step in steps:
                i = src.index(step, i, end) + len(step)

        ordered('int cnss_pci_resume_bus(',
                'lockdep_assert_held(&pci_priv->bus_lock)',
                'mutex_lock(&ctrl->pm_mutex)', 'vermeer_pcie_mhi_begin(',
                'cnss_rc0_mhi_window(pci_priv, true)',
                'cnss_pci_set_mhi_state(pci_priv, CNSS_MHI_RESUME)',
                'cnss_rc0_mhi_window(pci_priv, false)',
                'vermeer_pcie_mhi_end(', 'mutex_unlock(&ctrl->pm_mutex)')
        ordered('cnss_pci_power_off_mhi(struct',
                'mutex_lock(&pci_priv->bus_lock)', 'CNSS_MHI_POWERING_OFF',
                'test_bit(CNSS_MHI_SUSPEND', 'mhi_force_power_off = true',
                'mutex_unlock(&pci_priv->bus_lock)',
                'cnss_pci_set_mhi_state(pci_priv, CNSS_MHI_POWER_OFF)')
        io = src.index('static int cnss_mhi_reg_io(')
        callbacks = src[io:src.index('static int cnss_get_soc_info_pre_mhi(', io)]
        self.assertNotIn('mutex_lock(', callbacks)
        self.assertEqual(callbacks.count('cnss_mhi_reg_io(pci_priv, mhi_ctrl,'), 2)

    def test_vermeer_dp_and_dma_order(self):
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        hif = (WLAN / 'qca-wifi-host-cmn/hif/src/pcie/if_pci.c').read_text()

        def check(src, start, *steps):
            pos = src.index(start)
            end = src.index('\n}', pos)
            for step in steps:
                pos = src.index(step, pos, end) + len(step)

        check(hif, 'static void hif_vermeer_dp_irqs(', 'pld_is_one_msi(',
              'pld_get_enable_intx(', 'grp->irq_requested', 'irq == scn->wake_irq',
              'disable_irq(irq)', 'enable_irq(irq)')
        check(hif, 'int hif_pci_bus_suspend(', 'hif_apps_irqs_disable(',
              'hif_vermeer_dp_irqs(scn, true)', 'hif_try_complete_tasks(',
              'hif_vermeer_dp_irqs(scn, false)', 'hif_apps_irqs_enable(')
        check(hif, 'int hif_pci_bus_resume_noirq(', 'vermeer_dp_irqs_masked',
              'return 0;', 'qdf_atomic_set(&scn->link_suspended, 0)')
        check(hif, 'int hif_pci_bus_resume(', '__hif_check_link_status(',
              'qdf_atomic_set(&scn->link_suspended, 0)',
              'hif_vermeer_dp_irqs(scn, false)', 'hif_apps_irqs_enable(')
        check(hif, 'void hif_pci_disable_isr(', 'hif_vermeer_dp_irqs(scn, true)',
              'hif_exec_kill(', 'hif_nointrs(', 'ce_tasklet_kill(')
        check(hif, 'void hif_pci_deconfigure_grp_irq(', 'pfrm_free_irq(',
              'vermeer_dp_irqs_masked = false')
        check(pci, 'static int cnss_rc0_stop_dma(', 'cnss_rc0_block_mhi_io(priv, true)',
              'vermeer_pcie_mhi_begin(', 'pci_clear_master(', 'pci_read_config_word(',
              'pci_wait_for_pending_transaction(', 'vermeer_pcie_mhi_end(')
        check(pci, 'cnss_pci_power_off_mhi(struct', 'mutex_unlock(',
              'cancel_delayed_work_sync(', 'cnss_timer_delete_sync(',
              'cnss_rc0_stop_dma(', 'mutex_unlock(', 'CNSS_MHI_FORCE_POWER_OFF',
              'cnss_rc0_block_mhi_io(pci_priv, false)')

    def test_vermeer_ecam_votes(self):
        ecam = (WLAN / 'platform/cnss2/pci_qcom_ecam.c').read_text()
        hal = (WLAN / 'qca-wifi-host-cmn/hal/wifi3.0/hal_srng.c').read_text()
        for src, name, steps in [
            (ecam, 'int __cnss_pci_prevent_l1(', [
                'lockdep_assert_held', 'CNSS_MHI_POWER_ON', '!priv->vermeer_l1_users',
                'vermeer_pcie_mhi_begin(', 'cnss_pci_is_device_awake(',
                'vermeer_pcie_mhi_end(', 'reinit_completion(', 'vermeer_l1_users++']),
            (ecam, 'void __cnss_pci_allow_l1(', [
                'lockdep_assert_held', '!--priv->vermeer_l1_users',
                'vermeer_pcie_mhi_end(', 'complete_all(']),
            (hal, 'static void hal_drain_reg_writes(', [
                'hif_prevent_link_low_power_states(', 'return;',
                'hal_process_reg_write_q_elem(', 'hif_allow_link_low_power_states(',
                'qdf_atomic_sub('])]:
            body = src.split(name, 1)[1].split('\n}', 1)[0]
            for step in steps:
                body = body.split(step, 1)[1]

    def test_vermeer_dma_retry(self):
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        body = pci.split('static int cnss_rc0_retry_dma_shutdown(', 1)[1].split('\n}', 1)[0]
        main = (WLAN / 'platform/cnss2/main.c').read_text()
        handler = main.split('static int cnss_power_down_hdlr(', 1)[1].split('\n}', 1)[0]
        self.assertIn('return cnss_bus_dev_shutdown(plat_priv);', handler)
        self.assertEqual(body.count('pci_link_down_ind = false'), 1)
        self.assertEqual(body.count('cnss_rc0_block_mhi_io('), 1)
        for step in ('current_work()', 'vermeer_dma_pending', 'pm_suspend_in_progress',
                     'pm_runtime_get_if_active(', 'pci_dev_trylock(', 'mutex_lock(',
                     'vermeer_l1_users', 'cnss_rc0_stop_dma(', 'vermeer_pcie_recover_link(',
                     'if (!ret)', 'pci_link_down_ind = false', 'cnss_rc0_stop_dma(',
                     'mutex_unlock(', 'pci_dev_unlock(', 'if (ret)', 'goto put;',
                     'CNSS_MHI_FORCE_POWER_OFF', 'cnss_rc0_link_unavailable(',
                     'cnss_pci_enter_d3(', 'CNSS_MHI_DEINIT', 'cnss_power_off_device(',
                     'priv->remap_window = 0', 'CNSS_DRIVER_IDLE_SHUTDOWN',
                     'cnss_rc0_block_mhi_io(priv, false)', 'pm_runtime_put_noidle('):
            body = body.split(step, 1)[1]

    def test_vermeer_perst_recovery(self):
        root = Path(__file__).resolve().parents[4]
        host = (root / 'drivers/platform/xiaomi/vermeer/pcie-rc0.c').read_text()
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        probe = pci.split('static int cnss_pci_enable_bus(', 1)[1].split('\n}', 1)[0]
        for step in ('cnss_is_vermeer_rc0(', 'pci_clear_master(', 'ret = pci_save_state(',
                     'PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER', 'pci_store_saved_state(',
                     'if (!pci_priv->default_state)', 'pci_set_master(', 'unmap:', 'pci_iounmap('):
            probe = probe.split(step, 1)[1]
        body = host.split('static int vermeer_rc0_retrain(', 1)[1].split('\n}', 1)[0]
        self.assertNotIn('pci_set_master(', body)
        self.assertNotIn('pci_device_is_present(', body.split('readw_poll_timeout')[0])
        for step in ('pci_channel_offline(', 'vermeer_rc0_claim(', 'vermeer_resume_incomplete',
                     'vermeer_pcie_clocks_restored()', 'PCI_EXP_LNKSTA_DLLLA',
                     'DW_PCIE_LTSSM_DETECT_QUIET', 'msleep(20)',
                     'gpiod_set_value_cansleep(port->reset, 1)', 'msleep(PCIE_T_PVPERL_MS)',
                     'gpiod_get_value_cansleep(port->reset) != 1',
                     'gpiod_set_value_cansleep(port->reset, 0)', 'readw_poll_timeout(',
                     'msleep(100)', 'readw(status)', 'pci_device_is_present(',
                     'pci_load_saved_state(', 'PCI_COMMAND_MASTER', 'pci_restore_state(',
                     'PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER', 'PCI_BASE_ADDRESS_0',
                     'isolate:', 'smp_store_release(&vermeer_blocked_rc, pcie->pci)',
                     'gpiod_set_value_cansleep(port->reset, 1)', 'vermeer_rc0_release('):
            body = body.split(step, 1)[1]

    def test_vermeer_perst_held_retry(self):
        root = Path(__file__).resolve().parents[4]
        host = (root / 'drivers/platform/xiaomi/vermeer/pcie-rc0.c').read_text()
        body = host.split('static int vermeer_rc0_retrain(', 1)[1].split('\n}', 1)[0]
        retry, fresh = body.split('/* Require continuous loss', 1)
        # A connected RDDM restart may inspect COMMAND. A held reset must
        # return before that read and the loss retry remains root-local.
        prefix, restart = retry.split('if (restart) {', 1)
        restart, held = restart.split('goto assert_reset;', 1)
        self.assertNotIn('pci_read_config', prefix + held)
        self.assertIn('if (pcie->vermeer_perst_held || vermeer_pcie_rc0_blocked() ||', restart)
        self.assertLess(restart.index('pcie->vermeer_perst_held'),
                        restart.index('pci_read_config_word('))
        for step in ('vermeer_resume_incomplete', 'vermeer_pcie_clocks_restored()',
                     'if (pcie->vermeer_perst_held)', 'smp_load_acquire(&vermeer_blocked_rc)',
                     'gpiod_get_value_cansleep(port->reset) == 1', 'PCI_EXP_LNKSTA_DLLLA',
                     'raw != U32_MAX', 'if (!(raw & LTSSM_EN))', 'PCI_EXP_LNKSTA_LT',
                     'writel(raw | LTSSM_EN', 'raw = readl(', 'goto held;'):
            retry = retry.split(step, 1)[1]
        for step in ('DW_PCIE_LTSSM_DETECT_QUIET', 'smp_store_release(&vermeer_blocked_rc',
                     'held:', 'msleep(PCIE_T_PVPERL_MS)', 'gpiod_get_value_cansleep(',
                     'vermeer_perst_held = false', 'gpiod_set_value_cansleep(port->reset, 0)',
                     'readw_poll_timeout', 'isolate:', 'vermeer_perst_held = !gpiod_set_value_cansleep',
                     'gpiod_get_value_cansleep(port->reset) == 1'):
            fresh = fresh.split(step, 1)[1]

    def test_vermeer_bounded_wake(self):
        root = Path(__file__).resolve().parents[4]
        internal = (root / 'drivers/bus/mhi/host/internal.h').read_text()
        ecam = (WLAN / 'platform/cnss2/pci_qcom_ecam.c').read_text()
        for state, bit in [('M0', 2), ('M2', 3)]:
            self.assertRegex(internal, rf'#define MHI_PM_{state}\s+BIT\({bit}\)')
            self.assertIn(f'#define CNSS_HAL_PM_{state} BIT({bit})', ecam)
        body = ecam.split('static int cnss_hal_wake_get(', 1)[1].split('\n}', 1)[0]
        self.assertNotIn('mutex_lock(', body)
        self.assertNotIn('ctrl->timeout_ms', body)
        for step in ('read_lock_bh(', 'ctrl->wake_get(ctrl, true)', 'read_unlock_bh(',
                     'wait_event_timeout(', 'msecs_to_jiffies(CNSS_HAL_WAKE_MS)',
                     'CNSS_HAL_PM_M0', 'return 0;', 'cnss_hal_wake_put(ctrl)', '-ETIMEDOUT'):
            body = body.split(step, 1)[1]
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        stamp = pci.split('static int cnss_pci_update_timestamp(', 1)[1].split('#endif', 1)[0]
        self.assertNotIn('mutex_lock(', stamp)
        for step in ('cnss_pci_prevent_l1(', 'local_bh_disable(', 'cnss_vermeer_lock_m0(',
                     'cnss_pci_write_timestamp(', 'cnss_vermeer_unlock_m0(',
                     'local_bh_enable(', 'cnss_pci_allow_l1('):
            stamp = stamp.split(step, 1)[1]

    def test_vermeer_queue_interleavings(self):
        """Two rings initially queued, two concurrent updates, one ordered consumer.

        Assume successful wake and atomic exchanges. A negative slot denotes
        a producer that reserved an index but has not published valid yet.
        """
        from functools import lru_cache
        from itertools import product

        def put(values, i, value):
            return values[:i] + (value,) + values[i + 1:]

        @lru_cache(None)
        def visit(rings, stages, pointers, pending, slots, worker, written):
            self.assertLessEqual(len(slots), 3)  # two rings plus one retiring slot
            if stages == (4, 4) and not slots:
                self.assertEqual(written, pointers)
                self.assertFalse(any(pending))
                return 1

            paths = 0
            for i, stage in enumerate(stages):
                if stage == 4:
                    continue
                ring = rings[i]
                hp, flags, queue = pointers, pending, slots
                if stage == 0:
                    hp = put(hp, ring, i + 2)
                elif stage == 1:
                    if flags[ring]:
                        stage = 3  # coalesced
                    flags = put(flags, ring, True)
                elif stage == 2:
                    queue += (-1 - i,)
                else:
                    queue = put(queue, queue.index(-1 - i), ring)
                paths += visit(rings, put(stages, i, stage + 1), hp, flags,
                               queue, worker, written)

            if slots and slots[0] >= 0:
                ring = slots[0]
                if worker == 0:
                    self.assertTrue(pending[ring])
                    pending = put(pending, ring, False)
                elif worker == 1:
                    written = put(written, ring, pointers[ring])
                else:
                    slots = slots[1:]
                paths += visit(rings, stages, pointers, pending, slots,
                               (worker + 1) % 3, written)
            self.assertGreater(paths, 0)
            return paths

        for rings in product(range(2), repeat=2):
            visit(rings, (0, 0), (1, 1), (True, True), (0, 1), 0, (0, 0))

    def test_vermeer_event_self_wait(self):
        cnss = WLAN / 'platform/cnss2'
        main = (cnss / 'main.c').read_text()
        pci = (cnss / 'pci.c').read_text()
        for text, name, steps in [
                (main, 'int cnss_driver_event_post(', ['flags & CNSS_EVENT_SYNC',
                 'current_work() == &plat_priv->event_work', 'return -EDEADLK;',
                 'kzalloc(', 'list_add_tail(', 'wait_for_completion(']),
                (main, 'int cnss_power_up(', ['return -EDEADLK;', 'reinit_completion(',
                 'cnss_driver_event_post(', 'wait_for_completion_timeout(']),
                (pci, 'void cnss_wlan_unregister_driver(', ['current_work()',
                 'return;', 'mutex_lock(&plat_priv->driver_ops_lock)']),
                (pci, 'void cnss_pci_fw_boot_timeout_hdlr(', ['spin_lock_irqsave(',
                 'get_task_struct(task)', 'spin_unlock_irqrestore(',
                 'cnss_print_thread_trace(task)', 'put_task_struct(task)'])]:
            body = text.split(name, 1)[1].split('\n}', 1)[0]
            for step in steps:
                body = body.split(step, 1)[1]
        self.assertIn('plat_priv->cnss_event_work_task = NULL;', main)

    def test_vermeer_wlfw_lifetime(self):
        qmi = (WLAN / 'platform/cnss2/qmi.c').read_text()
        requests = qmi.split('static int cnss_wlfw_send_wait(', 1)[1]
        calls = requests.split('cnss_wlfw_txn_init(')
        self.assertEqual(len(calls) - 1, 30)
        for call in calls[1:]:
            before, after = call.split('cnss_wlfw_txn_cancel(&txn)', 1)
            self.assertIn('qmi_send_request', before)
            self.assertIn('cnss_wlfw_txn_wait(&txn,', after)
        self.assertNotIn('qmi_txn_init(&plat_priv->qmi_wlfw', requests)
        self.assertNotIn('cnss_wlfw_txn_wait(&txn, plat_priv->ctrl_params.qmi_timeout)', requests)
        for name, steps in [
                ('static bool cnss_wlfw_get(', ['down_read_trylock(', 'wlfw_live',
                 'CNSS_QMI_DEL_SERVER', 'up_read(']),
                ('static int cnss_wlfw_txn_init(', ['cnss_wlfw_get(', 'qmi_txn_init(',
                 'if (ret < 0)', 'up_read(']),
                ('static int cnss_wlfw_txn_wait(', ['CNSS_QMI_DEL_SERVER', 'qmi_txn_cancel(',
                 'qmi_txn_wait(', 'up_read(']),
                ('static void cnss_wlfw_txn_cancel(', ['qmi_txn_cancel(', 'up_read(']),
                ('static void cnss_wlfw_release_locked(', ['wlfw_live = false',
                 'disable_work_sync(', 'qmi_handle_release(']),
                ('int cnss_wlfw_server_exit(', ['down_write(', 'wlfw_removing',
                 'cnss_wlfw_release_locked(', 'cnss_wlfw_init_locked(', 'up_write(']),
                ('void cnss_qmi_deinit(', ['down_write(', 'wlfw_removing = true',
                 'cnss_wlfw_release_locked(', 'up_write('])]:
            body = qmi.split(name, 1)[1].split('\n}', 1)[0]
            for step in steps:
                body = body.split(step, 1)[1]

    def test_vermeer_wlfw_disconnect_vote(self):
        cnss = WLAN / 'platform/cnss2'
        main = (cnss / 'main.c').read_text()
        pci = (cnss / 'pci.c').read_text()
        hdd = (WLAN / 'qcacld-3.0/core/hdd/src/wlan_hdd_stats.c').read_text()
        get = main.split('int cnss_qmi_send_get(', 1)[1].split('\n}', 1)[0]
        put = main.split('int cnss_qmi_send_put(', 1)[1].split('\n}', 1)[0]
        self.assertIn('pwrseq_managed ? -ENOTCONN : 0', get)
        self.assertIn('CNSS_QMI_DEL_SERVER', get)
        self.assertIn('if (!plat_priv->pwrseq_managed &&', put)
        self.assertIn('if (!pci_priv->vermeer_rc0)\n\t\tpci_priv->qmi_send_usage_count = 0;', pci)
        cleanup = hdd.split('int wlan_hdd_qmi_put_suspend(void)\n{', 1)[1].split('\n}', 1)[0]
        self.assertNotIn('wlan_hdd_validate_context(', cleanup)
        self.assertIn('pld_qmi_send_put(', cleanup)
        station = hdd.split('static int _wlan_hdd_cfg80211_get_station(', 1)[1].split('\n}', 1)[0]
        self.assertEqual(station.count('if (request_fw)'), 2)

    def test_vermeer_async_fw_pm(self):
        cnss = WLAN / 'platform/cnss2'
        main = (cnss / 'main.c').read_text()
        power = (cnss / 'power.c').read_text()
        self.assertIn('recovery_running || READ_ONCE(plat_priv->kiwi_restarting)', power)
        worker = main.split('static void cnss_driver_event_work(', 1)[1].split('\n}', 1)[0]
        for step in ('event_list.next == &plat_priv->kiwi_restart_deadline',
                     'list_del_init(', '!READ_ONCE(plat_priv->kiwi_restarting)',
                     'spin_unlock_irqrestore(', 'cnss_kiwi_abort_restart(plat_priv, -ETIMEDOUT)',
                     'case CNSS_DRIVER_EVENT_FW_READY:', '-ESTALE', 'cnss_fw_ready_hdlr(',
                     'WRITE_ONCE(plat_priv->kiwi_restarting, false)', 'cancel_delayed_work('):
            worker = worker.split(step, 1)[1]
        timeout = main.split('static void cnss_kiwi_restart_timeout(', 1)[1].split('\n}', 1)[0]
        self.assertIn('list_add_tail(&plat->kiwi_restart_deadline', timeout)
        self.assertNotIn('cnss_bus_dev_shutdown', timeout)
        self.assertNotIn('wait_for_completion', timeout)
        self.assertEqual(main.count('disable_delayed_work_sync(&plat_priv->kiwi_restart_timeout)'), 2)

    def test_vermeer_ipcr_flow(self):
        root = Path(__file__).resolve().parents[4]
        qrtr = (root / 'net/qrtr/af_qrtr.c').read_text()
        mhi = (root / 'net/qrtr/mhi.c').read_text()
        for src, name, steps in [
                (qrtr, 'void qrtr_endpoint_set_offline(', ['mutex_lock(&node->ep_lock)',
                 'WRITE_ONCE(node->tx_epoch', 'mutex_lock(&node->qrtr_tx_lock)',
                 'spin_lock_irq(', 'flow->pending = 0', 'flow->tx_failed = 0',
                 'spin_unlock_irq(', 'wake_up_interruptible_all(']),
                (qrtr, 'static int qrtr_tx_wait(', ['wait_event_interruptible_locked_irq(',
                 'qrtr_tx_epoch(node) != epoch', 'confirm_rx = -ENETDOWN', 'flow->pending++']),
                (qrtr, 'static int qrtr_node_enqueue(', ['epoch & 1', 'qrtr_tx_wait(',
                 'mutex_lock(&node->ep_lock)', 'qrtr_tx_epoch(node) != epoch',
                 'return -ENETDOWN', 'node->ep->xmit(']),
                (mhi, 'qcom_mhi_qrtr_pm_suspend_late(', ['if (qdev->channels_retained)',
                 'qrtr_endpoint_set_offline(&qdev->ep, true)', 'mhi_unprepare_from_transfer(']),
                (mhi, 'qcom_mhi_qrtr_pm_resume(', ['!qdev->channels_offline',
                 'vermeer_pcie_rc0_blocked()', 'return -EHOSTDOWN', 'mhi_prepare_for_transfer(',
                 'qcom_mhi_qrtr_queue_dl_buffers(', 'mhi_unprepare_from_transfer(',
                 'return rc;', 'qrtr_endpoint_set_offline(&qdev->ep, false)'])]:
            body = src.split(name, 1)[1].split('\n}', 1)[0]
            for step in steps:
                self.assertIn(step, body)
                body = body.split(step, 1)[1]

    def test_rc0_recovery_notifier_registration(self):
        power = (WLAN / 'platform/cnss2/power.c').read_text()
        start = power.index('void cnss_pm_notifier_init(')
        end = power.index('\n}', power.index('void cnss_pm_notifier_deinit(', start))
        run_c(r"""
#include <assert.h>
struct notifier_block { int notifier_call, priority; };
struct cnss_plat_data {
    int pwrseq_managed, pwr_ctrl_mode;
    struct notifier_block pm_notifier;
};
#define CNSS_POWER_CTRL_SCMI 1
#define cnss_pm_notify 42
static int count;
#define register_pm_notifier(b) do { assert((b)->notifier_call == 42); count++; } while (0)
#define unregister_pm_notifier(b) do { assert(count == 1); count--; } while (0)
""" + power[start:end+2] + r"""
int main(void) {
    for (int seq = 0; seq <= 1; seq++) {
        for (int mode = 0; mode <= 2; mode++) {
            struct cnss_plat_data p = {seq, mode};
            cnss_pm_notifier_init(&p);
            assert(count == (seq || mode == CNSS_POWER_CTRL_SCMI));
            cnss_pm_notifier_deinit(&p);
            assert(!count);
        }
    }
}
""")

    def test_vermeer_recovery_pm(self):
        cnss = WLAN / 'platform/cnss2'
        main = (cnss / 'main.c').read_text()
        power = (cnss / 'power.c').read_text()
        notify = power.split('static int cnss_pm_notify(', 1)[1].split('\n}', 1)[0]
        for forbidden in ('wait_for_completion', 'flush_work', 'cancel_work_sync', 'mutex_lock'):
            self.assertNotIn(forbidden, notify)
        for step in ('spin_lock_irqsave(', 'recovery_running', 'notifier_from_errno(-EBUSY)',
                     'pm_suspend_in_progress, true', 'PM_POST_SUSPEND',
                     'pm_suspend_in_progress, false', 'list_splice_init(',
                     'list_add_tail(&plat_priv->kiwi_crash', 'spin_unlock_irqrestore(', 'queue_work('):
            notify = notify.split(step, 1)[1]
        self.assertIn('old->reason == data->reason', main)
        self.assertLess(main.index('ret = cnss_event_work_init(plat_priv)'),
                        main.index('cnss_pm_notifier_init(plat_priv)'))
        for marker, defer, run in [
                ('static void cnss_driver_event_work(', 'cnss_defer_recovery(',
                 'cnss_driver_recovery_hdlr('),
                ('static void cnss_driver_event_work(', 'crash_deferred = true',
                 'cnss_recovery_handler(')]:
            body = main.rsplit(marker, 1)[1].split('\n}', 1)[0]
            for step in ('spin_lock_irqsave(', 'pm_suspend_in_progress', defer,
                         'spin_unlock_irqrestore(', 'pm_system_wakeup()', 'recovery_running++',
                         'spin_unlock_irqrestore(', run, 'spin_lock_irqsave(', 'recovery_running--'):
                body = body.split(step, 1)[1]

    def test_vermeer_ipcr_backpressure(self):
        root = Path(__file__).resolve().parents[4]
        qrtr = (root / 'net/qrtr/af_qrtr.c').read_text()
        mhi = (root / 'net/qrtr/mhi.c').read_text()
        qmi = (WLAN / 'platform/cnss2/qmi.c').read_text()
        self.assertIn('qdev->ep.bounded_tx = qdev->cnss_rc0;', mhi)
        self.assertIn('node->bounded_tx = ep->bounded_tx;', qrtr)
        wait = qrtr.split('static int qrtr_ipcr_wait_locked(', 1)[1].split('\n}', 1)[0]
        for step in ('msecs_to_jiffies(1000)', 'while (flow->pending >= QRTR_TX_FLOW_HIGH',
                     'return -ETIMEDOUT', 'spin_unlock_irq(', 'wait_event_interruptible_timeout(',
                     'READ_ONCE(flow->tx_failed)', 'qrtr_tx_epoch(node) != epoch, left)',
                     'spin_lock_irq(', 'if (left < 0)'):
            wait = wait.split(step, 1)[1]
        fail = qrtr.split('static void qrtr_tx_flow_failed(', 1)[1].split('\n}', 1)[0]
        self.assertLess(fail.index('spin_unlock_irq'), fail.index('wake_up_interruptible_all'))
        self.assertIn('qmi_wlfw->sock->sk->sk_sndtimeo, msecs_to_jiffies(1000)', qmi)

    def test_vermeer_single_recovery_consumer(self):
        cnss = WLAN / 'platform/cnss2'
        main = (cnss / 'main.c').read_text()
        power = (cnss / 'power.c').read_text()
        crash = main.rsplit('void cnss_device_crashed(', 1)[1].split('\n}', 1)[0]
        for step in ('if (!plat_priv->pwrseq_managed)', 'schedule_work(', 'return;',
                     'spin_lock_irqsave(', 'list_empty(&plat_priv->kiwi_crash)',
                     'list_add_tail(&plat_priv->kiwi_crash', 'queue_work(plat_priv->event_wq'):
            crash = crash.split(step, 1)[1]
        self.assertNotIn('schedule_work(&plat_priv->recovery_work)', power)
        worker = main.split('static void cnss_driver_event_work(', 1)[1].split('\n}', 1)[0]
        for step in ('event_list.next == &plat_priv->kiwi_crash', 'list_del_init(',
                     'crash_deferred = true', 'pm_system_wakeup()', 'recovery_running++',
                     'spin_unlock_irqrestore(', 'cnss_kiwi_abort_restart(', 'cnss_recovery_handler(',
                     'spin_lock_irqsave(', 'recovery_running--', 'continue;', 'list_first_entry('):
            worker = worker.split(step, 1)[1]

    def test_vermeer_mhi_vote_balance(self):
        root = Path(__file__).resolve().parents[4]
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        core = (root / 'drivers/bus/mhi/host/main.c').read_text()
        self.assertEqual(core.count('atomic_dec(&mhi_cntrl->pending_pkts);'), 2)
        for branch in core.split('atomic_dec(&mhi_cntrl->pending_pkts);')[1:]:
            self.assertIn('mhi_cntrl->runtime_put(mhi_cntrl);', branch.split('}', 1)[0])
        for name, steps in [
                ('static int cnss_rc0_force_get(', ['write_lock_irqsave(',
                 'CNSS_MHI_POWERING_OFF', 'reinit_completion(', 'vermeer_force_wakes++',
                 'ctrl->wake_get(', 'write_unlock_irqrestore(', 'wait_event_timeout(',
                 'cnss_rc0_force_put(priv)']),
                ('static int cnss_rc0_force_put(', ['write_lock_irqsave(',
                 '!priv->vermeer_force_wakes', 'return -EINVAL;', 'ctrl->wake_put(',
                 '--priv->vermeer_force_wakes', 'complete_all(', 'write_unlock_irqrestore(']),
                ('int cnss_pci_force_wake_release(', ['if (pci_priv->vermeer_rc0)',
                 'cnss_rc0_force_put(', 'test_bit(CNSS_DEV_ERR_NOTIFY']),
                ('cnss_pci_power_off_mhi(struct', ['write_lock_irqsave(', 'CNSS_MHI_POWERING_OFF',
                 'write_unlock_irqrestore(', 'mutex_unlock(', 'wake_up_all(',
                 'wait_for_completion_timeout(&pci_priv->vermeer_force_idle',
                 'return -EBUSY;', 'cnss_rc0_stop_dma(', 'runtime_get_id[RTPM_ID_MHI]',
                 'runtime_put_id[RTPM_ID_MHI]'])]:
            body = pci.split(name, 1)[1].split('\n}', 1)[0]
            for step in steps:
                body = body.split(step, 1)[1]

    def test_vermeer_tx_watchdog(self):
        src = WLAN / 'qcacld-3.0/core/hdd/src'
        power = (src / 'wlan_hdd_power.c').read_text()
        for op in ('suspend_wlan(wiphy, wow)', 'resume_wlan(wiphy)'):
            self.assertIn('WRITE_ONCE(hdd_ctx->tx_pm_transition, true);\n'
                          f'\terrno = __wlan_hdd_cfg80211_{op};\n'
                          '\tWRITE_ONCE(hdd_ctx->tx_pm_transition, false);', power)
        reject = power.split('if (hdd_pause_ns(hdd_ctx))', 1)[1].split(
            'if (ucfg_pmo_suspend_all_components(', 1)[1].split('}', 1)[0]
        self.assertLess(reject.index('hdd_unpause_ns(hdd_ctx)'), reject.index('return -EAGAIN'))
        for prefix in ('', 'softap_'):
            tx = (src / f'wlan_hdd_{prefix}tx_rx.c').read_text()
            guard = tx.split('if (READ_ONCE(hdd_ctx->tx_pm_transition) ||', 1)[1]
            self.assertIn('READ_ONCE(hdd_ctx->hdd_wlan_suspended)', guard.split('}', 1)[0])
            self.assertLess(guard.index('return;'), guard.index(f'ucfg_dp_{prefix}tx_timeout('))

    def test_vermeer_qrtr_retained_m3(self):
        root = Path(__file__).resolve().parents[4]
        qrtr = (root / 'net/qrtr/mhi.c').read_text()
        board = (root / 'drivers/platform/xiaomi/vermeer/pcie-qcom-vermeer.c').read_text()
        match = board.split('bool vermeer_pcie_is_kiwi_cnss(', 1)[1].split('\n}', 1)[0]
        for guard in ('dev_is_pci(dev)', '"xiaomi,vermeer"', 'PCI_VENDOR_ID_QCOM',
                      '0x1107', '!pci_domain_nr(', '"cnss_pci"'):
            self.assertIn(guard, match)
        for name, steps in [
                ('suspend_late', ['qdev && qdev->cnss_rc0', 'read_lock_irqsave(',
                                  'ctrl->dev_state == MHI_STATE_M3', 'vermeer_pcie_rc0_blocked()',
                                  'read_unlock_irqrestore(', 'if (qdev->channels_retained)',
                                  'return 0;', 'mhi_get_mhi_state(', 'mhi_unprepare_from_transfer(']),
                ('resume_early', ['qdev && qdev->channels_retained', 'channels_retained = false',
                                  'return 0;', 'mhi_get_mhi_state(', 'mhi_prepare_for_transfer(',
                                  'qcom_mhi_qrtr_queue_dl_buffers('])]:
            body = qrtr.split('qcom_mhi_qrtr_pm_' + name + '(', 1)[1].split('\n}', 1)[0]
            for step in steps:
                self.assertIn(step, body)
                body = body.split(step, 1)[1]

    def test_vermeer_isolated_sleep(self):
        root = Path(__file__).resolve().parents[4]
        host = (root / 'drivers/platform/xiaomi/vermeer/pcie-rc0.c').read_text()
        core = (root / 'drivers/pci/pci-driver.c').read_text()
        dwc = (root / 'drivers/pci/controller/dwc/pcie-qcom.c').read_text()
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        for src, name, steps in [
                (host, 'static bool vermeer_rc0_reset_held(', [
                    'pp.ecam_enabled', 'vermeer_pcie_clocks_restored()', 'vermeer_blocked_rc',
                    'vermeer_perst_held', '!gpiod_cansleep(', 'gpiod_get_value(port->reset) == 1']),
                (host, 'static int vermeer_host_suspend(', [
                    'PM_SUSPEND_TO_IDLE', 'vermeer_rc0_reset_held(', 'vermeer_isolated_sleep = true',
                    'return 0;', 'vermeer_blocked_rc']),
                (host, 'static int vermeer_host_resume(', [
                    'vermeer_isolated_sleep = false', 'return vermeer_rc0_reset_held(',
                    'vermeer_resume_incomplete = true', 'return host_pm(dev)']),
                (dwc, 'static int qcom_pcie_resume_noirq(', [
                    'icc_enable(', 'vermeer_rc0_restore_access(', 'qcom_pcie_icc_opp_update(']),
                (host, 'int vermeer_rc0_restore_access(', [
                    'vermeer_pcie_resume(', 'vermeer_resume_incomplete = false',
                    'qcom_pcie_vermeer_check_link(', 'smp_store_release(&vermeer_blocked_rc, NULL)']),
                (pci, 'static bool cnss_rc0_isolated_idle(', [
                    'PM_SUSPEND_TO_IDLE', 'pm_suspend_no_platform()', 'vermeer_host_stopped', 'vermeer_mhi_stopping',
                    'vermeer_dma_pending', 'CNSS_SHUTDOWN_DEVICE', 'CNSS_MHI_POWERING_OFF',
                    'PCI_D0', 'vermeer_l1_users', 'qmi_send_usage_count', 'vermeer_ecam_wakes',
                    'dev_wake', 'st_worker', 'dev_rddm_timer', 'vermeer_pcie_reset_isolated(']),
                (pci, 'static int cnss_pci_suspend(', [
                    'vermeer_isolated_sleep = cnss_rc0_isolated_idle(', 'mutex_unlock(',
                    'synchronize_irq(', 'if (!cnss_rc0_isolated_idle(', 'vermeer_isolated_sleep = false']),
                (pci, 'static int cnss_pci_suspend_noirq(', [
                    'vermeer_isolated_sleep', 'cnss_rc0_isolated_idle(', 'return -EBUSY;',
                    'pci_load_saved_state(pci_dev, pci_priv->default_state)', 'driver_ops->suspend_noirq']),
                (pci, 'static int cnss_pci_resume_noirq(', [
                    'vermeer_isolated_sleep', 'pci_load_saved_state(pci_dev, NULL)',
                    'return vermeer_pcie_reset_isolated(', 'driver_ops->resume_noirq']),
                (core, 'static int pci_pm_suspend_noirq(', [
                    'pm->suspend_noirq(dev)', 'if (!pci_dev->state_saved)', 'pci_save_state(',
                    'pci_dev->skip_bus_pm = true', 'pm_suspend_no_platform()']),
                (core, 'static int pci_pm_resume_noirq(', [
                    'if (!(skip_bus_pm && pm_suspend_no_platform()))',
                    'pci_pm_default_resume_early(', 'pm->resume_noirq(dev)'])]:
            body = src.split(name, 1)[1].split('\n}', 1)[0]
            for step in steps:
                self.assertIn(step, body, name)
                body = body.split(step, 1)[1]

    def test_vermeer_fw_fault(self):
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        timer = pci.split('static void cnss_dev_rddm_timeout_hdlr(', 1)[1]
        kiwi = timer.split('if (pci_priv->vermeer_rc0) {', 1)[1].split('\n\t}', 1)[0]
        self.assertNotIn('mhi_get_exec_env(', kiwi)
        self.assertNotIn('cnss_pci_check_link_status(', kiwi)
        self.assertNotIn('reg_dump(', kiwi)
        self.assertIn('RC0_FW_WAIT_RDDM', kiwi)
        self.assertIn('cnss_rc0_queue_fault(', kiwi)
        fault = pci.split('static void cnss_rc0_queue_fault(', 1)[1].split('\n}', 1)[0]
        for step in ('vermeer_mhi_stopping', 'CNSS_MHI_POWERING_OFF', 'atomic_xchg(',
                     'if (old == RC0_FW_QUEUED)', 'return;', 'cnss_queue_recovery(',
                     'atomic_cmpxchg(', 'CNSS_RDDM_TIMEOUT_COUNT_MAX'):
            fault = fault.split(step, 1)[1]

    def test_vermeer_worker_kick(self):
        from itertools import permutations
        src = (WLAN / 'qca-wifi-host-cmn/hal/wifi3.0/hal_srng.c').read_text()
        worker = src.split('static void hal_reg_write_work(', 1)[1].split('\n}', 1)[0]
        self.assertLess(worker.index('atomic_xchg(&hal->vermeer_write_kick, 0)'),
                        worker.index('hal_drain_reg_writes('))
        # A first pass is pending. Each producer publishes before its exchange.
        # Assume successful admission and MMIO. Any update not observed by this
        # pass must have scheduled a second pass by the end of the trace.
        for seq in permutations('aAbBcd'):
            if any(seq.index(x) > seq.index(y) for x, y in ('aA', 'bB', 'cd')):
                continue
            published, consumed, kick = set(), set(), True
            for op in seq:
                if op in 'ab':
                    published.add(op)
                elif op in 'AB':
                    kick = True
                elif op == 'c':
                    kick = False
                else:
                    consumed = published.copy()
            self.assertTrue(kick or consumed == published, seq)

    def test_vermeer_queue_budget(self):
        src = (WLAN / 'qca-wifi-host-cmn/hal/wifi3.0/hal_srng.c').read_text()
        queue = src.split('static void hal_reg_write_enqueue(', 1)[1].split('\n}', 1)[0]
        self.assertLess(queue.index('xchg(&srng->reg_write_in_progress, 1)'),
                        queue.index('qdf_atomic_inc_return(&hal_soc->write_idx)'))
        body = src.split('static void hal_drain_reg_writes(', 1)[1].split('\n}', 1)[0]
        for step in ('ret == -EBUSY || ret == -EAGAIN', 'deadline = ktime_get_ns()',
                     'hal_process_reg_write_q_elem(', 'smp_store_release(&q_elem->valid, false)',
                     'ktime_get_ns() >= deadline', 'hif_allow_link_low_power_states(',
                     'qdf_atomic_sub(', 'vermeer_write_retries < 2', 'usleep_range(50, 100)',
                     'hal_vermeer_schedule_writes('):
            body = body.split(step, 1)[1]

    def test_vermeer_m0_doorbell(self):
        root = Path(__file__).resolve().parents[4]
        internal = (root / 'drivers/bus/mhi/host/internal.h').read_text()
        self.assertRegex(internal, r'#define MHI_PM_M0\s+BIT\(2\)')
        hal = WLAN / 'qca-wifi-host-cmn/hal/wifi3.0'
        api = (hal / 'hal_api.h').read_text()
        src = (hal / 'hal_srng.c').read_text()
        ecam = (WLAN / 'platform/cnss2/pci_qcom_ecam.c').read_text()
        for text, name, steps in [
            (ecam, 'int cnss_pci_prevent_l1(', ['__cnss_pci_prevent_l1(',
                'mutex_unlock(', 'cnss_hal_wake_get(priv)',
                'if (!ret)', 'atomic_inc(&priv->vermeer_ecam_wakes)', 'return 0;', '__cnss_pci_allow_l1(']),
            (ecam, 'void cnss_pci_allow_l1(', ['atomic_dec_if_positive(', 'cnss_hal_wake_put(', '__cnss_pci_allow_l1(']),
            (ecam, 'bool cnss_vermeer_lock_m0(', ['read_trylock(', 'pm_state == CNSS_HAL_PM_M0',
                'dev_wake', 'cnss_pci_is_device_awake(dev) == 1', 'read_unlock(']),
            (src, 'static bool\nhal_process_reg_write_q_elem(', ['SRNG_TRY_LOCK(',
                'cnss_vermeer_lock_m0(', 'return false;', 'xchg(&srng->reg_write_in_progress, 0)',
                'READ_ONCE(srng->u.src_ring.hp)', 'hal_write32_awake(', 'cnss_vermeer_unlock_m0(']),
            (api, 'hal_srng_update_hp_direct(', ['HAL_VERMEER_M0_WRITE',
                'hal_srng_access_end_unlocked(', '#else'])]:
            body = text.split(name, 1)[1].split('\n}', 1)[0]
            for step in steps:
                body = body.split(step, 1)[1]
        awake = api.split('void hal_write32_awake(', 1)[1].split('\n}', 1)[0]
        self.assertNotIn('hif_force_wake', awake)
        direct = src.rsplit('void hal_delayed_reg_write(', 1)[1]
        kiwi = direct.split('#ifdef HAL_VERMEER_M0_WRITE', 1)[1].split('#else', 1)[0]
        self.assertIn('hal_reg_write_enqueue(', kiwi)
        self.assertNotIn('hal_write_address_32_mb(', kiwi)

    def test_vermeer_hal_sleep_gate(self):
        base = WLAN / 'qca-wifi-host-cmn'
        hal = (base / 'hal/wifi3.0/hal_srng.c').read_text()
        hif = (base / 'hif/src/pcie/if_pci.c').read_text()

        def ordered(src, signature, *items):
            pos = src.rindex(signature)
            end = src.index('\n}', pos)
            for item in items:
                pos = src.index(item, pos, end) + len(item)

        ordered(hal, 'void hal_delayed_reg_write(', 'hal_reg_writer_get(',
                'hal_reg_write_enqueue(', 'return;', 'awake >= 0',
                'hal_write_address_32_mb(', 'hal_reg_writer_put(')
        ordered(hal, 'static void hal_reg_write_work(', 'hal_reg_writer_get(',
                'hal_drain_reg_writes(', 'hal_reg_writer_put(')
        ordered(hal, 'static void hal_drain_reg_writes(', 'pld_is_device_awake(',
                'break;', 'hal_reg_write_need_delay(', 'hal_process_reg_write_q_elem(')
        ordered(hal, 'static void hal_reg_write_enqueue(',
                'qdf_atomic_inc(&hal_soc->active_work_cnt)', 'smp_store_release(&q_elem->valid, true)',
                'hal_vermeer_schedule_writes(')
        ordered(hif, 'int hif_pci_bus_suspend(', 'hif_try_complete_tasks(',
                'hal_vermeer_pause_writes(', 'return -EBUSY;', 'bus_suspended = true')
        ordered(hif, 'int hif_pci_bus_resume(', '__hif_check_link_status(',
                'hal_vermeer_resume_writes(', 'hif_vermeer_dp_irqs(scn, false)')

    def test_vermeer_dma_failure_propagation(self):
        import re
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        calls = re.findall(r'cnss_pci_power_off_mhi\(pci_priv,', src)
        checked = re.findall(
            r'(\w+) = cnss_pci_power_off_mhi\(pci_priv, \w+\);\s+'
            r'if \(\1\)\s+return \1;', src)
        self.assertEqual(len(calls), 5)
        self.assertEqual(len(checked), len(calls))
        start = src.index('ret = cnss_rc0_stop_dma(')
        end = src.index('CNSS_MHI_FORCE_POWER_OFF', start)
        self.assertIn('return ret;', src[start:end])
        self.assertNotIn('cnss_rc0_block_mhi_io(pci_priv, false)', src[start:end])
        remove = src[src.index('static void cnss_pci_remove('):]
        self.assertLess(remove.index('vermeer_pcie_hold_reset_on_remove('),
                        remove.index('CNSS_MHI_FORCE_POWER_OFF'))
        self.assertLess(remove.index('goto unregister;'), remove.index('cnss_pci_deinit_mhi('))
        self.assertLess(remove.index('cnss_pci_free_fw_mem('), remove.index('unregister:'))

    def test_retained_bus_resume(self):
        """An UP link does not mean the MHI device has left M3."""
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        def rc0_path(name):
            i = src.index('int cnss_pci_' + name + '_bus(')
            j = src.index('\n\t}', src.index('if (pci_priv->vermeer_rc0)', i))
            return src[i:j+3] + '\n(void)pci_dev; return ret;\n}\n'

        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
struct pci_dev { int present; };
struct mhi_controller { int pm_mutex; };
static int locked;
#define mutex_lock(l) do { assert(!locked); locked = 1; } while (0)
#define mutex_unlock(l) do { assert(locked); locked = 0; } while (0)
struct cnss_plat_data { int driver_state; };
struct cnss_pci_data {
    struct pci_dev *pci_dev;
    bool vermeer_mhi_waking;
    struct mhi_controller *mhi_ctrl;
    int vermeer_rc0, mhi_state, qmi_send_usage_count, blocked, vermeer_l1_users;
    struct cnss_plat_data *plat_priv;
    int fast_id;
};
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define READ_ONCE(x) (x)
#define CNSS_IN_SUSPEND_RESUME 1
static bool vermeer_wow_probe, vermeer_wow_hold, lose_link;
static bool vermeer_wow_l1_hold, vermeer_wow_vote, vermeer_wow_db;
static int tracing;
#define cnss_rc0_db_trace(p, start) do { assert(tracing != (start)); tracing = (start); } while (0)
static int votes, waits;
static void cnss_rc0_wow_vote(struct mhi_controller *ctrl, bool get)
{
    assert(locked && votes == !get);
    votes = get;
}
#define cnss_rc0_wow_wait(c, vote) do { \
    assert(locked && wake.held && !pci_priv->vermeer_mhi_waking); \
    assert(votes == (vote)); waits++; \
    if (vote) cnss_rc0_wow_vote(c, false); \
} while (0)
static int samples, holds;
#define cnss_rc0_sample_m3(c, phase) do { assert(locked && pci_priv->vermeer_mhi_waking); samples++; } while (0)
#define msleep(ms) do { assert(locked && !pci_priv->vermeer_mhi_waking && (ms) == 450); holds++; pci_priv->blocked = lose_link; } while (0)
enum { CNSS_MHI_RESUME, CNSS_MHI_SUSPEND, CNSS_MHI_POWERING_OFF };
#define lockdep_assert_held(l) assert(!locked)
static int transitions, probes, releases, fail;
#define test_bit(b, p) (*(p) == (b))
#define cnss_rc0_inaccessible(p) ((p)->blocked)
#define cnss_rc0_ready(p) 1
#define cnss_pr_info(...)
#define cnss_rc0_mhi_window(p, v) ((p)->vermeer_mhi_waking = (v))
struct vermeer_pcie_wake { int held; };
static int vermeer_pcie_mhi_begin(struct pci_dev *dev, struct vermeer_pcie_wake *wake)
{
    assert(locked);
    probes++;
    if (!dev->present) return -ENOLINK;
    wake->held = 1;
    return 0;
}
static void vermeer_pcie_mhi_end(struct vermeer_pcie_wake *wake)
{
    assert(locked && wake->held);
    releases++;
}
static int cnss_pci_set_mhi_state(struct cnss_pci_data *p, int state)
{
    assert(state != p->mhi_state);
    assert(p->vermeer_mhi_waking == (state == CNSS_MHI_RESUME));
    if (fail) return -EIO;
    p->mhi_state = state;
    transitions++;
    return 0;
}
""" + rc0_path('suspend') + rc0_path('resume') + r"""
int main(void) {
    struct pci_dev dev = {0};
    struct mhi_controller ctrl = {};
    struct cnss_plat_data plat = {};
    struct cnss_pci_data p = {&dev, false, &ctrl, 1, 0, 1, 0, 0, &plat};
    p.mhi_state = CNSS_MHI_POWERING_OFF;
    assert(cnss_pci_resume_bus(&p) == -EBUSY && !probes);
    assert(cnss_pci_suspend_bus(&p) == -EBUSY && !transitions);
    p.mhi_state = CNSS_MHI_RESUME;
    assert(cnss_pci_suspend_bus(&p) == -EBUSY && !transitions);
    p.qmi_send_usage_count = 0;
    p.vermeer_l1_users = 1;
    assert(cnss_pci_suspend_bus(&p) == -EBUSY && !transitions);
    p.vermeer_l1_users = 0;
    assert(!cnss_pci_suspend_bus(&p) && transitions == 1);
    p.blocked = 1;
    assert(cnss_pci_resume_bus(&p) == -ENOLINK && !probes);
    p.blocked = 0;
    assert(cnss_pci_resume_bus(&p) == -ENOLINK && probes == 1);
    assert(!locked && !releases && !p.vermeer_mhi_waking);
    dev.present = fail = 1;
    assert(cnss_pci_resume_bus(&p) == -EIO && releases == 1 && transitions == 1);
    assert(!p.vermeer_mhi_waking);
    fail = 0;
    assert(!cnss_pci_resume_bus(&p) && transitions == 2);
    assert(!cnss_pci_resume_bus(&p) && transitions == 2 && probes == 3);
    assert(!locked && releases == 2 && !p.vermeer_mhi_waking);
    assert(!samples && !holds);
    vermeer_wow_db = vermeer_wow_l1_hold = vermeer_wow_vote = true;
    vermeer_wow_probe = vermeer_wow_hold = true;
    assert(!cnss_pci_suspend_bus(&p) && !cnss_pci_resume_bus(&p));
    assert(!samples && !holds && !waits && !votes);
    plat.driver_state = CNSS_IN_SUSPEND_RESUME;
    lose_link = true;
    assert(!cnss_pci_suspend_bus(&p) && cnss_pci_resume_bus(&p) == -ENOLINK);
    assert(!locked && releases == 4 && !p.vermeer_mhi_waking);
    assert(samples == 1 && holds == 1 && p.mhi_state == CNSS_MHI_SUSPEND);
    p.blocked = lose_link = false;
    assert(!cnss_pci_resume_bus(&p) && samples == 4 && holds == 2);
    vermeer_wow_hold = false;
    assert(!cnss_pci_suspend_bus(&p) && !cnss_pci_resume_bus(&p));
    assert(samples == 6 && holds == 2 && !locked && !p.vermeer_mhi_waking);
    assert(waits == 2 && !votes);
    assert(!cnss_pci_suspend_bus(&p));
    fail = 1;
    assert(cnss_pci_resume_bus(&p) == -EIO && !votes && waits == 2 && !locked);
    fail = vermeer_wow_vote = false;
    assert(!cnss_pci_resume_bus(&p) && waits == 3 && !votes);
    vermeer_wow_l1_hold = false;
    vermeer_wow_vote = true;
    assert(!cnss_pci_suspend_bus(&p) && !cnss_pci_resume_bus(&p));
    assert(waits == 3 && !votes && !locked && !tracing);
}
""")

    def test_rc0_doorbell_order(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        i = src.index('enum { DB_EVENT')
        j = src.index('static void cnss_rc0_db_trace', i)
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#define __iomem
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
typedef unsigned int u32;
struct cnss_pci_data {
    unsigned vermeer_chdb, vermeer_erdb, vermeer_db_active, vermeer_db_count;
    unsigned char vermeer_db_seq[32];
};
struct mhi_controller { void *regs, *wake_db; unsigned max_chan, total_ev_rings; };
""" + src[i:j] + r"""
int main(void) {
    char regs[4096];
    struct mhi_controller c = {regs, regs + 0x7f8, 128, 2};
    struct cnss_pci_data p = {};
#define io(off, val, wr) cnss_rc0_db_io(&p, &c, regs + (off), val, wr)
    io(0x18, 0x400, false);
    io(0x20, 0x800, false);
    io(0x7f8, 1, true);
    assert(!p.vermeer_db_count);
    p.vermeer_db_active = 1;
    io(0x7fc, 0, true);
    io(0x7f8, 1, true);
    io(0x808, 12, true);
    io(0x70, 12, true);
    io(0x4a8, 12, true);
    io(0x7f8, 0, true);
    assert(p.vermeer_db_count == 5 && p.vermeer_db_seq[0] == DB_WAKE_ON);
    assert(p.vermeer_db_seq[1] == DB_EVENT + 1 && p.vermeer_db_seq[2] == DB_CMD);
    assert(p.vermeer_db_seq[3] == 21 && p.vermeer_db_seq[4] == DB_WAKE_OFF);
    for (int i = 0; i < 300; i++) io(0x800, 0, true);
    assert(p.vermeer_db_count == 33);
}
""")

    def test_rc0_register_access(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        i = src.index('static bool cnss_rc0_link_unavailable(')
        j = src.index('static int cnss_mhi_reg_io(')
        k = src.index('static int cnss_get_soc_info_pre_mhi(', j)
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
typedef unsigned int u32;
#define __iomem
#define READ_ONCE(v) (v)
static int locked, panic_mode;
#define unlikely(v) (v)
#define in_nmi() 0
#define panic_in_progress() panic_mode
#define raw_spin_lock_irqsave(l,f) do { assert(!locked); locked++; (f) = 1; } while (0)
#define raw_spin_trylock_irqsave(l,f) (!locked && ((f) = 1, ++locked))
#define raw_spin_unlock_irqrestore(l,f) do { assert(locked == 1 && (f)); locked--; } while (0)
#define test_bit(n, p) (*(p))
#define PCI_D0 0
#define PCI_LINK_DOWN 0
struct pci_dev { int current_state, disconnected; };
struct cnss_pci_data {
    bool vermeer_rc0;
    int pci_link_down_ind, pci_link_state;
    struct pci_dev *pci_dev;
    bool vermeer_mhi_waking, mhi_state, vermeer_mhi_stopping;
};
#define MHI_STATE_M3 5
#define MHI_STATE_M3_FAST 6
struct mhi_controller { struct cnss_pci_data *cntrl_dev; int dev_state; };
static int reads, writes, blocked;
#define vermeer_pcie_rc0_blocked() blocked
#define pci_dev_is_disconnected(d) ((d)->disconnected)
#define dev_get_drvdata(d) (d)
#define readl_relaxed(a) (++reads, 42U)
#define writel_relaxed(v, a) (++writes)
#define PCI_INVALID_READ(v) ((v) == ~0U)
#define cnss_pci_check_link_status(p) (assert(0), -1)
""" + src[i:src.index('int cnss_pci_check_link_status(', i)] + src[j:k] + r"""
int main(void)
{
    for (unsigned int n = 0; n < 2048; n++) {
        blocked = n & 32;
        struct pci_dev pci = { n & 2 ? 3 : 0, n & 4 };
        struct cnss_pci_data priv = { n & 1, n & 8, !(n & 16), &pci, n & 64, n & 128, n & 512 };
        struct mhi_controller ctrl = { &priv, n & 256 ? (n & 1024 ? MHI_STATE_M3_FAST : MHI_STATE_M3) : 0 };
        bool block = priv.vermeer_rc0 && ((n & (62 | 512)) || (!(n & 64) && (n & 384)));
        u32 value = 0;
        reads = writes = 0;
        assert(cnss_mhi_read_reg(&ctrl, 0, &value) == (block ? -EIO : 0));
        cnss_mhi_write_reg(&ctrl, 0, 0);
        assert(!locked);
        assert(reads == !block && writes == !block && value == (block ? 0 : 42));
        if (priv.vermeer_rc0) {
            panic_mode = locked = 1;
            assert(cnss_mhi_read_reg(&ctrl, 0, &value) == -EIO);
            cnss_mhi_write_reg(&ctrl, 0, 0);
            assert(locked == 1 && reads == !block && writes == !block);
            panic_mode = locked = 0;
        }
    }
}
""")

    def test_rc0_qmi_runtime_refs(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        i = src.index('int cnss_pci_qmi_send_get(')
        j = src.index('\n}', src.index('int cnss_pci_qmi_send_put(', i))
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
struct pci_dev { int dev; };
struct cnss_plat_data { unsigned long driver_state; bool rc_pm_control; };
#define cnss_pr_err(...)
struct cnss_pci_data {
    struct pci_dev *pci_dev;
    struct cnss_plat_data *plat_priv;
    bool vermeer_rc0;
    int bus_lock, qmi_send_usage_count, vermeer_mhi_stopping, mhi_state;
#define READ_ONCE(x) (x)
};
static int locked, refs, fail;
#define mutex_lock(l) assert(!locked++)
#define mutex_unlock(l) assert(locked-- == 1)
#define pm_runtime_resume_and_get(d) (assert(!locked), fail ? -EIO : (refs++, 0))
#define pm_runtime_put_autosuspend(d) do { assert(!locked && refs > 0); refs--; } while (0)
#define test_bit(b, p) (*(p))
#define cnss_pci_get_auto_suspended(p) false
#define cnss_pcie_is_device_down(p) false
#define cnss_pci_resume_bus(p) (assert(0), -1)
#define cnss_pci_suspend_bus(p) (assert(0), -1)
#define cnss_pr_buf(...)
""" + src[i:j+2] + r"""
int main(void)
{
    struct cnss_plat_data plat = {0};
    struct cnss_pci_data p = { .plat_priv = &plat, .vermeer_rc0 = true };
    plat.rc_pm_control = true;
    assert(cnss_pci_qmi_send_get(&p) == -EINVAL && !refs);
    plat.rc_pm_control = false;
    fail = 1;
    assert(cnss_pci_qmi_send_get(&p) == -EIO && !refs);
    fail = 0;
    plat.driver_state = 1;
    assert(cnss_pci_qmi_send_get(&p) == -EBUSY && !refs);
    plat.driver_state = 0;
    assert(!cnss_pci_qmi_send_get(&p) && refs == 1);
    assert(!cnss_pci_qmi_send_get(&p) && refs == 2);
    assert(!cnss_pci_qmi_send_put(&p) && refs == 1);
    assert(!cnss_pci_qmi_send_put(&p) && !refs);
    assert(cnss_pci_qmi_send_put(&p) == -EINVAL);
    assert(!locked && !refs && !p.qmi_send_usage_count);
}
""")

    def test_rc0_m3_window(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        i = src.index('static bool cnss_rc0_ready(')
        j = src.index('static void cnss_rc0_restart_sync(', i)
        run_c(r"""
#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#define BIT(n) (1UL << (n))
#define READ_ONCE(x) (x)
#define PCI_LINK_UP 1
#define PCI_D0 0
#define MHI_STATE_M3 3
#define PM_SUSPEND_TO_IDLE 1
#define CNSS_MHI_SUSPEND 1
enum { CNSS_FW_READY, CNSS_DRIVER_RECOVERY, CNSS_DEV_ERR_NOTIFY,
       CNSS_DRIVER_UNLOADING, CNSS_DRIVER_IDLE_SHUTDOWN, CNSS_DRIVER_IDLE_RESTART };
struct mhi_controller { int dev_state, dev_wake, pending_pkts; };
struct pci_dev {
    int current_state, disconnected;
    struct { struct { int wakeirq; } power; int wake; } dev;
};
struct plat { unsigned long driver_state; };
struct cnss_pci_data {
    struct plat *plat_priv;
    struct mhi_controller *mhi_ctrl;
    struct pci_dev *pci_dev;
    int pci_link_state, pci_link_down_ind, boot_debug_timer, dev_rddm_timer;
    unsigned long mhi_state;
    bool vermeer_m3_reported;
};
static int pm_suspend_target_state, pending, present, save_error;
static int saved, locked, reported, cleared;
#define test_bit(n, v) (*(v) & BIT(n))
#define timer_pending(v) (*(v))
#define atomic_read(v) (*(v))
#define read_lock_irqsave(lock, f) do { (f) = 0; locked++; } while (0)
#define read_unlock_irqrestore(lock, f) do { assert(!(f)); locked--; } while (0)
#define pm_wakeup_pending() pending
#define device_may_wakeup(d) ((d)->wake)
#define pci_dev_is_disconnected(d) ((d)->disconnected)
#define pci_device_is_present(d) (assert(!locked), present)
#define pci_save_state(d) (assert(!locked), saved++, save_error)
#define vermeer_mc_idle_m3(v) ((v) ? reported++ : cleared++)
""" + src[i:j] + r"""
int main(void)
{
    for (int n = 0; n <= 21; ++n) {
        struct plat plat = { BIT(CNSS_FW_READY) };
        struct mhi_controller mhi = { .dev_state = MHI_STATE_M3 };
        struct pci_dev dev = { .dev = { .power.wakeirq = 1, .wake = 1 } };
        struct cnss_pci_data p = { .plat_priv = &plat, .pci_dev = &dev,
            .mhi_ctrl = &mhi, .pci_link_state = PCI_LINK_UP,
            .mhi_state = BIT(CNSS_MHI_SUSPEND) };
        saved = reported = cleared = 0;
        present = n != 1;
        save_error = n == 2 ? -EIO : 0;
        pending = n == 3;
        if (n == 4) mhi.dev_wake = 1;
        if (n == 5) mhi.pending_pkts = 1;
        if (n == 6) mhi.dev_state = 0;
        if (n == 7) p.pci_link_down_ind = 1;
        if (n == 8) dev.current_state = 3;
        if (n == 9) dev.disconnected = 1;
        if (n == 10) p.boot_debug_timer = 1;
        if (n == 11) p.dev_rddm_timer = 1;
        if (n == 12) plat.driver_state = 0;
        if (n >= 13 && n <= 17) plat.driver_state |= BIT(n - 12);
        pm_suspend_target_state = n != 18;
        if (n == 19) dev.dev.wake = 0;
        if (n == 20) dev.dev.power.wakeirq = 0;
        if (n == 21) p.mhi_state = 0;
        int ret = cnss_rc0_suspend_late(&p);
        assert(ret == (n == 1 ? -ENOLINK : n == 2 ? -EIO :
                       n >= 3 && n <= 17 ? -EBUSY : 0));
        assert(!locked && reported == (n == 0) && saved == (n == 0 || n == 2));
        if (p.vermeer_m3_reported) {
            assert(cnss_rc0_m3_idle(&p));
            mhi.dev_wake = 1;
            assert(!cnss_rc0_m3_idle(&p));
            mhi.dev_wake = 0;
            mhi.pending_pkts = 1;
            assert(!cnss_rc0_m3_idle(&p));
            mhi.pending_pkts = 0;
            pending = 1;
            assert(!cnss_rc0_m3_idle(&p));
            pending = 0;
            p.mhi_state = 0;
            assert(!cnss_rc0_m3_idle(&p) && saved == 1 && !locked);
        }
        cnss_rc0_clear_m3(&p);
        cnss_rc0_clear_m3(&p);
        assert(cleared == reported && !p.vermeer_m3_reported);
    }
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


class KiwiNoirq(unittest.TestCase):
    def test_hif_gates(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        start = src.index('static int cnss_pci_suspend_noirq(')
        end = src.index('static int cnss_pci_runtime_suspend(', start)
        run_c(r"""
#include <errno.h>
#include <assert.h>
#include <stddef.h>
struct device { int state_saved; };
#define pci_dev device
struct cnss_wlan_driver {
    int (*suspend_noirq)(struct device *);
    int (*resume_noirq)(struct device *);
};
struct cnss_plat_data { int driver_state, use_pm_domain; };
struct cnss_pci_data {
    struct cnss_plat_data *plat_priv;
    struct cnss_wlan_driver *driver_ops;
    int vermeer_m3_reported, disable_pc, vermeer_rc0, pci_link_down_ind;
    int vermeer_isolated_sleep, default_state, vermeer_skip_m3;
};
static struct cnss_pci_data priv;
static int idle, blocked, marks, calls, saves, powered;
#define to_pci_dev(d) (d)
#define cnss_get_pci_priv(d) (&priv)
#define cnss_is_device_powered_on(p) powered
#define cnss_rc0_m3_idle(p) idle
#define cnss_rc0_isolated_idle(p) idle
#define vermeer_pcie_reset_isolated(p) idle
static int load_image(struct device *d, int saved) { d->state_saved = saved; return 0; }
#define pci_load_saved_state(d, image) load_image(d, !!(image))
#define vermeer_pm_mark(p) (marks++)
#define cnss_rc0_inaccessible(p) ((p)->vermeer_rc0 && (blocked || (p)->pci_link_down_ind))
#define test_bit(n,p) (*(p))
#define pci_save_state(d) (saves++)
static int hif(struct device *d) { calls++; return -EIO; }
""" + src[start:end] + r"""
int main(void)
{
    struct device d = {};
    struct cnss_wlan_driver ops = {hif, hif};
    struct cnss_plat_data plat = { .driver_state = 1 };
    priv.plat_priv = &plat;
    priv.driver_ops = &ops;
    priv.vermeer_rc0 = priv.vermeer_m3_reported = 1;
    assert(!cnss_pci_suspend_noirq(&d) && !cnss_pci_resume_noirq(&d));
    powered = 1;
    priv.vermeer_isolated_sleep = priv.default_state = 1;
    assert(cnss_pci_suspend_noirq(&d) == -EBUSY && !d.state_saved);
    idle = 1;
    assert(!cnss_pci_suspend_noirq(&d) && d.state_saved && !calls);
    idle = 0;
    assert(cnss_pci_resume_noirq(&d) == -ENOLINK && !d.state_saved && !calls);
    priv.vermeer_isolated_sleep = 0;
    assert(cnss_pci_suspend_noirq(&d) == -EBUSY && !marks && !calls && !saves);
    idle = 1;
    assert(cnss_pci_suspend_noirq(&d) == -EIO && marks == 1 && calls == 1);
    blocked = 1;
    assert(cnss_pci_resume_noirq(&d) == -ENOLINK && calls == 1);
    blocked = 0;
    priv.pci_link_down_ind = 1;
    assert(cnss_pci_resume_noirq(&d) == -ENOLINK && calls == 1);
    priv.pci_link_down_ind = 0;
    assert(cnss_pci_resume_noirq(&d) == -EIO && calls == 2 && !saves);
    priv.vermeer_m3_reported = plat.driver_state = 0;
    priv.vermeer_skip_m3 = 1;
    assert(!cnss_pci_suspend_noirq(&d) && saves == 1 && !priv.disable_pc);
    priv.vermeer_skip_m3 = 0;
    assert(!cnss_pci_suspend_noirq(&d) && saves == 1);
    priv.vermeer_m3_reported = 0;
    priv.disable_pc = 1;
    priv.driver_ops = 0;
    assert(!cnss_pci_suspend_noirq(&d) && saves == 2);
    d.state_saved = 1;
    assert(!cnss_pci_suspend_noirq(&d) && saves == 2);
}
""")

    def test_parf_state_and_l1_restore(self):
        root = Path(__file__).resolve().parents[4]
        src = (root / 'drivers/platform/xiaomi/vermeer/pcie-rc0.c').read_text()
        i = src.index('static bool vermeer_rc0_active(')
        j = src.index('static int vermeer_rc0_restore_l1(')
        active = src[i:src.index('\n}', i)+2]
        restore = src[j:src.index('\n}', j)+2]
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
typedef uint32_t u32;
#define U32_MAX UINT32_MAX
#define __iomem
#define GENMASK(h,l) ((1u << ((h)+1)) - (1u << (l)))
#define LTSSM_EN (1u << 8)
#define DW_PCIE_LTSSM_L0 0x11
#define DW_PCIE_LTSSM_L0S 0x12
#define REQ_NOT_ENTR_L1 (1u << 5)
#define PARF_PM_CTRL 0
struct qcom_pcie { u32 *parf; bool suspended, vermeer_l1_restore_pending, vermeer_resume_incomplete; };
static int blocked, clocks, reads, writes, dropped;
#define vermeer_pcie_rc0_blocked() blocked
#define vermeer_pcie_clocks_restored() clocks
#define dev_err_ratelimited(...)
#define readl(reg) (reads++, *(const u32 *)(reg))
static void writel(u32 val, u32 *reg)
{
    if (++writes > dropped) *reg = val;
}
""" + active + '\n' + restore + r"""
int main(void)
{
    for (u32 s = 0; s < 64; s++) {
        assert(!vermeer_rc0_active(s));
        assert(vermeer_rc0_active(LTSSM_EN | s) == (s == 0x11 || s == 0x12));
    }
    assert(!vermeer_rc0_active(U32_MAX));
    u32 val = 0x12340020;
    struct qcom_pcie p = { .parf = &val };
    assert(!vermeer_rc0_restore_l1(&p) && !reads && !writes);
    p.vermeer_l1_restore_pending = true;
    assert(vermeer_rc0_restore_l1(&p) == -ENOLINK && !reads);
    blocked = clocks = 1;
    assert(vermeer_rc0_restore_l1(&p) == -ENOLINK && !reads);
    blocked = 0;
    val = U32_MAX;
    assert(vermeer_rc0_restore_l1(&p) == -EIO && !writes);
    assert(p.vermeer_l1_restore_pending);
    val = 0x12340020;
    dropped = 4;
    assert(vermeer_rc0_restore_l1(&p) == -EIO && writes == 3);
    assert(p.vermeer_l1_restore_pending);
    assert(!vermeer_rc0_restore_l1(&p) && writes == 5 && val == 0x12340000);
    assert(!p.vermeer_l1_restore_pending);
    assert(!vermeer_rc0_restore_l1(&p) && writes == 5);
}
""")
