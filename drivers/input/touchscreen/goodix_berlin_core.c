// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Goodix "Berlin" Touchscreen IC driver
 * Copyright (C) 2020 - 2021 Goodix, Inc.
 * Copyright (C) 2023 Linaro Ltd.
 *
 * Based on goodix_ts_berlin driver.
 *
 * This driver is distinct from goodix.c since hardware interface
 * is different enough to require a new driver.
 * None of the register address or data structure are close enough
 * to the previous generations.
 *
 * Currently the driver only handles Multitouch events with already
 * programmed firmware and "config" for "Revision A/D" Berlin IC.
 *
 * Support is missing for:
 * - ESD Management
 * - Firmware update/flashing
 * - "Config" update/flashing
 * - Stylus Events
 * - Gesture Events
 * - Support for revision B
 */

#include <linux/atomic.h>
#include <linux/bitfield.h>
#include <linux/device.h>
#include <linux/export.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/property.h>
#include <linux/wait.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>

#include "goodix_berlin.h"
#include <linux/of.h>
#include <linux/vermeer_diag.h>
#include <linux/vermeer_thermal.h>

#define GOODIX_BERLIN_MAX_TOUCH			10

#define GOODIX_BERLIN_NORMAL_RESET_DELAY_MS	100

#define GOODIX_BERLIN_TOUCH_EVENT		BIT(7)
#define GOODIX_BERLIN_REQUEST_EVENT		BIT(6)
#define GOODIX_BERLIN_GESTURE_EVENT		BIT(5)
#define GOODIX_BERLIN_TOUCH_COUNT_MASK		GENMASK(3, 0)

#define GOODIX_BERLIN_REQUEST_CODE_RESET	3

#define GOODIX_GESTURE_CMD			0xa6
#define GOODIX_GESTURE_SINGLE_TAP_BIT		BIT(0)
#define GOODIX_GESTURE_DOUBLE_TAP_BIT		BIT(1)
#define GOODIX_GESTURE_FOD_BIT			BIT(2)
#define GOODIX_GESTURE_TYPE_SINGLE_TAP		0x4c
#define GOODIX_GESTURE_TYPE_DOUBLE_TAP		0xcc
#define GOODIX_GESTURE_TYPE_FOD_DOWN		0x46
#define GOODIX_GESTURE_TYPE_FOD_UP		0x55

#define XT_MODE_FOD_ENABLE			10
#define XT_MODE_AOD_ENABLE			11
#define XT_MODE_DOUBLETAP			14
#define XT_MODE_FOD_ICON			16
#define XT_MODE_NONUI				17

#define GOODIX_BERLIN_POINT_TYPE_MASK		GENMASK(3, 0)
#define GOODIX_BERLIN_POINT_TYPE_STYLUS_HOVER	1
#define GOODIX_BERLIN_POINT_TYPE_STYLUS		3

#define GOODIX_BERLIN_TOUCH_ID_MASK		GENMASK(7, 4)

#define GOODIX_BERLIN_DEV_CONFIRM_VAL		0xAA
#define GOODIX_BERLIN_BOOTOPTION_ADDR		0x10000

#define GOODIX_BERLIN_IC_INFO_MAX_LEN		SZ_1K

#define GOODIX_BERLIN_CHECKSUM_SIZE		sizeof(u16)

struct goodix_berlin_fw_version {
	u8 rom_pid[6];
	u8 rom_vid[3];
	u8 rom_vid_reserved;
	u8 patch_pid[8];
	u8 patch_vid[4];
	u8 patch_vid_reserved;
	u8 sensor_id;
	u8 reserved[2];
	__le16 checksum;
};

struct goodix_berlin_ic_info_version {
	u8 info_customer_id;
	u8 info_version_id;
	u8 ic_die_id;
	u8 ic_version_id;
	__le32 config_id;
	u8 config_version;
	u8 frame_data_customer_id;
	u8 frame_data_version_id;
	u8 touch_data_customer_id;
	u8 touch_data_version_id;
	u8 reserved[3];
} __packed;

struct goodix_berlin_ic_info_feature {
	__le16 freqhop_feature;
	__le16 calibration_feature;
	__le16 gesture_feature;
	__le16 side_touch_feature;
	__le16 stylus_feature;
} __packed;

struct goodix_berlin_ic_info_misc {
	__le32 cmd_addr;
	__le16 cmd_max_len;
	__le32 cmd_reply_addr;
	__le16 cmd_reply_len;
	__le32 fw_state_addr;
	__le16 fw_state_len;
	__le32 fw_buffer_addr;
	__le16 fw_buffer_max_len;
	__le32 frame_data_addr;
	__le16 frame_data_head_len;
	__le16 fw_attr_len;
	__le16 fw_log_len;
	u8 pack_max_num;
	u8 pack_compress_version;
	__le16 stylus_struct_len;
	__le16 mutual_struct_len;
	__le16 self_struct_len;
	__le16 noise_struct_len;
	__le32 touch_data_addr;
	__le16 touch_data_head_len;
	__le16 point_struct_len;
	__le16 reserved1;
	__le16 reserved2;
	__le32 mutual_rawdata_addr;
	__le32 mutual_diffdata_addr;
	__le32 mutual_refdata_addr;
	__le32 self_rawdata_addr;
	__le32 self_diffdata_addr;
	__le32 self_refdata_addr;
	__le32 iq_rawdata_addr;
	__le32 iq_refdata_addr;
	__le32 im_rawdata_addr;
	__le16 im_readata_len;
	__le32 noise_rawdata_addr;
	__le16 noise_rawdata_len;
	__le32 stylus_rawdata_addr;
	__le16 stylus_rawdata_len;
	__le32 noise_data_addr;
	__le32 esd_addr;
} __packed;

struct goodix_berlin_touch {
	u8 status;
	u8 reserved;
	__le16 x;
	__le16 y;
	__le16 w;
};
#define GOODIX_BERLIN_TOUCH_SIZE	sizeof(struct goodix_berlin_touch)

struct goodix_berlin_header {
	u8 status;
	u8 reserved1;
	u8 request_type;
	u8 reserved2;
	u8 gesture_type;
	u8 reserved3;
	__le16 checksum;
};
#define GOODIX_BERLIN_HEADER_SIZE	sizeof(struct goodix_berlin_header)

struct goodix_berlin_event {
	struct goodix_berlin_header hdr;
	/* The data below is u16/__le16 aligned */
	u8 data[GOODIX_BERLIN_TOUCH_SIZE * GOODIX_BERLIN_MAX_TOUCH +
		GOODIX_BERLIN_CHECKSUM_SIZE];
};

#define XT_MAX_MODES		64
#define XT_COMMON_DATA_BUF_LEN	128

struct xt_common_data {
	s8 touch_id;
	u8 cmd;
	u16 mode;
	u16 data_len;
	u16 pad;
	s32 data_buf[XT_COMMON_DATA_BUF_LEN];
};

struct goodix_doze_tap {
	bool down, paired;
	u8 id, eligible;
	u16 x, y;
	unsigned long deadline;
};

struct goodix_berlin_core {
	struct device *dev;
	struct regmap *regmap;
	struct regulator *avdd;
	struct regulator *vddio;
	struct gpio_desc *reset_gpio;
	struct touchscreen_properties props;
	struct goodix_berlin_fw_version fw_version;
	struct input_dev *input_dev;
	int irq;

	/* Runtime parameters extracted from IC_INFO buffer  */
	u32 cmd_addr;
	u32 frame_data_addr;
	u32 touch_data_addr;
	u32 irq_log_cnt;
	u32 pt_log_cnt;

	/* Xiaomi touch FOD & /dev/xiaomi-touch compat */
	struct class *touch_class;
	struct device *touch_dev;
	struct miscdevice xt_misc;
	bool xt_misc_reg;
	struct mutex xt_lock;
	wait_queue_head_t xt_wq;
	atomic_t fod_press_status;
	atomic_t touch_finger_status;
	atomic_t palm_data;
	bool palm_enabled;
	bool high_rate;
	u32 expert[12];
	bool expert_valid;
	bool suspended;
	u8 gesture_mask;
	bool doze_taps, wake_pending;
	struct goodix_doze_tap tap;
	u32 fod_show_log_cnt;
	u32 xt_ioctl_log_cnt;
	s32 xt_mode_cur[XT_MAX_MODES];
	s32 xt_mode_def[XT_MAX_MODES];
	u8 lockdown_info[8];
	bool lockdown_valid;

	const struct goodix_berlin_ic_data *ic_data;

