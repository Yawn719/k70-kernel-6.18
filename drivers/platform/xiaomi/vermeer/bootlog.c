// SPDX-License-Identifier: GPL-2.0-only
/* One-shot early boot diagnostics for resets which discard ramoops. */

#include <linux/arm-smccc.h>
#include <linux/atomic.h>
#include <linux/binfmts.h>
#include <linux/crc32.h>
#include <linux/cred.h>
#include <linux/ctype.h>
#include <linux/dcache.h>
#include <linux/err.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/kmsg_dump.h>
#include <linux/moduleparam.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/preempt.h>
#include <linux/printk.h>
#include <linux/pstore_ram.h>
#include <linux/reboot.h>
#include <linux/sched.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/soc/qcom/vermeer_mount.h>
#include <linux/string.h>
#include <linux/suspend.h>
#include <linux/types.h>
#include <linux/vermeer_alt_pstore.h>
#include <linux/vermeer_diag.h>
#include <linux/workqueue.h>
#include <trace/events/sched.h>

#define BOOTLOG_DIR "/metadata"
#define BOOTLOG_LEGACY_NAME "vermeer-boot.log"
#define BOOTLOG_NAME_PREFIX "vermeer-boot-"
#define BOOTLOG_NAME_SUFFIX ".log"
#define BOOTLOG_MAX_FILES 8
#define BOOTLOG_SCAN_MAX 64
#define BOOTLOG_PATH_LEN 64

struct bootlog_scan {
	struct dir_context ctx;
	unsigned long ids[BOOTLOG_SCAN_MAX];
	unsigned int count;
	unsigned long newest;
};

static struct file *bootlog;
#ifdef CONFIG_XIAOMI_VERMEER_BOOT_LOG
#if IS_BUILTIN(CONFIG_QCOM_SCM) && defined(CONFIG_TRACEPOINTS)
struct arm_smccc_args;
#include "../../../firmware/qcom/qcom_scm.h"
#include "../../../firmware/qcom/qcom_scm_trace.h"
#endif

static struct kmsg_dump_iter cursor;
static unsigned long deadline;
static loff_t pos;
static void bootlog_workfn(struct work_struct *work);
static DECLARE_DELAYED_WORK(bootlog_work, bootlog_workfn);

/* Keep the old probe summary bounded and independent of partition I/O. */
static char probe_notes[SZ_2K];
static size_t notes_len;
static DEFINE_SPINLOCK(notes_lock);
static bool notes_done;

void vermeer_ice_note(const char *fmt, ...)
{
	va_list args;

	if (READ_ONCE(notes_done))
		return;
	guard(spinlock_irqsave)(&notes_lock);
	if (notes_done)
		return;
	va_start(args, fmt);
	notes_len += vscnprintf(probe_notes + notes_len, sizeof(probe_notes) - notes_len,
			       fmt, args);
	va_end(args);
}
EXPORT_SYMBOL_GPL(vermeer_ice_note);

#if IS_BUILTIN(CONFIG_QCOM_SCM) && defined(CONFIG_TRACEPOINTS)
static bool scm_registered;

static void vermeer_scm_done(void *unused, int ret, u64 id, struct arm_smccc_res *res)
{
	unsigned int svc = (id >> 8) & 0xff;
	unsigned int cmd = id & 0xff;

	if (ret)
		return;
	if (svc == QCOM_SCM_SVC_ES && cmd == QCOM_SCM_ES_CONFIG_SET_ICE_KEY_V2)
		vermeer_ice_note("scm05(a0=%ld,a1=%ld); ", (long)res->a0, (long)res->a1);
	else if (svc == QCOM_SCM_SVC_PIL)
		vermeer_ice_note("pil(c=%u,a0=%ld,a1=%ld); ", cmd,
				 (long)res->a0, (long)res->a1);
}

static int __init vermeer_scm_trace_init(void)
{
	int ret = register_trace_scm_smc_done(vermeer_scm_done, NULL);

	scm_registered = !ret;
	return ret;
}
early_initcall(vermeer_scm_trace_init);
#endif

static void vermeer_init_exec(void *unused, struct task_struct *task, pid_t old_pid,
			      struct linux_binprm *bprm)
{
	if (is_global_init(task) && ktime_get_boottime_seconds() < 60)
		pr_info("VERMEER INIT: exec OK %s\n", bprm->filename);
}

