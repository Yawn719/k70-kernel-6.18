/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_PCIE_H
#define _SOC_QCOM_VERMEER_PCIE_H

#include <linux/errno.h>
#include <linux/types.h>

struct device;
struct mhi_controller;
struct pci_host_bridge;
struct pci_dev;

#ifdef CONFIG_PCIE_QCOM_VERMEER_DRV
struct clk;
struct phy;

int vermeer_pcie_phy_clks(struct phy *phy, struct clk **aux,
			  struct clk **rchng, struct clk **pipe);
int vermeer_pcie_suspend(struct device *dev, void __iomem *parf,
			 struct phy *phy, struct clk *aux);
int vermeer_pcie_resume(struct device *dev, void __iomem *parf);
int vermeer_pcie_check_link(struct device *dev, void __iomem *parf,
			    void __iomem *status);
#endif


#ifdef CONFIG_XIAOMI_VERMEER_PCIE
bool vermeer_pcie_mhi_suspended(struct mhi_controller *cntrl);
bool qcom_pcie_host_ready(struct device *controller, struct pci_host_bridge *bridge);
bool vermeer_pcie_defer_power(struct device *dev);
struct pci_dev *vermeer_pcie_rescan_bridge(struct device *dev);
int vermeer_pcie_reset_endpoint(struct pci_dev *pci_dev);
int vermeer_wlan_power_cycle(struct pci_dev *pci_dev);
bool vermeer_wlan_in_system_sleep(void);
void vermeer_wlan_set_system_sleep(bool active);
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
static inline int vermeer_pcie_reset_endpoint(struct pci_dev *pci_dev)
{
	return -EOPNOTSUPP;
}
static inline int vermeer_wlan_power_cycle(struct pci_dev *pci_dev)
{
	return -EOPNOTSUPP;
}
static inline bool vermeer_wlan_in_system_sleep(void) { return false; }
static inline void vermeer_wlan_set_system_sleep(bool active) { }
#endif

#endif
