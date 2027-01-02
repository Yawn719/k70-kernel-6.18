// SPDX-License-Identifier: GPL-2.0
/* Copyright (c) 2018, The Linux Foundation. All rights reserved.
 *
 * Inspired by dwc3-of-simple.c
 */

#include <linux/io.h>
#include <linux/of.h>
#include <linux/clk.h>
#include <linux/irq.h>
#include <linux/of_clk.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/kernel.h>
#include <linux/interconnect.h>
#include <linux/platform_device.h>
#include <linux/phy/phy.h>
#include <linux/usb/of.h>
#include <linux/reset.h>
#include <linux/iopoll.h>
#include <linux/suspend.h>
#include <linux/usb/hcd.h>
#include <linux/usb.h>
#include <linux/vermeer_diag.h>

#include "core.h"
#include "glue.h"
#include "../../platform/xiaomi/vermeer/usb-session.h"

/* USB QSCRATCH Hardware registers */
#define QSCRATCH_HS_PHY_CTRL			0x10
#define UTMI_OTG_VBUS_VALID			BIT(20)
#define SW_SESSVLD_SEL				BIT(28)

#define QSCRATCH_SS_PHY_CTRL			0x30
#define LANE0_PWR_PRESENT			BIT(24)

#define QSCRATCH_GENERAL_CFG			0x08
#define PIPE_UTMI_CLK_SEL			BIT(0)
#define PIPE3_PHYSTATUS_SW			BIT(3)
#define PIPE_UTMI_CLK_DIS			BIT(8)

#define PWR_EVNT_LPM_IN_L2_MASK			BIT(4)
#define PWR_EVNT_LPM_OUT_L2_MASK		BIT(5)

#define SDM845_QSCRATCH_BASE_OFFSET		0xf8800
#define SDM845_QSCRATCH_SIZE			0x400
#define SDM845_DWC3_CORE_SIZE			0xcd00

/* Interconnect path bandwidths in MBps */
#define USB_MEMORY_AVG_HS_BW MBps_to_icc(240)
#define USB_MEMORY_PEAK_HS_BW MBps_to_icc(700)
#define USB_MEMORY_AVG_SS_BW  MBps_to_icc(1000)
#define USB_MEMORY_PEAK_SS_BW MBps_to_icc(2500)
#define APPS_USB_AVG_BW 0
#define APPS_USB_PEAK_BW MBps_to_icc(40)

/* Qualcomm SoCs with multiport support has up to 4 ports */
#define DWC3_QCOM_MAX_PORTS	4

static const u32 pwr_evnt_irq_stat_reg[DWC3_QCOM_MAX_PORTS] = {
	0x58,
	0x1dc,
	0x228,
	0x238,
};

struct dwc3_qcom_port {
	int			qusb2_phy_irq;
	int			dp_hs_phy_irq;
	int			dm_hs_phy_irq;
	int			ss_phy_irq;
	enum usb_device_speed	usb2_speed;
};

struct dwc3_qcom {
	struct device		*dev;
	void __iomem		*qscratch_base;
	struct dwc3		dwc;
	struct clk_bulk_data	*clks;
	int			num_clocks;
	struct reset_control	*resets;
	struct dwc3_qcom_port	ports[DWC3_QCOM_MAX_PORTS];
	u8			num_ports;

	enum usb_dr_mode	mode;
	bool			vermeer;
	struct mutex		role_lock;
	bool			role_blocked;
	bool			role_pending;
	bool			resume_retry;
	enum usb_role		pending_role;
	bool			ignore_pipe_clk;
	bool			is_suspended;
	bool			pm_suspended;
	struct icc_path		*icc_path_ddr;
	struct icc_path		*icc_path_apps;

	enum usb_role		current_role;
	struct vermeer_usb_session session;
	unsigned int		session_irq;
};

#define to_dwc3_qcom(d) container_of((d), struct dwc3_qcom, dwc)

static inline void dwc3_qcom_setbits(void __iomem *base, u32 offset, u32 val)
{
	u32 reg;

	reg = readl(base + offset);
	reg |= val;
	writel(reg, base + offset);

	/* ensure that above write is through */
	readl(base + offset);
}

static inline void dwc3_qcom_clrbits(void __iomem *base, u32 offset, u32 val)
{
	u32 reg;

	reg = readl(base + offset);
	reg &= ~val;
	writel(reg, base + offset);

	/* ensure that above write is through */
	readl(base + offset);
}

static void dwc3_qcom_vbus_override_enable(struct dwc3_qcom *qcom, bool enable)
{
	if (enable) {
		dwc3_qcom_setbits(qcom->qscratch_base, QSCRATCH_SS_PHY_CTRL,
				  LANE0_PWR_PRESENT);
		dwc3_qcom_setbits(qcom->qscratch_base, QSCRATCH_HS_PHY_CTRL,
				  UTMI_OTG_VBUS_VALID | SW_SESSVLD_SEL);
	} else {
		dwc3_qcom_clrbits(qcom->qscratch_base, QSCRATCH_SS_PHY_CTRL,
				  LANE0_PWR_PRESENT);
		dwc3_qcom_clrbits(qcom->qscratch_base, QSCRATCH_HS_PHY_CTRL,
				  UTMI_OTG_VBUS_VALID | SW_SESSVLD_SEL);
	}
}

