// SPDX-License-Identifier: GPL-2.0
/*
 * Redmi K70 (vermeer / SM8550) unified camera sensor driver
 * Supports OVX8000 (wide + GT9764 AF), OV16A1Q / GC16B3 (front),
 * IMX355 (ultra-wide), and GC02M1 (macro) using stock register tables.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#include <media/vermeer-sensors.h>

#include "vermeer_sensor_regs.h"

static char vcam_probe_log[512];
static size_t vcam_probe_log_len;
module_param_string(probe_log, vcam_probe_log, sizeof(vcam_probe_log), 0444);

int vermeer_cphy_variant;
EXPORT_SYMBOL_GPL(vermeer_cphy_variant);

static void vcam_log_append(const char *fmt, ...)
{
	va_list ap;

	if (vcam_probe_log_len >= sizeof(vcam_probe_log) - 2)
		return;
	va_start(ap, fmt);
	vcam_probe_log_len += vscnprintf(vcam_probe_log + vcam_probe_log_len,
					 sizeof(vcam_probe_log) - vcam_probe_log_len,
					 fmt, ap);
	va_end(ap);
}

enum vcam_type {
	VCAM_OVX8000 = 0,
	VCAM_OV16A1Q,
	VCAM_GC16B3,
	VCAM_IMX355,
	VCAM_GC02M1,
};

struct vcam_mode {
	u32 width;
	u32 height;
	u32 llpc;
	u32 fll;
	u64 pixel_rate;
	s64 link_freq;
	const struct vcam_reg *regs;
	u32 num_regs;
};

struct vcam_sensor_desc {
	enum vcam_type type;
	const char *name;
	u32 mbus_code;
	u16 id_reg;
	u8 id_reg_bytes;
	u8 id_val_bytes;
	u16 expected_id;
	u32 max_gain; /* 256 = 1.0x */
	bool has_gt9764_af;
	const struct vcam_reg *init_regs;
	u32 num_init_regs;
	const struct vcam_reg *stream_on_regs;
	u32 num_stream_on_regs;
	const struct vcam_reg *stream_off_regs;
	u32 num_stream_off_regs;
	const struct vcam_mode *modes;
	u32 num_modes;
};

static const struct vcam_mode ovx8000_modes[] = {
	{
		.width = 4096,
		.height = 3072,
		.llpc = 400,
		.fll = 6250,
		.pixel_rate = 1849780000ULL,
		.link_freq = 2698000000LL,
		.regs = ovx8000_mode_4096x3072_m1_regs,
		.num_regs = ARRAY_SIZE(ovx8000_mode_4096x3072_m1_regs),
	},
	{
		.width = 4096,
		.height = 2304,
		.llpc = 400,
		.fll = 6250,
		.pixel_rate = 1849780000ULL,
		.link_freq = 2698000000LL,
		.regs = ovx8000_mode_4096x2304_m3_regs,
		.num_regs = ARRAY_SIZE(ovx8000_mode_4096x2304_m3_regs),
	},
	{
		.width = 2880,
		.height = 2160,
		.llpc = 400,
		.fll = 6250,
		.pixel_rate = 1849780000ULL,
		.link_freq = 2698000000LL,
		.regs = ovx8000_mode_2880x2160_m15_regs,
		.num_regs = ARRAY_SIZE(ovx8000_mode_2880x2160_m15_regs),
	},
	{
		.width = 1920,
		.height = 1080,
		.llpc = 237,
		.fll = 1318,
		.pixel_rate = 1849780000ULL,
		.link_freq = 2698000000LL,
		.regs = ovx8000_mode_1920x1080_m17_regs,
		.num_regs = ARRAY_SIZE(ovx8000_mode_1920x1080_m17_regs),
	},
};

static const struct vcam_mode ov16a1q_modes[] = {
	{
		.width = 2304,
		.height = 1728,
		.llpc = 900,
		.fll = 3702,
		.pixel_rate = 556800000ULL,
		.link_freq = 696000000LL,
		.regs = ov16a1q_mode_2304x1728_m1_regs,
		.num_regs = ARRAY_SIZE(ov16a1q_mode_2304x1728_m1_regs),
	},
	{
		.width = 4608,
		.height = 3456,
		.llpc = 900,
		.fll = 3702,
		.pixel_rate = 556800000ULL,
		.link_freq = 696000000LL,
		.regs = ov16a1q_mode_4608x3456_m0_regs,
		.num_regs = ARRAY_SIZE(ov16a1q_mode_4608x3456_m0_regs),
	},
	{
		.width = 2304,
		.height = 1296,
		.llpc = 900,
		.fll = 3702,
		.pixel_rate = 556800000ULL,
		.link_freq = 696000000LL,
		.regs = ov16a1q_mode_2304x1296_m2_regs,
		.num_regs = ARRAY_SIZE(ov16a1q_mode_2304x1296_m2_regs),
	},
};

static const struct vcam_mode gc16b3_modes[] = {
	{
		.width = 2304,
		.height = 1728,
		.llpc = 3676,
		.fll = 1832,
		.pixel_rate = 144960000ULL,
		.link_freq = 362400000LL,
		.regs = gc16b3_mode_2304x1728_m1_regs,
		.num_regs = ARRAY_SIZE(gc16b3_mode_2304x1728_m1_regs),
	},
	{
		.width = 4608,
		.height = 3456,
		.llpc = 3676,
		.fll = 1832,
		.pixel_rate = 144960000ULL,
		.link_freq = 362400000LL,
		.regs = gc16b3_mode_4608x3456_m0_regs,
		.num_regs = ARRAY_SIZE(gc16b3_mode_4608x3456_m0_regs),
	},
	{
		.width = 2304,
		.height = 1296,
		.llpc = 3676,
		.fll = 1832,
		.pixel_rate = 144960000ULL,
		.link_freq = 362400000LL,
		.regs = gc16b3_mode_2304x1296_m2_regs,
		.num_regs = ARRAY_SIZE(gc16b3_mode_2304x1296_m2_regs),
	},
};

