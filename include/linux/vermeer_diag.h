/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_DIAG_H
#define _LINUX_VERMEER_DIAG_H

#include <linux/compiler.h>
#include <linux/types.h>

#ifdef CONFIG_SND_SOC_QDSP6_APM
bool vermeer_apm_quiesce(void);
void vermeer_apm_thaw(void);
#else
static inline bool vermeer_apm_quiesce(void) { return false; }
static inline void vermeer_apm_thaw(void) { }
#endif
#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_SUSPEND) && defined(CONFIG_QCOM_STATS)
void vermeer_dsp_s2idle(bool entering);
#else
static inline void vermeer_dsp_s2idle(bool entering) { }
#endif
#ifdef CONFIG_COMMON_CLK
void vermeer_xo_s2idle(bool entering);
#else
static inline void vermeer_xo_s2idle(bool entering) { }
#endif
#if defined(CONFIG_XIAOMI_VERMEER_BOOT_LOG)
void vermeer_ice_note(const char *fmt, ...);
#else
static inline void vermeer_ice_note(const char *fmt, ...) { }
#endif
#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_SUSPEND) && !defined(MODULE)
void vermeer_pm_save(void __iomem *page, u32 phase);
bool vermeer_pm_previous(void __iomem *page, u32 limit, u32 *phase, u32 *seconds);
#endif
void vermeer_probe_adreno_hw(void);
#ifdef CONFIG_XIAOMI_VERMEER
extern bool vermeer_fw_ready;
static inline bool vermeer_wait_for_overlays(void)
{
	return !READ_ONCE(vermeer_fw_ready);
}
#else
static inline bool vermeer_wait_for_overlays(void) { return false; }
#endif
extern void driver_deferred_probe_trigger(void);

#endif /* _LINUX_VERMEER_DIAG_H */
