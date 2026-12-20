// SPDX-License-Identifier: GPL-2.0-only
/* OS4 mi_log binary snapshots, scoped to the thread performing the read. */
#include <linux/init.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/delayacct.h>

struct mi_delay_info {
	u64 fill_state;
	u64 blkio_delay;
	u64 swapin_delay;
	u64 freepages_delay;
	u64 cpu_runtime;
	u64 cpu_run_delay;
	u64 nvcsw;
	u64 nivcsw;
};

static_assert(sizeof(struct mi_delay_info) == 64);

static void mi_delay_snapshot(struct mi_delay_info *info)
{
#ifdef CONFIG_TASK_DELAY_ACCT
	struct task_delay_info *delays = current->delays;

	if (delays) {
		guard(raw_spinlock_irqsave)(&delays->lock);
		info->blkio_delay = delays->blkio_delay;
		info->swapin_delay = delays->swapin_delay;
		info->freepages_delay = delays->freepages_delay;
	}
#endif
	info->fill_state = 3;
	info->cpu_runtime = current->se.sum_exec_runtime;
#ifdef CONFIG_SCHED_INFO
	info->cpu_run_delay = current->sched_info.run_delay;
#endif
	info->nvcsw = current->nvcsw;
	info->nivcsw = current->nivcsw;
}

static ssize_t mi_delay_read(struct file *file, char __user *buf, size_t count, loff_t *off)
{
	struct mi_delay_info info = {};
	loff_t pos = 0;

	/* OS4 reuses the same descriptor for consecutive snapshots. */
	mi_delay_snapshot(&info);
	return simple_read_from_buffer(buf, count, &pos, &info, sizeof(info));
}

static const struct proc_ops mi_delay_ops = {
	.proc_read = mi_delay_read,
};

static int __init mi_log_init(void)
{
	struct proc_dir_entry *dir;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	dir = proc_mkdir("mi_log", NULL);
	if (!dir)
		return -ENOMEM;
	if (!proc_create("delay", 0444, dir, &mi_delay_ops)) {
		proc_remove(dir);
		return -ENOMEM;
	}
	return 0;
}
late_initcall(mi_log_init);