static const struct vcam_mode imx355_modes[] = {
	{
		.width = 3280,
		.height = 2464,
		.llpc = 3672,
		.fll = 2614,
		.pixel_rate = 288000000ULL,
		.link_freq = 360000000LL,
		.regs = imx355_mode_3280x2464_m0_regs,
		.num_regs = ARRAY_SIZE(imx355_mode_3280x2464_m0_regs),
	},
	{
		.width = 3280,
		.height = 1848,
		.llpc = 3672,
		.fll = 2612,
		.pixel_rate = 288000000ULL,
		.link_freq = 360000000LL,
		.regs = imx355_mode_3280x1848_m1_regs,
		.num_regs = ARRAY_SIZE(imx355_mode_3280x1848_m1_regs),
	},
	{
		.width = 1640,
		.height = 928,
		.llpc = 1836,
		.fll = 2612,
		.pixel_rate = 288000000ULL,
		.link_freq = 360000000LL,
		.regs = imx355_mode_1640x928_m2_regs,
		.num_regs = ARRAY_SIZE(imx355_mode_1640x928_m2_regs),
	},
};

static const struct vcam_mode gc02m1_modes[] = {
	{
		.width = 1600,
		.height = 1200,
		.llpc = 2192,
		.fll = 1268,
		.pixel_rate = 67200000ULL,
		.link_freq = 336000000LL,
		.regs = gc02m1_mode_1600x1200_m0_regs,
		.num_regs = ARRAY_SIZE(gc02m1_mode_1600x1200_m0_regs),
	},
};

static const struct vcam_sensor_desc desc_ovx8000 = {
	.type = VCAM_OVX8000,
	.name = "ovx8000",
	.mbus_code = MEDIA_BUS_FMT_SBGGR10_1X10,
	.id_reg = 0x300a,
	.id_reg_bytes = 2,
	.id_val_bytes = 2,
	.expected_id = 0x5650,
	.max_gain = 16128, /* 63x */
	.has_gt9764_af = true,
	.init_regs = ovx8000_init_regs,
	.num_init_regs = ARRAY_SIZE(ovx8000_init_regs),
	.stream_on_regs = ovx8000_stream_on_regs,
	.num_stream_on_regs = ARRAY_SIZE(ovx8000_stream_on_regs),
	.stream_off_regs = ovx8000_stream_off_regs,
	.num_stream_off_regs = ARRAY_SIZE(ovx8000_stream_off_regs),
	.modes = ovx8000_modes,
	.num_modes = ARRAY_SIZE(ovx8000_modes),
};

static const struct vcam_sensor_desc desc_ov16a1q = {
	.type = VCAM_OV16A1Q,
	.name = "ov16a1q",
	.mbus_code = MEDIA_BUS_FMT_SRGGB10_1X10,
	.id_reg = 0x300a,
	.id_reg_bytes = 2,
	.id_val_bytes = 2,
	.expected_id = 0x5616,
	.max_gain = 3968, /* 15.5x */
	.init_regs = ov16a1q_init_regs,
	.num_init_regs = ARRAY_SIZE(ov16a1q_init_regs),
	.stream_on_regs = ov16a1q_stream_on_regs,
	.num_stream_on_regs = ARRAY_SIZE(ov16a1q_stream_on_regs),
	.stream_off_regs = ov16a1q_stream_off_regs,
	.num_stream_off_regs = ARRAY_SIZE(ov16a1q_stream_off_regs),
	.modes = ov16a1q_modes,
	.num_modes = ARRAY_SIZE(ov16a1q_modes),
};

static const struct vcam_sensor_desc desc_gc16b3 = {
	.type = VCAM_GC16B3,
	.name = "gc16b3",
	.mbus_code = MEDIA_BUS_FMT_SRGGB10_1X10,
	.id_reg = 0x03f0,
	.id_reg_bytes = 2,
	.id_val_bytes = 2,
	.expected_id = 0x16b3,
	.max_gain = 4096, /* 16x */
	.init_regs = gc16b3_init_regs,
	.num_init_regs = ARRAY_SIZE(gc16b3_init_regs),
	.stream_on_regs = gc16b3_stream_on_regs,
	.num_stream_on_regs = ARRAY_SIZE(gc16b3_stream_on_regs),
	.stream_off_regs = gc16b3_stream_off_regs,
	.num_stream_off_regs = ARRAY_SIZE(gc16b3_stream_off_regs),
	.modes = gc16b3_modes,
	.num_modes = ARRAY_SIZE(gc16b3_modes),
};

static const struct vcam_sensor_desc desc_imx355 = {
	.type = VCAM_IMX355,
	.name = "imx355",
	.mbus_code = MEDIA_BUS_FMT_SBGGR10_1X10,
	.id_reg = 0x0016,
	.id_reg_bytes = 2,
	.id_val_bytes = 2,
	.expected_id = 0x0355,
	.max_gain = 4096, /* 16x */
	.init_regs = imx355_init_regs,
	.num_init_regs = ARRAY_SIZE(imx355_init_regs),
	.stream_on_regs = imx355_stream_on_regs,
	.num_stream_on_regs = ARRAY_SIZE(imx355_stream_on_regs),
	.stream_off_regs = imx355_stream_off_regs,
	.num_stream_off_regs = ARRAY_SIZE(imx355_stream_off_regs),
	.modes = imx355_modes,
	.num_modes = ARRAY_SIZE(imx355_modes),
};

static const struct vcam_sensor_desc desc_gc02m1 = {
	.type = VCAM_GC02M1,
	.name = "gc02m1",
	.mbus_code = MEDIA_BUS_FMT_SBGGR10_1X10,
	.id_reg = 0x00f0,
	.id_reg_bytes = 1,
	.id_val_bytes = 2,
	.expected_id = 0x02e0,
	.max_gain = 3072, /* 12x */
	.init_regs = gc02m1_init_regs,
	.num_init_regs = ARRAY_SIZE(gc02m1_init_regs),
	.stream_on_regs = gc02m1_stream_on_regs,
	.num_stream_on_regs = ARRAY_SIZE(gc02m1_stream_on_regs),
	.stream_off_regs = gc02m1_stream_off_regs,
	.num_stream_off_regs = ARRAY_SIZE(gc02m1_stream_off_regs),
	.modes = gc02m1_modes,
	.num_modes = ARRAY_SIZE(gc02m1_modes),
};

struct vcam_dev {
	struct i2c_client *client;
	const struct vcam_sensor_desc *desc;
	const struct vcam_mode *cur_mode;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct mutex lock;

	struct clk *xclk;
	u32 xclk_freq;
	struct gpio_desc *reset_gpio;
	struct regulator *vcustom1;
	struct regulator *vana;
	struct regulator *vio;
	struct regulator *vdig;
	struct regulator *vaf;

	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *link_freq_ctrl;
	struct v4l2_ctrl *pixel_rate_ctrl;
	struct v4l2_ctrl *hblank_ctrl;
	struct v4l2_ctrl *vblank_ctrl;
	struct v4l2_ctrl *exposure_ctrl;
	struct v4l2_ctrl *gain_ctrl;
	struct v4l2_ctrl *focus_ctrl;
	s64 link_freq_menu[4];

