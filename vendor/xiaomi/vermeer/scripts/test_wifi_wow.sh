#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the board policy and MHI timeout restoration without a radio.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
bin=$(mktemp)
trap 'rm -f -- "$bin"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <linux/if_ether.h>
#include <endian.h>
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#if __BYTE_ORDER == __LITTLE_ENDIAN
#define htons(x) __builtin_bswap16(x)
#else
#define htons(x) (x)
#endif
#define ether_addr_copy(d, s) memcpy(d, s, ETH_ALEN)
struct channel { int band; };
struct cfg80211_chan_def { struct channel *chan; int width; };
struct ieee80211_vif {
        struct { bool assoc; u8 ap_addr[6]; } cfg;
        struct { struct { struct cfg80211_chan_def oper; } chanreq; } bss_conf;
        bool p2p, mld;
        u8 addr[6];
        int type, offload_flags;
};
#define ieee80211_vif_is_mld(vif) ((vif)->mld)
#define NL80211_BAND_5GHZ 1
#define NL80211_CHAN_WIDTH_160 160
#define HZ 100
static unsigned long jiffies = 10;
#define CONFIG_XIAOMI_VERMEER
#define WLAN_REASON_4WAY_HANDSHAKE_TIMEOUT 15
#define wiphy_dev(wiphy) (&radio)
#define ether_addr_equal(a, b) (!memcmp(a, b, ETH_ALEN))
#define min_t(t, a, b) ((a) < (b) ? (a) : (b))
#define time_before(a, b) ((long)((a) - (b)) < 0)
enum { IEEE80211_CONN_MODE_HE, IEEE80211_CONN_MODE_EHT };
#define IEEE80211_CONN_BW_LIMIT_80 80
struct ieee80211_conn_settings { int mode, bw_limit; };
struct cfg80211_bss { struct channel *channel; u8 bssid[6]; };
struct device { bool matched, wake; int hold; };
#define NL80211_IFTYPE_STATION 2
#define IEEE80211_OFFLOAD_ENCAP_ENABLED 1
#define vermeer_wifi_is_wcn7850(dev) ((dev)->matched)
#define device_may_wakeup(dev) ((dev)->wake)
#define pm_wakeup_event(dev, ms) ((dev)->hold = (ms))
#define EXPORT_SYMBOL_GPL(name)
struct cfg80211_wowlan { bool magic_pkt, nd_config; int n_patterns; };
struct cfg80211_pkt_pattern { const u8 *mask, *pattern; int pattern_len, pkt_offset; };
C
sed -n '/^static bool vermeer_wifi_station(/,/^EXPORT_SYMBOL_GPL(vermeer_wifi_assoc_wake)/p' drivers/platform/xiaomi/vermeer/wifi.c
sed -n '/^struct vermeer_wifi_retry {/,/^};/p' include/linux/vermeer_wifi.h
sed -n '/^void vermeer_wifi_handshake_timeout(/,/^}/p' drivers/platform/xiaomi/vermeer/wifi.c
cat <<'C'
static struct device radio = { .matched = true };
struct ieee80211_sub_if_data {
        struct ieee80211_vif vif;
        struct { struct { struct vermeer_wifi_retry vermeer_retry; } mgd; } u;
        struct { struct { struct { struct ieee80211_conn_settings conn; } mgd; } u; } deflink;
};
C
sed -n '/^static void ieee80211_record_handshake_timeout(/,/^static void ieee80211_rx_mgmt_deauth(/{ /^static void ieee80211_rx_mgmt_deauth(/!p; }' net/mac80211/mlme.c
sed -n '/^bool vermeer_wifi_keep_pno(/,/^}/p' drivers/platform/xiaomi/vermeer/wifi.c
sed -n '/^int vermeer_wifi_sta_patterns(/,/^}/p' drivers/platform/xiaomi/vermeer/wifi.c
cat <<'C'
static void test_handshake_retry(void)
{
        struct channel channel = { NL80211_BAND_5GHZ };
        struct cfg80211_bss bss = { &channel, {2,1,2,3,4,5} };
        struct ieee80211_sub_if_data sta = { .vif.type = NL80211_IFTYPE_STATION };
        struct ieee80211_conn_settings conn = { IEEE80211_CONN_MODE_EHT, 160 };
        struct cfg80211_chan_def *oper = &sta.vif.bss_conf.chanreq.oper;

        ether_addr_copy(sta.vif.cfg.ap_addr, bss.bssid);
        sta.deflink.u.mgd.conn = conn;
        oper->chan = &channel;
        oper->width = 80;
        ieee80211_record_handshake_timeout(&sta, 15);
        oper->width = 160;
        ieee80211_record_handshake_timeout(&sta, 3);
        sta.vif.mld = true;
        ieee80211_record_handshake_timeout(&sta, 15);
        sta.vif.mld = false;
        assert(!sta.u.mgd.vermeer_retry.expires);
        ieee80211_record_handshake_timeout(&sta, 15);
        bss.bssid[5]++;
        ieee80211_limit_retry_mode(&sta, &bss, &conn);
        assert(conn.mode == IEEE80211_CONN_MODE_EHT && conn.bw_limit == 160);
        bss.bssid[5]--;
        ieee80211_limit_retry_mode(&sta, &bss, &conn);
        assert(conn.mode == IEEE80211_CONN_MODE_HE && conn.bw_limit == 80);
        jiffies += 120 * HZ;
        conn = sta.deflink.u.mgd.conn;
        ieee80211_limit_retry_mode(&sta, &bss, &conn);
        assert(conn.mode == IEEE80211_CONN_MODE_EHT && conn.bw_limit == 160);
}

