# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the WCN7850 scheduled scan callbacks without a radio."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ATH = Path(__file__).resolve().parents[4] / "drivers/net/wireless/ath/ath12k"


def function(source, name):
    start = source.index("static " + name + "(")
    return source[start:source.index("\n}", start) + 2] + "\n"


class PnoTest(unittest.TestCase):
    def test_scan_lifetime(self):
        mac = (ATH / "mac.c").read_text()
        wmi = (ATH / "wmi.c").read_text()
        code = r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32, __le32;
typedef uint16_t u16;
struct wiphy { int max_sched_scan_reqs; };
struct wiphy_work { int delay; };
struct ieee80211_hw { struct wiphy *wiphy; };
struct ath12k_hw { struct ath12k *radio; };
struct ath12k_base { int dev; };
struct ath12k {
    struct ath12k_base *ab;
    bool nlo_enabled;
    struct {
        u32 sched_vdev_plus_one;
        bool match_pending;
        struct { struct wiphy_work work; } match_work;
    } wow;
};
struct ath12k_link_vif {
    struct ath12k *ar;
    u32 vdev_id;
    bool is_up, is_started, is_created;
};
struct ath12k_vif { int links_map; struct ath12k_link_vif deflink; };
struct ieee80211_vif {
    int type;
    bool mld, p2p;
    struct { bool assoc; } cfg;
    struct ath12k_vif priv;
};
struct cfg80211_sched_scan_request { int ie_len; };
struct ieee80211_scan_ies;
struct wmi_tlv { u32 header; unsigned char value[]; };
struct sk_buff { u32 len; void *data; };
static struct wiphy phy = {1};
static struct ieee80211_hw radio = {&phy};
static struct ath12k_base base = {1};
static struct ath12k ar0 = {&base};
static struct ath12k_hw group = {&ar0};
static int error, create_error, created, removed, results, holds;
#define ath12k_hw_to_ah(hw) (&group)
#define ath12k_ah_to_ar(ah,i) ((ah)->radio)
#define ath12k_vif_to_ahvif(v) (&(v)->priv)
#define ath12k_ar_to_hw(ar) (&radio)
#define ieee80211_vif_is_mld(v) ((v)->mld)
#define NL80211_IFTYPE_STATION 2
#define lockdep_assert_wiphy(x) ((void)(x))
#define spin_lock_bh(x) ((void)0)
#define spin_unlock_bh(x) ((void)0)
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
#define IS_ENABLED(x) 0
#define ath12k_info(...) ((void)0)
#define ath12k_mac_get_ar_by_vdev_id(ab,id) (&ar0)
#define vermeer_wifi_is_wcn7850(dev) ((dev) != 0)
#define device_may_wakeup(dev) ((dev) == 1)
#define pm_wakeup_event(dev,ms) do { assert((ms) == 4500); holds++; } while (0)
#define HZ 100
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define wiphy_delayed_work_queue(w,d,n) ((d)->work.delay = (n))
#define wiphy_delayed_work_cancel(w,d) ((d)->work.delay = -1)
#define ieee80211_sched_scan_results(hw) (results++)
#define WMI_TLV_TAG 16
#define WMI_TLV_LEN 0
#define WMI_TAG_NLO_EVENT 99
#define le32_get_bits(x,s) (((x) >> (s)) & 65535)
static u32 get_unaligned_le32(const void *ptr) { u32 v; memcpy(&v, ptr, 4); return v; }
#define ath12k_mac_assign_link_vif(ah,v,i) (&(v)->priv.deflink)
static int ath12k_mac_vdev_create(struct ath12k *ar, struct ath12k_link_vif *v)
{
    created++;
    v->ar = ar;
    v->is_created = !create_error;
    return create_error;
}
#define ath12k_mac_remove_link_interface(hw,v) (removed++)
#define ath12k_mac_unassign_link_vif(v) memset(v, 0, sizeof(*(v)))
#define ath12k_wow_sched_scan(a,i,r) (error)
"""
        for name in ("void ath12k_mac_nlo_results", "void ath12k_mac_clear_sched_scan",
                     "int ath12k_mac_op_sched_scan_start", "int ath12k_mac_op_sched_scan_stop"):
            code += function(mac, name)
        for name in ("void ath12k_wmi_report_nlo", "void ath12k_wmi_event_nlo"):
            code += function(wmi, name)
        code += r"""
