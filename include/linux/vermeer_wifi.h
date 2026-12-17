/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_WIFI_H
#define _LINUX_VERMEER_WIFI_H

#include <linux/kconfig.h>
#include <linux/types.h>

struct device;
struct wiphy;
struct net_device;
struct ifreq;

#if defined(CONFIG_XIAOMI_VERMEER) && IS_ENABLED(CONFIG_CFG80211)
int vermeer_wifi_private_cmd(struct net_device *dev, struct ifreq *ifr,
			     void __user *data, int cmd);
bool vermeer_wifi_legacy_p2p(struct device *dev);
void vermeer_wifi_load_mac(void);
u32 vermeer_wifi_max_sta_ifaces(struct device *dev);
void vermeer_wifi_setup_wiphy_addrs(struct device *dev, struct wiphy *wiphy,
				    u8 *perm_addr);
bool vermeer_wifi_force_sta_wow_wakeups(struct device *dev);
#else
static inline bool vermeer_wifi_legacy_p2p(struct device *dev)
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

static inline bool vermeer_wifi_force_sta_wow_wakeups(struct device *dev)
{
	return false;
}
#endif

#endif /* _LINUX_VERMEER_WIFI_H */
