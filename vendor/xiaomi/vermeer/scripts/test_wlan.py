# SPDX-License-Identifier: GPL-2.0-only
"""Run both Vermeer loader entry points without touching a device."""
import ctypes
from pathlib import Path
import struct
import subprocess
import unittest

from pack_vendor_boot import FDT

import wlan

BASE = '#!/vendor/bin/sh\necho baseline-ready\nsetprop vendor.all.modules.ready 1\n'


def setprop(dtb, path, name, value):
    node = FDT.fdt_path_offset(dtb, path.encode())
    if node < 0:
        raise ValueError(path)
    buf = ctypes.create_string_buffer(dtb, len(dtb) + 4096)
    data = struct.pack('>I', int(value, 16))
    if (FDT.fdt_open_into(dtb, buf, len(buf)) or
            FDT.fdt_setprop(buf, node, name.encode(), data, len(data)) or
            FDT.fdt_pack(buf)):
        raise ValueError(name)
    return buf.raw[:struct.unpack_from('>I', buf.raw, 4)[0]]


class WlanStartup(unittest.TestCase):
    def test_split_loader(self):
        loader, rc = wlan.configure_loader(BASE, '')
        self.assertIn('disabled\n    oneshot', rc)
        self.assertIn('on property:vendor.all.modules.ready=1\n    start vendor.vermeer-wlan', rc)
        self.assertIn('/vendor/bin/vendor_modprobe.sh vermeer-wlan', rc)
        script = loader.replace('setprop ', ': ').replace('/vendor/bin/insmod', 'echo load')
        self.assertEqual(subprocess.check_output(['sh', '-c', script, 'sh'], text=True),
                         'baseline-ready\n')
        cmd = ['sh', '-c', script, 'sh', 'vermeer-wlan']
        log = subprocess.check_output(cmd, text=True)
        self.assertNotIn('baseline-ready', log)
        self.assertEqual([Path(line).stem for line in log.splitlines() if line.startswith('load ')],
                         list(wlan.NAMES))
        recovery = loader.replace('/skyward/vermeer-boot/busybox insmod', 'echo load')
        path = '/second_stage_resources/vermeer-fstab/mnt/vendor_modprobe.sh'
        self.assertEqual(subprocess.check_output(['sh', '-c', recovery, path, 'vermeer-wlan'],
                                                 text=True), log)
        cmd[2] = loader.replace('/vendor/bin/insmod', 'false')
        result = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(result.returncode, 1)
        self.assertNotIn('loading cnss2', result.stdout)
        self.assertNotIn('baseline-ready', result.stdout)

    def test_kiwi_insmod_failure(self):
        script = wlan.configure_loader(BASE, '')[0].replace('/vendor/bin/insmod', 'insert')
        script = """
insert() {
    case "$1" in
        */kiwi_v2.ko) echo 'No such device' >&2; return 19 ;;
    esac
}
""" + script
        result = subprocess.run(['sh', '-c', script, 'sh', 'vermeer-wlan'],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 19)
        self.assertIn('failed to load kiwi_v2 (exit 19): No such device', result.stderr)
        self.assertNotIn('baseline-ready', result.stdout)

    def test_late_requires_both_properties(self):
        loader, rc = wlan.configure_loader(BASE, '', 'late')
        self.assertEqual(loader, wlan.configure_loader(BASE, '')[0])
        self.assertIn('on property:vendor.all.modules.ready=1 && property:sys.boot_completed=1\n'
                      '    start vendor.vermeer-wlan', rc)
        self.assertEqual(rc.count('start vendor.vermeer-wlan'), 1)

    def test_android_off_keeps_recovery_entry(self):
        loader, rc = wlan.configure_loader(BASE, 'stock', 'off')
        self.assertEqual(rc, 'stock')
        self.assertEqual(loader, wlan.configure_loader(BASE, 'stock', 'ready')[0])
        with self.assertRaisesRegex(ValueError, 'WLAN_LOAD'):
            wlan.configure_loader(BASE, '', 'invalid')

    def test_unexpected_input(self):
        for script, rc in [(BASE + wlan.LOADER, ''), (BASE, wlan.SERVICE),
                           (wlan.HEADER, ''), ('', '')]:
            with self.assertRaises(ValueError):
                wlan.configure_loader(script, rc)

    def test_kiwi_board_contract(self):
        from verify_boot import verify_wlan

        root = Path(__file__).resolve().parents[4]
        dtb = (root / 'vermeer-assets/vermeer.dtb').read_bytes()
        config = dict.fromkeys(('CONFIG_CFG80211', 'CONFIG_MHI_BUS', 'CONFIG_QRTR_MHI',
                                'CONFIG_QCOM_QMI_HELPERS', 'CONFIG_PCI_PWRCTRL_PWRSEQ',
                                'CONFIG_XIAOMI_VERMEER_PCIE', 'CONFIG_QCOM_AOSS_QMP',
                                'CONFIG_DMA_CMA', 'CONFIG_BOOT_CONFIG'), 'y')
        verify_wlan(dtb, config)
        with self.assertRaisesRegex(ValueError, 'competing'):
            verify_wlan(dtb, dict(config, CONFIG_ATH12K='m'))
        with self.assertRaisesRegex(ValueError, 'QRTR_MHI'):
            verify_wlan(dtb, dict(config, CONFIG_QRTR_MHI='n'))
        with self.assertRaisesRegex(ValueError, 'compatible'):
            verify_wlan(dtb.replace(b'qcom,cnss-kiwi', b'qcom,cnss-test'), config)

        for option in ('CONFIG_QCOM_AOSS_QMP', 'CONFIG_DMA_CMA', 'CONFIG_BOOT_CONFIG'):
            with self.assertRaisesRegex(ValueError, option[7:]):
                verify_wlan(dtb, {**config, option: 'n'})
        for path, name, value in (
                ('/cnss', 'power-ctrl-mode', '0'),
                ('/cnss', 'qcom,wlan-ramdump-dynamic', '420000'),
                ('/cnss', 'qcom,qmp', '70b9'),
                ('/soc/pcie@1c00000/pcie@0/wifi@0', 'memory-region', '8d'),
                ('/reserved-memory/cnss-wlan-region', 'size', '0')):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, name):
                verify_wlan(setprop(dtb, path, name, value), config)

    def test_vermeer_wlan_firmware(self):
        from tempfile import TemporaryDirectory

        root = Path(__file__).resolve().parents[4]
        src = (root / 'drivers/platform/xiaomi/vermeer/wlan.c').read_text()
        body = src[src.index('static int __init'):src.index('device_initcall(')]
        code = r"""
#include <assert.h>
#include <errno.h>
#include <string.h>
#define __init
#define pr_warn(...) ((void)0)
struct property { const char *name, *value; int length; };
struct device_node { int refs; } node;
static const char *sku, *hwc;
static int machine = 1, present = 1, count, fail;
#define of_machine_is_compatible(s) (machine && !strcmp(s, "xiaomi,vermeer"))
static const char *xbc_find_value(const char *key, void *unused)
{
    if (!strcmp(key, "androidboot.hardware.sku")) return sku;
    assert(!strcmp(key, "androidboot.hwc"));
    return hwc;
}
static struct device_node *of_find_compatible_node(void *a, void *b, const char *s)
{
    assert(!strcmp(s, "qcom,cnss-kiwi"));
    if (!present) return NULL;
    node.refs++;
    return &node;
}
static void of_node_put(struct device_node *n) { n->refs--; }
static int of_add_property(struct device_node *n, struct property *p)
{
    assert(n->refs == 1);
    assert(!strcmp(p->name, count ? "xiaomi,regdb-name" : "bdf-names"));
    assert(!strcmp(p->value, count ? "regdb_xiaomi.bin" : "bd_n11.elf"));
    assert(p->length == strlen(p->value) + 1);
    if (fail == count + 1) return -EEXIST;
    count++;
    return 0;
}
static void of_remove_property(struct device_node *n, struct property *p)
{
    assert(count == 1 && !strcmp(p->name, "bdf-names"));
    count--;
}
""" + body + r"""
int main(void)
{
    hwc = "CN";
    assert(!vermeer_wlan_init() && !count);
    sku = "other";
    assert(!vermeer_wlan_init() && !count);
    sku = "vermeer";
    hwc = NULL;
    assert(!vermeer_wlan_init() && !count);
    hwc = "GLOBAL";
    assert(!vermeer_wlan_init() && !count);
    hwc = "CN";
    machine = 0;
    assert(!vermeer_wlan_init() && !count);
    machine = 1;
    present = 0;
    assert(!vermeer_wlan_init() && !count);
    present = 1;
    for (fail = 2; fail; fail--)
        assert(vermeer_wlan_init() == -EEXIST && !count && !node.refs);
    assert(!vermeer_wlan_init() && count == 2 && !node.refs);
}
"""
        with TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'wlan-firmware'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_cnss_rddm_reason(self):
        from tempfile import TemporaryDirectory

        base = Path(__file__).resolve().parents[1] / 'modules/wlan/platform/cnss2'
        src = (base / 'pci.c').read_text()
        header = (base / 'pci.h').read_text()
        structs = header[header.index('struct rddm_table_info {'):
                         header.index('static inline void cnss_set_pci_priv(')]
        body = src[src.index('static void cnss_mhi_dump_sfr('):
                   src.index('void cnss_pci_controller_set_base(')]
        code = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
