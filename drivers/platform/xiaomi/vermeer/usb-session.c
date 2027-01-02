// SPDX-License-Identifier: GPL-2.0
/* Copyright (c) 2018, The Linux Foundation. All rights reserved.
 *
 * Inspired by dwc3-of-simple.c
 */

#include <linux/clk.h>
#include <linux/device.h>
#include <linux/interrupt.h>
#include <linux/pm_runtime.h>
#include <linux/power_supply.h>
#include <linux/suspend.h>
#include "usb-session.h"

/*
 * The Vermeer DT names GCC_CFG_NOC_USB3_PRIM_AXI_CLK "cfg_noc" and
 * GCC_AGGRE_USB3_PRIM_AXI_CLK "iface". These correspond to iface_clk
 * and bus_aggr_clk in the Kalama downstream driver, respectively.
 * The interface FSM must run before the master clock and stop after it.
 * clk_bulk_disable_unprepare() walks the same array in reverse.
 */
void vermeer_usb_order_clocks(struct clk_bulk_data *clks, int count)
{
	static const char * const order[] = {
		"xo", "sleep", "cfg_noc", "core", "mock_utmi", "iface",
	};
	struct clk_bulk_data sorted[ARRAY_SIZE(order)];
	int i, j;

	if (count != ARRAY_SIZE(order))
		return;

	for (i = 0; i < ARRAY_SIZE(order); i++) {
		for (j = 0; j < count; j++)
			if (clks[j].id && !strcmp(clks[j].id, order[i]))
				break;
		if (j == count)
			return;
		sorted[i] = clks[j];
	}
	memcpy(clks, sorted, sizeof(sorted));
}

static bool vermeer_usb_online(struct vermeer_usb_session *session)
{
	union power_supply_propval online;
	struct power_supply *usb;
	int ret;

	if (!session->dwc || !session->configured(session->dwc))
		return false;

	/*
	 * The board forces VBUS-valid, so the PHY can retain stale link
	 * state after unplug. Confirm that the PMIC still detects input.
	 */
	usb = power_supply_get_by_name("usb");
	if (!usb)
		return false;
	ret = power_supply_get_property(usb, POWER_SUPPLY_PROP_ONLINE, &online);
	power_supply_put(usb);

	return !ret && online.intval;
}

/*
 * After the first veto, block wakeup_count reads instead of repeatedly
 * failing suspend and extending Android's retry delay beyond unplug.
 * Recheck VBUS as gadget disconnect events can be lost on this board.
 * A stalled worker must not leave a permanent wakeup source behind.
 */
static void vermeer_usb_hold(struct vermeer_usb_session *session)
{
	__pm_wakeup_event(session->ws, 5000);
	mod_delayed_work(system_freezable_wq, &session->check,
			 msecs_to_jiffies(2000));
}

static void vermeer_usb_check(struct work_struct *work)
{
	struct vermeer_usb_session *session =
		container_of(to_delayed_work(work), struct vermeer_usb_session, check);

	if (vermeer_usb_online(session))
		vermeer_usb_hold(session);
	else
		__pm_relax(session->ws);
}

void vermeer_usb_init(struct vermeer_usb_session *session, struct device *dev,
		      struct dwc3 *dwc, bool (*configured)(struct dwc3 *dwc))
{
	session->dwc = dwc;
	session->configured = configured;
	INIT_DELAYED_WORK(&session->check, vermeer_usb_check);
	session->ws = wakeup_source_register(dev, "vermeer-usb-session");
	if (!session->ws)
		dev_warn(dev, "USB session wakeup source unavailable\n");
}

void vermeer_usb_stop(struct vermeer_usb_session *session)
{
	if (session->ws) {
		disable_delayed_work_sync(&session->check);
		wakeup_source_unregister(session->ws);
		session->ws = NULL;
	}
	session->dwc = NULL;
}

bool vermeer_usb_veto(struct vermeer_usb_session *session)
{
	if (pm_suspend_target_state == PM_SUSPEND_TO_IDLE || !vermeer_usb_online(session))
		return false;
	if (session->ws)
		vermeer_usb_hold(session);
	return true;
}

/* Recheck the configured link after prepare, before gadget disconnect. */
int vermeer_usb_suspend(struct vermeer_usb_session *session, struct device *dev,
			 bool suspended, int irq)
{
	int ret;

	if (pm_suspend_target_state != PM_SUSPEND_TO_IDLE || !vermeer_usb_online(session))
		return 0;
	if (!pm_runtime_active(dev) || suspended || irq <= 0)
		return -EBUSY;
	ret = enable_irq_wake(irq);
	if (ret)
		return dev_err_probe(dev, ret, "cannot arm gadget wake IRQ\n");
	session->irq = irq;
	device_set_wakeup_path(dev);
	return 0;
}

/* Also runs on unwind if another device aborts suspend. */
int vermeer_usb_resume(struct vermeer_usb_session *session)
{
	int ret = disable_irq_wake(session->irq);

#ifdef CONFIG_PM_SLEEP
	if (session->ws && pm_wakeup_irq() == session->irq)
		__pm_wakeup_event(session->ws, 1000);
#endif
	session->irq = 0;
	return ret;
}
