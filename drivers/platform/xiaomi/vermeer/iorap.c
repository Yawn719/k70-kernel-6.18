// SPDX-License-Identifier: GPL-2.0-only
/* Vermeer iorapd v2 sequential file profiles. The daemon performs readahead. */
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <trace/hooks/mm.h>

struct launch {
	u32 uid;
	s32 pid;
	char package[256];
};

struct profile {
	struct launch app;
	u32 count;
	u32 reserved;
	u64 size;
	u8 records[];
};

struct record {
	struct timespec64 mtime;
	u64 ino;
	u64 pages;
	char path[256];
	u32 words;
	u32 reserved;
	unsigned long bitmap[];
};

#define LB_CMD(n) _IOWR('L', n, struct launch)
#define MAX_FILES 64
#define MAX_PAGES 65536
#define MAX_PROFILES 16

struct sample {
	struct file *file;
	DECLARE_BITMAP(bits, MAX_PAGES);
};

/* One foreground launch at a time. No allocation or path walks in MM hooks. */
static DEFINE_MUTEX(control);
static struct launch target;
static struct sample *samples;
static DEFINE_SPINLOCK(sample_lock);
static unsigned int used;
static struct profile *cache[MAX_PROFILES];
static unsigned int next_slot;
static unsigned long expires;

static void note_pages(struct file *file, pgoff_t first, unsigned long count)
{
	unsigned int i;

	if (__kuid_val(current_uid()) != target.uid || first >= MAX_PAGES ||
	    !count || !S_ISREG(file_inode(file)->i_mode))
		return;
	spin_lock(&sample_lock);
	for (i = 0; i < used; i++)
		if (file_inode(samples[i].file) == file_inode(file))
			break;
	if (i < MAX_FILES) {
		if (i == used)
			samples[used++].file = get_file(file);
		bitmap_set(samples[i].bits, first, min(count, MAX_PAGES - first));
	}
	spin_unlock(&sample_lock);
}

static void on_read(void *unused, struct file *file, loff_t pos, size_t len)
{
	if (pos >= 0 && len)
		note_pages(file, pos >> PAGE_SHIFT,
			   DIV_ROUND_UP(offset_in_page(pos) + min_t(size_t, len, SZ_1M), PAGE_SIZE));
}

static void on_fault(void *unused, struct file *file, pgoff_t index)
{
	note_pages(file, index, 1);
}

static int slot_for(const struct launch *app)
{
	int i;

	for (i = 0; i < MAX_PROFILES; i++)
		if (cache[i] && cache[i]->app.uid == app->uid &&
		    !strcmp(cache[i]->app.package, app->package))
			return i;
	return -1;
}

