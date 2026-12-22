// SPDX-License-Identifier: GPL-2.0-only
/* Xiaomi Vermeer RC0: LPASS PCIe DRV v1 over the ADSP GLINK edge. */
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/pci_regs.h>
#include <linux/soc/qcom/vermeer_pcie.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/rpmsg.h>
#include <linux/suspend.h>
#include <linux/vermeer_diag.h>

#define PARF_LTSSM		0x1b0
#define LTSSM_EN		BIT(8)
#define PARF_PM_STTS		0x24
#define PARF_IN_L1SS		BIT(8)
#define PARF_CLKREQ_OVERRIDE	0x2b0
#define CLKREQ_ENABLE		BIT(1)
#define CLKREQ_VALUE		BIT(3)

#define DRV_ENABLE		0xc0000000
#define DRV_DISABLE		0xc0000001
#define DRV_SLEEP		0xc0000005
#define DRV_WAKE		0xc0000006
#define DRV_ACK			0xa
#define DRV_CMD			0xc
#define DRV_TIMEOUT_MS		250
#define DRV_L1SS_TIMEOUT_US	100000

struct drv_header {
	__le16 major, minor, id, seq, reply, size;
	__le32 rc;
	u8 reserved[8];
};

struct drv_request {
	struct drv_header hdr;
	__le32 payload[4];
};

struct drv_reply {
	struct drv_header hdr;
	__le32 status;
};

static_assert(sizeof(struct drv_request) == 40);
static_assert(sizeof(struct drv_reply) == 28);

static bool auto_handoff = true;
module_param(auto_handoff, bool, 0600);
MODULE_PARM_DESC(auto_handoff, "Verify LPASS once per channel, then hand off eligible RC0 sleeps");

static unsigned int once;
module_param(once, uint, 0600);
MODULE_PARM_DESC(once, "Next Vermeer RC0 s2idle: 0 use automatic policy, 1 handshake, 2 handoff after handshake");

/* Serialize channel removal with requests. RX runs under the GLINK RX lock. */
static DEFINE_MUTEX(drv_lock);
static DEFINE_SPINLOCK(ack_lock);
static DECLARE_COMPLETION(ack);
static struct rpmsg_device *channel;
static u16 sequence;
static u16 expected;
static int result;
static bool pending;
static bool verified;
static bool fault;
static struct device *owner;
static struct clk *votes[4];

static int drv_rx(struct rpmsg_device *rpdev, void *data, int len, void *priv, u32 src)
{
	struct drv_reply reply;
	unsigned long flags;

	if (len != sizeof(reply))
		return -EMSGSIZE;
	memcpy(&reply, data, sizeof(reply));
	if (reply.hdr.major != cpu_to_le16(1) || reply.hdr.minor ||
	    reply.hdr.id != cpu_to_le16(DRV_ACK) || reply.hdr.rc ||
	    reply.hdr.size != cpu_to_le16(sizeof(reply.status)))
		return -EPROTO;

	spin_lock_irqsave(&ack_lock, flags);
	if (pending && rpdev == channel && le16_to_cpu(reply.hdr.reply) == expected) {
		result = reply.status ? -EREMOTEIO : 0;
		pending = false;
		complete(&ack);
	}
	spin_unlock_irqrestore(&ack_lock, flags);
	return 0;
}

static u32 vermeer_drv_l1ss_timeout_ms(struct device *dev)
{
	u32 timeout_us = DRV_L1SS_TIMEOUT_US;

	of_property_read_u32(dev->of_node, "qcom,drv-l1ss-timeout-us",
			     &timeout_us);
	return timeout_us / 1000;
}

/* RC0 only. The Kalama DT specifies the L1SS timeout in us, DRV uses ms. */
static int drv_send(u32 cmd, u32 l1ss_timeout_ms)
{
	struct drv_request msg = {
		.hdr.major = cpu_to_le16(1),
		.hdr.id = cpu_to_le16(DRV_CMD),
		.hdr.size = cpu_to_le16(sizeof(msg.payload)),
		.payload[0] = cpu_to_le32(cmd),
		.payload[2] = cpu_to_le32(cmd == DRV_SLEEP ? l1ss_timeout_ms : 0),
	};
	unsigned long flags;
	int ret, retry;

	lockdep_assert_held(&drv_lock);
	if (!channel)
		return -ENOTCONN;

	spin_lock_irqsave(&ack_lock, flags);
	reinit_completion(&ack);
	expected = sequence++;
	if (sequence == U16_MAX)
		sequence = 0;
	msg.hdr.seq = cpu_to_le16(expected);
	pending = true;
	result = -ETIMEDOUT;
	spin_unlock_irqrestore(&ack_lock, flags);

	for (retry = 0; ; retry++) {
		ret = rpmsg_trysend(channel->ept, &msg, sizeof(msg));
		if (ret != -EBUSY || retry == 5)
			break;
		usleep_range(5000, 5500);
	}
	if (!ret)
		wait_for_completion_timeout(&ack, msecs_to_jiffies(DRV_TIMEOUT_MS));

	spin_lock_irqsave(&ack_lock, flags);
	pending = false;
	if (!ret)
		ret = result;
	spin_unlock_irqrestore(&ack_lock, flags);
	if (ret)
		dev_err(&channel->dev, "DRV cmd=%#x seq=%u failed: %d\n",
			cmd, expected, ret);
	return ret;
}

