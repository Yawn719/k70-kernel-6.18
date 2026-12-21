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
struct device { bool matched, wake; int hold; bool pci; struct { bool wakeirq; } power; };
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
enum ath12k_mhi_state { SUSPEND, RESUME, ATH12K_MHI_INIT,
                        ATH12K_MHI_POWER_ON, ATH12K_MHI_DEINIT };
#define MHI_TIMEOUT_DEFAULT_MS 90000
static int boot_fail, deinits;
struct mhi_controller { u32 timeout_ms; };
struct base { int hw_rev; struct device *dev; };
struct ath12k_pci { struct mhi_controller *mhi_ctrl; struct base *ab; };
static struct mhi_controller ath12k_mhi_config_wcn7850 = {2000};
static bool board;
#define of_machine_is_compatible(x) board
static int ath12k_mhi_set_state(struct ath12k_pci *ap, enum ath12k_mhi_state state)
{
        if (state >= ATH12K_MHI_INIT) {
                assert(ap->mhi_ctrl->timeout_ms == 90000);
                deinits += state == ATH12K_MHI_DEINIT;
                return state == boot_fail ? -5 : 0;
        }
        assert(ap->mhi_ctrl->timeout_ms == (board && ap->ab->hw_rev ? 2000 : 90000));
        return state == SUSPEND ? -5 : 0;
}
C
sed -n '/^int ath12k_mhi_start(/,/^}/p' drivers/net/wireless/ath/ath12k/mhi.c
sed -n '/^static int ath12k_mhi_pm(/,/^}/p' drivers/net/wireless/ath/ath12k/mhi.c
cat <<'C'
#include <stddef.h>
#include <errno.h>
#define container_of(p, t, field) ((t *)((char *)(p) - offsetof(t, field)))
#define cmpxchg(p, o, n) __sync_val_compare_and_swap(p, o, n)
enum { NOTIFY_DONE, NOTIFY_OK, NETEVENT_NEIGH_UPDATE, AF_INET, AF_INET6, NTF_ROUTER = 128,
       NUD_FAILED = 32 };
typedef unsigned long long u64;
#define __aligned(n) __attribute__((aligned(n)))
#define xchg(p, v) __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)
#define neigh_ha_snapshot(dst, n, dev) ether_addr_copy(dst, (n)->ha)
#define is_valid_ether_addr(a) (ether_addr_to_u64(a) && !((a)[0] & 1))
static u64 ether_addr_to_u64(const u8 *a)
{
        u64 v = 0;
        memcpy(&v, a, ETH_ALEN);
        return v;
}
struct wiphy { int queued, flags; };
struct wiphy_work { int pending; };
struct wiphy_delayed_work { struct wiphy_work work; unsigned int delay; };
#define wiphy_delayed_work_pending(w, d) ((d)->delay != 0)
#define wiphy_delayed_work_queue(w, d, t) ((d)->delay = (t))
#define wiphy_delayed_work_cancel(w, d) do { assert(!registered); (d)->delay = 0; } while (0)
struct wireless_dev { struct wiphy *wiphy; };
struct net_device { struct wireless_dev *ieee80211_ptr; int addr_len; };
struct neigh_table { int family; };
struct neighbour {
        struct net_device *dev;
        struct neigh_table *tbl;
        int flags, nud_state, dead;
        u8 ha[ETH_ALEN];
};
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
sed -n '/^static bool vermeer_wifi_router_failed/,/^EXPORT_SYMBOL_GPL(vermeer_wifi_monitor_stop/p' \
    drivers/platform/xiaomi/vermeer/wifi.c
