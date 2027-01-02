/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (C) 2020 - 2021 Goodix, Inc.
 * Copyright (C) 2023 Linaro Ltd.
 */
#ifndef GOODIX_BERLIN_INTERNAL_H
#define GOODIX_BERLIN_INTERNAL_H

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

#define GOODIX_BTN_INFO_FOD	0x152 /* 338: Xiaomi stock FOD key event */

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
	int (*command)(struct goodix_berlin_core *, u8, u8, u8, u8);
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	u64 diag_irq_ns;
#endif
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
	s32 xt_mode_cur[XT_MAX_MODES];
	s32 xt_mode_def[XT_MAX_MODES];
	u8 lockdown_info[8];
	bool lockdown_valid;

	const struct goodix_berlin_ic_data *ic_data;

	struct goodix_berlin_event event;
};

static inline void goodix_update_fod_press(struct goodix_berlin_core *cd, int pressed,
				    u16 sx, u16 sy)
{
	int prev = atomic_xchg(&cd->fod_press_status, pressed ? 1 : 0);

	if (prev != (pressed ? 1 : 0)) {
		if (cd->touch_dev)
			sysfs_notify(&cd->touch_dev->kobj, NULL, "fod_press_status");
	}
}

static inline bool vermeer_gt9916(struct goodix_berlin_core *cd)
{
	return IS_ENABLED(CONFIG_XIAOMI_VERMEER) &&
	       IS_BUILTIN(CONFIG_TOUCHSCREEN_GOODIX_BERLIN_CORE) &&
	       of_machine_is_compatible("xiaomi,vermeer") &&
	       of_device_is_compatible(cd->dev->of_node, "goodix,gt9916");
}

static inline bool vermeer_touch_modes(struct goodix_berlin_core *cd)
{
	return IS_ENABLED(CONFIG_XIAOMI_VERMEER_TOUCH_MODES) && vermeer_gt9916(cd);
}

static inline void palm_report(struct goodix_berlin_core *cd, bool palm)
{
	if (atomic_xchg(&cd->palm_data, palm) != palm && cd->touch_dev)
		sysfs_notify(&cd->touch_dev->kobj, NULL, "palm_sensor_data");
}

struct vermeer_touch_frame {
	bool fod_hit;
	u16 fod_x, fod_y, fod_w;
	u16 tap_x, tap_y;
	u8 tap_id;
};

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_TOUCHSCREEN_GOODIX_BERLIN_CORE)
void vermeer_touch_contact(struct goodix_berlin_core *cd, struct vermeer_touch_frame *frame,
			   const struct goodix_berlin_touch *t, u8 id);
void vermeer_touch_config(struct goodix_berlin_core *cd);
void vermeer_touch_init(struct goodix_berlin_core *cd);
int vermeer_touch_game(struct goodix_berlin_core *cd);
#else
static inline void vermeer_touch_contact(struct goodix_berlin_core *cd, struct vermeer_touch_frame *frame,
			   const struct goodix_berlin_touch *t, u8 id) {}
static inline void vermeer_touch_config(struct goodix_berlin_core *cd) {}
static inline void vermeer_touch_init(struct goodix_berlin_core *cd) {}
static inline int vermeer_touch_game(struct goodix_berlin_core *cd) { return -EOPNOTSUPP; }
#endif

#endif
