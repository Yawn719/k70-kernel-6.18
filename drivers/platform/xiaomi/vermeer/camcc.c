// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023, Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/of_regulator.h>
#include <linux/string.h>

#include <dt-bindings/clock/qcom,sm8550-camcc.h>
#include <dt-bindings/power/qcom,rpmhpd.h>

#include <linux/of.h>
#include "../../../clk/qcom/clk-regmap.h"
#include "../../../clk/qcom/common.h"
#include "../../../clk/qcom/gdsc.h"
#include "../../../clk/qcom/clk-rcg.h"
#include "mmcc.h"

/*
 * Vermeer (SM8550 / Kalama v2) CamX clock voltage corner tables, dynamic
 * MMCX/MXC corner scaling, qcom_clk_get_voltage() for msm-mmrm, and
 * genpd-backed GDSC regulator bridge for stock camera.ko.
 */
#define CAMCC_RAIL_MMCX		BIT(0)
#define CAMCC_RAIL_MXC		BIT(1)
#define CAMCC_RAIL_MXA		BIT(2)

enum camcc_vdd_idx {
	CAMCC_VDD_LOWER_D1 = 0,
	CAMCC_VDD_LOWER,
	CAMCC_VDD_LOW,
	CAMCC_VDD_LOW_L1,
	CAMCC_VDD_NOMINAL,
	CAMCC_VDD_NUM,
};

static const int camcc_vdd_corners[CAMCC_VDD_NUM] = {
	[CAMCC_VDD_LOWER_D1] = RPMH_REGULATOR_LEVEL_LOW_SVS_D1,
	[CAMCC_VDD_LOWER]    = RPMH_REGULATOR_LEVEL_LOW_SVS,
	[CAMCC_VDD_LOW]      = RPMH_REGULATOR_LEVEL_SVS,
	[CAMCC_VDD_LOW_L1]   = RPMH_REGULATOR_LEVEL_SVS_L1,
	[CAMCC_VDD_NOMINAL]  = RPMH_REGULATOR_LEVEL_NOM,
};

struct camcc_vdd_entry {
	const char *name;
	u8 rails;
	unsigned long rate_max[CAMCC_VDD_NUM];
};

