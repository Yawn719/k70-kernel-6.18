/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VERMEER_DISPCC_H
#define VERMEER_DISPCC_H

#include <linux/pm_domain.h>
#include "clk-boot.h"

static void disp_cc_vermeer_sync_state(struct device *dev)
{
	/* Drop boot clock references while the display domains are still on. */
	clk_sync_state(dev);
	of_genpd_sync_state(dev->of_node);
}

static inline bool vermeer_dispcc_match(struct device *dev)
{
	return IS_ENABLED(CONFIG_XIAOMI_VERMEER) && of_machine_is_compatible("xiaomi,vermeer") &&
	       of_device_is_compatible(dev->of_node, "qcom,sm8550-dispcc");
}

static inline void vermeer_dispcc_boot(struct device *dev, struct regmap *map,
				       struct clk_branch *ahb)
{
	static struct clk_init_data ahb_init;

	if (vermeer_dispcc_match(dev))
		vermeer_boot_branch(map, ahb, &ahb_init, false);
}

static inline int vermeer_dispcc_sync_init(struct device *dev)
{
	/* GDSC registration otherwise installs a domain-only callback. */
	if (vermeer_dispcc_match(dev))
		return dev_set_drv_sync_state(dev, disp_cc_vermeer_sync_state);
	return 0;
}

#endif
