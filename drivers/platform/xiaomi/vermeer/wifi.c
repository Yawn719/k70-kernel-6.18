// SPDX-License-Identifier: GPL-2.0-only
/* Board-specific Wi-Fi concurrency and WoWLAN policy for Xiaomi Vermeer. */
#include <linux/device.h>
#include <linux/etherdevice.h>
#include <linux/export.h>
#include <linux/of.h>
#include <linux/vermeer_wifi.h>
#include <net/cfg80211.h>

#define VERMEER_WIFI_MAX_STA_IFACES	2
#define VERMEER_WIFI_MAX_VIF_ADDRS	4

u32 vermeer_wifi_max_sta_ifaces(struct device *dev)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 1;

	return VERMEER_WIFI_MAX_STA_IFACES;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_max_sta_ifaces);

void vermeer_wifi_setup_wiphy_addrs(struct device *dev, struct wiphy *wiphy,
				    const u8 *perm_addr)
{
	struct mac_address *addrs;
	int i;

	if (!of_machine_is_compatible("xiaomi,vermeer") ||
	    !dev || !wiphy || wiphy->addresses ||
	    !is_valid_ether_addr(perm_addr))
		return;

	addrs = devm_kcalloc(dev, VERMEER_WIFI_MAX_VIF_ADDRS, sizeof(*addrs),
			     GFP_KERNEL);
	if (!addrs)
		return;

	ether_addr_copy(addrs[0].addr, perm_addr);
	for (i = 1; i < VERMEER_WIFI_MAX_VIF_ADDRS; i++) {
		ether_addr_copy(addrs[i].addr, perm_addr);
		addrs[i].addr[0] = (addrs[i].addr[0] & ~0x01) | 0x02;
		addrs[i].addr[5] += i;
		if (ether_addr_equal(addrs[i].addr, perm_addr))
			addrs[i].addr[4] ^= 0x01;
	}

	/* Leave wiphy->addr_mask zeroed so Android MAC randomization stays enabled. */
	wiphy->addresses = addrs;
	wiphy->n_addresses = VERMEER_WIFI_MAX_VIF_ADDRS;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_setup_wiphy_addrs);

/*
 * Stock HyperOS wpa_supplicant_overlay.conf only requests magic_pkt WoWLAN
 * triggers, leaving disconnect and GTK/EAPOL rekey wakeups unset. Arm them
 * for associated Vermeer STA vdevs so long standby never silently drops WPA3
 * sessions or group rekeys.
 */
bool vermeer_wifi_force_sta_wow_wakeups(struct device *dev)
{
	return of_machine_is_compatible("xiaomi,vermeer");
}
EXPORT_SYMBOL_GPL(vermeer_wifi_force_sta_wow_wakeups);
