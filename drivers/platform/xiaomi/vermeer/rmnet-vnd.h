/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2013-2018, The Linux Foundation. All rights reserved.
 *
 * RMNET Data virtual network driver
 */

#ifndef VERMEER_RMNET_VND_H
#define VERMEER_RMNET_VND_H

#include <linux/of.h>
#include <linux/uaccess.h>
#include "rmnet-abi.h"

/* ---- QTI RMNET ioctl ABI for the virtual (logical) net devices ----
 * Stock netmgrd drives rmnet_dataN through these ioctls during link setup;
 * mainline rmnet only implements the rtnetlink path, so provide the subset
 * needed for bring-up (address family, QoS, flow control, data format).
 */
static int vermeer_rmnet_ioctl(struct net_device *dev, struct ifreq *ifr,
				    void __user *data, int cmd)
{
	struct ipa_rmnet_ioctl_ext ext;
	u32 val = 2;	/* IP mode */

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return -EOPNOTSUPP;

	switch (cmd) {
	case RMNET_IOCTL_SET_LLP_ETHERNET:
	case RMNET_IOCTL_SET_LLP_IP:
	case RMNET_IOCTL_SET_QOS_ENABLE:
	case RMNET_IOCTL_SET_QOS_DISABLE:
	case RMNET_IOCTL_OPEN:
	case RMNET_IOCTL_CLOSE:
	case RMNET_IOCTL_FLOW_SET_HNDL:
		return 0;

	case RMNET_IOCTL_FLOW_ENABLE:
	case RMNET_IOCTL_FLOW_DISABLE:
		return rmnet_vnd_do_flow_control(dev, 1);

	case RMNET_IOCTL_GET_LLP:
	case RMNET_IOCTL_GET_OPMODE:
		return copy_to_user(data, &val, sizeof(val)) ? -EFAULT : 0;

	case RMNET_IOCTL_GET_QOS:
		val = 0;
		return copy_to_user(data, &val, sizeof(val)) ? -EFAULT : 0;

	case RMNET_IOCTL_EXTENDED:
		if (copy_from_user(&ext, data, sizeof(ext)))
			return -EFAULT;
		switch (ext.extended_ioctl) {
		case RMNET_IOCTL_EXT_GET_SUPPORTED_FEATURES:
			ext.u.data = 0x7;
			break;
		case RMNET_IOCTL_EXT_GET_MRU:
			ext.u.data = 1000;
			break;
		case RMNET_IOCTL_EXT_GET_EPID:
			ext.u.data = 1;
			break;
		case RMNET_IOCTL_EXT_GET_DRIVER_NAME:
			memset(ext.u.if_name, 0, sizeof(ext.u.if_name));
			strscpy(ext.u.if_name, "ipa", sizeof(ext.u.if_name));
			break;
		case RMNET_IOCTL_EXT_GET_EP_PAIR:
			ext.u.ep_pair.consumer_pipe_num = 2;
			ext.u.ep_pair.producer_pipe_num = 24;
			break;
		case RMNET_IOCTL_EXT_GET_SG_SUPPORT:
			ext.u.data = 1;
			break;
		case RMNET_IOCTL_EXT_GET_EPID_LL:
		case RMNET_IOCTL_EXT_GET_EP_PAIR_LL:
			return -EOPNOTSUPP;
		default:
			return 0;
		}
		return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

	case RMNET_IOCTL_EXTENDED_V2:
		/* The data format negotiation is handled on the physical dev. */
		return 0;

	default:
		return -EOPNOTSUPP;
	}
}

#endif
