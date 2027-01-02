/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VERMEER_MMCC_H
#define VERMEER_MMCC_H

struct clk_hw;
struct qcom_cc_desc;
struct device;
struct gdsc;
struct regmap;
struct device_node;

int vermeer_pcie0_ref_init(struct device *dev, struct clk_hw *hw);
void vermeer_gcc_prepare(struct device_node *gcc, const struct qcom_cc_desc *desc,
			 struct gdsc *usb, struct regmap *regmap);

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_SM_CAMCC_8550)
void vermeer_camcc_prepare(const struct qcom_cc_desc *desc);
void vermeer_camcc_setup(struct device *dev, const struct qcom_cc_desc *desc);
const struct qcom_cc_desc *vermeer_camcc_desc(void);
#endif
#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_SM_VIDEOCC_8550)
void vermeer_videocc_prepare(const struct qcom_cc_desc *desc);
void vermeer_videocc_setup(struct device *dev, const struct qcom_cc_desc *desc);
#endif

#endif
