// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2021, The Linux Foundation. All rights reserved.
 * Copyright (c) 2022, Qualcomm Innovation Center, Inc. All rights reserved.
 * Copyright (c) 2022, Linaro Limited
 */

#include <linux/clk-provider.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

#include <dt-bindings/clock/qcom,sm8550-gcc.h>

#include "../../../clk/qcom/clk-regmap.h"
#include "../../../clk/qcom/common.h"
#include "../../../clk/qcom/gdsc.h"
#include "../../../clk/qcom/clk-branch.h"
#include "mmcc.h"

static struct clk_branch gcc_camera_ahb_clk = {
	.halt_reg = 0x26004,
	.halt_check = BRANCH_HALT_SKIP,
	.hwcg_reg = 0x26004,
	.hwcg_bit = 1,
	.clkr = {
		.enable_reg = 0x26004,
		.enable_mask = BIT(0),
		.hw.init = &(struct clk_init_data){
			.name = "gcc_camera_ahb_clk",
			.flags = CLK_IS_CRITICAL,
			.ops = &clk_branch2_ops,
		},
	},
};


static bool gcc_vermeer_pcie1_disabled(void)
{
	struct device_node *pcie, *phy;
	bool disabled;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return false;

	pcie = of_find_node_by_path("/soc/pcie@1c08000");
	phy = of_find_node_by_path("/soc/phy@1c0e000");
	disabled = pcie && phy &&
		   of_property_match_string(pcie, "status", "disabled") == 0 &&
		   of_property_match_string(phy, "status", "disabled") == 0;
	of_node_put(phy);
	of_node_put(pcie);

	return disabled;
}

static void gcc_vermeer_usb_phy_handoff(unsigned long *handoff)
{
	struct device_node *usb, *phy;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	/* The USB2-only port has no consumer for the disabled SS PHY. */
	usb = of_find_node_by_path("/soc/usb@a600000");
	phy = of_find_node_by_path("/soc/phy@88e8000");
	if (usb && phy && of_device_is_available(usb) &&
	    of_device_is_compatible(phy, "qcom,sm8550-qmp-usb3-dp-phy") &&
	    of_property_match_string(phy, "status", "disabled") == 0 &&
	    of_property_match_string(usb, "maximum-speed", "high-speed") == 0 &&
	    of_property_match_string(usb, "phy-names", "usb2-phy") == 0 &&
	    of_property_count_strings(usb, "phy-names") == 1) {
		set_bit(GCC_USB3_PRIM_PHY_AUX_CLK, handoff);
		set_bit(GCC_USB3_PRIM_PHY_COM_AUX_CLK, handoff);
	}
	of_node_put(phy);
	of_node_put(usb);
}

static bool gcc_vermeer_dwc3_role(struct device_node *usb)
{
	if (of_property_match_string(usb, "dr_mode", "peripheral") == 0)
		return true;

	/* The same bulk clock owner handles both roles on the UCSI port. */
	return IS_BUILTIN(CONFIG_USB_DWC3_DUAL_ROLE) &&
	       IS_BUILTIN(CONFIG_USB_ROLE_SWITCH) &&
	       of_property_match_string(usb, "dr_mode", "otg") == 0 &&
	       of_property_read_bool(usb, "usb-role-switch") &&
	       of_property_match_string(usb, "role-switch-default-mode",
					"peripheral") == 0;
}

static void gcc_vermeer_dwc3_handoff(struct device_node *gcc, unsigned long *handoff)
{
	static const struct {
		const char *name;
		unsigned int id;
	} clocks[] = {
		{ "cfg_noc", GCC_CFG_NOC_USB3_PRIM_AXI_CLK },
		{ "core", GCC_USB30_PRIM_MASTER_CLK },
		{ "iface", GCC_AGGRE_USB3_PRIM_AXI_CLK },
		{ "mock_utmi", GCC_USB30_PRIM_MOCK_UTMI_CLK },
	};
	struct of_phandle_args clk;
	struct device_node *usb;
	unsigned int i;
	int index;

	if (!IS_ENABLED(CONFIG_XIAOMI_VERMEER) ||
	    !IS_BUILTIN(CONFIG_USB_DWC3_QCOM) ||
	    !of_machine_is_compatible("xiaomi,vermeer"))
		return;

	usb = of_find_node_by_path("/soc/usb@a600000");
	if (!usb)
		return;

	if (!of_device_is_available(usb) ||
	    !of_device_is_compatible(usb, "qcom,sm8550-dwc3") ||
	    !gcc_vermeer_dwc3_role(usb) ||
	    of_property_match_string(usb, "maximum-speed", "high-speed") != 0)
		goto out;

	/* Verify the entire DWC3 bulk clock set before dropping any boot hold. */
	for (i = 0; i < ARRAY_SIZE(clocks); i++) {
		bool match;

		index = of_property_match_string(usb, "clock-names", clocks[i].name);
		if (index < 0 || of_parse_phandle_with_args(usb, "clocks", "#clock-cells",
							    index, &clk))
			goto out;

		match = clk.np == gcc && clk.args_count == 1 && clk.args[0] == clocks[i].id;
		of_node_put(clk.np);
		if (!match)
			goto out;
	}

	/* DWC3 manages these branches across suspend. Keep the sleep clock. */
	for (i = 0; i < ARRAY_SIZE(clocks); i++)
		set_bit(clocks[i].id, handoff);
out:
	of_node_put(usb);
}

