// SPDX-License-Identifier: GPL-2.0-only
// Adapted from lordkryzen/kurukurunel-xaga 59e5d19da3167df692656921db93e49599cafcea
#include <linux/hashtable.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/module.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <linux/of.h>
#include <linux/workqueue.h>
#include <net/addrconf.h>
#include <net/genetlink.h>
#include <net/ip.h>
#include <net/ipv6.h>
#include <net/netfilter/nf_socket.h>
#include <net/sock.h>
#include "minet_wire.h"
#include "millet_packet.h"

#define MINET_UIDS 64
#define MINET_FLOWS 256
struct tracked_flow {
	struct hlist_node hash;
	struct list_head list;
	u32 uid;
	struct minet_flow wire;
};
static DEFINE_HASHTABLE(flows, 8);
static LIST_HEAD(flow_list);
static DEFINE_SPINLOCK(flow_lock);
static u32 watched_uids[MINET_UIDS];
static unsigned int flow_count;
static unsigned int active_apps;
static struct genl_family minet_family;
static void publish_flows(struct work_struct *work);
static DECLARE_DEFERRABLE_WORK(report_work, publish_flows);

static bool uid_watched(u32 uid)
{
	int i;

	for (i = 0; i < MINET_UIDS; i++)
		if (watched_uids[i] == uid)
			return true;
	return false;
}

static void remove_flows(u32 uid)
{
	struct tracked_flow *flow, *next;

	list_for_each_entry_safe(flow, next, &flow_list, list) {
		if (uid && flow->uid != uid)
			continue;
		hash_del(&flow->hash);
		list_del(&flow->list);
		flow_count--;
		kfree(flow);
	}
}

static int configure_apps(struct sk_buff *skb, struct genl_info *info)
{
	const struct minet_command *command;
	u32 new_uids[MINET_UIDS];
	unsigned int i, j, length;
	int ret = 0;

	if (!info->attrs[1])
		return -EINVAL;
	length = nla_len(info->attrs[1]);
	command = nla_data(info->attrs[1]);
	if (length < sizeof(*command) || command->version != 1 ||
	    command->operation < 1 || command->operation > 3 ||
	    command->count > MINET_UIDS ||
	    length != sizeof(*command) + command->count * sizeof(u32))
		return -EINVAL;
	for (i = 0; i < command->count; i++)
		if (!command->uids[i] || !uid_valid(make_kuid(&init_user_ns, command->uids[i])))
			return -EINVAL;
	spin_lock_bh(&flow_lock);
	memcpy(new_uids, watched_uids, sizeof(new_uids));
	if (command->operation == 3) {
		memset(watched_uids, 0, sizeof(watched_uids));
		remove_flows(0);
		WRITE_ONCE(active_apps, 0);
		goto out;
	}
	for (i = 0; i < command->count; i++) {
		int available = -1;

		for (j = 0; j < MINET_UIDS; j++) {
			if (new_uids[j] == command->uids[i])
				break;
			if (!new_uids[j] && available < 0)
				available = j;
		}
		if (command->operation == 2) {
			if (j < MINET_UIDS)
				new_uids[j] = 0;
		} else if (j == MINET_UIDS) {
			if (available < 0) {
				ret = -ENOSPC;
				goto out;
			}
			new_uids[available] = command->uids[i];
		}
	}
	memcpy(watched_uids, new_uids, sizeof(new_uids));
	WRITE_ONCE(active_apps, !!memchr_inv(watched_uids, 0, sizeof(watched_uids)));
	if (command->operation == 2)
		for (i = 0; i < command->count; i++)
			remove_flows(command->uids[i]);
out:
	spin_unlock_bh(&flow_lock);
	return ret;
}

/* OS4 traffic-class notifications are scoped to wlan0. Do not alter skb marks. */
struct tc_request {
	u32 version, mask, white, black, user_offset, app_start;
};

struct tc_change {
	u8 type, op;
	u16 reserved;
	u32 uid;
};

struct tc_entry {
	u32 uid;
	u8 type;
} __packed;

