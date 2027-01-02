/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_H
#define _SOC_QCOM_VERMEER_H

#include <linux/compiler.h>
#include <linux/types.h>

struct device;
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
struct dentry;
struct resource;
struct qmp;
struct vermeer_votes;
#ifdef CONFIG_QCOM_SCM
void vermeer_cpuss_boundary(const char *phase, u32 seq);
#else
static inline void vermeer_cpuss_boundary(const char *phase, u32 seq) {}
#endif
void vermeer_pd_boundary(const char *phase);
void vermeer_freqsync(struct vermeer_votes *v, bool acquired);
void vermeer_ddr_boundary(struct vermeer_votes *v, const char *phase);
void vermeer_snapshot_votes(struct vermeer_votes *v, bool resume);
struct vermeer_votes *
vermeer_sleep_debugfs(struct device *dev, struct dentry *root, void __iomem *base,
		      const struct resource *res, struct qmp *qmp);
#endif

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_BT)
bool vermeer_is_wcn7850_bt(const struct device *parent);
int vermeer_bt_prepare(struct device *dev);
#else
static inline int vermeer_bt_prepare(struct device *dev) { return 0; }
static inline bool vermeer_is_wcn7850_bt(const struct device *parent)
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