	struct goodix_berlin_event event;
};

static struct goodix_berlin_core *g_goodix_cd;

static void goodix_update_fod_press(struct goodix_berlin_core *cd, int pressed,
				    u16 sx, u16 sy)
{
	int prev = atomic_xchg(&cd->fod_press_status, pressed ? 1 : 0);

	if (prev != (pressed ? 1 : 0)) {
		if (cd->touch_dev)
			sysfs_notify(&cd->touch_dev->kobj, NULL, "fod_press_status");
		pr_emerg("K70TOUCH: fod_press_status=%d pos=(%u,%u)\n",
			 pressed ? 1 : 0, sx, sy);
	}
}

static ssize_t fod_press_status_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int val = atomic_read(&cd->fod_press_status);

	if (cd->fod_show_log_cnt < 15) {
		cd->fod_show_log_cnt++;
		pr_emerg("K70TOUCH: fod_press_status_show#%u -> %d\n",
			 cd->fod_show_log_cnt, val);
	}
	return sysfs_emit(buf, "%d\n", val);
}

static ssize_t fod_press_status_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int val;

	if (kstrtoint(buf, 0, &val) == 0)
		goodix_update_fod_press(cd, val ? 1 : 0, 720, 2882);
	return count;
}
static DEVICE_ATTR_RW(fod_press_status);

static ssize_t fod_enable_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);

	guard(mutex)(&cd->xt_lock);
	return sysfs_emit(buf, "%d\n", cd->xt_mode_cur[10]);
}

static ssize_t fod_enable_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int val;

	guard(mutex)(&cd->xt_lock);
	if (kstrtoint(buf, 0, &val) == 0)
		WRITE_ONCE(cd->xt_mode_cur[10], val);
	return count;
}
static DEVICE_ATTR_RW(fod_enable);

static ssize_t double_tap_enable_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);

	guard(mutex)(&cd->xt_lock);
	return sysfs_emit(buf, "%d\n", cd->xt_mode_cur[XT_MODE_DOUBLETAP]);
}

static ssize_t double_tap_enable_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int val;

	guard(mutex)(&cd->xt_lock);
	if (kstrtoint(buf, 0, &val) == 0)
		WRITE_ONCE(cd->xt_mode_cur[XT_MODE_DOUBLETAP], val ? 1 : 0);
	return count;
}
static DEVICE_ATTR_RW(double_tap_enable);

static ssize_t aod_enable_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);

	guard(mutex)(&cd->xt_lock);
	return sysfs_emit(buf, "%d\n", cd->xt_mode_cur[XT_MODE_AOD_ENABLE]);
}

static ssize_t aod_enable_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int val;

	guard(mutex)(&cd->xt_lock);
	if (kstrtoint(buf, 0, &val) == 0)
		WRITE_ONCE(cd->xt_mode_cur[XT_MODE_AOD_ENABLE], val ? 1 : 0);
	return count;
}
static DEVICE_ATTR_RW(aod_enable);

static ssize_t panel_vendor_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	u8 ch = (cd->lockdown_valid && cd->lockdown_info[0]) ? cd->lockdown_info[0] : '0';

	buf[0] = ch;
	buf[1] = '\0';
	return 1;
}
static DEVICE_ATTR_RO(panel_vendor);

static ssize_t panel_display_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	u8 ch = (cd->lockdown_valid && cd->lockdown_info[1]) ? cd->lockdown_info[1] : '0';

	buf[0] = ch;
	buf[1] = '\0';
	return 1;
}
static DEVICE_ATTR_RO(panel_display);

static ssize_t panel_color_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	u8 ch = (cd->lockdown_valid && cd->lockdown_info[2]) ? cd->lockdown_info[2] : '0';

	buf[0] = ch;
	buf[1] = '\0';
	return 1;
}
static DEVICE_ATTR_RO(panel_color);

static ssize_t touch_vendor_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	/* Matches stock goodix_core.ko goodix_touch_vendor_read() -> 0x32 ('2') */
	buf[0] = '2';
	buf[1] = '\0';
	return 1;
}
static DEVICE_ATTR_RO(touch_vendor);

/* Probe, reset and resume already select direct input reporting. Skyward
 * requests this mode again before opening goodix_ts. No raw stream exists.
 */
static ssize_t enable_touch_raw_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count)
{
	if (!sysfs_streq(buf, "0"))
		return -EOPNOTSUPP;
	return count;
}
static DEVICE_ATTR_WO(enable_touch_raw);

/* Xiaomi userspace publishes this separately from the optical FOD key. */
static ssize_t touch_finger_status_show(struct device *dev, struct device_attribute *attr,
					char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", atomic_read(&cd->touch_finger_status));
}

static ssize_t touch_finger_status_store(struct device *dev, struct device_attribute *attr,
					 const char *buf, size_t count)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int status, ret = kstrtoint(buf, 10, &status);

	if (ret)
		return ret;
	if (atomic_xchg(&cd->touch_finger_status, status) != status)
		sysfs_notify(&dev->kobj, NULL, "touch_finger_status");
	return count;
}
static DEVICE_ATTR_RW(touch_finger_status);

static ssize_t resolution_factor_show(struct device *dev, struct device_attribute *attr,
				      char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	u32 width;

	if (device_property_read_u32(cd->dev, "touchscreen-size-x", &width) || !width)
		return -ENODATA;
	return sysfs_emit(buf, "%u\n", (cd->props.max_x + 1) / width);
}
static DEVICE_ATTR_RO(resolution_factor);

static int goodix_cmd(struct goodix_berlin_core *cd, u8 cmd, u8 first, u8 second, u8 len);

static bool vermeer_gt9916(struct goodix_berlin_core *cd)
{
	return IS_ENABLED(CONFIG_XIAOMI_VERMEER) &&
	       of_machine_is_compatible("xiaomi,vermeer") &&
	       of_device_is_compatible(cd->dev->of_node, "goodix,gt9916");
}

static bool vermeer_touch_modes(struct goodix_berlin_core *cd)
{
	return IS_ENABLED(CONFIG_XIAOMI_VERMEER_TOUCH_MODES) && vermeer_gt9916(cd);
}

static void palm_report(struct goodix_berlin_core *cd, bool palm)
{
	if (atomic_xchg(&cd->palm_data, palm) != palm && cd->touch_dev)
		sysfs_notify(&cd->touch_dev->kobj, NULL, "palm_sensor_data");
}

static ssize_t palm_sensor_data_show(struct device *dev, struct device_attribute *attr,
				     char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", atomic_read(&cd->palm_data));
}
static DEVICE_ATTR_RO(palm_sensor_data);

static ssize_t palm_sensor_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(cd->palm_enabled));
}

static ssize_t palm_sensor_store(struct device *dev, struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	bool enable;
	int ret;

	if (kstrtobool(buf, &enable))
		return -EINVAL;
	guard(mutex)(&cd->xt_lock);
	if (!cd->suspended) {
		ret = goodix_cmd(cd, 0x70, enable, 0, 6);
		if (ret)
			return ret;
	}
	WRITE_ONCE(cd->palm_enabled, enable);
	if (!enable)
		palm_report(cd, false);
	return count;
}
static DEVICE_ATTR_RW(palm_sensor);

static ssize_t switch_report_rate_show(struct device *dev, struct device_attribute *attr,
				       char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(cd->high_rate));
}

static ssize_t switch_report_rate_store(struct device *dev, struct device_attribute *attr,
					const char *buf, size_t count)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	bool high;
	int ret;

	if (kstrtobool(buf, &high))
		return -EINVAL;
	guard(mutex)(&cd->xt_lock);
	if (!cd->suspended) {
		ret = goodix_cmd(cd, 0xc1, high, 0, 6);
		if (ret)
			return ret;
	}
	WRITE_ONCE(cd->high_rate, high);
	return count;
}
static DEVICE_ATTR_RW(switch_report_rate);

/* GT9916 game packet: orientation, tolerance, up threshold, edge,
 * aim sensitivity and tap stability. Only commit a setting after ACK.
 */
static int goodix_game(struct goodix_berlin_core *cd)
{
	const s32 *m = cd->xt_mode_cur;
	u8 orientation = m[8] == 1 ? 1 : m[8] == 3 ? 2 : 0;
	u8 first = m[2] | (m[3] << 3);
	u8 second = m[5] | (m[4] << 3);

	if (m[6]) {
		const u32 *preset;

		if (!cd->expert_valid || m[6] < 1 || m[6] > 3)
			return -EINVAL;
		preset = &cd->expert[(m[6] - 1) * 4];
		first = preset[1] | (preset[0] << 3);
		second = preset[3] | (preset[2] << 3);
	}
	return goodix_cmd(cd, m[0] ? 0x17 : 0x18, first | (orientation << 6),
			  second | (m[7] << 6), 6);
}

