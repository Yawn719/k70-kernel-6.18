// SPDX-License-Identifier: GPL-2.0-only
/* Select the N11 firmware pair while the ABL bootconfig is still available. */
#include <linux/bootconfig.h>
#include <linux/init.h>
#include <linux/of.h>
#include <linux/string.h>

static int __init vermeer_wlan_init(void)
{
	static struct property bdf = {
		.name = "bdf-names",
		.value = "bd_n11.elf",
		.length = sizeof("bd_n11.elf"),
	};
	static struct property regdb = {
		.name = "xiaomi,regdb-name",
		.value = "regdb_xiaomi.bin",
		.length = sizeof("regdb_xiaomi.bin"),
	};
	struct device_node *np;
	const char *sku, *hwc;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;

	sku = xbc_find_value("androidboot.hardware.sku", NULL);
	hwc = xbc_find_value("androidboot.hwc", NULL);
	if (!sku || strcmp(sku, "vermeer") || !hwc || strcmp(hwc, "CN"))
		return 0;

	np = of_find_compatible_node(NULL, NULL, "qcom,cnss-kiwi");
	if (!np)
		return 0;

	/* Both properties outlive init and are read by the modular CNSS2. */
	ret = of_add_property(np, &bdf);
	if (!ret) {
		ret = of_add_property(np, &regdb);
		if (ret)
			of_remove_property(np, &bdf);
	}
	of_node_put(np);
	if (ret)
		pr_warn("Vermeer WLAN: cannot select N11 firmware (%d)\n", ret);
	return ret;
}
device_initcall(vermeer_wlan_init);
