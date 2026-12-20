// SPDX-License-Identifier: GPL-2.0-only
/* Vermeer OS4 UFS diagnostics. Fixed queries and administrator-triggered CLD. */
#include <linux/of.h>
#include <linux/suspend.h>
#include <linux/reboot.h>
#include <linux/unaligned.h>
#include <ufs/ufshcd.h>
#include <ufs/ufs_quirks.h>
#include <linux/platform_device.h>
#include <scsi/scsi_cmnd.h>
#include <scsi/scsi_device.h>

#include "../../../ufs/core/ufshcd-priv.h"

static const struct class memory_class = { .name = "mi_memory" };

static int query_begin(struct ufs_hba *hba)
{
	int ret = -EBUSY;

	down(&hba->host_sem);
	if (ufshcd_is_user_access_allowed(hba))
		ret = ufshcd_rpm_resume_and_get(hba);
	if (ret)
		up(&hba->host_sem);
	return ret;
}

static void query_end(struct ufs_hba *hba)
{
	ufshcd_rpm_put_sync(hba);
	up(&hba->host_sem);
}

static ssize_t dump_health_desc_show(struct device *dev, struct device_attribute *attr,
				     char *buf)
{
	static const char * const fields[] = {
		"bLength", "bDescriptorType", "bPreEOLInfo",
		"bDeviceLifeTimeEstA", "bDeviceLifeTimeEstB",
	};
	struct ufs_hba *hba = dev_get_drvdata(dev);
	u8 data[ARRAY_SIZE(fields)] = {};
	int i, len = 0, ret = query_begin(hba);

	if (ret)
		return ret;
	ret = ufshcd_read_desc_param(hba, QUERY_DESC_IDN_HEALTH, 0, 0, data, sizeof(data));
	query_end(hba);
	if (ret)
		return ret > 0 ? -EIO : ret;
	if (data[0] < sizeof(data) || data[1] != QUERY_DESC_IDN_HEALTH)
		return -EPROTO;
	for (i = 0; i < ARRAY_SIZE(fields); i++)
		len += sysfs_emit_at(buf, len, "Device Descriptor[Byte offset 0x%x]: %s = 0x%x\n",
				     i, fields[i], data[i]);
	return len;
}
static DEVICE_ATTR_RO(dump_health_desc);

/* Stock UFS 4.0 SK hynix report. Fixed LUN, CDB and data-in length.
 * No externally supplied command, address or transfer direction.
 */
static DEFINE_MUTEX(hr_lock);

static int hynix_read_health(struct scsi_device *sdev, u8 *data)
{
	/* COMMAND_SIZE(0xd0) is 10. The transfer size lives at byte 11 of
	 * this vendor command, so scsi_execute_cmd() would truncate it.
	 */
	static const u8 cdb[12] = { 0xd0, 0x0f, 0x53, [11] = 0x6e };
	struct scsi_cmnd *cmd;
	struct request *rq;
	int ret;

	rq = scsi_alloc_request(sdev->request_queue, REQ_OP_DRV_IN, 0);
	if (IS_ERR(rq))
		return PTR_ERR(rq);
	ret = blk_rq_map_kern(rq, data, cdb[11], GFP_NOIO);
	if (ret)
		goto out;
	cmd = blk_mq_rq_to_pdu(rq);
	cmd->cmd_len = sizeof(cdb);
	memcpy(cmd->cmnd, cdb, sizeof(cdb));
	cmd->allowed = 0;
	rq->timeout = 30 * HZ;
	rq->rq_flags |= RQF_QUIET;
	ret = blk_status_to_errno(blk_execute_rq(rq, true));
	if (!ret && (cmd->result || scsi_get_resid(cmd)))
		ret = -EIO;
out:
	blk_mq_free_request(rq);
	return ret;
}

