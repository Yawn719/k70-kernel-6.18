// SPDX-License-Identifier: GPL-2.0

/* Copyright (c) 2014-2018, The Linux Foundation. All rights reserved.
 * Copyright (C) 2018-2024 Linaro Ltd.
 */

#include <linux/errno.h>
#include <linux/etherdevice.h>
#include <linux/if_arp.h>
#include <linux/if_rmnet.h>
#include <linux/if_link.h>
#include <linux/rtnetlink.h>
#include <linux/netdevice.h>
#include <linux/pm_runtime.h>
#include <linux/skbuff.h>
#include <linux/uaccess.h>
#include <net/pkt_sched.h>

#include <linux/remoteproc/qcom_rproc.h>

#include "ipa.h"
#include "ipa_endpoint.h"
#include "ipa_mem.h"
#include "ipa_modem.h"
#include "ipa_smp2p.h"
#include "ipa_table.h"
#include "ipa_uc.h"

#define IPA_NETDEV_NAME		"rmnet_ipa%d"
#define IPA_NETDEV_TAILROOM	0	/* for padding by mux layer */
#define IPA_NETDEV_TIMEOUT	10	/* seconds */

/* rmnet virtual device helper (drivers/net/ethernet/qualcomm/rmnet) */
extern struct net_device *rmnet_create_vnd_link(struct net_device *real_dev,
						u16 mux_id, const char *name,
						u32 data_format);

#define IPA_RMNET_DATA_FORMAT	(RMNET_FLAGS_INGRESS_DEAGGREGATION | \
				 RMNET_FLAGS_INGRESS_MAP_COMMANDS)

enum ipa_modem_state {
	IPA_MODEM_STATE_STOPPED	= 0,
	IPA_MODEM_STATE_STARTING,
	IPA_MODEM_STATE_RUNNING,
	IPA_MODEM_STATE_STOPPING,
};

/**
 * struct ipa_priv - IPA network device private data
 * @ipa:	IPA pointer
 * @tx:		Transmit endpoint pointer
 * @rx:		Receive endpoint pointer
 * @work:	Work structure used to wake the modem netdev TX queue
 */
struct ipa_priv {
	struct ipa *ipa;
	struct ipa_endpoint *tx;
	struct ipa_endpoint *rx;
	struct work_struct work;
};

static u32 ipa_modem_data_format(struct net_device *netdev)
{
	struct ipa_priv *priv = netdev_priv(netdev);
	u32 format = IPA_RMNET_DATA_FORMAT;

	/* The Kalama modem negotiates QMAP v5 on these IPA endpoints. */
	if (priv->ipa->version == IPA_VERSION_5_5) {
		if (priv->rx->config.checksum)
			format |= RMNET_FLAGS_INGRESS_MAP_CKSUMV5;
		if (priv->tx->config.checksum)
			format |= RMNET_FLAGS_EGRESS_MAP_CKSUMV5;
	}
	return format;
}

/** ipa_open() - Opens the modem network interface */
static int ipa_open(struct net_device *netdev)
{
	struct ipa_priv *priv = netdev_priv(netdev);
	struct ipa *ipa = priv->ipa;
	struct device *dev;
	int ret;

	dev = ipa->dev;
	ret = pm_runtime_get_sync(dev);
	if (ret < 0)
		goto err_power_put;

	ret = ipa_endpoint_enable_one(priv->tx);
	if (ret)
		goto err_power_put;

	ret = ipa_endpoint_enable_one(priv->rx);
	if (ret)
		goto err_disable_tx;

	netif_start_queue(netdev);

	pm_runtime_mark_last_busy(dev);
	(void)pm_runtime_put_autosuspend(dev);

	pr_emerg("K70MODEM: ipa_open %s OK\n", netdev->name);
	return 0;

err_disable_tx:
	ipa_endpoint_disable_one(priv->tx);
err_power_put:
	pm_runtime_put_noidle(dev);
	pr_emerg("K70MODEM: ipa_open %s FAILED ret=%d\n", netdev->name, ret);

	return ret;
}

