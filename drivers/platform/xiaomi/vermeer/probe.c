// SPDX-License-Identifier: GPL-2.0-only
/* Vermeer platform device binding and remote processor diagnostics. */
#include <linux/init.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/pm_wakeup.h>
#include <linux/vermeer_diag.h>

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_ANDROID_VENDOR_HOOKS) && \
	IS_BUILTIN(CONFIG_REMOTEPROC)
#include <linux/remoteproc.h>
#include <trace/hooks/remoteproc.h>

/* Also called for offline processors. This does not establish recovery success. */
static void vermeer_rproc_recovery(void *unused, struct rproc *rproc)
{
	dev_info_ratelimited(&rproc->dev, "Vermeer recovery callback crashes=%u state=%d\n",
			     READ_ONCE(rproc->crash_cnt), READ_ONCE(rproc->state));
}

static int __init vermeer_recovery_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	return register_trace_android_vh_rproc_recovery(vermeer_rproc_recovery, NULL);
}
subsys_initcall(vermeer_recovery_init);
#endif

static void vermeer_smp2p_disable(void *data)
{
	device_wakeup_disable(data);
}

/* SMP2P has installed its wake IRQ by BUS_NOTIFY_BOUND_DRIVER. Attaching
 * a wakeup source here also attaches that IRQ, before the bind uevent.
 */
static void vermeer_smp2p_wake(struct device *dev)
{
	int ret;

	if (!of_device_is_compatible(dev->of_node, "qcom,smp2p") ||
	    !of_property_read_bool(dev->of_node, "wakeup-source") ||
	    device_may_wakeup(dev))
		return;

	ret = device_wakeup_enable(dev);
	if (!ret)
		ret = devm_add_action_or_reset(dev, vermeer_smp2p_disable, dev);
	if (ret)
		dev_warn(dev, "failed to enable SMP2P wakeup: %d\n", ret);
}

/* Driver core holds the device lock. Only request asynchronous runtime PM
 * after the native CCI driver has registered all its I2C adapters.
 */
static int vermeer_platform_bound(struct notifier_block *nb, unsigned long event, void *data)
{
	struct device *dev = data;

	if (event != BUS_NOTIFY_BOUND_DRIVER || !dev->driver || !dev->of_node)
		return NOTIFY_DONE;

	if (!strcmp(dev->driver->name, "qcom_smp2p")) {
		vermeer_smp2p_wake(dev);
	} else if (!strcmp(dev->driver->name, "i2c-qcom-cci")) {
		pm_runtime_mark_last_busy(dev);
		pm_request_autosuspend(dev);
	} else if (!strcmp(dev->driver->name, "qcom-llcc") &&
		   of_device_is_compatible(dev->of_node, "qcom,sm8550-llcc")) {
		vermeer_ice_note("llcc(rc=0); ");
	}
	return NOTIFY_DONE;
}

static struct notifier_block vermeer_platform_nb = {
	.notifier_call = vermeer_platform_bound,
};

static int __init vermeer_platform_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	return bus_register_notifier(&platform_bus_type, &vermeer_platform_nb);
}
subsys_initcall(vermeer_platform_init);
