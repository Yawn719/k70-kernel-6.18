// SPDX-License-Identifier: GPL-2.0-only
#include <linux/device.h>
#include <linux/of.h>
#include <linux/sched.h>
#include <linux/soc/qcom/vermeer.h>

#ifdef CONFIG_BT
/* The WCN7850 advertises a 1024-byte ACL payload to Android's btlinux HAL. */
bool vermeer_hci_full_acl(const struct device *parent)
{
	return parent && of_device_is_compatible(parent->of_node, "qcom,wcn7850-bt") &&
	       of_machine_is_compatible("xiaomi,vermeer");
}
#ifdef CONFIG_NETFILTER_XT_TARGET_TCPMSS
/* 960 + IPv4/TCP (40) + uncompressed BNEP (15) + L2CAP (4) fits one
 * 1024-byte WCN7850 ACL payload. TCP accounts for options in its data MSS.
 */
u16 vermeer_pan_mss(const char *ifname, u16 mss)
{
	if (mss > 960 && !strcmp(ifname, "bt-pan") &&
	    of_machine_is_compatible("xiaomi,vermeer"))
		return 960;

	return mss;
}
#endif
#endif

/* Stock netmgrd only enables rmnet on the 4.9 and 5.x releases it knows. */
void vermeer_compat_release(char *release, size_t len)
{
	if (release[0] < '6' || (strcmp(current->comm, "netmgrd") &&
				 strcmp(current->group_leader->comm, "netmgrd")))
		return;
	if (of_machine_is_compatible("xiaomi,vermeer"))
		strscpy(release, "5.15.167-android17-vermeer", len);
}