static int save_profile(void)
{
	struct profile *p;
	unsigned int i;
	int slot;

	p = kvzalloc(sizeof(*p) + used * (sizeof(struct record) + MAX_PAGES / 8), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->app = target;
	p->size = sizeof(*p);
	for (i = 0; i < used; i++) {
		struct record *r = (void *)p + p->size;
		struct file *file = samples[i].file;
		struct inode *inode = file_inode(file);
		char buf[256], *path = d_path(&file->f_path, buf, sizeof(buf));
		loff_t size = i_size_read(inode);

		if (IS_ERR(path) || size <= 0 || size > MAX_PAGES * PAGE_SIZE ||
		    !(str_has_prefix(path, "/data/app/") || str_has_prefix(path, "/system/") ||
		      str_has_prefix(path, "/apex/") || str_has_prefix(path, "/product/")))
			continue;
		r->mtime = inode_get_mtime(inode);
		r->ino = inode->i_ino;
		r->pages = DIV_ROUND_UP(size, PAGE_SIZE);
		strscpy(r->path, path);
		r->words = BITS_TO_LONGS(r->pages);
		bitmap_copy_clear_tail(r->bitmap, samples[i].bits, r->pages);
		p->size += struct_size(r, bitmap, r->words);
		p->count++;
	}
	if (!p->count) {
		kvfree(p);
		return -ENODATA;
	}
	slot = slot_for(&target);
	if (slot < 0)
		slot = next_slot++ % MAX_PROFILES;
	kvfree(cache[slot]);
	cache[slot] = p;
	return 0;
}

static void release_samples(void)
{
	while (used)
		fput(samples[--used].file);
	kvfree(samples);
	samples = NULL;
}

static int stop_sampling(bool save)
{
	int ret = 0;

	unregister_trace_android_vh_filemap_read(on_read, NULL);
	unregister_trace_android_vh_filemap_fault_start(on_fault, NULL);
	tracepoint_synchronize_unregister();
	if (save)
		ret = save_profile();
	release_samples();
	return ret;
}

static void expire_launch(struct work_struct *work)
{
	guard(mutex)(&control);
	if (samples && time_after_eq(jiffies, expires))
		stop_sampling(false);
}
static DECLARE_DELAYED_WORK(timeout_work, expire_launch);

static int start_sampling(const struct launch *app)
{
	int ret;

	if (samples)
		stop_sampling(false);
	samples = kvcalloc(MAX_FILES, sizeof(*samples), GFP_KERNEL);
	if (!samples)
		return -ENOMEM;
	target = *app;
	ret = register_trace_android_vh_filemap_read(on_read, NULL);
	if (!ret) {
		ret = register_trace_android_vh_filemap_fault_start(on_fault, NULL);
		if (!ret) {
			expires = jiffies + 10 * HZ;
			mod_delayed_work(system_wq, &timeout_work, 10 * HZ);
			return 0;
		}
		unregister_trace_android_vh_filemap_read(on_read, NULL);
		tracepoint_synchronize_unregister();
	}
	release_samples();
	return ret;
}

static long launch_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct profile __user *user = (void __user *)arg;
	struct launch app;
	u64 capacity;
	int slot;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID) && __kuid_val(current_euid()) != 1000)
		return -EPERM;
	if (cmd == _IOR('L', 20, u32))
		return put_user(0x20000, (u32 __user *)arg);
	if (copy_from_user(&app, &user->app, sizeof(app)))
		return -EFAULT;
	if (!app.package[0] || !memchr(app.package, 0, sizeof(app.package)) || app.uid < 10000)
		return -EINVAL;
	guard(mutex)(&control);
	slot = slot_for(&app);
	switch (cmd) {
	case LB_CMD(1):
		return start_sampling(&app);
	case LB_CMD(3):
		if (samples && target.uid == app.uid && !strcmp(target.package, app.package))
			stop_sampling(false);
		if (slot >= 0) {
			kvfree(cache[slot]);
			cache[slot] = NULL;
		}
		return 0;
	case LB_CMD(5):
	case LB_CMD(6):
		if (!samples || target.uid != app.uid || strcmp(target.package, app.package))
			return -ENOENT;
		return stop_sampling(cmd == LB_CMD(5));
	case LB_CMD(7):
		return put_user(slot < 0 ? 0 : cache[slot]->size, &user->size);
	case LB_CMD(8):
		if (slot < 0)
			return -ENOENT;
		if (get_user(capacity, &user->size))
			return -EFAULT;
		if (capacity < cache[slot]->size)
			return -ENOSPC;
		return copy_to_user(user, cache[slot], cache[slot]->size) ? -EFAULT : 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations launch_ops = {
	.unlocked_ioctl = launch_ioctl,
};
static struct miscdevice launch_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "iorap_dev",
	.fops = &launch_ops,
	.mode = 0600,
};

static int collect_show(struct seq_file *m, void *unused)
{
	int i, count = 0;

	guard(mutex)(&control);
	for (i = 0; i < MAX_PROFILES; i++)
		count += !!cache[i];
	seq_printf(m, "collecting=%u profiles=%d\n", !!samples, count);
	return 0;
}

static int __init launch_init(void)
{
	struct proc_dir_entry *dir;
	int ret;

	static_assert(sizeof(struct launch) == 264);
	static_assert(sizeof(struct profile) == 280);
	static_assert(sizeof(struct record) == 296);
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	dir = proc_mkdir("iorap_node", NULL);
	if (!dir)
		return -ENOMEM;
	ret = -ENOMEM;
	if (proc_create_single("collect", 0444, dir, collect_show))
		ret = misc_register(&launch_dev);
	if (ret)
		proc_remove(dir);
	return ret;
}
late_initcall(launch_init);