static int drv_probe(struct rpmsg_device *rpdev)
{
	struct device *edge = rpdev->dev.parent;
	const char *label;

	if (!edge || of_property_read_string(edge->of_node, "label", &label) ||
	    strcmp(label, "lpass"))
		return -ENODEV;

	guard(mutex)(&drv_lock);
	if (channel)
		return -EBUSY;
	channel = rpdev;
	dev_info(&rpdev->dev, "Vermeer RC0 DRV channel ready\n");
	return 0;
}

static void drv_remove(struct rpmsg_device *rpdev)
{
	guard(mutex)(&drv_lock);
	if (owner)
		fault = true;
	verified = false;
	channel = NULL;
}

static const struct rpmsg_device_id drv_ids[] = {
	{ .name = "pcie_drv" },
	{}
};

static struct rpmsg_driver vermeer_drv = {
	.drv.name = "vermeer-pcie-drv",
	.id_table = drv_ids,
	.probe = drv_probe,
	.remove = drv_remove,
	.callback = drv_rx,
};

static int __init vermeer_drv_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	return register_rpmsg_driver(&vermeer_drv);
}
late_initcall(vermeer_drv_init);

/*
 * Only the host's system PM callbacks touch the borrowed votes. Keep the
 * original OPP, config path, regulators and suppressible CLKREF vote.
 * GCC's PIPE mux returns to its PHY source when PIPE is enabled again.
 */
static int drv_reclaim(struct device *dev, void __iomem *parf)
{
	int i, ret, err, clock_err = 0;
	u32 val;

	lockdep_assert_held(&drv_lock);
	err = fault ? -ENOTCONN : drv_send(DRV_WAKE, 0);
	for (i = 0; i < ARRAY_SIZE(votes); i++) {
		ret = clk_prepare_enable(votes[i]);
		if (ret) {
			dev_err(dev, "DRV clock %d restore failed: %d\n", i, ret);
			usleep_range(100, 200);
			ret = clk_prepare_enable(votes[i]);
			if (ret)
				clock_err = ret;
		}
	}

	/* Do not relinquish remote votes with local clocks still missing. */
	if (clock_err) {
		owner = NULL;
		return clock_err;
	}

	val = readl(parf + PARF_CLKREQ_OVERRIDE);
	if (val & CLKREQ_ENABLE) {
		writel(val & ~CLKREQ_ENABLE, parf + PARF_CLKREQ_OVERRIDE);
		writel(val & ~(CLKREQ_ENABLE | CLKREQ_VALUE), parf + PARF_CLKREQ_OVERRIDE);
	}
	ret = fault ? -ENOTCONN : drv_send(DRV_DISABLE, 0);
	owner = NULL;
	return err ?: ret;
}

int vermeer_pcie_suspend(struct device *dev, void __iomem *parf,
			 struct phy *phy, struct clk *aux)
{
	unsigned int mode;
	u32 l1ss_timeout_ms;
	int i, ret, undo;
	bool irq_disabled = irqs_disabled();
	bool m3 = vermeer_wlan_in_system_sleep();
	bool wake = pm_wakeup_pending();
	u32 pm_sts, clkreq;

	if (irq_disabled) {
		if (m3)
			dev_info_ratelimited(dev,
				"K70PCIE: skip irq_off=1 auto=%d m3=%d wake=%d\n",
				READ_ONCE(auto_handoff), m3, wake);
		return 0;
	}

	guard(mutex)(&drv_lock);
	mode = xchg(&once, 0);
	if (!mode && READ_ONCE(auto_handoff))
		mode = verified ? 2 : 1;
	if (!mode || mode > 2 || fault || owner || !channel || !aux ||
	    (mode == 2 && !verified)) {
		if (m3 || mode)
			dev_info_ratelimited(dev,
				"K70PCIE: skip irq_off=0 auto=%d mode=%u verified=%d fault=%d owner=%d channel=%d aux=%d m3=%d wake=%d\n",
				READ_ONCE(auto_handoff), mode,
				verified, fault, !!owner, !!channel, !!aux, m3, wake);
		return 0;
	}

