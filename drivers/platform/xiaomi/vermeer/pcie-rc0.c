// SPDX-License-Identifier: GPL-2.0
/*
 * Qualcomm PCIe root complex driver
 *
 * Copyright (c) 2014-2015, The Linux Foundation. All rights reserved.
 * Copyright 2015 Linaro Limited.
 *
 * Author: Stanimir Varbanov <svarbanov@mm-sol.com>
 */

/* Vermeer RC0 owns the MHI/PM exclusion, PERST and LPASS handoff. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/iopoll.h>
#include <linux/of.h>
#include <linux/of_pci.h>
#include <linux/pci.h>
#include <linux/suspend.h>
#include <linux/vermeer_alt_pstore.h>
#include <linux/vermeer_diag.h>
#include <linux/soc/qcom/vermeer_pcie.h>

#include "../../../pci/pci.h"
#include "../../../pci/controller/dwc/pcie-designware.h"
/* The exported MHI wake token has always held an opaque controller. */
#ifndef __GENKSYMS__
#include "../../../pci/controller/dwc/pcie-qcom-internal.h"
#endif

/* Only RC0 can hand clocks to LPASS. Children resume even on PM errors. */
static struct dw_pcie *vermeer_blocked_rc;

bool vermeer_pcie_rc0_blocked(void)
{
	return smp_load_acquire(&vermeer_blocked_rc) != NULL;
}
EXPORT_SYMBOL_GPL(vermeer_pcie_rc0_blocked);

bool vermeer_rc0_blocked(struct dw_pcie *pci)
{
	return smp_load_acquire(&vermeer_blocked_rc) == pci;
}

void vermeer_rc0_block(struct dw_pcie *pci)
{
	smp_store_release(&vermeer_blocked_rc, pci);
}

bool qcom_pcie_vermeer_rc0(struct device *dev)
{
	return of_device_is_compatible(dev->of_node, "qcom,pcie-sm8550") &&
	       of_get_pci_domain_nr(dev->of_node) == 0 &&
	       of_machine_is_compatible("xiaomi,vermeer");
}

bool qcom_pcie_vermeer_m3(struct device *dev)
{
	return pm_suspend_target_state == PM_SUSPEND_TO_IDLE &&
	       (vermeer_mc_in_m3() || vermeer_drv_armed()) && qcom_pcie_vermeer_rc0(dev);
}

/* RC0 only. Never wait for MHI (which needs IRQs) from host noirq.
 * Successful host suspend owns the exclusion until resume completes.
 */
enum vermeer_rc0_owner {
	RC0_IDLE,
	RC0_HOST_PM,
	RC0_MHI_WAKE,
};

static atomic_t vermeer_rc0_owner = ATOMIC_INIT(RC0_IDLE);

static bool vermeer_rc0_claim(enum vermeer_rc0_owner owner)
{
	return atomic_cmpxchg_acquire(&vermeer_rc0_owner, RC0_IDLE, owner) == RC0_IDLE;
}

static void vermeer_rc0_release(enum vermeer_rc0_owner owner)
{
	atomic_cmpxchg_release(&vermeer_rc0_owner, owner, RC0_IDLE);
}

/* SM8550 exposes the training state in PARF_LTSSM[5:0]. The generic
 * DesignWare DEBUG0 register is not the Qualcomm driver's status source.
 * L0s is outside L1 and is a valid idle state on this controller.
 */
static bool vermeer_rc0_active(u32 raw)
{
	u32 state = raw & GENMASK(5, 0);

	return raw != U32_MAX && (raw & LTSSM_EN) &&
	       (state == DW_PCIE_LTSSM_L0 || state == DW_PCIE_LTSSM_L0S);
}

static int vermeer_rc0_wait_active(struct qcom_pcie *pcie)
{
	u32 raw;
	int ret;

	ret = readl_poll_timeout(pcie->parf + PARF_LTSSM, raw,
				 raw == U32_MAX || vermeer_rc0_active(raw),
				 10, 20000);
	if (raw == U32_MAX)
		ret = -EIO;
	if (ret)
		dev_err_ratelimited(pcie->pci->dev,
				    "RC0 MHI wake: PARF_LTSSM=%#x err=%d\n", raw, ret);
	return ret;
}