static const struct camcc_vdd_entry camcc_sm8550_vdd_table[] = {
	/* PLLs */
	{ "cam_cc_pll0",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll1",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll2",  CAMCC_RAIL_MXA, { 0, 0, 1285000000, 0, 0 } },
	{ "cam_cc_pll3",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll4",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll5",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll6",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll7",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll8",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll9",  CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll10", CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll11", CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "cam_cc_pll12", CAMCC_RAIL_MXC, { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	/* RCG source clocks (Kalama v2 / SM8550) */
	{ "cam_cc_bps_clk_src",          CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 200000000, 400000000, 480000000, 785000000 } },
	{ "cam_cc_camnoc_axi_clk_src",   CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 300000000, 400000000, 0, 0 } },
	{ "cam_cc_cci_0_clk_src",        CAMCC_RAIL_MMCX,                  { 0, 37500000, 0, 0, 0 } },
	{ "cam_cc_cci_1_clk_src",        CAMCC_RAIL_MMCX,                  { 0, 37500000, 0, 0, 0 } },
	{ "cam_cc_cci_2_clk_src",        CAMCC_RAIL_MMCX,                  { 0, 37500000, 0, 0, 0 } },
	{ "cam_cc_cphy_rx_clk_src",      CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC | CAMCC_RAIL_MXA, { 0, 400000000, 480000000, 0, 0 } },
	{ "cam_cc_cre_clk_src",          CAMCC_RAIL_MMCX,                  { 0, 200000000, 400000000, 480000000, 600000000 } },
	{ "cam_cc_csi0phytimer_clk_src", CAMCC_RAIL_MXC,                   { 0, 400000000, 0, 0, 0 } },
	{ "cam_cc_csi1phytimer_clk_src", CAMCC_RAIL_MXC,                   { 0, 400000000, 0, 0, 0 } },
	{ "cam_cc_csi2phytimer_clk_src", CAMCC_RAIL_MXC,                   { 0, 400000000, 0, 0, 0 } },
	{ "cam_cc_csi3phytimer_clk_src", CAMCC_RAIL_MXC,                   { 0, 400000000, 0, 0, 0 } },
	{ "cam_cc_csi4phytimer_clk_src", CAMCC_RAIL_MXA,                   { 0, 400000000, 0, 0, 0 } },
	{ "cam_cc_csi5phytimer_clk_src", CAMCC_RAIL_MXC,                   { 0, 400000000, 0, 0, 0 } },
	{ "cam_cc_csi6phytimer_clk_src", CAMCC_RAIL_MXC,                   { 0, 400000000, 0, 0, 0 } },
	{ "cam_cc_csi7phytimer_clk_src", CAMCC_RAIL_MXC,                   { 0, 400000000, 0, 0, 0 } },
	{ "cam_cc_csid_clk_src",         CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 400000000, 480000000, 0, 0 } },
	{ "cam_cc_fast_ahb_clk_src",     CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 300000000, 0, 0, 400000000 } },
	{ "cam_cc_icp_clk_src",          CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 400000000, 480000000, 600000000, 0 } },
	{ "cam_cc_ife_0_clk_src",        CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 466000000, 594000000, 675000000, 785000000 } },
	{ "cam_cc_ife_0_dsp_clk_src",    CAMCC_RAIL_MMCX,                  { 0, 466000000, 594000000, 675000000, 785000000 } },
	{ "cam_cc_ife_1_clk_src",        CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 466000000, 594000000, 675000000, 785000000 } },
	{ "cam_cc_ife_1_dsp_clk_src",    CAMCC_RAIL_MMCX,                  { 0, 466000000, 594000000, 675000000, 785000000 } },
	{ "cam_cc_ife_2_clk_src",        CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 466000000, 594000000, 675000000, 785000000 } },
	{ "cam_cc_ife_2_dsp_clk_src",    CAMCC_RAIL_MMCX,                  { 0, 466000000, 594000000, 675000000, 785000000 } },
	{ "cam_cc_ife_lite_clk_src",     CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 400000000, 480000000, 0, 0 } },
	{ "cam_cc_ife_lite_csid_clk_src", CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 400000000, 480000000, 0, 0 } },
	{ "cam_cc_ipe_nps_clk_src",      CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 455000000, 575000000, 675000000, 825000000 } },
	{ "cam_cc_jpeg_clk_src",         CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 200000000, 400000000, 480000000, 600000000 } },
	{ "cam_cc_mclk0_clk_src",        CAMCC_RAIL_MXA,                   { 0, 68571429, 0, 0, 0 } },
	{ "cam_cc_mclk1_clk_src",        CAMCC_RAIL_MXA,                   { 0, 68571429, 0, 0, 0 } },
	{ "cam_cc_mclk2_clk_src",        CAMCC_RAIL_MXA,                   { 0, 68571429, 0, 0, 0 } },
	{ "cam_cc_mclk3_clk_src",        CAMCC_RAIL_MXA,                   { 0, 68571429, 0, 0, 0 } },
	{ "cam_cc_mclk4_clk_src",        CAMCC_RAIL_MXA,                   { 0, 68571429, 0, 0, 0 } },
	{ "cam_cc_mclk5_clk_src",        CAMCC_RAIL_MXA,                   { 0, 68571429, 0, 0, 0 } },
	{ "cam_cc_mclk6_clk_src",        CAMCC_RAIL_MXA,                   { 0, 68571429, 0, 0, 0 } },
	{ "cam_cc_mclk7_clk_src",        CAMCC_RAIL_MXA,                   { 0, 68571429, 0, 0, 0 } },
	{ "cam_cc_qdss_debug_clk_src",   CAMCC_RAIL_MMCX,                  { 0, 75000000, 150000000, 300000000, 0 } },
	{ "cam_cc_sfe_0_clk_src",        CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 466000000, 594000000, 675000000, 785000000 } },
	{ "cam_cc_sfe_1_clk_src",        CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 466000000, 594000000, 675000000, 785000000 } },
	{ "cam_cc_sleep_clk_src",        CAMCC_RAIL_MMCX,                  { 0, 32000, 0, 0, 0 } },
	{ "cam_cc_slow_ahb_clk_src",     CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 80000000, 0, 0, 0 } },
	/* VIDEO_CC clocks queried by MMRM / EVA (stock Kalama v2 tables) */
	{ "video_cc_pll0",               CAMCC_RAIL_MXC,                   { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "video_cc_pll1",               CAMCC_RAIL_MXC,                   { 615000000, 0, 1100000000, 1600000000, 2000000000 } },
	{ "video_cc_mvs0_clk_src",       CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 720000000, 1014000000, 1098000000, 1332000000 } },
	{ "video_cc_mvs1_clk_src",       CAMCC_RAIL_MMCX | CAMCC_RAIL_MXC, { 0, 1050000000, 1350000000, 1500000000, 1650000000 } },
};

