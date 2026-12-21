/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_PCIE_H
#define _SOC_QCOM_VERMEER_PCIE_H

#include <linux/types.h>

struct device;
struct pci_host_bridge;
struct pci_dev;

#ifdef CONFIG_PCIE_QCOM_VERMEER_DRV
int vermeer_pcie_check_link(struct device *dev, void __iomem *parf, void __iomem *status);
#endif

#ifdef CONFIG_XIAOMI_VERMEER_PCIE
bool qcom_pcie_host_ready(struct device *controller, struct pci_host_bridge *bridge);
bool vermeer_pcie_defer_power(struct device *dev);
struct pci_dev *vermeer_pcie_rescan_bridge(struct device *dev);
#else
static inline bool vermeer_pcie_defer_power(struct device *dev) { return false; }
static inline struct pci_dev *vermeer_pcie_rescan_bridge(struct device *dev)
{
	return NULL;
}
#endif

#endif
