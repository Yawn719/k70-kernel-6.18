// SPDX-License-Identifier: GPL-2.0-only
/* Vermeer iorapd v2 sequential and v3 timed profiles. The daemon performs readahead. */
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/of.h>
#include <linux/pagemap.h>
#include <linux/pagewalk.h>
#include <linux/ptrace.h>
#include <linux/sched/mm.h>
#include <linux/sched/signal.h>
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

#define IORAP_VERSION 0x30000
#define LB_CMD(n) _IOWR('L', n, struct launch)
#define MAX_FILES 64
#define MAX_PAGES 65536
#define MAX_PROFILES 16

/* OS4 LbReadaheadV3 uses a 280-byte request followed by a file table,
 * NUL-separated paths with an empty terminator, then 12-byte page ranges.
 */
struct timed_profile {
	u32 format;
	struct launch app;
	u32 reserved;
	u64 size;
	u32 files, path_bytes, mtime_bytes, ranges;
	u64 padding;
	u8 data[];
};

struct page_range {
	u16 index, reserved;
	u32 first, end;
};

#define MAX_RANGES 4096
static struct page_range *timeline;
static unsigned int nr_ranges;
static struct timed_profile *timed_cache[MAX_PROFILES];

static void remember_range(unsigned int index, u32 first, u32 end)
{
	struct page_range *range;

	if (nr_ranges) {
		range = &timeline[nr_ranges - 1];
		if (range->index == index && range->end == first) {
			range->end = end;
			return;
		}
	}
	if (nr_ranges < MAX_RANGES)
		timeline[nr_ranges++] = (struct page_range) {
			.index = index, .first = first, .end = end,
		};
}

static struct timed_profile *pack_timeline(struct profile *p, const int *map)
{
	struct timed_profile *out;
	struct record *rec = (void *)p->records;
	char *paths;
	u32 *mtime;
	unsigned int i;

	out = kvzalloc(sizeof(*out) + p->count * (sizeof(u32) + 256) + 4 +
		       nr_ranges * sizeof(*timeline), GFP_KERNEL);
	if (!out)
		return NULL;
	out->format = 1;
	out->app = p->app;
	out->files = p->count;
	out->mtime_bytes = p->count * sizeof(u32);
	mtime = (void *)out->data;
	paths = (char *)out->data + out->mtime_bytes;
	for (i = 0; i < p->count; i++) {
		size_t len = strlen(rec->path) + 1;

		mtime[i] = rec->mtime.tv_sec;
		memcpy(paths + out->path_bytes, rec->path, len);
		out->path_bytes += len;
		rec = (void *)rec + struct_size(rec, bitmap, rec->words);
	}
	out->path_bytes = ALIGN(out->path_bytes + 1, 4);
	out->size = sizeof(*out) + out->mtime_bytes + out->path_bytes;
	for (i = 0; i < nr_ranges; i++) {
		struct page_range range = timeline[i];
		int index = map[range.index];

		if (index < 0)
			continue;
		range.index = index;
		memcpy((void *)out + out->size, &range, sizeof(range));
		out->size += sizeof(range);
		out->ranges++;
	}
	return out;
}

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

/* Counters only. Do not expose paths, package names, UIDs or mappings. */
static struct {
	u64 versions, starts, saves, empty, expired, cancelled;
	u64 sizes, misses, fetched, fetched_v3, invalid;
	u64 hot_target_miss, hot_mm_unavailable, hot_lock_busy;
	u64 hot_filtered, hot_walks, hot_errors;
} stats;

static void record_pages(struct file *file, pgoff_t first, unsigned long count)
{
	unsigned int i;

	if (first >= MAX_PAGES ||
	    !count || !S_ISREG(file_inode(file)->i_mode))
		return;
	spin_lock(&sample_lock);
	for (i = 0; i < used; i++)
		if (file_inode(samples[i].file) == file_inode(file))
			break;
	if (i < MAX_FILES) {
		unsigned long end = first + min(count, MAX_PAGES - first);

		if (i == used)
			samples[used++].file = get_file(file);

		while (first < end) {
			unsigned long next;

			first = find_next_zero_bit(samples[i].bits, end, first);
			if (first == end)
				break;
			next = find_next_bit(samples[i].bits, end, first);
			remember_range(i, first, next);
			bitmap_set(samples[i].bits, first, next - first);
			first = next;
		}
	}
	spin_unlock(&sample_lock);
}

