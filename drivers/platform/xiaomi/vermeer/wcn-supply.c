// SPDX-License-Identifier: GPL-2.0-only
/* Observe the WCN7850 input rails without taking a regulator vote. */
#include <linux/init.h>
#include <linux/of.h>
#include <linux/string.h>
#include <trace/events/regulator.h>

static char rail_names[7][64] __ro_after_init;
static unsigned int nr_rails __ro_after_init;

static void wcn_supply_complete(void *data, const char *name)
{
	unsigned int i;

	for (i = 0; i < nr_rails; i++) {
		if (strcmp(name, rail_names[i]))
			continue;
		/* The rail may be shared. This event does not identify a voter. */
		pr_info_ratelimited("KiwiSupply rail=%s enabled=%d\n", name, !!data);
		break;
	}
}

static int __init wcn_supply_init(void)
{
	struct device_node *pmu;
	struct property *prop;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	pmu = of_find_compatible_node(NULL, NULL, "qcom,wcn7850-pmu");
	if (!pmu || !of_device_is_available(pmu))
		goto put;

	for_each_property_of_node(pmu, prop) {
		struct device_node *rail;
		const char *name;
		const char *suffix = strrchr(prop->name, '-');

		if (!suffix || strcmp(suffix, "-supply"))
			continue;
		rail = of_parse_phandle(pmu, prop->name, 0);
		if (!rail)
			continue;
		if (!of_property_read_string(rail, "regulator-name", &name) &&
		    strscpy(rail_names[nr_rails], name, sizeof(rail_names[0])) > 0)
			nr_rails++;
		of_node_put(rail);
		if (nr_rails == ARRAY_SIZE(rail_names))
			break;
	}
put:
	of_node_put(pmu);
	if (!nr_rails)
		return 0;

	ret = register_trace_regulator_enable_complete(wcn_supply_complete, rail_names);
	if (ret)
		return ret;
	ret = register_trace_regulator_disable_complete(wcn_supply_complete, NULL);
	if (ret) {
		unregister_trace_regulator_enable_complete(wcn_supply_complete, rail_names);
		tracepoint_synchronize_unregister();
	}
	return ret;
}
subsys_initcall(wcn_supply_init);
