// SPDX-License-Identifier: GPL-2.0-only
/*
 * Qualcomm SM8550 TME HWKM transport-key broadcast over QMP.
 *
 * QMP and TME message definitions are from Qualcomm's msm_qmp.c and
 * tmecom drivers (Copyright (c) 2022 Qualcomm Innovation Center, Inc.).
 * The link and channel handshake follow the mainline Qualcomm AOSS QMP
 * implementation (Copyright (c) 2019, Linaro Ltd).
 */

#include <linux/device.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/mailbox_client.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/soc/qcom/smem.h>
#include <linux/wait.h>
#include <soc/qcom/tme-hwkm.h>

#define TME_SMEM_HOST		14
#define TME_QMP_SMEM_ITEM	629
#define QMP_MAGIC		0x4d41494c
#define QMP_VERSION		1
#define QMP_STATE_UP		0x0000ffff
#define QMP_STATE_DOWN		0xffff0000
#define QMP_OPEN_TIMEOUT_MS	1000
#define TME_REPLY_TIMEOUT_MS	500

#define TME_HWKM_BROADCAST_TAG	0x442f01d9
#define TME_HWKM_BROADCAST_OP	6
#define TME_RX_HEADER_WORDS	3 /* reserved, transaction ID, CBOR header */
#define TME_RX_STATUS_WORDS	5 /* TME, sequencer, policy0/1, debug */

struct qmp_endpoint {
	u32 link_state;
	u32 link_ack;
	u32 channel_state;
	u32 channel_ack;
	u32 buffer_size;
	u32 buffer_offset;
};

struct qmp_descriptor {
	u32 magic;
	u32 version;
	u32 features;
	struct qmp_endpoint remote;
	struct qmp_endpoint local;
	u32 reserved;
};

struct qmp_buffer {
	size_t size;
	size_t offset;
};

struct tme_hwkm {
	struct device *dev;
	struct qmp_descriptor __iomem *desc;
	size_t smem_size;
	struct mbox_client client;
	struct mbox_chan *channel;
	wait_queue_head_t event;
	bool protocol_timed_out;
};

static bool tme_qmp_channel_ready(struct tme_hwkm *tme)
{
	struct qmp_descriptor __iomem *desc = tme->desc;

	return readl(&desc->local.link_state) == QMP_STATE_UP &&
	       readl(&desc->local.link_ack) == QMP_STATE_UP &&
	       readl(&desc->remote.link_state) == QMP_STATE_UP &&
	       readl(&desc->remote.link_ack) == QMP_STATE_UP &&
	       readl(&desc->local.channel_state) == QMP_STATE_UP &&
	       readl(&desc->local.channel_ack) == QMP_STATE_UP &&
	       readl(&desc->remote.channel_state) == QMP_STATE_UP &&
	       readl(&desc->remote.channel_ack) == QMP_STATE_UP;
}

static int tme_qmp_kick(struct tme_hwkm *tme)
{
	int ret;

	/* Publish the shared-memory state before ringing the IPCC doorbell. */
	wmb();
	ret = mbox_send_message(tme->channel, NULL);
	if (ret < 0)
		return ret;
	mbox_client_txdone(tme->channel, 0);
	return 0;
}

static irqreturn_t tme_qmp_irq(int irq, void *data)
{
	struct tme_hwkm *tme = data;

	wake_up(&tme->event);
	return IRQ_HANDLED;
}

