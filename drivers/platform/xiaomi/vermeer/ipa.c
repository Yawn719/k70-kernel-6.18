// SPDX-License-Identifier: GPL-2.0

/* Copyright (c) 2014-2018, The Linux Foundation. All rights reserved.
 * Copyright (C) 2018-2024 Linaro Ltd.
 */

#include <linux/etherdevice.h>
#include <linux/if_rmnet.h>
#include <linux/if_link.h>
#include <linux/rtnetlink.h>
#include <linux/netdevice.h>
#include <linux/of.h>
#include <linux/uaccess.h>

#include <net/rtnetlink.h>

#include "ipa.h"
#include "../../../net/ethernet/qualcomm/rmnet/rmnet_config.h"

#define IPA_RMNET_DATA_FORMAT	(RMNET_FLAGS_INGRESS_DEAGGREGATION | \
				 RMNET_FLAGS_INGRESS_MAP_COMMANDS)

static u32 ipa_modem_data_format(struct net_device *netdev)
{
	struct vermeer_ipa_endpoints ep;
	u32 format = IPA_RMNET_DATA_FORMAT;

	ipa_modem_endpoints(netdev, &ep);
	if (ep.rx_csum)
		format |= RMNET_FLAGS_INGRESS_MAP_CKSUMV5;
	if (ep.tx_csum)
		format |= RMNET_FLAGS_EGRESS_MAP_CKSUMV5;
	return format;
}

/* Downstream QTI RMNET_IOCTL ABI compatibility for stock netmgrd on rmnet_ipa0 */
#define RMNET_IOCTL_SET_LLP_ETHERNET		0x89F1
#define RMNET_IOCTL_SET_LLP_IP			0x89F2
#define RMNET_IOCTL_GET_LLP			0x89F3
#define RMNET_IOCTL_SET_QOS_ENABLE		0x89F4
#define RMNET_IOCTL_SET_QOS_DISABLE		0x89F5
#define RMNET_IOCTL_GET_QOS			0x89F6
#define RMNET_IOCTL_GET_OPMODE			0x89F7
#define RMNET_IOCTL_OPEN			0x89F8
#define RMNET_IOCTL_CLOSE			0x89F9
#define RMNET_IOCTL_FLOW_ENABLE			0x89FA
#define RMNET_IOCTL_FLOW_DISABLE		0x89FB
#define RMNET_IOCTL_FLOW_SET_HNDL		0x89FC
#define RMNET_IOCTL_EXTENDED			0x89FD
#define RMNET_IOCTL_EXTENDED_V2			0x89FE

#define RMNET_IOCTL_EXT_GET_SUPPORTED_FEATURES	0x0000
#define RMNET_IOCTL_EXT_SET_MRU			0x0001
#define RMNET_IOCTL_EXT_GET_MRU			0x0002
#define RMNET_IOCTL_EXT_GET_EPID		0x0003
#define RMNET_IOCTL_EXT_GET_DRIVER_NAME		0x0004
#define RMNET_IOCTL_EXT_ADD_MUX_CHANNEL		0x0005
#define RMNET_IOCTL_EXT_SET_EGRESS_DATA_FORMAT	0x0006
#define RMNET_IOCTL_EXT_SET_INGRESS_DATA_FORMAT	0x0007
#define RMNET_IOCTL_EXT_GET_EP_PAIR		0x0010
#define RMNET_IOCTL_EXT_SET_SLEEP_STATE		0x0014
#define RMNET_IOCTL_EXT_SET_XLAT_DEV_INFO	0x0015
#define RMNET_IOCTL_EXT_GET_SG_SUPPORT		0x0017
#define RMNET_IOCTL_EXT_SET_OFFLOAD		0x0018
#define RMNET_IOCTL_EXT_GET_MTU			0x0019
#define RMNET_IOCTL_EXT_SET_MTU			0x0020
#define RMNET_IOCTL_EXT_GET_EPID_LL		0x0021
#define RMNET_IOCTL_EXT_GET_EP_PAIR_LL		0x0022

#define RMNET_IOCTL_SET_EGRESS_DATA_FORMAT_V2	0x0000
#define RMNET_IOCTL_SET_INGRESS_DATA_FORMAT_V2	0x0001

#define RMNET_EGRESS_DEFAULT			0x0000
#define RMNET_EGRESS_MAX			0x0003
#define RMNET_INGRESS_COALS			0x0000
#define RMNET_INGRESS_DEFAULT			0x0001
#define RMNET_INGRESS_MAX			0x0004