	bool powered;
	bool streaming;
	bool af_ready;
};

static inline struct vcam_dev *sd_to_vcam(struct v4l2_subdev *sd)
{
	return container_of(sd, struct vcam_dev, sd);
}

static int vcam_write_reg(struct i2c_client *client, u16 addr, u16 val,
			  u8 addr_bytes, u8 data_bytes)
{
	u8 buf[4];
	int idx = 0;
	struct i2c_msg msg;
	int ret;

	if (addr_bytes == 2) {
		buf[idx++] = (addr >> 8) & 0xff;
		buf[idx++] = addr & 0xff;
	} else {
		buf[idx++] = addr & 0xff;
	}

	if (data_bytes == 2) {
		buf[idx++] = (val >> 8) & 0xff;
		buf[idx++] = val & 0xff;
	} else {
		buf[idx++] = val & 0xff;
	}

	msg.addr = client->addr;
	msg.flags = 0;
	msg.len = idx;
	msg.buf = buf;

	ret = i2c_transfer(client->adapter, &msg, 1);
	if (ret != 1) {
		dev_err(&client->dev, "i2c write 0x%04x=0x%04x failed: %d\n",
			addr, val, ret);
		return ret < 0 ? ret : -EIO;
	}
	return 0;
}

static int vcam_read_reg(struct i2c_client *client, u16 addr,
			 u8 addr_bytes, u8 data_bytes, u16 *val)
{
	u8 abuf[2], dbuf[2] = { 0, 0 };
	struct i2c_msg msgs[2];
	int ret;

	if (addr_bytes == 2) {
		abuf[0] = (addr >> 8) & 0xff;
		abuf[1] = addr & 0xff;
	} else {
		abuf[0] = addr & 0xff;
	}

	msgs[0].addr = client->addr;
	msgs[0].flags = 0;
	msgs[0].len = addr_bytes;
	msgs[0].buf = abuf;

	msgs[1].addr = client->addr;
	msgs[1].flags = I2C_M_RD;
	msgs[1].len = data_bytes;
	msgs[1].buf = dbuf;

	ret = i2c_transfer(client->adapter, msgs, 2);
	if (ret != 2)
		return ret < 0 ? ret : -EIO;

	if (data_bytes == 2)
		*val = ((u16)dbuf[0] << 8) | dbuf[1];
	else
		*val = dbuf[0];

	return 0;
}

static int vcam_write_regs(struct i2c_client *client,
			   const struct vcam_reg *regs, u32 count)
{
	u32 i;
	int ret;

	for (i = 0; i < count; i++) {
		const struct vcam_reg *r = &regs[i];

		ret = vcam_write_reg(client, r->addr, r->val,
				     r->addr_bytes, r->data_bytes);
		if (ret)
			return ret;

		if (r->delay_us) {
			usleep_range(r->delay_us, r->delay_us + 200);
		} else if (r->addr == 0x0103 && r->addr_bytes == 2 &&
			   r->val == 1) {
			usleep_range(5000, 6000);
		}
	}
	return 0;
}

/* GT9764 VCM autofocus driver (7-bit I2C addr 0x0c on OVX8000 CCI bus) */
#define GT9764_I2C_ADDR 0x0c

static int gt9764_write_bytes(struct i2c_adapter *adap, const u8 *buf, int len)
{
	struct i2c_msg msg = {
		.addr = GT9764_I2C_ADDR,
		.flags = 0,
		.len = len,
		.buf = (u8 *)buf,
	};
	int ret = i2c_transfer(adap, &msg, 1);

	return (ret == 1) ? 0 : (ret < 0 ? ret : -EIO);
}

static void gt9764_init(struct vcam_dev *vcam)
{
	static const u8 seq1[][2] = {
		{ 0x02, 0x02 },
		{ 0x02, 0x00 },
	};
	static const u8 seq2[][2] = {
		{ 0x02, 0x02 },
		{ 0x06, 0xc0 },
		{ 0x07, 0x65 },
		{ 0x08, 0x23 },
	};
	int i;

	if (!vcam->desc->has_gt9764_af || !vcam->vaf)
		return;

	for (i = 0; i < ARRAY_SIZE(seq1); i++) {
		if (gt9764_write_bytes(vcam->client->adapter, seq1[i], 2))
			return;
	}
	usleep_range(1000, 1500);
	for (i = 0; i < ARRAY_SIZE(seq2); i++) {
		if (gt9764_write_bytes(vcam->client->adapter, seq2[i], 2))
			return;
	}
	vcam->af_ready = true;
}

static int gt9764_set_pos(struct vcam_dev *vcam, u32 pos)
{
	u8 buf[3];

	if (!vcam->af_ready)
		return 0;
	if (pos > 1023)
		pos = 1023;
	buf[0] = 0x03;
	buf[1] = (pos >> 8) & 0x03;
	buf[2] = pos & 0xff;
	return gt9764_write_bytes(vcam->client->adapter, buf, 3);
}

static void gt9764_sleep(struct vcam_dev *vcam)
{
	static const u8 sleep_cmd[2] = { 0x02, 0x01 };

	if (!vcam->af_ready)
		return;
	gt9764_write_bytes(vcam->client->adapter, sleep_cmd, 2);
	vcam->af_ready = false;
}

static int vcam_reg_enable(struct regulator *reg)
{
	return reg ? regulator_enable(reg) : 0;
}

static void vcam_reg_disable(struct regulator *reg)
{
	if (reg)
		regulator_disable(reg);
}