/* Serialized by vermeer_rc0_owner. Only undo a request made by us.
 * A failed readback must not turn our request into a permanent external
 * vote on the next wake. Never write back an invalid register image.
 */
static int vermeer_rc0_restore_l1(struct qcom_pcie *pcie)
{
	void __iomem *ctrl = pcie->parf + PARF_PM_CTRL;
	u32 val;
	int i;

	if (!pcie->vermeer_l1_restore_pending)
		return 0;
	if (pcie->suspended || pcie->vermeer_resume_incomplete ||
	    vermeer_pcie_rc0_blocked() ||
	    !vermeer_pcie_clocks_restored())
		return -ENOLINK;

	for (i = 0; i < 3; i++) {
		val = readl(ctrl);
		if (val == U32_MAX)
			break;
		if (val & REQ_NOT_ENTR_L1) {
			writel(val & ~REQ_NOT_ENTR_L1, ctrl);
			val = readl(ctrl);
			if (val == U32_MAX)
				break;
		}
		if (!(val & REQ_NOT_ENTR_L1)) {
			pcie->vermeer_l1_restore_pending = false;
			return 0;
		}
	}
	dev_err_ratelimited(pcie->pci->dev,
			    "RC0 L1 restore pending: PARF_PM_CTRL=%#x\n", val);
	return -EIO;
}

void vermeer_pcie_mhi_end(struct vermeer_pcie_wake *wake)
{
	struct qcom_pcie *pcie = wake->pcie;

	if (!pcie)
		return;
	wake->pcie = NULL;
	/* MHI may already be in M0. Keep cleanup failure separate from its
	 * result and retry before the next RC0 PM transition.
	 */
	vermeer_rc0_restore_l1(pcie);
	vermeer_rc0_release(RC0_MHI_WAKE);
}
EXPORT_SYMBOL_GPL(vermeer_pcie_mhi_end);

/* Called in sleepable CNSS bus resume. Check the local state before
 * touching endpoint config space and again before opening the BAR gate.
 */
int vermeer_pcie_mhi_begin(struct pci_dev *ep, struct vermeer_pcie_wake *wake)
{
	struct pci_host_bridge *bridge = pci_find_host_bridge(ep->bus);
	struct device *dev = bridge->dev.parent;
	struct qcom_pcie *pcie;
	void __iomem *ctrl;
	int ret = -ENOLINK;
	u32 val;

	wake->pcie = NULL;
	if (!dev || !qcom_pcie_vermeer_rc0(dev) ||
	    ep->vendor != PCI_VENDOR_ID_QCOM || ep->device != 0x1107)
		return -ENODEV;
	if (!vermeer_rc0_claim(RC0_MHI_WAKE))
		return -EBUSY;

	pcie = dev_get_drvdata(dev);
	if (!pcie || pcie->pci->pp.bridge != bridge || pcie->suspended ||
	    pcie->vermeer_resume_incomplete || vermeer_pcie_rc0_blocked() ||
	    !vermeer_pcie_clocks_restored() ||
	    ep->current_state != PCI_D0 || pci_dev_is_disconnected(ep)) {
		vermeer_rc0_release(RC0_MHI_WAKE);
		return -ENOLINK;
	}

	wake->pcie = pcie;
	ctrl = pcie->parf + PARF_PM_CTRL;
	val = readl(ctrl);
	if (val == U32_MAX)
		goto fail;
	if (!(val & REQ_NOT_ENTR_L1)) {
		pcie->vermeer_l1_restore_pending = true;
		writel(val | REQ_NOT_ENTR_L1, ctrl);
		val = readl(ctrl);
		if (val == U32_MAX || !(val & REQ_NOT_ENTR_L1))
			goto fail;
	}

	ret = vermeer_rc0_wait_active(pcie);
	if (ret)
		goto fail;
	if (!pci_device_is_present(ep)) {
		ret = -ENOLINK;
		goto fail;
	}
	/* A config completion alone cannot guarantee L1 is still inhibited.
	 * Leave LNKCTL and the saved ASPM policy to the PCI core.
	 */
	val = readl(ctrl);
	if (val == U32_MAX || !(val & REQ_NOT_ENTR_L1)) {
		ret = -EIO;
		goto fail;
	}
	ret = vermeer_rc0_wait_active(pcie);
	if (!ret)
		return 0;
fail:
	vermeer_pcie_mhi_end(wake);
	return ret;
}
EXPORT_SYMBOL_GPL(vermeer_pcie_mhi_begin);

