// SPDX-License-Identifier: GPL-2.0-only
/* OS4 mi_log binary snapshots, scoped to the thread performing the read. */
#include <linux/init.h>
#include <linux/hash.h>
#include <linux/uaccess.h>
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

static void mi_delay_snapshot(struct mi_delay_info *info, struct task_struct *task)
{
#ifdef CONFIG_TASK_DELAY_ACCT
	struct task_delay_info *delays = READ_ONCE(task->delays);

	if (delays) {
		guard(raw_spinlock_irqsave)(&delays->lock);
		info->blkio_delay = delays->blkio_delay;
		info->swapin_delay = delays->swapin_delay;
		info->freepages_delay = delays->freepages_delay;
	}
#endif
	info->fill_state = 3;
	info->cpu_runtime = READ_ONCE(task->se.sum_exec_runtime);
#ifdef CONFIG_SCHED_INFO
	info->cpu_run_delay = READ_ONCE(task->sched_info.run_delay);
#endif
	info->nvcsw = READ_ONCE(task->nvcsw);
	info->nivcsw = READ_ONCE(task->nivcsw);
}

static ssize_t mi_delay_read(struct file *file, char __user *buf, size_t count, loff_t *off)
{
	struct mi_delay_info info = {};
	loff_t pos = 0;

	/* OS4 reuses the same descriptor for consecutive snapshots. */
	mi_delay_snapshot(&info, current);
	return simple_read_from_buffer(buf, count, &pos, &info, sizeof(info));
}

static const struct proc_ops mi_delay_ops = {
	.proc_read = mi_delay_read,
};

#if IS_ENABLED(CONFIG_ANDROID_VENDOR_HOOKS) && IS_ENABLED(CONFIG_ANDROID_BINDER_IPC)
#include <trace/hooks/binder.h>
#include "../../../android/binder_internal.h"

struct mi_binder_info {
	u64 state;
	s32 caller, tgid;
	char comm[16];
	s32 tid;
	u32 reserved;
	u64 blkio, swapin, freepages, runtime, run_delay, voluntary, involuntary;
	u64 full;
};

static_assert(sizeof(struct mi_binder_info) == 104);
static_assert(offsetof(struct mi_binder_info, full) == 96);

struct mi_slot {
	struct mi_binder_info info;
	u64 birth;
	int transaction;
};

/* A collision evicts an older sample. Never retain Binder or task pointers. */
static struct mi_slot records[1024];
static DEFINE_SPINLOCK(record_lock);

static struct mi_slot *mi_record(pid_t tid)
{
	return &records[hash_32(tid, 10)];
}

static void mi_begin(void *data, struct task_struct *caller, struct task_struct *proc,
		     struct task_struct *thread, int node, struct binder_transaction *t,
		     bool pending)
{
	struct mi_slot sample = {};
	struct mi_delay_info before = {};

	if (caller->pid != caller->tgid || t->is_async)
		return;
	sample.birth = caller->start_boottime;
	sample.transaction = t->debug_id;
	sample.info.caller = caller->pid;
	sample.info.tgid = proc->tgid;
	get_task_comm(sample.info.comm, proc);
	if (thread) {
		sample.info.tid = thread->pid;
		mi_delay_snapshot(&before, thread);
		sample.info.blkio = before.blkio_delay;
		sample.info.swapin = before.swapin_delay;
		sample.info.freepages = before.freepages_delay;
		sample.info.runtime = before.cpu_runtime;
		sample.info.run_delay = before.cpu_run_delay;
		sample.info.voluntary = before.nvcsw;
		sample.info.involuntary = before.nivcsw;
	} else {
		sample.info.full = 1;
		sample.info.state = 1;
	}
	guard(spinlock)(&record_lock);
	*mi_record(caller->pid) = sample;
}

static void mi_complete(struct mi_slot *slot, int id, pid_t caller, pid_t tid,
			const struct mi_delay_info *after)
{
	struct mi_binder_info *r = &slot->info;

	if (slot->transaction != id || r->caller != caller || r->tid != tid || r->state)
		return;
	r->blkio = after->blkio_delay - r->blkio;
	r->swapin = after->swapin_delay - r->swapin;
	r->freepages = after->freepages_delay - r->freepages;
	r->runtime = after->cpu_runtime - r->runtime;
	r->run_delay = after->cpu_run_delay - r->run_delay;
	r->voluntary = after->nvcsw - r->voluntary;
	r->involuntary = after->nivcsw - r->involuntary;
	r->state = 1;
}

static void mi_end(void *data, struct binder_transaction *t)
{
	struct mi_delay_info after = {};

	if (t->from_tid != t->from_pid)
		return;
	mi_delay_snapshot(&after, current);
	guard(spinlock)(&record_lock);
	mi_complete(mi_record(t->from_tid), t->debug_id, t->from_tid, current->pid, &after);
}

static ssize_t mi_binder_read(struct file *file, char __user *buf, size_t len, loff_t *off)
{
	struct mi_slot *slot = mi_record(current->pid);
	struct mi_binder_info result;
	loff_t pos = 0;

	scoped_guard(spinlock, &record_lock) {
		if (slot->birth != current->start_boottime ||
		    slot->info.caller != current->pid || !slot->info.state)
			return -ESRCH;
		result = slot->info;
	}
	return simple_read_from_buffer(buf, len, &pos, &result, sizeof(result));
}

static ssize_t mi_binder_clear(struct file *file, const char __user *buf, size_t len, loff_t *off)
{
	char input[256], *args, *first;
	struct mi_slot *slot;
	int pid, ignored;

	if (!len || len >= sizeof(input))
		return -EINVAL;
	if (copy_from_user(input, buf, len))
		return -EFAULT;
	if (memchr(input, 0, len))
		return -EINVAL;
	input[len] = 0;
	args = strim(input);
	first = strsep(&args, " \t");
	if (!args || kstrtoint(first, 10, &pid) || pid <= 0 ||
	    kstrtoint(skip_spaces(args), 10, &ignored))
		return -EINVAL;
	if (pid != current->tgid && !capable(CAP_SYS_ADMIN))
		return -EPERM;
	slot = mi_record(pid);
	guard(spinlock)(&record_lock);
	if (slot->info.caller == pid)
		*slot = (struct mi_slot){};
	return len;
}

static const struct proc_ops mi_binder_ops = {
	.proc_read = mi_binder_read,
	.proc_write = mi_binder_clear,
};

static int __init mi_binder_init(struct proc_dir_entry *dir)
{
	int ret;

	ret = register_trace_android_vh_binder_restore_priority(mi_end, NULL);
	if (ret)
		return ret;
	ret = register_trace_android_vh_binder_proc_transaction(mi_begin, NULL);
	if (!ret) {
		if (proc_create("binder_delay", 0644, dir, &mi_binder_ops))
			return 0;
		unregister_trace_android_vh_binder_proc_transaction(mi_begin, NULL);
		ret = -ENOMEM;
	}
	unregister_trace_android_vh_binder_restore_priority(mi_end, NULL);
	tracepoint_synchronize_unregister();
	return ret;
}
#else
static int __init mi_binder_init(struct proc_dir_entry *dir)
{
	return 0;
}
#endif

static int __init mi_log_init(void)
{
	struct proc_dir_entry *dir;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	dir = proc_mkdir("mi_log", NULL);
	if (!dir)
		return -ENOMEM;
	if (!proc_create("delay", 0444, dir, &mi_delay_ops)) {
		proc_remove(dir);
		return -ENOMEM;
	}
	ret = mi_binder_init(dir);
	if (ret)
		proc_remove(dir);
	return ret;
}
late_initcall(mi_log_init);