static int dwc3_qcom_interconnect_enable(struct dwc3_qcom *qcom)
{
	int ret;

	/* icc_enable() changes the enabled flag before applying bandwidth. */
	ret = icc_enable(qcom->icc_path_ddr);
	if (ret)
		goto disable_ddr;

	ret = icc_enable(qcom->icc_path_apps);
	if (!ret)
		return 0;

	icc_disable(qcom->icc_path_apps);
disable_ddr:
	icc_disable(qcom->icc_path_ddr);
	return ret;
}

static int dwc3_qcom_interconnect_disable(struct dwc3_qcom *qcom)
{
	int ret;

	ret = icc_disable(qcom->icc_path_ddr);
	if (ret)
		return ret;

	ret = icc_disable(qcom->icc_path_apps);
	if (ret)
		icc_enable(qcom->icc_path_ddr);

	return ret;
}

/**
 * dwc3_qcom_interconnect_init() - Get interconnect path handles
 * and set bandwidth.
 * @qcom:			Pointer to the concerned usb core.
 *
 */
static int dwc3_qcom_interconnect_init(struct dwc3_qcom *qcom)
{
	enum usb_device_speed max_speed;
	struct device *dev = qcom->dev;
	int ret;

	qcom->icc_path_ddr = of_icc_get(dev, "usb-ddr");
	if (IS_ERR(qcom->icc_path_ddr)) {
		return dev_err_probe(dev, PTR_ERR(qcom->icc_path_ddr),
				     "failed to get usb-ddr path\n");
	}

	qcom->icc_path_apps = of_icc_get(dev, "apps-usb");
	if (IS_ERR(qcom->icc_path_apps)) {
		ret = dev_err_probe(dev, PTR_ERR(qcom->icc_path_apps),
				    "failed to get apps-usb path\n");
		goto put_path_ddr;
	}

	max_speed = usb_get_maximum_speed(qcom->dwc.dev);
	if (max_speed >= USB_SPEED_SUPER || max_speed == USB_SPEED_UNKNOWN) {
		ret = icc_set_bw(qcom->icc_path_ddr,
				USB_MEMORY_AVG_SS_BW, USB_MEMORY_PEAK_SS_BW);
	} else {
		ret = icc_set_bw(qcom->icc_path_ddr,
				USB_MEMORY_AVG_HS_BW, USB_MEMORY_PEAK_HS_BW);
	}
	if (ret) {
		dev_err(dev, "failed to set bandwidth for usb-ddr path: %d\n", ret);
		goto put_path_apps;
	}

	ret = icc_set_bw(qcom->icc_path_apps, APPS_USB_AVG_BW, APPS_USB_PEAK_BW);
	if (ret) {
		dev_err(dev, "failed to set bandwidth for apps-usb path: %d\n", ret);
		goto put_path_apps;
	}

	return 0;

put_path_apps:
	icc_put(qcom->icc_path_apps);
put_path_ddr:
	icc_put(qcom->icc_path_ddr);
	return ret;
}

/**
 * dwc3_qcom_interconnect_exit() - Release interconnect path handles
 * @qcom:			Pointer to the concerned usb core.
 *
 * This function is used to release interconnect path handle.
 */
static void dwc3_qcom_interconnect_exit(struct dwc3_qcom *qcom)
{
	icc_put(qcom->icc_path_ddr);
	icc_put(qcom->icc_path_apps);
}

/* Only usable in contexts where the role can not change. */
static bool dwc3_qcom_is_host(struct dwc3_qcom *qcom)
{
	return qcom->dwc.xhci;
}

static enum usb_device_speed dwc3_qcom_read_usb2_speed(struct dwc3_qcom *qcom, int port_index)
{
	struct usb_device *udev;
	struct usb_hcd __maybe_unused *hcd;
	struct dwc3 *dwc = &qcom->dwc;

	/*
	 * FIXME: Fix this layering violation.
	 */
	hcd = platform_get_drvdata(dwc->xhci);

#ifdef CONFIG_USB
	udev = usb_hub_find_child(hcd->self.root_hub, port_index + 1);
#else
	udev = NULL;
#endif
	if (!udev)
		return USB_SPEED_UNKNOWN;

	return udev->speed;
}

static void dwc3_qcom_enable_wakeup_irq(int irq, unsigned int polarity)
{
	if (!irq)
		return;

	if (polarity)
		irq_set_irq_type(irq, polarity);

	enable_irq(irq);
	enable_irq_wake(irq);
}

static void dwc3_qcom_disable_wakeup_irq(int irq)
{
	if (!irq)
		return;

	disable_irq_wake(irq);
	disable_irq_nosync(irq);
}

