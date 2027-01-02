// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2016-2018, The Linux Foundation. All rights reserved.
 * Copyright (c) 2023-2024, Qualcomm Innovation Center, Inc. All rights reserved.
 */


#include <linux/platform_device.h>
#include <linux/module.h>
#include <linux/suspend.h>
#include <soc/qcom/rpmh.h>
#include "rpmh-internal.h"

static void rpmh_stop_retry(void *data)
{
	struct vermeer_rpmh_retry *retry = data;
	struct rsc_drv *drv = dev_get_drvdata(retry->dev->parent);

	scoped_guard(spinlock_irqsave, &drv->lock) {
		retry->stopped = true;
		list_del_init(&retry->pending);
	}
	cancel_work_sync(&retry->work);
}

int devm_vermeer_rpmh_retry_init(struct device *dev, struct vermeer_rpmh_retry *retry,
				work_func_t fn)
{
	retry->dev = dev;
	retry->stopped = false;
	INIT_LIST_HEAD(&retry->pending);
	INIT_WORK(&retry->work, fn);
	return devm_add_action_or_reset(dev, rpmh_stop_retry, retry);
}

/* Serialize enrolment with PM_POST, including the suspend abort path. */
bool vermeer_rpmh_defer_retry(struct vermeer_rpmh_retry *retry,
			      enum vermeer_rpmh_retry_action action)
{
	struct rsc_drv *drv = dev_get_drvdata(retry->dev->parent);

	guard(spinlock_irqsave)(&drv->lock);
	if (retry->stopped)
		return true;
	if (action == VERMEER_RETRY_CANCEL) {
		list_del_init(&retry->pending);
		return true;
	}
	if (drv->freezing) {
		if (list_empty(&retry->pending))
			list_add_tail(&retry->pending, &drv->post_retries);
		return true;
	}
	if (action == VERMEER_RETRY_CHECK) {
		retry->post_seq = drv->post_seq;
		return false;
	}
	/* Never loop on a persistent rejection within the same PM cycle. */
	if (action == VERMEER_RETRY_RESUBMIT && retry->post_seq == drv->post_seq)
		return false;
	queue_work(system_freezable_wq, &retry->work);
	return true;
}

static void rpmh_dispatch_retries(struct rsc_drv *drv)
{
	struct vermeer_rpmh_retry *retry, *tmp;

	lockdep_assert_held(&drv->lock);
	list_for_each_entry_safe(retry, tmp, &drv->post_retries, pending) {
		list_del_init(&retry->pending);
		queue_work(system_freezable_wq, &retry->work);
	}
}

/* PM prepare notifiers precede task and workqueue freezing. */
static int rpmh_wait_pm_notify(struct notifier_block *nb, unsigned long event, void *unused)
{
	struct rsc_drv *drv = container_of(nb, struct rsc_drv, wait_pm);
	bool entering;

	switch (event) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
	case PM_RESTORE_PREPARE:
		entering = true;
		break;
	case PM_POST_SUSPEND:
	case PM_POST_HIBERNATION:
	case PM_POST_RESTORE:
		entering = false;
		break;
	default:
		return NOTIFY_DONE;
	}

	guard(spinlock_irqsave)(&drv->lock);
	drv->freezing = entering;
	if (entering && drv->cleanup)
		wake_up(&drv->tcs_wait);
	if (!entering) {
		drv->post_seq++;
		rpmh_dispatch_retries(drv);
	}
	return NOTIFY_OK;
}

static void rpmh_wait_pm_unregister(void *data)
{
	unregister_pm_notifier(data);
}

int vermeer_rpmh_pm_init(struct platform_device *pdev, struct rsc_drv *drv)
{
	int ret;

	INIT_LIST_HEAD(&drv->post_retries);
	drv->wait_pm.notifier_call = rpmh_wait_pm_notify;
	ret = register_pm_notifier(&drv->wait_pm);
	if (ret)
		return ret;
	return devm_add_action_or_reset(&pdev->dev, rpmh_wait_pm_unregister, &drv->wait_pm);
}