static void on_read(void *unused, struct file *file, loff_t pos, size_t len)
{
	if (__kuid_val(current_uid()) == target.uid && pos >= 0 && len)
		record_pages(file, pos >> PAGE_SHIFT,
			   DIV_ROUND_UP(offset_in_page(pos) + min_t(size_t, len, SZ_1M), PAGE_SIZE));
}

static void on_fault(void *unused, struct file *file, pgoff_t index)
{
	if (__kuid_val(current_uid()) == target.uid)
		record_pages(file, index, 1);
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

static bool profile_file(const char *path, loff_t size)
{
	return !IS_ERR(path) && size > 0 && size <= MAX_PAGES * PAGE_SIZE &&
	       (str_has_prefix(path, "/data/app/") || str_has_prefix(path, "/system/") ||
		str_has_prefix(path, "/apex/") || str_has_prefix(path, "/product/"));
}

static int save_profile(void)
{
	struct profile *p;
	struct timed_profile *timed;
	int map[MAX_FILES];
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

		map[i] = -1;
		if (!profile_file(path, size))
			continue;
		r->mtime = inode_get_mtime(inode);
		r->ino = inode->i_ino;
		r->pages = DIV_ROUND_UP(size, PAGE_SIZE);
		strscpy(r->path, path);
		r->words = BITS_TO_LONGS(r->pages);
		bitmap_copy_clear_tail(r->bitmap, samples[i].bits, r->pages);
		p->size += struct_size(r, bitmap, r->words);
		map[i] = p->count++;
	}
	if (!p->count) {
		kvfree(p);
		return -ENODATA;
	}
	timed = pack_timeline(p, map);
	if (!timed) {
		kvfree(p);
		return -ENOMEM;
	}
	slot = slot_for(&target);
	if (slot < 0)
		slot = next_slot++ % MAX_PROFILES;
	kvfree(cache[slot]);
	cache[slot] = p;
	kvfree(timed_cache[slot]);
	timed_cache[slot] = timed;
	return 0;
}

static void release_samples(void)
{
	while (used)
		fput(samples[--used].file);
	kvfree(timeline);
	timeline = NULL;
	nr_ranges = 0;
	kvfree(samples);
	samples = NULL;
}

/* Add recently referenced file pages when a warm launch incurred no fault.
 * Do not clear access bits, split huge mappings or fault pages into memory.
 */
static int hot_pmd(pmd_t *pmd, unsigned long addr, unsigned long end, struct mm_walk *walk)
{
	struct vm_area_struct *vma = walk->vma;
	spinlock_t *ptl;
	pte_t *base, *pte;

	walk->action = ACTION_CONTINUE;
	if (pmd_leaf(pmdp_get(pmd)))
		return 0;
	base = pte_offset_map_lock(walk->mm, pmd, addr, &ptl);
	if (!base)
		return 0;
	for (pte = base; addr < end; addr += PAGE_SIZE, pte++) {
		pte_t entry = ptep_get(pte);

		if (pte_present(entry) && pte_young(entry) && !pte_special(entry))
			record_pages(vma->vm_file, linear_page_index(vma, addr), 1);
	}
	pte_unmap_unlock(base, ptl);
	return 0;
}

