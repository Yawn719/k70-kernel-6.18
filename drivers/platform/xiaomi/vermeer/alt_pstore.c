// SPDX-License-Identifier: GPL-2.0-only
/*
 * Vermeer panic log dump fallback for devices where pstore/ramoops does not
 * survive a reboot.
 *
 * Inspired by Ynkcc/kpm_alt_pstore: before panic() stops the secondary CPUs,
 * copy the kernel log ring buffer into a static buffer and persist it to one
 * of up to 10 rotating slots, /data/unencrypted/kmsg_panic_1.txt through
 * /data/unencrypted/kmsg_panic_10.txt (or the same names under /metadata
 * when /data is not available). The /data slots live under /data/unencrypted
 * because the device SELinux policy does not allow creating regular files in
 * the /data root (system_data_root_file). At mount time the mounting task
 * picks the next slot: an existing empty placeholder first, then the lowest
 * missing slot, then the slot with the oldest modification time, so at most
 * 10 panic logs are kept across reboots.
 * Blocking filesystem I/O needs working interrupts, so the dump only runs
 * when vpanic() was entered from plain task context and temporarily restores
 * the IRQs and preemption that panic disabled.
 */
#include <linux/atomic.h>
#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/fs_struct.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/kmsg_dump.h>
#include <linux/namei.h>
#include <linux/path.h>
#include <linux/pid.h>
#include <linux/preempt.h>
#include <linux/printk.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/stat.h>
#include <linux/string.h>
#include <linux/time64.h>
#include <linux/types.h>
#include <linux/vermeer_alt_pstore.h>

#define VERMEER_ALT_PSTORE_BUF_SIZE	(256 * 1024)
#define VERMEER_ALT_PSTORE_MAX_LOGS	10
#define VERMEER_ALT_PSTORE_FILE_FMT	"kmsg_panic_%d.txt"
#define VERMEER_ALT_PSTORE_PATH_LEN	64

struct vermeer_alt_pstore_target {
	const char *mount;
	const char *dir;
	char path[VERMEER_ALT_PSTORE_PATH_LEN];
	struct file *file;
	const struct cred *cred;
};

static struct vermeer_alt_pstore_target alt_pstore_targets[] = {
	{ .mount = "/data", .dir = "/data/unencrypted",
	  .path = "/data/unencrypted/kmsg_panic_1.txt" },
	{ .mount = "/metadata", .dir = "/metadata",
	  .path = "/metadata/kmsg_panic_1.txt" },
};

/* Keep the panic path free of large allocations. */
static char alt_pstore_buf[VERMEER_ALT_PSTORE_BUF_SIZE];
static atomic_t alt_pstore_dumping = ATOMIC_INIT(0);

static void alt_pstore_slot_path(const struct vermeer_alt_pstore_target *t,
				 int slot, char *buf, size_t size)
{
	snprintf(buf, size, "%s/" VERMEER_ALT_PSTORE_FILE_FMT, t->dir,
		 slot);
}

/*
 * Pick the slot to arm for this boot. Reuse an existing empty placeholder
 * first, then the lowest free slot, and once all 10 slots hold dumps recycle
 * the one with the oldest modification time.
 */
static int alt_pstore_pick_slot(const struct vermeer_alt_pstore_target *t)
{
	char slot_path[VERMEER_ALT_PSTORE_PATH_LEN];
	struct timespec64 oldest = { };
	struct kstat st;
	struct path path;
	bool have_empty = false, have_oldest = false;
	int empty_slot = 0, free_slot = 0, oldest_slot = 0;
	int slot, ret;

	for (slot = 1; slot <= VERMEER_ALT_PSTORE_MAX_LOGS; slot++) {
		alt_pstore_slot_path(t, slot, slot_path, sizeof(slot_path));
		ret = kern_path(slot_path, 0, &path);
		if (ret == -ENOENT) {
			if (!free_slot)
				free_slot = slot;
			continue;
		}
		if (ret)
			continue;
		ret = vfs_getattr(&path, &st, STATX_BASIC_STATS,
				  AT_STATX_SYNC_AS_STAT);
		path_put(&path);
		if (ret)
			continue;
		if (!st.size) {
			if (!have_empty) {
				have_empty = true;
				empty_slot = slot;
			}
			continue;
		}
		if (!have_oldest ||
		    timespec64_compare(&st.mtime, &oldest) < 0) {
			oldest = st.mtime;
			oldest_slot = slot;
			have_oldest = true;
		}
	}

	if (have_empty)
		return empty_slot;
	if (free_slot)
		return free_slot;
	if (have_oldest)
		return oldest_slot;
	return 1;
}

/*
 * Called after a writable F2FS /data or /metadata mount, regardless of which
 * task performed it (/metadata is mounted by PID 1, while /data is mounted by
 * vold on this platform). Opening the slot file here, with the credentials
 * that mounted the filesystem, keeps the panic path independent of path
 * lookup and of whichever task panics. Save the credentials even when the
 * open fails, so the panic path can retry through PID 1's root after the
 * target directory exists.
 */
