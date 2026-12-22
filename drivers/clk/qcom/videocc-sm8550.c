// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023-2024, Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include <linux/clk-provider.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

#include <linux/clk.h>
#include <linux/mutex.h>
#include <linux/pm_domain.h>
#include <dt-bindings/clock/qcom,sm8650-videocc.h>
#include <dt-bindings/power/qcom,rpmhpd.h>

#include "clk-alpha-pll.h"
#include "clk-branch.h"
#include "clk-rcg.h"
#include "clk-regmap.h"
#include "clk-regmap-divider.h"
#include "common.h"
#include "gdsc.h"
#include "reset.h"

enum {
	DT_BI_TCXO,
};

enum {
	P_BI_TCXO,
	P_VIDEO_CC_PLL0_OUT_MAIN,
	P_VIDEO_CC_PLL1_OUT_MAIN,
};

static const struct pll_vco lucid_ole_vco[] = {
	{ 249600000, 2300000000, 0 },
};

static struct alpha_pll_config video_cc_pll0_config = {
	.l = 0x25,
	.alpha = 0x8000,
	.config_ctl_val = 0x20485699,
	.config_ctl_hi_val = 0x00182261,
	.config_ctl_hi1_val = 0x82aa299c,
	.test_ctl_val = 0x00000000,
	.test_ctl_hi_val = 0x00000003,
	.test_ctl_hi1_val = 0x00009000,
	.test_ctl_hi2_val = 0x00000034,
	.user_ctl_val = 0x00000000,
	.user_ctl_hi_val = 0x00000005,
};

static struct clk_alpha_pll video_cc_pll0 = {
	.offset = 0x0,
	.config = &video_cc_pll0_config,
	.vco_table = lucid_ole_vco,
	.num_vco = ARRAY_SIZE(lucid_ole_vco),
	.regs = clk_alpha_pll_regs[CLK_ALPHA_PLL_TYPE_LUCID_OLE],
	.clkr = {
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_pll0",
			.parent_data = &(const struct clk_parent_data) {
				.index = DT_BI_TCXO,
			},
			.num_parents = 1,
			.ops = &clk_alpha_pll_lucid_evo_ops,
		},
	},
};

static struct alpha_pll_config video_cc_pll1_config = {
	.l = 0x36,
	.alpha = 0xb000,
	.config_ctl_val = 0x20485699,
	.config_ctl_hi_val = 0x00182261,
	.config_ctl_hi1_val = 0x82aa299c,
	.test_ctl_val = 0x00000000,
	.test_ctl_hi_val = 0x00000003,
	.test_ctl_hi1_val = 0x00009000,
	.test_ctl_hi2_val = 0x00000034,
	.user_ctl_val = 0x00000000,
	.user_ctl_hi_val = 0x00000005,
};

static struct clk_alpha_pll video_cc_pll1 = {
	.offset = 0x1000,
	.config = &video_cc_pll1_config,
	.vco_table = lucid_ole_vco,
	.num_vco = ARRAY_SIZE(lucid_ole_vco),
	.regs = clk_alpha_pll_regs[CLK_ALPHA_PLL_TYPE_LUCID_OLE],
	.clkr = {
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_pll1",
			.parent_data = &(const struct clk_parent_data) {
				.index = DT_BI_TCXO,
			},
			.num_parents = 1,
			.ops = &clk_alpha_pll_lucid_evo_ops,
		},
	},
};

static const struct parent_map video_cc_parent_map_0[] = {
	{ P_BI_TCXO, 0 },
	{ P_VIDEO_CC_PLL0_OUT_MAIN, 1 },
};

static const struct clk_parent_data video_cc_parent_data_0[] = {
	{ .index = DT_BI_TCXO },
	{ .hw = &video_cc_pll0.clkr.hw },
};

static const struct parent_map video_cc_parent_map_1[] = {
	{ P_BI_TCXO, 0 },
	{ P_VIDEO_CC_PLL1_OUT_MAIN, 1 },
};

static const struct clk_parent_data video_cc_parent_data_1[] = {
	{ .index = DT_BI_TCXO },
	{ .hw = &video_cc_pll1.clkr.hw },
};

static const struct parent_map video_cc_parent_map_2[] = {
	{ P_BI_TCXO, 0 },
};

static const struct clk_parent_data video_cc_parent_data_2[] = {
	{ .index = DT_BI_TCXO },
};