static const struct camcc_vdd_entry *camcc_lookup_vdd_entry(const char *name)
{
	size_t i;

	if (!name)
		return NULL;

	for (i = 0; i < ARRAY_SIZE(camcc_sm8550_vdd_table); i++) {
		if (!strcmp(camcc_sm8550_vdd_table[i].name, name))
			return &camcc_sm8550_vdd_table[i];
	}
	return NULL;
}

static int camcc_find_corner(const struct camcc_vdd_entry *e, unsigned long rate)
{
	int i;

	if (!e)
		return -ENOENT;

	if (rate == 0)
		return 0;

	for (i = 0; i < CAMCC_VDD_NUM; i++) {
		if (e->rate_max[i] && rate <= e->rate_max[i])
			return camcc_vdd_corners[i];
	}

	return -EINVAL;
}

int qcom_clk_get_voltage(struct clk *clk, unsigned long rate);

int qcom_clk_get_voltage(struct clk *clk, unsigned long rate)
{
	const struct camcc_vdd_entry *e;
	const char *name;
	int corner;

	if (IS_ERR_OR_NULL(clk))
		return -EINVAL;

	name = __clk_get_name(clk);
	e = camcc_lookup_vdd_entry(name);
	if (!e) {
		/* Non-camcc clock queried by MMRM: report LOW_SVS baseline. */
		return rate ? RPMH_REGULATOR_LEVEL_LOW_SVS : 0;
	}

	corner = camcc_find_corner(e, rate);
	if (corner < 0 && rate > 0)
		return RPMH_REGULATOR_LEVEL_NOM;

	return corner;
}
EXPORT_SYMBOL_GPL(qcom_clk_get_voltage);

struct camcc_vdd_notifier_slot {
	struct notifier_block nb;
	const struct camcc_vdd_entry *entry;
	unsigned int req_corner;
};

static DEFINE_MUTEX(camcc_vdd_lock);
static struct device *camcc_mmcx_dev;
static struct device *camcc_mxc_dev;
static struct device *camcc_mxa_dev;
static unsigned int camcc_cur_mmcx = RPMH_REGULATOR_LEVEL_LOW_SVS;
static unsigned int camcc_cur_mxc = RPMH_REGULATOR_LEVEL_LOW_SVS;
static unsigned int camcc_cur_mxa = RPMH_REGULATOR_LEVEL_LOW_SVS;
static struct camcc_vdd_notifier_slot camcc_vdd_slots[ARRAY_SIZE(camcc_sm8550_vdd_table)];

static int camcc_vdd_update_rails_locked(void)
{
	/* Keep the baseline votes installed by the required OPPs. */
	unsigned int max_mmcx = RPMH_REGULATOR_LEVEL_LOW_SVS;
	unsigned int max_mxc = RPMH_REGULATOR_LEVEL_LOW_SVS;
	unsigned int max_mxa = RPMH_REGULATOR_LEVEL_LOW_SVS;
	size_t i;
	int ret = 0;

	for (i = 0; i < ARRAY_SIZE(camcc_vdd_slots); i++) {
		const struct camcc_vdd_entry *e = camcc_vdd_slots[i].entry;
		unsigned int c = camcc_vdd_slots[i].req_corner;

		if (!e || !c)
			continue;
		if (e->rails & CAMCC_RAIL_MMCX)
			max_mmcx = max(max_mmcx, c);
		if (e->rails & CAMCC_RAIL_MXC)
			max_mxc = max(max_mxc, c);
		if (e->rails & CAMCC_RAIL_MXA)
			max_mxa = max(max_mxa, c);
	}

	if (camcc_mmcx_dev && max_mmcx != camcc_cur_mmcx) {
		ret = dev_pm_genpd_set_performance_state(camcc_mmcx_dev, max_mmcx);
		if (!ret)
			camcc_cur_mmcx = max_mmcx;
	}

	if (!ret && camcc_mxc_dev && max_mxc != camcc_cur_mxc) {
		ret = dev_pm_genpd_set_performance_state(camcc_mxc_dev, max_mxc);
		if (!ret)
			camcc_cur_mxc = max_mxc;
	}

	if (!ret && camcc_mxa_dev && max_mxa != camcc_cur_mxa) {
		ret = dev_pm_genpd_set_performance_state(camcc_mxa_dev, max_mxa);
		if (!ret)
			camcc_cur_mxa = max_mxa;
	}

	return ret;
}

