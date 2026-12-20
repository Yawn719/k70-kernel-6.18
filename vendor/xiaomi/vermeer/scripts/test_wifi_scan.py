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
        i = mac.index('static int ath12k_scan_stop(')
        stop = mac[i:mac.index('static void ath12k_scan_abort(', i)]
        i = mac.index('static int ath12k_start_scan(')
        start = mac[i:mac.index('int ath12k_mac_get_fw_stats(', i)]
        code = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
enum { ATH12K_SCAN_IDLE, ATH12K_SCAN_STARTING, ATH12K_SCAN_RUNNING, ATH12K_SCAN_ABORTING };
enum { WMI_SCAN_EVENT_DEQUEUED };
#define WLAN_SCAN_CANCEL_SINGLE 1
#define ATH12K_SCAN_ID 0xa000
struct ath12k_wmi_scan_req_arg { int event, scan_req_id, vdev_id, scan_id; };
struct ath12k_wmi_scan_cancel_arg { int req_type, requester, vdev_id, scan_id, pdev_id; };
struct pdev { int pdev_id; };
struct ath12k_base {
    bool dev;
    unsigned long dev_flags;
    int reset_work;
    int *workqueue_aux;
};
struct ath12k {
    struct ath12k_base *ab;
    struct pdev *pdev;
    struct { int started, completed, state; bool is_roc; } scan;
};
static int stops;
static int stop_result;
#define HZ 100
#define ATH12K_FLAG_UNREGISTERING 0
#define ATH12K_FLAG_RECOVERY 1
#define IS_ENABLED(x) 1
#define vermeer_wifi_is_wcn7850(x) (x)
#define lockdep_assert_wiphy(x) ((void)0)
#define complete(x) (*(x) = 1)
#define completion_done(x) (*(x))
#define wait_for_completion_timeout(x,t) (*(x))
#define spin_lock_bh(x) ((void)0)
#define spin_unlock_bh(x) ((void)0)
#define ath12k_warn(...) ((void)0)
#define test_bit(bit, flags) !!(*(flags) & (1UL << (bit)))
static bool test_and_set_bit(int bit, unsigned long *flags)
{
    bool old = test_bit(bit, flags);
    *flags |= 1UL << bit;
    return old;
}
#define __ath12k_mac_scan_finish(ar) complete(&(ar)->scan.completed)
static void queue_work(int *queue, int *work)
{
    (*work)++;
}
static int ath12k_wmi_send_scan_stop_cmd(struct ath12k *ar,
                                         struct ath12k_wmi_scan_cancel_arg *arg)
{
    stops++;
    if (ar->ab->dev && !ar->scan.is_roc) {
        assert(ar->scan.state == ATH12K_SCAN_ABORTING);
        assert(arg->requester == 1 && arg->vdev_id == 7 && arg->scan_id == ATH12K_SCAN_ID);
    } else {
        assert(!arg->requester && !arg->vdev_id);
    }
    if (!stop_result)
        complete(&ar->scan.completed);
    return stop_result == -ENOMEM ? -ENOMEM : 0;
}
''' + stop + r'''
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
    struct pdev pdev = {0};
    struct ath12k_base ab = { .dev = true };
    struct ath12k ar = { .ab = &ab, .pdev = &pdev, .scan.state = ATH12K_SCAN_STARTING };
    struct ath12k_wmi_scan_req_arg arg = { .scan_req_id = 1, .vdev_id = 7,
                                           .scan_id = ATH12K_SCAN_ID };
    assert(ath12k_start_scan(&ar, &arg) == -EINVAL);
    ar.scan.started = ar.scan.completed = 0;
    arg.event = 1;
    assert(ath12k_start_scan(&ar, &arg) == -EINVAL);
    ar.scan.started = ar.scan.completed = 0;
    arg.event = 2;
    assert(!ath12k_start_scan(&ar, &arg));
    assert(!stops && !ab.reset_work);

    arg.event = 3;
    const int results[] = { 0, -ENOMEM, -ETIMEDOUT };
    for (int i = 0; i < 3; i++) {
        stop_result = results[i];
        for (int flags = 0; flags < 16; flags++) {
            ab.dev = flags & 1;
            ab.dev_flags = flags >> 2;
            ab.reset_work = 0;
            ar.scan.is_roc = flags & 2;
            ar.scan.started = ar.scan.completed = stops = 0;
            ar.scan.state = ATH12K_SCAN_STARTING;
            assert(ath12k_start_scan(&ar, &arg) == -ETIMEDOUT);
            assert(stops == 1 && ar.scan.completed);
            assert(ab.reset_work == (flags == 1 && stop_result == -ETIMEDOUT));
        }
    }
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'scan'
            subprocess.run(['cc', '-Wall', '-Werror', '-x', 'c', '-', '-o', exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)
