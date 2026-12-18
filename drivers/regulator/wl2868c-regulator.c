// SPDX-License-Identifier: GPL-2.0
/*
 * Willsemi WL2868C / Onsemi FAN53870 7-channel camera LDO PMIC driver
 * Ported for Redmi K70 (vermeer / SM8550) on Linux 6.18.
 */

#include <linux/delay.h>
#include <linux/err.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/of_regulator.h>

static char wl2868c_status[128] = "not_probed";
module_param_string(status, wl2868c_status, sizeof(wl2868c_status), 0444);

#define WL2868C_REG_CHIP_ID	0x00
#define WL2868C_REG_LDO1_VOUT	0x03
#define WL2868C_REG_ENABLE	0x0e
#define WL2868C_SYS_EN		BIT(7)

#define WL2868C_NUM_LDOS	7

#define WL2868C_L12_MIN_UV	496000
#define WL2868C_L12_STEP_UV	8000
#define WL2868C_L37_MIN_UV	1504000
#define WL2868C_L37_STEP_UV	8000

struct wl2868c_ldo {
	struct device *dev;
	struct regmap *regmap;
	struct regulator_desc rdesc;
	u8 offset; /* 0..6 for LDO1..LDO7 */
};

static int wl2868c_reg_enable(struct regulator_dev *rdev)
{
	struct wl2868c_ldo *ldo = rdev_get_drvdata(rdev);
	unsigned int vout = 0, en = 0;
	int ret;

	ret = regmap_update_bits(ldo->regmap, WL2868C_REG_ENABLE,
				 WL2868C_SYS_EN | BIT(ldo->offset),
				 WL2868C_SYS_EN | BIT(ldo->offset));
	regmap_read(ldo->regmap, WL2868C_REG_LDO1_VOUT + ldo->offset, &vout);
	regmap_read(ldo->regmap, WL2868C_REG_ENABLE, &en);
	pr_emerg("K70CAM: wl2868c en LDO%u(%s) rc=%d vout=0x%02x en=0x%02x\n",
		 ldo->offset + 1, ldo->rdesc.name, ret, vout, en);
	return ret;
}

static int wl2868c_reg_disable(struct regulator_dev *rdev)
{
	struct wl2868c_ldo *ldo = rdev_get_drvdata(rdev);

	return regmap_update_bits(ldo->regmap, WL2868C_REG_ENABLE,
				  BIT(ldo->offset), 0);
}

static int wl2868c_reg_is_enabled(struct regulator_dev *rdev)
{
	struct wl2868c_ldo *ldo = rdev_get_drvdata(rdev);
	unsigned int val = 0;
	int ret;

	ret = regmap_read(ldo->regmap, WL2868C_REG_ENABLE, &val);
	if (ret < 0)
		return ret;

	return !!(val & BIT(ldo->offset));
}

static int wl2868c_reg_set_voltage(struct regulator_dev *rdev,
				   int min_uV, int max_uV,
				   unsigned int *selector)
{
	struct wl2868c_ldo *ldo = rdev_get_drvdata(rdev);
	int base_uV = (ldo->offset < 2) ? WL2868C_L12_MIN_UV : WL2868C_L37_MIN_UV;
	int step_uV = (ldo->offset < 2) ? WL2868C_L12_STEP_UV : WL2868C_L37_STEP_UV;
	int sel;

	if (min_uV > max_uV)
		return -EINVAL;

	if (min_uV <= base_uV)
		sel = 0;
	else
		sel = DIV_ROUND_UP(min_uV - base_uV, step_uV);

	if (sel > 0xff)
		sel = 0xff;

	if (selector)
		*selector = sel;

	return regmap_write(ldo->regmap, WL2868C_REG_LDO1_VOUT + ldo->offset, sel);
}