static ssize_t hr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct ufs_hba *hba = dev_get_drvdata(dev);
	struct scsi_device *sdev;
	u8 *data __free(kfree) = NULL;
	int ret;

	if (!mutex_trylock(&hr_lock))
		return -EBUSY;
	data = kzalloc(512, GFP_KERNEL);
	if (!data) {
		ret = -ENOMEM;
		goto unlock;
	}
	ret = query_begin(hba);
	if (ret)
		goto unlock;
	if (hba->dev_info.wmanufacturerid != UFS_VENDOR_SKHYNIX ||
	    hba->dev_info.wspecversion != 0x400) {
		ret = -EOPNOTSUPP;
		goto end;
	}
	ret = ufshcd_read_desc_param(hba, QUERY_DESC_IDN_HEALTH, 0, 0, data, 0x25);
	if (ret)
		goto end;
	sdev = scsi_device_lookup(hba->host, 0, 0, 0);
	if (!sdev) {
		ret = -ENODEV;
		goto end;
	}
	if (!scsi_device_online(sdev) || strncmp(sdev->vendor, "SKhynix", 7)) {
		ret = -ENODEV;
		goto put;
	}
	ret = scsi_autopm_get_device(sdev);
	if (ret)
		goto put;
	ret = hynix_read_health(sdev, data + 0x80);
	scsi_autopm_put_device(sdev);
put:
	scsi_device_put(sdev);
end:
	query_end(hba);
	if (!ret) {
		bin2hex(buf, data, 512);
		buf[1024] = '\n';
		ret = 1025;
	} else if (ret > 0) {
		ret = -EIO;
	}
unlock:
	mutex_unlock(&hr_lock);
	return ret;
}
static DEVICE_ATTR_ADMIN_RO(hr);

static struct attribute *health_attrs[] = { &dev_attr_dump_health_desc.attr, &dev_attr_hr.attr, NULL };
static const struct attribute_group health_group = { .name = "ufshcd0", .attrs = health_attrs };
static const struct attribute_group *health_groups[] = { &health_group, NULL };

/* OS4 sk_cld_operation_status groups both nonzero fragmentation levels.
 * This is a device status, independent of the host's trigger state.
 */
static int hynix_cld_value(u32 value, bool operation)
{
	if (value > 2)
		return -EPROTO;
	return operation ? 1 + !!value : 1 + value;
}

static ssize_t cld_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct ufs_hba *hba = dev_get_drvdata(dev);
	u32 value = 0;
	int ret = query_begin(hba);

	if (ret)
		return ret;
	if (hba->dev_info.wmanufacturerid == UFS_VENDOR_SKHYNIX)
		ret = ufshcd_query_attr(hba, UPIU_QUERY_OPCODE_READ_ATTR, 0x13, 0, 0, &value);
	else
		ret = -EOPNOTSUPP;
	query_end(hba);
	if (ret)
		return ret > 0 ? -EIO : ret;
	ret = hynix_cld_value(value, !strcmp(attr->attr.name, "cld_operation_status"));
	if (ret < 0)
		return ret;
	return sysfs_emit(buf, "%d\n", ret);
}
static DEVICE_ATTR(frag_level, 0444, cld_show, NULL);
static DEVICE_ATTR(cld_operation_status, 0444, cld_show, NULL);
/* OS4 SK hynix UFS 4.0 only. A trigger holds the WLUN runtime reference
 * and prevents clock gating until stop, suspend, reset or the 420 s limit.
 * Never retain host_sem across work items.
 */
static DEFINE_MUTEX(cld_lock);
static struct ufs_hba *cld_host;
static unsigned long cld_deadline;
static u64 cld_resets;
static bool cld_suspended;
static int cld_error;

static int cld_progress(u32 level, bool timeout, bool reset)
{
	if (reset)
		return -ECONNRESET;
	if (level > 2)
		return -EPROTO;
	if (!level)
		return 0;
	return timeout ? -ETIMEDOUT : -EINPROGRESS;
}

