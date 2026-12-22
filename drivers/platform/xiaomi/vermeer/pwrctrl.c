// SPDX-License-Identifier: GPL-2.0-only
/* WCN7850 is behind the SM8550 RC0 downstream bridge. */
#include <linux/mhi.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/pci.h>
#include <linux/pci-pwrctrl.h>
#include <linux/platform_device.h>
#include <linux/soc/qcom/vermeer_pcie.h>

static bool vermeer_wcn7850(struct device *dev)
{
	return of_machine_is_compatible("xiaomi,vermeer") &&
	       of_device_is_compatible(dev->of_node, "pci17cb,1107") &&
	       dev->parent && dev->parent->parent &&
	       of_device_is_compatible(dev->parent->parent->of_node, "qcom,pcie-sm8550");
}

static bool vermeer_wlan_system_sleep;

bool vermeer_wlan_in_system_sleep(void)
{
	return READ_ONCE(vermeer_wlan_system_sleep);
}
EXPORT_SYMBOL_GPL(vermeer_wlan_in_system_sleep);

void vermeer_wlan_set_system_sleep(bool active)
{
	WRITE_ONCE(vermeer_wlan_system_sleep, active);
}
EXPORT_SYMBOL_GPL(vermeer_wlan_set_system_sleep);

bool vermeer_pcie_defer_power(struct device *dev)
{
	/*
	 * The first scan creates the power sequencer synchronously under
	 * pci_lock_rescan_remove(). Never wait for the host here. Defer
	 * before enabling supplies, and retry after the host has bound.
	 */
	return vermeer_wcn7850(dev) &&
	       !qcom_pcie_host_ready(dev->parent->parent, to_pci_host_bridge(dev->parent));
}

/* Called by the power controller worker with pci_lock_rescan_remove held. */
struct pci_dev *vermeer_pcie_rescan_bridge(struct device *dev)
{
	struct pci_host_bridge *host;
	struct pci_dev *port;

	if (!vermeer_wcn7850(dev))
		return NULL;

	host = to_pci_host_bridge(dev->parent);
	list_for_each_entry(port, &host->bus->devices, bus_list) {
		struct pci_bus *bus = port->subordinate;

		/* Only resize the empty bridge which actually contains WLAN. */
		if (bus && dev_of_node(&bus->dev) == dev->of_node->parent &&
		    list_empty(&bus->devices))
			return port;
	}

	return NULL;
}

/*
 * CNSS suspends MHI before disabling the PCI endpoint. By suspend_late
 * MHISTATUS may already be inaccessible. MHI records M3 under pm_lock
 * before waking the suspend waiter and CNSS resumes after resume_early.
 */
bool vermeer_pcie_mhi_suspended(struct mhi_controller *cntrl)
{
	struct device *dev = cntrl->cntrl_dev;
	struct pci_dev *pdev;

	if (!dev_is_pci(dev) || !of_machine_is_compatible("xiaomi,vermeer"))
		return false;

	pdev = to_pci_dev(dev);
	return pdev->vendor == 0x17cb && pdev->device == 0x1107 &&
	       READ_ONCE(cntrl->dev_state) == MHI_STATE_M3;
}
EXPORT_SYMBOL_GPL(vermeer_pcie_mhi_suspended);

int vermeer_wlan_power_cycle(struct pci_dev *pci_dev)
{
	struct platform_device *pwrctrl;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer") || !pci_dev ||
	    pci_dev->vendor != 0x17cb || pci_dev->device != 0x1107 ||
	    !pci_dev->dev.of_node)
		return -ENODEV;

	pwrctrl = of_find_device_by_node(pci_dev->dev.of_node);
	if (!pwrctrl)
		return -ENODEV;

	ret = pci_pwrctrl_pwrseq_power_cycle(&pwrctrl->dev, 100);
	put_device(&pwrctrl->dev);
	if (ret) {
		dev_err(&pci_dev->dev,
			"K70PCIE: Kiwi WLAN power cycle failed: %d\n", ret);
		return ret;
	}

	dev_info(&pci_dev->dev, "K70PCIE: Kiwi WLAN power cycled\n");
	return 0;
}
EXPORT_SYMBOL_GPL(vermeer_wlan_power_cycle);
