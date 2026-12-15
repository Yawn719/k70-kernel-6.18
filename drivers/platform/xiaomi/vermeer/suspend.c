// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/of.h>
#include <linux/suspend.h>
#include <linux/vermeer_diag.h>
#include <trace/events/power.h>

/* machine_suspend brackets each retry, including a pending wakeup. */
static void vermeer_suspend_resume(void *unused, const char *action,
				   int val, bool start)
{
	if (val == PM_SUSPEND_TO_IDLE && !strcmp(action, "machine_suspend"))
		vermeer_mc_window(start);
	else if (start && !strcmp(action, "console_resume_all"))
		vermeer_apm_thaw();
}

/* Clock and SMEM snapshots need process context, outside the tracepoint. */
static int vermeer_prepare_late(void)
{
	vermeer_xo_s2idle(true);
	vermeer_dsp_s2idle(true);
	return 0;
}

static void vermeer_restore_early(void)
{
	vermeer_dsp_s2idle(false);
	vermeer_xo_s2idle(false);
}

static const struct platform_s2idle_ops vermeer_s2idle_ops = {
	.prepare_late = vermeer_prepare_late,
	.restore_early = vermeer_restore_early,
};

static int __init vermeer_suspend_init(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;

	ret = register_trace_suspend_resume(vermeer_suspend_resume, NULL);
	if (ret)
		return ret;

	s2idle_set_ops(&vermeer_s2idle_ops);
	return 0;
}
subsys_initcall(vermeer_suspend_init);