static struct tc_request tc;
static struct tc_entry entries[512];
static unsigned int nr_entries;
static DEFINE_SPINLOCK(tc_lock);
static bool busy;
static u32 last_uid;
static unsigned long idle_at;
static void idle_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(idle_work, idle_work_fn);

static void send_activity(bool active)
{
	struct {
		char label[28];
		u8 active, pad[3];
		u64 timestamp;
		u32 uid, reserved;
	} event = { .label = "tc_high", .active = active,
		    .timestamp = ktime_get_boottime_ns(), .uid = last_uid };
	struct sk_buff *skb;
	void *hdr;

	skb = genlmsg_new(nla_total_size(sizeof(event)), GFP_ATOMIC);
	if (!skb)
		return;
	hdr = genlmsg_put(skb, 0, 0, &minet_family, 0, 4);
	if (!hdr || nla_put(skb, 1, sizeof(event), &event)) {
		kfree_skb(skb);
		return;
	}
	genlmsg_end(skb, hdr);
	genlmsg_multicast(&minet_family, skb, 0, 0, GFP_ATOMIC);
}

static void idle_work_fn(struct work_struct *work)
{
	unsigned long now = jiffies;

	guard(spinlock_bh)(&tc_lock);
	if (!busy)
		return;
	if (time_before(now, idle_at)) {
		mod_delayed_work(system_wq, &idle_work, idle_at - now);
		return;
	}
	busy = false;
	send_activity(false);
}

static void note_activity(u32 uid)
{
	unsigned int i;

	guard(spinlock_bh)(&tc_lock);
	if (!tc.version)
		return;
	for (i = 0; i < nr_entries; i++) {
		if (entries[i].uid != uid || !(entries[i].type & 1))
			continue;
		idle_at = jiffies + 3 * HZ;
		last_uid = uid;
		if (!busy) {
			busy = true;
			send_activity(true);
			mod_delayed_work(system_wq, &idle_work, 3 * HZ);
		}
		break;
	}
}

static int tc_reply(struct genl_info *info, int attr, const void *data, size_t size)
{
	struct sk_buff *skb = genlmsg_new(nla_total_size(size), GFP_KERNEL);
	void *hdr;

	if (!skb)
		return -ENOMEM;
	hdr = genlmsg_put_reply(skb, info, &minet_family, 0, 7);
	if (!hdr || nla_put(skb, attr, size, data)) {
		kfree_skb(skb);
		return -EMSGSIZE;
	}
	genlmsg_end(skb, hdr);
	return genlmsg_reply(skb, info);
}

static int tc_enable(struct sk_buff *skb, struct genl_info *info)
{
	const struct tc_request *req;
	u32 reply[3] = {};

	if (!info->attrs[1] || nla_len(info->attrs[1]) != sizeof(*req))
		return -EINVAL;
	req = nla_data(info->attrs[1]);
	spin_lock_bh(&tc_lock);
	if (req->version > 1) {
		reply[1] = 3;
	} else if (req->version && tc.version) {
		reply[1] = 1;
	} else {
		tc.mask = req->mask;
		tc.white = req->white;
		tc.black = req->black;
		tc.user_offset = req->user_offset;
		tc.app_start = req->app_start;
		WRITE_ONCE(tc.version, req->version);
		if (!tc.version && busy) {
			busy = false;
			send_activity(false);
		}
	}
	reply[0] = tc.version;
	spin_unlock_bh(&tc_lock);
	return tc_reply(info, 1, reply, sizeof(reply));
}

static int tc_update(struct sk_buff *skb, struct genl_info *info)
{
	const struct tc_change *req;
	unsigned int i;

	if (!info->attrs[1] || nla_len(info->attrs[1]) != sizeof(*req))
		return -EINVAL;
	req = nla_data(info->attrs[1]);
	if (req->type >= 16 || req->op < 1 || req->op > 3)
		return -EINVAL;
	guard(spinlock_bh)(&tc_lock);
	if (req->op == 3) {
		nr_entries = 0;
		return 0;
	}
	for (i = 0; i < nr_entries; i++)
		if (entries[i].uid == req->uid)
			break;
	if (req->op == 2) {
		if (i == nr_entries)
			return -ENOENT;
		entries[i].type &= ~req->type;
		if (!entries[i].type)
			entries[i] = entries[--nr_entries];
	} else if (i < nr_entries) {
		entries[i].type |= req->type;
	} else if (nr_entries < ARRAY_SIZE(entries)) {
		entries[nr_entries++] = (struct tc_entry){req->uid, req->type};
	} else {
		return -ENOSPC;
	}
	return 0;
}

