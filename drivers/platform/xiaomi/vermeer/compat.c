// SPDX-License-Identifier: GPL-2.0-only
#include <linux/device.h>
#include <linux/init.h>
#include <linux/property.h>
#include <linux/vermeer_diag.h>
#include <linux/of.h>
#include <linux/sched.h>
#include <linux/soc/qcom/vermeer.h>

#ifdef CONFIG_BT
/* The WCN7850 advertises a 1024-byte ACL payload to Android's btlinux HAL. */
bool vermeer_is_wcn7850_bt(const struct device *parent)
{
	return parent && of_device_is_compatible(parent->of_node, "qcom,wcn7850-bt") &&
	       of_machine_is_compatible("xiaomi,vermeer");
}

/* Preserve the existing fallback in the byte order expected by HCI. */
static void vermeer_bt_address(const char *cmdline, u8 *addr)
{
	const char *p = strstr(cmdline, "androidboot.serialno=");
	u32 h = 0x811c9dc5u;

	if (p) {
		p += strlen("androidboot.serialno=");
		while (*p && *p != ' ') {
			h ^= (u8)*p++;
			h *= 0x01000193u;
		}
	} else {
		h = 0x4b705aad;
	}

	addr[0] = (h & 0xff) ?: 1;
	addr[1] = h >> 8;
	addr[2] = h >> 16;
	addr[3] = h >> 24;
	addr[4] = 0x4b;
	addr[5] = 0x02;
}

/* HCI reads the serdev parent only when the controller reports its default
 * address. The managed node survives deferred probing and is copied by core.
 */
int vermeer_bt_prepare(struct device *dev)
{
	u8 addr[6];
	struct property_entry props[] = {
		PROPERTY_ENTRY_U8_ARRAY("local-bd-address", addr),
		{}
	};

	if (!vermeer_is_wcn7850_bt(dev))
		return 0;
	if (vermeer_wait_for_overlays())
		return -EPROBE_DEFER;
	if (device_property_present(dev, "local-bd-address") ||
	    !dev_fwnode(dev) || dev_fwnode(dev)->secondary)
		return 0;

	vermeer_bt_address(saved_command_line, addr);
	return device_create_managed_software_node(dev, props, NULL);
}

#ifdef CONFIG_BT_HCIUART_MODULE
EXPORT_SYMBOL_GPL(vermeer_is_wcn7850_bt);
EXPORT_SYMBOL_GPL(vermeer_bt_prepare);
#endif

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