static const struct freq_tbl ftbl_video_cc_mvs0_clk_src[] = {
	F(720000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1014000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1098000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1332000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1600000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	{ }
};

static const struct freq_tbl ftbl_video_cc_mvs0_clk_src_sm8650[] = {
	F(588000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(900000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1140000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1305000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1440000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1600000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	{ }
};

static const struct freq_tbl ftbl_video_cc_mvs0_clk_src_x1e80100[] = {
	F(576000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(720000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1014000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1098000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1332000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	F(1443000000, P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0),
	{ }
};

static struct clk_rcg2 video_cc_mvs0_clk_src = {
	.hw_clk_ctrl = true,
	.cmd_rcgr = 0x8000,
	.mnd_width = 0,
	.hid_width = 5,
	.parent_map = video_cc_parent_map_0,
	.freq_tbl = ftbl_video_cc_mvs0_clk_src,
	.clkr.hw.init = &(const struct clk_init_data) {
		.name = "video_cc_mvs0_clk_src",
		.parent_data = video_cc_parent_data_0,
		.num_parents = ARRAY_SIZE(video_cc_parent_data_0),
		.flags = CLK_SET_RATE_PARENT,
		.ops = &clk_rcg2_shared_ops,
	},
};

static const struct freq_tbl ftbl_video_cc_mvs1_clk_src[] = {
	F(1050000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1350000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1500000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1650000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	{ }
};

static const struct freq_tbl ftbl_video_cc_mvs1_clk_src_sm8650[] = {
	F(840000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1110000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1350000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1500000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1650000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	{ }
};

static const struct freq_tbl ftbl_video_cc_mvs1_clk_src_x1e80100[] = {
	F(840000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1050000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1350000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1500000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	F(1650000000, P_VIDEO_CC_PLL1_OUT_MAIN, 1, 0, 0),
	{ }
};

static struct clk_rcg2 video_cc_mvs1_clk_src = {
	.hw_clk_ctrl = true,
	.cmd_rcgr = 0x8018,
	.mnd_width = 0,
	.hid_width = 5,
	.parent_map = video_cc_parent_map_1,
	.freq_tbl = ftbl_video_cc_mvs1_clk_src,
	.clkr.hw.init = &(const struct clk_init_data) {
		.name = "video_cc_mvs1_clk_src",
		.parent_data = video_cc_parent_data_1,
		.num_parents = ARRAY_SIZE(video_cc_parent_data_1),
		.flags = CLK_SET_RATE_PARENT,
		.ops = &clk_rcg2_shared_ops,
	},
};

static const struct freq_tbl ftbl_video_cc_xo_clk_src[] = {
	F(19200000, P_BI_TCXO, 1, 0, 0),
	{ }
};

static struct clk_rcg2 video_cc_xo_clk_src = {
	.cmd_rcgr = 0x810c,
	.mnd_width = 0,
	.hid_width = 5,
	.parent_map = video_cc_parent_map_2,
	.freq_tbl = ftbl_video_cc_xo_clk_src,
	.clkr.hw.init = &(const struct clk_init_data) {
		.name = "video_cc_xo_clk_src",
		.parent_data = video_cc_parent_data_2,
		.num_parents = ARRAY_SIZE(video_cc_parent_data_2),
		.flags = CLK_SET_RATE_PARENT,
		.ops = &clk_rcg2_shared_ops,
	},
};

static struct clk_regmap_div video_cc_mvs0_div_clk_src = {
	.reg = 0x80c4,
	.shift = 0,
	.width = 4,
	.clkr.hw.init = &(const struct clk_init_data) {
		.name = "video_cc_mvs0_div_clk_src",
		.parent_hws = (const struct clk_hw*[]) {
			&video_cc_mvs0_clk_src.clkr.hw,
		},
		.num_parents = 1,
		.flags = CLK_SET_RATE_PARENT,
		.ops = &clk_regmap_div_ro_ops,
	},
};

static struct clk_regmap_div video_cc_mvs0c_div2_div_clk_src = {
	.reg = 0x8070,
	.shift = 0,
	.width = 4,
	.clkr.hw.init = &(const struct clk_init_data) {
		.name = "video_cc_mvs0c_div2_div_clk_src",
		.parent_hws = (const struct clk_hw*[]) {
			&video_cc_mvs0_clk_src.clkr.hw,
		},
		.num_parents = 1,
		.flags = CLK_SET_RATE_PARENT,
		.ops = &clk_regmap_div_ro_ops,
	},
};

static struct clk_regmap_div video_cc_mvs1_div_clk_src = {
	.reg = 0x80ec,
	.shift = 0,
	.width = 4,
	.clkr.hw.init = &(const struct clk_init_data) {
		.name = "video_cc_mvs1_div_clk_src",
		.parent_hws = (const struct clk_hw*[]) {
			&video_cc_mvs1_clk_src.clkr.hw,
		},
		.num_parents = 1,
		.flags = CLK_SET_RATE_PARENT,
		.ops = &clk_regmap_div_ro_ops,
	},
};

static struct clk_regmap_div video_cc_mvs1c_div2_div_clk_src = {
	.reg = 0x809c,
	.shift = 0,
	.width = 4,
	.clkr.hw.init = &(const struct clk_init_data) {
		.name = "video_cc_mvs1c_div2_div_clk_src",
		.parent_hws = (const struct clk_hw*[]) {
			&video_cc_mvs1_clk_src.clkr.hw,
		},
		.num_parents = 1,
		.flags = CLK_SET_RATE_PARENT,
		.ops = &clk_regmap_div_ro_ops,
	},
};

static struct clk_branch video_cc_mvs0_clk = {
	.halt_reg = 0x80b8,
	.halt_check = BRANCH_HALT_SKIP,
	.hwcg_reg = 0x80b8,
	.hwcg_bit = 1,
	.clkr = {
		.enable_reg = 0x80b8,
		.enable_mask = BIT(0),
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_mvs0_clk",
			.parent_hws = (const struct clk_hw*[]) {
				&video_cc_mvs0_div_clk_src.clkr.hw,
			},
			.num_parents = 1,
			.flags = CLK_SET_RATE_PARENT,
			.ops = &clk_branch2_ops,
		},
	},
};

static struct clk_branch video_cc_mvs0_shift_clk = {
	.halt_reg = 0x8128,
	.halt_check = BRANCH_HALT_VOTED,
	.hwcg_reg = 0x8128,
	.hwcg_bit = 1,
	.clkr = {
		.enable_reg = 0x8128,
		.enable_mask = BIT(0),
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_mvs0_shift_clk",
			.parent_hws = (const struct clk_hw*[]) {
				&video_cc_xo_clk_src.clkr.hw,
			},
			.num_parents = 1,
			.flags = CLK_SET_RATE_PARENT,
			.ops = &clk_branch2_ops,
		},
	},
};

static struct clk_branch video_cc_mvs0c_clk = {
	.halt_reg = 0x8064,
	.halt_check = BRANCH_HALT,
	.clkr = {
		.enable_reg = 0x8064,
		.enable_mask = BIT(0),
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_mvs0c_clk",
			.parent_hws = (const struct clk_hw*[]) {
				&video_cc_mvs0c_div2_div_clk_src.clkr.hw,
			},
			.num_parents = 1,
			.flags = CLK_SET_RATE_PARENT,
			.ops = &clk_branch2_ops,
		},
	},
};

static struct clk_branch video_cc_mvs0c_shift_clk = {
	.halt_reg = 0x812c,
	.halt_check = BRANCH_HALT_VOTED,
	.hwcg_reg = 0x812c,
	.hwcg_bit = 1,
	.clkr = {
		.enable_reg = 0x812c,
		.enable_mask = BIT(0),
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_mvs0c_shift_clk",
			.parent_hws = (const struct clk_hw*[]) {
				&video_cc_xo_clk_src.clkr.hw,
			},
			.num_parents = 1,
			.flags = CLK_SET_RATE_PARENT,
			.ops = &clk_branch2_ops,
		},
	},
};

static struct clk_branch video_cc_mvs1_clk = {
	.halt_reg = 0x80e0,
	.halt_check = BRANCH_HALT_SKIP,
	.hwcg_reg = 0x80e0,
	.hwcg_bit = 1,
	.clkr = {
		.enable_reg = 0x80e0,
		.enable_mask = BIT(0),
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_mvs1_clk",
			.parent_hws = (const struct clk_hw*[]) {
				&video_cc_mvs1_div_clk_src.clkr.hw,
			},
			.num_parents = 1,
			.flags = CLK_SET_RATE_PARENT,
			.ops = &clk_branch2_ops,
		},
	},
};

static struct clk_branch video_cc_mvs1_shift_clk = {
	.halt_reg = 0x8130,
	.halt_check = BRANCH_HALT_VOTED,
	.hwcg_reg = 0x8130,
	.hwcg_bit = 1,
	.clkr = {
		.enable_reg = 0x8130,
		.enable_mask = BIT(0),
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_mvs1_shift_clk",
			.parent_hws = (const struct clk_hw*[]) {
				&video_cc_xo_clk_src.clkr.hw,
			},
			.num_parents = 1,
			.flags = CLK_SET_RATE_PARENT,
			.ops = &clk_branch2_ops,
		},
	},
};

static struct clk_branch video_cc_mvs1c_clk = {
	.halt_reg = 0x8090,
	.halt_check = BRANCH_HALT,
	.clkr = {
		.enable_reg = 0x8090,
		.enable_mask = BIT(0),
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_mvs1c_clk",
			.parent_hws = (const struct clk_hw*[]) {
				&video_cc_mvs1c_div2_div_clk_src.clkr.hw,
			},
			.num_parents = 1,
			.flags = CLK_SET_RATE_PARENT,
			.ops = &clk_branch2_ops,
		},
	},
};

static struct clk_branch video_cc_mvs1c_shift_clk = {
	.halt_reg = 0x8134,
	.halt_check = BRANCH_HALT_VOTED,
	.hwcg_reg = 0x8134,
	.hwcg_bit = 1,
	.clkr = {
		.enable_reg = 0x8134,
		.enable_mask = BIT(0),
		.hw.init = &(const struct clk_init_data) {
			.name = "video_cc_mvs1c_shift_clk",
			.parent_hws = (const struct clk_hw*[]) {
				&video_cc_xo_clk_src.clkr.hw,
			},
			.num_parents = 1,
			.flags = CLK_SET_RATE_PARENT,
			.ops = &clk_branch2_ops,
		},
	},
};

static struct gdsc video_cc_mvs0c_gdsc = {
	.gdscr = 0x804c,
	.en_rest_wait_val = 0x2,
	.en_few_wait_val = 0x2,
	.clk_dis_wait_val = 0x6,
	.pd = {
		.name = "video_cc_mvs0c_gdsc",
	},
	.pwrsts = PWRSTS_OFF_ON,
	.flags = POLL_CFG_GDSCR | RETAIN_FF_ENABLE,
};

static struct gdsc video_cc_mvs0_gdsc = {
	.gdscr = 0x80a4,
	.en_rest_wait_val = 0x2,
	.en_few_wait_val = 0x2,
	.clk_dis_wait_val = 0x6,
	.pd = {
		.name = "video_cc_mvs0_gdsc",
	},
	.pwrsts = PWRSTS_OFF_ON,
	.parent = &video_cc_mvs0c_gdsc.pd,
	.flags = POLL_CFG_GDSCR | RETAIN_FF_ENABLE | HW_CTRL_TRIGGER,
};

static struct gdsc video_cc_mvs1c_gdsc = {
	.gdscr = 0x8078,
	.en_rest_wait_val = 0x2,
	.en_few_wait_val = 0x2,
	.clk_dis_wait_val = 0x6,
	.pd = {
		.name = "video_cc_mvs1c_gdsc",
	},
	.pwrsts = PWRSTS_OFF_ON,
	.flags = POLL_CFG_GDSCR | RETAIN_FF_ENABLE,
};

static struct gdsc video_cc_mvs1_gdsc = {
	.gdscr = 0x80cc,
	.en_rest_wait_val = 0x2,
	.en_few_wait_val = 0x2,
	.clk_dis_wait_val = 0x6,
	.pd = {
		.name = "video_cc_mvs1_gdsc",
	},
	.pwrsts = PWRSTS_OFF_ON,
	.parent = &video_cc_mvs1c_gdsc.pd,
	.flags = POLL_CFG_GDSCR | RETAIN_FF_ENABLE | HW_CTRL_TRIGGER,
};

static struct clk_regmap *video_cc_sm8550_clocks[] = {
	[VIDEO_CC_MVS0_CLK] = &video_cc_mvs0_clk.clkr,
	[VIDEO_CC_MVS0_CLK_SRC] = &video_cc_mvs0_clk_src.clkr,
	[VIDEO_CC_MVS0_DIV_CLK_SRC] = &video_cc_mvs0_div_clk_src.clkr,
	[VIDEO_CC_MVS0C_CLK] = &video_cc_mvs0c_clk.clkr,
	[VIDEO_CC_MVS0C_DIV2_DIV_CLK_SRC] = &video_cc_mvs0c_div2_div_clk_src.clkr,
	[VIDEO_CC_MVS1_CLK] = &video_cc_mvs1_clk.clkr,
	[VIDEO_CC_MVS1_CLK_SRC] = &video_cc_mvs1_clk_src.clkr,
	[VIDEO_CC_MVS1_DIV_CLK_SRC] = &video_cc_mvs1_div_clk_src.clkr,
	[VIDEO_CC_MVS1C_CLK] = &video_cc_mvs1c_clk.clkr,
	[VIDEO_CC_MVS1C_DIV2_DIV_CLK_SRC] = &video_cc_mvs1c_div2_div_clk_src.clkr,
	[VIDEO_CC_PLL0] = &video_cc_pll0.clkr,
	[VIDEO_CC_PLL1] = &video_cc_pll1.clkr,
	[VIDEO_CC_XO_CLK_SRC] = NULL,
};

static struct gdsc *video_cc_sm8550_gdscs[] = {
	[VIDEO_CC_MVS0C_GDSC] = &video_cc_mvs0c_gdsc,
	[VIDEO_CC_MVS0_GDSC] = &video_cc_mvs0_gdsc,
	[VIDEO_CC_MVS1C_GDSC] = &video_cc_mvs1c_gdsc,
	[VIDEO_CC_MVS1_GDSC] = &video_cc_mvs1_gdsc,
};

struct gdsc *video_cc_sm8550_get_gdsc(u32 id);

struct gdsc *video_cc_sm8550_get_gdsc(u32 id)
{
	if (id >= ARRAY_SIZE(video_cc_sm8550_gdscs))
		return NULL;
	return video_cc_sm8550_gdscs[id];
}
EXPORT_SYMBOL_GPL(video_cc_sm8550_get_gdsc);

static const struct qcom_reset_map video_cc_sm8550_resets[] = {
	[CVP_VIDEO_CC_INTERFACE_BCR] = { 0x80f0 },
	[CVP_VIDEO_CC_MVS0_BCR] = { 0x80a0 },
	[CVP_VIDEO_CC_MVS0C_BCR] = { 0x8048 },
	[CVP_VIDEO_CC_MVS1_BCR] = { 0x80c8 },
	[CVP_VIDEO_CC_MVS1C_BCR] = { 0x8074 },
	[VIDEO_CC_MVS0C_CLK_ARES] = { .reg = 0x8064, .bit = 2, .udelay = 1000 },
	[VIDEO_CC_MVS1C_CLK_ARES] = { .reg = 0x8090, .bit = 2, .udelay = 1000 },
	[VIDEO_CC_XO_CLK_ARES] = { .reg = 0x8124, .bit = 2, .udelay = 100 },
};

static struct clk_alpha_pll *video_cc_sm8550_plls[] = {
	&video_cc_pll0,
	&video_cc_pll1,
};

static u32 video_cc_sm8550_critical_cbcrs[] = {
	0x80f4, /* VIDEO_CC_AHB_CLK */
	0x8124, /* VIDEO_CC_XO_CLK */
	0x8140, /* VIDEO_CC_SLEEP_CLK */
};

static u32 video_cc_sm8650_critical_cbcrs[] = {
	0x80f4, /* VIDEO_CC_AHB_CLK */
	0x8124, /* VIDEO_CC_XO_CLK */
	0x8150, /* VIDEO_CC_SLEEP_CLK */
};

static const struct regmap_config video_cc_sm8550_regmap_config = {
	.reg_bits = 32,
	.reg_stride = 4,
	.val_bits = 32,
	.max_register = 0x9f4c,
	.fast_io = true,
};

static struct qcom_cc_driver_data video_cc_sm8550_driver_data = {
	.alpha_plls = video_cc_sm8550_plls,
	.num_alpha_plls = ARRAY_SIZE(video_cc_sm8550_plls),
	.clk_cbcrs = video_cc_sm8550_critical_cbcrs,
	.num_clk_cbcrs = ARRAY_SIZE(video_cc_sm8550_critical_cbcrs),
};

static const struct qcom_cc_desc video_cc_sm8550_desc = {
	.config = &video_cc_sm8550_regmap_config,
	.clks = video_cc_sm8550_clocks,
	.num_clks = ARRAY_SIZE(video_cc_sm8550_clocks),
	.resets = video_cc_sm8550_resets,
	.num_resets = ARRAY_SIZE(video_cc_sm8550_resets),
	.gdscs = video_cc_sm8550_gdscs,
	.num_gdscs = ARRAY_SIZE(video_cc_sm8550_gdscs),
	.use_rpm = true,
	.driver_data = &video_cc_sm8550_driver_data,
};

static const struct of_device_id video_cc_sm8550_match_table[] = {
	{ .compatible = "qcom,sm8550-videocc" },
	{ .compatible = "qcom,sm8650-videocc" },
	{ .compatible = "qcom,x1e80100-videocc" },
	{ }
};
MODULE_DEVICE_TABLE(of, video_cc_sm8550_match_table);

static void video_cc_vermeer_sync_state(struct device *dev)
{
	clk_sync_state(dev);
	of_genpd_sync_state(dev->of_node);
}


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

static void videocc_sm8550_setup_vdd_scaling(struct device *dev)
{
	unsigned int registered = 0;
	size_t i, j;

	videocc_mmcx_dev = qcom_gdsc_get_videocc_pd(0);
	videocc_mxc_dev = qcom_gdsc_get_videocc_pd(1);
	dev_info(dev, "videocc vdd scaling: mmcx=%s mxc=%s\n",
		 videocc_mmcx_dev ? dev_name(videocc_mmcx_dev) : "none",
		 videocc_mxc_dev ? dev_name(videocc_mxc_dev) : "none");

	for (i = 0; i < ARRAY_SIZE(video_cc_sm8550_clocks); i++) {
		struct clk_regmap *rclk = video_cc_sm8550_clocks[i];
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
	struct regmap *rm = video_cc_mvs1_clk_src.clkr.regmap;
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

static int video_cc_sm8550_probe(struct platform_device *pdev)
{
	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER) &&
	    of_machine_is_compatible("xiaomi,vermeer")) {
		int ret = dev_set_drv_sync_state(&pdev->dev,
						 video_cc_vermeer_sync_state);

		if (ret)
			return ret;
	}

	if (of_device_is_compatible(pdev->dev.of_node, "qcom,x1e80100-videocc")) {
		video_cc_pll0_config.l = 0x1e;
		video_cc_pll0_config.alpha = 0x0000;
		video_cc_pll1_config.l = 0x2b;
		video_cc_pll1_config.alpha = 0xc000;
		video_cc_mvs0_clk_src.freq_tbl = ftbl_video_cc_mvs0_clk_src_x1e80100;
		video_cc_mvs1_clk_src.freq_tbl = ftbl_video_cc_mvs1_clk_src_x1e80100;
	}

	if (of_device_is_compatible(pdev->dev.of_node, "qcom,sm8650-videocc")) {
		video_cc_pll0_config.l = 0x1e;
		video_cc_pll0_config.alpha = 0xa000;
		video_cc_pll1_config.l = 0x2b;
		video_cc_pll1_config.alpha = 0xc000;
		video_cc_mvs0_clk_src.freq_tbl = ftbl_video_cc_mvs0_clk_src_sm8650;
		video_cc_mvs1_clk_src.freq_tbl = ftbl_video_cc_mvs1_clk_src_sm8650;
		video_cc_sm8550_clocks[VIDEO_CC_MVS0_SHIFT_CLK] = &video_cc_mvs0_shift_clk.clkr;
		video_cc_sm8550_clocks[VIDEO_CC_MVS0C_SHIFT_CLK] = &video_cc_mvs0c_shift_clk.clkr;
		video_cc_sm8550_clocks[VIDEO_CC_MVS1_SHIFT_CLK] = &video_cc_mvs1_shift_clk.clkr;
		video_cc_sm8550_clocks[VIDEO_CC_MVS1C_SHIFT_CLK] = &video_cc_mvs1c_shift_clk.clkr;
		video_cc_sm8550_clocks[VIDEO_CC_XO_CLK_SRC] = &video_cc_xo_clk_src.clkr;

		video_cc_sm8550_driver_data.clk_cbcrs = video_cc_sm8650_critical_cbcrs;
		video_cc_sm8550_driver_data.num_clk_cbcrs =
							ARRAY_SIZE(video_cc_sm8650_critical_cbcrs);
	}

	{
		int ret = qcom_cc_probe(pdev, &video_cc_sm8550_desc);
		if (ret)
			return ret;
		videocc_sm8550_setup_vdd_scaling(&pdev->dev);
		return 0;
	}
}

static struct platform_driver video_cc_sm8550_driver = {
	.probe = video_cc_sm8550_probe,
	.driver = {
		.name = "video_cc-sm8550",
		.of_match_table = video_cc_sm8550_match_table,
	},
};

module_platform_driver(video_cc_sm8550_driver);

MODULE_DESCRIPTION("QTI VIDEOCC SM8550 Driver");
MODULE_LICENSE("GPL");