/* Generic netlink serializes control operations. Packet hooks only read entries. */
static int tc_dump(struct sk_buff *skb, struct genl_info *info)
{
	struct {
		struct tc_request config;
		u32 max_version, timeout;
		char label[28], iface[16];
		u8 mask[16];
	} cfg = { .config = tc, .max_version = 1, .timeout = 3, .label = "tc_high",
		  .iface = "wlan0", .mask = { [0 ... 5] = 0xff } };
	struct {
		u32 version, count;
		struct tc_entry list[];
	} *msg;
	u32 status = 3;
	int ret;

	msg = kmalloc(struct_size(msg, list, nr_entries), GFP_KERNEL);
	if (!msg)
		return -ENOMEM;
	msg->version = 1;
	msg->count = nr_entries;
	memcpy(msg->list, entries, nr_entries * sizeof(*entries));
	ret = tc_reply(info, 3, &cfg, sizeof(cfg));
	if (!ret)
		ret = tc_reply(info, 4, msg, struct_size(msg, list, nr_entries));
	kfree(msg);
	return ret ?: tc_reply(info, 2, &status, sizeof(status));
}

static const struct nla_policy minet_policy[2] = {
	[1] = { .type = NLA_BINARY, .len = sizeof(struct minet_command) + MINET_UIDS * 4 },
};
static const struct genl_ops minet_ops[] = {
	{ .cmd = 1, .flags = GENL_ADMIN_PERM, .policy = minet_policy,
	  .maxattr = 1, .doit = configure_apps },
	{ .cmd = 3, .flags = GENL_ADMIN_PERM, .policy = minet_policy,
	  .maxattr = 1, .doit = tc_enable },
	{ .cmd = 5, .flags = GENL_ADMIN_PERM, .policy = minet_policy,
	  .maxattr = 1, .doit = tc_update },
	{ .cmd = 6, .flags = GENL_ADMIN_PERM, .policy = minet_policy,
	  .maxattr = 1, .doit = tc_dump },
};
static const struct genl_multicast_group minet_groups[] = {
	{ .name = "minet_event", .flags = GENL_MCAST_CAP_NET_ADMIN },
};
static struct genl_family minet_family = {
	.name = "minet_genl", .version = 1, .maxattr = 1,
	.module = THIS_MODULE, .ops = minet_ops, .n_ops = ARRAY_SIZE(minet_ops),
	.mcgrps = minet_groups, .n_mcgrps = ARRAY_SIZE(minet_groups),
};

static void publish_flows(struct work_struct *work)
{
	LIST_HEAD(snapshot);
	struct tracked_flow *flow, *next;
	struct minet_report *report;
	struct sk_buff *skb;
	void *header;

	report = kzalloc(struct_size(report, flows, MINET_FLOWS), GFP_KERNEL);
	if (!report)
		goto retry;
	spin_lock_bh(&flow_lock);
	list_splice_init(&flow_list, &snapshot);
	list_for_each_entry(flow, &snapshot, list)
		hash_del(&flow->hash);
	flow_count = 0;
	spin_unlock_bh(&flow_lock);
	while (!list_empty(&snapshot)) {
		flow = list_first_entry(&snapshot, struct tracked_flow, list);
		memset(report, 0, sizeof(*report));
		report->version = 1;
		report->uid = flow->uid;
		list_for_each_entry_safe(flow, next, &snapshot, list) {
			if (flow->uid != report->uid)
				continue;
			report->flows[report->count++] = flow->wire;
			list_del(&flow->list);
			kfree(flow);
		}
		skb = genlmsg_new(nla_total_size(struct_size(report, flows, report->count)), GFP_KERNEL);
		if (!skb) {
			continue;
		}
		header = genlmsg_put(skb, 0, 0, &minet_family, 0, 2);
		if (!header || nla_put(skb, 1, struct_size(report, flows, report->count), report)) {
			kfree_skb(skb);
			continue;
		}
		genlmsg_end(skb, header);
		genlmsg_multicast(&minet_family, skb, 0, 0, GFP_KERNEL);
	}
	kfree(report);
	return;
retry:
	schedule_delayed_work(&report_work, 5 * HZ);
}

