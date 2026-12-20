// SPDX-License-Identifier: GPL-2.0-only
/* Vermeer OS4 UFS diagnostics. Only issue read queries, never vendor CDBs. */
#include <linux/of.h>
#include <linux/unaligned.h>
#include <ufs/ufshcd.h>
#include <ufs/ufs_quirks.h>
#include <trace/hooks/ufshcd.h>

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

static struct attribute *health_attrs[] = { &dev_attr_dump_health_desc.attr, NULL };
static const struct attribute_group health_group = { .name = "ufshcd0", .attrs = health_attrs };
static const struct attribute_group *health_groups[] = { &health_group, NULL };

static ssize_t frag_level_show(struct device *dev, struct device_attribute *attr, char *buf)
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
	if (value > 2)
		return -EPROTO;
	return sysfs_emit(buf, "%u\n", value + 1);
}
static DEVICE_ATTR_RO(frag_level);
static struct attribute *cld_attrs[] = { &dev_attr_frag_level.attr, NULL };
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

static void mi_memory_unregister(void *dev)
{
	device_unregister(dev);
}

static void memory_nodes(void *unused, struct ufs_hba *hba)
{
	struct device *dev = hba->dev;
	struct device *memory;
	int ret;

	memory = device_create_with_groups(&memory_class, dev, 0, hba, health_groups,
					   "mi_memory_device");
	if (IS_ERR(memory))
		return;
	ret = devm_add_action_or_reset(dev, mi_memory_unregister, memory);
	if (!ret)
		ret = devm_device_add_group(dev, &cld_group);
	if (!ret)
		ret = devm_device_add_group(dev, &fbo_group);
	if (ret)
		dev_warn(dev, "Xiaomi UFS diagnostics unavailable: %d\n", ret);
}

static int __init memory_init(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	ret = class_register(&memory_class);
	if (ret)
		return ret;
	ret = register_trace_android_vh_ufs_update_sysfs(memory_nodes, NULL);
	if (ret)
		class_unregister(&memory_class);
	return ret;
}
subsys_initcall(memory_init);