/** ipa_stop() - Stops the modem network interface. */
static int ipa_stop(struct net_device *netdev)
{
	struct ipa_priv *priv = netdev_priv(netdev);
	struct ipa *ipa = priv->ipa;
	struct device *dev;
	int ret;

	dev = ipa->dev;
	ret = pm_runtime_get_sync(dev);
	if (ret < 0)
		goto out_power_put;

	netif_stop_queue(netdev);

	ipa_endpoint_disable_one(priv->rx);
	ipa_endpoint_disable_one(priv->tx);
out_power_put:
	pm_runtime_mark_last_busy(dev);
	(void)pm_runtime_put_autosuspend(dev);

	return 0;
}

/** ipa_start_xmit() - Transmit an skb
 * @skb:	Socket buffer to be transmitted
 * @netdev:	Network device
 *
 * Return: NETDEV_TX_OK if successful (or dropped), NETDEV_TX_BUSY otherwise

 * Normally NETDEV_TX_OK indicates the buffer was successfully transmitted.
 * If the buffer has an unexpected protocol or its size is out of range it
 * is quietly dropped, returning NETDEV_TX_OK.  NETDEV_TX_BUSY indicates
 * the buffer cannot be sent at this time and should retried later.
 */
static netdev_tx_t
ipa_start_xmit(struct sk_buff *skb, struct net_device *netdev)
{
	struct net_device_stats *stats = &netdev->stats;
	struct ipa_priv *priv = netdev_priv(netdev);
	struct ipa_endpoint *endpoint;
	struct ipa *ipa = priv->ipa;
	u32 skb_len = skb->len;
	struct device *dev;
	int ret;

	if (!skb_len)
		goto err_drop_skb;

	endpoint = ipa->name_map[IPA_ENDPOINT_AP_MODEM_TX];
	if (endpoint->config.qmap && skb->protocol != htons(ETH_P_MAP))
		goto err_drop_skb;

	/* The hardware must be powered for us to transmit, so if we're not
	 * ready we want the network stack to stop queueing until power is
	 * ACTIVE.  Once runtime resume has completed, we inform the network
	 * stack it's OK to try transmitting again.
	 *
	 * We learn from pm_runtime_get() whether the hardware is powered.
	 * If it was not, powering up is either started or already underway.
	 * And in that case we want to disable queueing, expecting it to be
	 * re-enabled once power is ACTIVE.  But runtime PM and network
	 * transmit run concurrently, and if we're not careful the requests
	 * to stop and start queueing could occur in the wrong order.
	 *
	 * For that reason we *always* stop queueing here, *before* the call
	 * to pm_runtime_get().  If we determine here that power is ACTIVE,
	 * we restart queueing before transmitting the SKB.  Otherwise
	 * queueing will eventually be enabled after resume completes.
	 */
	netif_stop_queue(netdev);

	dev = ipa->dev;
	ret = pm_runtime_get(dev);
	if (ret < 1) {
		/* If a resume won't happen, just drop the packet */
		if (ret < 0 && ret != -EINPROGRESS) {
			netif_wake_queue(netdev);
			pm_runtime_put_noidle(dev);
			goto err_drop_skb;
		}

		pm_runtime_put_noidle(dev);

		return NETDEV_TX_BUSY;
	}

	netif_wake_queue(netdev);

	ret = ipa_endpoint_skb_tx(endpoint, skb);

	pm_runtime_mark_last_busy(dev);
	(void)pm_runtime_put_autosuspend(dev);

	if (ret) {
		if (ret != -E2BIG)
			return NETDEV_TX_BUSY;
		goto err_drop_skb;
	}

	stats->tx_packets++;
	stats->tx_bytes += skb_len;

	return NETDEV_TX_OK;

err_drop_skb:
	dev_kfree_skb_any(skb);
	stats->tx_dropped++;

	return NETDEV_TX_OK;
}

