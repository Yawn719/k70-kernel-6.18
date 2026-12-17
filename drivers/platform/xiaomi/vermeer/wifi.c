// SPDX-License-Identifier: GPL-2.0-only
/* Board-specific Wi-Fi concurrency and WoWLAN policy for Xiaomi Vermeer. */
#include <linux/device.h>
#include <linux/etherdevice.h>
#include <linux/export.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/of.h>
#include <linux/vermeer_wifi.h>
#include <net/cfg80211.h>

#define VERMEER_WIFI_MAX_STA_IFACES	2
#define VERMEER_WIFI_MAX_VIF_ADDRS	4

static u8 vermeer_wifi_mac[ETH_ALEN];
static DEFINE_MUTEX(vermeer_wifi_mac_lock);

/* Read the device-specific record while persist is visible to first-stage init. */
void vermeer_wifi_load_mac(void)
{
	static const char path[] = "/mnt/vendor/persist/kiwi_v2/wlan_mac.bin";
	static const char prefix[] = "wlan0=";
	char record[sizeof(prefix) - 1 + ETH_ALEN * 2];
	struct file *file;
	u8 addr[ETH_ALEN];
	loff_t pos = 0;
	ssize_t len;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	guard(mutex)(&vermeer_wifi_mac_lock);
	if (is_valid_ether_addr(vermeer_wifi_mac))
		return;

	file = filp_open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK, 0);
	if (IS_ERR(file))
		return;

	len = kernel_read(file, record, sizeof(record), &pos);
	fput(file);
	if (len != sizeof(record) || memcmp(record, prefix, sizeof(prefix) - 1) ||
	    hex2bin(addr, record + sizeof(prefix) - 1, ETH_ALEN) ||
	    !is_valid_ether_addr(addr))
		return;

	ether_addr_copy(vermeer_wifi_mac, addr);
}

u32 vermeer_wifi_max_sta_ifaces(struct device *dev)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 1;

	return VERMEER_WIFI_MAX_STA_IFACES;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_max_sta_ifaces);

void vermeer_wifi_setup_wiphy_addrs(struct device *dev, struct wiphy *wiphy,
				    u8 *perm_addr)
{
	struct mac_address *addrs;
	int i;

	if (!of_machine_is_compatible("xiaomi,vermeer") ||
	    !dev || !wiphy || wiphy->addresses || !perm_addr)
		return;

	/* Only replace the WCN7850 firmware placeholder address. */
	if (!memcmp(perm_addr, "\x00\x03\x7f\x12", 4)) {
		guard(mutex)(&vermeer_wifi_mac_lock);

		if (is_valid_ether_addr(vermeer_wifi_mac)) {
			ether_addr_copy(perm_addr, vermeer_wifi_mac);
			dev_info(dev, "using Vermeer persist WLAN address\n");
		}
	}
	if (!is_valid_ether_addr(perm_addr))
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
