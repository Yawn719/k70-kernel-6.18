// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023-2024, Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include <linux/clk-provider.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

#include <linux/clk.h>
#include <linux/mutex.h>
#include <linux/pm_domain.h>
#include <dt-bindings/clock/qcom,sm8650-videocc.h>
#include <dt-bindings/power/qcom,rpmhpd.h>

#include <linux/of.h>
#include "../../../clk/qcom/clk-regmap.h"
#include "../../../clk/qcom/common.h"
#include "../../../clk/qcom/gdsc.h"
#include "../../../clk/qcom/clk-rcg.h"
#include "mmcc.h"

/*
 * Vermeer (SM8550 / Kalama v2) VIDEO_CC dynamic MMCX/MXC voltage scaling
 * matching stock videocc-kalama.c, plus diagnostic register dump helper.
 */
#define VIDEOCC_RAIL_MMCX	BIT(0)
#define VIDEOCC_RAIL_MXC	BIT(1)

enum videocc_vdd_idx {
	VIDEOCC_VDD_LOWER_D1 = 0,
	VIDEOCC_VDD_LOWER,
	VIDEOCC_VDD_LOW,
	VIDEOCC_VDD_LOW_L1,
	VIDEOCC_VDD_NOMINAL,
	VIDEOCC_VDD_HIGH,
	VIDEOCC_VDD_NUM,
};

static const int videocc_vdd_corners[VIDEOCC_VDD_NUM] = {
	[VIDEOCC_VDD_LOWER_D1] = RPMH_REGULATOR_LEVEL_LOW_SVS_D1,
	[VIDEOCC_VDD_LOWER]    = RPMH_REGULATOR_LEVEL_LOW_SVS,
	[VIDEOCC_VDD_LOW]      = RPMH_REGULATOR_LEVEL_SVS,
	[VIDEOCC_VDD_LOW_L1]   = RPMH_REGULATOR_LEVEL_SVS_L1,
	[VIDEOCC_VDD_NOMINAL]  = RPMH_REGULATOR_LEVEL_NOM,
	[VIDEOCC_VDD_HIGH]     = RPMH_REGULATOR_LEVEL_TURBO,
};

struct videocc_vdd_entry {
	const char *name;
	u8 rails;
	unsigned long rate_max[VIDEOCC_VDD_NUM];
};

static const struct videocc_vdd_entry videocc_sm8550_vdd_table[] = {
	/* Stock videocc-kalama.c Kalama v2 rate_max tables */
	{ "video_cc_pll0",         VIDEOCC_RAIL_MXC,                      { 615000000, 0, 1100000000, 1600000000, 2000000000, 0 } },
	{ "video_cc_pll1",         VIDEOCC_RAIL_MXC,                      { 615000000, 0, 1100000000, 1600000000, 2000000000, 0 } },
	{ "video_cc_mvs0_clk_src", VIDEOCC_RAIL_MMCX | VIDEOCC_RAIL_MXC,  { 0, 720000000, 1014000000, 1098000000, 1332000000, 1600000000 } },
	{ "video_cc_mvs1_clk_src", VIDEOCC_RAIL_MMCX | VIDEOCC_RAIL_MXC,  { 0, 1050000000, 1350000000, 1500000000, 1650000000, 0 } },
};

struct videocc_vdd_notifier_slot {
	struct notifier_block nb;
	const struct videocc_vdd_entry *entry;
	unsigned int req_corner;
};

static DEFINE_MUTEX(videocc_vdd_lock);
static struct device *videocc_mmcx_dev;
static struct device *videocc_mxc_dev;
static unsigned int videocc_cur_mmcx = RPMH_REGULATOR_LEVEL_SVS;
static unsigned int videocc_cur_mxc = RPMH_REGULATOR_LEVEL_SVS;
static struct videocc_vdd_notifier_slot videocc_vdd_slots[ARRAY_SIZE(videocc_sm8550_vdd_table)];