static void dwc3_qcom_disable_port_interrupts(struct dwc3_qcom_port *port)
{
	dwc3_qcom_disable_wakeup_irq(port->qusb2_phy_irq);

	if (port->usb2_speed == USB_SPEED_LOW) {
		dwc3_qcom_disable_wakeup_irq(port->dm_hs_phy_irq);
	} else if ((port->usb2_speed == USB_SPEED_HIGH) ||
			(port->usb2_speed == USB_SPEED_FULL)) {
		dwc3_qcom_disable_wakeup_irq(port->dp_hs_phy_irq);
	} else {
		dwc3_qcom_disable_wakeup_irq(port->dp_hs_phy_irq);
		dwc3_qcom_disable_wakeup_irq(port->dm_hs_phy_irq);
	}

	dwc3_qcom_disable_wakeup_irq(port->ss_phy_irq);
}

static void dwc3_qcom_enable_port_interrupts(struct dwc3_qcom_port *port)
{
	dwc3_qcom_enable_wakeup_irq(port->qusb2_phy_irq, 0);

	/*
	 * Configure DP/DM line interrupts based on the USB2 device attached to
	 * the root hub port. When HS/FS device is connected, configure the DP line
	 * as falling edge to detect both disconnect and remote wakeup scenarios. When
	 * LS device is connected, configure DM line as falling edge to detect both
	 * disconnect and remote wakeup. When no device is connected, configure both
	 * DP and DM lines as rising edge to detect HS/HS/LS device connect scenario.
	 */

	if (port->usb2_speed == USB_SPEED_LOW) {
		dwc3_qcom_enable_wakeup_irq(port->dm_hs_phy_irq,
					    IRQ_TYPE_EDGE_FALLING);
	} else if ((port->usb2_speed == USB_SPEED_HIGH) ||
			(port->usb2_speed == USB_SPEED_FULL)) {
		dwc3_qcom_enable_wakeup_irq(port->dp_hs_phy_irq,
					    IRQ_TYPE_EDGE_FALLING);
	} else {
		dwc3_qcom_enable_wakeup_irq(port->dp_hs_phy_irq,
					    IRQ_TYPE_EDGE_RISING);
		dwc3_qcom_enable_wakeup_irq(port->dm_hs_phy_irq,
					    IRQ_TYPE_EDGE_RISING);
	}

	dwc3_qcom_enable_wakeup_irq(port->ss_phy_irq, 0);
}

static void dwc3_qcom_disable_interrupts(struct dwc3_qcom *qcom)
{
	int i;

	for (i = 0; i < qcom->num_ports; i++)
		dwc3_qcom_disable_port_interrupts(&qcom->ports[i]);
}

static void dwc3_qcom_enable_interrupts(struct dwc3_qcom *qcom)
{
	int i;

	for (i = 0; i < qcom->num_ports; i++)
		dwc3_qcom_enable_port_interrupts(&qcom->ports[i]);
}

static int dwc3_qcom_suspend(struct dwc3_qcom *qcom, bool wakeup)
{
	u32 val;
	int i, ret;

	if (qcom->is_suspended)
		return 0;

	for (i = 0; i < qcom->num_ports; i++) {
		val = readl(qcom->qscratch_base + pwr_evnt_irq_stat_reg[i]);
		if (!(val & PWR_EVNT_LPM_IN_L2_MASK))
			dev_err(qcom->dev, "port-%d HS-PHY not in L2\n", i + 1);
	}
	clk_bulk_disable_unprepare(qcom->num_clocks, qcom->clks);

	ret = dwc3_qcom_interconnect_disable(qcom);
	if (ret)
		dev_warn(qcom->dev, "failed to disable interconnect: %d\n", ret);

	/*
	 * The role is stable during suspend as role switching is done from a
	 * freezable workqueue.
	 */
	if (dwc3_qcom_is_host(qcom) && wakeup) {
		for (i = 0; i < qcom->num_ports; i++)
			qcom->ports[i].usb2_speed = dwc3_qcom_read_usb2_speed(qcom, i);
		dwc3_qcom_enable_interrupts(qcom);
	}

	qcom->is_suspended = true;

	return 0;
}

static void dwc3_qcom_select_utmi_clk(struct dwc3_qcom *qcom);