static int game_max(unsigned int mode)
{
	switch (mode) {
	case 0:
		return 1;
	case 2 ... 5:
		return 7;
	case 6 ... 8:
		return 3;
	default:
		return 100;
	}
}

static struct attribute *xiaomi_touch_dev_attrs[] = {
	&dev_attr_switch_report_rate.attr,
	&dev_attr_palm_sensor.attr,
	&dev_attr_palm_sensor_data.attr,
	&dev_attr_touch_finger_status.attr,
	&dev_attr_resolution_factor.attr,
	&dev_attr_enable_touch_raw.attr,
	&dev_attr_fod_press_status.attr,
	&dev_attr_fod_enable.attr,
	&dev_attr_double_tap_enable.attr,
	&dev_attr_aod_enable.attr,
	&dev_attr_panel_vendor.attr,
	&dev_attr_panel_display.attr,
	&dev_attr_panel_color.attr,
	&dev_attr_touch_vendor.attr,
	NULL,
};
static umode_t xiaomi_touch_dev_visible(struct kobject *kobj,
				       struct attribute *attr, int index)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(kobj_to_dev(kobj));

	if ((attr == &dev_attr_palm_sensor.attr || attr == &dev_attr_palm_sensor_data.attr ||
	     attr == &dev_attr_switch_report_rate.attr) &&
	    !vermeer_touch_modes(cd))
		return 0;
	if ((attr == &dev_attr_touch_finger_status.attr ||
	     attr == &dev_attr_resolution_factor.attr) &&
	    (!IS_ENABLED(CONFIG_XIAOMI_VERMEER) ||
	     !of_machine_is_compatible("xiaomi,vermeer") ||
	     !of_device_is_compatible(cd->dev->of_node, "goodix,gt9916")))
		return 0;
	if (attr == &dev_attr_enable_touch_raw.attr &&
	    (!IS_ENABLED(CONFIG_XIAOMI_VERMEER) ||
	     !of_machine_is_compatible("xiaomi,vermeer")))
		return 0;
	return attr->mode;
}

static const struct attribute_group xiaomi_touch_dev_group = {
	.attrs = xiaomi_touch_dev_attrs,
	.is_visible = xiaomi_touch_dev_visible,
};
__ATTRIBUTE_GROUPS(xiaomi_touch_dev);

static long xiaomi_touch_ioctl(struct file *filp, unsigned int cmd,
			       unsigned long arg)
{
	struct goodix_berlin_core *cd = g_goodix_cd;
	unsigned int nr = _IOC_NR(cmd);

	if (!cd)
		return -ENODEV;
	if (_IOC_TYPE(cmd) != 'T')
		return -ENOTTY;

	switch (nr) {
	case 0: { /* COMMON_DATA_CMD (520 bytes) */
		struct xt_common_data *d;
		int ret = 0;

		d = kzalloc(sizeof(*d), GFP_KERNEL);
		if (!d)
			return -ENOMEM;
		if (copy_from_user(d, (void __user *)arg,
				   min_t(size_t, _IOC_SIZE(cmd), sizeof(*d)))) {
			kfree(d);
			return -EFAULT;
		}
		mutex_lock(&cd->xt_lock);
		if (vermeer_touch_modes(cd) && game_max(d->mode) != 100 &&
		    (d->cmd == 0 || d->cmd == 6 || d->cmd == 7)) {
			int old = cd->xt_mode_cur[d->mode];
			int expert = cd->xt_mode_cur[6];
			int value = d->cmd == 6 ? cd->xt_mode_def[d->mode] : d->data_buf[0];

			if (_IOC_SIZE(cmd) < offsetofend(struct xt_common_data, data_buf[0]) ||
			    value < 0 || value > game_max(d->mode) ||
			    (d->mode == 6 && value && !cd->expert_valid)) {
				ret = -EINVAL;
			} else {
				cd->xt_mode_cur[d->mode] = value;
				if (d->mode >= 2 && d->mode <= 5)
					cd->xt_mode_cur[6] = 0;
				if (!cd->suspended && (cd->xt_mode_cur[0] || (d->mode == 0 && old)))
					ret = goodix_game(cd);
				if (ret) {
					cd->xt_mode_cur[d->mode] = old;
					cd->xt_mode_cur[6] = expert;
				}
			}
		} else if (d->mode < XT_MAX_MODES) {
			switch (d->cmd) {
			case 0: /* SET_CUR_VALUE */
			case 7: /* SET_LONG_VALUE */
				WRITE_ONCE(cd->xt_mode_cur[d->mode], d->data_buf[0]);
				if (cd->xt_ioctl_log_cnt < 25) {
					cd->xt_ioctl_log_cnt++;
					pr_emerg("K70TOUCH: xt_set#%u mode=%u val=%d\n",
						 cd->xt_ioctl_log_cnt, d->mode, d->data_buf[0]);
				}
				break;
			case 1: /* GET_CUR_VALUE */
				d->data_buf[0] = cd->xt_mode_cur[d->mode];
				d->data_len = 1;
				break;
			case 2: /* GET_DEF_VALUE */
				d->data_buf[0] = cd->xt_mode_def[d->mode];
				d->data_len = 1;
				break;
			case 3: /* GET_MIN_VALUE */
				d->data_buf[0] = 0;
				d->data_len = 1;
				break;
			case 4: /* GET_MAX_VALUE */
				d->data_buf[0] = vermeer_touch_modes(cd) ? game_max(d->mode) : 100;
				d->data_len = 1;
				break;
			case 5: /* GET_MODE_VALUE */
				d->data_buf[0] = cd->xt_mode_cur[d->mode];
				d->data_buf[1] = cd->xt_mode_def[d->mode];
				d->data_buf[2] = 0;
				d->data_buf[3] = vermeer_touch_modes(cd) ? game_max(d->mode) : 100;
				d->data_len = 4;
				break;
			case 6: /* RESET_MODE */
				WRITE_ONCE(cd->xt_mode_cur[d->mode], cd->xt_mode_def[d->mode]);
				break;
			default:
				break;
			}
		}
		mutex_unlock(&cd->xt_lock);
		if (d->cmd >= 1 && d->cmd <= 5) {
			if (copy_to_user((void __user *)arg, d,
					 min_t(size_t, _IOC_SIZE(cmd), sizeof(*d))))
				ret = -EFAULT;
		}
		kfree(d);
		return ret;
	}
	case 1: { /* GET_HW_INFO (214 bytes) */
		size_t sz = min_t(size_t, _IOC_SIZE(cmd), 256);
		u8 *buf;
		int ret = 0;

		if (!sz)
			sz = 214;
		buf = kzalloc(sz, GFP_KERNEL);
		if (!buf)
			return -ENOMEM;
		if (copy_to_user((void __user *)arg, buf, sz))
			ret = -EFAULT;
		kfree(buf);
		return ret;
	}
	case 2: /* SELECT_MMAP_AREA */
	case 3: /* SELECT_TOUCH_ID */
	case 4: /* GET_FRAME_DATA_INDEX */
	case 5: /* RAW_DATA_INDEX */
		return 0;
	default:
		return 0;
	}
}

static __poll_t xiaomi_touch_poll(struct file *filp, struct poll_table_struct *wait)
{
	struct goodix_berlin_core *cd = g_goodix_cd;

	if (cd)
		poll_wait(filp, &cd->xt_wq, wait);
	return 0;
}

static ssize_t xiaomi_touch_read(struct file *filp, char __user *buf,
				 size_t count, loff_t *ppos)
{
	struct goodix_berlin_core *cd = g_goodix_cd;

	if (!cd)
		return -ENODEV;
	if (filp->f_flags & O_NONBLOCK)
		return -EAGAIN;
	if (wait_event_interruptible(cd->xt_wq, false))
		return -ERESTARTSYS;
	return 0;
}