/* QTI IPA client ids used by the stock IPA-WAN ioctl ABI */
#define IPA_CLIENT_APPS_WAN_PROD	34
#define IPA_CLIENT_APPS_WAN_CONS	35

#define IPA_PIPE_SETUP_SUCCESS			0x0000
#define IPA_PIPE_SETUP_FAILURE			0x0001

struct ipa_rmnet_ioctl_ext {
	u32 extended_ioctl;
	union {
		u32 data;
		char if_name[16];
		struct {
			u32 consumer_pipe_num;
			u32 producer_pipe_num;
		} ep_pair;
		struct {
			u32 flags;
			u8 mux_id;
		} offload_params;
		u8 raw[20];
	} u;
};

struct ipa_rmnet_ioctl_ext_v2 {
	u64 ioctl_ptr;
	u32 ioctl_data_size;
	u32 extended_v2_ioctl_type;
};

struct ipa_rmnet_egress_format_v2 {
	u64 egress_param_ptr;
	u32 egress_param_size;
	u32 number_of_eps;
};

struct ipa_rmnet_egress_param {
	u32 egress_ep_type;
	u32 pipe_setup_status;
	u32 cs_offload_en;
	u32 aggr_en;
	u32 ulso_en;
	u32 ipid_min_max_idx;
	u32 int_modt;
	u32 int_modc;
};

struct ipa_rmnet_ingress_format_v2 {
	u64 ingress_param_ptr;
	u32 ingress_param_size;
	u32 number_of_eps;
};

struct ipa_rmnet_ingress_param {
	u32 ingress_ep_type;
	u32 pipe_setup_status;
	u32 cs_offload_en;
	u32 buff_size;
	u32 agg_byte_limit;
	u32 agg_time_limit;
	u32 agg_pkt_limit;
	u32 int_modt;
	u32 int_modc;
	u32 padding;
};

static int ipa_modem_ioctl_ext_v2(void __user *data)
{
	struct ipa_rmnet_ioctl_ext_v2 v2;
	u32 i;

	if (copy_from_user(&v2, data, sizeof(v2)))
		return -EFAULT;

	if (v2.extended_v2_ioctl_type == RMNET_IOCTL_SET_EGRESS_DATA_FORMAT_V2) {
		struct ipa_rmnet_egress_format_v2 fmt;
		struct ipa_rmnet_egress_param params[RMNET_EGRESS_MAX];
		size_t bytes;

		if (v2.ioctl_data_size != sizeof(fmt))
			return -EINVAL;
		if (copy_from_user(&fmt, u64_to_user_ptr(v2.ioctl_ptr), sizeof(fmt)))
			return -EFAULT;
		if (fmt.number_of_eps > RMNET_EGRESS_MAX ||
		    fmt.egress_param_size != sizeof(params[0]))
			return -EINVAL;

		bytes = fmt.number_of_eps * sizeof(params[0]);
		if (bytes && copy_from_user(params,
					    u64_to_user_ptr(fmt.egress_param_ptr),
					    bytes))
			return -EFAULT;

		for (i = 0; i < fmt.number_of_eps; i++) {
			/* netmgr_kif_set_data_format aborts the entire data
			 * format setup if any EP reports FAILURE (1).
			 */
			/* The mainline endpoint config already enables QMAPv5
			 * checksum/aggregation; report the request as accepted.
			 */
			params[i].pipe_setup_status = IPA_PIPE_SETUP_SUCCESS;
		}

		if (bytes && copy_to_user(u64_to_user_ptr(fmt.egress_param_ptr),
					  params, bytes))
			return -EFAULT;
		return 0;
	}

	if (v2.extended_v2_ioctl_type == RMNET_IOCTL_SET_INGRESS_DATA_FORMAT_V2) {
		struct ipa_rmnet_ingress_format_v2 fmt;
		struct ipa_rmnet_ingress_param params[RMNET_INGRESS_MAX];
		size_t bytes;

		if (v2.ioctl_data_size != sizeof(fmt))
			return -EINVAL;
		if (copy_from_user(&fmt, u64_to_user_ptr(v2.ioctl_ptr), sizeof(fmt)))
			return -EFAULT;
		if (fmt.number_of_eps > RMNET_INGRESS_MAX ||
		    fmt.ingress_param_size != sizeof(params[0]))
			return -EINVAL;

		bytes = fmt.number_of_eps * sizeof(params[0]);
		if (bytes && copy_from_user(params,
					    u64_to_user_ptr(fmt.ingress_param_ptr),
					    bytes))
			return -EFAULT;

		for (i = 0; i < fmt.number_of_eps; i++) {
			/* netmgr_kif_set_data_format aborts if any EP reports
			 * IPA_PIPE_SETUP_FAILURE (1).
			 */
			params[i].pipe_setup_status = IPA_PIPE_SETUP_SUCCESS;
		}

		if (bytes && copy_to_user(u64_to_user_ptr(fmt.ingress_param_ptr),
					  params, bytes))
			return -EFAULT;
		return 0;
	}

	return -EINVAL;
}

