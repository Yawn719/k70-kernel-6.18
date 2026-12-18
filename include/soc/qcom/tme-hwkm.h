/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __SOC_QCOM_TME_HWKM_H__
#define __SOC_QCOM_TME_HWKM_H__

#include <linux/errno.h>
#include <linux/kconfig.h>

struct device;

#if IS_REACHABLE(CONFIG_QCOM_TME_HWKM)
int qcom_tme_hwkm_broadcast(struct device *consumer);
#else
static inline int qcom_tme_hwkm_broadcast(struct device *consumer)
{
	return -EOPNOTSUPP;
}
#endif

#endif /* __SOC_QCOM_TME_HWKM_H__ */
