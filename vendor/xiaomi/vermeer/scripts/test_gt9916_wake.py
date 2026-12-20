# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the GT9916 OS4 gesture ABI and the suspend/reset ordering."""
from pathlib import Path
import subprocess
import tempfile
import unittest

SOURCE = (Path(__file__).resolve().parents[4] /
          'drivers/input/touchscreen/goodix_berlin_core.c').read_text()


def section(first, last):
    start = SOURCE.index(first)
    return SOURCE[start:SOURCE.index(last, start)]


class GoodixWakeTest(unittest.TestCase):
    def test_latched_gesture(self):
        code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16, __le16;
typedef uint32_t u32;
typedef int32_t s32;
#define BIT(x) (1U << (x))
#define GOODIX_BERLIN_CHECKSUM_SIZE 2
#define get_unaligned_le16(x) ((x)[0] | ((x)[1] << 8))
#define GOODIX_BTN_INFO_FOD 99
#define KEY_GOTO 354
#define KEY_WAKEUP 143
'''
        code += section('#define GOODIX_BERLIN_GESTURE_EVENT', '#define GOODIX_BERLIN_POINT_TYPE_MASK')
        code += section('struct goodix_berlin_header {', 'struct goodix_berlin_event {')
        code += section('static bool goodix_berlin_checksum_valid(', '\n}')
        code += r'''
}
struct goodix_berlin_core { int xt_mode_cur[64]; u8 gesture_mask; };
static u8 packet[8];
static int last, keys, wake, syncs, press, fail_read;
#define regmap_raw_read(map,addr,p,n) (memcpy(p, packet, n), fail_read)
#define pm_wakeup_event(d,ms) (wake = (ms))
#define input_report_key(d,k,v) do { last = k; keys++; } while (0)
#define input_sync(d) (syncs++)
#define goodix_update_fod_press(cd,d,x,y) (press = (d))
static int goodix_cmd(struct goodix_berlin_core *cd, int op, int a, int b, int n)
{
    assert(op == 0xa6 && a == 0xff && b == 0xcf && n == 6);
    return 0;
}
'''
        code += section('static u8 goodix_gesture_mask(', 'static irqreturn_t goodix_berlin_irq(')
        code += r'''
static void send(struct goodix_berlin_core *cd, u8 type)
{
    packet[0] = 0x20;
    packet[2] = 0xcc;
    packet[4] = type;
    int sum = packet[0] + packet[2] + packet[4];
    packet[6] = sum;
    packet[7] = sum >> 8;
    last = keys = wake = syncs = 0;
    goodix_resume_gesture(cd);
}
int main(void)
{
    struct goodix_berlin_core cd = {};
    assert(sizeof(struct goodix_berlin_header) == 8);
    cd.xt_mode_cur[16] = 1;
    assert(!goodix_gesture_mask(&cd));
    cd.xt_mode_cur[10] = 3;
    cd.gesture_mask = goodix_gesture_mask(&cd);
    assert(cd.gesture_mask == 5 && !goodix_enter_gesture(&cd, cd.gesture_mask));
    send(&cd, 0x4c);
    assert(keys == 2 && last == 354 && syncs == 2 && wake == 1000);
    send(&cd, 0xcc);
    assert(!keys && !wake);
    send(&cd, 0x46);
    assert(keys == 1 && press && last == 99);
    send(&cd, 0x55);
    assert(!press && syncs == 1);
    send(&cd, 0xff);
    assert(!keys && !wake);
    packet[4] = 0x4c;
    goodix_resume_gesture(&cd);
    assert(!keys && !wake);
    fail_read = 1;
    send(&cd, 0x4c);
    assert(!keys && !wake);
    cd.xt_mode_cur[17] = 1;
    assert(goodix_gesture_mask(&cd) == 4);
    cd.xt_mode_cur[14] = 1;
    assert(goodix_gesture_mask(&cd) == 6);
    cd.xt_mode_cur[17] = 2;
    assert(!goodix_gesture_mask(&cd));
    cd.xt_mode_cur[17] = cd.xt_mode_cur[10] = cd.xt_mode_cur[14] = 0;
    cd.xt_mode_cur[11] = 1;
    assert(goodix_gesture_mask(&cd) == 1);
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'gesture'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_drain_before_reset(self):
        resume = section('static int goodix_berlin_resume(', 'EXPORT_GPL_SIMPLE_DEV_PM_OPS')
        self.assertLess(resume.index('disable_irq(cd->irq)'), resume.index('goodix_resume_gesture(cd)'))
        self.assertLess(resume.index('goodix_resume_gesture(cd)'), resume.index('gpiod_set_value'))
        irq = section('static irqreturn_t goodix_berlin_irq(', 'static int goodix_berlin_input_dev_config(')
        self.assertLess(irq.index('if (cd->gesture_mask)'), irq.index('regmap_raw_read('))
