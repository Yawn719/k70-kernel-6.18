/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __VERMEER_RNDIS_H
#define __VERMEER_RNDIS_H

#include <linux/of.h>
#include "function/u_ether.h"
#include "function/u_rndis.h"

/* HyperOS links gsi.rndis even when the IPA gadget driver is absent. */
static inline struct usb_function_instance *vermeer_rndis_instance(void)
{
	struct usb_function_instance *fi;
	struct f_rndis_opts *opts;
	int ret;

	if (!IS_ENABLED(CONFIG_XIAOMI_VERMEER) || !IS_REACHABLE(CONFIG_USB_F_RNDIS) ||
	    !of_machine_is_compatible("xiaomi,vermeer"))
		return ERR_PTR(-ENOENT);

	fi = usb_get_function_instance("rndis");
	if (IS_ERR(fi))
		return fi;

	opts = container_of(fi, struct f_rndis_opts, func_inst);
	ret = gether_set_ifname(opts->net, "rndis%d", strlen("rndis%d"));
	if (ret) {
		usb_put_function_instance(fi);
		return ERR_PTR(ret);
	}

	/* Windows RNDIS association and Microsoft OS 1.0 compatible IDs. */
	opts->class = USB_CLASS_WIRELESS_CONTROLLER;
	opts->subclass = 1;
	opts->protocol = 3;
	memcpy(opts->rndis_ext_compat_id, "RNDIS", 5);
	memcpy(opts->rndis_ext_compat_id + 8, "5162001", 7);
	return fi;
}

#endif