static unsigned int camcc_rate_to_active_corner(const struct camcc_vdd_entry *e,
						unsigned long rate)
{
	int corner;

	/* XO / parked rates do not need an elevated corner vote. */
	if (rate <= 19200000UL)
		return 0;

	corner = camcc_find_corner(e, rate);
	if (corner < 0)
		return RPMH_REGULATOR_LEVEL_NOM;

	return (unsigned int)corner;
}

static int camcc_vdd_clk_notifier(struct notifier_block *nb,
				  unsigned long action, void *data)
{
	struct camcc_vdd_notifier_slot *slot =
		container_of(nb, struct camcc_vdd_notifier_slot, nb);
	struct clk_notifier_data *cnd = data;
	unsigned int new_corner, old_corner, previous_corner;
	int ret = 0;

	mutex_lock(&camcc_vdd_lock);
	new_corner = camcc_rate_to_active_corner(slot->entry, cnd->new_rate);
	old_corner = camcc_rate_to_active_corner(slot->entry, cnd->old_rate);

	switch (action) {
	case PRE_RATE_CHANGE:
		if (new_corner > slot->req_corner) {
			previous_corner = slot->req_corner;
			slot->req_corner = new_corner;
			ret = camcc_vdd_update_rails_locked();
			if (ret) {
				slot->req_corner = previous_corner;
				camcc_vdd_update_rails_locked();
			}
		}
		break;
	case POST_RATE_CHANGE:
		if (new_corner != slot->req_corner) {
			slot->req_corner = new_corner;
			ret = camcc_vdd_update_rails_locked();
		}
		break;
	case ABORT_RATE_CHANGE:
		if (old_corner != slot->req_corner) {
			slot->req_corner = old_corner;
			camcc_vdd_update_rails_locked();
		}
		break;
	default:
		break;
	}
	mutex_unlock(&camcc_vdd_lock);

	return notifier_from_errno(ret);
}

/* Only the board's enumerated RCG2 sources use hardware clock control. */
void vermeer_camcc_prepare(const struct qcom_cc_desc *desc)
{
	static const unsigned int ids[] = {
		CAM_CC_BPS_CLK_SRC,
		CAM_CC_CAMNOC_AXI_CLK_SRC,
		CAM_CC_CCI_0_CLK_SRC,
		CAM_CC_CCI_1_CLK_SRC,
		CAM_CC_CCI_2_CLK_SRC,
		CAM_CC_CPHY_RX_CLK_SRC,
		CAM_CC_CRE_CLK_SRC,
		CAM_CC_CSI0PHYTIMER_CLK_SRC,
		CAM_CC_CSI1PHYTIMER_CLK_SRC,
		CAM_CC_CSI2PHYTIMER_CLK_SRC,
		CAM_CC_CSI3PHYTIMER_CLK_SRC,
		CAM_CC_CSI4PHYTIMER_CLK_SRC,
		CAM_CC_CSI5PHYTIMER_CLK_SRC,
		CAM_CC_CSI6PHYTIMER_CLK_SRC,
		CAM_CC_CSI7PHYTIMER_CLK_SRC,
		CAM_CC_CSID_CLK_SRC,
		CAM_CC_FAST_AHB_CLK_SRC,
		CAM_CC_ICP_CLK_SRC,
		CAM_CC_IFE_0_CLK_SRC,
		CAM_CC_IFE_0_DSP_CLK_SRC,
		CAM_CC_IFE_1_CLK_SRC,
		CAM_CC_IFE_1_DSP_CLK_SRC,
		CAM_CC_IFE_2_CLK_SRC,
		CAM_CC_IFE_2_DSP_CLK_SRC,
		CAM_CC_IFE_LITE_CLK_SRC,
		CAM_CC_IFE_LITE_CSID_CLK_SRC,
		CAM_CC_IPE_NPS_CLK_SRC,
		CAM_CC_JPEG_CLK_SRC,
		CAM_CC_MCLK0_CLK_SRC,
		CAM_CC_MCLK1_CLK_SRC,
		CAM_CC_MCLK2_CLK_SRC,
		CAM_CC_MCLK3_CLK_SRC,
		CAM_CC_MCLK4_CLK_SRC,
		CAM_CC_MCLK5_CLK_SRC,
		CAM_CC_MCLK6_CLK_SRC,
		CAM_CC_MCLK7_CLK_SRC,
		CAM_CC_QDSS_DEBUG_CLK_SRC,
		CAM_CC_SFE_0_CLK_SRC,
		CAM_CC_SFE_1_CLK_SRC,
		CAM_CC_SLOW_AHB_CLK_SRC,
		CAM_CC_XO_CLK_SRC,
	};
	unsigned int i;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;
	for (i = 0; i < ARRAY_SIZE(ids); i++)
		to_clk_rcg2(&desc->clks[ids[i]]->hw)->hw_clk_ctrl = true;
}