struct mhi_buf { void *buf; size_t len; };
struct image_info { struct mhi_buf *mhi_buf; unsigned entries; };
struct controller { struct image_info *rddm_image; };
struct cnss_pci_data { struct controller *mhi_ctrl; };
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
static char logbuf[256];
#define cnss_pr_err(fmt, reason) strcpy(logbuf, reason)
""" + structs + body + r"""
int main(void)
{
    struct rddm_header h = { .header_size = 8 + 2 * sizeof(struct rddm_table_info) };
    char data[300];
    struct mhi_buf seg[] = {{&h, h.header_size}, {"xxab", 4}, {data, sizeof(data)}, {NULL, 64}};
    struct image_info image = {seg, 4};
    struct controller ctrl = {&image};
    struct cnss_pci_data pci = {&ctrl};
    memset(data, 'c', sizeof(data));
    strcpy(h.table_info[1].file_name, "Q6-SFR.bin");
    h.table_info[0].size = 2;
    h.table_info[1].size = 5;
    cnss_mhi_dump_sfr(&pci);
    assert(!strcmp(logbuf, "abccc"));
    h.table_info[0].size = 4;
    h.table_info[1].size = 300;
    cnss_mhi_dump_sfr(&pci);
    assert(strlen(logbuf) == 255 && logbuf[0] == 'c');
    logbuf[0] = 0;
    h.table_info[0].size = 304;
    cnss_mhi_dump_sfr(&pci);
    assert(!logbuf[0]);
    h.table_info[0].size = UINT64_MAX;
    cnss_mhi_dump_sfr(&pci);
    assert(!logbuf[0]);
    h.table_info[0].size = 0;
    h.header_size = 1;
    cnss_mhi_dump_sfr(&pci);
    assert(!logbuf[0]);
}
"""
        with TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'cnss-rddm'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_cnss_module_registration(self):
        from tempfile import TemporaryDirectory

        src = (Path(__file__).resolve().parents[1] / 'modules/wlan/platform/cnss2/main.c').read_text()
        body = src[src.index('static int __init cnss_initialize('):src.index('module_init(cnss_initialize)')]
        self.assertEqual(src.count('cnss_genl_exit();'), 1)
        code = r"""
