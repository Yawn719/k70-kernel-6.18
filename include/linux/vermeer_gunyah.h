/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_GUNYAH_H
#define _LINUX_VERMEER_GUNYAH_H
#include <linux/of.h>

#define VERMEER_VM_GET_STATUS 0x56000017

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && IS_BUILTIN(CONFIG_GUNYAH) && \
	IS_BUILTIN(CONFIG_QCOM_SCM) && IS_BUILTIN(CONFIG_QCOM_MDT_LOADER)
void vermeer_guest_reply(u32 id, u32 error, size_t size);
#else
static inline void vermeer_guest_reply(u32 id, u32 error, size_t size) { }
#endif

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

#if defined(CONFIG_XIAOMI_VERMEER) && IS_BUILTIN(CONFIG_GUNYAH)
bool __init vermeer_gh_probe(void);
int vermeer_gh_tx(u64 cap, size_t size, const void *buf, u64 flags, bool *ready);
int vermeer_gh_rx(u64 cap, void *buf, size_t size, size_t *len, bool *ready);
#else
static inline bool vermeer_gh_probe(void) { return false; }
static inline int vermeer_gh_tx(u64 cap, size_t size, const void *buf, u64 flags, bool *ready)
{
	return -EOPNOTSUPP;
}
static inline int vermeer_gh_rx(u64 cap, void *buf, size_t size, size_t *len, bool *ready)
{
	return -EOPNOTSUPP;
}
#endif
#endif