static int dwc3_qcom_resume(struct dwc3_qcom *qcom, bool wakeup)
{
	bool wake_irqs;
	int ret;
	int i;

	if (!qcom->is_suspended)
		return 0;

	wake_irqs = dwc3_qcom_is_host(qcom) && wakeup;
	if (wake_irqs)
		dwc3_qcom_disable_interrupts(qcom);

	/* Restore the register path before touching QSCRATCH. */
	ret = dwc3_qcom_interconnect_enable(qcom);
	if (ret)
		goto restore_irqs;

	/*
	 * The glue owns the BCR (ignore_clocks_and_resets). A disconnected
	 * device has stopped the core and torn down the PHY. Pulse the BCR
	 * before clocks and QSCRATCH, as in Kalama's power-collapse exit.
	 * Retained gadget sessions bypass this path. Never reset a live host.
	 */
	if (qcom->vermeer && qcom->pm_suspended &&
	    qcom->dwc.current_dr_role == DWC3_GCTL_PRTCAP_DEVICE) {
		ret = reset_control_assert(qcom->resets);
		if (ret)
			goto disable_icc;
		usleep_range(1000, 1200);
		ret = reset_control_deassert(qcom->resets);
		if (ret)
			goto disable_icc;
	}

	ret = clk_bulk_prepare_enable(qcom->num_clocks, qcom->clks);
	if (ret < 0)
		goto disable_icc;

	if (qcom->ignore_pipe_clk)
		dwc3_qcom_select_utmi_clk(qcom);
	if (qcom->current_role == USB_ROLE_DEVICE)
		dwc3_qcom_vbus_override_enable(qcom, true);

	/* Clear existing events from PHY related to L2 in/out */
	for (i = 0; i < qcom->num_ports; i++) {
		dwc3_qcom_setbits(qcom->qscratch_base,
				  pwr_evnt_irq_stat_reg[i],
				  PWR_EVNT_LPM_IN_L2_MASK | PWR_EVNT_LPM_OUT_L2_MASK);
	}

	qcom->is_suspended = false;

	return 0;

disable_icc:
	if (dwc3_qcom_interconnect_disable(qcom))
		dev_warn(qcom->dev, "failed to roll back interconnect votes\n");
restore_irqs:
	if (wake_irqs)
		dwc3_qcom_enable_interrupts(qcom);
	return ret;
}

static irqreturn_t qcom_dwc3_resume_irq(int irq, void *data)
{
	struct dwc3_qcom *qcom = data;
	struct dwc3 *dwc = &qcom->dwc;

	/* If pm_suspended then let pm_resume take care of resuming h/w */
	if (qcom->pm_suspended)
		return IRQ_HANDLED;

	/*
	 * This is safe as role switching is done from a freezable workqueue
	 * and the wakeup interrupts are disabled as part of resume.
	 */
	if (dwc3_qcom_is_host(qcom))
		pm_runtime_resume(&dwc->xhci->dev);

	return IRQ_HANDLED;
}

static void dwc3_qcom_select_utmi_clk(struct dwc3_qcom *qcom)
{
	/* pre_run_stop can follow resume with the PHY already running. */
	if (qcom->vermeer) {
		u32 mask = PIPE_UTMI_CLK_SEL | PIPE3_PHYSTATUS_SW;
		u32 cfg = readl(qcom->qscratch_base + QSCRATCH_GENERAL_CFG);

		if ((cfg & (mask | PIPE_UTMI_CLK_DIS)) == mask)
			return;
	}

	/* Configure dwc3 to use UTMI clock as PIPE clock not present */
	dwc3_qcom_setbits(qcom->qscratch_base, QSCRATCH_GENERAL_CFG,
			  PIPE_UTMI_CLK_DIS);

	usleep_range(100, 1000);

	dwc3_qcom_setbits(qcom->qscratch_base, QSCRATCH_GENERAL_CFG,
			  PIPE_UTMI_CLK_SEL | PIPE3_PHYSTATUS_SW);

	usleep_range(100, 1000);

	dwc3_qcom_clrbits(qcom->qscratch_base, QSCRATCH_GENERAL_CFG,
			  PIPE_UTMI_CLK_DIS);
}

static int dwc3_qcom_request_irq(struct dwc3_qcom *qcom, int irq,
				 const char *name)
{
	int ret;

	/* Keep wakeup interrupts disabled until suspend */
	ret = devm_request_threaded_irq(qcom->dev, irq, NULL,
					qcom_dwc3_resume_irq,
					IRQF_ONESHOT | IRQF_NO_AUTOEN,
					name, qcom);
	if (ret)
		dev_err(qcom->dev, "failed to request irq %s: %d\n", name, ret);

	return ret;
}

static int dwc3_qcom_setup_port_irq(struct dwc3_qcom *qcom,
				    struct platform_device *pdev,
				    int port_index, bool is_multiport)
{
	const char *irq_name;
	int irq;
	int ret;

	if (is_multiport)
		irq_name = devm_kasprintf(&pdev->dev, GFP_KERNEL, "dp_hs_phy_%d", port_index + 1);
	else
		irq_name = devm_kasprintf(&pdev->dev, GFP_KERNEL, "dp_hs_phy_irq");
	if (!irq_name)
		return -ENOMEM;

	irq = platform_get_irq_byname_optional(pdev, irq_name);
	if (irq > 0) {
		ret = dwc3_qcom_request_irq(qcom, irq, irq_name);
		if (ret)
			return ret;
		qcom->ports[port_index].dp_hs_phy_irq = irq;
	}

	if (is_multiport)
		irq_name = devm_kasprintf(&pdev->dev, GFP_KERNEL, "dm_hs_phy_%d", port_index + 1);
	else
		irq_name = devm_kasprintf(&pdev->dev, GFP_KERNEL, "dm_hs_phy_irq");
	if (!irq_name)
		return -ENOMEM;

	irq = platform_get_irq_byname_optional(pdev, irq_name);
	if (irq > 0) {
		ret = dwc3_qcom_request_irq(qcom, irq, irq_name);
		if (ret)
			return ret;
		qcom->ports[port_index].dm_hs_phy_irq = irq;
	}

	if (is_multiport)
		irq_name = devm_kasprintf(&pdev->dev, GFP_KERNEL, "ss_phy_%d", port_index + 1);
	else
		irq_name = devm_kasprintf(&pdev->dev, GFP_KERNEL, "ss_phy_irq");
	if (!irq_name)
		return -ENOMEM;

	irq = platform_get_irq_byname_optional(pdev, irq_name);
	if (irq > 0) {
		ret = dwc3_qcom_request_irq(qcom, irq, irq_name);
		if (ret)
			return ret;
		qcom->ports[port_index].ss_phy_irq = irq;
	}

	if (is_multiport)
		return 0;

	irq = platform_get_irq_byname_optional(pdev, "qusb2_phy");
	if (irq > 0) {
		ret = dwc3_qcom_request_irq(qcom, irq, "qusb2_phy");
		if (ret)
			return ret;
		qcom->ports[port_index].qusb2_phy_irq = irq;
	}

	return 0;
}