void ipa_modem_skb_rx(struct net_device *netdev, struct sk_buff *skb)
{
	struct net_device_stats *stats = &netdev->stats;

	if (skb) {
		skb->dev = netdev;
		skb->protocol = htons(ETH_P_MAP);
		stats->rx_packets++;
		stats->rx_bytes += skb->len;

		(void)netif_receive_skb(skb);
	} else {
		stats->rx_dropped++;
	}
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
			pr_emerg_ratelimited("K70MODEM: ipa_ioctl V2 EGRESS[%u] ep=%u st=%u cs=%u aggr=%u ulso=%u\n",
				 i, params[i].egress_ep_type,
				 params[i].pipe_setup_status,
				 params[i].cs_offload_en,
				 params[i].aggr_en, params[i].ulso_en);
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
			pr_emerg_ratelimited("K70MODEM: ipa_ioctl V2 INGRESS[%u] ep=%u st=%u cs=%u buf=%u agg=%u/%u/%u\n",
				 i, params[i].ingress_ep_type,
				 params[i].pipe_setup_status,
				 params[i].cs_offload_en, params[i].buff_size,
				 params[i].agg_byte_limit,
				 params[i].agg_time_limit,
				 params[i].agg_pkt_limit);
		}

		if (bytes && copy_to_user(u64_to_user_ptr(fmt.ingress_param_ptr),
					  params, bytes))
			return -EFAULT;
		return 0;
	}

	pr_emerg_ratelimited("K70MODEM: ipa_ioctl V2 unknown type=%u size=%u\n",
		 v2.extended_v2_ioctl_type, v2.ioctl_data_size);
	return -EINVAL;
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

	pr_emerg("K70MODEM: ADD_MUX raw=0x%x -> mux=%u name=%s\n",
		 raw, mux_id, name);

	if (__dev_get_by_name(dev_net(netdev), name)) {
		pr_emerg("K70MODEM: %s already exists\n", name);
		return 0;
	}

	rtnl_lock();
	dev = rmnet_create_vnd_link(netdev, mux_id, name, ipa_modem_data_format(netdev));
	rtnl_unlock();

	if (IS_ERR(dev)) {
		pr_emerg("K70MODEM: create %s FAILED err=%ld\n",
			 name, PTR_ERR(dev));
		return (int)PTR_ERR(dev);
	}

	return 0;
}