static unsigned int videocc_rate_to_corner(const struct videocc_vdd_entry *e,
					   unsigned long rate)
{
	int i;

	if (!e || rate <= 19200000UL)
		return 0;

	for (i = 0; i < VIDEOCC_VDD_NUM; i++) {
		if (e->rate_max[i] && rate <= e->rate_max[i])
			return videocc_vdd_corners[i];
	}

	return RPMH_REGULATOR_LEVEL_TURBO;
}

static int videocc_vdd_update_rails_locked(void)
{
	unsigned int max_mmcx = RPMH_REGULATOR_LEVEL_SVS;
	unsigned int max_mxc = RPMH_REGULATOR_LEVEL_SVS;
	size_t i;
	int ret = 0;

	for (i = 0; i < ARRAY_SIZE(videocc_vdd_slots); i++) {
		const struct videocc_vdd_entry *e = videocc_vdd_slots[i].entry;
		unsigned int c = videocc_vdd_slots[i].req_corner;

		if (!e || !c)
			continue;
		if (e->rails & VIDEOCC_RAIL_MMCX)
			max_mmcx = max(max_mmcx, c);
		if (e->rails & VIDEOCC_RAIL_MXC)
			max_mxc = max(max_mxc, c);
	}

	if (videocc_mmcx_dev && max_mmcx != videocc_cur_mmcx) {
		ret = dev_pm_genpd_set_performance_state(videocc_mmcx_dev, max_mmcx);
		if (!ret)
			videocc_cur_mmcx = max_mmcx;
	}

	if (!ret && videocc_mxc_dev && max_mxc != videocc_cur_mxc) {
		ret = dev_pm_genpd_set_performance_state(videocc_mxc_dev, max_mxc);
		if (!ret)
			videocc_cur_mxc = max_mxc;
	}

	return ret;
}

static int videocc_vdd_clk_notifier(struct notifier_block *nb,
				    unsigned long action, void *data)
{
	struct videocc_vdd_notifier_slot *slot =
		container_of(nb, struct videocc_vdd_notifier_slot, nb);
	struct clk_notifier_data *cnd = data;
	unsigned int new_corner, old_corner, prev_corner;
	int ret = 0;

	mutex_lock(&videocc_vdd_lock);
	new_corner = videocc_rate_to_corner(slot->entry, cnd->new_rate);
	old_corner = videocc_rate_to_corner(slot->entry, cnd->old_rate);

	switch (action) {
	case PRE_RATE_CHANGE:
		if (new_corner > slot->req_corner) {
			prev_corner = slot->req_corner;
			slot->req_corner = new_corner;
			ret = videocc_vdd_update_rails_locked();
			if (ret) {
				slot->req_corner = prev_corner;
				videocc_vdd_update_rails_locked();
			}
		}
		break;
	case POST_RATE_CHANGE:
		if (new_corner != slot->req_corner) {
			slot->req_corner = new_corner;
			ret = videocc_vdd_update_rails_locked();
		}
		break;
	case ABORT_RATE_CHANGE:
		if (old_corner != slot->req_corner) {
			slot->req_corner = old_corner;
			videocc_vdd_update_rails_locked();
		}
		break;
	default:
		break;
	}
	mutex_unlock(&videocc_vdd_lock);

	return notifier_from_errno(ret);
}

static struct regmap *videocc_regmap;

/* Only the board's enumerated RCG2 sources use hardware clock control. */
void vermeer_videocc_prepare(const struct qcom_cc_desc *desc)
{
	static const unsigned int ids[] = {
		VIDEO_CC_MVS0_CLK_SRC,
		VIDEO_CC_MVS1_CLK_SRC,
	};
	unsigned int i;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;
	for (i = 0; i < ARRAY_SIZE(ids); i++)
		to_clk_rcg2(&desc->clks[ids[i]]->hw)->hw_clk_ctrl = true;
}