cat <<'C'
static void test_router_monitor(void)
{
        struct wiphy w = {};
        struct wireless_dev wd = { &w };
        struct net_device dev = { &wd, ETH_ALEN }, other = {};
        struct neigh_table tbl = { AF_INET6 };
        struct neighbour n = { &other, &tbl, NTF_ROUTER, NUD_FAILED, 0, {2,1,2,3,4,5} };
        struct wiphy_work work = {};
        struct wiphy_delayed_work restore = {};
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
        assert(mon.router_mac == ether_addr_to_u64(n.ha));
        assert(!vermeer_wifi_monitor_recover(&mon, &restore));
        assert(!restore.delay && !mon.awake);
        n.nud_state = NUD_FAILED;
        n.dead = 1;
        assert(!update());
        n.dead = 0;
        radio.wake = true;
        assert(update() && w.queued == 1 && radio.hold == 1000);
        assert(mon.pending && !mon.awake);
        assert(vermeer_wifi_monitor_recover(&mon, &restore));
        assert(mon.awake && restore.delay == 5 * HZ && radio.hold == 5000);
        assert(!vermeer_wifi_monitor_recover(&mon, &restore));
        mon.awake = false;
        restore.delay = 0;
        radio.wake = false;
        radio.hold = 0;
        tbl.family = AF_INET;
        n.flags = 0;
        jiffies += 60 * HZ - 1;
        assert(!update());
        jiffies++;
        n.ha[5]++;
        assert(!update());
        n.ha[5]--;
        assert(update() && w.queued == 2 && !radio.hold);
        assert(vermeer_wifi_monitor_recover(&mon, &restore) && !radio.hold);
        vermeer_wifi_monitor_stop(&mon, &restore);
        assert(!registered && !work.pending && !mon.netdev);
        assert(!restore.delay && !mon.awake && !mon.pending);
        vermeer_wifi_monitor_start(&mon, &dev, &work);
        assert(!update());
        tbl.family = AF_INET6;
        n.flags = NTF_ROUTER;
        assert(update());
        vermeer_wifi_monitor_stop(&mon, &restore);
        assert(!mon.pending && !work.pending);
#undef update
}

/* Exercise the actual mac80211 work handlers with a firmware PS sink. */
#define ieee80211_sub_if_data mock_ps_sta
#define IEEE80211_STA_CONNECTION_POLL 1
#define WIPHY_FLAG_SUPPORTS_MLO 1
#define ieee80211_is_csa_in_progress(s) ((s)->csa)
#define ieee80211_sdata_running(s) ((s)->running)
#define ieee80211_run_deferred_scan(l) ((void)0)
#define ieee80211_mgd_probe_ap(s, b) ((s)->probes++)
#define ieee80211_vif_cfg_change_notify(s, changed) ((s)->notifications++)
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
#define sta_info_get(s, addr) (&(s)->sta)
#define test_sta_flag(sta, flag) ((sta)->authorized)
struct sta_info { bool authorized; };
struct ieee80211_local { struct wireless_dev hw; bool suspending; };
struct ieee80211_if_managed {
        struct vermeer_wifi_monitor vermeer_monitor;
        struct wiphy_delayed_work vermeer_restore_ps;
        struct wiphy_work monitor_work;
        bool associated, powersave, broken_ap;
        int flags;
};
struct mock_ps_sta {
        struct ieee80211_local *local;
        struct { struct ieee80211_if_managed mgd; } u;
        struct { struct { struct { bool have_beacon; } mgd; } u; } deflink;
        struct { struct { bool ps; } cfg; } vif;
        struct sta_info sta;
        bool csa, running;
        int probes, notifications;
};
C
sed -n '/^static bool ieee80211_powersave_allowed(/,/^}/p;
        /^void ieee80211_recalc_ps_vif(/,/^}/p;
        /^static void __ieee80211_stop_poll(/,/^}/p;
        /^static void ieee80211_vermeer_restore_ps(/,/^}/p;
        /^static void ieee80211_sta_monitor_work(/,/^}/p' net/mac80211/mlme.c
