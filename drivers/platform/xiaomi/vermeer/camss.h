/* SPDX-License-Identifier: GPL-2.0 */
#ifndef VERMEER_CAMSS_H
#define VERMEER_CAMSS_H

#include <linux/device.h>
#include <linux/of.h>
#include <linux/string.h>

static inline bool vermeer_camss(const struct device *dev)
{
	return IS_ENABLED(CONFIG_XIAOMI_VERMEER) &&
	       of_machine_is_compatible("xiaomi,vermeer") &&
	       of_device_is_compatible(dev->of_node, "qcom,sm8550-camss");
}

static inline void vermeer_camss_bw(const struct device *dev, const char *name,
				    u32 *avg, u32 *peak)
{
	if (vermeer_camss(dev) && !strcmp(name, "hf_0_mnoc")) {
		*avg = 4194304;
		*peak = 8388608;
	}
}
#endif
