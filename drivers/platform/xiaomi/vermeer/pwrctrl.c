// SPDX-License-Identifier: GPL-2.0-only
/* WCN7850 is behind the SM8550 RC0 downstream bridge. */
#include <linux/of.h>
#include <linux/pci.h>
#include <linux/soc/qcom/vermeer_pcie.h>

static bool vermeer_wcn7850(struct device *dev)
{
	return of_machine_is_compatible("xiaomi,vermeer") &&
	       of_device_is_compatible(dev->of_node, "pci17cb,1107") &&
	       dev->parent && dev->parent->parent &&
	       of_device_is_compatible(dev->parent->parent->of_node, "qcom,pcie-sm8550");
}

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
