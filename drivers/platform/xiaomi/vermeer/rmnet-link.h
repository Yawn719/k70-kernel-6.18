/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2013-2018, The Linux Foundation. All rights reserved.
 *
 * RMNET configuration engine
 */

#ifndef VERMEER_RMNET_LINK_H
#define VERMEER_RMNET_LINK_H

#include <linux/of.h>

/* Stock Qualcomm rmnet_core.ko vendor RTNL attributes (attrs 3..5) */
#define IFLA_RMNET_VENDOR_QMI_FLOW	3
#define IFLA_RMNET_VENDOR_UL_AGG	4
#define IFLA_RMNET_VENDOR_LL_MODE	5
#define IFLA_RMNET_VENDOR_MAX		5

struct rmnet_vendor_ul_agg {
	u16 size;
	u8 count;
	u8 features;
	u32 time_ns;
} __packed;

static const struct nla_policy vermeer_rmnet_policy[IFLA_RMNET_VENDOR_MAX + 1] = {
	[IFLA_RMNET_MUX_ID]		= { .type = NLA_U16 },
	[IFLA_RMNET_FLAGS]		= { .len = sizeof(struct ifla_rmnet_flags) },
	[IFLA_RMNET_VENDOR_QMI_FLOW]	= { .type = NLA_UNSPEC },
	[IFLA_RMNET_VENDOR_UL_AGG]	= { .len = sizeof(struct rmnet_vendor_ul_agg) },
	[IFLA_RMNET_VENDOR_LL_MODE]	= { .type = NLA_U8 },
};

/* Translate QTI downstream IFLA_RMNET_FLAGS bit layout to mainline flags.
 * Downstream QTI rmnet_core.ko/netmgrd uses bit 5 for ingress coalescing,
 * bit 6 for EGRESS_MAP_CKSUMV5 (mainline uses bit 5), bit 7 for ingress v5
 * / ULSO, and bits 26..31 for DL marker & UL aggregation, and librmnetctl
 * sends mask == flags to replace port->data_format.
 */
static u32 rmnet_apply_flags(u32 cur_format, const struct ifla_rmnet_flags *f)
{
	u32 raw = f->flags & f->mask;
	u32 out;

	if (rmnet_link_ops.policy == vermeer_rmnet_policy &&
	    (raw & (BIT(6) | BIT(7) | 0xFC000000U))) {
		out = raw & (RMNET_FLAGS_INGRESS_DEAGGREGATION |
			     RMNET_FLAGS_INGRESS_MAP_COMMANDS |
			     RMNET_FLAGS_INGRESS_MAP_CKSUMV4 |
			     RMNET_FLAGS_EGRESS_MAP_CKSUMV4);
		if (raw & (BIT(4) | BIT(5) | BIT(7)))
			out |= RMNET_FLAGS_INGRESS_MAP_CKSUMV5;
		if (raw & BIT(6))
			out |= RMNET_FLAGS_EGRESS_MAP_CKSUMV5;
		return out;
	}

	out = cur_format;
	out &= ~f->mask;
	out |= raw;
	return out;
}

static int vermeer_rmnet_validate(struct nlattr *tb[], struct nlattr *data[],
			       struct netlink_ext_ack *extack)
{
	u16 mux_id;

	if (!data) {
		NL_SET_ERR_MSG_MOD(extack, "RMNET data not specified");
		return -EINVAL;
	}

	if (data[IFLA_RMNET_MUX_ID]) {
		mux_id = nla_get_u16(data[IFLA_RMNET_MUX_ID]);
		if (mux_id > (RMNET_MAX_LOGICAL_EP - 1)) {
			NL_SET_ERR_MSG_MOD(extack, "invalid MUX ID");
			return -ERANGE;
		}
	}

	return 0;
}

/* Set the policy before registration, while the ops are still private. */
static void vermeer_rmnet_init(struct rtnl_link_ops *ops)
{
	if (!IS_ENABLED(CONFIG_XIAOMI_VERMEER) || !of_machine_is_compatible("xiaomi,vermeer"))
		return;

	ops->maxtype = IFLA_RMNET_VENDOR_MAX;
	ops->policy = vermeer_rmnet_policy;
	ops->validate = vermeer_rmnet_validate;
}
#endif
