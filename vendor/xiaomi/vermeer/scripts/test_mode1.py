# SPDX-License-Identifier: GPL-2.0-only
"""Offline checks of the mode 1 retention and Kiwi diagnostic paths."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]
WLAN = ROOT / 'vendor/xiaomi/vermeer/modules/network/wlan'


def run(source):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'check'
        subprocess.run(['cc', '-std=gnu11', '-Wall', '-Werror', '-x', 'c',
                        '-', '-o', exe], input=source, text=True, check=True)
        subprocess.run([exe], check=True)


class Mode1(unittest.TestCase):
    def test_fast_pm_package(self):
        rules = """include vendor/xiaomi/vermeer/build/modules.mk
include drivers/platform/xiaomi/vermeer/Makefile
include vendor/xiaomi/vermeer/modules/network/wlan/platform/cnss2/Makefile
probe:
	@echo $(CFLAGS_pcie-qcom-vermeer.o) $(CFLAGS_pci.o) $(filter VERMEER_KIWI_FAST_PM=1,$(args-platform))
"""
        for debug, flag in [(0, None), (1, None), (1, '0'), (1, '1'), (0, '1'), (1, '2')]:
            args = ['make', '-s', '--no-print-directory', '-f', '-', 'probe',
                    f'VERMEER_DEBUG={debug}']
            if flag is not None:
                args.append(f'VERMEER_KIWI_FAST_PM={flag}')
            proc = subprocess.run(args, cwd=ROOT, input=rules, env={'PATH': '/usr/bin:/bin'},
                                  text=True, capture_output=True)
            if flag == '2' or (not debug and flag == '1'):
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn('VERMEER_KIWI_FAST_PM must be', proc.stderr)
                continue
            self.assertEqual(proc.returncode, 0, proc.stderr)
            expected = ['-DVERMEER_KIWI_FAST_PM=1'] * 2 + ['VERMEER_KIWI_FAST_PM=1']
            self.assertEqual(proc.stdout.split(), expected if debug and flag != '0' else [])

    def test_mode1_ingress(self):
        src = (WLAN / 'qca-wifi-host-cmn/wmi/src/wmi_unified.c').read_text()
        start = src.index('static void vermeer_mode1_rx(')
        helper = src[start:src.index('\n}', start) + 2]
        rx = src[src.index('static void wmi_process_control_rx('):]
        self.assertLess(rx.index('vermeer_mode1_rx('), rx.index('idx == A_ERROR'))
        for twt in (False, True):
            run(('#define WLAN_SUPPORT_TWT 1\n' if twt else '') + r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
enum {
    wmi_pdev_chip_pwr_save_failure_detect_event_id,
    wmi_twt_add_dialog_complete_event_id, wmi_twt_del_dialog_complete_event_id,
    wmi_twt_pause_dialog_complete_event_id, wmi_twt_resume_dialog_complete_event_id,
    wmi_twt_notify_event_id
};
static char msg[96];
#define pr_info_ratelimited(...) snprintf(msg, sizeof(msg), __VA_ARGS__)
""" + helper + r"""
int main(void)
{
    uint32_t events[] = {0x4015, 11, 12, 13, 14, 15};
    vermeer_mode1_rx(events, 0, false);
    vermeer_mode1_rx(events, 0x13001, true);
    assert(!msg[0]);
    vermeer_mode1_rx(events, 0x4015, false);
    assert(strstr(msg, "ingress event=0x4015 handler=0"));
    vermeer_mode1_rx(events, 0x4015, true);
    assert(strstr(msg, "ingress event=0x4015 handler=1"));
    for (int i = 1; i <= 5; i++) {
        msg[0] = 0;
        vermeer_mode1_rx(events, events[i], true);
#ifdef WLAN_SUPPORT_TWT
        assert(strstr(msg, "twt event=") && strstr(msg, "handler=1"));
#else
        assert(!msg[0]);
#endif
    }
}
""")

    def test_retention(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/bootlog.c').read_text()
        header = (ROOT / 'include/linux/vermeer_alt_pstore.h').read_text()
        enum = header[header.index('enum vermeer_pm_phase'):header.index('};') + 2]
        state = src[src.index('#if defined(CONFIG_XIAOMI_VERMEER_DEBUG)'):
                    src.index('/* Called with the mount task')]
        mark = src[src.index('void vermeer_pm_mark('):
                   src.index('EXPORT_SYMBOL_GPL(vermeer_pm_mark)')]
        restore = src[src.index('memcpy_fromio(buf, r->data, len);'):
                      src.index('if (crc32_le(0, buf, len)')]
        init = src[src.index('prev = readl(&retained->phase);'):
                   src.index('if (register_pm_notifier')]
        run(r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint32_t u32;
typedef unsigned char u8;
typedef int atomic_t;
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define VERMEER_KIWI_MODE1 1
#define SZ_256K (256 * 1024)
#define __iomem
#define ATOMIC_INIT(x) (x)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define writel(v, p) (*(p) = (v))
#define readl(p) (*(p))
#define mb() ((void)0)
#define module_param(...)
#define pr_info(...)
#define memcpy_toio memcpy
#define memcpy_fromio memcpy
#define crc32_le(a,b,c) (0U)
""" + enum + '\n' + state + mark + """
static void boot(void)
{
    u32 prev;
""" + init + """
}
int main(void)
{
    static struct vermeer_retained ram;
    static char buf[SZ_256K], input[SZ_256K];
    struct vermeer_retained *r = retained = &ram;
    size_t len = sizeof(r->data);
    assert(!recovering);
    boot();
    assert(!strcmp(previous_pm_state, "markers-zero"));
    assert(!pm_readback_failed);
    vermeer_pm_mark(VERMEER_PM_M3_ENTER);
    boot();
    assert(!strcmp(previous_pm_state, "valid"));
    assert(previous_pm_phase == 3 && previous_pm_confirmed == 3);
    assert(previous_pm_raw == (VERMEER_PM_TAG | 3));
    ram.check.phase_inv ^= 1;
    boot();
    assert(!strcmp(previous_pm_state, "phase-mismatch"));
    ram.check.confirmed = 0;
    boot();
    assert(!strcmp(previous_pm_state, "unconfirmed"));
    ram.phase = 0x1234;
    ram.check.phase_inv = ~ram.phase;
    boot();
    assert(!strcmp(previous_pm_state, "bad-phase"));
    memset(input, 'x', sizeof(input));
    memcpy(r->data, input, len);
    boot();
    assert(!strcmp(previous_pm_state, "legacy-or-bad-cookie"));
""" + restore + """
    assert(!memcmp(buf, input, len));
    input[sizeof(input) - 1] = 'z';
    alt_pstore_backup(input, sizeof(input));
    assert(r->len == sizeof(r->payload));
    assert(r->payload[r->len - 1] == 'z');
    assert(!strcmp(vermeer_pm_validate(r->phase, &r->check), "valid"));
    ram.check.cookie_inv ^= 1;
    vermeer_pm_mark(VERMEER_PM_POST);
    assert(pm_readback_failed && ram.check.confirmed == (VERMEER_PM_TAG | 1));
}
""")

    def test_kiwi_reports(self):
        wmi = WLAN / 'qca-wifi-host-cmn/wmi/src'
        wma = WLAN / 'qcacld-3.0/core/wma'

        def diagnostic(path, marker):
            src = path.read_text()
            pos = src.index(marker)
            return src[src.rindex('#if defined(CONFIG_XIAOMI_VERMEER_DEBUG)', 0, pos):
                       src.index('#endif', pos) + len('#endif')] + '\n'

        tx = (wmi / 'wmi_unified_tlv.c').read_text()
        reports = []
        for cmd in ('WMI_PDEV_SET_PARAM_CMDID', 'WMI_SET_MULTIPLE_PDEV_VDEV_PARAM_CMDID'):
            start = tx.index('#if defined(CONFIG_XIAOMI_VERMEER_DEBUG)',
                             tx.index('   ' + cmd + ');'))
            reports.append(tx[start:tx.index('#endif', start) + len('#endif')] + '\n')
        wake = diagnostic(wmi / 'wmi_unified_pmo_tlv.c', 'KiwiMode1 wake')
        rx = diagnostic(wma / 'src/wma_features.c', 'KiwiMode1 rx')
        gate = (wma / 'inc/wma.h').read_text()
        start = gate.index('#if defined(CONFIG_XIAOMI_VERMEER_DEBUG)', gate.index(
            'static inline bool wma_vdev_is_device_in_low_pwr_mode'))
        gate = gate[start:gate.index('#endif', start) + len('#endif')] + '\n'
        run(r"""
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#define VERMEER_KIWI_MODE1 1
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define QCA_WIFI_KIWI 1
#define READ_ONCE(x) (x)
#define BIT(x) (1U << (x))
#define WMI_PDEV_SET_PARAM_CMDID 0x4003
#define WMI_SET_MULTIPLE_PDEV_VDEV_PARAM_CMDID 0x1d01f
#define WMI_PDEV_AUTO_DETECT_POWER_FAILURE 0x99
#define MLME_PDEV_SETPARAM 0
#define WOW_REASON_CHIP_POWER_FAILURE_DETECT 46
#define WMI_WOW_WAKEUP_HOST_EVENTID 0x13001
#define vermeer_wow_stage(stage,id,result,detail) assert(!strcmp(stage, "wake_reason") && (id)==0x13001 && (result)==wake_info->wake_reason && (detail)==wake_info->vdev_id)
#define wma_wow_wake_reason_str(x) "ordinary"
static char logbuf[160];
#define pr_info(...) snprintf(logbuf, sizeof(logbuf), __VA_ARGS__)
#define pr_info_ratelimited pr_info
static bool check(bool bmps_enabled, bool imps_enabled)
{
    unsigned vdev_id = 2;
    struct { bool in_bmps, in_imps; } state = {bmps_enabled, imps_enabled};
    __typeof__(state) *iface = &state, *wma = &state;
""" + gate + """
}
int main(void)
{
    struct item { unsigned param_id, param_value; } items[] = {{1, 7}, {0x99, 1}};
    struct batch { unsigned param_type; struct item *params; } batch = {0, items};
    struct batch *params = &batch;
    struct item *param = items + 1;
    unsigned index, num = 2, pdev_param = 0x99, vdev_id = 2, bitmap[4] = {0, 2};
    int ret = 5;
    bool enable = true;
    struct info { unsigned vdev_id; int wake_reason; } info = {2, 46}, *wake_info = &info;
    for (int i = 0; i < 4; i++)
        assert(check(i & 1, i & 2) == !!i);
""" + reports[0] + """
    assert(strstr(logbuf, "cmd=0x4003 param=0x99 value=1 ret=5"));
    ret = 0;
""" + reports[1] + """
    assert(strstr(logbuf, "cmd=0x1d01f param=0x99 value=1 ret=0"));
""" + wake + """
    assert(strstr(logbuf, "add=1 bit33=1 ret=0"));
    enable = false;
    bitmap[1] = 1;
""" + wake + """
    assert(strstr(logbuf, "add=0 bit33=0"));
""" + rx + """
    assert(strstr(logbuf, "event=0x13001 vdev=2 reason=46") && strstr(logbuf, "CHIP_POWER_FAILURE_DETECT"));
    info.wake_reason = -1;
""" + rx + """
    assert(strstr(logbuf, "reason=-1 ordinary"));
}
""")

    def test_system_wow_policy_order(self):
        src = (WLAN / 'qca-wifi-host-cmn/wmi/src/wmi_unified_tlv.c').read_text()
        start = src.index('static QDF_STATUS send_wow_enable_cmd_tlv(')
        fn = src[start:src.index('\n}', start) + 2]
        for enabled in (0, 1):
            run(('#define VERMEER_KIWI_MODE1 1\n' if enabled else '') + r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#define QCA_WIFI_KIWI 1
#define CONFIG_XIAOMI_VERMEER_DEBUG 1
#define WMI_WOW_FLAG_SYSTEM_SUSPEND_WOW 32
#define WMI_WOW_FLAG_UNIT_TEST_ENABLE 4
#define WMI_HOST_PDEV_ID_SOC 255
#define WMI_WOW_ENABLE_CMDID 7
#define WOW_IFACE_PAUSE_ENABLED 1
#define WOW_IFACE_PAUSE_DISABLED 0
#define WMITLV_SET_HDR(...)
#define wmi_mtrace(...)
#define wmi_debug(...)
#define pr_info(...)
#define QDF_STATUS_E_NOMEM 8
typedef int QDF_STATUS, wmi_unified_t;
struct wow_cmd_params { int flags, enable, can_suspend_link; };
typedef struct wow_cmd_params wmi_wow_enable_cmd_fixed_param;
typedef struct wow_cmd_params *wmi_buf_t;
static struct wow_cmd_params cmd_storage;
#define pause_iface_config can_suspend_link
static int alloc_fail, policy_error, wow_error, calls, freed;
#define wmi_buf_alloc(handle,len) (alloc_fail ? NULL : &cmd_storage)
#define wmi_buf_data(buf) (buf)
#define wmi_buf_free(buf) do { assert((buf)==&cmd_storage); freed++; } while (0)
#ifdef VERMEER_KIWI_MODE1
enum { wmi_pdev_auto_detect_power_failure=42 };
struct pdev_params { unsigned param_id, param_value; bool is_host_pdev_id; };
static int send_pdev_param_cmd_tlv(int handle, struct pdev_params *p, int id)
{
    assert(handle==9 && id==255 && p->is_host_pdev_id);
    assert(!calls && p->param_id==42 && p->param_value==1);
    calls=1;
    return policy_error;
}
#endif
static int wmi_unified_cmd_send(int h, wmi_buf_t b, int len, int id)
{
    assert(h==9 && b==&cmd_storage && len==sizeof(*b) && id==7);
    calls=calls*10+2;
    return wow_error;
}
""" + fn + """
int main(void)
{
    struct wow_cmd_params param={32,1,1};
    int enabled=""" + str(enabled) + """;
    for (int i=0;i<32;i++) {
        param.flags=(i&1 ? 32:0)|(i&2 ? 4:0);
        param.enable=!(i&4);
        policy_error=i&8;
        wow_error=i&16;
        calls=freed=0;
        int rearm=enabled && (i&7)==1;
        int stop=rearm && policy_error;
        int ret=send_wow_enable_cmd_tlv(9,&param,0);
        assert(ret==(stop ? policy_error : wow_error));
        assert(calls==(stop ? 1 : rearm ? 12 : 2));
        assert(freed==!!ret);
    }
    calls=freed=0;
    alloc_fail=1;
    param=(struct wow_cmd_params){32,1,1};
    assert(send_wow_enable_cmd_tlv(9,&param,0)==8 && !calls && !freed);
}
""")

    def test_kiwi_dump_ownership(self):
        src = (WLAN / 'platform/cnss2/main.c').read_text()
        start = src.index('static int cnss_qcom_elf_dump(')
        fn = src[start:src.index('\n}', start) + 2]
        start = src.index('ret = cnss_qcom_elf_dump(&head, info_v2->ramdump_dev')
        call = src[start:src.index(';', start) + 1]
        run(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
struct device {int unused;};
struct cnss_qcom_dump_segment {void *va; size_t size, da;};
struct list_head {struct cnss_qcom_dump_segment *first;};
#define list_empty(h) (!(h)->first)
#define list_for_each_entry(seg,h,node) for(seg=(h)->first;seg;seg=NULL)
#define __iomem
#define sizeof_elf_hdr(c) 64
#define sizeof_elf_phdr(c) 56
#define init_elf_identification(...)
#define set_ehdr_property(...)
#define set_phdr_property(...)
#define cnss_pr_dbg(...)
#define cnss_pr_err(...)
#define devm_ioremap(...) NULL
#define memcpy_fromio memcpy
#define ELF_CLASS 2
#define GFP_KERNEL 0
#define READ_ONCE(x) (x)
static int oom, waits;
static void *saved;
#define vmalloc(n) (oom ? NULL : malloc(n))
static void dev_coredumpv(struct device *d, void *data, size_t n, int gfp)
{
    assert(n==124 && !saved);
    saved=data;
}
static int cnss_qcom_devcd_dump(struct device *d, void *data, size_t n, int gfp)
{
    waits++;
    free(data);
    return -ETIMEDOUT;
}
""" + fn + """
int main(void)
{
    struct plat {bool pwrseq_managed, kiwi_restarting;} p, *plat_priv=&p;
    struct info {struct device *ramdump_dev;} info={0}, *info_v2=&info;
    char data[]="abc";
    struct cnss_qcom_dump_segment seg={data,4,0};
    struct list_head head={&seg};
    int ret;
    for (int i=0; i<4; i++) {
        p=(struct plat){i&1,i&2};
        """ + call + """
        assert(ret==(i==3 ? 0 : -ETIMEDOUT));
        assert(!!saved==(i==3));
    }
    memset(data,0,4);
    assert(!memcmp((char*)saved+120,"abc",4) && waits==3);
    free(saved);
    saved=NULL;
    oom=1;
    """ + call + """
    assert(ret==-ENOMEM && !saved && waits==3);
    head.first=NULL;
    """ + call + """
    assert(ret==-EINVAL && !saved);
}
""")

    def test_wlan_power_vote(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/pwrctrl.c').read_text()
        cycle = src[src.index('int vermeer_wlan_cycle_power('):]
        run(r"""
#include <assert.h>
#include <errno.h>
struct device { int node; };
struct pci_dev { struct device dev; };
static struct device owner={1}, *wlan_owner=&owner;
static int seq, *wlan_seq=&seq, order, fail, wlan, bt, shared;
#define guard(type) (void)
#define wlan_power_lock seq
#define dev_of_node(d) ((d)->node)
static int pwrseq_power_off(int *s) {
    assert(s==wlan_seq && wlan && order++==0);
    if (fail==1) return -EBUSY;
    wlan=0; shared--; return 0;
}
static void msleep(int ms) {
    assert(ms>=100 && !wlan && shared==bt && order++==1);
}
static int pwrseq_power_on(int *s) {
    assert(s==wlan_seq && order++==2);
    if (fail==2) return -EIO;
    wlan=1; shared++; return 0;
}
""" + cycle + r"""
int main(void) {
    struct pci_dev ep={{2}};
    assert(vermeer_wlan_cycle_power(&ep)==-ENODEV && !order);
    ep.dev.node=1;
    for (bt=0;bt<=1;bt++) {
        for (fail=0;fail<3;fail++) {
            order=0; wlan=1; shared=1+bt;
            int rc=vermeer_wlan_cycle_power(&ep);
            assert(rc==(fail==1?-EBUSY:fail==2?-EIO:0));
            assert(order==(fail==1?1:3));
            assert(wlan==(fail!=2) && shared==bt+wlan);
        }
    }
    wlan_owner=0;
    assert(vermeer_wlan_cycle_power(&ep)==-ENODEV);
}
""")

    def test_rddm_reset_sequence(self):
        pci = (WLAN / 'platform/cnss2/pci.c').read_text()
        host = (ROOT / 'drivers/platform/xiaomi/vermeer/pcie-rc0.c').read_text()
        def ordered(src, start, *steps):
            body = src.split(start, 1)[1].split('\n}', 1)[0]
            for step in steps:
                self.assertIn(step, body)
                body = body.split(step, 1)[1]
        ordered(pci, 'static bool cnss_rc0_restarting(', 'vermeer_rc0',
                'pwrseq_managed', 'kiwi_restarting')
        ordered(pci, 'int cnss_pci_start_mhi(', 'cnss_rc0_boot_gate(pci_priv, false)',
                'CNSS_MHI_INIT', 'cnss_rc0_boot_gate(pci_priv, true)', 'CNSS_MHI_POWER_ON')
        ordered(pci, 'static int cnss_rc0_m3_dump(', 'pm_suspend_in_progress',
                'pm_mutex', 'vermeer_pcie_mhi_begin', 'msecs_to_jiffies(500)',
                'cnss_rc0_rddm_status', 'vermeer_pcie_mhi_end')
        ordered(pci, 'static int cnss_qca6290_ramdump(',
                'cnss_do_elf_ramdump(', 'cnss_pci_power_off_mhi(', 'if (stop_ret)',
                'if (restart)', 'cnss_rc0_restart_wlan(', 'if (stop_ret)',
                'cnss_suspend_pci_link(')
        ordered(pci, 'static int cnss_rc0_restart_wlan(',
                'vermeer_host_stopped', 'pm_runtime_get_if_active', 'pci_dev_trylock',
                'mutex_lock', 'pending_pkts', 'dev_wake', 'CNSS_MHI_POWER_ON',
                'cnss_rc0_stop_dma(', 'if (!ret)', 'vermeer_pcie_restart_wlan(',
                'if (!ret)', 'cnss_rc0_block_mhi_io(priv, false)', 'mutex_unlock',
                'pci_dev_unlock', 'pm_runtime_put_noidle')
        ordered(host, 'static int vermeer_rc0_retrain(', 'if (restart)',
                'PCI_COMMAND_MASTER', 'pci_wait_for_pending_transaction', 'goto assert_reset',
                'assert_reset:', 'smp_store_release', 'gpiod_set_value_cansleep(port->reset, 1)',
                'gpiod_get_value_cansleep(port->reset) != 1', 'readw_poll_timeout',
                'vermeer_wlan_cycle_power', 'if (ret)', 'goto isolate', 'held:',
                'msleep(PCIE_T_PVPERL_MS)', 'gpiod_set_value_cansleep(port->reset, 0)',
                'pci_restore_state', 'PCI_COMMAND_MASTER', 'isolate:')

    def test_restart_failures(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        def function(name):
            start = src.index('static int ' + name + '(')
            return src[start:src.index('\n}', start) + 2]
        run(r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
typedef unsigned short u16;
enum mhi_ee_type { MHI_EE_PBL, RDDM, AMSS };
struct pci_dev { u16 cmd; };
struct mhi_controller { int bhi, bhie, rddm_image, ee; };
struct cnss_dump_data { int nentries; };
struct cnss_ramdump_info_v2 {
    struct cnss_dump_data dump_data;
    struct cnss_dump_seg *dump_data_vaddr;
    bool dump_data_valid;
};
struct cnss_plat_data { struct cnss_ramdump_info_v2 ramdump_info_v2; };
struct cnss_pci_data {
    struct cnss_plat_data *plat_priv;
    struct pci_dev *pci_dev;
    struct mhi_controller *mhi_ctrl;
    bool vermeer_reset_verified, vermeer_rc0, vermeer_host_stopped, vermeer_mhi_stopping;
};
static int restarting, dump, stop, reset, suspend, calls;
#define READ_ONCE(x) (x)
#define cnss_rc0_restarting(x) restarting
#define cnss_do_elf_ramdump(x) (calls++, dump)
#define cnss_pci_clear_dump_info(x) ((void)0)
#define cnss_pr_warn(...)
#define cnss_pr_info(...)
#define cnss_pr_err(...)
#define set_bit(...)
#define test_bit(...) 0
#define cnss_pci_power_off_mhi(x,y) (calls+=10, stop)
#define cnss_rc0_restart_wlan(x) (calls+=100, reset)
#define cnss_suspend_pci_link(x) (calls+=1000, suspend)
#define cnss_pci_deinit_mhi(x) (calls+=10000)
#define cnss_power_off_device(x)
#define cnss_caldb_rddm_reuse(...) ((void)0)
#define cnss_rc0_inaccessible(x) 0
#define pci_is_enabled(x) 1
#define pci_channel_offline(x) 0
#define mhi_get_exec_env(c) ((c)->ee)
#define PCI_COMMAND_MEMORY 2
#define PCI_COMMAND_MASTER 4
#define pci_read_config_word(p,r,v) (*(v)=(p)->cmd,0)
#define pci_set_master(p) ((p)->cmd |= 4)
#define pci_clear_master(p) ((p)->cmd &= ~4)
""" + function('cnss_qca6290_ramdump') + '\n' + function('cnss_rc0_boot_gate') + r"""
int main(void) {
    struct cnss_plat_data plat = {0};
    struct pci_dev dev = {2};
    struct mhi_controller ctrl = {1,1,1,RDDM};
    struct cnss_pci_data p = {&plat,&dev,&ctrl,false,true};
    assert(!cnss_qca6290_ramdump(&p) && !calls);
    restarting = 1;
    stop = -EBUSY;
    assert(cnss_qca6290_ramdump(&p)==-EBUSY && calls==10);
    calls = stop = 0;
    reset = -EIO;
    assert(cnss_qca6290_ramdump(&p)==-EIO && calls==110);
    assert(cnss_rc0_boot_gate(&p,false)==-EIO);
    reset = calls = 0;
    suspend = -EIO;
    assert(cnss_qca6290_ramdump(&p)==-EIO && calls==1110);
    suspend = calls = 0;
    assert(!cnss_qca6290_ramdump(&p) && calls==11110);
    plat.ramdump_info_v2 = (struct cnss_ramdump_info_v2){{1},(void *)&plat,true};
    calls = 0;
    dump = -ENOMEM;
    assert(!cnss_qca6290_ramdump(&p) && calls==11111);
    assert(!cnss_rc0_boot_gate(&p,false) && dev.cmd==2);
    assert(cnss_rc0_boot_gate(&p,true)==-EIO && dev.cmd==2);
    ctrl.ee = AMSS;
    assert(cnss_rc0_boot_gate(&p,true)==-EIO && dev.cmd==2);
    ctrl.ee = MHI_EE_PBL;
    ctrl.rddm_image = 0;
    assert(cnss_rc0_boot_gate(&p,true)==-ENODEV && dev.cmd==2);
    ctrl.rddm_image = 1;
    assert(!cnss_rc0_boot_gate(&p,true) && dev.cmd==6 && !p.vermeer_reset_verified);
}
""")

    def test_suspended_rddm_status(self):
        src = (WLAN / 'platform/cnss2/pci.c').read_text()
        start = src.index('#define KIWI_BHI_EXECENV')
        run(r"""
#include <assert.h>
#include <errno.h>
typedef unsigned int u32;
struct mhi_controller { unsigned long bhi, bhie; };
struct cnss_pci_data { struct mhi_controller *mhi_ctrl; int blocked, stopping; };
#define raw_spin_lock_irqsave(lock,flags) ((flags)=1)
#define raw_spin_unlock_irqrestore(lock,flags) assert(flags)
#define cnss_rc0_inaccessible(p) ((p)->blocked)
#define test_bit(bit,ptr) (priv->stopping)
#define MHI_EE_RDDM 3
static u32 ee, status, reads;
static u32 readl(unsigned long addr) {
    reads++;
    if (addr==0x1028) return ee;
    assert(addr==0x2078);
    return status;
}
""" + src[start:src.index('\n}', start)+2] + r"""
int main(void) {
    struct mhi_controller c = {0x1000,0x2000};
    struct cnss_pci_data p = {&c,1,0};
    assert(cnss_rc0_rddm_status(&p)==-EIO && !reads);
    p.blocked=0; p.stopping=1;
    assert(cnss_rc0_rddm_status(&p)==-EIO && !reads);
    p.stopping=0;
    assert(cnss_rc0_rddm_status(&p)==-EIO && reads==1);
    ee=MHI_EE_RDDM;
    assert(cnss_rc0_rddm_status(&p)==-EINPROGRESS);
    status=0x80001234;
    assert(!cnss_rc0_rddm_status(&p));
    status=0xffffffff;
    assert(cnss_rc0_rddm_status(&p)==-EIO);
}
""")

    def test_diag_wow_records(self):
        src = (WLAN / 'qca-wifi-host-cmn/wmi/src/wmi_unified.c').read_text()
        i = src.index('static void vermeer_diag_wow(')
        run(r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <endian.h>
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint8_t u8;
static u32 get_unaligned_le32(const u8 *p) {
    u32 v; memcpy(&v,p,4); return le32toh(v);
}
static u32 calls, last, val, tails;
static u64 stamp;
#define trace_vermeer_wmi(s,q,id,v,t) do { \
    if (!strcmp(s,"fw_tail")) { assert((v)>0 && (v)<=28); tails++; } \
    else { calls++; last=id; val=v; stamp=t; } \
} while (0)
""" + src[i:src.index('\n}', i) + 2] + r"""
int main(void) {
    u32 b[20] = { [13]=htole32(0x7000000), htole32(7),
        htole32(25634u<<16|4), htole32(0xdeadbeef),
        htole32(0x7000000), htole32(10), htole32(28362u<<16) };
    for (unsigned n=0;n<68;n++) vermeer_diag_wow((u8 *)b,n,123);
    assert(!calls && tails==15);
    vermeer_diag_wow((u8 *)b,68,123);
    assert(calls==1 && last==25634 && !val && stamp==130);
    vermeer_diag_wow((u8 *)b,sizeof(b),123);
    assert(calls==3 && last==28362 && !val && stamp==133);
    b[15]=htole32(22296u<<16|4); b[16]=htole32(9);
    vermeer_diag_wow((u8 *)b,68,123);
    assert(calls==4 && val==9);
    b[15]=htole32(22296u<<16|8);
    vermeer_diag_wow((u8 *)b,sizeof(b),123);
    assert(calls==4 && tails==16);
    b[13]=0;
    vermeer_diag_wow((u8 *)b,sizeof(b),123);
    assert(calls==4 && tails==17);
}
""")