#include <assert.h>
#include <errno.h>
#include <string.h>
#define __init
#define __exit
static int failure;
static char events[16];
static void record(char c) { events[strlen(events)] = c; }
#define cnss_check_compatible_node() (failure != 1)
#define cnss_init_plat_env_count() record('C')
#define cnss_debug_init() (record('D'), failure == 2 ? -ENOMEM : 0)
#define platform_driver_register(drv) (record('P'), failure == 3 ? -EIO : 0)
#define cnss_genl_init() (record('G'), failure == 4 ? -EBUSY : 0)
#define cnss_genl_exit() record('g')
#define platform_driver_unregister(drv) record('p')
#define cnss_debug_deinit() record('d')
""" + body + r"""
int main(void)
{
    const char *expected[] = {"CDPGgpd", "", "CD", "CDPd", "CDPGpd"};
    int result[] = {0, -ENODEV, -ENOMEM, -EIO, -EBUSY};
    for (failure = 0; failure < 5; failure++) {
        memset(events, 0, sizeof(events));
        assert(cnss_initialize() == result[failure]);
        if (!failure) cnss_exit();
        assert(!strcmp(events, expected[failure]));
    }
}
"""
        with TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'cnss-init'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_skyward_waits_for_firmware(self):
        from tempfile import TemporaryDirectory

        script = (Path(__file__).resolve().parents[1] / 'recovery/vermeer-skyward.sh').read_text()
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            for prefix in ('/skyward/', '/vendor/', '/second_stage_resources/'):
                script = script.replace(prefix, '.' + prefix)
            entry = root / 'entry'
            entry.write_text(script.replace('/system/bin/sh', '/bin/sh').replace('sleep 0.2', ':'))
            assets = root / 'second_stage_resources/vermeer-fstab/mnt'
            (assets / 'wlan_modules').mkdir(parents=True)
            (assets / 'wlan_modules/kiwi_v2.ko').touch()
            (assets / 'vendor_modprobe.sh').write_text('echo "$1"\n')
            busybox = root / 'skyward/vermeer-boot/busybox'
            busybox.parent.mkdir(parents=True)
            busybox.touch(mode=0o755)
            cmd = ['sh', entry, 'wlan']
            self.assertEqual(subprocess.run(cmd, cwd=root).returncode, 1)
            (root / 'vendor/firmware_mnt/image/kiwi').mkdir(parents=True)
            self.assertEqual(subprocess.check_output(cmd, cwd=root, text=True), 'vermeer-wlan\n')
