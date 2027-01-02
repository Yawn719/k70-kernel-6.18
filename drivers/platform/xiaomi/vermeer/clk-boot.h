/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __QCOM_VERMEER_BOOT_H__
#define __QCOM_VERMEER_BOOT_H__

#include <linux/of.h>
#include <linux/regmap.h>
#include "../../../clk/qcom/clk-branch.h"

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

/* CCF consumes hw.init at registration. Keep the original const descriptors
 * intact and give each selected branch its own provider-lifetime copy.
 */
static inline void vermeer_boot_branch(struct regmap *map, struct clk_branch *branch,
				       struct clk_init_data *copy, bool always_on)
{
	struct clk_hw *hw = &branch->clkr.hw;

	if (!hw->init)
		return;
	*copy = *hw->init;
	if (always_on)
		copy->flags |= CLK_DONT_HOLD_STATE;
	else
		vermeer_branch_boot_state(map, branch, copy);
	hw->init = copy;
}

static inline void vermeer_gpucc_boot(struct regmap *map, struct clk_branch *aon,
				      struct clk_branch *gmu, struct clk_branch *hub,
				      struct clk_branch *cxo)
{
	static struct clk_init_data aon_init, gmu_init, hub_init, cxo_init;

	if (!IS_ENABLED(CONFIG_XIAOMI_VERMEER) || !of_machine_is_compatible("xiaomi,vermeer"))
		return;

	/* The AON branch has no disable op. Avoid pinning its parent for firmware. */
	vermeer_boot_branch(map, aon, &aon_init, true);
	vermeer_boot_branch(map, gmu, &gmu_init, false);
	vermeer_boot_branch(map, hub, &hub_init, false);
	vermeer_boot_branch(map, cxo, &cxo_init, false);
}

#endif