static int vcam_power_on(struct vcam_dev *vcam)
{
	struct device *dev = &vcam->client->dev;
	int ret;

	if (vcam->powered)
		return 0;

	if (pm_runtime_enabled(dev)) {
		ret = pm_runtime_resume_and_get(dev);
		if (ret < 0)
			return ret;
	}

	/* Assert reset (physical LOW via GPIO_ACTIVE_LOW) */
	if (vcam->reset_gpio)
		gpiod_set_value_cansleep(vcam->reset_gpio, 1);
	usleep_range(1000, 1500);

	switch (vcam->desc->type) {
	case VCAM_OVX8000:
		ret = vcam_reg_enable(vcam->vcustom1);
		if (ret)
			goto err_off;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vana);
		if (ret)
			goto err_vcustom1;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vio);
		if (ret)
			goto err_vana;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vdig);
		if (ret)
			goto err_vio;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vaf);
		if (ret)
			dev_warn(dev, "vaf enable failed: %d\n", ret);
		ret = clk_set_rate(vcam->xclk, vcam->xclk_freq);
		if (ret)
			dev_warn(dev, "xclk set_rate %u failed: %d\n",
				 vcam->xclk_freq, ret);
		ret = clk_prepare_enable(vcam->xclk);
		if (ret)
			goto err_vdig;
		usleep_range(1000, 1500);
		if (vcam->reset_gpio)
			gpiod_set_value_cansleep(vcam->reset_gpio, 0);
		usleep_range(5000, 6000);
		break;

	case VCAM_OV16A1Q:
	case VCAM_GC16B3:
		ret = vcam_reg_enable(vcam->vana);
		if (ret)
			goto err_off;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vdig);
		if (ret)
			goto err_vana;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vio);
		if (ret)
			goto err_vdig_only;
		usleep_range(1000, 1500);
		clk_set_rate(vcam->xclk, vcam->xclk_freq);
		ret = clk_prepare_enable(vcam->xclk);
		if (ret)
			goto err_vio_only;
		usleep_range(1000, 1500);
		if (vcam->reset_gpio)
			gpiod_set_value_cansleep(vcam->reset_gpio, 0);
		usleep_range(5000, 6000);
		break;

	case VCAM_IMX355:
		ret = vcam_reg_enable(vcam->vio);
		if (ret)
			goto err_off;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vana);
		if (ret)
			goto err_imx_vio;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vdig);
		if (ret)
			goto err_imx_vana;
		usleep_range(5000, 6000);
		if (vcam->reset_gpio)
			gpiod_set_value_cansleep(vcam->reset_gpio, 0);
		clk_set_rate(vcam->xclk, vcam->xclk_freq);
		ret = clk_prepare_enable(vcam->xclk);
		if (ret)
			goto err_imx_vdig;
		usleep_range(8000, 9000);
		break;

	case VCAM_GC02M1:
		ret = vcam_reg_enable(vcam->vio);
		if (ret)
			goto err_off;
		usleep_range(1000, 1500);
		ret = vcam_reg_enable(vcam->vana);
		if (ret)
			goto err_imx_vio;
		usleep_range(1000, 1500);
		clk_set_rate(vcam->xclk, vcam->xclk_freq);
		ret = clk_prepare_enable(vcam->xclk);
		if (ret)
			goto err_imx_vana;
		usleep_range(1000, 1500);
		if (vcam->reset_gpio)
			gpiod_set_value_cansleep(vcam->reset_gpio, 0);
		usleep_range(5000, 6000);
		break;
	}

	vcam->powered = true;
	return 0;

err_imx_vdig:
	vcam_reg_disable(vcam->vdig);
err_imx_vana:
	vcam_reg_disable(vcam->vana);
err_imx_vio:
	vcam_reg_disable(vcam->vio);
	goto err_off;

err_vio_only:
	vcam_reg_disable(vcam->vio);
err_vdig_only:
	vcam_reg_disable(vcam->vdig);
	goto err_vana;

err_vdig:
	vcam_reg_disable(vcam->vaf);
	vcam_reg_disable(vcam->vdig);
err_vio:
	vcam_reg_disable(vcam->vio);
err_vana:
	vcam_reg_disable(vcam->vana);
err_vcustom1:
	vcam_reg_disable(vcam->vcustom1);
err_off:
	if (vcam->reset_gpio)
		gpiod_set_value_cansleep(vcam->reset_gpio, 1);
	if (pm_runtime_enabled(dev))
		pm_runtime_put_sync(dev);
	return ret;
}

static void vcam_power_off(struct vcam_dev *vcam)
{
	struct device *dev = &vcam->client->dev;

	if (!vcam->powered)
		return;

	gt9764_sleep(vcam);

	if (vcam->reset_gpio)
		gpiod_set_value_cansleep(vcam->reset_gpio, 1);
	usleep_range(1000, 1500);
	clk_disable_unprepare(vcam->xclk);
	usleep_range(1000, 1500);

	vcam_reg_disable(vcam->vaf);
	vcam_reg_disable(vcam->vdig);
	vcam_reg_disable(vcam->vio);
	vcam_reg_disable(vcam->vana);
	vcam_reg_disable(vcam->vcustom1);

	vcam->powered = false;
	if (pm_runtime_enabled(dev))
		pm_runtime_put_sync(dev);
}