cat <<'C'
#undef ieee80211_sub_if_data
static void test_router_ps(void)
{
        struct wiphy w = { .flags = WIPHY_FLAG_SUPPORTS_MLO };
        struct ieee80211_local local = { .hw.wiphy = &w };
        struct net_device dev = { &local.hw, ETH_ALEN };
        struct mock_ps_sta sta = { .local = &local, .running = true,
                                   .vif.cfg.ps = true, .sta.authorized = true };
        struct ieee80211_if_managed *m = &sta.u.mgd;
        struct vermeer_wifi_monitor *mon = &m->vermeer_monitor;
        struct wiphy_delayed_work *timer = &m->vermeer_restore_ps;

        m->associated = m->powersave = true;
        vermeer_wifi_monitor_start(mon, &dev, &m->monitor_work);
        assert(mon->netdev);
        ieee80211_sta_monitor_work(&w, &m->monitor_work);
        assert(sta.probes == 1 && !sta.notifications);
        sta.csa = mon->pending = true;
        ieee80211_sta_monitor_work(&w, &m->monitor_work);
        assert(!mon->pending && !mon->awake && sta.probes == 1);
        sta.csa = false;
        local.suspending = mon->pending = true;
        ieee80211_sta_monitor_work(&w, &m->monitor_work);
        assert(!mon->pending && !mon->awake && sta.probes == 1);
        local.suspending = false;
        mon->pending = true;
        ieee80211_sta_monitor_work(&w, &m->monitor_work);
        assert(!sta.vif.cfg.ps && sta.notifications == 1 && sta.probes == 2);
        m->flags = IEEE80211_STA_CONNECTION_POLL;
        __ieee80211_stop_poll(&sta);
        assert(!timer->work.pending && !sta.vif.cfg.ps);
        timer->delay = 0;
        m->flags = IEEE80211_STA_CONNECTION_POLL;
        ieee80211_vermeer_restore_ps(&w, &timer->work);
        assert(mon->awake && !sta.vif.cfg.ps);
        __ieee80211_stop_poll(&sta);
        assert(timer->work.pending);
        ieee80211_vermeer_restore_ps(&w, &timer->work);
        assert(!mon->awake && sta.vif.cfg.ps && sta.notifications == 2);

        /* A user PS change during the recovery window wins. */
        mon->pending = true;
        ieee80211_sta_monitor_work(&w, &m->monitor_work);
        m->powersave = false;
        timer->delay = 0;
        ieee80211_vermeer_restore_ps(&w, &timer->work);
        assert(!mon->awake && !sta.vif.cfg.ps && sta.notifications == 3);
        vermeer_wifi_monitor_stop(mon, timer);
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

#define CONFIG_PCI 1
#define CONFIG_PM_SLEEP 1
#define PM_SUSPEND_TO_IDLE 1
static int pm_suspend_target_state;
struct pci_dev { int domain, current_state; bool present; };
static struct pci_dev endpoint;
#define PCI_D0 0
#define dev_is_pci(dev) ((dev)->pci)
#define to_pci_dev(dev) (&endpoint)
#define pci_domain_nr(bus) endpoint.domain
#define pci_device_is_present(p) ((p)->present)
static int saves, save_ret;
#define pci_save_state(p) (saves++,save_ret)
#define dev_info_once(...) ((void)0)
C
sed -n '/^int vermeer_wifi_save_pci_state(/,/^}/p' drivers/platform/xiaomi/vermeer/wifi.c
cat <<'C'
static void test_retained_wow(void)
{
        for (int i = 0; i < 256; i++) {
                struct device dev = { .matched = i & 1, .wake = i & 2, .pci = i & 4,
                                      .power.wakeirq = i & 8 };
                pm_suspend_target_state = !!(i & 16);
                endpoint.domain = !(i & 32);
                endpoint.current_state = !(i & 64);
                endpoint.present = i & 128;
                saves = 0;
                save_ret = -EIO;
                assert(vermeer_wifi_save_pci_state(&dev) ==
                       (i == 255 ? -EIO : i == 127 ? -ENOLINK : 0));
                assert(saves == (i == 255));
                if (i == 255) {
                        save_ret = 0;
                        assert(!vermeer_wifi_save_pci_state(&dev) && saves == 2);
                }
        }
}

#define __iomem
#define U16_MAX 0xffff
#define U32_MAX 0xffffffff
#define PCI_EXP_LNKSTA_DLLLA 0x2000
#define PCI_EXP_LNKSTA_LT 0x800
#define PARF_LTSSM 0x1b0
#define LTSSM_EN 0x100
#define guard(type) (void)
static int drv_lock;
#define dev_warn_ratelimited(...)
#define dev_err_ratelimited(...)
#define usleep_range(a,b) ((void)0)
static bool fault;
static u16 link_status, after;
static volatile u32 control;
static int writes, polls;
#define readw(reg) link_status
#define readl(reg) control
#define writel(v,reg) do { control = (v); writes++; } while (0)
#define readw_poll_timeout(addr,val,cond,delay,timeout) ({ \
        assert((timeout) == (polls ? 100000 : 20000)); \
        (val) = polls++ ? after : link_status; (cond) ? 0 : -ETIMEDOUT; })
C
sed -n '/^int vermeer_pcie_check_link(/,/^}/p' drivers/platform/xiaomi/vermeer/pcie-qcom-vermeer.c
cat <<'C'
static void test_link(void)
{
        for (int i = 0; i < 7; i++) {
                fault = false;
                polls = writes = 0;
                control = i == 6 ? U32_MAX : 0x514;
                link_status = i == 0 ? PCI_EXP_LNKSTA_DLLLA : i == 1 ? U16_MAX :
                              i == 2 || i == 3 ? PCI_EXP_LNKSTA_LT : 0;
                after = i == 2 || i == 4 ? PCI_EXP_LNKSTA_DLLLA : 0;
                int ret = vermeer_pcie_check_link(NULL, NULL, NULL);
                assert(ret == (i == 1 || i == 6 ? -ENODEV :
                               i == 3 || i == 5 ? -ETIMEDOUT : 0));
                assert(fault == (i != 0));
                assert(writes == (i == 4 || i == 5 ? 2 : 0));
                assert(control == (i == 6 ? U32_MAX : 0x514));
        }
}