#define start() ath12k_mac_op_sched_scan_start(&radio, &v, &req, NULL)
#define stop() ath12k_mac_op_sched_scan_stop(&radio, &v)
#define event(m) ath12k_wmi_event_nlo(&base, &skb, (m))
#define finish() ath12k_mac_nlo_results(&phy, &ar0.wow.match_work.work)
int main(void)
{
    struct ieee80211_vif v = {.type = 2};
    struct cfg80211_sched_scan_request req = {0};
    u32 tlv[] = {(99 << 16) | 4, 0};
    struct sk_buff skb = {sizeof(tlv), tlv};
    struct ath12k_link_vif *link = &v.priv.deflink;
    for (int i = 1; i < 32; ++i) {
        phy.max_sched_scan_reqs = !(i & 1);
        v.p2p = i & 2; v.mld = i & 4; v.cfg.assoc = i & 8; req.ie_len = i & 16;
        assert(start() == -EOPNOTSUPP && !created);
    }
    phy.max_sched_scan_reqs = 1;
    v.p2p = v.mld = v.cfg.assoc = false; req.ie_len = 0;
    create_error = -ENOMEM;
    assert(start() == -ENOMEM && !link->is_created);
    create_error = 0; error = -EINVAL;
    assert(start() == -EINVAL && removed == 1 && !ar0.wow.sched_vdev_plus_one);
    error = 0;
    assert(!start() && ar0.wow.sched_vdev_plus_one == 1 && created == 3);
    assert(start() == -EBUSY);
    for (skb.len = 0; skb.len < sizeof(tlv); ++skb.len)
        event(true);
    tlv[0]--; event(true); tlv[0]++;
    tlv[1] = 64; event(true); tlv[1] = 1; event(true);
    tlv[1] = 0; event(false);
    assert(!holds && !ar0.wow.match_pending);
    event(true); event(true);
    assert(holds == 1 && ar0.wow.match_work.work.delay == HZ);
    event(false);
    assert(ar0.wow.match_work.work.delay == 0);
    finish(); finish();
    assert(results == 1);
    event(true); error = -EBUSY;
    assert(stop() == -EBUSY && ar0.wow.match_pending);
    error = 0;
    assert(!stop() && ar0.wow.match_work.work.delay == -1);
    event(true); finish();
    assert(results == 1 && !ar0.wow.sched_vdev_plus_one);
    /* A disconnected vdev retained by chanctx must not be recreated. */
    v.priv.links_map = 1;
    link->vdev_id = 7; link->is_started = true;
    assert(start() == -EBUSY);
    link->is_started = false;
    assert(!start() && created == 3 && ar0.wow.sched_vdev_plus_one == 8);
    tlv[1] = 7; base.dev = 2;
    event(true); finish();
    assert(results == 2 && holds == 2 && !stop() && removed == 1);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "pno"
            subprocess.run([os.environ.get("HOSTCC", "cc"), "-Wall", "-Werror",
                            "-x", "c", "-", "-o", exe], input=code, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_android_scan_plans(self):
        wow = (ATH / "wow.c").read_text()
        start = wow.index("static int\nath12k_wow_pno_check_and_convert(")
        convert = wow[start:wow.index("\n}", start) + 2]
        code = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
#define ETH_ALEN 6
#define MSEC_PER_SEC 1000
#define WMI_PNO_MAX_SUPP_NETWORKS 16
#define WMI_PNO_MAX_NETW_CHANNELS_EX 60
#define WMI_ACTIVE_MAX_CHANNEL_TIME 40
#define WMI_PASSIVE_MAX_CHANNEL_TIME 110
#define NL80211_SCAN_FLAG_RANDOM_ADDR 8
#define BCAST_HIDDEN 2
struct ath12k;
struct ssid { u8 ssid_len, ssid[32]; };
struct channel { int center_freq; };
struct cfg80211_sched_scan_request {
    int n_match_sets, n_channels, n_ssids, n_scan_plans, flags, delay;
    struct { struct ssid ssid; int rssi_thold; } match_sets[2];
    struct ssid ssids[1];
    struct channel *channels[1];
    struct { int interval, iterations; } scan_plans[2];
    u8 mac_addr[6], mac_addr_mask[6];
};
struct wmi_pno_scan_req_arg {
    u8 enable, vdev_id, uc_networks_count, fast_scan_max_cycles;
    u32 fast_scan_period, slow_scan_period, delay_start_time;
    int enable_pno_scan_randomization, active_max_time, passive_max_time;
    bool do_passive_scan;
    u8 mac_addr[6], mac_addr_mask[6];
    struct {
        struct ssid ssid;
        int authentication, encryption, bcast_nw_type, channel_count;
        int rssi_threshold, channels[1];
    } a_networks[2];
};
""" + convert + r"""
int main(void)
{
    struct channel chan = {5220};
    struct cfg80211_sched_scan_request req = {
        .n_channels = 1, .channels = {&chan}, .n_ssids = 1,
        .n_match_sets = 2, .match_sets = {{{3,"one"},-70},{{3,"two"},-75}},
        .n_scan_plans = 2, .scan_plans = {{20,3},{120,0}},
        .flags = 8, .mac_addr = {2}, .mac_addr_mask = {3},
    };
    struct wmi_pno_scan_req_arg p = {0};
#define convert() ath12k_wow_pno_check_and_convert(NULL, 7, &req, &p)
    assert(!convert() && p.enable && p.vdev_id == 7 && !p.do_passive_scan);
    assert(p.fast_scan_period == 20000 && p.fast_scan_max_cycles == 3);
    assert(p.slow_scan_period == 120000 && p.enable_pno_scan_randomization);
    assert(p.mac_addr[0] == 2 && p.mac_addr_mask[0] == 3);
    assert(p.a_networks[1].channels[0] == 5220 && p.a_networks[1].rssi_threshold == -75);
    req.n_scan_plans = 1; req.n_ssids = 0;
    assert(!convert() && p.do_passive_scan && p.slow_scan_period == 20000);
    req.n_scan_plans = 0;
    assert(convert() == -EINVAL);
    req.n_scan_plans = 2; req.n_channels = 61;
    assert(convert() == -EINVAL);
    req.n_channels = 1; req.n_match_sets = 0;
    assert(convert() == -EINVAL);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "plans"
            subprocess.run([os.environ.get("HOSTCC", "cc"), "-Wall", "-Werror",
                            "-x", "c", "-", "-o", exe], input=code, text=True, check=True)
            subprocess.run([exe], check=True)