/* The caller holds PCI device/config locks. Only an explicit RDDM
 * restart may reset a connected endpoint after DMA has drained.
 */
static int vermeer_rc0_retrain(struct pci_dev *ep, struct pci_saved_state *state,
			       bool restart)
{
	struct pci_host_bridge *bridge = pci_find_host_bridge(ep->bus);
	struct device *dev = bridge ? bridge->dev.parent : NULL;
	struct qcom_pcie_port *port;
	struct qcom_pcie *pcie;
	void __iomem *status;
	u16 cap, val = U16_MAX;
	u32 raw = U32_MAX, bar;
	const char *stage = "controller";
	bool pre_detect = false;
	int ret = -ENOLINK;

	/* A failed config read behind the noirq gate can cache D3cold.
	 * Only the link-loss path may use root-local isolation in this case.
	 */
	if (!dev || !state || !qcom_pcie_vermeer_rc0(dev) ||
	    ep->vendor != PCI_VENDOR_ID_QCOM || ep->device != 0x1107 ||
	    (ep->current_state != PCI_D0 &&
	     (restart || ep->current_state != PCI_D3cold)) || pci_channel_offline(ep))
		return -ENODEV;
	if (!vermeer_rc0_claim(RC0_MHI_WAKE))
		return -EBUSY;
	pcie = dev_get_drvdata(dev);
	if (!pcie || pcie->pci->pp.bridge != bridge || pcie->suspended ||
	    pcie->vermeer_resume_incomplete || !vermeer_pcie_clocks_restored() ||
	    !list_is_singular(&pcie->ports))
		goto out;
	stage = "port";
	port = list_first_entry(&pcie->ports, struct qcom_pcie_port, list);
	if (!port->reset)
		goto out;
	stage = "capability";
	cap = dw_pcie_find_capability(pcie->pci, PCI_CAP_ID_EXP);
	if (!cap)
		goto out;
	status = pcie->pci->dbi_base + cap + PCI_EXP_LNKSTA;
	stage = "restart";
	if (restart) {
		if (pcie->vermeer_perst_held || vermeer_pcie_rc0_blocked() ||
		    gpiod_get_value_cansleep(port->reset) != 0 ||
		    pci_read_config_word(ep, PCI_COMMAND, &val) ||
		    (val & PCI_COMMAND_MASTER) || !pci_wait_for_pending_transaction(ep))
			goto out;
		val = readw(status);
		if ((val & (PCI_EXP_LNKSTA_DLLLA | PCI_EXP_LNKSTA_LT)) !=
		    PCI_EXP_LNKSTA_DLLLA)
			goto out;
		goto assert_reset;
	}
	/* A failed retrain can leave LTSSM polling while PERST is held.
	 * Resume only a verified hold from this controller, never a cached
	 * GPIO value alone. No endpoint access until training completes.
	 */
	stage = "d3-owner";
	if (ep->current_state == PCI_D3cold &&
	    smp_load_acquire(&vermeer_blocked_rc) != pcie->pci)
		goto out;
	stage = "held";
	if (pcie->vermeer_perst_held) {
		val = readw(status);
		raw = readl(pcie->parf + PARF_LTSSM);
		if (smp_load_acquire(&vermeer_blocked_rc) == pcie->pci &&
		    gpiod_get_value_cansleep(port->reset) == 1 &&
		    val != U16_MAX && !(val & PCI_EXP_LNKSTA_DLLLA) &&
		    raw != U32_MAX) {
			/* Only re-enable training behind our verified reset.
			 * Do not toggle a live or already enabled LTSSM.
			 */
			if (!(raw & LTSSM_EN)) {
				if (val & PCI_EXP_LNKSTA_LT)
					goto out;
				writel(raw | LTSSM_EN, pcie->parf + PARF_LTSSM);
				raw = readl(pcie->parf + PARF_LTSSM);
				if (raw == U32_MAX || !(raw & LTSSM_EN))
					goto out;
			}
			dev_info(dev, "RC0 retrying Kiwi training from held PERST\n");
			goto held;
		}
		if (gpiod_get_value_cansleep(port->reset) != 0)
			goto out;
		pcie->vermeer_perst_held = false;
	}
	/* Require continuous loss, using root-local reads only. */
	for (int i = 0; i < 5; i++) {
		stage = "link";
		val = readw(status);
		if (val == U16_MAX || (val & (PCI_EXP_LNKSTA_DLLLA | PCI_EXP_LNKSTA_LT)))
			goto out;
		stage = "ltssm";
		raw = readl(pcie->parf + PARF_LTSSM);
		if (raw == U32_MAX || !(raw & LTSSM_EN))
			goto out;
		/* v9 saw 0x905 before link loss. Accept PRE_DETECT only
		 * behind this RC's config gate, never a transient sample.
		 */
		if ((raw & GENMASK(5, 0)) == DW_PCIE_LTSSM_PRE_DETECT_QUIET) {
			stage = "pre-detect";
			if ((i && !pre_detect) ||
			    smp_load_acquire(&vermeer_blocked_rc) != pcie->pci)
				goto out;
			pre_detect = true;
		} else if (pre_detect) {
			stage = "unstable";
			goto out;
		}
		switch (raw & GENMASK(5, 0)) {
		case DW_PCIE_LTSSM_PRE_DETECT_QUIET:
		case DW_PCIE_LTSSM_DETECT_QUIET:
		case DW_PCIE_LTSSM_DETECT_ACT:
		case DW_PCIE_LTSSM_DETECT_WAIT:
			break;
		default:
			goto out;
		}
		if (i < 4)
			msleep(20);
	}

	dev_info(dev, "KiwiLink stable loss lnk=%#x ltssm=%#x pre=%d\n",
		 val, raw, pre_detect);
assert_reset:
	stage = "perst";
	smp_store_release(&vermeer_blocked_rc, pcie->pci);
	dev_info(dev, "RC0 asserting Kiwi PERST (%s)\n",
		 restart ? "RDDM" : "link loss");
	ret = gpiod_set_value_cansleep(port->reset, 1);
	if (ret)
		goto isolate;
	ret = -EIO;
	if (gpiod_get_value_cansleep(port->reset) != 1)
		goto isolate;
	ret = readw_poll_timeout(status, val,
				 !(val & (PCI_EXP_LNKSTA_DLLLA | PCI_EXP_LNKSTA_LT)),
				 1000, 100000);
	if (ret)
		goto isolate;
	if (restart) {
		ret = vermeer_wlan_cycle_power(ep);
		if (ret)
			goto isolate;
	}
held:
	stage = "release";
	msleep(PCIE_T_PVPERL_MS);
	ret = -EIO;
	if (gpiod_get_value_cansleep(port->reset) != 1)
		goto isolate;
	pcie->vermeer_perst_held = false;
	if (gpiod_set_value_cansleep(port->reset, 0) ||
	    gpiod_get_value_cansleep(port->reset) != 0)
		goto isolate;
	stage = "training";
	ret = readw_poll_timeout(status, val, val == U16_MAX ||
				 (val & (PCI_EXP_LNKSTA_DLLLA | PCI_EXP_LNKSTA_LT)) ==
				 PCI_EXP_LNKSTA_DLLLA, 1000, 1000000);
	if (ret || val == U16_MAX)
		goto isolate;
	/* Conventional reset configuration recovery time after link up. */
	msleep(100);
	val = readw(status);
	if (val == U16_MAX || (val & (PCI_EXP_LNKSTA_DLLLA | PCI_EXP_LNKSTA_LT)) !=
	    PCI_EXP_LNKSTA_DLLLA || pci_channel_offline(ep))
		goto isolate;

	/* A failed noirq link check may have blocked DWC config access. */
	stage = "endpoint";
	smp_store_release(&vermeer_blocked_rc, NULL);
	if (!pci_device_is_present(ep) ||
	    pci_read_config_word(ep, PCI_COMMAND, &val) ||
	    (val & PCI_COMMAND_MASTER) || !ep->pm_cap ||
	    pci_read_config_word(ep, ep->pm_cap + PCI_PM_CTRL, &val) ||
	    val == U16_MAX || (val & PCI_PM_CTRL_STATE_MASK) != PCI_D0)
		goto isolate;
	/* PERST completed and the endpoint itself reports D0. */
	pci_update_current_state(ep, PCI_UNKNOWN);
	if (ep->current_state != PCI_D0 || pci_load_saved_state(ep, state))
		goto isolate;
	if (ep->saved_config_space[PCI_COMMAND / 4] & PCI_COMMAND_MASTER) {
		ep->state_saved = false;
		goto isolate;
	}
	pci_restore_state(ep);
	if (pci_read_config_word(ep, PCI_COMMAND, &val) ||
	    (val & (PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER)) != PCI_COMMAND_MEMORY)
		goto isolate;
	if (pci_read_config_dword(ep, PCI_BASE_ADDRESS_0, &bar) ||
	    (bar & PCI_BASE_ADDRESS_MEM_MASK) != lower_32_bits(pci_bus_address(ep, 0)))
		goto isolate;
	if ((bar & PCI_BASE_ADDRESS_MEM_TYPE_MASK) == PCI_BASE_ADDRESS_MEM_TYPE_64 &&
	    (pci_read_config_dword(ep, PCI_BASE_ADDRESS_1, &bar) ||
	     bar != upper_32_bits(pci_bus_address(ep, 0))))
		goto isolate;
	dev_info(dev, "RC0 Kiwi link restored with bus mastering disabled\n");
	ret = 0;
	goto out;
isolate:
	dev_err_ratelimited(dev, "RC0 Kiwi PERST recovery failed (%d)\n", ret ?: -EIO);
	smp_store_release(&vermeer_blocked_rc, pcie->pci);
	pcie->vermeer_perst_held = !gpiod_set_value_cansleep(port->reset, 1) &&
				   gpiod_get_value_cansleep(port->reset) == 1;
	if (!pcie->vermeer_perst_held)
		dev_err(dev, "RC0 failed to hold PERST after recovery failure\n");
	ret = ret ?: -EIO;
out:
	if (ret)
		dev_err(dev, "KiwiLink stage=%s ret=%d sample=%#x ltssm=%#x state=%d\n",
			stage, ret, val, raw, ep->current_state);
	vermeer_rc0_release(RC0_MHI_WAKE);
	return ret;
}