static int cld_set(struct ufs_hba *hba, u32 enable)
{
	int ret = ufshcd_query_attr(hba, UPIU_QUERY_OPCODE_WRITE_ATTR, 0x12, 0, 0, &enable);

	return ret > 0 ? -EIO : ret;
}

static void cld_poll(struct work_struct *work);
static DECLARE_DELAYED_WORK(cld_work, cld_poll);

static int cld_stop_locked(int status)
{
	struct ufs_hba *hba = cld_host;
	int ret;

	lockdep_assert_held(&cld_lock);
	if (!hba)
		return 0;
	cancel_delayed_work(&cld_work);
	down(&hba->host_sem);
	ret = ufshcd_is_user_access_allowed(hba) ? cld_set(hba, 0) : -ESHUTDOWN;
	ufshcd_ahit_enable(hba);
	ufshcd_release(hba);
	query_end(hba);
	cld_host = NULL;
	cld_error = ret ?: status;
	return ret;
}

static void cld_poll(struct work_struct *work)
{
	struct ufs_hba *hba;
	u32 level = 0;
	int ret;

	guard(mutex)(&cld_lock);
	hba = cld_host;
	if (!hba)
		return;
	down(&hba->host_sem);
	ret = ufshcd_is_user_access_allowed(hba) ?
		ufshcd_query_attr(hba, UPIU_QUERY_OPCODE_READ_ATTR, 0x13, 0, 0, &level) :
		-ESHUTDOWN;
	up(&hba->host_sem);
	if (ret) {
		cld_stop_locked(ret > 0 ? -EIO : ret);
		return;
	}
	ret = cld_progress(level, time_after_eq(jiffies, cld_deadline),
				   READ_ONCE(hba->ufs_stats.event[UFS_EVT_HOST_RESET].cnt) != cld_resets);
	if (ret == -EINPROGRESS)
		mod_delayed_work(system_freezable_wq, &cld_work, HZ);
	else
		cld_stop_locked(ret);
}

static int cld_start_locked(struct ufs_hba *hba)
{
	u32 level = 0, active = 0;
	int ret;

	if (cld_suspended || cld_host)
		return -EBUSY;
	if (hba->dev_info.wmanufacturerid != UFS_VENDOR_SKHYNIX ||
	    hba->dev_info.wspecversion != 0x400)
		return -EOPNOTSUPP;
	ret = query_begin(hba);
	if (ret)
		return ret;
	ret = ufshcd_query_attr(hba, UPIU_QUERY_OPCODE_READ_ATTR, 0x13, 0, 0, &level);
	if (ret || !level || level > 2) {
		if (!ret && level > 2)
			ret = -EPROTO;
		goto out;
	}
	ret = ufshcd_query_attr(hba, UPIU_QUERY_OPCODE_READ_ATTR, 0x12, 0, 0, &active);
	if (ret || active) {
		ret = ret ?: -EBUSY;
		goto out;
	}
	ufshcd_hold(hba);
	if (ufshcd_is_auto_hibern8_supported(hba)) {
		ufshcd_ahit_disable(hba);
		ufshcd_writel(hba, 0, REG_AUTO_HIBERNATE_IDLE_TIMER);
	}
	cld_resets = READ_ONCE(hba->ufs_stats.event[UFS_EVT_HOST_RESET].cnt);
	ret = cld_set(hba, 1);
	if (ret) {
		/* A timeout can occur after the device accepted the request. */
		cld_set(hba, 0);
		ufshcd_ahit_enable(hba);
		ufshcd_release(hba);
		goto out;
	}
	up(&hba->host_sem);
	cld_host = hba;
	cld_deadline = jiffies + 420 * HZ;
	mod_delayed_work(system_freezable_wq, &cld_work, HZ);
	return 0;
out:
	query_end(hba);
	return ret > 0 ? -EIO : ret;
}

static ssize_t trigger_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	guard(mutex)(&cld_lock);
	return sysfs_emit(buf, "%u\n", !!cld_host);
}