static void sample_hot_pages(void)
{
	static const struct mm_walk_ops ops = {
		.pmd_entry = hot_pmd,
		.walk_lock = PGWALK_RDLOCK,
	};
	struct task_struct *task;
	struct mm_struct *mm;
	struct vm_area_struct *vma;
	unsigned long budget = SZ_32M;
	unsigned int scanned = 0;

	task = target.pid > 0 ? find_get_task_by_vpid(target.pid) : NULL;
	if (!task || __kuid_val(task_uid(task)) != target.uid) {
		stats.hot_target_miss++;
		if (task)
			put_task_struct(task);
		return;
	}
	mm = mm_access(task, PTRACE_MODE_READ_FSCREDS);
	put_task_struct(task);
	if (IS_ERR_OR_NULL(mm)) {
		stats.hot_mm_unavailable++;
		return;
	}
	if (mmap_read_trylock(mm)) {
		VMA_ITERATOR(vmi, mm, 0);

		for_each_vma(vmi, vma) {
			char buf[sizeof_field(struct record, path)];
			struct file *file = vma->vm_file;
			unsigned long len;

			if (!budget || ++scanned > 1024 || nr_ranges == MAX_RANGES)
				break;
			if (!file || (vma->vm_flags & (VM_SPECIAL | VM_HUGETLB | VM_WRITE)) ||
			    !S_ISREG(file_inode(file)->i_mode))
				continue;
			/* Leave the walk budget for mappings we can actually save.
			 * Recheck at save time since files can move or change size.
			 */
			if (!profile_file(d_path(&file->f_path, buf, sizeof(buf)),
					  i_size_read(file_inode(file)))) {
				stats.hot_filtered++;
				continue;
			}
			len = min(budget, vma->vm_end - vma->vm_start);
			if (walk_page_range_vma(vma, vma->vm_start, vma->vm_start + len,
						&ops, NULL))
				stats.hot_errors++;
			else
				stats.hot_walks++;
			budget -= len;
			cond_resched();
		}
		mmap_read_unlock(mm);
	} else {
		stats.hot_lock_busy++;
	}
	mmput(mm);
}

static int stop_sampling(bool save)
{
	int ret = 0;

	unregister_trace_android_vh_filemap_read(on_read, NULL);
	unregister_trace_android_vh_filemap_fault_start(on_fault, NULL);
	tracepoint_synchronize_unregister();
	if (save) {
		sample_hot_pages();
		ret = save_profile();
		if (!ret)
			stats.saves++;
		else if (ret == -ENODATA)
			stats.empty++;
	}
	release_samples();
	return ret;
}