static int __init vermeer_bootlog_init(void)
{
#if IS_BUILTIN(CONFIG_QCOM_SCM) && defined(CONFIG_TRACEPOINTS)
	if (scm_registered) {
		unregister_trace_scm_smc_done(vermeer_scm_done, NULL);
		tracepoint_synchronize_unregister();
	}
#endif
	scoped_guard(spinlock_irqsave, &notes_lock)
		WRITE_ONCE(notes_done, true);
	pr_info("Vermeer: early probes %.1500s\n", probe_notes);
	return register_trace_sched_process_exec(vermeer_init_exec, NULL);
}
late_initcall(vermeer_bootlog_init);
#endif

static bool bootlog_parse_name(const char *name, int len, unsigned long *id)
{
	const int prefix = sizeof(BOOTLOG_NAME_PREFIX) - 1;
	const int suffix = sizeof(BOOTLOG_NAME_SUFFIX) - 1;
	unsigned long value = 0;

	if (len == sizeof(BOOTLOG_LEGACY_NAME) - 1 &&
	    !memcmp(name, BOOTLOG_LEGACY_NAME, len)) {
		*id = 0;
		return true;
	}
	if (len <= prefix + suffix || memcmp(name, BOOTLOG_NAME_PREFIX, prefix) ||
	    memcmp(name + len - suffix, BOOTLOG_NAME_SUFFIX, suffix))
		return false;
	for (int i = prefix; i < len - suffix; i++) {
		if (name[i] < '0' || name[i] > '9' || value > (ULONG_MAX - 9) / 10)
			return false;
		value = value * 10 + (name[i] - '0');
	}
	*id = value;
	return true;
}

static bool bootlog_scan_actor(struct dir_context *ctx, const char *name, int len,
			       loff_t pos, u64 ino, unsigned int d_type)
{
	struct bootlog_scan *scan = container_of(ctx, struct bootlog_scan, ctx);
	unsigned long id;
	unsigned int i;

	if (!bootlog_parse_name(name, len, &id))
		return true;
	if (id > scan->newest)
		scan->newest = id;
	if (scan->count >= BOOTLOG_SCAN_MAX)
		return true;
	i = scan->count++;
	while (i > 0 && scan->ids[i - 1] > id) {
		scan->ids[i] = scan->ids[i - 1];
		i--;
	}
	scan->ids[i] = id;
	return true;
}

static void bootlog_path(char *buf, size_t size, unsigned long id)
{
	if (!id)
		snprintf(buf, size, "%s/%s", BOOTLOG_DIR, BOOTLOG_LEGACY_NAME);
	else
		snprintf(buf, size, "%s/%s%lu%s", BOOTLOG_DIR, BOOTLOG_NAME_PREFIX,
			 id, BOOTLOG_NAME_SUFFIX);
}