static bool packet_tuple(struct sk_buff *skb, u8 family, bool incoming,
			 struct minet_flow *flow)
{
	struct { __be16 source, dest; } port_buffer, *ports;
	unsigned int offset;
	int protocol, network_offset = skb_network_offset(skb);

	if (network_offset < 0)
		return false;
	if (family == NFPROTO_IPV4) {
		struct iphdr ip_buffer, *ip;
		__be32 remote;

		ip = skb_header_pointer(skb, network_offset, sizeof(ip_buffer), &ip_buffer);
		if (!ip || ip->version != 4 || ip->ihl < 5 || ip_is_fragment(ip))
			return false;
		protocol = ip->protocol;
		offset = network_offset + ip->ihl * 4;
		remote = incoming ? ip->saddr : ip->daddr;
		if (ipv4_is_loopback(remote) || ipv4_is_multicast(remote) ||
		    ipv4_is_lbcast(remote) || ipv4_is_zeronet(remote) ||
		    ipv4_is_private_10(remote) || ipv4_is_private_172(remote) ||
		    ipv4_is_private_192(remote) || ipv4_is_linklocal_169(remote))
			return false;
		flow->family = AF_INET;
		memcpy(flow->local_address, incoming ? &ip->daddr : &ip->saddr, 4);
		memcpy(flow->remote_address, &remote, 4);
	} else {
		struct ipv6hdr ip_buffer, *ip;
		const struct in6_addr *remote;
		unsigned short fragment_offset = 0;

		ip = skb_header_pointer(skb, network_offset, sizeof(ip_buffer), &ip_buffer);
		if (!ip || ip->version != 6)
			return false;
		offset = 0;
		protocol = ipv6_find_hdr(skb, &offset, -1, &fragment_offset, NULL);
		if (protocol < 0 || fragment_offset)
			return false;
		remote = incoming ? &ip->saddr : &ip->daddr;
		if (ipv6_addr_type(remote) &
		    (IPV6_ADDR_MULTICAST | IPV6_ADDR_LOOPBACK | IPV6_ADDR_LINKLOCAL))
			return false;
		flow->family = AF_INET6;
		memcpy(flow->local_address, incoming ? &ip->daddr : &ip->saddr, 16);
		memcpy(flow->remote_address, remote, 16);
	}
	if (protocol != IPPROTO_TCP && protocol != IPPROTO_UDP)
		return false;
	ports = skb_header_pointer(skb, offset, sizeof(port_buffer), &port_buffer);
	if (!ports)
		return false;
	flow->protocol = protocol;
	flow->local_port = ntohs(incoming ? ports->dest : ports->source);
	flow->remote_port = ntohs(incoming ? ports->source : ports->dest);
	return true;
}

/* nf_sk_lookup_slow can also return a TCP socket for a quoted ICMP error. */
static bool incoming_tcp(struct sk_buff *skb, u8 family)
{
	unsigned int offset = 0;
	unsigned short frag = 0;

	if (family == NFPROTO_IPV4)
		return ip_hdr(skb)->protocol == IPPROTO_TCP;
	return ipv6_find_hdr(skb, &offset, -1, &frag, NULL) == IPPROTO_TCP && !frag;
}