void vermeer_videocc_setup(struct device *dev, const struct qcom_cc_desc *desc)
{
	unsigned int registered = 0;
	size_t i, j;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	videocc_regmap = desc->clks[VIDEO_CC_MVS1_CLK_SRC]->regmap;
	videocc_mmcx_dev = qcom_gdsc_get_videocc_pd(0);
	videocc_mxc_dev = qcom_gdsc_get_videocc_pd(1);
	dev_info(dev, "videocc vdd scaling: mmcx=%s mxc=%s\n",
		 videocc_mmcx_dev ? dev_name(videocc_mmcx_dev) : "none",
		 videocc_mxc_dev ? dev_name(videocc_mxc_dev) : "none");

	for (i = 0; i < desc->num_clks; i++) {
		struct clk_regmap *rclk = desc->clks[i];
		const char *name;
		struct clk *clk;
		int ret;

		if (!rclk || !rclk->hw.core)
			continue;

		name = clk_hw_get_name(&rclk->hw);
		for (j = 0; j < ARRAY_SIZE(videocc_sm8550_vdd_table); j++) {
			if (strcmp(videocc_sm8550_vdd_table[j].name, name))
				continue;

			clk = devm_clk_hw_get_clk(dev, &rclk->hw, "videocc_vdd");
			if (IS_ERR(clk))
				break;

			videocc_vdd_slots[j].entry = &videocc_sm8550_vdd_table[j];
			videocc_vdd_slots[j].nb.notifier_call = videocc_vdd_clk_notifier;
			videocc_vdd_slots[j].req_corner = 0;
			ret = devm_clk_notifier_register(dev, clk, &videocc_vdd_slots[j].nb);
			if (ret) {
				videocc_vdd_slots[j].entry = NULL;
				dev_warn(dev, "videocc could not watch %s: %d\n", name, ret);
			} else {
				registered++;
			}
			break;
		}
	}
	dev_info(dev, "videocc vdd scaling: watching %u clock sources\n", registered);
}

void k70_dump_videocc_regs(void);
void k70_dump_videocc_regs(void)
{
	struct regmap *rm = videocc_regmap;
	u32 pll_mode = 0, pll_op = 0, pll_st = 0, pll_l = 0, pll_a = 0;
	u32 cmd = 0, cfg = 0, m1c_g = 0, m1c_cfg = 0, m1c_cb = 0, m1c_div = 0;
	u32 m1_g = 0, m1_cfg = 0, m1_cb = 0, m1_div = 0;

	if (!rm) {
		pr_emerg("K70VCC regmap=NULL\n");
		return;
	}
	regmap_read(rm, 0x1000, &pll_mode);
	regmap_read(rm, 0x1004, &pll_op);
	regmap_read(rm, 0x100c, &pll_st);
	regmap_read(rm, 0x1010, &pll_l);
	regmap_read(rm, 0x1014, &pll_a);
	regmap_read(rm, 0x8018, &cmd);
	regmap_read(rm, 0x801c, &cfg);
	regmap_read(rm, 0x8078, &m1c_g);
	regmap_read(rm, 0x807c, &m1c_cfg);
	regmap_read(rm, 0x8090, &m1c_cb);
	regmap_read(rm, 0x809c, &m1c_div);
	regmap_read(rm, 0x80cc, &m1_g);
	regmap_read(rm, 0x80d0, &m1_cfg);
	regmap_read(rm, 0x80e0, &m1_cb);
	regmap_read(rm, 0x80ec, &m1_div);

	pr_emerg("K70VCC pll1=0x%x/%x/%x l=0x%x a=0x%x mvs1_rcg=0x%x/0x%x mmcx=0x%x mxc=0x%x\n",
		 pll_mode, pll_op, pll_st, pll_l, pll_a, cmd, cfg,
		 videocc_cur_mmcx, videocc_cur_mxc);
	pr_emerg("K70VCC mvs1c gdsc=0x%x/0x%x cbcr=0x%x div=0x%x | mvs1 gdsc=0x%x/0x%x cbcr=0x%x div=0x%x\n",
		 m1c_g, m1c_cfg, m1c_cb, m1c_div, m1_g, m1_cfg, m1_cb, m1_div);
}
EXPORT_SYMBOL_GPL(k70_dump_videocc_regs);