static void gcc_vermeer_uart_handoff(struct device_node *gcc, unsigned long *handoff)
{
	struct of_phandle_args clk;
	struct device_node *uart;

	if (!IS_ENABLED(CONFIG_SERIAL_QCOM_GENI_CONSOLE) ||
	    !of_machine_is_compatible("xiaomi,vermeer"))
		return;

	uart = of_find_node_by_path("serial0");
	if (!uart)
		return;

	if (of_device_is_available(uart) &&
	    of_device_is_compatible(uart, "qcom,geni-debug-uart") &&
	    of_property_match_string(uart, "clock-names", "se") == 0 &&
	    !of_parse_phandle_with_args(uart, "clocks", "#clock-cells", 0, &clk)) {
		/* Let serial PM gate the console clock without a second boot vote. */
		if (clk.np == gcc && clk.args_count == 1 &&
		    clk.args[0] == GCC_QUPV3_WRAP1_S7_CLK) {
			set_bit(GCC_QUPV3_WRAP1_S7_CLK, handoff);
			set_bit(GCC_QUPV3_WRAP1_S7_CLK_SRC, handoff);
		}
		of_node_put(clk.np);
	}
	of_node_put(uart);
}

static bool gcc_vermeer_clock_matches(struct device_node *gcc, struct device_node *np,
				      const char *name, unsigned int id)
{
	struct of_phandle_args clk;
	int index = 0;
	bool match;

	if (name)
		index = of_property_match_string(np, "clock-names", name);
	if (index < 0 || of_parse_phandle_with_args(np, "clocks", "#clock-cells", index, &clk))
		return false;

	match = clk.np == gcc && clk.args_count == 1 && clk.args[0] == id;
	of_node_put(clk.np);
	return match;
}

static void gcc_vermeer_pcie0_handoff(struct device_node *gcc, unsigned long *handoff)
{
	struct device_node *phy;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	/* The enabled QMP PHY takes its own rate-change clock reference. */
	phy = of_find_node_by_path("/soc/phy@1c06000");
	if (phy && of_device_is_available(phy) &&
	    of_device_is_compatible(phy, "qcom,sm8550-qmp-gen3x2-pcie-phy") &&
	    gcc_vermeer_clock_matches(gcc, phy, "rchng", GCC_PCIE_0_PHY_RCHNG_CLK))
		set_bit(GCC_PCIE_0_PHY_RCHNG_CLK, handoff);
	of_node_put(phy);
}

static void gcc_vermeer_ufs_handoff(struct device_node *gcc, unsigned long *handoff)
{
	struct device_node *ufs, *phy, *ice;

	if (!IS_BUILTIN(CONFIG_SCSI_UFS_QCOM) || !IS_BUILTIN(CONFIG_PHY_QCOM_QMP_UFS) ||
	    !IS_BUILTIN(CONFIG_QCOM_INLINE_CRYPTO_ENGINE) ||
	    !of_machine_is_compatible("xiaomi,vermeer"))
		return;

	ufs = of_find_node_by_path("/soc/ufshc@1d84000");
	if (!ufs)
		return;

	phy = of_parse_phandle(ufs, "phys", 0);
	ice = of_parse_phandle(ufs, "qcom,ice", 0);
	if (!phy || !ice || !of_device_is_available(ufs) ||
	    !of_device_is_available(phy) || !of_device_is_available(ice) ||
	    !of_device_is_compatible(ufs, "qcom,sm8550-ufshc") ||
	    !of_device_is_compatible(phy, "qcom,sm8550-qmp-ufs-phy") ||
	    !of_device_is_compatible(ice, "qcom,sm8550-inline-crypto-engine") ||
	    of_property_count_strings(ufs, "phy-names") != 1 ||
	    of_property_match_string(ufs, "phy-names", "ufsphy") != 0 ||
	    of_count_phandle_with_args(ice, "clocks", "#clock-cells") != 1 ||
	    !gcc_vermeer_clock_matches(gcc, ufs, "core_clk", GCC_UFS_PHY_AXI_CLK) ||
	    !gcc_vermeer_clock_matches(gcc, ufs, "bus_aggr_clk", GCC_AGGRE_UFS_PHY_AXI_CLK) ||
	    !gcc_vermeer_clock_matches(gcc, ufs, "core_clk_unipro", GCC_UFS_PHY_UNIPRO_CORE_CLK) ||
	    !gcc_vermeer_clock_matches(gcc, phy, "ref_aux", GCC_UFS_PHY_PHY_AUX_CLK) ||
	    !gcc_vermeer_clock_matches(gcc, ice, NULL, GCC_UFS_PHY_ICE_CORE_CLK))
		goto out;

	/* Keep the normal UFS, PHY and ICE driver votes, not the boot copies. */
	set_bit(GCC_UFS_PHY_AXI_CLK, handoff);
	set_bit(GCC_AGGRE_UFS_PHY_AXI_CLK, handoff);
	set_bit(GCC_UFS_PHY_UNIPRO_CORE_CLK, handoff);
	set_bit(GCC_UFS_PHY_PHY_AUX_CLK, handoff);
	set_bit(GCC_UFS_PHY_ICE_CORE_CLK, handoff);
out:
	of_node_put(ice);
	of_node_put(phy);
	of_node_put(ufs);
}

