// SPDX-License-Identifier: GPL-2.0-only
/* OS4 miicmpfilter: report outbound Wi-Fi ICMP errors without filtering. */
#include <linux/icmp.h>
#include <linux/ip.h>
#include <linux/netfilter_ipv4.h>
#include <linux/of.h>
#include <net/genetlink.h>
#include <net/ip.h>

static bool enabled;

static int configure(struct sk_buff *skb, struct genl_info *info)
{
	WRITE_ONCE(enabled, info->genlhdr->cmd == 1);
	return 0;
}

static const struct genl_ops ops[] = {
	{ .cmd = 1, .flags = GENL_ADMIN_PERM, .doit = configure },
	{ .cmd = 2, .flags = GENL_ADMIN_PERM, .doit = configure },
};

static const struct genl_multicast_group groups[] = {
	{ .name = "events", .flags = GENL_MCAST_CAP_NET_ADMIN },
};

static struct genl_family family = {
	.name = "icmp_unreach", .version = 1, .maxattr = 3,
	.module = THIS_MODULE, .ops = ops, .n_ops = ARRAY_SIZE(ops),
	.mcgrps = groups, .n_mcgrps = ARRAY_SIZE(groups),
};

static unsigned int observe(void *priv, struct sk_buff *skb, const struct nf_hook_state *state)
{
	struct iphdr quoted, *inner;
	struct icmphdr icmp, *error;
	struct sk_buff *msg;
	const struct iphdr *ip;
	__be16 ports[2], *pair;
	char addr[16];
	void *header;
	int offset;

	if (!READ_ONCE(enabled) || !state->out ||
	    (strcmp(state->out->name, "wlan0") && strcmp(state->out->name, "wlan1")))
		return NF_ACCEPT;
	ip = ip_hdr(skb);
	if (ip->protocol != IPPROTO_ICMP || ip_is_fragment(ip) ||
	    !genl_has_listeners(&family, &init_net, 0))
		return NF_ACCEPT;
	offset = skb_network_offset(skb) + ip->ihl * 4;
	error = skb_header_pointer(skb, offset, sizeof(icmp), &icmp);
	if (!error || error->type != ICMP_DEST_UNREACH)
		return NF_ACCEPT;
	offset += sizeof(icmp);
	inner = skb_header_pointer(skb, offset, sizeof(quoted), &quoted);
	if (!inner || inner->version != 4 || inner->ihl < 5 ||
	    (inner->frag_off & htons(IP_OFFSET)) ||
	    (inner->protocol != IPPROTO_UDP && inner->protocol != IPPROTO_TCP))
		return NF_ACCEPT;
	pair = skb_header_pointer(skb, offset + inner->ihl * 4, sizeof(ports), ports);
	if (!pair)
		return NF_ACCEPT;

	msg = genlmsg_new(128, GFP_ATOMIC);
	if (!msg)
		return NF_ACCEPT;
	header = genlmsg_put(msg, 0, 0, &family, 0, 3);
	snprintf(addr, sizeof(addr), "%pI4", &ip->saddr);
	/* Stock strings omit the trailing NUL and the port is in host order. */
	if (!header || nla_put_u16(msg, 1, ntohs(pair[1])) ||
	    nla_put(msg, 2, strlen(addr), addr) ||
	    nla_put(msg, 3, strlen(state->out->name), state->out->name)) {
		nlmsg_free(msg);
		return NF_ACCEPT;
	}
	genlmsg_end(msg, header);
	genlmsg_multicast(&family, msg, 0, 0, GFP_ATOMIC);
	return NF_ACCEPT;
}

static const struct nf_hook_ops hook = {
	.hook = observe, .pf = NFPROTO_IPV4, .hooknum = NF_INET_POST_ROUTING,
	.priority = NF_IP_PRI_FIRST,
};

static int __init miicmp_init(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	ret = genl_register_family(&family);
	if (ret)
		return ret;
	ret = nf_register_net_hook(&init_net, &hook);
	if (ret)
		genl_unregister_family(&family);
	return ret;
}
late_initcall(miicmp_init);
