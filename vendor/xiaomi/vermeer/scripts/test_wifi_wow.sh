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
struct cfg80211_wowlan { bool magic_pkt; int n_patterns; };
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
