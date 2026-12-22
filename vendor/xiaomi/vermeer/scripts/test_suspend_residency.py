# SPDX-License-Identifier: GPL-2.0-only
import unittest

from suspend_residency import analyze, summarize, TICKS_PER_MS


class ResidencyTests(unittest.TestCase):
    def test_per_domain_windows_and_reset(self):
        lines = [
            '[ 1] K70PM(pre_suspend): AOSD=1/10ms gpu=3/80ms adsp=1/1ms counter=19200',
            'unrelated log',
            '[ 2] K70PM(post_suspend): AOSD=2/95ms gpu=3/180ms adsp=0/0ms counter=1939200',
            'K70PM(pre_suspend): AOSD=2/95ms gpu=3/180ms counter=3840000',
            'K70PM(post_suspend): AOSD=3/145ms gpu=4/999ms counter=7680000',
        ]
        pairs, dropped, totals = summarize(lines)
        self.assertEqual((pairs, dropped), (2, 0))
        self.assertEqual(totals, {'AOSD': (2, 2, 135, 300 * TICKS_PER_MS),
                                  'gpu': (1, 0, 100, 100 * TICKS_PER_MS)})

    def test_truncation_retries_and_reversed_counter(self):
        pre = 'K70PM(pre_suspend): gpu=1/0ms counter=100'
        post = 'K70PM(post_suspend): gpu=2/1ms counter=19300'
        self.assertEqual(summarize([post, pre, pre, post, pre])[:2], (1, 3))
        self.assertFalse(summarize([pre, post[:-4]])[2])
        self.assertFalse(summarize([pre, 'K70PM(pre_suspend):', post])[2])

    def test_probe_is_not_a_suspend_attempt(self):
        probe = 'K70PM(probe): aosd=0/0ms counter=19200'
        self.assertEqual(summarize([probe]), (0, 0, {}))

    def test_vermeer_aoss_layout(self):
        from pathlib import Path
        import subprocess
        import tempfile

        root = Path(__file__).resolve().parents[4]
        source = (root / 'drivers/platform/xiaomi/vermeer/suspend.c').read_text()
        start = source.index('void vermeer_sleep_offsets(')
        helper = source[start:source.index('\n}', start) + 2]
        test = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef uint32_t u32;
