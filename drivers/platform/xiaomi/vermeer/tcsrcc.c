// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2021, The Linux Foundation. All rights reserved.
 * Copyright (c) 2022, Qualcomm Innovation Center, Inc. All rights reserved.
 * Copyright (c) 2022, Linaro Limited
 */

#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/device.h>
#include <linux/of.h>
#include <dt-bindings/clock/qcom,rpmh.h>

#include "mmcc.h"

/*
 * Vermeer RC0 CLKREF is suppressible. Keep the gate and wake vote while
 * LPASS owns RC0. The AP AUX and RCHNG clocks retain the full XO vote
 * until the handoff, as do any independent users of the normal XO.
 */
int vermeer_pcie0_ref_init(struct device *dev, struct clk_hw *hw)
{
	static struct clk_parent_data parent;
	static struct clk_init_data init;
	struct of_phandle_args spec;
	struct clk *xo;
	int ret;

	if (!hw->init || hw->init->num_parents != 1 || !hw->init->parent_data ||
	    !of_machine_is_compatible("xiaomi,vermeer") ||
	    !of_device_is_compatible(dev->of_node, "qcom,sm8550-tcsr"))
		return 0;

	ret = of_parse_phandle_with_args(dev->of_node, "clocks", "#clock-cells",
					 hw->init->parent_data->index, &spec);
	if (ret)
		return ret;
	if (!of_device_is_compatible(spec.np, "qcom,sm8550-rpmh-clk") ||
	    spec.args_count != 1 || spec.args[0] != RPMH_CXO_CLK) {
		of_node_put(spec.np);
		return 0;
	}

	spec.args[0] = RPMH_CXO_CLK_A;
	xo = of_clk_get_from_provider(&spec);
	of_node_put(spec.np);
	if (IS_ERR(xo))
		return dev_err_probe(dev, PTR_ERR(xo), "cannot get RC0 active XO\n");

	/* The RPMh provider is built in and its clk_hw has static lifetime. */
	init = *hw->init;
	parent = *init.parent_data;
	parent.hw = __clk_get_hw(xo);
	init.parent_data = &parent;
	hw->init = &init;
	clk_put(xo);
	return 0;
}
