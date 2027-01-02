/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VERMEER_SMMU_H
#define VERMEER_SMMU_H

struct device;
struct list_head;
struct iommu_domain;
struct io_pgtable_cfg;
struct arm_smmu_domain;

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_ARM_SMMU)
int vermeer_smmu_window(struct device *dev, struct iommu_domain *domain);
void vermeer_smmu_reserve(struct device *dev, struct list_head *head);
#else
static inline int vermeer_smmu_window(struct device *dev, struct iommu_domain *domain)
{
	return 0;
}
static inline void vermeer_smmu_reserve(struct device *dev, struct list_head *head) {}
#endif

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_ARM_SMMU) && \
	defined(CONFIG_ARM_SMMU_QCOM) && defined(CONFIG_QCOM_SCM)
void vermeer_sec_pt_setup(struct arm_smmu_domain *domain, struct io_pgtable_cfg *cfg,
			  struct device *dev, int cbndx);
#else
static inline void vermeer_sec_pt_setup(struct arm_smmu_domain *domain, struct io_pgtable_cfg *cfg,
					struct device *dev, int cbndx) {}
#endif
#endif
