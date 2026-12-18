// SPDX-License-Identifier: GPL-2.0-only
/* Retain the board's restart deadline without changing generic reboot code. */
#include <linux/init.h>
#include <linux/of.h>
#include <linux/reboot.h>
#include <linux/timer.h>

static void vermeer_restart_timeout(struct timer_list *timer)
{
	pr_emerg("Vermeer: normal restart timed out\n");
	emergency_restart();
}

static DEFINE_TIMER(vermeer_restart_timer, vermeer_restart_timeout);

static int vermeer_restart(struct notifier_block *nb, unsigned long action, void *data)
{
	if (action == SYS_RESTART)
		mod_timer(&vermeer_restart_timer, jiffies + 15 * HZ);
	return NOTIFY_DONE;
}

static struct notifier_block vermeer_restart_nb = {
	.notifier_call = vermeer_restart,
	.priority = INT_MAX,
};

static int __init vermeer_restart_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	return register_reboot_notifier(&vermeer_restart_nb);
}
subsys_initcall(vermeer_restart_init);