int vermeer_pcie_recover_link(struct pci_dev *ep, struct pci_saved_state *state)
{
	return vermeer_rc0_retrain(ep, state, false);
}
EXPORT_SYMBOL_GPL(vermeer_pcie_recover_link);

int vermeer_pcie_restart_wlan(struct pci_dev *ep, struct pci_saved_state *state)
{
	return vermeer_rc0_retrain(ep, state, true);
}
EXPORT_SYMBOL_GPL(vermeer_pcie_restart_wlan);

/* Only the iATU child mapper checks qcom_pcie_link_up() before every
 * config access. ECAM, unlike this board's 1 MiB window, cannot rely on
 * vermeer_blocked_rc. In noirq only the local TLMM GPIO may be sampled.
 */
static bool vermeer_rc0_reset_held(struct qcom_pcie *pcie)
{
	struct qcom_pcie_port *port;

	if (!pcie || pcie->suspended || pcie->vermeer_resume_incomplete ||
	    pcie->pci->pp.ecam_enabled || !vermeer_pcie_clocks_restored() ||
	    smp_load_acquire(&vermeer_blocked_rc) != pcie->pci ||
	    !READ_ONCE(pcie->vermeer_perst_held) || !list_is_singular(&pcie->ports))
		return false;
	port = list_first_entry(&pcie->ports, struct qcom_pcie_port, list);
	return port->reset && !gpiod_cansleep(port->reset) &&
	       gpiod_get_value(port->reset) == 1;
}

