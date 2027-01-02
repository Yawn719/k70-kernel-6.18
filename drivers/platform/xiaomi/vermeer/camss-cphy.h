/* SPDX-License-Identifier: GPL-2.0 */
/*
 * camss-csiphy-3ph-1-0.c
 *
 * Qualcomm MSM Camera Subsystem - CSIPHY Module 3phase v1.0
 *
 * Copyright (c) 2011-2015, The Linux Foundation. All rights reserved.
 * Copyright (C) 2016-2018 Linaro Ltd.
 */
#ifndef VERMEER_CAMSS_CPHY_H
#define VERMEER_CAMSS_CPHY_H

/* The tables use the CAMSS Gen2 register format and module parameters. */
#include <linux/moduleparam.h>
#include <media/vermeer-sensors.h>

static unsigned int cphy_settle = 0x14;
module_param(cphy_settle, uint, 0644);

static unsigned int cphy_lane_mask_override;
module_param(cphy_lane_mask_override, uint, 0644);

static unsigned int cphy_reset_exit = 0x02;
module_param(cphy_reset_exit, uint, 0644);

/* GEN2 2.1.2 3PH C-PHY mode (extracted from stock Redmi K70 SM8550 camera.ko) */
static const struct csiphy_lane_regs lane_regs_sm8550_cphy[] = {
	{0x02F4, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x02F8, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x02FC, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x02F0, 0xEF, 3, CSIPHY_DEFAULT_PARAMS},
	{0x06F4, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x06F8, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x06FC, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x06F0, 0xEF, 3, CSIPHY_DEFAULT_PARAMS},
	{0x0AF4, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0AF8, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0AFC, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0AF0, 0xEF, 3, CSIPHY_DEFAULT_PARAMS},
	{0x0204, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x02E4, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x02E8, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x02EC, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0218, 0x3E, 0, CSIPHY_DEFAULT_PARAMS},
	{0x021C, 0x41, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0220, 0x41, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0224, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0228, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x022C, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0264, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0244, 0xB2, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0310, 0x35, 0, CSIPHY_DEFAULT_PARAMS},
	{0x02BC, 0xD0, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0254, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0240, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0260, 0xA8, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0284, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0290, 0x02, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0604, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x06E4, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x06E8, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x06EC, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0618, 0x3E, 0, CSIPHY_DEFAULT_PARAMS},
	{0x061C, 0x41, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0620, 0x41, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0624, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0628, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x062C, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0664, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0644, 0xB2, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0710, 0x35, 0, CSIPHY_DEFAULT_PARAMS},
	{0x06BC, 0xD0, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0654, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0640, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0660, 0xA8, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0684, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0690, 0x02, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A04, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0AE4, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0AE8, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0AEC, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A18, 0x3E, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A1C, 0x41, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A20, 0x41, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A24, 0x7F, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A28, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A2C, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A64, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A44, 0xB2, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0B10, 0x35, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0ABC, 0xD0, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A54, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A40, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A60, 0xA8, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A84, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A90, 0x02, 0, CSIPHY_DEFAULT_PARAMS},
};