static bool matches(struct cfg80211_pkt_pattern *p, struct ethhdr *packet)
{
        assert(p->pattern_len == ETH_HLEN && !p->pkt_offset);
        for (int i = 0; i < ETH_HLEN; i++)
                if ((p->mask[i / 8] & (1 << (i % 8))) &&
                    p->pattern[i] != ((u8 *)packet)[i])
                        return false;
        return true;
}

#define IS_ENABLED(x) 1
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define ATH12K_HW_WCN7850_HW20 1
enum ath12k_mhi_state { SUSPEND, RESUME };
struct mhi_controller { u32 timeout_ms; };
struct base { int hw_rev; };
struct ath12k_pci { struct mhi_controller *mhi_ctrl; struct base *ab; };
static struct mhi_controller ath12k_mhi_config_wcn7850 = {2000};
static bool board;
#define of_machine_is_compatible(x) board
static int ath12k_mhi_set_state(struct ath12k_pci *ap, enum ath12k_mhi_state state)
{
        assert(ap->mhi_ctrl->timeout_ms == (board && ap->ab->hw_rev ? 2000 : 90000));
        return state == SUSPEND ? -5 : 0;
}
C
sed -n '/^static int ath12k_mhi_pm(/,/^}/p' drivers/net/wireless/ath/ath12k/mhi.c
cat <<'C'
#include <stddef.h>
#include <errno.h>
#define container_of(p, t, field) ((t *)((char *)(p) - offsetof(t, field)))
#define cmpxchg(p, o, n) __sync_val_compare_and_swap(p, o, n)
enum { NOTIFY_DONE, NOTIFY_OK, NETEVENT_NEIGH_UPDATE, AF_INET6, NTF_ROUTER = 128,
       NUD_FAILED = 32 };
struct wiphy { int queued; };
struct wiphy_work { int pending; };
struct wireless_dev { struct wiphy *wiphy; };
struct net_device { struct wireless_dev *ieee80211_ptr; };
struct neigh_table { int family; };
struct neighbour { struct net_device *dev; struct neigh_table *tbl; int flags, nud_state, dead; };
struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); };
static int registration, registered;
#define netdev_info(...) ((void)0)
#define lockdep_assert_wiphy(w) ((void)0)
#define register_netevent_notifier(nb) (registered = !registration, registration)
#define unregister_netevent_notifier(nb) (registered = 0)
#define wiphy_work_queue(w, work) ((w)->queued++, (work)->pending = 1)
#define wiphy_work_cancel(w, work) do { assert(!registered); (work)->pending = 0; } while (0)
C
sed -n '/^struct vermeer_wifi_monitor {/,/^};/p' include/linux/vermeer_wifi.h
sed -n '/^static int vermeer_wifi_neigh_event(/,/^EXPORT_SYMBOL_GPL(vermeer_wifi_monitor_stop)/p' drivers/platform/xiaomi/vermeer/wifi.c
cat <<'C'
static void test_router_monitor(void)
{
        struct wiphy w = {};
        struct wireless_dev wd = { &w };
        struct net_device dev = { &wd }, other = {};
        struct neigh_table tbl = { AF_INET6 };
        struct neighbour n = { &other, &tbl, NTF_ROUTER, NUD_FAILED };
        struct wiphy_work work = {};
        struct vermeer_wifi_monitor mon = {};

        registration = -1;
        vermeer_wifi_monitor_start(&mon, &dev, &work);
        assert(!mon.netdev && !registered);
        registration = 0;
        jiffies = ~0UL - HZ;
        vermeer_wifi_monitor_start(&mon, &dev, &work);
        assert(registered);
#define update() mon.nb.notifier_call(&mon.nb, NETEVENT_NEIGH_UPDATE, &n)
        assert(!mon.nb.notifier_call(&mon.nb, 0, NULL));
        assert(!update());
        n.dev = &dev;
        tbl.family = 0;
        assert(!update());
        tbl.family = AF_INET6;
        n.flags = 0;
        assert(!update());
        n.flags = NTF_ROUTER;
        n.nud_state = 0;
        assert(!update() && !w.queued);
        n.nud_state = NUD_FAILED;
        n.dead = 1;
        assert(!update());
        n.dead = 0;
        radio.wake = true;
        assert(update() && w.queued == 1 && radio.hold == 1000);
        radio.wake = false;
        radio.hold = 0;
        jiffies += 60 * HZ - 1;
        assert(!update());
        jiffies++;
        assert(update() && w.queued == 2 && !radio.hold);
        vermeer_wifi_monitor_stop(&mon);
        assert(!registered && !work.pending && !mon.netdev);
        vermeer_wifi_monitor_start(&mon, &dev, &work);
        assert(update());
        vermeer_wifi_monitor_stop(&mon);
#undef update
}