static ssize_t trigger_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t len)
{
	unsigned int value;
	int ret;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (memchr(buf, 0, len) || kstrtouint(buf, 10, &value) || value > 1)
		return -EINVAL;
	guard(mutex)(&cld_lock);
	ret = value ? cld_start_locked(dev_get_drvdata(dev)) : cld_stop_locked(0);
	if (!cld_host || !ret)
		cld_error = ret;
	return ret ? ret : (ssize_t)len;
}
static DEVICE_ATTR(trigger, 0600, trigger_show, trigger_store);

static ssize_t trigger_error_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	guard(mutex)(&cld_lock);
	return sysfs_emit(buf, "%d\n", cld_error);
}
static DEVICE_ATTR_RO(trigger_error);

static int cld_pm_event(struct notifier_block *nb, unsigned long event, void *data)
{
	guard(mutex)(&cld_lock);
	switch (event) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
	case PM_RESTORE_PREPARE:
		cld_suspended = true;
		cld_stop_locked(-ECANCELED);
		break;
	case PM_POST_SUSPEND:
	case PM_POST_HIBERNATION:
	case PM_POST_RESTORE:
		cld_suspended = false;
		break;
	}
	return NOTIFY_OK;
}

static int cld_shutdown(struct notifier_block *nb, unsigned long event, void *data)
{
	guard(mutex)(&cld_lock);
	cld_suspended = true;
	cld_stop_locked(-ESHUTDOWN);
	return NOTIFY_OK;
}

static struct notifier_block cld_reboot = { .notifier_call = cld_shutdown };
static struct notifier_block cld_pm = { .notifier_call = cld_pm_event };

static struct attribute *cld_attrs[] = {
	&dev_attr_frag_level.attr, &dev_attr_cld_operation_status.attr,
	&dev_attr_trigger.attr, &dev_attr_trigger_error.attr, NULL,
};
static const struct attribute_group cld_group = { .name = "ufscld", .attrs = cld_attrs };

static ssize_t fbo_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct ufs_hba *hba = dev_get_drvdata(dev);
	u8 desc[QUERY_DESC_MAX_SIZE] = {};
	__be32 features = 0;
	int len = sizeof(desc), ret = query_begin(hba);
	u32 value;

	if (ret)
		return ret;
	ret = ufshcd_read_desc_param(hba, QUERY_DESC_IDN_DEVICE, 0,
				     DEVICE_DESC_PARAM_EXT_UFS_FEATURE_SUP,
				     (u8 *)&features, sizeof(features));
	if (ret)
		goto out;
	value = hba->dev_info.wspecversion >= 0x311 && (be32_to_cpu(features) & BIT(17));
	if (!strcmp(attr->attr.name, "fbo_support"))
		goto out;
	if (!value) {
		ret = -EOPNOTSUPP;
		goto out;
	}
	if (!strcmp(attr->attr.name, "fbo_prog_state")) {
		ret = ufshcd_query_attr(hba, UPIU_QUERY_OPCODE_READ_ATTR, 0x33, 0, 0, &value);
		goto out;
	}
	ret = ufshcd_query_descriptor_retry(hba, UPIU_QUERY_OPCODE_READ_DESC, 0x0a,
					    0, 0, desc, &len);
	if (ret)
		goto out;
	if (len < 18 || desc[0] < 18) {
		ret = -EPROTO;
		goto out;
	}
	if (!strcmp(attr->attr.name, "fbo_version"))
		value = get_unaligned_be16(desc + 1);
	else if (!strcmp(attr->attr.name, "fbo_rec_lrs"))
		value = get_unaligned_be32(desc + 3);
	else if (!strcmp(attr->attr.name, "fbo_max_lrs"))
		value = get_unaligned_be32(desc + 7);
	else if (!strcmp(attr->attr.name, "fbo_min_lrs"))
		value = get_unaligned_be32(desc + 11);
	else if (!strcmp(attr->attr.name, "fbo_max_lrc"))
		value = desc[15];
	else
		value = get_unaligned_be16(desc + 16);
