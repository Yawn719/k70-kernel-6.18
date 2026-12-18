// SPDX-License-Identifier: GPL-2.0-only
/* One-shot early boot diagnostics for resets which discard ramoops. */
#include <linux/ctype.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/kmsg_dump.h>
#include <linux/magic.h>
#include <linux/reboot.h>
#include <linux/sizes.h>
#include <linux/soc/qcom/vermeer_mount.h>
#include <linux/workqueue.h>

static struct file *bootlog;
static struct kmsg_dump_iter cursor;
static unsigned long deadline;
static loff_t pos;
static void bootlog_workfn(struct work_struct *work);
static DECLARE_DELAYED_WORK(bootlog_work, bootlog_workfn);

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
	struct file *file;

	if (started)
		return;
	started = true;
	file = filp_open("/metadata/vermeer-boot-v3.log",
			 O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
	if (IS_ERR(file)) {
		pr_warn("Vermeer: cannot create boot log: %pe\n", file);
		return;
	}
	bootlog = file;
	deadline = jiffies + 60 * HZ;
	kmsg_dump_rewind(&cursor);
	register_reboot_notifier(&bootlog_notifier);
	pr_info("Vermeer: metadata mounted, boot log started\n");
	schedule_delayed_work(&bootlog_work, 0);
}