static int wl2868c_reg_get_voltage(struct regulator_dev *rdev)
{
	struct wl2868c_ldo *ldo = rdev_get_drvdata(rdev);
	int base_uV = (ldo->offset < 2) ? WL2868C_L12_MIN_UV : WL2868C_L37_MIN_UV;
	int step_uV = (ldo->offset < 2) ? WL2868C_L12_STEP_UV : WL2868C_L37_STEP_UV;
	unsigned int val = 0;
	int ret;

	ret = regmap_read(ldo->regmap, WL2868C_REG_LDO1_VOUT + ldo->offset, &val);
	if (ret < 0)
		return ret;

	return base_uV + (int)val * step_uV;
}

static const struct regulator_ops wl2868c_reg_ops = {
	.enable = wl2868c_reg_enable,
	.disable = wl2868c_reg_disable,
	.is_enabled = wl2868c_reg_is_enabled,
	.set_voltage = wl2868c_reg_set_voltage,
	.get_voltage = wl2868c_reg_get_voltage,
};

static const struct regmap_config wl2868c_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0x1f,
};

static int wl2868c_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct device_node *child;
	struct pinctrl *pinctrl;
	struct pinctrl_state *en_state, *dis_state;
	struct regmap *regmap;
	unsigned int chip_id = 0;
	u16 orig_addr = client->addr;
	int ret, tries;

	/* Match stock wl2868c.ko power-on reset sequence via enable GPIO */
	pinctrl = devm_pinctrl_get(dev);
	if (!IS_ERR(pinctrl)) {
		en_state = pinctrl_lookup_state(pinctrl, "wl2868c_enable");
		dis_state = pinctrl_lookup_state(pinctrl, "wl2868c_disable");
		if (!IS_ERR(dis_state) && !IS_ERR(en_state)) {
			pinctrl_select_state(pinctrl, dis_state);
			msleep(25);
			pinctrl_select_state(pinctrl, en_state);
			msleep(25);
		}
	}

	/*
	 * Stock Vermeeer DT uses reg=<0x35> (FAN53870) while stock wl2868c.ko
	 * overrides client->addr = 0x2f (WL2868C). Try 0x2f first, then fall
	 * back to orig_addr (0x35) if 0x2f NACKs.
	 */
	client->addr = 0x2f;
	regmap = devm_regmap_init_i2c(client, &wl2868c_regmap_config);
	if (IS_ERR(regmap))
		return PTR_ERR(regmap);

	ret = -ENODEV;
	for (tries = 0; tries < 3; tries++) {
		ret = regmap_read(regmap, WL2868C_REG_CHIP_ID, &chip_id);
		if (!ret)
			break;
		msleep(2);
	}

	if (ret && orig_addr != 0x2f) {
		dev_info(dev, "WL2868C addr 0x2f NACK (%d), trying 0x%02x\n",
			 ret, orig_addr);
		client->addr = orig_addr;
		for (tries = 0; tries < 3; tries++) {
			ret = regmap_read(regmap, WL2868C_REG_CHIP_ID, &chip_id);
			if (!ret)
				break;
			msleep(2);
		}
	}

	if (ret) {
		snprintf(wl2868c_status, sizeof(wl2868c_status),
			 "probe_fail_0x2f_and_0x%02x_rc=%d", orig_addr, ret);
		pr_emerg("K70CAM: wl2868c probe FAIL on 0x2f and 0x%02x (rc=%d)\n",
			 orig_addr, ret);
		dev_err(dev, "WL2868C/FAN53870 probe failed on 0x2f and 0x%02x (rc=%d)\n",
			orig_addr, ret);
		return ret;
	}

	snprintf(wl2868c_status, sizeof(wl2868c_status),
		 "ok_addr=0x%02x_chip=0x%02x", client->addr, chip_id);
	pr_emerg("K70CAM: wl2868c OK addr=0x%02x chip_id=0x%02x\n",
		 client->addr, chip_id);
	dev_info(dev, "WL2868C/FAN53870 detected at I2C 0x%02x, chip_id=0x%02x\n",
		 client->addr, chip_id);

	/* Start with PMU master enable (BIT 7) ON and all 7 LDOs disabled cleanly */
	regmap_write(regmap, WL2868C_REG_ENABLE, WL2868C_SYS_EN);

	for_each_available_child_of_node(dev->of_node, child) {
		struct wl2868c_ldo *ldo;
		struct regulator_config cfg = {};
		struct regulator_init_data *init_data;
		struct regulator_dev *rdev;
		const char *name = NULL;
		u32 idx = 0;
		u32 init_uv = 0;

		if (of_property_read_string(child, "regulator-name", &name))
			name = child->name;

		if (of_property_read_u32(child, "reg", &idx)) {
			u16 off16 = 0;

			if (!of_property_read_u16(child, "offset", &off16))
				idx = off16;
		}
		if (idx >= WL2868C_NUM_LDOS) {
			dev_warn(dev, "Skipping invalid LDO index %u (%s)\n", idx, name);
			continue;
		}

		ldo = devm_kzalloc(dev, sizeof(*ldo), GFP_KERNEL);
		if (!ldo) {
			of_node_put(child);
			return -ENOMEM;
		}

		ldo->dev = dev;
		ldo->regmap = regmap;
		ldo->offset = idx;
		ldo->rdesc.name = devm_kstrdup(dev, name, GFP_KERNEL);
		ldo->rdesc.id = idx;
		ldo->rdesc.type = REGULATOR_VOLTAGE;
		ldo->rdesc.ops = &wl2868c_reg_ops;
		ldo->rdesc.owner = THIS_MODULE;
		ldo->rdesc.min_uV = (idx < 2) ? WL2868C_L12_MIN_UV : WL2868C_L37_MIN_UV;
		ldo->rdesc.uV_step = (idx < 2) ? WL2868C_L12_STEP_UV : WL2868C_L37_STEP_UV;
		ldo->rdesc.n_voltages = 256;

		if (!of_property_read_u32(child, "init-voltage", &init_uv) && init_uv > 0) {
			int base = ldo->rdesc.min_uV;
			int sel = (init_uv > base) ? DIV_ROUND_UP(init_uv - base, 8000) : 0;

			if (sel > 0xff)
				sel = 0xff;
			regmap_write(regmap, WL2868C_REG_LDO1_VOUT + idx, sel);
		}

		init_data = of_get_regulator_init_data(dev, child, &ldo->rdesc);
		if (!init_data)
			continue;

		cfg.dev = dev;
		cfg.init_data = init_data;
		cfg.driver_data = ldo;
		cfg.of_node = child;

		rdev = devm_regulator_register(dev, &ldo->rdesc, &cfg);
		if (IS_ERR(rdev)) {
			ret = PTR_ERR(rdev);
			dev_err(dev, "Failed to register %s: %d\n", name, ret);
			of_node_put(child);
			return ret;
		}
		dev_info(dev, "Registered camera LDO%u (%s)\n", idx + 1, name);
	}

	return 0;
}

static const struct of_device_id wl2868c_of_match[] = {
	{ .compatible = "willsemi,wl2868c" },
	{ .compatible = "onsemi,fan53870" },
	{ }
};
MODULE_DEVICE_TABLE(of, wl2868c_of_match);

static const struct i2c_device_id wl2868c_id[] = {
	{ "wl2868c" },
	{ "fan53870" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, wl2868c_id);

static struct i2c_driver wl2868c_driver = {
	.driver = {
		.name = "wl2868c-regulator",
		.of_match_table = wl2868c_of_match,
	},
	.probe = wl2868c_probe,
	.id_table = wl2868c_id,
};
module_i2c_driver(wl2868c_driver);

MODULE_DESCRIPTION("WL2868C/FAN53870 7-channel camera LDO PMIC driver");
MODULE_LICENSE("GPL");
