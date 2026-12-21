/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_WIFI_H
#define _LINUX_VERMEER_WIFI_H

#include <linux/if_ether.h>
#include <linux/kconfig.h>
#include <linux/notifier.h>
#include <linux/types.h>

struct cfg80211_pkt_pattern;
struct cfg80211_wowlan;
struct ethhdr;
struct device;
struct wiphy;
struct net_device;
struct ifreq;
struct sk_buff;
struct ieee80211_vif;
struct ieee80211_mutable_offsets;

#if defined(CONFIG_XIAOMI_VERMEER) && IS_ENABLED(CONFIG_CFG80211)
struct wiphy_work;
struct wiphy_delayed_work;

struct vermeer_wifi_monitor {
	struct notifier_block nb;
	struct net_device *netdev;
	struct wiphy *wiphy;
	struct wiphy_work *work;
	unsigned long next_probe;
	u64 router_mac;
	bool pending;
	bool awake;
};

void vermeer_wifi_monitor_start(struct vermeer_wifi_monitor *mon,
				struct net_device *netdev, struct wiphy_work *work);
bool vermeer_wifi_monitor_recover(struct vermeer_wifi_monitor *mon,
				  struct wiphy_delayed_work *restore);
void vermeer_wifi_monitor_stop(struct vermeer_wifi_monitor *mon,
			       struct wiphy_delayed_work *restore);

struct vermeer_wifi_retry {
	u8 bssid[ETH_ALEN];
	unsigned long expires;
};

void vermeer_wifi_handshake_timeout(struct device *dev, struct ieee80211_vif *vif,
				    struct vermeer_wifi_retry *retry);
int vermeer_wifi_private_cmd(struct net_device *dev, struct ifreq *ifr,
			     void __user *data, int cmd);
bool vermeer_wifi_keep_pno(struct device *dev, const struct cfg80211_wowlan *wow);
bool vermeer_wifi_legacy_p2p(struct device *dev);
bool vermeer_wifi_is_wcn7850(struct device *dev);
void vermeer_wifi_sta_tx(struct device *dev, struct ieee80211_vif *vif);
void vermeer_wifi_assoc_wake(struct device *dev, struct ieee80211_vif *vif);
void vermeer_wifi_load_mac(void);
u32 vermeer_wifi_max_sta_ifaces(struct device *dev);
void vermeer_wifi_setup_wiphy_addrs(struct device *dev, struct wiphy *wiphy,
				    u8 *perm_addr);
int vermeer_wifi_sta_patterns(const struct ieee80211_vif *vif,
			      const struct cfg80211_wowlan *wowlan,
			      struct cfg80211_pkt_pattern *patterns,
			      struct ethhdr *frames, unsigned int capacity);
int vermeer_wifi_setup_wake_irq(struct device *dev);
int vermeer_wifi_save_pci_state(struct device *dev);
bool vermeer_wifi_force_sta_wow_wakeups(struct device *dev);
void vermeer_wifi_filter_ap_vht(struct ieee80211_vif *vif, struct sk_buff *skb,
				struct ieee80211_mutable_offsets *offs);
#else
static inline void vermeer_wifi_sta_tx(struct device *dev, struct ieee80211_vif *vif) {}
static inline void vermeer_wifi_assoc_wake(struct device *dev, struct ieee80211_vif *vif) {}

static inline bool vermeer_wifi_keep_pno(struct device *dev,
					 const struct cfg80211_wowlan *wow)
{
	return false;
}

static inline bool vermeer_wifi_legacy_p2p(struct device *dev)
{
	return false;
}

static inline bool vermeer_wifi_is_wcn7850(struct device *dev)
{
	return false;
}

static inline void vermeer_wifi_load_mac(void) {}

static inline u32 vermeer_wifi_max_sta_ifaces(struct device *dev)
{
	return 1;
}

static inline void vermeer_wifi_setup_wiphy_addrs(struct device *dev,
						  struct wiphy *wiphy,
						  u8 *perm_addr)
{
}

static inline int
vermeer_wifi_sta_patterns(const struct ieee80211_vif *vif,
			  const struct cfg80211_wowlan *wowlan,
			  struct cfg80211_pkt_pattern *patterns,
			  struct ethhdr *frames, unsigned int capacity)
{
	return 0;
}

static inline int vermeer_wifi_save_pci_state(struct device *dev)
{
	return 0;
}

static inline int vermeer_wifi_setup_wake_irq(struct device *dev)
{
	return 0;
}

static inline bool vermeer_wifi_force_sta_wow_wakeups(struct device *dev)
{
	return false;
}

static inline void
vermeer_wifi_filter_ap_vht(struct ieee80211_vif *vif, struct sk_buff *skb,
			    struct ieee80211_mutable_offsets *offs)
{
}
#endif
#endif