static unsigned int observe_packet(void *unused, struct sk_buff *skb,
				   const struct nf_hook_state *state)
{
	struct minet_flow wire = {};
	struct tracked_flow *flow;
	struct sock *sk;
	u32 uid, key;
	bool incoming = state->hook == NF_INET_LOCAL_IN;
	bool wifi = incoming && READ_ONCE(tc.version) && state->in &&
		    !strcmp(state->in->name, "wlan0");
	bool watch = incoming && millet_watching_tcp() && incoming_tcp(skb, state->pf);

	if (!wifi && !watch && !READ_ONCE(active_apps))
		return NF_ACCEPT;
	if (incoming) {
		sk = state->pf == NFPROTO_IPV4 ?
			nf_sk_lookup_slow_v4(state->net, skb, state->in) :
			nf_sk_lookup_slow_v6(state->net, skb, state->in);
	} else {
		sk = skb_to_full_sk(skb);
		if (sk && !sk_fullsock(sk))
			return NF_ACCEPT;
	}
	if (!sk)
		return NF_ACCEPT;
	if (!sk_fullsock(sk)) {
		sock_gen_put(sk);
		return NF_ACCEPT;
	}
	uid = __kuid_val(sk_uid(sk));
	if (watch && sk->sk_protocol == IPPROTO_TCP)
		millet_tcp_input(uid);
	if (incoming)
		sock_gen_put(sk);
	if (!uid)
		return NF_ACCEPT;
	if (wifi)
		note_activity(uid);
	if (!READ_ONCE(active_apps))
		return NF_ACCEPT;
	spin_lock_bh(&flow_lock);
	if (!uid_watched(uid)) {
		spin_unlock_bh(&flow_lock);
		return NF_ACCEPT;
	}
	spin_unlock_bh(&flow_lock);
	if (!packet_tuple(skb, state->pf, incoming, &wire))
		return NF_ACCEPT;
	key = uid ^ wire.protocol ^ wire.local_port;
	spin_lock_bh(&flow_lock);
	if (!uid_watched(uid))
		goto out;
	hash_for_each_possible(flows, flow, hash, key)
		if (flow->uid == uid && !memcmp(&flow->wire, &wire, offsetof(struct minet_flow, rx_packets)))
			goto count;
	if (flow_count == MINET_FLOWS) {
		goto out;
	}
	flow = kzalloc(sizeof(*flow), GFP_ATOMIC);
	if (!flow) {
		goto out;
	}
	flow->uid = uid;
	flow->wire = wire;
	hash_add(flows, &flow->hash, key);
	list_add_tail(&flow->list, &flow_list);
	if (!flow_count++)
		schedule_delayed_work(&report_work, 5 * HZ);
count:
	if (incoming) {
		flow->wire.rx_packets++;
		flow->wire.rx_bytes += skb->len;
	} else {
		flow->wire.tx_packets++;
		flow->wire.tx_bytes += skb->len;
	}
out:
	spin_unlock_bh(&flow_lock);
	return NF_ACCEPT;
}

static const struct nf_hook_ops minet_hooks[] = {
	{ .hook = observe_packet, .pf = NFPROTO_IPV4, .hooknum = NF_INET_LOCAL_IN, .priority = NF_IP_PRI_LAST },
	{ .hook = observe_packet, .pf = NFPROTO_IPV4, .hooknum = NF_INET_LOCAL_OUT, .priority = NF_IP_PRI_LAST },
	{ .hook = observe_packet, .pf = NFPROTO_IPV6, .hooknum = NF_INET_LOCAL_IN, .priority = NF_IP6_PRI_LAST },
	{ .hook = observe_packet, .pf = NFPROTO_IPV6, .hooknum = NF_INET_LOCAL_OUT, .priority = NF_IP6_PRI_LAST },
};
static int __init minet_init(void)
{
	int ret;

	static_assert(sizeof(struct minet_flow) == 56);
	static_assert(sizeof(struct minet_report) == 12);
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	ret = nf_register_net_hooks(&init_net, minet_hooks, ARRAY_SIZE(minet_hooks));
	if (ret)
		return ret;
	ret = genl_register_family(&minet_family);
	if (ret)
		nf_unregister_net_hooks(&init_net, minet_hooks, ARRAY_SIZE(minet_hooks));
	return ret;
}
late_initcall(minet_init);