static void expire_launch(struct work_struct *work)
{
	guard(mutex)(&control);
	if (samples && time_after_eq(jiffies, expires)) {
		stats.expired++;
		stop_sampling(false);
	}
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
	timeline = kvcalloc(MAX_RANGES, sizeof(*timeline), GFP_KERNEL);
	if (!timeline) {
		release_samples();
		return -ENOMEM;
	}
	target = *app;
	ret = register_trace_android_vh_filemap_read(on_read, NULL);
	if (!ret) {
		ret = register_trace_android_vh_filemap_fault_start(on_fault, NULL);
		if (!ret) {
			stats.starts++;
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
	struct timed_profile __user *v3 = (void __user *)arg;
	bool timed = false;
	struct launch app;
	u64 capacity, size;
	int slot;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID) && __kuid_val(current_euid()) != 1000)
		return -EPERM;
	if (cmd == _IOR('L', 20, u32)) {
		guard(mutex)(&control);
		stats.versions++;
		if (put_user(IORAP_VERSION, (u32 __user *)arg))
			return -EFAULT;
		return 0;
	}
	/* The daemon can reopen the device after GET_VERSION. Its size
	 * request is zero-filled, but the subsequent malloc buffer is not.
	 */
	if (cmd == LB_CMD(7)) {
		u32 first;

		if (get_user(first, &user->app.uid))
			return -EFAULT;
		timed = first < 10000;
		WRITE_ONCE(file->private_data, timed ? (void *)&timed_cache : NULL);
	} else if (cmd == LB_CMD(8)) {
		timed = READ_ONCE(file->private_data) == &timed_cache;
	}
	if (copy_from_user(&app, timed ? &v3->app : &user->app, sizeof(app)))
		return -EFAULT;
	guard(mutex)(&control);
	if (!app.package[0] || !memchr(app.package, 0, sizeof(app.package)) || app.uid < 10000) {
		stats.invalid++;
		return -EINVAL;
	}
	slot = slot_for(&app);
	size = slot < 0 ? 0 : timed ? timed_cache[slot]->size : cache[slot]->size;
	switch (cmd) {
	case LB_CMD(1):
		return start_sampling(&app);
	case LB_CMD(3):
		if (samples && target.uid == app.uid && !strcmp(target.package, app.package))
			stop_sampling(false);
		if (slot >= 0) {
			kvfree(cache[slot]);
			cache[slot] = NULL;
			kvfree(timed_cache[slot]);
			timed_cache[slot] = NULL;
		}
		return 0;
	case LB_CMD(5):
	case LB_CMD(6):
		if (!samples || target.uid != app.uid || strcmp(target.package, app.package))
			return -ENOENT;
		if (cmd == LB_CMD(6))
			stats.cancelled++;
		return stop_sampling(cmd == LB_CMD(5));
	case LB_CMD(7):
		stats.sizes++;
		if (slot < 0)
			stats.misses++;
		return put_user(size, &user->size);
	case LB_CMD(8):
		if (slot < 0)
			return -ENOENT;
		if (get_user(capacity, &user->size))
			return -EFAULT;
		if (capacity < size)
			return -ENOSPC;
		if (timed ? copy_to_user(v3, timed_cache[slot], size) :
			    copy_to_user(user, cache[slot], size))
			return -EFAULT;
		stats.fetched++;
		if (timed)
			stats.fetched_v3++;
		return 0;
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

/* OS4 reads just the first line and only tries GET_VERSION if open fails. */
static int collect_show(struct seq_file *m, void *unused)
{
	int i, count = 0;

	guard(mutex)(&control);
	for (i = 0; i < MAX_PROFILES; i++)
		count += !!cache[i];
	seq_printf(m, "iorap version: %u.%u.%u\n", IORAP_VERSION >> 16,
		   (IORAP_VERSION >> 8) & 0xff, IORAP_VERSION & 0xff);
	seq_printf(m, "collecting=%u profiles=%d\n", !!samples, count);
	return 0;
}

static int stats_show(struct seq_file *m, void *unused)
{
	guard(mutex)(&control);
	seq_printf(m, "versions=%llu starts=%llu saves=%llu empty=%llu expired=%llu cancelled=%llu\n",
		   stats.versions, stats.starts, stats.saves, stats.empty, stats.expired, stats.cancelled);
	seq_printf(m, "sizes=%llu misses=%llu fetched=%llu fetched_v3=%llu invalid=%llu\n",
		   stats.sizes, stats.misses, stats.fetched, stats.fetched_v3, stats.invalid);
	seq_printf(m, "hot_target_miss=%llu hot_mm_unavailable=%llu hot_lock_busy=%llu\n",
		   stats.hot_target_miss, stats.hot_mm_unavailable, stats.hot_lock_busy);
	seq_printf(m, "hot_filtered=%llu hot_walks=%llu hot_errors=%llu\n",
		   stats.hot_filtered, stats.hot_walks, stats.hot_errors);
	return 0;
}

static int __init launch_init(void)
{
	struct proc_dir_entry *dir;
	int ret;

	static_assert(sizeof(struct launch) == 264);
	static_assert(sizeof(struct profile) == 280);
	static_assert(sizeof(struct record) == 296);
	static_assert(offsetof(struct timed_profile, size) == 272);
	static_assert(offsetof(struct timed_profile, files) == 280);
	static_assert(sizeof(struct timed_profile) == 304);
	static_assert(sizeof(struct page_range) == 12);
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	dir = proc_mkdir("iorap_node", NULL);
	if (!dir)
		return -ENOMEM;
	ret = -ENOMEM;
	if (proc_create_single("collect", 0444, dir, collect_show) &&
	    proc_create_single("stats", 0400, dir, stats_show))
		ret = misc_register(&launch_dev);
	if (ret)
		proc_remove(dir);
	return ret;
}
late_initcall(launch_init);