static int dwc3_qcom_find_num_ports(struct platform_device *pdev)
{
	char irq_name[14];
	int port_num;
	int irq;

	irq = platform_get_irq_byname_optional(pdev, "dp_hs_phy_1");
	if (irq <= 0)
		return 1;

	for (port_num = 2; port_num <= DWC3_QCOM_MAX_PORTS; port_num++) {
		sprintf(irq_name, "dp_hs_phy_%d", port_num);

		irq = platform_get_irq_byname_optional(pdev, irq_name);
		if (irq <= 0)
			return port_num - 1;
	}

	return DWC3_QCOM_MAX_PORTS;
}

static int dwc3_qcom_setup_irq(struct dwc3_qcom *qcom, struct platform_device *pdev)
{
	bool is_multiport;
	int ret;
	int i;

	qcom->num_ports = dwc3_qcom_find_num_ports(pdev);
	is_multiport = (qcom->num_ports > 1);

	for (i = 0; i < qcom->num_ports; i++) {
		ret = dwc3_qcom_setup_port_irq(qcom, pdev, i, is_multiport);
		if (ret)
			return ret;
	}

	return 0;
}

/*
 * The DRD worker is freezable, but pre_set_role runs synchronously in
 * the connector callback. Runtime PM alone cannot protect QSCRATCH
 * across system sleep. Drain that callback before the core stops and
 * replay only the last requested role after the PHY is ready.
 */
static void dwc3_qcom_block_role(struct dwc3_qcom *qcom, bool block)
{
	if (!qcom->vermeer)
		return;

	mutex_lock(&qcom->role_lock);
	qcom->role_blocked = block;
	if (!block && qcom->role_pending) {
		dwc3_qcom_vbus_override_enable(qcom, qcom->pending_role == USB_ROLE_DEVICE);
		qcom->current_role = qcom->pending_role;
		qcom->role_pending = false;
	}
	mutex_unlock(&qcom->role_lock);
}

static bool dwc3_qcom_defer_role(struct dwc3_qcom *qcom, enum usb_role role)
{
	lockdep_assert_held(&qcom->role_lock);
	if (!qcom->role_blocked)
		return false;

	qcom->pending_role = role;
	qcom->role_pending = true;
	return true;
}

static void dwc3_qcom_set_role_notifier(struct dwc3 *dwc, enum usb_role next_role)
{
	struct dwc3_qcom *qcom = to_dwc3_qcom(dwc);
	int ret;

	if (qcom->vermeer) {
		bool deferred;

		mutex_lock(&qcom->role_lock);
		deferred = dwc3_qcom_defer_role(qcom, next_role);
		mutex_unlock(&qcom->role_lock);
		if (deferred)
			return;
	} else if (qcom->current_role == next_role) {
		return;
	}

	/* Never hold role_lock across PM callbacks. */
	ret = pm_runtime_resume_and_get(qcom->dev);
	if (qcom->vermeer) {
		mutex_lock(&qcom->role_lock);
		if (dwc3_qcom_defer_role(qcom, next_role) ||
		    qcom->current_role == next_role)
			goto out;
	}
	if (ret < 0) {
		dev_dbg(qcom->dev, "Failed to resume device\n");
		goto out;
	}

	/* UCSI can go from disconnected directly to host, without a device role. */
	dwc3_qcom_vbus_override_enable(qcom, next_role == USB_ROLE_DEVICE);
	qcom->current_role = next_role;
out:
	if (qcom->vermeer)
		mutex_unlock(&qcom->role_lock);
	if (ret >= 0) {
		pm_runtime_mark_last_busy(qcom->dev);
		pm_runtime_put_sync(qcom->dev);
	}
}

static void dwc3_qcom_run_stop_notifier(struct dwc3 *dwc, bool is_on)
{
	struct dwc3_qcom *qcom = to_dwc3_qcom(dwc);

	/*
	 * When autosuspend is enabled and controller goes to suspend
	 * after removing UDC from userspace, the next UDC write needs
	 * setting of QSCRATCH VBUS_VALID to "1" to generate a connect
	 * done event.
	 */
	if (!is_on)
		return;

	if (qcom->ignore_pipe_clk)
		dwc3_qcom_select_utmi_clk(qcom);
	dwc3_qcom_vbus_override_enable(qcom, true);
	pm_runtime_mark_last_busy(qcom->dev);
}