void vermeer_camcc_setup(struct device *dev, const struct qcom_cc_desc *desc)
{
	unsigned int registered = 0;
	size_t i, j;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	camcc_mmcx_dev = qcom_gdsc_get_camcc_pd(0);
	camcc_mxc_dev = qcom_gdsc_get_camcc_pd(1);
	camcc_mxa_dev = qcom_gdsc_get_camcc_pd(2);
	dev_info(dev, "camcc vdd scaling: mmcx=%s mxc=%s mxa=%s\n",
		 camcc_mmcx_dev ? dev_name(camcc_mmcx_dev) : "none",
		 camcc_mxc_dev ? dev_name(camcc_mxc_dev) : "none",
		 camcc_mxa_dev ? dev_name(camcc_mxa_dev) : "none");

	for (i = 0; i < desc->num_clks; i++) {
		struct clk_regmap *rclk = desc->clks[i];
		const char *name;
		struct clk *clk;
		int ret;

		if (!rclk || !rclk->hw.core)
			continue;

		/* CCF releases hw.init when qcom_cc_probe registers the clock. */
		name = clk_hw_get_name(&rclk->hw);
		for (j = 0; j < ARRAY_SIZE(camcc_sm8550_vdd_table); j++) {
			if (strcmp(camcc_sm8550_vdd_table[j].name, name))
				continue;

			clk = devm_clk_hw_get_clk(dev, &rclk->hw, "camcc_vdd");
			if (IS_ERR(clk))
				break;

			camcc_vdd_slots[j].entry = &camcc_sm8550_vdd_table[j];
			camcc_vdd_slots[j].nb.notifier_call = camcc_vdd_clk_notifier;
			camcc_vdd_slots[j].req_corner = 0;
			ret = devm_clk_notifier_register(dev, clk,
							 &camcc_vdd_slots[j].nb);
			if (ret) {
				camcc_vdd_slots[j].entry = NULL;
				dev_warn(dev, "could not watch %s: %d\n", name, ret);
			} else {
				registered++;
			}
			break;
		}
	}
	dev_info(dev, "camcc vdd scaling: watching %u clock sources\n", registered);
}

/* Genpd-backed regulator bridge exposing camcc GDSCs for stock camera.ko */
struct camcc_gdsc_reg {
	struct device *dev;
	struct gdsc *gdsc;
	struct regulator_desc rdesc;
	bool enabled;
	bool support_hw_trigger;
	unsigned int mode;
};

static int camcc_gdsc_reg_enable(struct regulator_dev *rdev)
{
	struct camcc_gdsc_reg *reg = rdev_get_drvdata(rdev);
	int ret;

	if (reg->enabled)
		return 0;

	ret = pm_runtime_resume_and_get(reg->dev);
	if (ret < 0)
		return ret;

	reg->enabled = true;
	reg->mode = REGULATOR_MODE_NORMAL;
	return 0;
}

static int camcc_gdsc_reg_disable(struct regulator_dev *rdev)
{
	struct camcc_gdsc_reg *reg = rdev_get_drvdata(rdev);
	int ret;

	if (!reg->enabled)
		return 0;

	if (reg->support_hw_trigger && reg->mode == REGULATOR_MODE_FAST && reg->gdsc) {
		qcom_gdsc_set_hwctrl(reg->gdsc, false);
		reg->mode = REGULATOR_MODE_NORMAL;
	}

	ret = pm_runtime_put_sync(reg->dev);
	if (ret < 0)
		return ret;

	reg->enabled = false;
	return 0;
}

static int camcc_gdsc_reg_is_enabled(struct regulator_dev *rdev)
{
	struct camcc_gdsc_reg *reg = rdev_get_drvdata(rdev);

	return reg->enabled ? 1 : 0;
}