typedef uint64_t resource_size_t;
#define __iomem
#define pr_info(...) ((void)0)
#define IS_ALIGNED(n,a) (!((n) % (a)))
static bool vermeer = true;
#define of_machine_is_compatible(name) vermeer
static u32 ram[256];
static u32 readl(void *p)
{
    assert((uintptr_t)p >= (uintptr_t)ram);
    assert((uintptr_t)p <= (uintptr_t)&ram[255]);
    return *(u32 *)p;
}
""" + helper + r"""
static void check(size_t size, size_t s, size_t d)
{
    size_t soc = 0x48, ddr = 0xb8;
    vermeer_sleep_offsets(ram, 0xc3f0000, size, &soc, &ddr);
    assert(soc == s && ddr == d);
}
int main(void)
{
    ram[1] = 0x80;
    ram[7] = 0x100;
    check(sizeof(ram), 0x48, 0xb8);
    ram[32] = 0x64736f61;
    ram[40] = 0x64737863;
    ram[48] = 0x20726464;
    ram[64] = 0xa1157a75;
    ram[65] = 20;
    check(sizeof(ram), 0x80, 0x100);
    ram[1] |= 0xc3f0000;
    ram[7] |= 0xc3f0000;
    check(sizeof(ram), 0x80, 0x100);
    ram[1] |= 0x80000000;
    ram[7] |= 0x80000000;
    check(sizeof(ram), 0x48, 0xb8);
    ram[1] = 0x80;
    ram[7] = 0x100;
    check(0x100, 0x48, 0xb8);
    vermeer = false;
    check(sizeof(ram), 0x48, 0xb8);
    vermeer = true;
    ram[65] = 21;
    check(sizeof(ram), 0x80, 0xb8);
    ram[65] = 12;
    ram[40] = 0;
    check(sizeof(ram), 0x48, 0x100);
    ram[1] = UINT32_MAX - 7;
    ram[7] = 0x3f8;
    check(sizeof(ram), 0x48, 0xb8);
    ram[1] = 0x81;
    ram[7] = 0x101;
    check(sizeof(ram), 0x48, 0xb8);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'test'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=test, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_abort_and_sleep_votes(self):
        lines = [
            'PM: Pending Wakeup Sources: qcom_rx_wakelock',
            'Abort: Pending Wakeup Sources: qcom_rx_wakelock [timerfd]',
            'Abort: Device alarmtimer.0.auto failed to suspend: error -16',
            'K70RPMH(post): b:MC0=0x600e429a',
            'K70RPMH(in_susp#7): b:MC0=0x600e429a b:SH0=0x600e429a',
            'K70RPMH(in_susp#9): b:MC0=0x40000001 b:SH0=0x60000000',
        ]
        self.assertEqual(analyze(lines)[1], dict(rx_aborts=1, alarm_busy=1,
                                               rpmh_samples=2, MC0_nonzero=1, SH0_nonzero=1,
                                               **{'vote MC0 X=57 Y=666': 1,
                                                  'vote SH0 X=57 Y=666': 1}))

    def test_minimum_votes_and_direct_clocks(self):
        _, stats = analyze([
            'K70RPMH(in_susp#1): b:MC0=0x60000001 b:SH0=0x20000001 b:CN0=0x60000004',
            'K70RPMH(in_susp#2): b:MC0=0x20000001 b:SN0=0x20000001oops',
            'K70XO: refs=1 incomplete=0',
            'K70XO: gcc_pcie_0_aux_clk direct=2 boot_hold=0',
        ])
        self.assertEqual(stats['vote MC0 X=0 Y=1'], 2)
        self.assertEqual(stats['vote SH0 X=0 Y=1'], 1)
        self.assertEqual(stats['vote CN0 X=0 Y=4'], 1)
        self.assertEqual(stats['SN0_nonzero'], 0)
        self.assertEqual(stats['K70XO: gcc_pcie_0_aux_clk direct=2 boot_hold=0'], 1)

    def test_independent_ddr_modes(self):
        (_, _, totals), stats = analyze([
            'K70PM(pre_suspend): ddr=0/0ms lpmd4=3/4ticks lpmd3=2/3ticks counter=1',
            'K70PM(post_suspend): ddr=0/0ms lpmd4=5/9ticks lpmd3=1/1ticks counter=19201',
            'K70PM(pre_suspend): lpmd4=1/1ticks lpmd4=2/2ticks counter=19202',
            'K70PM(post_suspend): lpmd4=5/9ticks counter=38402',
        ])
        self.assertEqual(totals['ddr'], (1, 0, 0, 19200))
        self.assertEqual(stats, dict(lpmd4_windows=1, lpmd4_entries=2, lpmd4_ticks=5))

    def test_usb_readback_and_apss_rollback(self):
        ok = 'K70USB: unplug role=0 hs_valid=0 ss_present=0 l2=1'
        timeout = 'K70USB: unplug role=2 hs_valid=0 ss_present=0 l2=0'
        (_, _, totals), stats = analyze([
            'K70PM(pre_suspend): apss=7/132899ms ddr=0/0ms counter=19200',
            'K70USB: released unplugged gadget VBUS for s2idle',
            ok, timeout, 'port-1 HS-PHY not in L2',
            'K70PM(post_suspend): apss=8/76237ms ddr=0/0ms counter=38400',
        ])
        self.assertEqual(stats, {ok: 1, timeout: 1, 'invalid apss': 1, 'usb_l2_warnings': 1})
        self.assertEqual(totals, {'ddr': (1, 0, 0, 19200)})