static int vcam_apply_exp_gain(struct vcam_dev *vcam, u32 exp, u32 gain,
			       u32 vblank)
{
	struct i2c_client *client = vcam->client;
	const struct vcam_mode *m = vcam->cur_mode;
	u32 fll = m->height + vblank;
	int ret = 0;

	if (fll < m->fll)
		fll = m->fll;
	if (exp + 16 > fll)
		fll = exp + 16;
	if (fll > 0xfffe)
		fll = 0xfffe;
	if (exp > fll - 16)
		exp = fll - 16;
	if (exp < 4)
		exp = 4;

	switch (vcam->desc->type) {
	case VCAM_OVX8000:
	case VCAM_OV16A1Q:
		if (gain < 0x100)
			gain = 0x100;
		if (gain > vcam->desc->max_gain)
			gain = vcam->desc->max_gain;
		ret |= vcam_write_reg(client, 0x3208, 0x00, 2, 1);
		ret |= vcam_write_reg(client, 0x380e, (fll >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x380f, fll & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x3500, (exp >> 16) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x3501, (exp >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x3502, exp & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x3508, (gain >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x3509, gain & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x3208, 0x10, 2, 1);
		ret |= vcam_write_reg(client, 0x3208, 0xa0, 2, 1);
		break;

	case VCAM_GC16B3: {
		u32 g = clamp_t(u32, gain >> 2, 64, 1024); /* 64 = 1x */
		ret |= vcam_write_reg(client, 0x0340, (fll >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0341, fll & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0202, (exp >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0203, exp & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0204, (g >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0205, g & 0xff, 2, 1);
		break;
	}

	case VCAM_IMX355: {
		/* Sony formula: reg = 1024 - 1024 / linear_gain (gain=256 is 1x) */
		u32 g = clamp_t(u32, gain, 256, 4096);
		u32 sreg = 1024 - (1024U * 256U) / g;

		if (sreg > 960)
			sreg = 960;
		ret |= vcam_write_reg(client, 0x0104, 0x01, 2, 1);
		ret |= vcam_write_reg(client, 0x0340, (fll >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0341, fll & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0202, (exp >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0203, exp & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0204, (sreg >> 8) & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0205, sreg & 0xff, 2, 1);
		ret |= vcam_write_reg(client, 0x0104, 0x00, 2, 1);
		break;
	}

	case VCAM_GC02M1: {
		static const u16 gc_gain_steps[16] = {
			256, 320, 384, 448, 512, 640, 768, 896,
			1024, 1280, 1536, 1792, 2048, 2560, 3072, 3584,
		};
		u32 idx = 0, dgain;

		while (idx < 15 && gain >= gc_gain_steps[idx + 1])
			idx++;
		dgain = (gain * 1024U) / gc_gain_steps[idx];
		dgain = clamp_t(u32, dgain, 1024, 4095);
		ret |= vcam_write_reg(client, 0xfe, 0x00, 1, 1);
		ret |= vcam_write_reg(client, 0x41, (fll >> 8) & 0x3f, 1, 1);
		ret |= vcam_write_reg(client, 0x42, fll & 0xff, 1, 1);
		ret |= vcam_write_reg(client, 0x03, (exp >> 8) & 0x3f, 1, 1);
		ret |= vcam_write_reg(client, 0x04, exp & 0xff, 1, 1);
		ret |= vcam_write_reg(client, 0xb6, idx, 1, 1);
		ret |= vcam_write_reg(client, 0xb1, (dgain >> 8) & 0x0f, 1, 1);
		ret |= vcam_write_reg(client, 0xb2, dgain & 0xfc, 1, 1);
		break;
	}
	}

	return ret;
}

static int vcam_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct vcam_dev *vcam = container_of(ctrl->handler, struct vcam_dev,
					     ctrl_handler);

	if (ctrl->id == V4L2_CID_FOCUS_ABSOLUTE && ctrl->val >= 900 && ctrl->val <= 920) {
		WRITE_ONCE(vermeer_cphy_variant, ctrl->val - 900);
		pr_emerg("K70CAM: set vermeer_cphy_variant=%d\n", ctrl->val - 900);
		return 0;
	}

	if (!vcam->powered)
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_EXPOSURE:
	case V4L2_CID_ANALOGUE_GAIN:
	case V4L2_CID_VBLANK:
		return vcam_apply_exp_gain(vcam,
					   vcam->exposure_ctrl->val,
					   vcam->gain_ctrl->val,
					   vcam->vblank_ctrl->val);
	case V4L2_CID_FOCUS_ABSOLUTE:
		return gt9764_set_pos(vcam, ctrl->val);
	default:
		return -EINVAL;
	}
}

static const struct v4l2_ctrl_ops vcam_ctrl_ops = {
	.s_ctrl = vcam_s_ctrl,
};

static int vcam_enum_mbus_code(struct v4l2_subdev *sd,
			       struct v4l2_subdev_state *sd_state,
			       struct v4l2_subdev_mbus_code_enum *code)
{
	struct vcam_dev *vcam = sd_to_vcam(sd);

	if (code->index > 0)
		return -EINVAL;
	code->code = vcam->desc->mbus_code;
	return 0;
}

static int vcam_enum_frame_size(struct v4l2_subdev *sd,
				struct v4l2_subdev_state *sd_state,
				struct v4l2_subdev_frame_size_enum *fse)
{
	struct vcam_dev *vcam = sd_to_vcam(sd);

	if (fse->code != vcam->desc->mbus_code ||
	    fse->index >= vcam->desc->num_modes)
		return -EINVAL;

	fse->min_width = vcam->desc->modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = vcam->desc->modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static void vcam_fill_fmt(struct vcam_dev *vcam, const struct vcam_mode *mode,
			  struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = vcam->desc->mbus_code;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
}

static const struct vcam_mode *vcam_find_mode(struct vcam_dev *vcam,
					      u32 width, u32 height)
{
	const struct vcam_mode *best = &vcam->desc->modes[0];
	u32 best_diff = U32_MAX;
	u32 i;

	for (i = 0; i < vcam->desc->num_modes; i++) {
		const struct vcam_mode *m = &vcam->desc->modes[i];
		u32 dw = abs((int)m->width - (int)width);
		u32 dh = abs((int)m->height - (int)height);
		u32 diff = dw + dh;

		if (diff < best_diff) {
			best_diff = diff;
			best = m;
		}
	}
	return best;
}

static int vcam_get_fmt(struct v4l2_subdev *sd,
			struct v4l2_subdev_state *sd_state,
			struct v4l2_subdev_format *fmt)
{
	struct vcam_dev *vcam = sd_to_vcam(sd);

	mutex_lock(&vcam->lock);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY)
		fmt->format = *v4l2_subdev_state_get_format(sd_state, fmt->pad);
	else
		vcam_fill_fmt(vcam, vcam->cur_mode, &fmt->format);
	mutex_unlock(&vcam->lock);
	return 0;
}

static int vcam_set_fmt(struct v4l2_subdev *sd,
			struct v4l2_subdev_state *sd_state,
			struct v4l2_subdev_format *fmt)
{
	struct vcam_dev *vcam = sd_to_vcam(sd);
	const struct vcam_mode *mode;

	mutex_lock(&vcam->lock);
	mode = vcam_find_mode(vcam, fmt->format.width, fmt->format.height);
	vcam_fill_fmt(vcam, mode, &fmt->format);

	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
		*v4l2_subdev_state_get_format(sd_state, fmt->pad) = fmt->format;
	} else if (!vcam->streaming) {
		u32 idx = mode - vcam->desc->modes;
		s32 vblank = (mode->fll > mode->height) ?
			     (mode->fll - mode->height) : 16;
		s32 hblank = (mode->llpc > mode->width) ?
			     (mode->llpc - mode->width) : 16;

		vcam->cur_mode = mode;
		__v4l2_ctrl_s_ctrl(vcam->link_freq_ctrl, idx);
		__v4l2_ctrl_s_ctrl_int64(vcam->pixel_rate_ctrl, mode->pixel_rate);
		__v4l2_ctrl_modify_range(vcam->hblank_ctrl, hblank, hblank, 1, hblank);
		__v4l2_ctrl_modify_range(vcam->vblank_ctrl, vblank,
					 max_t(s32, vblank, 65500 - mode->height),
					 1, vblank);
		__v4l2_ctrl_s_ctrl(vcam->vblank_ctrl, vblank);
	}
	mutex_unlock(&vcam->lock);
	return 0;
}

static int vcam_get_selection(struct v4l2_subdev *sd,
			      struct v4l2_subdev_state *sd_state,
			      struct v4l2_subdev_selection *sel)
{
	struct vcam_dev *vcam = sd_to_vcam(sd);

	if (sel->target != V4L2_SEL_TGT_CROP &&
	    sel->target != V4L2_SEL_TGT_CROP_DEFAULT &&
	    sel->target != V4L2_SEL_TGT_CROP_BOUNDS &&
	    sel->target != V4L2_SEL_TGT_NATIVE_SIZE)
		return -EINVAL;

	sel->r.left = 0;
	sel->r.top = 0;
	sel->r.width = vcam->cur_mode->width;
	sel->r.height = vcam->cur_mode->height;
	return 0;
}

static void vcam_dump_hw_diag(struct vcam_dev *vcam)
{
	struct i2c_client *client = vcam->client;
	static const int gpios[] = {66, 74, 75, 100, 101, 102, 103, 110, 111, 112, 113, 114, 115, 117, 118, 119, 120, 126};
	void __iomem *tlmm;
	char buf[256];
	int pos = 0, i;
	u16 a, id = 0;

	pr_emerg("K70CAM: diag %s xclk=%lu vio=%d/%d vana=%d/%d vdig=%d/%d vc1=%d/%d\n",
		 vcam->desc->name, clk_get_rate(vcam->xclk),
		 vcam->vio ? regulator_is_enabled(vcam->vio) : -1,
		 vcam->vio ? regulator_get_voltage(vcam->vio) : -1,
		 vcam->vana ? regulator_is_enabled(vcam->vana) : -1,
		 vcam->vana ? regulator_get_voltage(vcam->vana) : -1,
		 vcam->vdig ? regulator_is_enabled(vcam->vdig) : -1,
		 vcam->vdig ? regulator_get_voltage(vcam->vdig) : -1,
		 vcam->vcustom1 ? regulator_is_enabled(vcam->vcustom1) : -1,
		 vcam->vcustom1 ? regulator_get_voltage(vcam->vcustom1) : -1);

	tlmm = ioremap(0x0f100000, 0x90000);
	if (tlmm) {
		for (i = 0; i < ARRAY_SIZE(gpios); i++) {
			u32 cfg = readl(tlmm + gpios[i] * 0x1000);
			u32 io  = readl(tlmm + gpios[i] * 0x1000 + 4);
			pos += scnprintf(buf + pos, sizeof(buf) - pos, "g%d=%x/%x ", gpios[i], cfg, io);
			if (pos > 160 || i == ARRAY_SIZE(gpios) - 1) {
				pr_emerg("K70CAM: tlmm %s\n", buf);
				pos = 0;
			}
		}
		iounmap(tlmm);
	}

	/* Scan bus with current reset=0 (phys HIGH) */
	pos = 0;
	buf[0] = 0;
	for (a = 0x08; a <= 0x77; a++) {
		u8 d = 0;
		struct i2c_msg m = { .addr = a, .flags = I2C_M_RD, .len = 1, .buf = &d };
		if (i2c_transfer(client->adapter, &m, 1) == 1)
			pos += scnprintf(buf + pos, sizeof(buf) - pos, "0x%02x ", a);
	}
	pr_emerg("K70CAM: %s scan(rst_high): [%s]\n", vcam->desc->name, buf);

	/* Also test inverted reset (phys LOW) just in case */
	if (vcam->reset_gpio) {
		gpiod_set_value_cansleep(vcam->reset_gpio, 1);
		usleep_range(5000, 6000);
		if (!vcam_read_reg(client, vcam->desc->id_reg, vcam->desc->id_reg_bytes,
				   vcam->desc->id_val_bytes, &id))
			pr_emerg("K70CAM: %s INVERTED RESET WORKED! id=0x%04x\n",
				 vcam->desc->name, id);
		gpiod_set_value_cansleep(vcam->reset_gpio, 0);
	}
}

static int vcam_s_stream(struct v4l2_subdev *sd, int enable)
{
	struct vcam_dev *vcam = sd_to_vcam(sd);
	struct i2c_client *client = vcam->client;
	int ret = 0;

	mutex_lock(&vcam->lock);
	if (enable == vcam->streaming)
		goto out;

	if (enable) {
		ret = vcam_power_on(vcam);
		if (ret) {
			pr_emerg("K70CAM: %s s_stream power_on FAIL=%d\n",
				 vcam->desc->name, ret);
			goto out;
		}

		ret = vcam_write_regs(client, vcam->desc->init_regs,
				      vcam->desc->num_init_regs);
		if (ret) {
			pr_emerg("K70CAM: %s init_regs FAIL=%d\n",
				 vcam->desc->name, ret);
			vcam_dump_hw_diag(vcam);
			dev_err(&client->dev, "%s: init_regs failed: %d\n",
				vcam->desc->name, ret);
			vcam_power_off(vcam);
			goto out;
		}

		ret = vcam_write_regs(client, vcam->cur_mode->regs,
				      vcam->cur_mode->num_regs);
		if (ret) {
			pr_emerg("K70CAM: %s mode %ux%u FAIL=%d\n",
				 vcam->desc->name, vcam->cur_mode->width,
				 vcam->cur_mode->height, ret);
			dev_err(&client->dev, "%s: mode %ux%u failed: %d\n",
				vcam->desc->name, vcam->cur_mode->width,
				vcam->cur_mode->height, ret);
			vcam_power_off(vcam);
			goto out;
		}

		/* Disable VC=1 PDAF stream on OVX8000 4096x3072 (match m0/m17 single-VC) */
		if (vcam->desc->type == VCAM_OVX8000 && vcam->cur_mode->width == 4096) {
			static const struct vcam_reg ovx_no_pdaf[] = {
				{ 0x4509, 0x05, 0, 2, 1 },
				{ 0x450d, 0x30, 0, 2, 1 },
				{ 0x4510, 0x00, 0, 2, 1 },
				{ 0x45c0, 0x80, 0, 2, 1 },
				{ 0x45c1, 0x00, 0, 2, 1 },
				{ 0x45c2, 0x02, 0, 2, 1 },
				{ 0x45c3, 0x00, 0, 2, 1 },
				{ 0x45c5, 0x00, 0, 2, 1 },
				{ 0x45dd, 0x00, 0, 2, 1 },
				{ 0x4643, 0x08, 0, 2, 1 },
			};
			vcam_write_regs(client, ovx_no_pdaf, ARRAY_SIZE(ovx_no_pdaf));
		}

		gt9764_init(vcam);

		ret = __v4l2_ctrl_handler_setup(&vcam->ctrl_handler);
		if (ret)
			dev_warn(&client->dev, "%s: ctrl setup warn: %d\n",
				 vcam->desc->name, ret);

		ret = vcam_write_regs(client, vcam->desc->stream_on_regs,
				      vcam->desc->num_stream_on_regs);
		if (ret) {
			pr_emerg("K70CAM: %s stream_on FAIL=%d\n",
				 vcam->desc->name, ret);
			dev_err(&client->dev, "%s: stream_on failed: %d\n",
				vcam->desc->name, ret);
			vcam_power_off(vcam);
			goto out;
		}

		vcam->streaming = true;
		pr_emerg("K70CAM: %s streaming ON (%ux%u af=%d)\n",
			 vcam->desc->name, vcam->cur_mode->width,
			 vcam->cur_mode->height, vcam->af_ready);
		dev_info(&client->dev, "%s: streaming ON (%ux%u)\n",
			 vcam->desc->name, vcam->cur_mode->width,
			 vcam->cur_mode->height);
	} else {
		if (vcam->desc->type == VCAM_OVX8000) {
			u16 r100 = 0, r4813 = 0, r4837 = 0, r3501 = 0, r380e = 0, r3808 = 0, r380a = 0;

			vcam_read_reg(client, 0x0100, 2, 1, &r100);
			vcam_read_reg(client, 0x4813, 2, 1, &r4813);
			vcam_read_reg(client, 0x4837, 2, 1, &r4837);
			vcam_read_reg(client, 0x3501, 2, 2, &r3501);
			vcam_read_reg(client, 0x380e, 2, 2, &r380e);
			vcam_read_reg(client, 0x3808, 2, 2, &r3808);
			vcam_read_reg(client, 0x380a, 2, 2, &r380a);
			pr_emerg("K70CAM: ovx8000 off r100=%02x r4813=%02x r4837=%02x exp=%x fll=%x w=%u h=%u\n",
				 r100, r4813, r4837, r3501, r380e, r3808, r380a);
		}
		vcam_write_regs(client, vcam->desc->stream_off_regs,
				vcam->desc->num_stream_off_regs);
		usleep_range(5000, 6000);
		vcam_power_off(vcam);
		vcam->streaming = false;
		dev_info(&client->dev, "%s: streaming OFF\n", vcam->desc->name);
	}

out:
	mutex_unlock(&vcam->lock);
	return ret;
}

static int vcam_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	struct vcam_dev *vcam = sd_to_vcam(sd);
	struct v4l2_mbus_framefmt *try_fmt =
		v4l2_subdev_state_get_format(fh->state, 0);

	vcam_fill_fmt(vcam, &vcam->desc->modes[0], try_fmt);
	return 0;
}

static const struct v4l2_subdev_video_ops vcam_video_ops = {
	.s_stream = vcam_s_stream,
};

static const struct v4l2_subdev_pad_ops vcam_pad_ops = {
	.enum_mbus_code = vcam_enum_mbus_code,
	.enum_frame_size = vcam_enum_frame_size,
	.get_fmt = vcam_get_fmt,
	.set_fmt = vcam_set_fmt,
	.get_selection = vcam_get_selection,
};

static const struct v4l2_subdev_ops vcam_subdev_ops = {
	.video = &vcam_video_ops,
	.pad = &vcam_pad_ops,
};

static const struct v4l2_subdev_internal_ops vcam_internal_ops = {
	.open = vcam_open,
};

static int vcam_init_controls(struct vcam_dev *vcam)
{
	struct v4l2_ctrl_handler *hdl = &vcam->ctrl_handler;
	const struct vcam_mode *m = vcam->cur_mode;
	struct v4l2_fwnode_device_properties props;
	s32 vblank, hblank;
	u32 i;
	int ret;

	for (i = 0; i < vcam->desc->num_modes && i < ARRAY_SIZE(vcam->link_freq_menu); i++)
		vcam->link_freq_menu[i] = vcam->desc->modes[i].link_freq;

	ret = v4l2_ctrl_handler_init(hdl, 10);
	if (ret)
		return ret;
	hdl->lock = &vcam->lock;

	vcam->link_freq_ctrl = v4l2_ctrl_new_int_menu(hdl, &vcam_ctrl_ops,
						      V4L2_CID_LINK_FREQ,
						      vcam->desc->num_modes - 1,
						      0, vcam->link_freq_menu);
	if (vcam->link_freq_ctrl)
		vcam->link_freq_ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	vcam->pixel_rate_ctrl = v4l2_ctrl_new_std(hdl, &vcam_ctrl_ops,
						  V4L2_CID_PIXEL_RATE,
						  1, 3000000000LL, 1,
						  m->pixel_rate);
	if (vcam->pixel_rate_ctrl)
		vcam->pixel_rate_ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	hblank = (m->llpc > m->width) ? (m->llpc - m->width) : 16;
	vcam->hblank_ctrl = v4l2_ctrl_new_std(hdl, &vcam_ctrl_ops,
					      V4L2_CID_HBLANK,
					      hblank, hblank, 1, hblank);
	if (vcam->hblank_ctrl)
		vcam->hblank_ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	vblank = (m->fll > m->height) ? (m->fll - m->height) : 16;
	vcam->vblank_ctrl = v4l2_ctrl_new_std(hdl, &vcam_ctrl_ops,
					      V4L2_CID_VBLANK,
					      vblank,
					      max_t(s32, vblank, 65500 - m->height),
					      1, vblank);

	vcam->exposure_ctrl = v4l2_ctrl_new_std(hdl, &vcam_ctrl_ops,
						V4L2_CID_EXPOSURE,
						4, 65500, 1,
						clamp_t(u32, m->fll / 2, 4, 65500));

	vcam->gain_ctrl = v4l2_ctrl_new_std(hdl, &vcam_ctrl_ops,
					    V4L2_CID_ANALOGUE_GAIN,
					    256, vcam->desc->max_gain, 1, 512);

	if (vcam->desc->has_gt9764_af)
		vcam->focus_ctrl = v4l2_ctrl_new_std(hdl, &vcam_ctrl_ops,
						     V4L2_CID_FOCUS_ABSOLUTE,
						     0, 1023, 1, 512);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}

	if (!v4l2_fwnode_device_parse(&vcam->client->dev, &props))
		v4l2_ctrl_new_fwnode_properties(hdl, &vcam_ctrl_ops, &props);

	vcam->sd.ctrl_handler = hdl;
	return 0;
}

static int vcam_identify(struct vcam_dev *vcam)
{
	struct i2c_client *client = vcam->client;
	u16 id = 0;
	int ret;

	ret = vcam_read_reg(client, vcam->desc->id_reg,
			    vcam->desc->id_reg_bytes,
			    vcam->desc->id_val_bytes, &id);
	if (!ret && id == vcam->desc->expected_id) {
		vcam_log_append("%s:OK(0x%04x); ", vcam->desc->name, id);
		pr_emerg("K70CAM: sensor %s OK chip_id=0x%04x (%s)\n",
			 vcam->desc->name, id, dev_name(&client->dev));
		dev_info(&client->dev, "Detected %s (chip id 0x%04x)\n",
			 vcam->desc->name, id);
		return 0;
	}

	/* Front camera second-source fallback: OV16A1Q -> GC16B3 */
	if (vcam->desc->type == VCAM_OV16A1Q) {
		u16 gc_id = 0;
		int gret = vcam_read_reg(client, desc_gc16b3.id_reg,
					 desc_gc16b3.id_reg_bytes,
					 desc_gc16b3.id_val_bytes, &gc_id);
		if (!gret && gc_id == desc_gc16b3.expected_id) {
			vcam->desc = &desc_gc16b3;
			vcam->cur_mode = &vcam->desc->modes[0];
			vcam_log_append("gc16b3:OK(0x%04x); ", gc_id);
			pr_emerg("K70CAM: sensor gc16b3 OK chip_id=0x%04x (%s)\n",
				 gc_id, dev_name(&client->dev));
			dev_info(&client->dev, "Detected front second-source gc16b3 (0x%04x)\n",
				 gc_id);
			return 0;
		}
	}

	vcam_log_append("%s:FAIL(id=0x%04x,rc=%d); ", vcam->desc->name, id, ret);
	dev_err(&client->dev, "%s chip ID mismatch: read 0x%04x (ret=%d), expected 0x%04x\n",
		vcam->desc->name, id, ret, vcam->desc->expected_id);
	return ret ? ret : -ENODEV;
}

static int vcam_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct vcam_dev *vcam;
	int ret;

	vcam = devm_kzalloc(dev, sizeof(*vcam), GFP_KERNEL);
	if (!vcam)
		return -ENOMEM;

	vcam->client = client;
	vcam->desc = of_device_get_match_data(dev);
	if (!vcam->desc)
		return -EINVAL;
	vcam->cur_mode = &vcam->desc->modes[0];
	mutex_init(&vcam->lock);

	vcam->xclk = devm_clk_get(dev, NULL);
	if (IS_ERR(vcam->xclk))
		return dev_err_probe(dev, PTR_ERR(vcam->xclk), "failed to get xclk\n");

	if (of_property_read_u32(dev->of_node, "clock-frequency", &vcam->xclk_freq))
		vcam->xclk_freq = 19200000;

	vcam->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(vcam->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(vcam->reset_gpio), "failed to get reset gpio\n");

	vcam->vcustom1 = devm_regulator_get_optional(dev, "vcustom1");
	if (IS_ERR(vcam->vcustom1)) {
		if (PTR_ERR(vcam->vcustom1) == -ENODEV)
			vcam->vcustom1 = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(vcam->vcustom1), "vcustom1\n");
	}
	vcam->vana = devm_regulator_get_optional(dev, "vana");
	if (IS_ERR(vcam->vana)) {
		if (PTR_ERR(vcam->vana) == -ENODEV)
			vcam->vana = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(vcam->vana), "vana\n");
	}
	vcam->vio = devm_regulator_get_optional(dev, "vio");
	if (IS_ERR(vcam->vio)) {
		if (PTR_ERR(vcam->vio) == -ENODEV)
			vcam->vio = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(vcam->vio), "vio\n");
	}
	vcam->vdig = devm_regulator_get_optional(dev, "vdig");
	if (IS_ERR(vcam->vdig)) {
		if (PTR_ERR(vcam->vdig) == -ENODEV)
			vcam->vdig = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(vcam->vdig), "vdig\n");
	}
	vcam->vaf = devm_regulator_get_optional(dev, "vaf");
	if (IS_ERR(vcam->vaf)) {
		if (PTR_ERR(vcam->vaf) == -ENODEV)
			vcam->vaf = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(vcam->vaf), "vaf\n");
	}

	ret = vcam_power_on(vcam);
	if (ret) {
		vcam_log_append("%s:PWRFAIL(%d); ", vcam->desc->name, ret);
		dev_err(dev, "%s power on failed: %d\n", vcam->desc->name, ret);
		return ret;
	}

	ret = vcam_identify(vcam);
	vcam_power_off(vcam);
	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_idle(dev);
	if (ret) {
		dev_warn(dev, "%s identify failed (%d), keeping subdev registered for diagnostics\n",
			 vcam->desc->name, ret);
	}

	v4l2_i2c_subdev_init(&vcam->sd, client, &vcam_subdev_ops);
	vcam->sd.internal_ops = &vcam_internal_ops;
	vcam->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	vcam->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	snprintf(vcam->sd.name, sizeof(vcam->sd.name), "%s %s",
		 vcam->desc->name, dev_name(dev));

	ret = vcam_init_controls(vcam);
	if (ret)
		return ret;

	vcam->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&vcam->sd.entity, 1, &vcam->pad);
	if (ret)
		goto err_ctrl;

	ret = v4l2_async_register_subdev(&vcam->sd);
	if (ret) {
		dev_err(dev, "v4l2_async_register_subdev failed: %d\n", ret);
		goto err_entity;
	}

	return 0;

err_entity:
	media_entity_cleanup(&vcam->sd.entity);
err_ctrl:
	v4l2_ctrl_handler_free(&vcam->ctrl_handler);
	return ret;
}

static void vcam_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct vcam_dev *vcam = sd_to_vcam(sd);

	v4l2_async_unregister_subdev(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&vcam->ctrl_handler);
	vcam_power_off(vcam);
}

static const struct of_device_id vcam_of_match[] = {
	{ .compatible = "vermeer,ovx8000", .data = &desc_ovx8000 },
	{ .compatible = "vermeer,ov16a1q", .data = &desc_ov16a1q },
	{ .compatible = "vermeer,imx355", .data = &desc_imx355 },
	{ .compatible = "vermeer,gc02m1", .data = &desc_gc02m1 },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, vcam_of_match);

static struct i2c_driver vcam_i2c_driver = {
	.driver = {
		.name = "vermeer-sensors",
		.of_match_table = vcam_of_match,
	},
	.probe = vcam_probe,
	.remove = vcam_remove,
};
module_i2c_driver(vcam_i2c_driver);

MODULE_DESCRIPTION("Redmi K70 (vermeer) camera sensors driver");
MODULE_LICENSE("GPL");