static int ipa_modem_siocdevprivate(struct net_device *netdev,
				    struct ifreq *ifr,
				    void __user *data, int cmd)
{
	struct ipa_priv *priv = netdev_priv(netdev);
	struct ipa_rmnet_ioctl_ext ext;
	u32 val;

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
			ext.u.ep_pair.consumer_pipe_num = priv->tx->endpoint_id;
			ext.u.ep_pair.producer_pipe_num = priv->rx->endpoint_id;
			pr_emerg_ratelimited("K70MODEM: GET_EP_PAIR c=%u p=%u\n",
				 ext.u.ep_pair.consumer_pipe_num,
				 ext.u.ep_pair.producer_pipe_num);
			return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

		case RMNET_IOCTL_EXT_GET_SG_SUPPORT:
			ext.u.data = 1;
			return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;

		case RMNET_IOCTL_EXT_GET_EPID_LL:
		case RMNET_IOCTL_EXT_GET_EP_PAIR_LL:
			/* The low-latency pipes are not configured by this driver. */
			return -EOPNOTSUPP;

		case RMNET_IOCTL_EXT_SET_OFFLOAD:
			pr_emerg_ratelimited("K70MODEM: ipa_ioctl SET_OFFLOAD flags=0x%x mux=%u\n",
				 ext.u.offload_params.flags,
				 ext.u.offload_params.mux_id);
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

static const struct net_device_ops ipa_modem_ops = {
	.ndo_open		= ipa_open,
	.ndo_stop		= ipa_stop,
	.ndo_start_xmit		= ipa_start_xmit,
	.ndo_siocdevprivate	= ipa_modem_siocdevprivate,
};

/** ipa_modem_netdev_setup() - netdev setup function for the modem */
static void ipa_modem_netdev_setup(struct net_device *netdev)
{
	netdev->netdev_ops = &ipa_modem_ops;

	netdev->header_ops = NULL;
	netdev->type = ARPHRD_RAWIP;
	netdev->hard_header_len = 0;
	netdev->min_header_len = ETH_HLEN;
	netdev->min_mtu = ETH_MIN_MTU;
	netdev->max_mtu = 16384;
	netdev->mtu = 2000;
	netdev->addr_len = 0;
	netdev->tx_queue_len = DEFAULT_TX_QUEUE_LEN;
	netdev->flags &= ~(IFF_BROADCAST | IFF_MULTICAST);
	netdev->priv_flags |= IFF_TX_SKB_SHARING;
	eth_broadcast_addr(netdev->broadcast);

	/* The endpoint is configured for QMAP */
	netdev->needed_headroom = sizeof(struct rmnet_map_header);
	netdev->needed_tailroom = IPA_NETDEV_TAILROOM;
	netdev->watchdog_timeo = IPA_NETDEV_TIMEOUT * HZ;
	netdev->hw_features = NETIF_F_SG;
}

/** ipa_modem_suspend() - suspend callback
 * @netdev:	Network device
 *
 * Suspend the modem's endpoints.
 */
void ipa_modem_suspend(struct net_device *netdev)
{
	struct ipa_priv *priv;

	if (!(netdev->flags & IFF_UP))
		return;

	priv = netdev_priv(netdev);
	ipa_endpoint_suspend_one(priv->rx);
	ipa_endpoint_suspend_one(priv->tx);
}

/**
 * ipa_modem_wake_queue_work() - enable modem netdev queue
 * @work:	Work structure
 *
 * Re-enable transmit on the modem network device.  This is called
 * in (power management) work queue context, scheduled when resuming
 * the modem.  We can't enable the queue directly in ipa_modem_resume()
 * because transmits restart the instant the queue is awakened; but the
 * device power state won't be ACTIVE until *after* ipa_modem_resume()
 * returns.  A transmit restarted before that would stop the queue
 * again and get -EINPROGRESS from pm_runtime_get(), and with this
 * work having already run, nothing would ever wake the queue again.
 * So wait for the resume to complete before waking the queue.
 */
static void ipa_modem_wake_queue_work(struct work_struct *work)
{
	struct ipa_priv *priv = container_of(work, struct ipa_priv, work);
	struct device *dev = priv->ipa->dev;
	int ret;

	ret = pm_runtime_get_sync(dev);

	/* Wake the queue even if the device could not be resumed, so
	 * that pending packets are dropped by the transmit path rather
	 * than stranded behind a stopped queue.
	 */
	netif_wake_queue(priv->tx->netdev);

	if (ret < 0)
		pm_runtime_put_noidle(dev);
	else
		(void)pm_runtime_put_autosuspend(dev);
}

/** ipa_modem_resume() - resume callback for runtime_pm
 * @dev: pointer to device
 *
 * Resume the modem's endpoints.
 */
void ipa_modem_resume(struct net_device *netdev)
{
	struct ipa_priv *priv;

	if (!(netdev->flags & IFF_UP))
		return;

	priv = netdev_priv(netdev);
	ipa_endpoint_resume_one(priv->tx);
	ipa_endpoint_resume_one(priv->rx);

	/* Arrange for the TX queue to be restarted */
	(void)queue_pm_work(&priv->work);
}

/* Stock QTI boots with a fixed set of rmnet_dataN links created by the IPA
 * net device manager (ipanetm.ko).  Android's data call setup then only needs
 * to find them and assign addresses, so create the same static set here.
 */
static void ipa_modem_create_static_links(struct net_device *netdev)
{
	struct net_device *vnd;
	char name[IFNAMSIZ];
	int i;

	u32 format = ipa_modem_data_format(netdev);

	pr_emerg("K70MODEM: rmnet IPA initial format=0x%x\n", format);
	rtnl_lock();
	for (i = 0; i < 17; i++) {
		snprintf(name, sizeof(name), "rmnet_data%d", i);
		if (__dev_get_by_name(dev_net(netdev), name))
			continue;
		vnd = rmnet_create_vnd_link(netdev, (u16)(i + 1), name, format);
		if (IS_ERR(vnd))
			pr_emerg("K70MODEM: static %s FAILED err=%ld\n",
				 name, PTR_ERR(vnd));
	}
	rtnl_unlock();
}

int ipa_modem_start(struct ipa *ipa)
{
	enum ipa_modem_state state;
	struct net_device *netdev;
	struct ipa_priv *priv;
	int ret;

	/* Only attempt to start the modem if it's stopped */
	state = atomic_cmpxchg(&ipa->modem_state, IPA_MODEM_STATE_STOPPED,
			       IPA_MODEM_STATE_STARTING);

	/* Silently ignore attempts when running, or when changing state */
	if (state != IPA_MODEM_STATE_STOPPED)
		return 0;

	netdev = alloc_netdev(sizeof(struct ipa_priv), IPA_NETDEV_NAME,
			      NET_NAME_UNKNOWN, ipa_modem_netdev_setup);
	if (!netdev) {
		ret = -ENOMEM;
		goto out_set_state;
	}

	SET_NETDEV_DEV(netdev, ipa->dev);
	priv = netdev_priv(netdev);
	priv->ipa = ipa;
	priv->tx = ipa->name_map[IPA_ENDPOINT_AP_MODEM_TX];
	priv->rx = ipa->name_map[IPA_ENDPOINT_AP_MODEM_RX];
	INIT_WORK(&priv->work, ipa_modem_wake_queue_work);

	priv->tx->netdev = netdev;
	priv->rx->netdev = netdev;

	ipa->modem_netdev = netdev;

	ret = register_netdev(netdev);
	if (ret) {
		ipa->modem_netdev = NULL;
		priv->rx->netdev = NULL;
		priv->tx->netdev = NULL;

		free_netdev(netdev);
	} else {
		ipa_modem_create_static_links(netdev);
	}

out_set_state:
	if (ret)
		atomic_set(&ipa->modem_state, IPA_MODEM_STATE_STOPPED);
	else
		atomic_set(&ipa->modem_state, IPA_MODEM_STATE_RUNNING);
	smp_mb__after_atomic();

	return ret;
}

int ipa_modem_stop(struct ipa *ipa)
{
	struct net_device *netdev = ipa->modem_netdev;
	enum ipa_modem_state state;

	/* Only attempt to stop the modem if it's running */
	state = atomic_cmpxchg(&ipa->modem_state, IPA_MODEM_STATE_RUNNING,
			       IPA_MODEM_STATE_STOPPING);

	/* Silently ignore attempts when already stopped */
	if (state == IPA_MODEM_STATE_STOPPED)
		return 0;

	/* If we're somewhere between stopped and starting, we're busy */
	if (state != IPA_MODEM_STATE_RUNNING)
		return -EBUSY;

	/* Clean up the netdev and endpoints if it was started */
	if (netdev) {
		struct ipa_priv *priv = netdev_priv(netdev);

		cancel_work_sync(&priv->work);
		/* If it was opened, stop it first */
		if (netdev->flags & IFF_UP)
			(void)ipa_stop(netdev);
		unregister_netdev(netdev);

		ipa->modem_netdev = NULL;
		priv->rx->netdev = NULL;
		priv->tx->netdev = NULL;

		free_netdev(netdev);
	}

	atomic_set(&ipa->modem_state, IPA_MODEM_STATE_STOPPED);
	smp_mb__after_atomic();

	return 0;
}

/* Treat a "clean" modem stop the same as a crash */
static void ipa_modem_crashed(struct ipa *ipa)
{
	struct device *dev = ipa->dev;
	bool command_timeout = false;
	int ret;

	/* Prevent the modem from triggering a call to ipa_setup() */
	ipa_smp2p_irq_disable_setup(ipa);

	ret = pm_runtime_get_sync(dev);
	if (ret < 0) {
		dev_err(dev, "error %d getting power to handle crash\n", ret);
		goto out_power_put;
	}

	ipa_endpoint_modem_pause_all(ipa, true);

	ipa_endpoint_modem_hol_block_clear_all(ipa);

	ret = ipa_table_reset(ipa, true);
	if (ret == -ETIMEDOUT)
		goto out_resume_endpoints;

	ret = ipa_table_hash_flush(ipa);
	if (ret)
		dev_err(dev, "error %d flushing hash caches\n", ret);

	if (ret == -ETIMEDOUT)
		goto out_resume_endpoints;

	ret = ipa_endpoint_modem_exception_reset_all(ipa);
	if (ret)
		dev_err(dev, "error %d resetting exception endpoint\n", ret);

out_resume_endpoints:
	command_timeout = ret == -ETIMEDOUT;
	if (command_timeout)
		dev_err(dev, "IPA command timed out during modem recovery\n");
	ipa_endpoint_modem_pause_all(ipa, false);

	ret = ipa_modem_stop(ipa);
	if (ret)
		dev_err(dev, "error %d stopping modem\n", ret);

	if (command_timeout)
		goto out_power_put;

	/* Now prepare for the next modem boot */
	ret = ipa_mem_zero_modem(ipa);
	if (ret)
		dev_err(dev, "error %d zeroing modem memory regions\n", ret);

out_power_put:
	pm_runtime_mark_last_busy(dev);
	(void)pm_runtime_put_autosuspend(dev);
}

static int ipa_modem_notify(struct notifier_block *nb, unsigned long action,
			    void *data)
{
	struct ipa *ipa = container_of(nb, struct ipa, nb);
	struct qcom_ssr_notify_data *notify_data = data;
	struct device *dev = ipa->dev;

	switch (action) {
	case QCOM_SSR_BEFORE_POWERUP:
		dev_info(dev, "received modem starting event\n");
		ipa_uc_power(ipa);
		ipa_smp2p_notify_reset(ipa);
		break;

	case QCOM_SSR_AFTER_POWERUP:
		dev_info(dev, "received modem running event\n");
		break;

	case QCOM_SSR_BEFORE_SHUTDOWN:
		dev_info(dev, "received modem %s event\n",
			 notify_data->crashed ? "crashed" : "stopping");
		if (ipa->setup_complete)
			ipa_modem_crashed(ipa);
		break;

	case QCOM_SSR_AFTER_SHUTDOWN:
		dev_info(dev, "received modem offline event\n");
		break;

	default:
		dev_err(dev, "received unrecognized event %lu\n", action);
		break;
	}

	return NOTIFY_OK;
}

int ipa_modem_config(struct ipa *ipa)
{
	void *notifier;

	ipa->nb.notifier_call = ipa_modem_notify;

	notifier = qcom_register_ssr_notifier("mpss", &ipa->nb);
	if (IS_ERR(notifier))
		return PTR_ERR(notifier);

	ipa->notifier = notifier;

	return 0;
}

void ipa_modem_deconfig(struct ipa *ipa)
{
	struct device *dev = ipa->dev;
	int ret;

	ret = qcom_unregister_ssr_notifier(ipa->notifier, &ipa->nb);
	if (ret)
		dev_err(dev, "error %d unregistering notifier", ret);

	ipa->notifier = NULL;
	memset(&ipa->nb, 0, sizeof(ipa->nb));
}