struct dwc3_glue_ops dwc3_qcom_glue_ops = {
	.pre_set_role	= dwc3_qcom_set_role_notifier,
	.pre_run_stop	= dwc3_qcom_run_stop_notifier,
};

static bool dwc3_qcom_configured(struct dwc3 *dwc)
{
	unsigned long flags;
	bool configured;

	spin_lock_irqsave(&dwc->lock, flags);
	configured = dwc->current_dr_role == DWC3_GCTL_PRTCAP_DEVICE &&
		     dwc->connected && dwc->gadget &&
		     dwc->gadget->state == USB_STATE_CONFIGURED;
	spin_unlock_irqrestore(&dwc->lock, flags);
	return configured;
}

static int dwc3_qcom_probe(struct platform_device *pdev)
{
	struct dwc3_probe_data	probe_data = {};
	struct device		*dev = &pdev->dev;
	struct dwc3_qcom	*qcom;
	struct resource		res;
	struct resource		*r;
	int			ret;
	bool			ignore_pipe_clk;
	bool			wakeup_source;

	qcom = devm_kzalloc(&pdev->dev, sizeof(*qcom), GFP_KERNEL);
	if (!qcom)
		return -ENOMEM;

	qcom->dev = &pdev->dev;

	qcom->resets = devm_reset_control_array_get_optional_exclusive(dev);
	if (IS_ERR(qcom->resets)) {
		return dev_err_probe(&pdev->dev, PTR_ERR(qcom->resets),
				     "failed to get resets\n");
	}

	ret = devm_clk_bulk_get_all(&pdev->dev, &qcom->clks);
	if (ret < 0)
		return dev_err_probe(dev, ret, "failed to get clocks\n");
	qcom->num_clocks = ret;
	qcom->vermeer = IS_ENABLED(CONFIG_XIAOMI_VERMEER) && IS_BUILTIN(CONFIG_USB_DWC3_QCOM) &&
			of_machine_is_compatible("xiaomi,vermeer") &&
			of_device_is_compatible(dev->of_node, "qcom,sm8550-dwc3");
	if (qcom->vermeer) {
		mutex_init(&qcom->role_lock);
		vermeer_usb_order_clocks(qcom->clks, qcom->num_clocks);
	}

	ret = reset_control_assert(qcom->resets);
	if (ret) {
		dev_err(&pdev->dev, "failed to assert resets, err=%d\n", ret);
		return ret;
	}

	usleep_range(10, 1000);

	ret = reset_control_deassert(qcom->resets);
	if (ret) {
		dev_err(&pdev->dev, "failed to deassert resets, err=%d\n", ret);
		return ret;
	}

	ret = clk_bulk_prepare_enable(qcom->num_clocks, qcom->clks);
	if (ret < 0)
		return ret;

	r = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!r) {
		ret = -EINVAL;
		goto clk_disable;
	}
	res = *r;
	res.end = res.start + SDM845_QSCRATCH_BASE_OFFSET;

	qcom->qscratch_base = devm_ioremap(dev, res.end, SDM845_QSCRATCH_SIZE);
	if (!qcom->qscratch_base) {
		dev_err(dev, "failed to map qscratch region\n");
		ret = -ENOMEM;
		goto clk_disable;
	}

	ret = dwc3_qcom_setup_irq(qcom, pdev);
	if (ret) {
		dev_err(dev, "failed to setup IRQs, err=%d\n", ret);
		goto clk_disable;
	}

	/*
	 * Disable pipe_clk requirement if specified. Used when dwc3
	 * operates without SSPHY and only HS/FS/LS modes are supported.
	 */
	ignore_pipe_clk = device_property_read_bool(dev,
				"qcom,select-utmi-as-pipe-clk");
	qcom->ignore_pipe_clk = ignore_pipe_clk;
	if (ignore_pipe_clk)
		dwc3_qcom_select_utmi_clk(qcom);

	qcom->mode = usb_get_dr_mode(dev);

	if (qcom->mode == USB_DR_MODE_HOST) {
		qcom->current_role = USB_ROLE_HOST;
	} else if (qcom->mode == USB_DR_MODE_PERIPHERAL) {
		qcom->current_role = USB_ROLE_DEVICE;
		dwc3_qcom_vbus_override_enable(qcom, true);
	} else {
		if ((device_property_read_bool(dev, "usb-role-switch")) &&
		    (usb_get_role_switch_default_mode(dev) == USB_DR_MODE_HOST))
			qcom->current_role = USB_ROLE_HOST;
		else
			qcom->current_role = USB_ROLE_DEVICE;
	}

	qcom->dwc.glue_ops = &dwc3_qcom_glue_ops;

	qcom->dwc.dev = dev;
	probe_data.dwc = &qcom->dwc;
	probe_data.res = &res;
	probe_data.ignore_clocks_and_resets = true;
	ret = dwc3_core_probe(&probe_data);
	if (ret)  {
		ret = dev_err_probe(dev, ret, "failed to register DWC3 Core\n");
		goto clk_disable;
	}

	ret = dwc3_qcom_interconnect_init(qcom);
	vermeer_ice_note("usb_qcom_interconnect(rc=%d); ", ret);
	if (ret)
		goto remove_core;

	wakeup_source = of_property_read_bool(dev->of_node, "wakeup-source");
	device_init_wakeup(&pdev->dev, wakeup_source);

	if (qcom->vermeer)
		vermeer_usb_init(&qcom->session, dev, &qcom->dwc, dwc3_qcom_configured);

	qcom->is_suspended = false;

	return 0;