out:
	query_end(hba);
	if (ret)
		return ret > 0 ? -EIO : ret;
	return sysfs_emit(buf, "%u\n", value);
}

#define FBO_FIELD(name) static DEVICE_ATTR(name, 0444, fbo_show, NULL)
FBO_FIELD(fbo_support);
FBO_FIELD(fbo_version);
FBO_FIELD(fbo_rec_lrs);
FBO_FIELD(fbo_max_lrs);
FBO_FIELD(fbo_min_lrs);
FBO_FIELD(fbo_max_lrc);
FBO_FIELD(fbo_lra);
FBO_FIELD(fbo_prog_state);
static struct attribute *fbo_attrs[] = {
	&dev_attr_fbo_support.attr, &dev_attr_fbo_version.attr,
	&dev_attr_fbo_rec_lrs.attr, &dev_attr_fbo_max_lrs.attr,
	&dev_attr_fbo_min_lrs.attr, &dev_attr_fbo_max_lrc.attr,
	&dev_attr_fbo_lra.attr, &dev_attr_fbo_prog_state.attr, NULL,
};
static const struct attribute_group fbo_group = { .name = "ufsfbo", .attrs = fbo_attrs };

/* A blocking platform bus notifier runs after probe and before remove.
 * Sysfs creation may sleep. Drain readers before UFS tears down its host.
 */
static struct device *memory_dev;

static void remove_cld(struct device *dev)
{
	sysfs_remove_group(&dev->kobj, &cld_group);
	scoped_guard(mutex, &cld_lock)
		cld_stop_locked(-ENODEV);
	cancel_delayed_work_sync(&cld_work);
}

static int memory_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	struct device *dev = ptr;
	struct ufs_hba *hba;
	int ret;

	if (!of_device_is_compatible(dev->of_node, "qcom,sm8550-ufshc") ||
	    !dev->driver || strcmp(dev->driver->name, "ufshcd-qcom"))
		return NOTIFY_DONE;
	if (event == BUS_NOTIFY_UNBIND_DRIVER && memory_dev && memory_dev->parent == dev) {
		sysfs_remove_group(&dev->kobj, &fbo_group);
		remove_cld(dev);
		device_unregister(memory_dev);
		memory_dev = NULL;
		return NOTIFY_OK;
	}
	if (event != BUS_NOTIFY_BOUND_DRIVER || memory_dev)
		return NOTIFY_DONE;
	hba = dev_get_drvdata(dev);
	if (!hba)
		return NOTIFY_DONE;
	memory_dev = device_create_with_groups(&memory_class, dev, 0, hba, health_groups,
					       "mi_memory_device");
	if (IS_ERR(memory_dev)) {
		ret = PTR_ERR(memory_dev);
		memory_dev = NULL;
		goto warn;
	}
	ret = sysfs_create_group(&dev->kobj, &cld_group);
	if (ret)
		goto remove;
	ret = sysfs_create_group(&dev->kobj, &fbo_group);
	if (!ret)
		return NOTIFY_OK;
	remove_cld(dev);
remove:
	device_unregister(memory_dev);
	memory_dev = NULL;
warn:
	dev_warn(dev, "Xiaomi UFS diagnostics unavailable: %d\n", ret);
	return NOTIFY_DONE;
}

static struct notifier_block memory_nb = { .notifier_call = memory_event };

static int __init memory_init(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	ret = class_register(&memory_class);
	if (ret)
		return ret;
	ret = register_pm_notifier(&cld_pm);
	if (ret)
		goto remove_class;
	ret = register_reboot_notifier(&cld_reboot);
	if (ret)
		goto remove_pm;
	ret = bus_register_notifier(&platform_bus_type, &memory_nb);
	if (!ret)
		return 0;
	unregister_reboot_notifier(&cld_reboot);
remove_pm:
	unregister_pm_notifier(&cld_pm);
remove_class:
	class_unregister(&memory_class);
	return ret;
}
subsys_initcall(memory_init);