/* Use the same registration and unwind path as userspace RTM_NEWLINK. */
static struct net_device *rmnet_create_vnd_link(struct net_device *real_dev,
						u16 mux_id, const char *name, u32 format)
{
	struct {
		struct nlattr attr;
		u32 index;
	} link = { { nla_attr_size(sizeof(u32)), IFLA_LINK }, real_dev->ifindex };
	struct {
		struct nlattr attr;
		u16 id;
	} mux = { { nla_attr_size(sizeof(u16)), IFLA_RMNET_MUX_ID }, mux_id };
	struct {
		struct nlattr attr;
		struct ifla_rmnet_flags flags;
	} flags = { { nla_attr_size(sizeof(flags.flags)), IFLA_RMNET_FLAGS },
		    { format, U32_MAX } };
	struct nlattr *tb[IFLA_MAX + 1] = { [IFLA_LINK] = &link.attr };
	struct nlattr *data[IFLA_RMNET_MAX + 1] = {
		[IFLA_RMNET_MUX_ID] = &mux.attr,
		[IFLA_RMNET_FLAGS] = &flags.attr,
	};
	struct rtnl_newlink_params params = {
		.src_net = dev_net(real_dev),
		.tb = tb,
		.data = data,
	};
	struct net_device *dev;
	int ret;

	if (mux_id >= RMNET_MAX_LOGICAL_EP)
		return ERR_PTR(-EINVAL);

	/* No RTM_NEWLINK transaction follows to clear rtnl_link_initializing. */
	dev = alloc_netdev(rmnet_link_ops.priv_size, name, NET_NAME_UNKNOWN,
			   rmnet_link_ops.setup);
	if (!dev)
		return ERR_PTR(-ENOMEM);
	dev_net_set(dev, params.src_net);

	ret = rmnet_link_ops.newlink(dev, &params, NULL);
	if (ret) {
		free_netdev(dev);
		return ERR_PTR(ret);
	}
	return dev;
}

/* Emulate the stock QTI IPA net device manager: an ADD_MUX_CHANNEL request
 * creates a rmnet_dataN link carrying the given QMAP mux id.
 */
static int ipa_modem_add_mux(struct net_device *netdev, u32 raw)
{
	struct net_device *dev;
	char name[IFNAMSIZ];
	u16 mux_id;
	int idx;

	if (raw <= 0xff) {
		mux_id = (u16)raw;
		idx = mux_id > 0 ? mux_id - 1 : 0;
	} else {
		mux_id = (u16)(raw & 0xff);
		idx = mux_id;
	}
	snprintf(name, sizeof(name), "rmnet_data%d", idx);

	/* dev_ifsioc() holds RTNL across ndo_siocdevprivate. */
	ASSERT_RTNL_NET(dev_net(netdev));
	if (__dev_get_by_name(dev_net(netdev), name))
		return 0;

	dev = rmnet_create_vnd_link(netdev, mux_id, name, ipa_modem_data_format(netdev));
	return PTR_ERR_OR_ZERO(dev);
}

int vermeer_ipa_ioctl(struct net_device *netdev,
		      struct ifreq *ifr, void __user *data, int cmd)
{
	struct vermeer_ipa_endpoints ep;
	struct ipa_rmnet_ioctl_ext ext;
	u32 val;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return -EOPNOTSUPP;

