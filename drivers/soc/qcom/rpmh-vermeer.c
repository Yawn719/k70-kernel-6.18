// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2016-2018, The Linux Foundation. All rights reserved.
 * Copyright (c) 2023-2024, Qualcomm Innovation Center, Inc. All rights reserved.
 */


#include <linux/devm-helpers.h>
#include <linux/platform_device.h>
#include <linux/timekeeping.h>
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

/*
 * CPU PM and genpd can run with the tick frozen and RCU idle. Check for
 * missed completions on a natural wakeup, outside both notifier chains.
 */
static void rpmh_scan_stalled(struct rsc_drv *drv)
{
	unsigned long armed, delay;
	u64 now, delay_ns = RPMH_TIMEOUT_NS;
	u32 targets = 0;
	int i;

	scoped_guard(spinlock_irqsave, &drv->lock) {
		armed = drv->tcs_armed | drv->cleanup;
		if (drv->reap_paused || !armed)
			return;

		now = ktime_get_boottime_ns();
		for_each_set_bit(i, &armed, MAX_TCS_NR) {
			u64 deadline = drv->deadline_ns[i];

			if (deadline > now) {
				if (deadline - now < delay_ns)
					delay_ns = deadline - now;
			} else if (!(drv->stalled & BIT(i))) {
				targets |= BIT(i);
			}
		}
		/* Already reported slots need work only on a late completion. */
		if (drv->stalled & armed)
			targets |= rpmh_pending_irqs(drv) &
				   drv->stalled & armed;
		targets &= ~drv->reap_targets;
		drv->reap_targets |= targets;
		delay = nsecs_to_jiffies(delay_ns);
		mod_timer(&drv->reap_timer, jiffies + (delay ?: 1));
	}
	if (targets)
		queue_work(system_freezable_wq, &drv->reap_work);
}

static void rpmh_check_stalled(struct timer_list *timer)
{
	struct rsc_drv *drv = timer_container_of(drv, timer, reap_timer);

	rpmh_scan_stalled(drv);
}

#ifdef CONFIG_PM_SLEEP
static int rpmh_reap_prepare(struct device *dev)
{
	struct rsc_drv *drv = dev_get_drvdata(dev);

	/* Block both rearm paths before waiting for a running callback. */
	scoped_guard(spinlock_irqsave, &drv->lock)
		drv->reap_paused = true;
	timer_delete_sync(&drv->reap_timer);

	/*
	 * The timer queues outside drv->lock. Stop it before removing work
	 * stranded by the freezer. Never flush a frozen queue or hold the
	 * RSC lock while cancelling. Complete rebuilds targets from deadlines.
	 */
	cancel_work_sync(&drv->reap_work);
	scoped_guard(spinlock_irqsave, &drv->lock)
		drv->reap_targets = 0;

	return 0;
}

static int rpmh_reap_pm_pending(struct device *dev)
{
	struct rsc_drv *drv = dev_get_drvdata(dev);

	/* Drain latched completions while the background worker is frozen. */
	rpmh_reap_pending(drv);

	return 0;
}

static void rpmh_reap_complete(struct device *dev)
{
	struct rsc_drv *drv = dev_get_drvdata(dev);

	/*
	 * A completion can latch after resume_early, or an aborted suspend
	 * can skip it entirely. Drain before rebuilding the frozen work.
	 */
	rpmh_reap_pending(drv);
	scoped_guard(spinlock_irqsave, &drv->lock)
		drv->reap_paused = false;

	/* Jiffies can stand still across s2idle. Also handle suspend abort. */
	rpmh_scan_stalled(drv);
}

const struct dev_pm_ops rpmh_reap_pm_ops = {
	.prepare = rpmh_reap_prepare,
	.suspend_late = rpmh_reap_pm_pending,
	.resume_early = rpmh_reap_pm_pending,
	.complete = rpmh_reap_complete,
};
#endif

static void rpmh_stop_reap_timer(void *data)
{
	struct rsc_drv *drv = data;

	timer_shutdown_sync(&drv->reap_timer);
}

int vermeer_rpmh_pm_init(struct platform_device *pdev, struct rsc_drv *drv,
			 work_func_t reap)
{
	int ret;

	ret = devm_work_autocancel(&pdev->dev, &drv->reap_work, reap);
	if (ret)
		return ret;
	/* Devres shuts down the timer before cancelling queued work. */
	timer_setup(&drv->reap_timer, rpmh_check_stalled, TIMER_DEFERRABLE);
	ret = devm_add_action_or_reset(&pdev->dev, rpmh_stop_reap_timer, drv);
	if (ret)
		return ret;
	INIT_LIST_HEAD(&drv->post_retries);
	drv->wait_pm.notifier_call = rpmh_wait_pm_notify;
	ret = register_pm_notifier(&drv->wait_pm);
	if (ret)
		return ret;
	return devm_add_action_or_reset(&pdev->dev, rpmh_wait_pm_unregister, &drv->wait_pm);
}