/* The SM8550 has a single GCC. CCF consumes hw.init during registration.
 * Keep copies alive across probe deferral without modifying const ACK data.
 */
void vermeer_gcc_prepare(struct device_node *gcc, const struct qcom_cc_desc *desc,
			 struct gdsc *usb, struct regmap *regmap)
{
	static const unsigned int ids[] = {
		GCC_QMIP_VIDEO_CVP_AHB_CLK,
		GCC_QMIP_VIDEO_CV_CPU_AHB_CLK,
		GCC_USB3_PRIM_PHY_AUX_CLK,
		GCC_USB3_PRIM_PHY_COM_AUX_CLK,
		GCC_QUPV3_WRAP1_S7_CLK,
		GCC_QUPV3_WRAP1_S7_CLK_SRC,
		GCC_PCIE_0_PHY_RCHNG_CLK,
		GCC_UFS_PHY_AXI_CLK,
		GCC_AGGRE_UFS_PHY_AXI_CLK,
		GCC_UFS_PHY_UNIPRO_CORE_CLK,
		GCC_UFS_PHY_PHY_AUX_CLK,
		GCC_UFS_PHY_ICE_CORE_CLK,
		GCC_CFG_NOC_USB3_PRIM_AXI_CLK,
		GCC_USB30_PRIM_MASTER_CLK,
		GCC_AGGRE_USB3_PRIM_AXI_CLK,
		GCC_USB30_PRIM_MOCK_UTMI_CLK,
		GCC_PCIE_1_PHY_RCHNG_CLK,
	};
	static struct clk_init_data copies[ARRAY_SIZE(ids)];
	DECLARE_BITMAP(handoff, GCC_USB3_PRIM_PHY_COM_AUX_CLK + 1);
	unsigned int i;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	desc->clks[GCC_CAMERA_AHB_CLK] = &gcc_camera_ahb_clk.clkr;
	qcom_branch_set_clk_en(regmap, 0x32008);
	qcom_branch_set_clk_en(regmap, 0x32014);

	bitmap_zero(handoff, GCC_USB3_PRIM_PHY_COM_AUX_CLK + 1);
	if (gcc_vermeer_pcie1_disabled())
		set_bit(GCC_PCIE_1_PHY_RCHNG_CLK, handoff);
	gcc_vermeer_pcie0_handoff(gcc, handoff);
	gcc_vermeer_usb_phy_handoff(handoff);
	gcc_vermeer_dwc3_handoff(gcc, handoff);
	gcc_vermeer_uart_handoff(gcc, handoff);
	gcc_vermeer_ufs_handoff(gcc, handoff);

	for (i = 0; i < ARRAY_SIZE(ids); i++) {
		struct clk_hw *hw;

		bool video = ids[i] == GCC_QMIP_VIDEO_CVP_AHB_CLK ||
			     ids[i] == GCC_QMIP_VIDEO_CV_CPU_AHB_CLK;

		if (!video && !test_bit(ids[i], handoff))
			continue;
		hw = &desc->clks[ids[i]]->hw;
		if (WARN_ON_ONCE(!hw->init))
			continue;
		copies[i] = *hw->init;
		copies[i].flags |= video ? CLK_IGNORE_UNUSED : CLK_DONT_HOLD_STATE;
		hw->init = &copies[i];
	}
	usb->pd.flags |= GENPD_FLAG_ACTIVE_WAKEUP;
}