static int tme_qmp_open(struct tme_hwkm *tme)
{
	struct qmp_descriptor __iomem *desc = tme->desc;
	unsigned long timeout = msecs_to_jiffies(QMP_OPEN_TIMEOUT_MS);
	int ret;

	if (tme_qmp_channel_ready(tme))
		return 0;

	writel(readl(&desc->remote.link_state), &desc->remote.link_ack);
	writel(QMP_STATE_DOWN, &desc->local.channel_state);
	writel(QMP_STATE_UP, &desc->local.link_state);
	ret = tme_qmp_kick(tme);
	if (ret)
		return ret;

	if (!wait_event_timeout(tme->event,
				readl(&desc->local.link_ack) == QMP_STATE_UP,
				timeout))
		return -ETIMEDOUT;

	writel(QMP_STATE_UP, &desc->local.channel_state);
	ret = tme_qmp_kick(tme);
	if (ret)
		return ret;

	if (!wait_event_timeout(tme->event,
				readl(&desc->remote.channel_state) == QMP_STATE_UP,
				timeout))
		return -ETIMEDOUT;

	writel(QMP_STATE_UP, &desc->remote.channel_ack);
	ret = tme_qmp_kick(tme);
	if (ret)
		return ret;

	if (!wait_event_timeout(tme->event,
				readl(&desc->local.channel_ack) == QMP_STATE_UP,
				timeout))
		return -ETIMEDOUT;

	return 0;
}

static int tme_qmp_read_buffer(struct tme_hwkm *tme,
			       struct qmp_endpoint __iomem *endpoint,
			       struct qmp_buffer *buffer, size_t message_size)
{
	buffer->offset = readl(&endpoint->buffer_offset);
	buffer->size = readl(&endpoint->buffer_size);
	if (!IS_ALIGNED(buffer->offset, sizeof(u32)) ||
	    buffer->offset < sizeof(*tme->desc) ||
	    buffer->offset > tme->smem_size ||
	    buffer->size > tme->smem_size - buffer->offset ||
	    buffer->size < sizeof(u32) + message_size)
		return -EPROTO;

	return 0;
}

static int tme_qmp_broadcast(struct tme_hwkm *tme)
{
	static const u32 request[] = {
		0, 0, TME_HWKM_BROADCAST_TAG, TME_HWKM_BROADCAST_OP,
	};
	const size_t reply_size = (TME_RX_HEADER_WORDS + TME_RX_STATUS_WORDS) *
				  sizeof(u32);
	unsigned long timeout = msecs_to_jiffies(TME_REPLY_TIMEOUT_MS);
	struct qmp_buffer outgoing, incoming;
	u32 __iomem *tx, *rx;
	u32 tme_error, seq_error, policy0, policy1;
	size_t i;
	int ret;

	if (tme->protocol_timed_out)
		return -ETIMEDOUT;
	if (readl(&tme->desc->magic) != QMP_MAGIC ||
	    readl(&tme->desc->version) != QMP_VERSION)
		return -EPROTO;

	ret = tme_qmp_read_buffer(tme, &tme->desc->local, &outgoing,
				  sizeof(request));
	if (ret)
		return ret;
	ret = tme_qmp_read_buffer(tme, &tme->desc->remote, &incoming,
				  reply_size);
	if (ret)
		return ret;
	if (outgoing.offset < incoming.offset + incoming.size &&
	    incoming.offset < outgoing.offset + outgoing.size)
		return -EPROTO;

	tx = (void __iomem *)tme->desc + outgoing.offset;
	rx = (void __iomem *)tme->desc + incoming.offset;
	ret = tme_qmp_open(tme);
	if (ret) {
		writel(QMP_STATE_DOWN, &tme->desc->local.channel_state);
		writel(QMP_STATE_DOWN, &tme->desc->local.link_state);
		tme_qmp_kick(tme);
		if (ret == -ETIMEDOUT)
			tme->protocol_timed_out = true;
		dev_err_ratelimited(tme->dev, "TME QMP link failed: %d\n", ret);
		return ret;
	}
	/* Firmware must retain the checked mailbox layout across negotiation. */
	if (readl(&tme->desc->local.buffer_offset) != outgoing.offset ||
	    readl(&tme->desc->local.buffer_size) != outgoing.size ||
	    readl(&tme->desc->remote.buffer_offset) != incoming.offset ||
	    readl(&tme->desc->remote.buffer_size) != incoming.size)
		return -EPROTO;

	if (readl(tx) || readl(rx))
		return -EBUSY;

	for (i = 0; i < ARRAY_SIZE(request); i++)
		writel(request[i], tx + i + 1);
	writel(sizeof(request), tx);
	readl(tx);
	ret = tme_qmp_kick(tme);
	if (ret)
		return ret;

	if (!wait_event_timeout(tme->event, readl(rx), timeout)) {
		/* A late reply must never be mistaken for a new transaction. */
		tme->protocol_timed_out = true;
		return -ETIMEDOUT;
	}

	if (readl(rx) != reply_size) {
		ret = -EPROTO;
	} else {
		u32 __iomem *status = rx + 1 + TME_RX_HEADER_WORDS;

		tme_error = readl(status);
		seq_error = readl(status + 1);
		policy0 = readl(status + 2);
		policy1 = readl(status + 3);
		if (tme_error || seq_error || policy0 || policy1) {
			dev_err_ratelimited(tme->dev,
				"TME HWKM status %x/%x/%x/%x/%x\n", tme_error,
				seq_error, policy0, policy1, readl(status + 4));
			ret = -EIO;
		}
	}
	writel(0, rx);
	if (tme_qmp_kick(tme) && !ret)
		ret = -EIO;
	if (!wait_event_timeout(tme->event, !readl(tx), timeout)) {
		tme->protocol_timed_out = true;
		if (!ret)
			ret = -ETIMEDOUT;
	}
	return ret;
}