#define WOW_REASON_CSA_EVENT 1
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
struct mock_vif { struct ieee80211_vif *vif; };
struct mock_link { bool is_created, is_up; struct mock_vif *ahvif; };
struct mock_base { struct device *dev; struct mock_link *link; };
#define ath12k_mac_get_arvif_by_vdev_id(ab, id) ((ab)->link)
static void csa_event(struct mock_base *ab, unsigned int id)
{
        struct { unsigned int vdev_id; } arg = {id};
        struct mock_link *arvif;

        switch (WOW_REASON_CSA_EVENT) {
C
sed -n '/case WOW_REASON_CSA_EVENT:/,/case WOW_REASON_AP_ASSOC_LOST:/{ /case WOW_REASON_AP_ASSOC_LOST:/!p; }' drivers/net/wireless/ath/ath12k/wmi.c
cat <<'C'
        }
}
static void test_csa(void)
{
        struct ieee80211_vif sta = { .type = NL80211_IFTYPE_STATION };
        struct mock_vif vif = { &sta };
        struct mock_link link = { true, false, &vif };
        struct device dev = { true, true };
        struct mock_base ab = { &dev, &link };

        csa_event(&ab, 0);
        link.is_up = true;
        csa_event(&ab, 64);
        sta.p2p = true;
        csa_event(&ab, 0);
        assert(!dev.hold);
        sta.p2p = false;
        csa_event(&ab, 0);
        assert(dev.hold == 4500);
}

struct ath12k { struct base *ab; };
struct ath12k_hw { struct ath12k *ar; };
struct ieee80211_hw { struct ath12k_hw *ah; };
#define ath12k_hw_to_ah(hw) ((hw)->ah)
#define ath12k_ah_to_ar(ah, i) ((ah)->ar)
#define ath12k_warn(...) ((void)0)
#define test_bit(...) 0
#define test_and_set_bit(...) 0
#define queue_work(...) (resets++)
static int resets, pos;
static char fail_at, undo_fail, calls[32];
static int step(char c)
{
        calls[pos++] = c;
        calls[pos] = 0;
        return c == fail_at ? -EBUSY : c == undo_fail ? -EIO : 0;
}
#define ath12k_wow_cleanup(ar) step('c')
#define ath12k_wow_set_wakeups(ar, wow) step('W')
#define ath12k_wow_protocol_offload(ar, enable) step((enable) ? 'P' : 'p')
#define ath12k_mac_wait_tx_complete(ar) step('T')
#define ath12k_wow_set_hw_filter(ar) step('F')
#define ath12k_wow_clear_hw_filter(ar) step('f')
#define WMI_STA_KEEPALIVE_INTERVAL_DEFAULT 30
#define WMI_STA_KEEPALIVE_INTERVAL_DISABLE 0
#define ath12k_wow_set_keepalive(ar, method, interval) step((interval) ? 'K' : 'k')
#define ath12k_wow_enable(ar) step('E')
#define ath12k_hif_irq_disable(ar) ((void)0)
#define ath12k_hif_ce_irq_disable(ar) ((void)0)
#define ath12k_hif_irq_enable(ar) ((void)0)
#define ath12k_hif_ce_irq_enable(ar) ((void)0)
#define ath12k_hif_suspend(ar) step('S')
#define ath12k_wow_wakeup(ar) step('A')
#define ath12k_wow_nlo_cleanup(ar) step('n')
C
sed -n '/^int ath12k_wow_op_suspend(/,/^}/p' drivers/net/wireless/ath/ath12k/wow.c
cat <<'C'
static void test_rollback(void)
{
        struct base ab = {1};
        struct ath12k ar = {&ab};
        struct ath12k_hw ah = {&ar};
        struct ieee80211_hw hw = {&ah};
        const char *cases[] = {"cWnc", "cWPpnc", "cWPTpnc", "cWPTFfpnc",
                               "cWPTFKkfpnc", "cWPTFKEkfpnc", "cWPTFKESAkfpnc"};

        board = true;
        for (int i = 0; i < ARRAY_SIZE(cases); i++) {
                pos = 0;
                fail_at = "WPTFKES"[i];
                assert(ath12k_wow_op_suspend(&hw, NULL) == -EBUSY);
                assert(!strcmp(calls, cases[i]) && !resets);
        }
        pos = 0;
        fail_at = 'K';
        undo_fail = 'f';
        assert(ath12k_wow_op_suspend(&hw, NULL) == -EIO);
        assert(!strcmp(calls, cases[4]) && resets == 1);
        board = false;
        pos = 0;
        assert(ath12k_wow_op_suspend(&hw, NULL) == 1);
        assert(!strcmp(calls, "cWPTFKfpc") && resets == 1);
}

