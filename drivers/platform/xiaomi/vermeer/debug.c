// SPDX-License-Identifier: GPL-2.0-only
/* Bounded, in-memory diagnostics for Vermeer boot mounts and suspend. */
#include <linux/capability.h>
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/ktime.h>
#include <linux/mutex.h>
#include <linux/soc/qcom/vermeer.h>
#include <linux/soc/qcom/vermeer_mount.h>
#include <linux/suspend.h>
#include <linux/sysfs.h>
#include <linux/vermeer_diag.h>

/* Only report fixed labels. Never retain a mount source or caller's string. */
static struct mount_result {
	const char *target;
	s64 last_ms;
	unsigned int attempts;
	unsigned int failures;
	int last_rc;
} mounts[] = {
	{ "/metadata" }, { "/system" }, { "/vendor" }, { "/vendor_dlkm" },
	{ "/odm" }, { "/system/odm" }, { "/mnt/vendor/mi_product" },
	{ "/mnt/vendor/mi_ext" }, { "/mnt/vendor/persist" },
	{ "/mnt/vendor/qmcs" }, { "/vendor/firmware_mnt" }, { "/data" },
};

static DEFINE_MUTEX(results_lock);
static bool capture = true;

void vermeer_debug_mount(const char *target, int rc)
{
	for (size_t i = 0; i < ARRAY_SIZE(mounts); i++) {
		struct mount_result *m = &mounts[i];

		if (strcmp(target, m->target))
			continue;
		guard(mutex)(&results_lock);
		if (!capture)
			return;
		m->last_ms = ktime_to_ms(ktime_get_boottime());
		m->attempts++;
		if (rc)
			m->failures++;
		m->last_rc = rc;
		return;
	}
}

static ssize_t mounts_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	int len = sysfs_emit(buf, "target attempts failures last_rc last_ms\n");

	guard(mutex)(&results_lock);
	for (size_t i = 0; i < ARRAY_SIZE(mounts); i++) {
		const struct mount_result *m = &mounts[i];

		if (m->attempts)
			len += sysfs_emit_at(buf, len, "%s %u %u %d %lld\n", m->target,
					     m->attempts, m->failures, m->last_rc, m->last_ms);
	}
	return len;
}

static ssize_t firmware_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "fw_ready=%d firmware_mnt_ready=%d\n",
			  READ_ONCE(vermeer_fw_ready), READ_ONCE(vermeer_firmware_mnt_ready));
}

static ssize_t capture_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	guard(mutex)(&results_lock);
	return sysfs_emit(buf, "%d\n", capture);
}

static ssize_t capture_store(struct kobject *kobj, struct kobj_attribute *attr,
			     const char *buf, size_t count)
{
	bool enable;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (kstrtobool(buf, &enable))
		return -EINVAL;
	guard(mutex)(&results_lock);
	capture = enable;
	return count;
}

static struct kobj_attribute mounts_attr = __ATTR_RO(mounts);
static struct kobj_attribute firmware_attr = __ATTR_RO(firmware);
static struct kobj_attribute capture_attr = __ATTR_RW(capture);
static struct attribute *vermeer_attrs[] = {
	&mounts_attr.attr,
	&firmware_attr.attr,
	&capture_attr.attr,
	NULL,
};

static const struct attribute_group vermeer_group = {
	.name = "vermeer_debug",
	.attrs = vermeer_attrs,
};

static int __init vermeer_debug_init(void)
{
	return sysfs_create_group(kernel_kobj, &vermeer_group);
}
late_initcall(vermeer_debug_init);

#if defined(CONFIG_SUSPEND) && defined(CONFIG_TRACEPOINTS)
#define CREATE_TRACE_POINTS
#include <trace/events/vermeer_uevent.h>

/* The strings belong to the broadcaster and expire on return. */
static void vermeer_suspend_uevent(void *unused, const char *subsys, const char *act,
				   const char *devpath, unsigned long ip)
{
	static atomic_t k70_uev_cnt = ATOMIC_INIT(0);

	if (pm_suspend_in_progress()) {
		if (atomic_inc_return(&k70_uev_cnt) <= 32)
			pr_info("K70UEV: subsys=%s act=%s dev=%s comm=%s(%d) caller=%pS\n",
				subsys, act, devpath,
				current->comm, task_pid_nr(current),
				(void *)ip);
	} else if (atomic_read(&k70_uev_cnt)) {
		atomic_set(&k70_uev_cnt, 0);
	}
}

static int __init vermeer_uevent_init(void)
{
	return register_trace_vermeer_uevent_tp(vermeer_suspend_uevent, NULL);
}
late_initcall(vermeer_uevent_init);
#endif