static const struct file_operations xiaomi_touch_fops = {
	.owner = THIS_MODULE,
	.poll = xiaomi_touch_poll,
	.read = xiaomi_touch_read,
	.unlocked_ioctl = xiaomi_touch_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static void goodix_xiaomi_touch_cleanup(void *data)
{
	struct goodix_berlin_core *cd = data;

	if (cd->xt_misc_reg) {
		misc_deregister(&cd->xt_misc);
		cd->xt_misc_reg = false;
	}
	if (cd->touch_dev) {
		device_unregister(cd->touch_dev);
		cd->touch_dev = NULL;
	}
	if (cd->touch_class) {
		class_destroy(cd->touch_class);
		cd->touch_class = NULL;
	}
	if (g_goodix_cd == cd)
		g_goodix_cd = NULL;
}

static void goodix_xiaomi_touch_init(struct goodix_berlin_core *cd)
{
	int ret;

	init_waitqueue_head(&cd->xt_wq);
	atomic_set(&cd->fod_press_status, 0);
	g_goodix_cd = cd;

	cd->touch_class = class_create("touch");
	if (IS_ERR(cd->touch_class)) {
		pr_emerg("K70TOUCH: class_create(touch) failed rc=%ld\n",
			 PTR_ERR(cd->touch_class));
		cd->touch_class = NULL;
	} else {
		cd->touch_dev = device_create_with_groups(cd->touch_class, NULL,
							  MKDEV(0, 0), cd,
							  xiaomi_touch_dev_groups,
							  "touch_dev");
		if (IS_ERR(cd->touch_dev)) {
			pr_emerg("K70TOUCH: touch_dev create failed rc=%ld\n",
				 PTR_ERR(cd->touch_dev));
			cd->touch_dev = NULL;
		}
	}

	cd->xt_misc.minor = MISC_DYNAMIC_MINOR;
	cd->xt_misc.name = "xiaomi-touch";
	cd->xt_misc.fops = &xiaomi_touch_fops;
	cd->xt_misc.mode = 0666;
	ret = misc_register(&cd->xt_misc);
	if (ret) {
		pr_emerg("K70TOUCH: misc_register(xiaomi-touch) failed rc=%d\n", ret);
	} else {
		cd->xt_misc_reg = true;
	}

	devm_add_action_or_reset(cd->dev, goodix_xiaomi_touch_cleanup, cd);
	pr_emerg("K70TOUCH: xiaomi-touch + /sys/class/touch/touch_dev/fod_press_status ready\n");
}

static bool goodix_berlin_checksum_valid(const u8 *data, int size)
{
	u32 cal_checksum = 0;
	u16 r_checksum;
	int i;

	if (size < GOODIX_BERLIN_CHECKSUM_SIZE)
		return false;

	for (i = 0; i < size - GOODIX_BERLIN_CHECKSUM_SIZE; i++)
		cal_checksum += data[i];

	r_checksum = get_unaligned_le16(&data[i]);

	return (u16)cal_checksum == r_checksum;
}

static bool goodix_berlin_is_dummy_data(struct goodix_berlin_core *cd,
					const u8 *data, int size)
{
	int i;

	/*
	 * If the device is missing or doesn't respond the buffer
	 * could be filled with bus default line state, 0x00 or 0xff,
	 * so declare success the first time we encounter neither.
	 */
	for (i = 0; i < size; i++)
		if (data[i] > 0 && data[i] < 0xff)
			return false;

	return true;
}

static int goodix_berlin_dev_confirm(struct goodix_berlin_core *cd)
{
	u8 tx_buf[8], rx_buf[8];
	int retry = 3;
	int error;

	memset(tx_buf, GOODIX_BERLIN_DEV_CONFIRM_VAL, sizeof(tx_buf));
	while (retry--) {
		error = regmap_raw_write(cd->regmap,
					 GOODIX_BERLIN_BOOTOPTION_ADDR,
					 tx_buf, sizeof(tx_buf));
		if (error)
			return error;

		error = regmap_raw_read(cd->regmap,
					GOODIX_BERLIN_BOOTOPTION_ADDR,
					rx_buf, sizeof(rx_buf));
		if (error)
			return error;

		if (!memcmp(tx_buf, rx_buf, sizeof(tx_buf)))
			return 0;

		usleep_range(5000, 5100);
	}

	dev_err(cd->dev, "device confirm failed, rx_buf: %*ph\n",
		(int)sizeof(rx_buf), rx_buf);

	return -EINVAL;
}

static int goodix_berlin_power_on(struct goodix_berlin_core *cd)
{
	int error;

	error = regulator_enable(cd->vddio);
	if (error) {
		dev_err(cd->dev, "Failed to enable vddio: %d\n", error);
		return error;
	}

	/* Vendor waits 3ms for VDDIO to settle */
	usleep_range(3000, 3100);

	error = regulator_enable(cd->avdd);
	if (error) {
		dev_err(cd->dev, "Failed to enable avdd: %d\n", error);
		goto err_vddio_disable;
	}

	/* Vendor waits 15ms for AVDD to settle */
	usleep_range(15000, 15100);

	gpiod_set_value_cansleep(cd->reset_gpio, 0);

	/* Vendor waits 4ms for Firmware to initialize */
	usleep_range(4000, 4100);

	error = goodix_berlin_dev_confirm(cd);
	if (error)
		goto err_dev_reset;

	/* Vendor waits 100ms for Firmware to fully boot */
	msleep(GOODIX_BERLIN_NORMAL_RESET_DELAY_MS);

	return 0;

err_dev_reset:
	gpiod_set_value_cansleep(cd->reset_gpio, 1);
	regulator_disable(cd->avdd);
err_vddio_disable:
	regulator_disable(cd->vddio);
	return error;
}

static void goodix_berlin_power_off(struct goodix_berlin_core *cd)
{
	gpiod_set_value_cansleep(cd->reset_gpio, 1);
	regulator_disable(cd->avdd);
	regulator_disable(cd->vddio);
}

static int goodix_berlin_read_version(struct goodix_berlin_core *cd)
{
	int error;

	error = regmap_raw_read(cd->regmap, cd->ic_data->fw_version_info_addr,
				&cd->fw_version, sizeof(cd->fw_version));
	if (error) {
		dev_err(cd->dev, "error reading fw version, %d\n", error);
		return error;
	}

	if (!goodix_berlin_checksum_valid((u8 *)&cd->fw_version,
					  sizeof(cd->fw_version))) {
		dev_err(cd->dev, "invalid fw version: checksum error\n");
		return -EINVAL;
	}

	return 0;
}

/* Only extract necessary data for runtime */
static int goodix_berlin_parse_ic_info(struct goodix_berlin_core *cd,
				       const u8 *data, u16 length)
{
	struct goodix_berlin_ic_info_misc *misc;
	unsigned int offset = 0;

	offset += sizeof(__le16); /* length */
	offset += sizeof(struct goodix_berlin_ic_info_version);
	offset += sizeof(struct goodix_berlin_ic_info_feature);

	/* IC_INFO Parameters, variable width structure */
	offset += 4 * sizeof(u8); /* drv_num, sen_num, button_num, force_num */
	if (offset >= length)
		goto invalid_offset;

#define ADVANCE_LE16_PARAMS()				\
	do {						\
		u8 param_num = data[offset++];		\
		offset += param_num * sizeof(__le16);	\
		if (offset >= length)			\
			goto invalid_offset;		\
	} while (0)
	ADVANCE_LE16_PARAMS(); /* active_scan_rate_num */
	ADVANCE_LE16_PARAMS(); /* mutual_freq_num*/
	ADVANCE_LE16_PARAMS(); /* self_tx_freq_num */
	ADVANCE_LE16_PARAMS(); /* self_rx_freq_num */
	ADVANCE_LE16_PARAMS(); /* stylus_freq_num */
#undef ADVANCE_LE16_PARAMS

	misc = (struct goodix_berlin_ic_info_misc *)&data[offset];
	cd->cmd_addr = le32_to_cpu(misc->cmd_addr);
	cd->frame_data_addr = le32_to_cpu(misc->frame_data_addr);
	cd->touch_data_addr = le32_to_cpu(misc->touch_data_addr);
	pr_emerg("K70TOUCH: ic_info cmd=0x%x frame=0x%x touch=0x%x head_len=%u pt_len=%u\n",
		 cd->cmd_addr, cd->frame_data_addr, cd->touch_data_addr,
		 le16_to_cpu(misc->touch_data_head_len),
		 le16_to_cpu(misc->point_struct_len));

	return 0;

invalid_offset:
	dev_err(cd->dev, "ic_info length is invalid (offset %d length %d)\n",
		offset, length);
	return -EINVAL;
}

static int goodix_berlin_get_ic_info(struct goodix_berlin_core *cd)
{
	u8 *afe_data __free(kfree) = NULL;
	__le16 length_raw;
	u16 length;
	int error;

	afe_data = kzalloc(GOODIX_BERLIN_IC_INFO_MAX_LEN, GFP_KERNEL);
	if (!afe_data)
		return -ENOMEM;

	error = regmap_raw_read(cd->regmap, cd->ic_data->ic_info_addr,
				&length_raw, sizeof(length_raw));
	if (error) {
		dev_err(cd->dev, "failed get ic info length, %d\n", error);
		return error;
	}

	length = le16_to_cpu(length_raw);
	if (length >= GOODIX_BERLIN_IC_INFO_MAX_LEN) {
		dev_err(cd->dev, "invalid ic info length %d\n", length);
		return -EINVAL;
	}

	error = regmap_raw_read(cd->regmap, cd->ic_data->ic_info_addr, afe_data,
				length);
	if (error) {
		dev_err(cd->dev, "failed get ic info data, %d\n", error);
		return error;
	}

	/* check whether the data is valid (ex. bus default values) */
	if (goodix_berlin_is_dummy_data(cd, afe_data, length)) {
		dev_err(cd->dev, "fw info data invalid\n");
		return -EINVAL;
	}

	if (!goodix_berlin_checksum_valid(afe_data, length)) {
		dev_err(cd->dev, "fw info checksum error\n");
		return -EINVAL;
	}

	error = goodix_berlin_parse_ic_info(cd, afe_data, length);
	if (error)
		return error;

	/* check some key info */
	if (!cd->touch_data_addr) {
		dev_err(cd->dev, "touch_data_addr is null\n");
		return -EINVAL;
	}

	return 0;
}

static int goodix_cmd(struct goodix_berlin_core *cd, u8 cmd, u8 data0, u8 data1, u8 len)
{
	u8 tx[16] = { 0 };
	u8 rx[16] = { 0 };
	u16 csum = (u16)(len + cmd + data0 + data1);
	int retry, err;

	if (!cd->cmd_addr)
		return -EINVAL;

	tx[0] = 0x00;
	tx[1] = 0x00;
	tx[2] = len;
	tx[3] = cmd;
	tx[4] = data0;
	tx[5] = data1;
	put_unaligned_le16(csum, &tx[len]);

	err = regmap_raw_write(cd->regmap, cd->cmd_addr, tx, sizeof(tx));
	if (err) {
		pr_emerg("K70TOUCH: send_cmd(0x%02x,0x%02x) write err=%d\n", cmd, data0, err);
		return err;
	}

	for (retry = 0; retry < 15; retry++) {
		usleep_range(2000, 2200);
		err = regmap_raw_read(cd->regmap, cd->cmd_addr, rx, sizeof(rx));
		if (!err && rx[1] == 0x80) {
			pr_emerg("K70TOUCH: send_cmd(0x%02x,0x%02x) ACK ok (retry=%d st=0x%02x)\n",
				 cmd, data0, retry, rx[0]);
			return 0;
		}
	}
	pr_emerg("K70TOUCH: send_cmd(0x%02x,0x%02x) timeout err=%d rx=%*ph\n",
		 cmd, data0, err, 8, rx);
	return -ETIMEDOUT;
}

static int goodix_berlin_disable_thp(struct goodix_berlin_core *cd, bool note)
{
	int rc90 = goodix_cmd(cd, 0x90, 0, 0, 5);
	int rc91 = goodix_cmd(cd, 0x91, 1, 0, 5);

	if (note)
		vermeer_ice_note("gt_htc(c90=%d,c91=%d,ca=%#x,ta=%#x); ",
				 rc90, rc91, cd->cmd_addr, cd->touch_data_addr);
	if (cd->frame_data_addr)
		regmap_write(cd->regmap, cd->frame_data_addr, 0);
	if (cd->touch_data_addr)
		regmap_write(cd->regmap, cd->touch_data_addr, 0);
	return rc90 ? rc90 : rc91;
}

static int goodix_berlin_get_remaining_contacts(struct goodix_berlin_core *cd,
						int n)
{
	size_t offset = 2 * GOODIX_BERLIN_TOUCH_SIZE +
				GOODIX_BERLIN_CHECKSUM_SIZE;
	u32 addr = cd->touch_data_addr + GOODIX_BERLIN_HEADER_SIZE + offset;
	int error;

	error = regmap_raw_read(cd->regmap, addr,
				&cd->event.data[offset],
				(n - 2) * GOODIX_BERLIN_TOUCH_SIZE);
	if (error) {
		dev_err_ratelimited(cd->dev, "failed to get touch data, %d\n",
				    error);
		return error;
	}

	return 0;
}

#define GOODIX_BTN_INFO_FOD	0x152 /* 338: Xiaomi stock FOD key event */

/* IRQ thread only. A rejected contact stays rejected until all fingers lift.
 * Coordinates are panel pixels, before the Android 10x input conversion.
 */
static unsigned int goodix_track_tap(struct goodix_doze_tap *tap, u8 mask,
				     int n, u8 id, u16 x, u16 y, unsigned long now)
{
	mask &= GOODIX_GESTURE_SINGLE_TAP_BIT | GOODIX_GESTURE_DOUBLE_TAP_BIT;
	if (!tap->down && n) {
		/* While idle, x/y and deadline describe the previous release. */
		tap->paired = (tap->eligible & mask & GOODIX_GESTURE_DOUBLE_TAP_BIT) &&
			      time_before_eq(now, tap->deadline) &&
			      abs((int)x - tap->x) <= 144 && abs((int)y - tap->y) <= 144;
		tap->down = true;
		tap->eligible = n == 1 ? mask : 0;
		tap->id = id;
		tap->x = x;
		tap->y = y;
		tap->deadline = now + msecs_to_jiffies(300);
		return 0;
	}

	tap->eligible &= mask;
	if (time_after(now, tap->deadline))
		tap->eligible = 0;
	if (!tap->down)
		return 0;
	if (n) {
		if (n != 1 || id != tap->id ||
		    abs((int)x - tap->x) > 48 || abs((int)y - tap->y) > 48)
			tap->eligible = 0;
		return 0;
	}

	tap->down = false;
	if (tap->paired && (tap->eligible & GOODIX_GESTURE_DOUBLE_TAP_BIT)) {
		tap->eligible = 0;
		return KEY_WAKEUP;
	}

	/* Show the icon immediately, even when waiting for a second tap. */
	tap->deadline = now + msecs_to_jiffies(300);
	return tap->eligible & GOODIX_GESTURE_SINGLE_TAP_BIT ? KEY_GOTO : 0;
}

static u8 goodix_gesture_mask(struct goodix_berlin_core *cd);

static void goodix_pulse_key(struct goodix_berlin_core *cd, unsigned int key)
{
	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER_BOOT_LOG))
		dev_info_ratelimited(cd->dev, "%s tap via %s\n",
				     key == KEY_WAKEUP ? "double" : "single",
				     cd->gesture_mask ? "firmware" : "Doze");
	pm_wakeup_event(cd->dev, 1000);
	input_report_key(cd->input_dev, key, 1);
	input_sync(cd->input_dev);
	input_report_key(cd->input_dev, key, 0);
	input_sync(cd->input_dev);
}