remove_core:
	dwc3_core_remove(&qcom->dwc);
clk_disable:
	clk_bulk_disable_unprepare(qcom->num_clocks, qcom->clks);

	return ret;
}

static void dwc3_qcom_remove(struct platform_device *pdev)
{
	struct dwc3 *dwc = platform_get_drvdata(pdev);
	struct dwc3_qcom *qcom = to_dwc3_qcom(dwc);

	vermeer_usb_stop(&qcom->session);

	if (pm_runtime_resume_and_get(qcom->dev) < 0)
		return;

	dwc3_core_remove(&qcom->dwc);
	clk_bulk_disable_unprepare(qcom->num_clocks, qcom->clks);
	dwc3_qcom_interconnect_exit(qcom);

	pm_runtime_put_noidle(qcom->dev);
}

static int dwc3_qcom_pm_suspend(struct device *dev)
{
	struct dwc3 *dwc = dev_get_drvdata(dev);
	struct dwc3_qcom *qcom = to_dwc3_qcom(dwc);
	bool wakeup = device_may_wakeup(dev);
	int ret;

	/*
	 * Gadget suspend disconnects the pullup. Retain the live link and
	 * its ICC votes in s2idle; the core IRQ signals incoming transfers.
	 * Recheck the role here since it can change after prepare.
	 */
	if (pm_suspend_target_state == PM_SUSPEND_TO_IDLE &&
	    vermeer_usb_online(&qcom->session)) {
		if (!pm_runtime_active(dev) || qcom->is_suspended || !dwc->irq_gadget)
			return -EBUSY;
		ret = enable_irq_wake(dwc->irq_gadget);
		if (ret)
			return dev_err_probe(dev, ret, "cannot arm gadget wake IRQ\n");
		qcom->session_irq = dwc->irq_gadget;
		device_set_wakeup_path(dev);
		return 0;
	}

	/*
	 * Direct-complete devices skip this callback. Otherwise join any
	 * runtime resume before stopping the gadget. In particular, an IRQ
	 * can have queued a resume and taken its own disable depth and PM
	 * reference. Only dwc3_runtime_resume() balances that pair.
	 * The PM core holds a usage reference from prepare to complete.
	 */
	if (qcom->vermeer && dwc->current_dr_role == DWC3_GCTL_PRTCAP_DEVICE &&
	    !pm_runtime_active(dev)) {
		ret = pm_runtime_resume_and_get(dev);
		if (ret < 0)
			return ret;
		pm_runtime_put_noidle(dev);
	}

	dwc3_qcom_block_role(qcom, true);
	ret = dwc3_pm_suspend(&qcom->dwc);
	if (!ret)
		ret = dwc3_qcom_suspend(qcom, wakeup);
	if (ret) {
		dwc3_qcom_block_role(qcom, false);
		return ret;
	}

	qcom->pm_suspended = true;

	return 0;
}

/*
 * Retry once before publishing a failed resume. A failed runtime callback
 * sets runtime_error, so a later usage reference alone cannot retry it.
 * The glue rolls back failed enables and skips already restored clocks.
 */
static int dwc3_qcom_restore(struct dwc3_qcom *qcom, bool wakeup, bool system,
			     bool retry)
{
	int ret;

	for (;;) {
		ret = dwc3_qcom_resume(qcom, wakeup);
		if (!ret) {
			if (system)
				qcom->pm_suspended = false;
			ret = system ? dwc3_pm_resume(&qcom->dwc) :
				       dwc3_runtime_resume(&qcom->dwc);
		}
		if (!retry || (ret != -ETIMEDOUT && ret != -EAGAIN &&
			      ret != -EBUSY && ret != -EIO))
			return ret;

		retry = false;
		dev_warn_ratelimited(qcom->dev, "retrying peripheral resume: %d\n", ret);
		usleep_range(2000, 3000);
	}
}