/* GEN2 2.1.2 3PH C-PHY 2.8Gsps datarate table (stock camera.ko datarate_212_2p8Gsps) */
static const struct csiphy_lane_regs datarate_regs_sm8550_cphy[] = {
	{0x0268, 0xF1, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0294, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0288, 0x20, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0278, 0x17, 0, CSIPHY_DEFAULT_PARAMS},
	{0x026C, 0x3D, 0, CSIPHY_DEFAULT_PARAMS},
	{0x028C, 0x30, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0270, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0274, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0668, 0xF1, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0694, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0688, 0x20, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0678, 0x17, 0, CSIPHY_DEFAULT_PARAMS},
	{0x066C, 0x3D, 0, CSIPHY_DEFAULT_PARAMS},
	{0x068C, 0x30, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0670, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0674, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A68, 0xF1, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A94, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A88, 0x20, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A78, 0x17, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A6C, 0x3D, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A8C, 0x30, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A70, 0x01, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A74, 0x00, 10, CSIPHY_DEFAULT_PARAMS},
	{0x020C, 0x21, 0, CSIPHY_SETTLE_CNT_LOWER_BYTE},
	{0x0208, 0x00, 0, CSIPHY_SETTLE_CNT_HIGHER_BYTE},
	{0x0210, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0214, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x060C, 0x21, 0, CSIPHY_SETTLE_CNT_LOWER_BYTE},
	{0x0608, 0x00, 0, CSIPHY_SETTLE_CNT_HIGHER_BYTE},
	{0x0610, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0614, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A0C, 0x21, 0, CSIPHY_SETTLE_CNT_LOWER_BYTE},
	{0x0A08, 0x00, 0, CSIPHY_SETTLE_CNT_HIGHER_BYTE},
	{0x0A10, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
	{0x0A14, 0x00, 0, CSIPHY_DEFAULT_PARAMS},
};

static void vermeer_csiphy_write_regs(struct csiphy_device *csiphy,
				   const struct csiphy_lane_regs *r,
				   int array_size, u16 settle_cnt)
{
	int i;
	u32 val;

	for (i = 0; i < array_size; i++, r++) {
		switch (r->csiphy_param_type) {
		case CSIPHY_SETTLE_CNT_LOWER_BYTE:
			val = settle_cnt & 0xff;
			break;
		case CSIPHY_SETTLE_CNT_HIGHER_BYTE:
			val = (settle_cnt >> 8) & 0xff;
			break;
		case CSIPHY_SKEW_CAL:
			/* TODO: support application of skew from dt flag */
			continue;
		case CSIPHY_DNP_PARAMS:
			continue;
		default:
			val = r->reg_data;
			break;
		}
		writel(val, csiphy->base + r->reg_addr);
		if (r->delay_us)
			udelay(r->delay_us);
	}
}

static void vermeer_cphy_enable(struct csiphy_device *csiphy,
				struct csiphy_lanes_cfg *c, s64 link_freq)
{
	struct csiphy_device_regs *regs = csiphy->regs;
	u16 settle_cnt;
	int i;
	u8 lane_en;
	int var = vermeer_get_cphy_variant();

	settle_cnt = cphy_settle ? cphy_settle :
		     csiphy_settle_cnt_calc(link_freq, csiphy->timer_clk_rate);
	if (var == 4)
		settle_cnt = 0x22;
	else if (var == 5)
		settle_cnt = 0x21;
	else if (var == 6)
		settle_cnt = 0x27;
	else if (var == 8)
		settle_cnt = 0x1e;

	if (cphy_lane_mask_override) {
		lane_en = cphy_lane_mask_override & 0xff;
	} else {
		lane_en = 0;
		for (i = 0; i < c->num_data; i++)
			lane_en |= BIT(c->data[i].pos * 2 + 1);
	}

	/*
	 * Follow stock SM8550 camera.ko CSIPHY v2.1.2 sequence:
	 * 1) Hold reset (0x1000=1) and analog PWRDN (0x1018=0)
	 * 2) Program C-PHY datarate + settle registers
	 * 3) Program 3PH C-PHY lane registers
	 * 4) Program lane enable (0x1014)
	 * 5) Program common regs (0x1084, 0x108C, 0x101C=0x7A, 0x1018=0x01)
	 * 6) Release from reset (0x1000=0x02)
	 */
	writel(0x00, csiphy->base + 0x1018);
	writel(0x01, csiphy->base + 0x1000);
	udelay(10);

	vermeer_csiphy_write_regs(csiphy, datarate_regs_sm8550_cphy,
			       ARRAY_SIZE(datarate_regs_sm8550_cphy),
			       settle_cnt);
	if (var == 4 || var == 6 || var == 8) {
		u32 r278 = (var == 4) ? 0x20 : (var == 6 ? 0x2e : 0x10);
		u32 r270 = (var == 8) ? 0x01 : 0x00;
		u32 r274 = (var == 8) ? 0x00 : 0x03;
		static const u32 bases[3] = { 0x0200, 0x0600, 0x0A00 };

		for (i = 0; i < 3; i++) {
			writel(r278, csiphy->base + bases[i] + 0x78);
			writel(r270, csiphy->base + bases[i] + 0x70);
			writel(r274, csiphy->base + bases[i] + 0x74);
		}
		udelay(10);
	}
	vermeer_csiphy_write_regs(csiphy, lane_regs_sm8550_cphy,
			       ARRAY_SIZE(lane_regs_sm8550_cphy),
			       settle_cnt);

	writel(lane_en, csiphy->base + 0x1014);

	writel(0x00, csiphy->base + 0x1084);
	writel(0x00, csiphy->base + 0x108C);
	udelay(1);
	writel(0x7A, csiphy->base + 0x101C);
	writel(0x01, csiphy->base + 0x1018);

	writel(cphy_reset_exit, csiphy->base + 0x1000);

	/* Disable interrupts */
	for (i = 11; i < 22; i++) {
		writel_relaxed(0, csiphy->base +
			       CSIPHY_3PH_CMN_CSI_COMMON_CTRLn(regs->offset, i));
	}
}

#endif
