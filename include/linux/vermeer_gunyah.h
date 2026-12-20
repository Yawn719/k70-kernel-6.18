/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_GUNYAH_H
#define _LINUX_VERMEER_GUNYAH_H
#include <linux/of.h>

static inline bool vermeer_legacy_rm(void)
{
	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER) &&
	    of_machine_is_compatible("xiaomi,vermeer")) {
		struct device_node *np __free(device_node) =
			of_find_node_by_path("/hypervisor/resource-manager");

		return np && of_property_read_bool(np, "xiaomi,vermeer-legacy-rm");
	}
	return false;
}
#endif