int main(void)
{
        struct ieee80211_vif vif = { .cfg.assoc = true, .addr = {2,1,2,3,4,5} };
        struct cfg80211_wowlan wow = { .magic_pkt = true };
        struct cfg80211_pkt_pattern p[2];
        struct ethhdr frames[2] = {}, packet = { .h_source = {2,9,8,7,6,5} };
        struct mhi_controller ctrl = {90000};
        struct base ab = {1};
        struct ath12k_pci ap = {&ctrl, &ab};

        test_handshake_retry();
        test_router_monitor();
        test_csa();
        test_rollback();
        assert(vermeer_wifi_sta_patterns(&vif, &wow, p, frames, 1) == 0);
#define filters() vermeer_wifi_sta_patterns(&vif, &wow, p, frames, 2)
        assert(filters() == 2);
        for (int i = 0; i < 2; i++) {
                memcpy(packet.h_dest, vif.addr, ETH_ALEN);
                packet.h_proto = htons(i ? ETH_P_IPV6 : ETH_P_IP);
                assert(matches(&p[i], &packet) && !matches(&p[!i], &packet));
                packet.h_dest[5]++;
                assert(!matches(&p[i], &packet));
                memset(packet.h_dest, 0xff, ETH_ALEN);
                assert(!matches(&p[i], &packet));
                packet.h_dest[0] = 0x33;
                assert(!matches(&p[i], &packet));
                memcpy(packet.h_dest, vif.addr, ETH_ALEN);
                packet.h_proto = htons(ETH_P_ARP);
                assert(!matches(&p[i], &packet));
        }
        wow.n_patterns = 1;
        assert(!filters());
        wow.n_patterns = 0;
        wow.magic_pkt = false;
        assert(!filters());
        wow.magic_pkt = true;
        vif.p2p = true;
        assert(!filters());
        vif.p2p = false;
        vif.cfg.assoc = false;
        assert(!filters());

        for (int i = 0; i < 16; i++) {
                struct device dev = { .matched = i & 1, .wake = i & 2 };
                wow.magic_pkt = i & 4;
                wow.nd_config = i & 8;
                assert(vermeer_wifi_keep_pno(&dev, &wow) == (i == 7));
                vif.type = (i & 4) ? NL80211_IFTYPE_STATION : 3;
                vif.p2p = i & 8;
                vif.offload_flags = 3;
                vermeer_wifi_sta_tx(&dev, &vif);
                vermeer_wifi_assoc_wake(&dev, &vif);
                assert(vif.offload_flags == ((i == 5 || i == 7) ? 2 : 3));
                assert(dev.hold == (i == 7 ? 4500 : 0));
        }

        for (int i = 0; i < 4; i++) {
                board = i & 1;
                ab.hw_rev = i >> 1;
                assert(ath12k_mhi_pm(&ap, SUSPEND) == -5 && ctrl.timeout_ms == 90000);
                assert(!ath12k_mhi_pm(&ap, RESUME) && ctrl.timeout_ms == 90000);
        }
}
C
} | "${HOSTCC:-cc}" -Wall -Werror -x c - -o "$bin"
"$bin"
echo 'Vermeer WoWLAN and MHI tests passed'
