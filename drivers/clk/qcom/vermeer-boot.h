/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __QCOM_VERMEER_BOOT_H__
#define __QCOM_VERMEER_BOOT_H__

#include <linux/of.h>
#include <linux/regmap.h>
#include "clk-branch.h"

/*
 * Firmware can leave a branch vote set behind a powered-down domain.
 * Only skip CCF's temporary boot reference when the CBCR confirms that
 * the branch is halted. Real consumers still use normal branch operations.
 */
static inline void vermeer_branch_boot_state(struct regmap *map, struct clk_branch *branch,
					     struct clk_init_data *init)
{
	u32 val;

	if (!IS_ENABLED(CONFIG_XIAOMI_VERMEER) || !of_machine_is_compatible("xiaomi,vermeer"))
		return;

	init->flags &= ~CLK_DONT_HOLD_STATE;
	if (!regmap_read(map, branch->halt_reg, &val) &&
	    (val & CBCR_CLOCK_ENABLE) && (val & CBCR_CLK_OFF) &&
	    FIELD_GET(CBCR_NOC_FSM_STATUS, val) != FSM_STATUS_ON)
		init->flags |= CLK_DONT_HOLD_STATE;
}

#endif