bool vermeer_pcie_reset_isolated(struct pci_dev *ep)
{
	struct pci_host_bridge *bridge = pci_find_host_bridge(ep->bus);
	struct device *dev = bridge ? bridge->dev.parent : NULL;
	struct qcom_pcie *pcie;

	if (!dev || !qcom_pcie_vermeer_rc0(dev) ||
	    ep->vendor != PCI_VENDOR_ID_QCOM || ep->device != 0x1107)
		return false;
	pcie = dev_get_drvdata(dev);
	return pcie && pcie->pci->pp.bridge == bridge && vermeer_rc0_reset_held(pcie);
}
EXPORT_SYMBOL_GPL(vermeer_pcie_reset_isolated);

/* Last resort on driver removal only. The endpoint can no longer be
 * trusted to obey PCI_COMMAND. Leave PERST# asserted until host re-init.
 * Do not probe endpoint config or BARs to validate a broken link.
 */
int vermeer_pcie_hold_reset_on_remove(struct pci_dev *ep)
{
	struct pci_host_bridge *bridge = pci_find_host_bridge(ep->bus);
	struct device *dev = bridge ? bridge->dev.parent : NULL;
	struct qcom_pcie_port *port;
	struct qcom_pcie *pcie;
	int ret = -ENODEV;

	if (!dev || !qcom_pcie_vermeer_rc0(dev) ||
	    ep->vendor != PCI_VENDOR_ID_QCOM || ep->device != 0x1107)
		return -ENODEV;
	if (!vermeer_rc0_claim(RC0_MHI_WAKE))
		return -EBUSY;
	pcie = dev_get_drvdata(dev);
	if (!pcie || pcie->pci->pp.bridge != bridge || pcie->suspended ||
	    !list_is_singular(&pcie->ports))
		goto out;
	port = list_first_entry(&pcie->ports, struct qcom_pcie_port, list);
	if (!port->reset)
		goto out;
	ret = gpiod_set_value_cansleep(port->reset, 1);
	if (ret)
		goto out;
	msleep(PCIE_T_PVPERL_MS);
	if (gpiod_get_value_cansleep(port->reset) != 1)
		ret = -EIO;
out:
	vermeer_rc0_release(RC0_MHI_WAKE);
	return ret;
}
EXPORT_SYMBOL_GPL(vermeer_pcie_hold_reset_on_remove);

