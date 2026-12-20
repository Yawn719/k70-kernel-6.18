# SPDX-License-Identifier: GPL-2.0-only
"""Drive WCN7850 scan events while the cleanup worker is blocked on wiphy."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ATH = Path(__file__).resolve().parents[4] / 'drivers/net/wireless/ath/ath12k'


class WifiScanTest(unittest.TestCase):
    def test_terminal_event_before_started(self):
        mac = (ATH / 'mac.c').read_text()
        wmi = (ATH / 'wmi.c').read_text()
        i = wmi.index('case WMI_SCAN_EVENT_DEQUEUED:', wmi.index('static void ath12k_scan_event('))
        dequeued = wmi[i:wmi.index('case WMI_SCAN_EVENT_PREEMPTED:', i)]
        i = mac.index('static int ath12k_start_scan(')
        start = mac[i:mac.index('int ath12k_mac_get_fw_stats(', i)]
        code = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
enum { ATH12K_SCAN_IDLE, ATH12K_SCAN_STARTING, ATH12K_SCAN_RUNNING };
enum { WMI_SCAN_EVENT_DEQUEUED };
struct ath12k_wmi_scan_req_arg { int event; };
struct ath12k_base { bool dev; };
struct ath12k {
    struct ath12k_base *ab;
    struct { int started, completed, state; bool is_roc; } scan;
};
static int stops;
#define HZ 100
#define IS_ENABLED(x) 1
#define vermeer_wifi_is_wcn7850(x) (x)
#define lockdep_assert_wiphy(x) ((void)0)
#define complete(x) (*(x) = 1)
#define completion_done(x) (*(x))
#define wait_for_completion_timeout(x,t) (*(x))
#define spin_lock_bh(x) ((void)0)
#define spin_unlock_bh(x) ((void)0)
#define ath12k_warn(...) ((void)0)
#define ath12k_scan_stop(ar) (++stops, 0)
#define __ath12k_mac_scan_finish(ar) complete(&(ar)->scan.completed)
static int ath12k_wmi_send_scan_start_cmd(struct ath12k *ar, struct ath12k_wmi_scan_req_arg *arg)
{
    struct ath12k_base *ab = ar->ab;
    switch (arg->event) {
''' + dequeued + r'''
    case 1:
        complete(&ar->scan.started);
        complete(&ar->scan.completed);
        break;
    case 2:
        ar->scan.state = ATH12K_SCAN_RUNNING;
        complete(&ar->scan.started);
        break;
    }
    return 0;
}
''' + start + r'''
int main(void)
{
    for (int i = 0; i < 6; i++) {
        struct ath12k_base ab = { i != 4 };
        struct ath12k ar = { .ab = &ab, .scan.state = ATH12K_SCAN_STARTING,
                             .scan.is_roc = i == 5 };
        struct ath12k_wmi_scan_req_arg arg = { i < 4 ? i : 0 };
        stops = 0;
        int rc = ath12k_start_scan(&ar, &arg);
        assert(rc == (i < 2 ? -EINVAL : i == 2 ? 0 : -ETIMEDOUT));
        assert(stops == (i >= 3));
    }
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'scan'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)
