/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_DIAG_H
#define _LINUX_VERMEER_DIAG_H

#include <linux/types.h>

#ifdef CONFIG_PCIE_QCOM_VERMEER_DRV
struct clk;
struct phy;
struct device;

bool vermeer_mc_in_m3(void);
int vermeer_pcie_phy_clks(struct phy *phy, struct clk **aux,
			  struct clk **rchng, struct clk **pipe);
int vermeer_pcie_suspend(struct device *dev, void __iomem *parf,
			 struct phy *phy, struct clk *aux);
int vermeer_pcie_resume(struct device *dev, void __iomem *parf);
#endif

enum vermeer_open_kind {
	VERMEER_OPEN_SMCI = 0,
	VERMEER_OPEN_HEAP,
	VERMEER_OPEN_HEAP_TA,
	VERMEER_OPEN_KINDS,
};

struct vermeer_open_note {
	char exe[32];
	int pid;
	int rc;
	unsigned int count;
};

extern struct vermeer_open_note vermeer_open_notes[VERMEER_OPEN_KINDS];
extern int vermeer_qsee_exec_count;
extern int vermeer_qsee_exec_pid;
extern int vermeer_qseecomd_exec_count;
extern int vermeer_qseecomd_exec_pid;

enum vermeer_diag_target {
	VERMEER_DIAG_NONE,
	VERMEER_DIAG_QSEE,
	VERMEER_DIAG_KEYMINT,
	VERMEER_DIAG_QCD,
	VERMEER_DIAG_COUNT,
};

enum vermeer_diag_target vermeer_diag_current_target(void);
void vermeer_diag_log(enum vermeer_diag_target target, const char *source,
		      const char *msg, unsigned int priority);
extern int vermeer_vold_tgid;
void vermeer_logfs_flush_now(void);
#if defined(CONFIG_QCOM_RPMH) && defined(CONFIG_ATH12K)
void vermeer_mc_idle_m3(bool active);
#else
static inline void vermeer_mc_idle_m3(bool active) { }
#endif

#ifdef CONFIG_QCOM_RPMH
void vermeer_mc_window(bool entering);
#else
static inline void vermeer_mc_window(bool entering) { }
#endif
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
void vermeer_gfx_exec(const char *path);
const char *vermeer_gfx_service(void);
void vermeer_ice_note(const char *fmt, ...);
void vermeer_probe_adreno_hw(void);
extern bool vermeer_fw_ready;
extern void driver_deferred_probe_trigger(void);

void vermeer_display_set_panel_fps(u32 fps);

#endif /* _LINUX_VERMEER_DIAG_H */