	switch (cmd) {
	case RMNET_IOCTL_SET_LLP_ETHERNET:
	case RMNET_IOCTL_SET_LLP_IP:
	case RMNET_IOCTL_SET_QOS_DISABLE:
	case RMNET_IOCTL_OPEN:
	case RMNET_IOCTL_CLOSE:
	case RMNET_IOCTL_FLOW_SET_HNDL:
		return 0;

	case RMNET_IOCTL_EXTENDED_V2:
		return ipa_modem_ioctl_ext_v2(data);

	case RMNET_IOCTL_SET_QOS_ENABLE:
		return -EINVAL;

	case RMNET_IOCTL_GET_LLP:
	case RMNET_IOCTL_GET_OPMODE:
		val = 2; /* IP mode */
		return copy_to_user(data, &val, sizeof(val)) ? -EFAULT : 0;

	case RMNET_IOCTL_GET_QOS:
		val = 0;
		return copy_to_user(data, &val, sizeof(val)) ? -EFAULT : 0;

	case RMNET_IOCTL_FLOW_ENABLE:
	case RMNET_IOCTL_FLOW_DISABLE:
		return -EOPNOTSUPP;

	case RMNET_IOCTL_EXTENDED:
		if (copy_from_user(&ext, data, sizeof(ext)))
			return -EFAULT;

		switch (ext.extended_ioctl) {
		case RMNET_IOCTL_EXT_GET_SUPPORTED_FEATURES:
			ext.u.data = 0x7;
			return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

		case RMNET_IOCTL_EXT_GET_MRU:
			ext.u.data = 1000;
			return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

		case RMNET_IOCTL_EXT_GET_EPID:
			ext.u.data = 1;
			return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

		case RMNET_IOCTL_EXT_GET_DRIVER_NAME:
			memset(ext.u.if_name, 0, sizeof(ext.u.if_name));
			strscpy(ext.u.if_name, "ipa", sizeof(ext.u.if_name));
			return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

		case RMNET_IOCTL_EXT_GET_EP_PAIR:
			/* Match stock ipam.ko: consumer = mapping(APPS_WAN_PROD),
			 * producer = mapping(APPS_WAN_CONS); on this platform
			 * that is endpoint id 2 / 24.
			 */
			ipa_modem_endpoints(netdev, &ep);
			ext.u.ep_pair.consumer_pipe_num = ep.tx;
			ext.u.ep_pair.producer_pipe_num = ep.rx;
			return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

		case RMNET_IOCTL_EXT_GET_SG_SUPPORT:
			ext.u.data = 1;
			return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

		case RMNET_IOCTL_EXT_GET_EPID_LL:
		case RMNET_IOCTL_EXT_GET_EP_PAIR_LL:
			/* The low-latency pipes are not configured by this driver. */
			return -EOPNOTSUPP;

		case RMNET_IOCTL_EXT_SET_OFFLOAD:
			return 0;

		case RMNET_IOCTL_EXT_ADD_MUX_CHANNEL:
			return ipa_modem_add_mux(netdev, ext.u.data);

		case RMNET_IOCTL_EXT_SET_MRU:
		case RMNET_IOCTL_EXT_SET_EGRESS_DATA_FORMAT:
		case RMNET_IOCTL_EXT_SET_INGRESS_DATA_FORMAT:
		case 0x0008 ... 0x000f:
		case RMNET_IOCTL_EXT_SET_SLEEP_STATE:
		case RMNET_IOCTL_EXT_SET_XLAT_DEV_INFO:
		case RMNET_IOCTL_EXT_GET_MTU:
		case RMNET_IOCTL_EXT_SET_MTU:
			return 0;

		default:
			return -EINVAL;
		}

	default:
		return -EOPNOTSUPP;
	}
}

/* Stock QTI boots with a fixed set of rmnet_dataN links created by the IPA
 * net device manager (ipanetm.ko).  Android's data call setup then only needs
 * to find them and assign addresses, so create the same static set here.
 */
void vermeer_ipa_links(struct net_device *netdev)
{
	struct net_device *vnd;
	char name[IFNAMSIZ];
	int i;
	u32 format;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	format = ipa_modem_data_format(netdev);
	rtnl_net_lock(dev_net(netdev));
	for (i = 0; i < 17; i++) {
		snprintf(name, sizeof(name), "rmnet_data%d", i);
		if (__dev_get_by_name(dev_net(netdev), name))
			continue;
		vnd = rmnet_create_vnd_link(netdev, (u16)(i + 1), name, format);
		if (IS_ERR(vnd))
			netdev_warn(netdev, "create %s failed: %ld\n",
				 name, PTR_ERR(vnd));
	}
	rtnl_net_unlock(dev_net(netdev));
}