static void goodix_berlin_report_state(struct goodix_berlin_core *cd, int n, bool from_irq)
{
	struct goodix_berlin_touch *touch_data =
			(struct goodix_berlin_touch *)cd->event.data;
	struct goodix_berlin_touch *t;
	int i;
	u8 type, id;
	int fod_hit = 0;
	u16 fod_x = 0, fod_y = 0;
	u16 fod_w = 0, tap_x = 0, tap_y = 0;
	u8 tap_id = U8_MAX;

	for (i = 0; i < n; i++) {
		t = &touch_data[i];

		type = FIELD_GET(GOODIX_BERLIN_POINT_TYPE_MASK, t->status);
		if (type == GOODIX_BERLIN_POINT_TYPE_STYLUS ||
		    type == GOODIX_BERLIN_POINT_TYPE_STYLUS_HOVER) {
			dev_warn_once(cd->dev, "Stylus event type not handled\n");
			continue;
		}

		id = FIELD_GET(GOODIX_BERLIN_TOUCH_ID_MASK, t->status);
		if (id >= GOODIX_BERLIN_MAX_TOUCH) {
			dev_warn_ratelimited(cd->dev, "invalid finger id %d\n", id);
			continue;
		}

		input_mt_slot(cd->input_dev, id);
		input_mt_report_slot_state(cd->input_dev, MT_TOOL_FINGER, true);

		{
			u16 rx = __le16_to_cpu(t->x);
			u16 ry = __le16_to_cpu(t->y);
			u16 rw = __le16_to_cpu(t->w);
			u16 sx = rx, sy = ry;
			u32 max_px = cd->props.max_x ? (cd->props.max_x / 10) : 1439;
			u32 max_py = cd->props.max_y ? (cd->props.max_y / 10) : 3199;

			if (cd->pt_log_cnt < 10) {
				cd->pt_log_cnt++;
				pr_emerg("K70TOUCH: pt#%u id=%u type=%u raw=(%u,%u) w=%u max=(%u,%u)\n",
					 cd->pt_log_cnt, id, type, rx, ry, rw,
					 cd->props.max_x, cd->props.max_y);
			}
			if (rx > max_px || ry > max_py) {
				if (rx <= max_px * 10 + 10 && ry <= max_py * 10 + 10) {
					sx = rx / 10;
					sy = ry / 10;
				} else {
					sx = rx / 16;
					sy = ry / 16;
				}
			}
			tap_x = sx;
			tap_y = sy;
			tap_id = sx <= max_px && sy <= max_py ? id : U8_MAX;
			/* Optical FOD sensor box: location=(596,2758) size=(248,248) center=(720,2882) */
			if (sx >= 560 && sx <= 880 && sy >= 2720 && sy <= 3040) {
				fod_hit = 1;
				fod_x = sx;
				fod_y = sy;
				fod_w = clamp_t(u16, rw ? rw : 50, 20, 100);
			}
			/* Report 10x coords to match mfp-daemon TouchMonitorThread (/10) & stock goodix_core */
			touchscreen_report_pos(cd->input_dev, &cd->props,
					       (u32)sx * 10, (u32)sy * 10, true);
			input_report_abs(cd->input_dev, ABS_MT_TOUCH_MAJOR, rw);
			if (fod_hit) {
				input_report_abs(cd->input_dev, ABS_MT_WIDTH_MAJOR, fod_w);
				input_report_abs(cd->input_dev, ABS_MT_WIDTH_MINOR, fod_w);
			}
		}
	}

	/* The HAL can write fod_press_status independently of the input key. */
	input_report_key(cd->input_dev, GOODIX_BTN_INFO_FOD, fod_hit);
	if (!fod_hit) {
		input_report_abs(cd->input_dev, ABS_MT_WIDTH_MAJOR, 0);
		input_report_abs(cd->input_dev, ABS_MT_WIDTH_MINOR, 0);
	}

	input_mt_sync_frame(cd->input_dev);
	input_sync(cd->input_dev);
	goodix_update_fod_press(cd, fod_hit, fod_x, fod_y);

	/* Screen-off Doze may last minutes before the first system suspend.
	 * Never turn a synthetic release during reset/suspend into a tap.
	 */
	if (!from_irq) {
		cd->tap = (struct goodix_doze_tap){};
	} else if (cd->doze_taps) {
		unsigned int key;
		u8 mask = 0;

		if (!fod_hit && (!n || tap_id != U8_MAX) &&
		    vermeer_screen_off() && device_may_wakeup(cd->dev))
			mask = goodix_gesture_mask(cd);

		key = goodix_track_tap(&cd->tap, mask, n, tap_id, tap_x, tap_y, jiffies);
		if (key)
			goodix_pulse_key(cd, key);
	}
}

