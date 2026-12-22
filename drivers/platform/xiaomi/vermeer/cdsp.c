// SPDX-License-Identifier: GPL-2.0-only
/* The Kalama vendor init service requests CDSP at Android early-boot. */
#include <linux/device.h>
#include <linux/kobject.h>
#include <linux/of.h>
#include <linux/remoteproc.h>
#include <linux/soc/qcom/vermeer.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>

static struct rproc *cdsp;
static bool requested;
static bool started;

bool vermeer_cdsp_manual(struct device *dev)
{
	return of_machine_is_compatible("xiaomi,vermeer") &&
	       of_device_is_compatible(dev->of_node, "qcom,sm8550-cdsp-pas") &&
	       !vermeer_in_recovery();
}

/* Serialize duplicate init writes and the fallback on a single work item.
 * Firmware loading runs on a kernel worker, as with remoteproc auto-boot.
 */
static void vermeer_cdsp_start(struct work_struct *work)
{
	int ret;

	if (started)
		return;
	ret = rproc_boot(cdsp);
	if (!ret)
		started = true;
	dev_info(&cdsp->dev, "Vermeer CDSP boot via %s rc=%d\n",
		 READ_ONCE(requested) ? "init" : "fallback", ret);
}
static DECLARE_DELAYED_WORK(cdsp_work, vermeer_cdsp_start);

static ssize_t boot_store(struct kobject *kobj, struct kobj_attribute *attr,
			  const char *buf, size_t count)
{
	if (!sysfs_streq(buf, "1"))
		return -EINVAL;
	WRITE_ONCE(requested, true);
	mod_delayed_work(system_freezable_wq, &cdsp_work, 0);
	return count;
}
static struct kobj_attribute boot_attr = __ATTR_WO(boot);
static struct attribute *boot_attrs[] = { &boot_attr.attr, NULL };
static const struct attribute_group cdsp_group = {
	.name = "boot_cdsp",
	.attrs = boot_attrs,
};

int vermeer_cdsp_register(struct rproc *rproc)
{
	int ret;

	if (!vermeer_cdsp_manual(rproc->dev.parent))
		return 0;
	if (cmpxchg(&cdsp, NULL, rproc))
		return -EBUSY;
	WRITE_ONCE(requested, false);
	started = false;
	ret = sysfs_create_group(kernel_kobj, &cdsp_group);
	if (ret) {
		WRITE_ONCE(cdsp, NULL);
		return ret;
	}
	/* Other ROMs may not ship the OS4 init action. Never postpone a
	 * request already queued by boot_store() during registration.
	 */
	queue_delayed_work(system_freezable_wq, &cdsp_work, 90 * HZ);
	return 0;
}

void vermeer_cdsp_unregister(struct rproc *rproc)
{
	if (rproc != READ_ONCE(cdsp))
		return;
	sysfs_remove_group(kernel_kobj, &cdsp_group);
	cancel_delayed_work_sync(&cdsp_work);
	/* The caller's rproc_del() shuts down the processor. */
	WRITE_ONCE(cdsp, NULL);
}