static int camcc_gdsc_reg_set_mode(struct regulator_dev *rdev, unsigned int mode)
{
	struct camcc_gdsc_reg *reg = rdev_get_drvdata(rdev);
	int ret;

	if (!reg->support_hw_trigger) {
		if (mode == REGULATOR_MODE_NORMAL)
			return 0;
		return -EINVAL;
	}

	if (mode != REGULATOR_MODE_FAST && mode != REGULATOR_MODE_NORMAL)
		return -EINVAL;

	if (!reg->gdsc || !reg->enabled) {
		reg->mode = mode;
		return 0;
	}

	ret = qcom_gdsc_set_hwctrl(reg->gdsc, mode == REGULATOR_MODE_FAST);
	if (!ret)
		reg->mode = mode;

	return ret;
}

static unsigned int camcc_gdsc_reg_get_mode(struct regulator_dev *rdev)
{
	struct camcc_gdsc_reg *reg = rdev_get_drvdata(rdev);

	return reg->mode;
}

static const struct regulator_ops camcc_gdsc_reg_ops = {
	.enable = camcc_gdsc_reg_enable,
	.disable = camcc_gdsc_reg_disable,
	.is_enabled = camcc_gdsc_reg_is_enabled,
	.set_mode = camcc_gdsc_reg_set_mode,
	.get_mode = camcc_gdsc_reg_get_mode,
};

#if IS_REACHABLE(CONFIG_SM_VIDEOCC_8550)
struct gdsc *video_cc_sm8550_get_gdsc(u32 id);
#endif

static int camcc_gdsc_reg_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct camcc_gdsc_reg *reg;
	struct regulator_config cfg = { };
	struct regulator_init_data *init_data;
	struct regulator_dev *rdev;
	u32 gdsc_id = U32_MAX;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return -ENODEV;

	reg = devm_kzalloc(dev, sizeof(*reg), GFP_KERNEL);
	if (!reg)
		return -ENOMEM;

	reg->dev = dev;
	reg->mode = REGULATOR_MODE_NORMAL;
	reg->support_hw_trigger = of_property_read_bool(dev->of_node,
							"qcom,support-hw-trigger");

	ret = of_property_read_u32(dev->of_node, "qcom,gdsc-id", &gdsc_id);
	if (ret)
		return ret;
	if (of_device_is_compatible(dev->of_node, "qcom,videocc-gdsc-regulator")) {
#if IS_REACHABLE(CONFIG_SM_VIDEOCC_8550)
		reg->gdsc = video_cc_sm8550_get_gdsc(gdsc_id);
#endif
	} else if (gdsc_id < vermeer_camcc_desc()->num_gdscs) {
		reg->gdsc = vermeer_camcc_desc()->gdscs[gdsc_id];
	}
	if (!reg->gdsc)
		return -EINVAL;

	if (!reg->gdsc->regmap)
		return -EPROBE_DEFER;

	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	reg->rdesc.name = of_get_property(dev->of_node, "regulator-name", NULL);
	if (!reg->rdesc.name)
		reg->rdesc.name = dev_name(dev);
	reg->rdesc.type = REGULATOR_VOLTAGE;
	reg->rdesc.ops = &camcc_gdsc_reg_ops;
	reg->rdesc.owner = THIS_MODULE;
	reg->rdesc.n_voltages = 0;

	init_data = of_get_regulator_init_data(dev, dev->of_node, &reg->rdesc);
	if (!init_data)
		return -ENOMEM;

	init_data->constraints.valid_ops_mask |= REGULATOR_CHANGE_STATUS;
	if (reg->support_hw_trigger) {
		init_data->constraints.valid_ops_mask |= REGULATOR_CHANGE_MODE;
		init_data->constraints.valid_modes_mask |=
			REGULATOR_MODE_NORMAL | REGULATOR_MODE_FAST;
	}

	cfg.dev = dev;
	cfg.of_node = dev->of_node;
	cfg.init_data = init_data;
	cfg.driver_data = reg;

	rdev = devm_regulator_register(dev, &reg->rdesc, &cfg);
	if (IS_ERR(rdev))
		return PTR_ERR(rdev);

	return 0;
}

static const struct of_device_id camcc_gdsc_reg_match[] = {
	{ .compatible = "qcom,camcc-gdsc-regulator" },
	{ .compatible = "qcom,videocc-gdsc-regulator" },
	{ }
};

static struct platform_driver camcc_gdsc_reg_driver = {
	.probe = camcc_gdsc_reg_probe,
	.driver = {
		.name = "camcc-gdsc-regulator",
		.of_match_table = camcc_gdsc_reg_match,
	},
};

module_platform_driver(camcc_gdsc_reg_driver);