int qcom_tme_hwkm_broadcast(struct device *consumer)
{
	struct device_node *node;
	struct platform_device *pdev;
	struct tme_hwkm *tme;
	int ret = -EPROBE_DEFER;

	node = of_parse_phandle(consumer->of_node, "qcom,hwkm-tme", 0);
	if (!node)
		return -ENODEV;
	if (!of_device_is_compatible(node, "qcom,sm8550-tme-hwkm")) {
		of_node_put(node);
		return -ENODEV;
	}
	pdev = of_find_device_by_node(node);
	of_node_put(node);
	if (!pdev)
		return -EPROBE_DEFER;

	device_lock(&pdev->dev);
	tme = platform_get_drvdata(pdev);
	if (tme)
		ret = tme_qmp_broadcast(tme);
	device_unlock(&pdev->dev);
	platform_device_put(pdev);
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_tme_hwkm_broadcast);

static void tme_qmp_free_channel(void *channel)
{
	mbox_free_channel(channel);
}

static int tme_hwkm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct tme_hwkm *tme;
	void *smem;
	int irq, ret;

	tme = devm_kzalloc(dev, sizeof(*tme), GFP_KERNEL);
	if (!tme)
		return -ENOMEM;

	smem = qcom_smem_get(TME_SMEM_HOST, TME_QMP_SMEM_ITEM, &tme->smem_size);
	if (IS_ERR(smem))
		return dev_err_probe(dev, PTR_ERR(smem), "TME QMP SMEM unavailable\n");
	if (tme->smem_size < sizeof(*tme->desc))
		return -EPROTO;

	tme->desc = (void __force __iomem *)smem;
	tme->dev = dev;
	init_waitqueue_head(&tme->event);
	tme->client.dev = dev;
	tme->client.knows_txdone = true;
	tme->channel = mbox_request_channel(&tme->client, 0);
	if (IS_ERR(tme->channel))
		return dev_err_probe(dev, PTR_ERR(tme->channel), "TME IPCC unavailable\n");
	ret = devm_add_action_or_reset(dev, tme_qmp_free_channel, tme->channel);
	if (ret)
		return ret;
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ret = devm_request_irq(dev, irq, tme_qmp_irq, 0, dev_name(dev), tme);
	if (ret)
		return dev_err_probe(dev, ret, "TME IPCC IRQ unavailable\n");

	platform_set_drvdata(pdev, tme);
	return 0;
}

static const struct of_device_id tme_hwkm_of_match[] = {
	{ .compatible = "qcom,sm8550-tme-hwkm" },
	{ }
};
MODULE_DEVICE_TABLE(of, tme_hwkm_of_match);

static struct platform_driver tme_hwkm_driver = {
	.probe = tme_hwkm_probe,
	.driver = {
		.name = "qcom-tme-hwkm",
		.of_match_table = tme_hwkm_of_match,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(tme_hwkm_driver);

MODULE_DESCRIPTION("Qualcomm SM8550 TME HWKM transport key broadcast");
MODULE_LICENSE("GPL");
