// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2011-2021, The Linux Foundation. All rights reserved.
 * Copyright (c) 2022-2025, Qualcomm Innovation Center, Inc. All rights reserved.
 */

/* Suspend policy for the built-in Vermeer sleep statistics provider. */
#include <linux/atomic.h>
#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/soc/qcom/vermeer.h>
#include <linux/suspend.h>
#include <linux/syscore_ops.h>
#include <linux/vermeer_lpass.h>

#include "stats-pm.h"

/* syscore_ops has no per-device argument. Register its list node once. */
static atomic_t stats_registered = ATOMIC_INIT(0);
static char k70_pd_susp_buf[448];
static char k70_clk_susp_buf[448];
static int k70_syscore_ran;

static int k70_pm_syscore_suspend(void)
{
#ifdef CONFIG_QCOM_RPMHPD
	k70_rpmhpd_snap_active(k70_pd_susp_buf, sizeof(k70_pd_susp_buf));
#endif
	vermeer_xo_summary(k70_clk_susp_buf, sizeof(k70_clk_susp_buf));
	k70_syscore_ran = 1;
	return 0;
}

static struct syscore_ops k70_pm_syscore_ops = {
	.suspend = k70_pm_syscore_suspend,
};

static int k70_stats_pm_notify(struct notifier_block *nb,
			       unsigned long action, void *data)
{
	struct vermeer_stats_pm *pm = container_of(nb, struct vermeer_stats_pm, nb);

	if (action == PM_SUSPEND_PREPARE) {
		vermeer_lpass_prepare(READ_ONCE(*pm->lpass_auto));
		pm->log(pm->dev, "pre_suspend");
	}
	if (action == PM_POST_SUSPEND) {
		pm->log(pm->dev, "post_suspend");
		vermeer_lpass_finish();
#ifdef CONFIG_QCOM_RPMH
		k70_dump_rpmh_sleep_votes();
#endif
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
		if (pm->votes) {
			bool acquired = mutex_trylock(pm->freq_lock);

			vermeer_freqsync(pm->votes, acquired);
			if (acquired)
				mutex_unlock(pm->freq_lock);
		}
#endif
		if (k70_syscore_ran) {
			k70_syscore_ran = 0;
			pr_info("K70PD_SUSP: %s\n", k70_pd_susp_buf);
			pr_info("K70CLK_SUSP: %s\n", k70_clk_susp_buf);
		}
	}
	return NOTIFY_DONE;
}

int vermeer_stats_register(struct vermeer_stats_pm *pm)
{
	int ret;

	if (atomic_cmpxchg(&stats_registered, 0, 1))
		return -EBUSY;
	k70_syscore_ran = 0;
	pm->nb.notifier_call = k70_stats_pm_notify;
	ret = register_pm_notifier(&pm->nb);
	if (ret) {
		atomic_set(&stats_registered, 0);
		return ret;
	}

	register_syscore_ops(&k70_pm_syscore_ops);
	pm->log(pm->dev, "probe");
	return 0;
}

void vermeer_stats_unregister(struct vermeer_stats_pm *pm)
{
	if (!pm->dev)
		return;

	unregister_pm_notifier(&pm->nb);
	unregister_syscore_ops(&k70_pm_syscore_ops);
	atomic_set(&stats_registered, 0);
}