	pm_sts = readl(parf + PARF_PM_STTS);
	clkreq = readl(parf + PARF_CLKREQ_OVERRIDE);
	/*
	 * Xiaomi's Kalama driver enables L1SS sleep only after DRV_ENABLE
	 * and after releasing the AP clocks. Requiring the link to already
	 * be in L1SS blocks that protocol completely when Linux has not
	 * enabled L1SS before suspend.
	 */
	if (!m3 || wake || (clkreq & CLKREQ_ENABLE)) {
		dev_info_ratelimited(dev,
			"K70PCIE: skip irq_off=%d auto=%d mode=%u verified=%d fault=%d owner=%d channel=%d aux=%d m3=%d wake=%d l1ss=%d clkreq=%d\n",
			0, READ_ONCE(auto_handoff), mode, verified,
			fault, !!owner, !!channel, !!aux, m3, wake,
			!!(pm_sts & PARF_IN_L1SS),
			!!(clkreq & CLKREQ_ENABLE));
		return 0;
	}

	votes[0] = aux;
	l1ss_timeout_ms = vermeer_drv_l1ss_timeout_ms(dev);
	ret = vermeer_pcie_phy_clks(phy, &votes[1], &votes[2], &votes[3]);
	if (ret) {
		dev_warn(dev, "DRV PHY not ready: %d\n", ret);
		return 0;
	}

	/* All child noirq config traffic has finished. GLINK uses IRQF_NO_SUSPEND. */
	ret = drv_send(DRV_ENABLE, 0);
	if (ret || mode == 1 || !vermeer_wlan_in_system_sleep() ||
	    pm_wakeup_pending() ||
	    (readl(parf + PARF_CLKREQ_OVERRIDE) & CLKREQ_ENABLE)) {
		/* An ACK timeout does not prove the request was not received. */
		undo = 0;
		if (!ret || ret == -ETIMEDOUT)
			undo = drv_send(DRV_DISABLE, 0);
		fault = ret || undo;
		verified = !fault;
		dev_info(dev, "DRV handshake mode=%u enable=%d disable=%d\n",
			 mode, ret, undo);
		return ret ?: undo;
	}

	owner = dev;
	for (i = ARRAY_SIZE(votes) - 1; i >= 0; i--)
		clk_disable_unprepare(votes[i]);
	ret = drv_send(DRV_SLEEP, l1ss_timeout_ms);
	if (ret) {
		/* A failed suspend callback does not get a resume callback. */
		undo = drv_reclaim(dev, parf);
		fault = true;
		dev_err(dev, "DRV sleep failed: %d, rollback: %d\n", ret, undo);
		return ret;
	}
	dev_info(dev, "DRV RC0 handed to LPASS\n");
	return 0;
}

int vermeer_pcie_resume(struct device *dev, void __iomem *parf)
{
	int ret;

	guard(mutex)(&drv_lock);
	if (owner != dev)
		return 0;

	ret = drv_reclaim(dev, parf);
	if (ret)
		fault = true;
	dev_info(dev, "DRV RC0 reclaim: %d\n", ret);
	return ret;
}

/* RC0 clocks are back, but QRTR must not see a half-trained link. */
int vermeer_pcie_check_link(struct device *dev, void __iomem *parf, void __iomem *status)
{
	u32 ctl;
	u16 val;
	int ret;

	ret = readw_poll_timeout(status, val, val != U16_MAX &&
				 (val & PCI_EXP_LNKSTA_DLLLA), 1000, 20000);
	if (!ret)
		return 0;

	/* Keep local clock votes on subsequent sleeps after a link fault. */
	guard(mutex)(&drv_lock);
	fault = true;
	val = readw(status);
	if (val == U16_MAX)
		return -ENODEV;

	if (val & PCI_EXP_LNKSTA_DLLLA)
		return 0;

	/* Give ongoing training time to finish. Restart a stalled LTSSM
	 * once without asserting PERST or removing the radio's supplies.
	 */
	if (!(val & PCI_EXP_LNKSTA_LT)) {
		ctl = readl(parf + PARF_LTSSM);
		if (ctl == U32_MAX)
			return -ENODEV;
		writel(ctl & ~LTSSM_EN, parf + PARF_LTSSM);
		readl(parf + PARF_LTSSM);
		usleep_range(100, 200);
		writel(ctl | LTSSM_EN, parf + PARF_LTSSM);
	}
	ret = readw_poll_timeout(status, val, val != U16_MAX &&
				 (val & PCI_EXP_LNKSTA_DLLLA), 1000, 100000);
	if (ret)
		dev_err_ratelimited(dev, "WLAN link still down after M3 (status %#x)\n", val);
	else
		dev_warn_ratelimited(dev, "WLAN link recovered after M3, disabling DRV handoff\n");
	return ret;
}
