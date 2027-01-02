/* SPDX-License-Identifier: GPL-2.0 */
#ifndef VERMEER_IPA_H
#define VERMEER_IPA_H

#include <linux/netdevice.h>

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_QCOM_IPA) && defined(CONFIG_RMNET)
#define VERMEER_IPA_ENABLED
struct vermeer_ipa_endpoints {
	u32 tx, rx;
	bool tx_csum, rx_csum;
};

void ipa_modem_endpoints(struct net_device *netdev, struct vermeer_ipa_endpoints *ep);
int vermeer_ipa_ioctl(struct net_device *netdev, struct ifreq *ifr, void __user *data, int cmd);
void vermeer_ipa_links(struct net_device *netdev);
#else
static inline void vermeer_ipa_links(struct net_device *netdev) {}
#endif
#endif