static unsigned long bootlog_cleanup(void)
{
	struct bootlog_scan scan = {
		.ctx = { .actor = bootlog_scan_actor },
	};
	struct file *dir = filp_open(BOOTLOG_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
	char path[BOOTLOG_PATH_LEN];

	if (!IS_ERR(dir)) {
		iterate_dir(dir, &scan.ctx);
		fput(dir);
	}
	while (scan.count >= BOOTLOG_MAX_FILES) {
		bootlog_path(path, sizeof(path), scan.ids[0]);
		vermeer_unlink(path);
		memmove(&scan.ids[0], &scan.ids[1],
			--scan.count * sizeof(scan.ids[0]));
	}
	return scan.newest;
}

#ifdef CONFIG_XIAOMI_VERMEER_BOOT_LOG
static bool boot_line(const char *line)
{
	static const char * const tags[] = {
		"VERMEER", "Vermeer:", "init:", "fs_mgr", "secilc", "vold:",
		"K70", "SELinux:", "libfstab", "Kernel panic", "Call trace:", "Oops:", "BUG:",
		"F2FS-fs", "device-mapper:", "EROFS", "reboot:",
		"qcom-scm", "WAITQ", "GET_WQ_CTX", "firmware:scm", "qcom_scm",
		"assign_mem", "msm_video", "msm-eva", "arm-smmu", "K70SMMU",
	};
	unsigned int hex = 0;

	/* Avoid persisting boot parameters and long key material. */
	if (strstr(line, "androidboot.") || strstr(line, "keyring"))
		return false;
	for (const char *p = line; *p; p++) {
		hex = isxdigit(*p) ? hex + 1 : 0;
		if (hex >= 40)
			return false;
	}
	for (size_t i = 0; i < ARRAY_SIZE(tags); i++)
		if (strstr(line, tags[i]))
			return true;
	return false;
}

/*
 * kmsg_dump_get_line() leaves iter->cur_seq unchanged when the sequence number
 * falls into a cleared or overwritten ring-buffer hole. Detect a cursor that is
 * behind the live ring tail and realign it once to the oldest live record.
 */
static bool bootlog_next_line(struct kmsg_dump_iter *iter, char *buf, size_t size,
			      size_t *len)
{
	struct kmsg_dump_iter probe;

	if (kmsg_dump_get_line(iter, false, buf, size, len))
		return true;

	kmsg_dump_rewind(&probe);
	if (iter->cur_seq >= probe.next_seq)
		return false;
	iter->cur_seq = probe.cur_seq;
	iter->next_seq = probe.next_seq;
	return kmsg_dump_get_line(iter, false, buf, size, len);
}

/*
 * Write directly through f_op->write_iter so rw_verify_area() does not apply
 * security_file_permission() with our pre-policy-load kernel f_cred. Once SELinux
 * policy is loaded at ~2.5s, f_cred's initial SID (u:r:kernel:s0) is denied write
 * on metadata files and kernel_write() fails with -EACCES forever.
 */
static int bootlog_write_direct(const char *buf, size_t len)
{
	struct kiocb kiocb;
	struct iov_iter iter;
	struct kvec kv = { .iov_base = (void *)buf, .iov_len = len };
	ssize_t written = 0;

	while (written < len) {
		kv.iov_base = (void *)(buf + written);
		kv.iov_len = len - written;
		init_sync_kiocb(&kiocb, bootlog);
		kiocb.ki_pos = i_size_read(file_inode(bootlog));
		iov_iter_kvec(&iter, ITER_SOURCE, &kv, 1, kv.iov_len);
		if (!bootlog->f_op->write_iter)
			return -EINVAL;
		ssize_t ret = bootlog->f_op->write_iter(&kiocb, &iter);

		if (ret < 0)
			return written ? (int)written : (int)ret;
		if (!ret)
			return -EIO;
		written += ret;
	}
	pos = i_size_read(file_inode(bootlog));
	return 0;
}

/* The panic writer uses a separate position on the same O_APPEND file. */
static void bootlog_workfn(struct work_struct *work)
{
	static char line[1024];
	loff_t start = pos;
	size_t len;
	const struct cred *old;
	int ret = 0;

	if (!bootlog)
		return;
	old = override_creds(bootlog->f_cred);
	for (int i = 0; i < 4096 && pos < SZ_2M; i++) {
		if (!bootlog_next_line(&cursor, line, sizeof(line) - 1, &len))
			break;
		line[len] = '\0';
		if (!boot_line(line))
			continue;
		ret = bootlog_write_direct(line, len);
		if (ret)
			break;
	}
	if (!ret && pos != start)
		ret = vfs_fsync(bootlog, 0);
	revert_creds(old);
	if (ret)
		pr_warn_ratelimited("Vermeer: bootlog io error=%d pos=%lld\n", ret, pos);
	if (pos >= SZ_2M || time_after_eq(jiffies, deadline) ||
	    system_state >= SYSTEM_RESTART) {
#ifndef CONFIG_XIAOMI_VERMEER_ALT_PSTORE
		fput(bootlog);
		bootlog = NULL;
#endif
		return;
	}
	schedule_delayed_work(&bootlog_work, msecs_to_jiffies(250));
}

static int bootlog_restart(struct notifier_block *nb, unsigned long action, void *data)
{
	flush_delayed_work(&bootlog_work);
	return NOTIFY_DONE;
}

static struct notifier_block bootlog_notifier = {
	.notifier_call = bootlog_restart,
};

#endif

#ifdef CONFIG_XIAOMI_VERMEER_ALT_PSTORE
static bool alt_pstore_recover(struct file *file);
#endif

void vermeer_start_bootlog(void)
{
	static bool started;
	unsigned long next;
	char path[BOOTLOG_PATH_LEN];
	struct file *file;

	if (started)
		return;
	next = bootlog_cleanup() + 1;
	bootlog_path(path, sizeof(path), next);
	file = filp_open(path, O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_NOFOLLOW, 0600);
	if (IS_ERR(file)) {
		pr_warn("Vermeer: cannot create boot log %s: %pe\n", path, file);
		return;
	}
#ifdef CONFIG_XIAOMI_VERMEER_ALT_PSTORE
	if (alt_pstore_recover(file))
		pr_info("Vermeer alt_pstore: recovered previous panic in %s\n", path);
#endif
	started = true;
	/* Keep the mount-time file reference for panic, even after boot capture. */
	smp_store_release(&bootlog, file);
	pr_info("Vermeer: metadata boot log opened: %s\n", path);
#ifdef CONFIG_XIAOMI_VERMEER_BOOT_LOG
	pos = i_size_read(file_inode(file));
	deadline = jiffies + 180 * HZ;
	kmsg_dump_rewind(&cursor);
	register_reboot_notifier(&bootlog_notifier);
	schedule_delayed_work(&bootlog_work, 0);
#endif
}

#ifdef CONFIG_XIAOMI_VERMEER_ALT_PSTORE
/*
 * Vermeer ramoops, PM progress and rotating panic logs.
 *
 * Inspired by Ynkcc/kpm_alt_pstore. Append panic output to the boot log.
 * Blocking filesystem I/O needs working interrupts, so direct file I/O only runs
 * when vpanic() was entered from plain task context and temporarily restores
 * the IRQs and preemption that panic disabled.
 */

/* Preserve the built-in parameter names and sysfs ABI. */
#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "alt_pstore."

#define VERMEER_ALT_PSTORE_BUF_SIZE	(256 * 1024)
/* Keep the panic path free of large allocations. */
static char alt_pstore_buf[VERMEER_ALT_PSTORE_BUF_SIZE];
static atomic_t alt_pstore_dumping = ATOMIC_INIT(0);

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(VERMEER_KIWI_MODE1)
#define VERMEER_PM_CHECK
#define PM_COOKIE 0x564d3201U
struct vermeer_pm_check {
	u32 cookie;
	u32 cookie_inv;
	u32 phase_inv;
	u32 confirmed;
};
#endif

/* Last 256 KiB, disjoint from ramoops. Publish magic after payload. */
#define VERMEER_PM_TAG 0x564d0100U
#define VERMEER_DUMP_MAGIC 0x564b0101U
struct vermeer_retained {
	u32 phase;
	u32 magic;
	u32 len;
	u32 crc;
	union {
		u8 data[SZ_256K - 4 * sizeof(u32)];
#ifdef VERMEER_PM_CHECK
		struct {
			u8 payload[SZ_256K - 4 * sizeof(u32) -
				   sizeof(struct vermeer_pm_check)];
			struct vermeer_pm_check check;
		};
#endif
	};
};

static_assert(sizeof(struct vermeer_retained) == SZ_256K);
static struct vermeer_retained __iomem *retained;
static atomic_t recovering = ATOMIC_INIT(0);

/* Remain readable after early boot messages rotate out of the printk ring. */
static unsigned int previous_pm_phase;
module_param(previous_pm_phase, uint, 0400);

#ifdef VERMEER_PM_CHECK
/* An older kernel may have filled the entire panic payload. */
static struct vermeer_pm_check old_tail;
static unsigned int previous_pm_raw;
static unsigned int previous_pm_confirmed;
static bool pm_readback_failed;
static char *previous_pm_state = "unmapped";
module_param(previous_pm_raw, uint, 0400);
module_param(previous_pm_confirmed, uint, 0400);
module_param(pm_readback_failed, bool, 0400);
module_param(previous_pm_state, charp, 0400);

static char *vermeer_pm_validate(u32 phase, const struct vermeer_pm_check *c)
{
	if (!phase && !c->cookie && !c->cookie_inv && !c->phase_inv &&
	    !c->confirmed)
		return "markers-zero";
	if (c->cookie != PM_COOKIE || c->cookie_inv != ~PM_COOKIE)
		return "legacy-or-bad-cookie";
	if (c->phase_inv != ~phase)
		return "phase-mismatch";
	if ((phase & ~0xffU) != VERMEER_PM_TAG ||
	    (phase & 0xff) < VERMEER_PM_BOOT || (phase & 0xff) > VERMEER_PM_POST)
		return "bad-phase";
	return c->confirmed == phase ? "valid" : "unconfirmed";
}
#endif

static void alt_pstore_backup(const char *buf, size_t len)
{
	struct vermeer_retained __iomem *r = READ_ONCE(retained);
#ifdef VERMEER_PM_CHECK
	const size_t capacity = sizeof(r->payload);
#else
	const size_t capacity = sizeof(r->data);
#endif

	if (!r)
		return;
	if (len > capacity) {
		buf += len - capacity;
		len = capacity;
	}
	writel(0, &r->magic);
	memcpy_toio(r->data, buf, len);
	writel(len, &r->len);
	writel(crc32_le(0, buf, len), &r->crc);
	writel(VERMEER_DUMP_MAGIC, &r->magic);
}

/* Called with the mount task's credentials before publishing the slot.
 * Never wait for this reader from panic context.
 */
static bool alt_pstore_recover(struct file *file)
{
	struct vermeer_retained __iomem *r = retained;
	loff_t pos = 0;
	char *buf;
	u32 len;
	bool saved = false;

	if (!r || readl(&r->magic) != VERMEER_DUMP_MAGIC ||
	    atomic_cmpxchg(&recovering, 0, 1))
		return false;

	len = readl(&r->len);
	if (!len || len > sizeof(r->data))
		goto out;
	buf = kvmalloc(len, GFP_KERNEL);
	if (!buf)
		goto out;
	memcpy_fromio(buf, r->data, len);
#ifdef VERMEER_PM_CHECK
	if (len > sizeof(r->payload))
		memcpy(buf + sizeof(r->payload), &old_tail,
		       len - sizeof(r->payload));
#endif
	if (crc32_le(0, buf, len) != readl(&r->crc) ||
	    atomic_read(&alt_pstore_dumping))
		goto free;
	if (kernel_write(file, buf, len, &pos) != len || vfs_fsync(file, 0))
		goto free;
	if (!atomic_read(&alt_pstore_dumping))
		writel(0, &r->magic);
	saved = true;
free:
	kvfree(buf);
out:
	atomic_set(&recovering, 0);
	return saved;
}

static int bootlog_append_panic(struct file *file, const char *buf, size_t len)
{
	loff_t off = 0;
	ssize_t written;

	if (d_unlinked(file->f_path.dentry))
		return -ENOENT;
	CLASS(override_creds, old)(file->f_cred);
	written = kernel_write(file, buf, len, &off);
	if (written != len)
		return written < 0 ? written : -EIO;
	return vfs_fsync(file, 0);
}

void vermeer_alt_pstore_panic(void)
{
	struct kmsg_dump_iter iter = { };
	struct file *file;
	unsigned long flags;
	size_t len = 0;
	bool dropped_preempt;
	int ret;

	if (atomic_cmpxchg(&alt_pstore_dumping, 0, 1))
		return;

	kmsg_dump_rewind(&iter);
	if (!kmsg_dump_get_buffer(&iter, true, alt_pstore_buf,
				  sizeof(alt_pstore_buf), &len) || !len) {
		pr_err("Vermeer alt_pstore: no kmsg data to dump\n");
		return;
	}
	alt_pstore_backup(alt_pstore_buf, len);

	/* UFS or its workers may be suspended. Let panic reach ramoops. */
	if (pm_suspend_in_progress())
		return;

	/*
	 * vpanic() disabled local IRQs and preemption on this CPU. If it was
	 * entered from plain task context, undo only panic's own
	 * preempt_disable() so blocking VFS I/O can sleep. Panics from
	 * hardirq/NMI or while holding spinlocks only use the RAM backup here.
	 */
	if (!in_task() || preempt_count() != PREEMPT_DISABLE_OFFSET)
		return;

	file = smp_load_acquire(&bootlog);
	if (!file)
		return;

	pr_info("Vermeer alt_pstore: panic dump starting (%zu bytes)\n", len);

	local_irq_save(flags);
	dropped_preempt = preempt_count() == PREEMPT_DISABLE_OFFSET;
	if (dropped_preempt)
		preempt_enable_no_resched_notrace();
	local_irq_enable();

	ret = bootlog_append_panic(file, alt_pstore_buf, len);

	local_irq_disable();
	if (dropped_preempt)
		preempt_disable_notrace();
	local_irq_restore(flags);

	if (!ret && retained)
		writel(0, &retained->magic);
	if (!ret)
		pr_info("Vermeer alt_pstore: appended %zu bytes to boot log\n", len);
	else
		pr_err("Vermeer alt_pstore: dump failed: %d\n", ret);
}
void vermeer_pm_mark(enum vermeer_pm_phase phase)
{
	struct vermeer_retained __iomem *r = READ_ONCE(retained);

	if (!r)
		return;
#ifdef VERMEER_PM_CHECK
	writel(~(VERMEER_PM_TAG | phase), &r->check.phase_inv);
#endif
	writel(VERMEER_PM_TAG | phase, &r->phase);
#ifdef VERMEER_PM_CHECK
	/* Complete WC writes before readback, including in noirq callbacks. */
	mb();
	if (readl(&r->phase) != (VERMEER_PM_TAG | phase) ||
	    readl(&r->check.phase_inv) != ~(VERMEER_PM_TAG | phase) ||
	    readl(&r->check.cookie) != PM_COOKIE ||
	    readl(&r->check.cookie_inv) != ~PM_COOKIE)
		WRITE_ONCE(pm_readback_failed, true);
	else {
		writel(VERMEER_PM_TAG | phase, &r->check.confirmed);
		mb();
		if (readl(&r->check.confirmed) != (VERMEER_PM_TAG | phase))
			WRITE_ONCE(pm_readback_failed, true);
	}
#endif
}
EXPORT_SYMBOL_GPL(vermeer_pm_mark);

static int vermeer_pm_notify(struct notifier_block *nb, unsigned long action,
			     void *unused)
{
	if (action == PM_SUSPEND_PREPARE)
		vermeer_pm_mark(VERMEER_PM_PREPARE);
	else if (action == PM_POST_SUSPEND)
		vermeer_pm_mark(VERMEER_PM_POST);
	return NOTIFY_DONE;
}

static struct notifier_block vermeer_pm_nb = {
	.notifier_call = vermeer_pm_notify,
};

static int __init vermeer_ramoops_init(void)
{
	struct ramoops_platform_data data = {
		.mem_size = SZ_4M - SZ_256K,
		.record_size = SZ_256K,
		.console_size = SZ_1M,
		.pmsg_size = SZ_1M,
		.max_reason = KMSG_DUMP_OOPS,
	};
	struct platform_device *pdev;
	struct reserved_mem *mem;
	struct device_node *np;
	u32 prev;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	np = of_find_node_by_path("/reserved-memory/vermeer-pstore");
	if (!np)
		return -ENODEV;
	mem = of_reserved_mem_lookup(np);
	of_node_put(np);
	if (!mem || !mem->base || mem->size != SZ_4M) {
		pr_err("Vermeer: no usable ramoops reservation\n");
		return -ENODEV;
	}

	data.mem_address = mem->base;
	retained = ioremap_wc(mem->base + data.mem_size, SZ_256K);
	if (retained) {
		prev = readl(&retained->phase);
		previous_pm_phase = (prev & ~0xffU) == VERMEER_PM_TAG ? prev & 0xff : 0;
		if (previous_pm_phase)
			pr_info("Vermeer: previous PM phase=%u\n", previous_pm_phase);
#ifdef VERMEER_PM_CHECK
		memcpy_fromio(&old_tail, &retained->check, sizeof(old_tail));
		previous_pm_raw = prev;
		previous_pm_state = vermeer_pm_validate(prev, &old_tail);
		if (old_tail.cookie == PM_COOKIE && old_tail.cookie_inv == ~PM_COOKIE &&
		    (old_tail.confirmed & ~0xffU) == VERMEER_PM_TAG &&
		    (old_tail.confirmed & 0xff) <= VERMEER_PM_POST)
			previous_pm_confirmed = old_tail.confirmed & 0xff;
		writel(0, &retained->check.confirmed);
		writel(PM_COOKIE, &retained->check.cookie);
		writel(~PM_COOKIE, &retained->check.cookie_inv);
#endif
		vermeer_pm_mark(VERMEER_PM_BOOT);
#ifdef VERMEER_PM_CHECK
		pr_info("Vermeer PM previous=%s boot_readback_failed=%d\n",
			previous_pm_state, pm_readback_failed);
#endif
		if (register_pm_notifier(&vermeer_pm_nb))
			pr_warn("Vermeer: PM notifier unavailable\n");
	} else {
		pr_warn("Vermeer: retained panic mapping unavailable\n");
	}

	pdev = platform_device_register_data(NULL, "ramoops", PLATFORM_DEVID_NONE,
					     &data, sizeof(data));
	return PTR_ERR_OR_ZERO(pdev);
}
/*
 * Bind after ramoops_init(), before arm64's arch_initcall reserves busy
 * children under dynamic no-map resources (persistent_ram_iomap needs
 * request_mem_region to succeed).
 */
postcore_initcall_sync(vermeer_ramoops_init);
#endif /* CONFIG_XIAOMI_VERMEER_ALT_PSTORE */