static void goodix_berlin_touch_handler(struct goodix_berlin_core *cd)
{
	u8 touch_num;
	int error;

	touch_num = FIELD_GET(GOODIX_BERLIN_TOUCH_COUNT_MASK,
			      cd->event.hdr.request_type);
	if (touch_num > GOODIX_BERLIN_MAX_TOUCH) {
		cd->tap.eligible = 0;
		dev_warn(cd->dev, "invalid touch num %d\n", touch_num);
		return;
	}

	if (touch_num > 2) {
		/* read additional contact data if more than 2 touch events */
		error = goodix_berlin_get_remaining_contacts(cd, touch_num);
		if (error) {
			cd->tap.eligible = 0;
			return;
		}
	}

	if (touch_num) {
		int len = touch_num * GOODIX_BERLIN_TOUCH_SIZE +
			  GOODIX_BERLIN_CHECKSUM_SIZE;
		if (!goodix_berlin_checksum_valid(cd->event.data, len)) {
			cd->tap.eligible = 0;
			pr_emerg("K70TOUCH: touch csum err n=%u len=%d data=%*ph\n",
				 touch_num, len, min(len, 24), cd->event.data);
			return;
		}
	}

	/* Never serialize normal coordinate reporting behind firmware writes. */
	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER_TOUCH_MODES) && READ_ONCE(cd->palm_enabled))
		palm_report(cd, cd->event.hdr.request_type & BIT(4));
	goodix_berlin_report_state(cd, touch_num, true);
}

static void goodix_restore_modes(struct goodix_berlin_core *cd)
{
	goodix_berlin_disable_thp(cd, false);
	if (!vermeer_touch_modes(cd))
		return;
	if (cd->high_rate && goodix_cmd(cd, 0xc1, 1, 0, 6))
		dev_warn(cd->dev, "failed to restore high report rate\n");
	if (cd->palm_enabled && goodix_cmd(cd, 0x70, 1, 0, 6))
		dev_warn(cd->dev, "failed to restore palm detection\n");
	if (cd->xt_mode_cur[0] && goodix_game(cd))
		dev_warn(cd->dev, "failed to restore game settings\n");
}

static int goodix_berlin_request_handle_reset(struct goodix_berlin_core *cd)
{
	guard(mutex)(&cd->xt_lock);
	goodix_berlin_report_state(cd, 0, false);
	gpiod_set_value_cansleep(cd->reset_gpio, 1);
	usleep_range(2000, 2100);
	gpiod_set_value_cansleep(cd->reset_gpio, 0);

	msleep(GOODIX_BERLIN_NORMAL_RESET_DELAY_MS);
	goodix_restore_modes(cd);

	return 0;
}

/* OS4 goodix_set_gesture_work: mode 16 requests the fingerprint icon
 * independently of AOD. Non-UI mode 1 suppresses taps, 2 suppresses all.
 */
static u8 goodix_gesture_mask(struct goodix_berlin_core *cd)
{
	const s32 *mode = cd->xt_mode_cur;
	s32 state = READ_ONCE(mode[XT_MODE_FOD_ENABLE]);
	s32 nonui = READ_ONCE(mode[XT_MODE_NONUI]);
	bool fod = state >= 1 && state <= 3;
	u8 mask = 0;

	if (nonui == 2)
		return 0;
	if (!nonui &&
	    (READ_ONCE(mode[XT_MODE_AOD_ENABLE]) || (fod && READ_ONCE(mode[XT_MODE_FOD_ICON]))))
		mask |= GOODIX_GESTURE_SINGLE_TAP_BIT;
	if (READ_ONCE(mode[XT_MODE_DOUBLETAP]))
		mask |= GOODIX_GESTURE_DOUBLE_TAP_BIT;
	if (fod)
		mask |= GOODIX_GESTURE_FOD_BIT;
	return mask;
}

/* Matches stock OS4.0.2.0 goodix_core.ko brl_gesture(). */
static int goodix_enter_gesture(struct goodix_berlin_core *cd, u8 mask)
{
	u8 first = (mask & GOODIX_GESTURE_DOUBLE_TAP_BIT) ? 0x7f : 0xff;
	u8 second = 0xff;

	if (mask & GOODIX_GESTURE_SINGLE_TAP_BIT)
		second &= ~BIT(4);
	if (mask & GOODIX_GESTURE_FOD_BIT)
		second &= ~BIT(5);

	return goodix_cmd(cd, GOODIX_GESTURE_CMD, first, second, 6);
}

/* Read the latched packet after the SPI parent resumes and before reset.
 * Request codes are in byte 2, gesture codes are in byte 4.
 */
