/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2009-2017, The Linux Foundation. All rights reserved.
 * Copyright (c) 2017-2019, Linaro Ltd.
 */
#ifndef VERMEER_SOCINFO_H
#define VERMEER_SOCINFO_H

#include <linux/of.h>
#include <linux/soc/qcom/socinfo.h>
#include <linux/sys_soc.h>

static u32 qcom_soc_hw_plat;
static u32 qcom_soc_hw_plat_subtype;
static u32 qcom_soc_plat_ver;

static const char *const qcom_hw_platform_names[] = {
	[0]  = "Unknown",
	[1]  = "Surf",
	[2]  = "FFA",
	[3]  = "Fluid",
	[4]  = "SVLTE_FFA",
	[5]  = "SVLTE_SURF",
	[7]  = "MDM_MDM",
	[8]  = "MTP",
	[9]  = "Liquid",
	[10] = "Dragon",
	[11] = "QRD",
	[13] = "HRD",
	[14] = "DTV",
	[15] = "RCM",
	[16] = "STP",
	[17] = "SBC",
	[21] = "ATP",
	[23] = "IDP",
	[24] = "FUSION",
	[25] = "RUMI",
	[26] = "VIRTIO",
	[31] = "HDK",
	[32] = "IOT",
	[34] = "CRD",
};

static ssize_t hw_platform_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	const char *name = "Unknown";

	if (qcom_soc_hw_plat < ARRAY_SIZE(qcom_hw_platform_names) &&
	    qcom_hw_platform_names[qcom_soc_hw_plat])
		name = qcom_hw_platform_names[qcom_soc_hw_plat];

	return sysfs_emit(buf, "%s\n", name);
}
static DEVICE_ATTR_RO(hw_platform);

static ssize_t platform_subtype_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", qcom_soc_hw_plat_subtype ? "MTP" : "Unknown");
}
static DEVICE_ATTR_RO(platform_subtype);

static ssize_t platform_subtype_id_show(struct device *dev,
					struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", qcom_soc_hw_plat_subtype);
}
static DEVICE_ATTR_RO(platform_subtype_id);

static ssize_t platform_version_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", qcom_soc_plat_ver);
}
static DEVICE_ATTR_RO(platform_version);

static struct attribute *qcom_socinfo_custom_attrs[] = {
	&dev_attr_hw_platform.attr,
	&dev_attr_platform_subtype.attr,
	&dev_attr_platform_subtype_id.attr,
	&dev_attr_platform_version.attr,
	NULL,
};

static const struct attribute_group qcom_socinfo_custom_group = {
	.attrs = qcom_socinfo_custom_attrs,
};

static void vermeer_socinfo_init(struct soc_device_attribute *attr,
				  const struct socinfo *info, size_t item_size)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	if (offsetofend(struct socinfo, hw_plat) <= item_size)
		qcom_soc_hw_plat = le32_to_cpu(info->hw_plat);
	if (offsetofend(struct socinfo, plat_ver) <= item_size)
		qcom_soc_plat_ver = le32_to_cpu(info->plat_ver);
	if (offsetofend(struct socinfo, hw_plat_subtype) <= item_size)
		qcom_soc_hw_plat_subtype = le32_to_cpu(info->hw_plat_subtype);
	attr->custom_attr_group = &qcom_socinfo_custom_group;
}
#endif