int qcom_pcie_vermeer_check_link(struct qcom_pcie *pcie)
{
	struct dw_pcie *pci = pcie->pci;
	u16 cap = dw_pcie_find_capability(pci, PCI_CAP_ID_EXP);

	if (!cap)
		return -ENODEV;
	return vermeer_pcie_check_link(pci->dev, pcie->parf,
				       pci->dbi_base + cap + PCI_EXP_LNKSTA);
}

static int qcom_pcie_vermeer_suspend(struct qcom_pcie *pcie)
{
	struct qcom_pcie_resources_2_7_0 *res = &pcie->res.v2_7_0;
	struct device *dev = pcie->pci->dev;
	struct qcom_pcie_port *port;
	int i;

	if (!pcie->use_pm_opp || pcie->suspended ||
	    !qcom_pcie_vermeer_rc0(dev) || !list_is_singular(&pcie->ports)) {
		if (vermeer_drv_armed())
			dev_info(dev, "KiwiFast skip opp=%d suspended=%d rc0=%d single=%d\n",
				 pcie->use_pm_opp, pcie->suspended, qcom_pcie_vermeer_rc0(dev),
				 list_is_singular(&pcie->ports));
		return 0;
	}

	port = list_first_entry(&pcie->ports, struct qcom_pcie_port, list);
	for (i = 0; i < res->num_clks; i++)
		if (res->clks[i].id && !strcmp(res->clks[i].id, "aux"))
			return vermeer_pcie_suspend(dev, pcie->parf, port->phy,
						    res->clks[i].clk);
	if (vermeer_drv_armed())
		dev_info(dev, "KiwiFast skip missing aux clocks=%d\n", res->num_clks);
	return 0;
}