static void goodix_resume_gesture(struct goodix_berlin_core *cd)
{
	struct goodix_berlin_header hdr;
	unsigned int key;
	bool down;

	if (regmap_raw_read(cd->regmap, cd->touch_data_addr, &hdr, sizeof(hdr)) ||
	    !(hdr.status & GOODIX_BERLIN_GESTURE_EVENT) ||
	    !goodix_berlin_checksum_valid((u8 *)&hdr, sizeof(hdr)))
		return;

	switch (hdr.gesture_type) {
	case GOODIX_GESTURE_TYPE_SINGLE_TAP:
		if (!(cd->gesture_mask & GOODIX_GESTURE_SINGLE_TAP_BIT))
			return;
		key = KEY_GOTO;
		break;
	case GOODIX_GESTURE_TYPE_DOUBLE_TAP:
		if (!(cd->gesture_mask & GOODIX_GESTURE_DOUBLE_TAP_BIT))
			return;
		key = KEY_WAKEUP;
		break;
	case GOODIX_GESTURE_TYPE_FOD_DOWN:
	case GOODIX_GESTURE_TYPE_FOD_UP:
		if (!(cd->gesture_mask & GOODIX_GESTURE_FOD_BIT))
			return;
		down = hdr.gesture_type == GOODIX_GESTURE_TYPE_FOD_DOWN;
		pm_wakeup_event(cd->dev, 1000);
		input_report_key(cd->input_dev, GOODIX_BTN_INFO_FOD, down);
		input_sync(cd->input_dev);
		goodix_update_fod_press(cd, down, 720, 2882);
		return;
	default:
		return;
	}

	goodix_pulse_key(cd, key);
}

static irqreturn_t goodix_berlin_irq(int irq, void *data)
{
	struct goodix_berlin_core *cd = data;
	int error;

	/* The IRQ can run before the SPI controller has resumed. Leave the
	 * packet latched for the PM callback, including suspend aborts.
	 */
	if (cd->gesture_mask) {
		/* The wake IRQ already resumes the system. Only bridge to the
		 * resume callback once, even if the controller repeats an edge.
		 */
		if (!cd->wake_pending) {
			cd->wake_pending = true;
			pm_wakeup_event(cd->dev, 250);
		}
		return IRQ_HANDLED;
	}

	/*
	 * First, read buffer with space for 2 touch events:
	 * - GOODIX_BERLIN_HEADER_SIZE = 8 bytes
	 * - GOODIX_BERLIN_TOUCH_SIZE * 2 = 16 bytes
	 * - GOODIX_BERLIN_CHECKLSUM_SIZE = 2 bytes
	 * For a total of 26 bytes.
	 *
	 * If only a single finger is reported, we will read 8 bytes more than
	 * needed:
	 * - bytes 0-7:   Header (GOODIX_BERLIN_HEADER_SIZE)
	 * - bytes 8-15:  Finger 0 Data
	 * - bytes 24-25: Checksum
	 * - bytes 18-25: Unused 8 bytes
	 *
	 * If 2 fingers are reported, we would have read the exact needed
	 * amount of data and checksum would be at the end of the buffer:
	 * - bytes 0-7:   Header (GOODIX_BERLIN_HEADER_SIZE)
	 * - bytes 8-15:  Finger 0 Bytes 0-7
	 * - bytes 16-23: Finger 1 Bytes 0-7
	 * - bytes 24-25: Checksum
	 *
	 * If more than 2 fingers were reported, the "Checksum" bytes would
	 * in fact contain part of the next finger data, and then
	 * goodix_berlin_get_remaining_contacts() would complete the buffer
	 * with the missing bytes, including the trailing checksum.
	 * For example, if 3 fingers are reported, then we would do:
	 * Read 1:
	 * - bytes 0-7:   Header (GOODIX_BERLIN_HEADER_SIZE)
	 * - bytes 8-15:  Finger 0 Bytes 0-7
	 * - bytes 16-23: Finger 1 Bytes 0-7
	 * - bytes 24-25: Finger 2 Bytes 0-1
	 * Read 2 (with length of (3 - 2) * 8 = 8 bytes):
	 * - bytes 26-31: Finger 2 Bytes 2-7
	 * - bytes 32-33: Checksum
	 */
	error = regmap_raw_read(cd->regmap, cd->touch_data_addr,
				&cd->event,
				GOODIX_BERLIN_HEADER_SIZE +
					2 * GOODIX_BERLIN_TOUCH_SIZE +
					GOODIX_BERLIN_CHECKSUM_SIZE);
	if (error) {
		cd->tap.eligible = 0;
		dev_warn_ratelimited(cd->dev,
				     "failed get event head data: %d\n", error);
		goto out;
	}

	if (cd->irq_log_cnt < 8) {
		cd->irq_log_cnt++;
		pr_emerg("K70TOUCH: irq#%u hdr=%*ph data0=%*ph\n",
			 cd->irq_log_cnt, (int)GOODIX_BERLIN_HEADER_SIZE,
			 &cd->event.hdr, 8, cd->event.data);
	}

	if (cd->event.hdr.status == 0) {
		if (cd->frame_data_addr)
			regmap_write(cd->regmap, cd->frame_data_addr, 0);
		goto out;
	}

	if (!goodix_berlin_checksum_valid((u8 *)&cd->event.hdr,
					  GOODIX_BERLIN_HEADER_SIZE)) {
		cd->tap.eligible = 0;
		if (cd->irq_log_cnt < 16) {
			cd->irq_log_cnt++;
			pr_emerg("K70TOUCH: hdr csum err: %*ph\n",
				 (int)GOODIX_BERLIN_HEADER_SIZE, &cd->event.hdr);
		}
		goto out_clear;
	}

	if (cd->event.hdr.status & GOODIX_BERLIN_TOUCH_EVENT)
		goodix_berlin_touch_handler(cd);

	if (cd->event.hdr.status & GOODIX_BERLIN_REQUEST_EVENT) {
		switch (cd->event.hdr.request_type) {
		case GOODIX_BERLIN_REQUEST_CODE_RESET:
			if (cd->reset_gpio)
				goodix_berlin_request_handle_reset(cd);
			break;

		default:
			dev_warn(cd->dev, "unsupported request code 0x%x\n",
				 cd->event.hdr.request_type);
		}
	}


out_clear:
	/* Clear up status field */
	regmap_write(cd->regmap, cd->touch_data_addr, 0);

out:
	return IRQ_HANDLED;
}

static int goodix_berlin_input_dev_config(struct goodix_berlin_core *cd,
					  const struct input_id *id)
{
	struct input_dev *input_dev;
	int error;

	input_dev = devm_input_allocate_device(cd->dev);
	if (!input_dev)
		return -ENOMEM;

	cd->input_dev = input_dev;
	input_set_drvdata(input_dev, cd);

	/* Match Xiaomi mfp-daemon getTouchEventPath() EVIOCGNAME whitelist */
	input_dev->name = "goodix_ts";
	input_dev->phys = "input/ts";

	input_dev->id = *id;

	input_set_abs_params(cd->input_dev, ABS_MT_POSITION_X,
			     0, SZ_64K - 1, 0, 0);
	input_set_abs_params(cd->input_dev, ABS_MT_POSITION_Y,
			     0, SZ_64K - 1, 0, 0);
	input_set_abs_params(cd->input_dev, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	input_set_abs_params(cd->input_dev, ABS_MT_WIDTH_MAJOR, 0, 100, 0, 0);
	input_set_abs_params(cd->input_dev, ABS_MT_WIDTH_MINOR, 0, 100, 0, 0);

	/* Stock goodix_ts capabilities for HyperOS MiuiGxzwManager FOD detection */
	input_set_capability(cd->input_dev, EV_KEY, GOODIX_BTN_INFO_FOD);
	input_set_capability(cd->input_dev, EV_KEY, BTN_TOOL_FINGER);
	input_set_capability(cd->input_dev, EV_KEY, KEY_GOTO);
	input_set_capability(cd->input_dev, EV_KEY, KEY_POWER);
	input_set_capability(cd->input_dev, EV_KEY, KEY_WAKEUP);

	touchscreen_parse_properties(cd->input_dev, true, &cd->props);

	/* Scale input axis range 10x (14399x31999) so Android InputReader maps
	 * identically to 1440x3200 while mfp-daemon's (/10) gets exact screen coords. */
	if (cd->props.max_x && cd->props.max_x < 4000) {
		cd->props.max_x = (cd->props.max_x + 1) * 10 - 1;
		input_abs_set_max(cd->input_dev, ABS_MT_POSITION_X, cd->props.max_x);
	}
	if (cd->props.max_y && cd->props.max_y < 8000) {
		cd->props.max_y = (cd->props.max_y + 1) * 10 - 1;
		input_abs_set_max(cd->input_dev, ABS_MT_POSITION_Y, cd->props.max_y);
	}

	error = input_mt_init_slots(cd->input_dev, GOODIX_BERLIN_MAX_TOUCH,
				    INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (error)
		return error;

	error = input_register_device(cd->input_dev);
	if (error)
		return error;

	return 0;
}

static int goodix_berlin_suspend(struct device *dev)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	u8 mask;

	disable_irq(cd->irq);
	guard(mutex)(&cd->xt_lock);
	cd->suspended = true;
	palm_report(cd, false);
	/* Drain the threaded handler before dropping all contacts. */
	goodix_berlin_report_state(cd, 0, false);

	mask = vermeer_gt9916(cd) && device_may_wakeup(dev) && cd->reset_gpio ?
		goodix_gesture_mask(cd) : 0;
	if (mask && !enable_irq_wake(cd->irq)) {
		if (!goodix_enter_gesture(cd, mask)) {
			cd->wake_pending = false;
			cd->gesture_mask = mask;
			enable_irq(cd->irq);
			return 0;
		}
		disable_irq_wake(cd->irq);
	}
	if (mask)
		dev_warn_ratelimited(dev, "GT9916 gesture wake unavailable\n");
	goodix_berlin_power_off(cd);

	return 0;
}

static int goodix_berlin_resume(struct device *dev)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int error = 0;

	if (cd->gesture_mask) {
		disable_irq(cd->irq);
		disable_irq_wake(cd->irq);
		scoped_guard(mutex, &cd->xt_lock) {
			goodix_resume_gesture(cd);
			cd->gesture_mask = 0;
			gpiod_set_value_cansleep(cd->reset_gpio, 1);
			usleep_range(2000, 2100);
			gpiod_set_value_cansleep(cd->reset_gpio, 0);
			msleep(GOODIX_BERLIN_NORMAL_RESET_DELAY_MS);
			goodix_restore_modes(cd);
			cd->suspended = false;
		}
		enable_irq(cd->irq);
		return 0;
	}

	error = goodix_berlin_power_on(cd);
	if (error)
		return error;

	scoped_guard(mutex, &cd->xt_lock) {
		goodix_restore_modes(cd);
		cd->suspended = false;
	}
	enable_irq(cd->irq);

	return 0;
}

