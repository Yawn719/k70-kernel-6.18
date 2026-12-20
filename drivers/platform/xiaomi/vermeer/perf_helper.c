// SPDX-License-Identifier: GPL-2.0-only
/* OS4 MiMD userspace ABI. Policy and trigger generation stay in userspace. */
#include <linux/cgroup.h>
#include <linux/kfifo.h>
#include <linux/memcontrol.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/sizes.h>
#include <linux/swap.h>
#include <linux/uaccess.h>

static DEFINE_MUTEX(event_lock);
static DEFINE_KFIFO(events, u64, 16);

static ssize_t mimdtrigger_show(struct kobject *kobj, struct kobj_attribute *attr,
				char *buf)
{
	u64 event;

	guard(mutex)(&event_lock);
	if (!kfifo_get(&events, &event))
		return 0;
	return sysfs_emit(buf, "%lld\n", (s64)event);
}

static ssize_t mimdtrigger_store(struct kobject *kobj, struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	u64 event;
	int ret = kstrtou64(buf, 10, &event);

	if (ret || memchr(buf, 0, count))
		return -EINVAL;
	guard(mutex)(&event_lock);
	/* perf_helper accepts eleven outstanding events. */
	if (kfifo_len(&events) >= 11)
		return -ENOSPC;
	kfifo_put(&events, event);
	return count;
}
static struct kobj_attribute mimdtrigger = __ATTR_RW(mimdtrigger);

/* Bound a single synchronous request, including root-cgroup boot reclaim. */
#define RECLAIM_MAX_PAGES (SZ_256M / PAGE_SIZE)
static DEFINE_MUTEX(reclaim_lock);
static atomic_long_t last_reclaimed;

static int reclaim_pages_once(struct mem_cgroup *memcg, unsigned long pages)
{
	unsigned long reclaimed;

	if (!pages)
		return -ERANGE;
	/* OS4 requests 262144 or 393216 pages and aborts on a short/failed write. */
	pages = min(pages, RECLAIM_MAX_PAGES);
	if (!mutex_trylock(&reclaim_lock))
		return -EBUSY;
	reclaimed = try_to_free_mem_cgroup_pages(memcg, pages, GFP_KERNEL,
			MEMCG_RECLAIM_MAY_SWAP | MEMCG_RECLAIM_PROACTIVE, NULL);
	atomic_long_set(&last_reclaimed, reclaimed);
	mutex_unlock(&reclaim_lock);
	return 0;
}

static ssize_t reclaim_once(struct kernfs_open_file *of, char *buf,
			    size_t count, loff_t off)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(of_css(of));
	unsigned long pages;
	int ret;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID))
		return -EPERM;
	if (memchr(buf, 0, count) || kstrtoul(strim(buf), 10, &pages))
		return -EINVAL;
	/* This write is a trigger, not a user-selected byte count. */
	mem_cgroup_flush_stats_ratelimited(memcg);
	pages = memcg_page_state(memcg, NR_INACTIVE_ANON);
	if (!pages)
		return count;
	ret = reclaim_pages_once(memcg, pages);
	return ret ? ret : (ssize_t)count;
}

static struct cftype mimd_files[] = {
	{ .name = "reclaim_once", .write = reclaim_once, .max_write_len = 32 },
	{}
};

static int global_reclaim_show(struct seq_file *m, void *v)
{
	seq_printf(m, "reclaim %lu pages\n", atomic_long_read(&last_reclaimed));
	return 0;
}

static ssize_t global_reclaim_write(struct file *file, const char __user *buf,
				    size_t count, loff_t *pos)
{
	unsigned long pages;
	int ret;

	if (!count || count > 32)
		return -EINVAL;
	ret = kstrtoul_from_user(buf, count, 10, &pages);
	if (!ret)
		ret = reclaim_pages_once(root_mem_cgroup, pages);
	return ret ? ret : (ssize_t)count;
}
static int global_reclaim_open(struct inode *inode, struct file *file)
{
	return single_open(file, global_reclaim_show, NULL);
}

static const struct proc_ops global_reclaim_proc_ops = {
	.proc_open = global_reclaim_open,
	.proc_read = seq_read,
	.proc_write = global_reclaim_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* Retain only a bounded, volatile history. Never forward app names to printk. */
struct service_log {
	struct mutex lock;
	unsigned int next;
	unsigned int used;
	char lines[64][256];
};

static struct service_log mimd_log, perf_log;

static int log_show(struct seq_file *m, void *v)
{
	struct service_log *log = m->private;
	unsigned int i;

	guard(mutex)(&log->lock);
	for (i = log->used; i; i--) {
		unsigned int slot = (log->next + ARRAY_SIZE(log->lines) - i) % ARRAY_SIZE(log->lines);

		seq_printf(m, "%s\n", log->lines[slot]);
	}
	return 0;
}

static int log_open(struct inode *inode, struct file *file)
{
	return single_open(file, log_show, pde_data(inode));
}

static ssize_t log_write(struct file *file, const char __user *buf,
			 size_t count, loff_t *pos)
{
	struct service_log *log = pde_data(file_inode(file));
	char line[sizeof(log->lines[0])];

	if (!count || count >= sizeof(line))
		return -EINVAL;
	if (copy_from_user(line, buf, count))
		return -EFAULT;
	line[count] = 0;
	guard(mutex)(&log->lock);
	strscpy(log->lines[log->next], strim(line), sizeof(line));
	log->next = (log->next + 1) % ARRAY_SIZE(log->lines);
	if (log->used < ARRAY_SIZE(log->lines))
		log->used++;
	return count;
}

static const struct proc_ops log_ops = {
	.proc_open = log_open,
	.proc_read = seq_read,
	.proc_write = log_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int __init mimd_init(void)
{
	struct module_kobject *mk;
	struct kobject *dir;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer") || mem_cgroup_disabled())
		return 0;
	mk = lookup_or_create_module_kobject("perf_helper");
	if (!mk)
		return -ENOMEM;
	dir = kobject_create_and_add("mimd", &mk->kobj);
	kobject_put(&mk->kobj);
	if (!dir)
		return -ENOMEM;
	ret = sysfs_create_file(dir, &mimdtrigger.attr);
	if (ret)
		goto put;
	ret = cgroup_add_legacy_cftypes(&memory_cgrp_subsys, mimd_files);
	if (ret)
		goto put;
	if (proc_create("global_reclaim", 0600, NULL, &global_reclaim_proc_ops)) {
		mutex_init(&mimd_log.lock);
		mutex_init(&perf_log.lock);
		proc_create_data("mimdlog", 0600, NULL, &log_ops, &mimd_log);
		proc_create_data("perflock_records", 0600, NULL, &log_ops, &perf_log);
		return 0;
	}
	cgroup_rm_cftypes(mimd_files);
	ret = -ENOMEM;
put:
	kobject_put(dir);
	return ret;
}
late_initcall(mimd_init);
