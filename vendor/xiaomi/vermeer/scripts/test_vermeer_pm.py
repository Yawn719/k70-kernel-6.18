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

    def test_retained_phases(self):
        src = (ROOT / 'drivers/platform/xiaomi/vermeer/suspend.c').read_text()
        helper = src[src.index('#define VERMEER_PM_MAGIC'):src.index('static void vermeer_suspend_resume')]
        test = r"""
#include <assert.h>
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
    seconds_now = 233;
    vermeer_pm_save(page, 17);
    seconds_now++;
    vermeer_pm_save(page, 16);
    memset(page, 0xff, 128); /* damaged legacy ring cursors */
    assert(vermeer_pm_previous(page, 28, &code, &seconds));
    assert(code == 16 && seconds == 234);
    assert(!vermeer_pm_previous(page, 28, &code, &seconds));

    vermeer_pm_save(page, 17);
    vermeer_pm_save(page, 16);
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