static bool resetting;
#define work_busy(w) resetting
struct ath12k { struct base *ab; };
struct ath12k_hw { struct ath12k *ar; int state; };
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
        resetting = true;
        assert(ath12k_wow_op_suspend(&hw, NULL) == -EBUSY && !pos && !resets);
        resetting = false;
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

#define ath12k_base base
#define ath12k_hif_resume(ab) step('R')
enum { ATH12K_HW_STATE_ON, ATH12K_HW_STATE_OFF, ATH12K_HW_STATE_RESTARTING,
       ATH12K_HW_STATE_RESTARTED, ATH12K_HW_STATE_WEDGED, ATH12K_HW_STATE_TM };
C
sed -n '/^int ath12k_wow_op_resume(/,/^}/p' drivers/net/wireless/ath/ath12k/wow.c
cat <<'C'
static void test_recovery_window(void)
{
        struct device dev = {};
        struct base ab = { .dev = &dev };
        struct ath12k ar = { &ab };
        struct ath12k_hw ah = { &ar };
        struct ieee80211_hw hw = { &ah };

        for (int i = 0; i < 8; i++) {
                dev.matched = i & 1;
                ab.hw_rev = !!(i & 2);
                dev.hold = pos = resets = undo_fail = 0;
                fail_at = i & 4 ? 'R' : 0;
                assert(!ath12k_wow_op_resume(&hw));
                assert(!strcmp(calls, fail_at ? "R" : "RAnfpk"));
                assert(resets == !!fail_at);
                assert(dev.hold == (i == 7 ? 10000 : 0));
        }
}

#undef test_bit
#define __maybe_unused
enum { ATH12K_PCI_FLAG_IDLE_M3, ATH12K_PCI_FLAG_WOW_M3, ATH12K_MHI_SUSPEND };
static struct base late_base;
static unsigned int bits, checks;
#define test_bit(b, ignored) (bits & (1U << (b)))
#define dev_get_drvdata(d) (&late_base)
#define ath12k_core_suspend_late(ab) 0
#define ath12k_pci_check_mc_m3(ab) (++checks)
C
sed -n '/^static __maybe_unused int ath12k_pci_pm_suspend_late(/,/^}/p' drivers/net/wireless/ath/ath12k/pci.c
cat <<'C'
static void test_late_suspend(void)
{
        struct device dev = { .matched = true, .wake = true, .pci = true,
                              .power.wakeirq = true };
        pm_suspend_target_state = 1;
        endpoint = (struct pci_dev){ .present = true };
        for (int i = 0; i < 8; i++) {
                bits = (i & 3) << 1;
                late_base.hw_rev = !!(i & 4);
                save_ret = -EIO;
                checks = saves = 0;
                assert(ath12k_pci_pm_suspend_late(&dev) == (i == 7 ? -EIO : 0));
                assert(saves == (i == 7) && checks == (i != 7));
        }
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
        test_router_ps();
        test_csa();
        test_rollback();
        test_retained_wow();
        test_link();
        test_recovery_window();
        test_late_suspend();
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
                ctrl.timeout_ms = 90000;
                assert(ath12k_mhi_pm(&ap, SUSPEND) == -5 && ctrl.timeout_ms == 90000);
                assert(!ath12k_mhi_pm(&ap, RESUME) && ctrl.timeout_ms == 90000);
                for (boot_fail = ATH12K_MHI_INIT; boot_fail <= ATH12K_MHI_POWER_ON; boot_fail++) {
                        ctrl.timeout_ms = 2000;
                        deinits = 0;
                        assert(ath12k_mhi_start(&ap) == -5 && ctrl.timeout_ms == 90000);
                        assert(deinits == (boot_fail == ATH12K_MHI_POWER_ON));
                }
                boot_fail = -1;
                assert(!ath12k_mhi_start(&ap));
                assert(ctrl.timeout_ms == (i == 3 ? 2000 : 90000));
                assert(!ath12k_mhi_pm(&ap, RESUME));
                assert(ctrl.timeout_ms == (i == 3 ? 2000 : 90000));
        }
}
C
} | "${HOSTCC:-cc}" -Wall -Werror -x c - -o "$bin"
"$bin"
echo 'Vermeer WoWLAN and MHI tests passed'