void vermeer_alt_pstore_mount(const char *mount)
{
	struct vermeer_alt_pstore_target *t;
	struct file *file;
	const struct cred *cred;
	int slot, i;

	for (i = 0; i < ARRAY_SIZE(alt_pstore_targets); i++) {
		t = &alt_pstore_targets[i];
		if (strcmp(t->mount, mount))
			continue;
		if (smp_load_acquire(&t->file))
			return;

		if (!READ_ONCE(t->cred)) {
			cred = get_current_cred();
			WRITE_ONCE(t->cred, cred);
		}

		slot = alt_pstore_pick_slot(t);
		alt_pstore_slot_path(t, slot, t->path, sizeof(t->path));
		file = filp_open(t->path, O_WRONLY | O_CREAT | O_NOFOLLOW,
				 0644);
		if (IS_ERR(file)) {
			pr_warn("Vermeer alt_pstore: cannot arm %s: %pe\n",
				t->path, file);
			return;
		}
		/* Publish the credentials before the file handle. */
		smp_store_release(&t->file, file);
		pr_info("Vermeer alt_pstore: armed %s\n", t->path);
		return;
	}
}

static int alt_pstore_write_target(struct vermeer_alt_pstore_target *t,
				   const char *buf, size_t len)
{
	struct file *file = smp_load_acquire(&t->file);
	const struct cred *cred = READ_ONCE(t->cred);
	const struct cred *old;
	struct task_struct *init1 = NULL;
	struct path root = { };
	bool on_demand = false;
	loff_t pos = 0;
	ssize_t written;
	int ret;

	if (file && d_unlinked(file->f_path.dentry))
		file = NULL;

	if (!file) {
		/*
		 * Fallback: resolve through PID 1's root using the saved mount
		 * credentials (vold for /data, init for /metadata), or PID 1's
		 * credentials for an early mount that had none saved.
		 */
		rcu_read_lock();
		init1 = pid_task(find_vpid(1), PIDTYPE_PID);
		if (init1)
			get_task_struct(init1);
		rcu_read_unlock();
		if (!init1)
			return -ENOENT;

		if (cred)
			cred = get_cred(cred);
		else
			cred = get_task_cred(init1);
		task_lock(init1);
		if (init1->fs)
			get_fs_root(init1->fs, &root);
		task_unlock(init1);
		put_task_struct(init1);
		if (!root.dentry) {
			put_cred(cred);
			return -ENOENT;
		}
		on_demand = true;
	}

	if (!cred) {
		ret = -EINVAL;
		goto out_put;
	}

	old = override_creds(cred);
	if (on_demand)
		file = file_open_root(&root, t->path,
				      O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (IS_ERR(file)) {
		ret = PTR_ERR(file);
		goto out_revert;
	}

	written = kernel_write(file, buf, len, &pos);
	if (written != len) {
		ret = written < 0 ? written : -EIO;
		goto out_close;
	}
	/* Drop any tail left by a longer previous dump in this slot. */
	if (i_size_read(file_inode(file)) > (loff_t)len) {
		ret = vfs_truncate(&file->f_path, len);
		if (ret) {
			pr_warn("Vermeer alt_pstore: truncate %s failed: %d\n",
				t->path, ret);
			ret = 0;
		}
	}
	/* Keep mtime fresh so the oldest slot can be recycled next boot. */
	file_update_time(file);
	ret = vfs_fsync(file, 0);
out_close:
	if (on_demand)
		filp_close(file, NULL);
out_revert:
	revert_creds(old);
out_put:
	if (on_demand) {
		path_put(&root);
		put_cred(cred);
	}
	return ret;
}

void vermeer_alt_pstore_panic(void)
{
	struct kmsg_dump_iter iter = { };
	struct vermeer_alt_pstore_target *t = NULL;
	unsigned long flags;
	size_t len = 0;
	bool dropped_preempt;
	int i, ret = -ENOENT;

	if (atomic_cmpxchg(&alt_pstore_dumping, 0, 1))
		return;

	/*
	 * vpanic() disabled local IRQs and preemption on this CPU. If it was
	 * entered from plain task context, undo only panic's own
	 * preempt_disable() so blocking VFS I/O can sleep. Panics from
	 * hardirq/NMI or while holding spinlocks keep the original path.
	 */
	if (!in_task() || preempt_count() != PREEMPT_DISABLE_OFFSET)
		return;

	kmsg_dump_rewind(&iter);
	if (!kmsg_dump_get_buffer(&iter, true, alt_pstore_buf,
				  sizeof(alt_pstore_buf), &len) || !len) {
		pr_err("Vermeer alt_pstore: no kmsg data to dump\n");
		return;
	}
	pr_info("Vermeer alt_pstore: panic dump starting (%zu bytes)\n", len);

	local_irq_save(flags);
	dropped_preempt = preempt_count() == PREEMPT_DISABLE_OFFSET;
	if (dropped_preempt)
		preempt_enable_no_resched_notrace();
	local_irq_enable();

	for (i = 0; i < ARRAY_SIZE(alt_pstore_targets); i++) {
		t = &alt_pstore_targets[i];
		ret = alt_pstore_write_target(t, alt_pstore_buf, len);
		if (!ret)
			break;
	}

	local_irq_disable();
	if (dropped_preempt)
		preempt_disable_notrace();
	local_irq_restore(flags);

	if (!ret)
		pr_info("Vermeer alt_pstore: dumped %zu bytes to %s\n",
			len, t->path);
	else
		pr_err("Vermeer alt_pstore: dump failed: %d\n", ret);
}