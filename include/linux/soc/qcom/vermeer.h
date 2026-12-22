/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_H
#define _SOC_QCOM_VERMEER_H

#include <linux/compiler.h>
#include <linux/types.h>

struct device;
struct rproc;

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_QCOM_Q6V5_PAS) && !defined(MODULE)
bool vermeer_cdsp_manual(struct device *dev);
int vermeer_cdsp_register(struct rproc *rproc);
void vermeer_cdsp_unregister(struct rproc *rproc);
#else
static inline bool vermeer_cdsp_manual(struct device *dev) { return false; }
static inline int vermeer_cdsp_register(struct rproc *rproc) { return 0; }
static inline void vermeer_cdsp_unregister(struct rproc *rproc) { }
#endif

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_SUSPEND) && !defined(MODULE)
void vermeer_pm_counts(u32 aosd, u32 cxsd, u32 ddr);
void vermeer_sleep_offsets(void __iomem *base, resource_size_t start,
			   resource_size_t size, size_t *soc, size_t *ddr);
#else
static inline void vermeer_pm_counts(u32 aosd, u32 cxsd, u32 ddr) { }
static inline void vermeer_sleep_offsets(void __iomem *base, resource_size_t start,
					 resource_size_t size, size_t *soc, size_t *ddr) { }
#endif

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_BT)
bool vermeer_hci_full_acl(const struct device *parent);
#else
static inline bool vermeer_hci_full_acl(const struct device *parent)
{
	return false;
}
#endif

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_BT) && \
	defined(CONFIG_NETFILTER_XT_TARGET_TCPMSS)
u16 vermeer_pan_mss(const char *ifname, u16 mss);
#else
static inline u16 vermeer_pan_mss(const char *ifname, u16 mss)
{
	return mss;
}
#endif

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_COMMON_CLK) && !defined(MODULE)
void vermeer_xo_summary(char *buf, size_t size);
#else
static inline void vermeer_xo_summary(char *buf, size_t size) { }
#endif

#ifdef CONFIG_XIAOMI_VERMEER
void vermeer_compat_release(char *release, size_t len);
bool vermeer_in_recovery(void);
extern bool vermeer_skyward;
extern bool vermeer_firmware_mnt_ready;
static inline bool vermeer_wait_for_firmware(void)
{
	return !READ_ONCE(vermeer_firmware_mnt_ready);
}
#else
static inline void vermeer_compat_release(char *release, size_t len) { }
static inline bool vermeer_wait_for_firmware(void)
{
	return false;
}
#endif

#endif
