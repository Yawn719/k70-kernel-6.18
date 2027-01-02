/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2022-2023 Qualcomm Innovation Center, Inc. All rights reserved.
 * Copyright (c) 2014-2021 The Linux Foundation. All rights reserved.
 * Copyright (C) 2013 Red Hat
 * Author: Rob Clark <robdclark@gmail.com>
 */

#ifndef VERMEER_DPU_COLOR_H
#define VERMEER_DPU_COLOR_H

#include <linux/of.h>
#include <drm/drm_color_mgmt.h>

/* Private to the MSM DPU driver. The SM8550 DSPPs share this GC layout. */
#define VERMEER_GAMMA_SIZE 1024
#define VERMEER_GC_BASE 0x17c0
#define VERMEER_GC_FLUSH BIT(5)

static inline bool vermeer_dpu_color(const struct dpu_kms *kms)
{
	return IS_ENABLED(CONFIG_XIAOMI_VERMEER) && kms->catalog == &dpu_sm8550_cfg &&
	       of_machine_is_compatible("xiaomi,vermeer");
}

/* Replay each DSPP on its first atomic flush after power collapse. */
static inline void vermeer_dpu_color_suspend(struct dpu_kms *kms)
{
	unsigned int i;

	if (!vermeer_dpu_color(kms))
		return;

	for (i = 0; i < ARRAY_SIZE(kms->rm.dspp_blks); i++) {
		struct dpu_hw_blk *blk = kms->rm.dspp_blks[i];

		if (blk)
			to_dpu_hw_dspp(blk)->color_dirty = true;
	}
}

static inline u32 dpu_ctm_to_s3_15(u64 val)
{
	u32 mag = ((val & ~BIT_ULL(63)) >> 17) & GENMASK(17, 0);

	if (val & BIT_ULL(63))
		return (u32)(-(s32)mag);
	return mag;
}

static inline void vermeer_pcc_coeff(const struct drm_color_ctm *ctm,
				     struct dpu_hw_pcc_cfg *cfg)
{
	cfg->r.r = dpu_ctm_to_s3_15(ctm->matrix[0]);
	cfg->r.g = dpu_ctm_to_s3_15(ctm->matrix[1]);
	cfg->r.b = dpu_ctm_to_s3_15(ctm->matrix[2]);

	cfg->g.r = dpu_ctm_to_s3_15(ctm->matrix[3]);
	cfg->g.g = dpu_ctm_to_s3_15(ctm->matrix[4]);
	cfg->g.b = dpu_ctm_to_s3_15(ctm->matrix[5]);

	cfg->b.r = dpu_ctm_to_s3_15(ctm->matrix[6]);
	cfg->b.g = dpu_ctm_to_s3_15(ctm->matrix[7]);
	cfg->b.b = dpu_ctm_to_s3_15(ctm->matrix[8]);
}

static inline u32 vermeer_gamma_pair(u16 even, u16 odd)
{
	return drm_color_lut_extract(even, 10) | (drm_color_lut_extract(odd, 10) << 16);
}

/* The native PCC callback has already staged the top-level DSPP flush.
 * Add GC to the same sub-block mask before the atomic kickoff.
 */
static inline void vermeer_program_gamma(struct dpu_hw_dspp *dspp, struct dpu_hw_ctl *ctl,
					  const struct drm_property_blob *blob)
{
	struct dpu_hw_blk_reg_map *hw = &dspp->hw;
	const struct drm_color_lut *lut;
	const u32 base = VERMEER_GC_BASE;
	unsigned int i;

	if (dspp->idx < DSPP_0 || dspp->idx >= DSPP_MAX)
		return;

	if (blob) {
		lut = blob->data;
		DPU_REG_WRITE(hw, base + 0x08, 0);
		DPU_REG_WRITE(hw, base + 0x10, 0);
		DPU_REG_WRITE(hw, base + 0x18, 0);

		/* C0/C1/C2 are green, blue and red. Two 10-bit samples per write. */
		for (i = 0; i < VERMEER_GAMMA_SIZE; i += 2) {
			const struct drm_color_lut *a = &lut[i], *b = &lut[i + 1];

			DPU_REG_WRITE(hw, base + 0x04, vermeer_gamma_pair(a->green, b->green));
			DPU_REG_WRITE(hw, base + 0x0c, vermeer_gamma_pair(a->blue, b->blue));
			DPU_REG_WRITE(hw, base + 0x14, vermeer_gamma_pair(a->red, b->red));
		}
		DPU_REG_WRITE(hw, base + 0x1c, BIT(0));
	}
	DPU_REG_WRITE(hw, base, blob ? BIT(0) : 0);
	ctl->pending_dspp_flush_mask[dspp->idx - DSPP_0] |= VERMEER_GC_FLUSH;
}

#endif
