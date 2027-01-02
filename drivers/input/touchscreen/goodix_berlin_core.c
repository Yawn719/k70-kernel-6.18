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

#include "goodix_berlin_internal.h"
#include <linux/of.h>
#include <linux/vermeer_diag.h>
#include <linux/vermeer_thermal.h>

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
	if (err)
		return err;

	for (retry = 0; retry < 15; retry++) {
		usleep_range(2000, 2200);
		err = regmap_raw_read(cd->regmap, cd->cmd_addr, rx, sizeof(rx));
		if (!err && rx[1] == 0x80)
			return 0;
	}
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
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	pr_info_ratelimited("K70Touch: ms=%lld stage=key firmware=%d key=%u last_irq_ns=%llu hold_ms=1000\n",
			    ktime_to_ms(ktime_get_boottime()), !!cd->gesture_mask, key,
			    READ_ONCE(cd->diag_irq_ns));
#endif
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
	struct vermeer_touch_frame frame = { .tap_id = U8_MAX };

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

		if (!cd->doze_taps) {
			touchscreen_report_pos(cd->input_dev, &cd->props,
					       __le16_to_cpu(t->x), __le16_to_cpu(t->y), true);
			input_report_abs(cd->input_dev, ABS_MT_TOUCH_MAJOR, __le16_to_cpu(t->w));
			continue;
		}

		vermeer_touch_contact(cd, &frame, t, id);
	}

	if (!cd->doze_taps) {
		input_mt_sync_frame(cd->input_dev);
		input_sync(cd->input_dev);
		return;
	}

	/* The HAL can write fod_press_status independently of the input key. */
	input_report_key(cd->input_dev, GOODIX_BTN_INFO_FOD, frame.fod_hit);
	if (!frame.fod_hit) {
		input_report_abs(cd->input_dev, ABS_MT_WIDTH_MAJOR, 0);
		input_report_abs(cd->input_dev, ABS_MT_WIDTH_MINOR, 0);
	}

	input_mt_sync_frame(cd->input_dev);
	input_sync(cd->input_dev);
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	if (vermeer_screen_off())
		pr_info_ratelimited("K70Touch: ms=%lld stage=sync irq=%d contacts=%d fod=%d\n",
				    ktime_to_ms(ktime_get_boottime()), from_irq, n, frame.fod_hit);
#endif
	goodix_update_fod_press(cd, frame.fod_hit, frame.fod_x, frame.fod_y);

	/* Screen-off Doze may last minutes before the first system suspend.
	 * Never turn a synthetic release during reset/suspend into a tap.
	 */
	if (!from_irq) {
		cd->tap = (struct goodix_doze_tap){};
	} else if (cd->doze_taps) {
		unsigned int key;
		u8 mask = 0;

		if (!frame.fod_hit && (!n || frame.tap_id != U8_MAX) &&
		    vermeer_screen_off() && device_may_wakeup(cd->dev))
			mask = goodix_gesture_mask(cd);

		key = goodix_track_tap(&cd->tap, mask, n, frame.tap_id, frame.tap_x, frame.tap_y, jiffies);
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
	if (vermeer_gt9916(cd))
		goodix_berlin_disable_thp(cd, false);
	if (!vermeer_touch_modes(cd))
		return;
	if (cd->high_rate && goodix_cmd(cd, 0xc1, 1, 0, 6))
		dev_warn(cd->dev, "failed to restore high report rate\n");
	if (cd->palm_enabled && goodix_cmd(cd, 0x70, 1, 0, 6))
		dev_warn(cd->dev, "failed to restore palm detection\n");
	if (cd->xt_mode_cur[0] && vermeer_touch_game(cd))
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

#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	pr_info_ratelimited("K70Touch: ms=%lld stage=latched mask=%u type=%u\n",
			    ktime_to_ms(ktime_get_boottime()), cd->gesture_mask, hdr.gesture_type);
#endif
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
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	WRITE_ONCE(cd->diag_irq_ns, ktime_get_boottime_ns());
	if (cd->gesture_mask || vermeer_screen_off())
		pr_info_ratelimited("K70Touch: ms=%lld stage=irq mask=%u pending=%d\n",
				    ktime_to_ms(ktime_get_boottime()), cd->gesture_mask,
				    cd->wake_pending);
#endif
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

	if (cd->event.hdr.status == 0) {
		if (cd->frame_data_addr)
			regmap_write(cd->regmap, cd->frame_data_addr, 0);
		goto out;
	}

	if (!goodix_berlin_checksum_valid((u8 *)&cd->event.hdr,
					  GOODIX_BERLIN_HEADER_SIZE)) {
		cd->tap.eligible = 0;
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

	input_dev->name = "Goodix Berlin Capacitive TouchScreen";
	input_dev->phys = "input/ts";

	input_dev->id = *id;

	input_set_abs_params(cd->input_dev, ABS_MT_POSITION_X,
			     0, SZ_64K - 1, 0, 0);
	input_set_abs_params(cd->input_dev, ABS_MT_POSITION_Y,
			     0, SZ_64K - 1, 0, 0);
	input_set_abs_params(cd->input_dev, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	if (cd->doze_taps)
		vermeer_touch_config(cd);
	else
		touchscreen_parse_properties(cd->input_dev, true, &cd->props);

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
	cd->doze_taps = vermeer_gt9916(cd);
	if (cd->doze_taps)
		cd->command = goodix_cmd;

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

	if (vermeer_gt9916(cd)) {
		/* Leave THP raw mode before enabling coordinate reports. */
		goodix_berlin_disable_thp(cd, true);
		if (!regmap_raw_read(cd->regmap, 0x10030, cd->lockdown_info,
				     sizeof(cd->lockdown_info)))
			cd->lockdown_valid = cd->lockdown_info[0] || cd->lockdown_info[1];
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
	if (cd->doze_taps && devm_device_init_wakeup(dev))
		dev_warn(dev, "cannot enable gesture wakeup\n");
	if (cd->doze_taps)
		vermeer_touch_init(cd);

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
