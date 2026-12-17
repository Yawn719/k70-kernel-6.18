// SPDX-License-Identifier: GPL-2.0-only
/* HyperOS supplicant country hints for the Vermeer WCN7850. */
#include <linux/compat.h>
#include <linux/ctype.h>
#include <linux/netdevice.h>
#include <linux/uaccess.h>
#include <linux/vermeer_wifi.h>
#include "reg.h"

/* Native Android Wi-Fi private command ABI used by the vendor supplicant. */
struct vermeer_wifi_cmd {
	char __user *buf;
	int used_len;
	int total_len;
};

int vermeer_wifi_private_cmd(struct net_device *dev, struct ifreq *ifr,
			     void __user *data, int cmd)
{
	struct wireless_dev *wdev = dev->ieee80211_ptr;
	struct vermeer_wifi_cmd priv;
	char buf[sizeof("COUNTRY XX")];
	char *alpha2 = buf + sizeof("COUNTRY ") - 1;

	if (cmd != SIOCDEVPRIVATE + 1 || in_compat_syscall() ||
	    wdev->iftype != NL80211_IFTYPE_STATION ||
	    !vermeer_wifi_legacy_p2p(wiphy_dev(wdev->wiphy)))
		return -EOPNOTSUPP;
	if (!capable(CAP_NET_ADMIN))
		return -EPERM;
	if (copy_from_user(&priv, data, sizeof(priv)))
		return -EFAULT;
	if (priv.total_len < (int)sizeof(buf))
		return -EOPNOTSUPP;
	if (copy_from_user(buf, priv.buf, sizeof(buf)))
		return -EFAULT;
	if (strncasecmp(buf, "COUNTRY ", sizeof("COUNTRY ") - 1) || alpha2[2])
		return -EOPNOTSUPP;

	/* Use the same validation and asynchronous path as REQ_SET_REG. */
	alpha2[0] = toupper(alpha2[0]);
	alpha2[1] = toupper(alpha2[1]);
	return regulatory_hint_user(alpha2, NL80211_USER_REG_HINT_USER);
}
EXPORT_SYMBOL_GPL(vermeer_wifi_private_cmd);