EXPORT_GPL_SIMPLE_DEV_PM_OPS(goodix_berlin_pm_ops,
			     goodix_berlin_suspend, goodix_berlin_resume);

static void goodix_berlin_power_off_act(void *data)
{
	struct goodix_berlin_core *cd = data;

	goodix_berlin_power_off(cd);
}

static ssize_t registers_read(struct file *filp, struct kobject *kobj,
			      const struct bin_attribute *bin_attr,
			      char *buf, loff_t off, size_t count)
{
	struct device *dev = kobj_to_dev(kobj);
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int error;

	error = regmap_raw_read(cd->regmap, off, buf, count);

	return error ? error : count;
}

static ssize_t registers_write(struct file *filp, struct kobject *kobj,
			       const struct bin_attribute *bin_attr,
			       char *buf, loff_t off, size_t count)
{
	struct device *dev = kobj_to_dev(kobj);
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int error;

	error = regmap_raw_write(cd->regmap, off, buf, count);

	return error ? error : count;
}

static const BIN_ATTR_ADMIN_RW(registers, 0);

static const struct bin_attribute *const goodix_berlin_bin_attrs[] = {
	&bin_attr_registers,
	NULL,
};

static const struct attribute_group goodix_berlin_attr_group = {
	.bin_attrs = goodix_berlin_bin_attrs,
};

const struct attribute_group *goodix_berlin_groups[] = {
	&goodix_berlin_attr_group,
	NULL,
};
EXPORT_SYMBOL_GPL(goodix_berlin_groups);

int goodix_berlin_probe(struct device *dev, int irq, const struct input_id *id,
			struct regmap *regmap,
			const struct goodix_berlin_ic_data *ic_data)
{
	struct goodix_berlin_core *cd;
	int error;

	if (irq <= 0) {
		dev_err(dev, "Missing interrupt number\n");
		return -EINVAL;
	}

	cd = devm_kzalloc(dev, sizeof(*cd), GFP_KERNEL);
	if (!cd)
		return -ENOMEM;

	cd->dev = dev;
	cd->regmap = regmap;
	cd->irq = irq;
	cd->ic_data = ic_data;

	cd->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(cd->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(cd->reset_gpio),
				     "Failed to request reset gpio\n");

	cd->avdd = devm_regulator_get(dev, "avdd");
	if (IS_ERR(cd->avdd))
		return dev_err_probe(dev, PTR_ERR(cd->avdd),
				     "Failed to request avdd regulator\n");

	cd->vddio = devm_regulator_get(dev, "vddio");
	if (IS_ERR(cd->vddio))
		return dev_err_probe(dev, PTR_ERR(cd->vddio),
				     "Failed to request vddio regulator\n");

	error = goodix_berlin_power_on(cd);
	if (error) {
		vermeer_ice_note("goodix(step=pwr,rc=%d); ", error);
		pr_err("K70TOUCH: goodix power_on failed rc=%d\n", error);
		dev_err(dev, "failed power on");
		return error;
	}

	error = devm_add_action_or_reset(dev, goodix_berlin_power_off_act, cd);
	if (error)
		return error;

	error = goodix_berlin_read_version(cd);
	if (error) {
		vermeer_ice_note("goodix(step=ver,rc=%d); ", error);
		pr_err("K70TOUCH: goodix read_version failed rc=%d\n", error);
		dev_err(dev, "failed to get version info");
		return error;
	}

	error = goodix_berlin_get_ic_info(cd);
	if (error) {
		vermeer_ice_note("goodix(step=ic,rc=%d); ", error);
		pr_err("K70TOUCH: goodix get_ic_info failed rc=%d\n", error);
		dev_err(dev, "invalid ic info, abort");
		return error;
	}

	/* Xiaomi Vermeer GT9916 boots in THP raw-frame mode; disable THP (0x90 0x00)
	 * and enable on-chip coordinate reporting (0x91 0x01) per stock goodix_htc_enable(0). */
	goodix_berlin_disable_thp(cd, true);

	/* Read 8-byte panel lockdown info from 0x10030 per stock goodix_ts_get_lockdown_info() */
	{
		int lrc = regmap_raw_read(cd->regmap, 0x00010030,
					  cd->lockdown_info,
					  sizeof(cd->lockdown_info));
		if (!lrc && (cd->lockdown_info[0] || cd->lockdown_info[1]))
			cd->lockdown_valid = true;
		pr_emerg("K70TOUCH: lockdown rc=%d valid=%d bytes=%*ph\n",
			 lrc, cd->lockdown_valid ? 1 : 0, 8, cd->lockdown_info);
	}

	error = goodix_berlin_input_dev_config(cd, id);
	if (error) {
		vermeer_ice_note("goodix(step=in,rc=%d); ", error);
		pr_err("K70TOUCH: goodix input_dev_config failed rc=%d\n", error);
		dev_err(dev, "failed set input device");
		return error;
	}

	mutex_init(&cd->xt_lock);
	if (vermeer_touch_modes(cd) &&
	    of_property_count_u32_elems(dev->of_node, "goodix,touch-expert-array") ==
		    ARRAY_SIZE(cd->expert) &&
	    !of_property_read_u32_array(dev->of_node, "goodix,touch-expert-array",
					cd->expert, ARRAY_SIZE(cd->expert))) {
		cd->expert_valid = true;
		for (int i = 0; i < ARRAY_SIZE(cd->expert); i++)
			if (cd->expert[i] > 7)
				cd->expert_valid = false;
	}
	error = devm_request_threaded_irq(dev, cd->irq, NULL, goodix_berlin_irq,
					  IRQF_ONESHOT, "goodix-berlin", cd);
	if (error) {
		vermeer_ice_note("goodix(step=irq,rc=%d); ", error);
		pr_err("K70TOUCH: goodix request_irq failed rc=%d\n", error);
		dev_err(dev, "request threaded irq failed: %d\n", error);
		return error;
	}

	dev_set_drvdata(dev, cd);
	cd->doze_taps = vermeer_gt9916(cd);
	if (cd->doze_taps && devm_device_init_wakeup(dev))
		dev_warn(dev, "cannot enable gesture wakeup\n");
	goodix_xiaomi_touch_init(cd);

	vermeer_ice_note("goodix(pid=%.4s,rc=0); ", cd->fw_version.patch_pid);
	pr_info("K70TOUCH: goodix probed pid=%.4s\n", cd->fw_version.patch_pid);
	dev_dbg(dev, "Goodix Berlin %s Touchscreen Controller",
		cd->fw_version.patch_pid);

	return 0;
}
EXPORT_SYMBOL_GPL(goodix_berlin_probe);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Goodix Berlin Core Touchscreen driver");
MODULE_AUTHOR("Neil Armstrong <neil.armstrong@linaro.org>");