int vermeer_rc0_handoff(struct qcom_pcie *pcie)
{
	struct device *dev = pcie->pci->dev;
	int ret;

	/* Child noirq is complete. A failed suspend gets no resume. */
	smp_store_release(&vermeer_blocked_rc, pcie->pci);
	ret = qcom_pcie_vermeer_suspend(pcie);
	/* A skipped or probe-only handoff is not a fast suspend. */
	if (vermeer_drv_armed()) {
		bool skipped = !ret && vermeer_pcie_clocks_restored();

		dev_info(dev, "KiwiFast noirq handoff=%d skipped=%d\n", ret, skipped);
		if (skipped)
			ret = -EAGAIN;
	}
	/* On abort the core resumes children without resuming this
	 * host. Clock votes alone do not establish link readiness.
	 * The handoff helper has dropped drv_lock before this check.
	 */
	if (ret && vermeer_pcie_clocks_restored() &&
	    !qcom_pcie_vermeer_check_link(pcie))
		smp_store_release(&vermeer_blocked_rc, NULL);
	return ret;
}

int vermeer_rc0_restore_access(struct qcom_pcie *pcie)
{
	struct device *dev = pcie->pci->dev;
	int ret;

	/* Restore AP access before the first DBI read, including PM aborts. */
	ret = vermeer_pcie_resume(dev, pcie->parf);
	if (ret)
		return ret;
	pcie->vermeer_resume_incomplete = false;
	if (smp_load_acquire(&vermeer_blocked_rc) == pcie->pci) {
		ret = qcom_pcie_vermeer_check_link(pcie);
		if (ret)
			return ret;
		smp_store_release(&vermeer_blocked_rc, NULL);
		vermeer_pm_mark(VERMEER_PM_RC_LINK);
	}
	return 0;
}

static int vermeer_host_suspend(struct device *dev, struct qcom_pcie *pcie,
				int (*host_pm)(struct device *))
{
	int ret;

	/* No M3 handoff or host deinit for a quarantined endpoint. Leave
	 * the AP votes and config gate unchanged across suspend-to-idle.
	 */
	if (pm_suspend_target_state == PM_SUSPEND_TO_IDLE &&
	    qcom_pcie_vermeer_rc0(dev) && vermeer_rc0_reset_held(pcie)) {
		pcie->vermeer_isolated_sleep = true;
		return 0;
	}
	if (pcie->vermeer_resume_incomplete ||
	    smp_load_acquire(&vermeer_blocked_rc) == pcie->pci)
		return -ENOLINK;
	if (pcie->vermeer_l1_restore_pending) {
		ret = vermeer_rc0_restore_l1(pcie);
		if (ret)
			return ret;
	}
	return host_pm(dev);
}

static int vermeer_host_resume(struct device *dev, struct qcom_pcie *pcie,
			       int (*host_pm)(struct device *))
{
	if (pcie->vermeer_isolated_sleep) {
		pcie->vermeer_isolated_sleep = false;
		return vermeer_rc0_reset_held(pcie) ? 0 : -ENOLINK;
	}
	/* A failed ICC or clock resume must not lead to local DBI probing. */
	if (qcom_pcie_vermeer_rc0(dev))
		pcie->vermeer_resume_incomplete = true;
	return host_pm(dev);
}

int vermeer_rc0_pm(struct device *dev, bool suspend, int (*host_pm)(struct device *))
{
	struct qcom_pcie *pcie = dev_get_drvdata(dev);
	int ret;

	if (!pcie || !qcom_pcie_vermeer_rc0(dev))
		return host_pm(dev);
	if (suspend) {
		if (!vermeer_rc0_claim(RC0_HOST_PM))
			return -EBUSY;
		ret = vermeer_host_suspend(dev, pcie, host_pm);
		if (!ret)
			return 0;
	} else {
		ret = vermeer_host_resume(dev, pcie, host_pm);
	}
	vermeer_rc0_release(RC0_HOST_PM);
	return ret;
}