static int dwc3_qcom_pm_resume(struct device *dev)
{
	struct dwc3 *dwc = dev_get_drvdata(dev);
	struct dwc3_qcom *qcom = to_dwc3_qcom(dwc);
	bool wakeup = device_may_wakeup(dev);
	bool peripheral = qcom->vermeer && dwc->current_dr_role == DWC3_GCTL_PRTCAP_DEVICE;
	int ret;

	/* Also runs on unwind if another device aborts suspend. */
	if (qcom->session_irq) {
		ret = disable_irq_wake(qcom->session_irq);
#ifdef CONFIG_PM_SLEEP
		/* Let userspace drain an incoming transfer before autosuspend. */
		if (qcom->session.ws && pm_wakeup_irq() == qcom->session_irq)
			__pm_wakeup_event(qcom->session.ws, 1000);
#endif
		qcom->session_irq = 0;
		return ret;
	}

	/*
	 * resume_early has enabled runtime PM. Keep an outer disable depth
	 * until both the glue and core agree on the outcome. Do not service
	 * a pending runtime request while the register path is still off.
	 */
	if (peripheral)
		__pm_runtime_disable(dev, false);

	ret = dwc3_qcom_restore(qcom, wakeup, true, peripheral);
	if (peripheral) {
		WRITE_ONCE(qcom->resume_retry, !!ret);
		if (ret && !pm_runtime_status_suspended(dev) &&
		    pm_runtime_set_suspended(dev))
			dev_err(dev, "cannot mark USB controller suspended\n");
	}
	if (peripheral)
		pm_runtime_enable(dev);
	if (!ret)
		dwc3_qcom_block_role(qcom, false);

	return ret;
}

static void dwc3_qcom_complete(struct device *dev)
{
	struct dwc3 *dwc = dev_get_drvdata(dev);

	dwc3_pm_complete(dwc);
}

static int dwc3_qcom_prepare(struct device *dev)
{
	struct dwc3 *dwc = dev_get_drvdata(dev);
	struct dwc3_qcom *qcom = to_dwc3_qcom(dwc);

	/*
	 * Only s2idle supports retaining the configured link. Other sleep
	 * states still need the existing disconnect protection.
	 */
	if (pm_suspend_target_state != PM_SUSPEND_TO_IDLE &&
	    vermeer_usb_online(&qcom->session)) {
		if (qcom->session.ws)
			vermeer_usb_hold(&qcom->session);
		dev_dbg(dev, "keeping configured Vermeer USB session active\n");
		return -EBUSY;
	}

#ifdef CONFIG_PM
	/*
	 * A failed runtime retry leaves runtime_error latched. At the next
	 * prepare the PM core holds a usage reference. Drain callbacks, then
	 * clear only a failed peripheral's suspended status error. Returning
	 * zero prevents direct-complete from skipping the recovery path.
	 */
	if (qcom->vermeer && READ_ONCE(qcom->resume_retry)) {
		pm_runtime_barrier(dev);
		if (READ_ONCE(qcom->resume_retry) && pm_runtime_suspended(dev) &&
		    READ_ONCE(dev->power.runtime_error))
			return pm_runtime_set_suspended(dev);
		return 0;
	}
#endif

	return dwc3_pm_prepare(dwc);
}

static int dwc3_qcom_runtime_suspend(struct device *dev)
{
	struct dwc3 *dwc = dev_get_drvdata(dev);
	struct dwc3_qcom *qcom = to_dwc3_qcom(dwc);
	int ret;

	ret = dwc3_runtime_suspend(&qcom->dwc);
	if (ret)
		return ret;
	return dwc3_qcom_suspend(qcom, true);
}

static int dwc3_qcom_runtime_resume(struct device *dev)
{
	struct dwc3 *dwc = dev_get_drvdata(dev);
	struct dwc3_qcom *qcom = to_dwc3_qcom(dwc);
	int ret;

	ret = dwc3_qcom_restore(qcom, true, false, qcom->resume_retry);
	if (!ret && qcom->resume_retry) {
		/* A runtime retry can finish an interrupted system resume. */
		WRITE_ONCE(qcom->resume_retry, false);
		qcom->pm_suspended = false;
		dwc3_qcom_block_role(qcom, false);
	}
	return ret;
}

static int dwc3_qcom_runtime_idle(struct device *dev)
{
	return dwc3_runtime_idle(dev_get_drvdata(dev));
}

static const struct dev_pm_ops dwc3_qcom_dev_pm_ops = {
	SYSTEM_SLEEP_PM_OPS(dwc3_qcom_pm_suspend, dwc3_qcom_pm_resume)
	RUNTIME_PM_OPS(dwc3_qcom_runtime_suspend, dwc3_qcom_runtime_resume,
			   dwc3_qcom_runtime_idle)
	.complete = pm_sleep_ptr(dwc3_qcom_complete),
	.prepare = pm_sleep_ptr(dwc3_qcom_prepare),
};

static const struct of_device_id dwc3_qcom_of_match[] = {
	{ .compatible = "qcom,snps-dwc3" },
	{ }
};
MODULE_DEVICE_TABLE(of, dwc3_qcom_of_match);

static struct platform_driver dwc3_qcom_driver = {
	.probe		= dwc3_qcom_probe,
	.remove		= dwc3_qcom_remove,
	.shutdown	= dwc3_qcom_remove,
	.driver		= {
		.name	= "dwc3-qcom",
		.pm	= pm_ptr(&dwc3_qcom_dev_pm_ops),
		.of_match_table	= dwc3_qcom_of_match,
	},
};

module_platform_driver(dwc3_qcom_driver);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("DesignWare DWC3 QCOM Glue Driver");
