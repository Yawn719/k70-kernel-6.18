// SPDX-License-Identifier: GPL-2.0-only
/* One-shot early boot diagnostics for resets which discard ramoops. */
#include <linux/binfmts.h>
#include <linux/ctype.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/kmsg_dump.h>
#include <linux/magic.h>
#include <linux/reboot.h>
#include <linux/sizes.h>
#include <linux/soc/qcom/vermeer_mount.h>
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

static void vermeer_init_exec(void *unused, struct task_struct *task, pid_t old_pid,
			      struct linux_binprm *bprm)
{
	if (is_global_init(task) && ktime_get_boottime_seconds() < 60)
		pr_info("VERMEER INIT: exec OK %s\n", bprm->filename);
}

static int __init vermeer_bootlog_init(void)
{
	scoped_guard(spinlock_irqsave, &notes_lock)
		WRITE_ONCE(notes_done, true);
	pr_info("Vermeer: early probes %.1500s\n", probe_notes);
	return register_trace_sched_process_exec(vermeer_init_exec, NULL);
}
late_initcall(vermeer_bootlog_init);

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

static bool boot_line(const char *line)
{
	static const char * const tags[] = {
		"VERMEER", "Vermeer:", "init:", "fs_mgr", "secilc", "vold:",
		"K70", "SELinux:", "libfstab", "Kernel panic", "Call trace:", "Oops:", "BUG:",
		"F2FS-fs", "device-mapper:", "EROFS", "reboot:",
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

/* Only the worker accesses the file after the first mount. */
static void bootlog_workfn(struct work_struct *work)
{
	static char line[1024];
	loff_t start = pos;
	size_t len;
	int ret = 0;

	if (!bootlog)
		return;
	for (int i = 0; i < 4096 && pos < SZ_1M; i++) {
		if (!kmsg_dump_get_line(&cursor, false, line, sizeof(line) - 1, &len))
			break;
		line[len] = '\0';
		if (!boot_line(line))
			continue;
		len = min_t(size_t, len, SZ_1M - pos);
		if (kernel_write(bootlog, line, len, &pos) != len) {
			ret = -EIO;
			break;
		}
	}
	if (!ret && pos != start)
		ret = vfs_fsync(bootlog, 0);
	if (ret || pos >= SZ_1M || time_after_eq(jiffies, deadline) ||
	    system_state > SYSTEM_RUNNING) {
		fput(bootlog);
		bootlog = NULL;
		return;
	}
	schedule_delayed_work(&bootlog_work, msecs_to_jiffies(500));
}

static int bootlog_restart(struct notifier_block *nb, unsigned long action, void *data)
{
	flush_delayed_work(&bootlog_work);
	return NOTIFY_DONE;
}

static struct notifier_block bootlog_notifier = {
	.notifier_call = bootlog_restart,
};

void vermeer_start_bootlog(void)
{
	static bool started;
	unsigned long next;
	char path[BOOTLOG_PATH_LEN];
	struct file *file;

	if (started)
		return;
	started = true;
	next = bootlog_cleanup() + 1;
	bootlog_path(path, sizeof(path), next);
	file = filp_open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
	if (IS_ERR(file)) {
		pr_warn("Vermeer: cannot create boot log %s: %pe\n", path, file);
		return;
	}
	bootlog = file;
	pos = 0;
	deadline = jiffies + 60 * HZ;
	kmsg_dump_rewind(&cursor);
	register_reboot_notifier(&bootlog_notifier);
	pr_info("Vermeer: metadata mounted, boot log started: %s\n", path);
	schedule_delayed_work(&bootlog_work, 0);
}
