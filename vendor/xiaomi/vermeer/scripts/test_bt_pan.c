// SPDX-License-Identifier: GPL-2.0-only
/* Host fixture for Vermeer HCI ACL frames and PAN forwarding. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* CONSTANTS */
#define HCI_CHANNEL_USER 1
#define hci_pi(sk) (sk)
#define IS_ENABLED(option) 1
#define le16_to_cpu(x) (x)
#define hci_skb_pkt_type(skb) ((skb)->type)
#define hci_acl_hdr(skb) (skb)
#define of_machine_is_compatible(name) (!strcmp(machine, name))
#define of_device_is_compatible(node, name) (!strcmp(node, name))

struct device { const char *of_node; };
struct controller { struct { struct device *parent; } dev; };
struct channel { unsigned int channel, mtu; };
struct packet { uint8_t type; uint16_t dlen; };
static const char *machine = "xiaomi,vermeer";

/* BOARD */

typedef uint16_t u16;
/* PAN_MSS */

enum { NFPROTO_IPV4 = 2, NFPROTO_IPV6 = 10, NF_INET_FORWARD = 2 };
struct iface { const char *name; };
#define xt_in(par) (par)
#define xt_hooknum(par) hook
#define xt_net(par) NULL
#define tcpmss_reverse_mtu(net, skb, family) ((void)(net), mtu)
#define dst_mtu(dst) mtu
#define min(a, b) ((a) < (b) ? (a) : (b))
#define net_err_ratelimited(...) ((void)0)
#define XT_TCPMSS_CLAMP_PMTU 65535

static int forward_mss(struct iface *par, int family, int hook, unsigned int mtu, u16 setting)
{
	struct { u16 mss; } rule = { setting }, *info = &rule;
	unsigned int minlen = family == NFPROTO_IPV4 ? 40 : 60;
	u16 newmss;

	/* CLAMP */
	return newmss;
}

static void check_mss(void)
{
	struct iface pan = { "bt-pan" }, other = { "wlan0" };
	const int fwd = NF_INET_FORWARD, v4 = NFPROTO_IPV4;
	const u16 clamp = XT_TCPMSS_CLAMP_PMTU;

	assert(forward_mss(&pan, v4, fwd, 1500, clamp) == 960);
	assert(forward_mss(&pan, v4, fwd, 1000, clamp) == 960);
	assert(forward_mss(&pan, v4, fwd, 940, clamp) == 900);
	assert(forward_mss(&pan, v4, fwd, 1500, 1300) == 1300);
	assert(forward_mss(NULL, v4, fwd, 1500, clamp) == 1460);
	assert(forward_mss(&other, v4, fwd, 1500, clamp) == 1460);
	assert(forward_mss(&pan, NFPROTO_IPV6, fwd, 1500, clamp) == 1440);
	assert(forward_mss(&pan, v4, 3, 1500, clamp) == 1460);
	machine = "other";
	assert(forward_mss(&pan, v4, fwd, 1500, clamp) == 1460);
	machine = "xiaomi,vermeer";
}

static void bind_channel(struct channel *sk, struct controller *hdev, int channel)
{
	/* DETACH */
	sk->channel = channel;
	if (channel == HCI_CHANNEL_USER) {
		/* BIND */
	}
	/* DEFAULT */
}

static int send_frame(struct channel *sk, size_t len, int type, int dlen, bool rebind)
{
	struct packet frame = { type, dlen }, *skb = &frame;
	int err;

	/* LENGTH */
	if (rebind)
		bind_channel(sk, NULL, 0);
	/* RECHECK */
	if (sk->channel == HCI_CHANNEL_USER) {
		/* FRAME */
	}
	return len;
drop:
	return err;
}

int main(void)
{
	struct device parent = { "qcom,wcn7850-bt" };
	struct controller ctrl = { .dev.parent = &parent };
	struct channel sk = { 0 };

	check_mss();

	bind_channel(&sk, &ctrl, HCI_CHANNEL_USER);
	assert(sk.mtu == 1029);
	assert(send_frame(&sk, 3, 2, 0, false) == -EINVAL);
	assert(send_frame(&sk, 1028, 2, 1023, false) == 1028);
	assert(send_frame(&sk, 1029, 2, 1024, false) == 1029);
	assert(send_frame(&sk, 1029, 1, 1024, false) == -EINVAL);
	assert(send_frame(&sk, 1029, 2, 1023, false) == -EINVAL);
	assert(send_frame(&sk, 1030, 2, 1025, false) == -EINVAL);
	assert(send_frame(&sk, 1029, 2, 1024, true) == -EINVAL);
	assert(sk.mtu == 1028);
	assert(send_frame(&sk, 1029, 2, 1024, false) == -EINVAL);

	sk = (struct channel){ 0 };
	machine = "other";
	bind_channel(&sk, &ctrl, HCI_CHANNEL_USER);
	assert(sk.mtu == 1028);
	machine = "xiaomi,vermeer";
	sk = (struct channel){ 0 };
	parent.of_node = "other";
	bind_channel(&sk, &ctrl, HCI_CHANNEL_USER);
	assert(sk.mtu == 1028);
	sk = (struct channel){ 0 };
	ctrl.dev.parent = NULL;
	bind_channel(&sk, &ctrl, HCI_CHANNEL_USER);
	assert(sk.mtu == 1028);
	return 0;
}
