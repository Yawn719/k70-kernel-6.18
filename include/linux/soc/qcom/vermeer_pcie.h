/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_PCIE_H
#define _SOC_QCOM_VERMEER_PCIE_H

#include <linux/types.h>

struct device;
struct mhi_controller;
struct pci_host_bridge;
struct pci_dev;


#ifdef CONFIG_XIAOMI_VERMEER_PCIE
bool vermeer_pcie_mhi_suspended(struct mhi_controller *cntrl);
bool qcom_pcie_host_ready(struct device *controller, struct pci_host_bridge *bridge);
bool vermeer_pcie_defer_power(struct device *dev);
struct pci_dev *vermeer_pcie_rescan_bridge(struct device *dev);
#else
static inline bool vermeer_pcie_mhi_suspended(struct mhi_controller *cntrl)
{
	return false;
}
static inline bool vermeer_pcie_defer_power(struct device *dev) { return false; }
static inline struct pci_dev *vermeer_pcie_rescan_bridge(struct device *dev)
{
	return NULL;
}
#endif

#endif
