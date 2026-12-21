/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _VERMEER_GUEST_LOG_H
#define _VERMEER_GUEST_LOG_H

#include <linux/init.h>
#include <linux/kconfig.h>

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && IS_BUILTIN(CONFIG_GUNYAH) && \
	IS_BUILTIN(CONFIG_QCOM_SCM) && IS_BUILTIN(CONFIG_QCOM_MDT_LOADER)
void __init vermeer_guest_log_init(const void *abl, const void *target);
struct gunyah_rm;
const char *vermeer_guest_log_query(struct gunyah_rm *rm);
void vermeer_guest_log_begin(void);
const char *vermeer_guest_log_end(void);
#else
static inline void vermeer_guest_log_init(const void *abl, const void *target) { }
#endif
#endif
