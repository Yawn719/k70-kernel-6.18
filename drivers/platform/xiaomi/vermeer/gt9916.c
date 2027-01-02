// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Goodix "Berlin" Touchscreen IC driver
 * Copyright (C) 2020 - 2021 Goodix, Inc.
 * Copyright (C) 2023 Linaro Ltd.
 */
#include "../../../input/touchscreen/goodix_berlin_internal.h"
#include <linux/of.h>

static struct goodix_berlin_core *g_goodix_cd;

static ssize_t fod_press_status_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct goodix_berlin_core *cd = dev_get_drvdata(dev);
	int val = atomic_read(&cd->fod_press_status);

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
		ret = cd->command(cd, 0x70, enable, 0, 6);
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
		ret = cd->command(cd, 0xc1, high, 0, 6);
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
int vermeer_touch_game(struct goodix_berlin_core *cd)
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
	return cd->command(cd, m[0] ? 0x17 : 0x18, first | (orientation << 6),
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
					ret = vermeer_touch_game(cd);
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

static int goodix_berlin_async_child(struct device *child, void *data)
{
	if (str_has_prefix(dev_name(child), "event"))
		device_enable_async_suspend(child);

	return 0;
}

static void goodix_berlin_restore_pm(void *data)
{
	device_disable_async_suspend(data);
}

static int goodix_berlin_async_input(struct device *input, void *data)
{
	if (!str_has_prefix(dev_name(input), "input"))
		return 0;

	device_enable_async_suspend(input);
	return device_for_each_child(input, NULL, goodix_berlin_async_child);
}

static void goodix_berlin_vermeer_async_pm(struct device *dev)
{
	if (!of_machine_is_compatible("xiaomi,vermeer") ||
	    !of_device_is_compatible(dev->of_node, "goodix,gt9916"))
		return;

	/*
	 * A synchronous input or evdev child would stall the PM thread
	 * waiting for the controller's reset delay. Keep parent ordering
	 * while allowing unrelated devices to resume in parallel.
	 */
	if (!device_async_suspend_enabled(dev)) {
		if (devm_add_action(dev, goodix_berlin_restore_pm, dev))
			return;
		device_enable_async_suspend(dev);
	}

	device_for_each_child(dev, NULL, goodix_berlin_async_input);
}

void vermeer_touch_init(struct goodix_berlin_core *cd)
{
	int ret;

	goodix_berlin_vermeer_async_pm(cd->dev);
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

void vermeer_touch_config(struct goodix_berlin_core *cd)
{
	struct device *dev = cd->dev;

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

	cd->input_dev->name = "goodix_ts";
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
}

void vermeer_touch_contact(struct goodix_berlin_core *cd, struct vermeer_touch_frame *frame,
			   const struct goodix_berlin_touch *t, u8 id)
{
	u16 rx = __le16_to_cpu(t->x);
	u16 ry = __le16_to_cpu(t->y);
	u16 rw = __le16_to_cpu(t->w);
	u16 sx = rx, sy = ry;
	u32 max_px = cd->props.max_x ? (cd->props.max_x / 10) : 1439;
	u32 max_py = cd->props.max_y ? (cd->props.max_y / 10) : 3199;

	if (rx > max_px || ry > max_py) {
		if (rx <= max_px * 10 + 10 && ry <= max_py * 10 + 10) {
			sx = rx / 10;
			sy = ry / 10;
		} else {
			sx = rx / 16;
			sy = ry / 16;
		}
	}
	frame->tap_x = sx;
	frame->tap_y = sy;
	frame->tap_id = sx <= max_px && sy <= max_py ? id : U8_MAX;
	/* Optical FOD sensor box: location=(596,2758) size=(248,248) center=(720,2882) */
	if (sx >= 560 && sx <= 880 && sy >= 2720 && sy <= 3040) {
		frame->fod_hit = 1;
		frame->fod_x = sx;
		frame->fod_y = sy;
		frame->fod_w = clamp_t(u16, rw ? rw : 50, 20, 100);
	}
	/* Report 10x coords to match mfp-daemon TouchMonitorThread (/10) & stock goodix_core */
	touchscreen_report_pos(cd->input_dev, &cd->props,
			       (u32)sx * 10, (u32)sy * 10, true);
	input_report_abs(cd->input_dev, ABS_MT_TOUCH_MAJOR, rw);
	if (frame->fod_hit) {
		input_report_abs(cd->input_dev, ABS_MT_WIDTH_MAJOR, frame->fod_w);
		input_report_abs(cd->input_dev, ABS_MT_WIDTH_MINOR, frame->fod_w);
	}
}
