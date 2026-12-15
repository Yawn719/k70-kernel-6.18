// SPDX-License-Identifier: GPL-2.0-only
/* AP sleep notifications for the Qualcomm sensor execution environment. */
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/soc/qcom/smem_state.h>
#include <linux/suspend.h>

/* Kalama uses bit 12 of the dedicated sleepstate entry, not master-kernel. */
#define AP_AWAKE	BIT(12)

struct smp2p_sleepstate {
	struct device *dev;
	struct qcom_smem_state *state;
	struct notifier_block pm;
};

static int sleepstate_notify(struct notifier_block *nb, unsigned long event, void *data)
{
	struct smp2p_sleepstate *ss = container_of(nb, struct smp2p_sleepstate, pm);
	int ret;

	if (event != PM_SUSPEND_PREPARE && event != PM_POST_SUSPEND)
		return NOTIFY_DONE;

	ret = qcom_smem_state_update_bits(ss->state, AP_AWAKE,
					 event == PM_POST_SUSPEND ? AP_AWAKE : 0);
	if (ret)
		dev_warn_ratelimited(ss->dev, "sleep notification %lu failed: %d\n",
				     event, ret);

	/* Never block the rest of the resume chain on a remote failure. */
	return NOTIFY_DONE;
}

static irqreturn_t sleepstate_irq(int irq, void *data)
{
	struct smp2p_sleepstate *ss = data;

	pm_wakeup_event(ss->dev, 200);
	return IRQ_HANDLED;
}

static int sleepstate_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct smp2p_sleepstate *ss;
	unsigned int bit;
	int irq, ret;

	ss = devm_kzalloc(dev, sizeof(*ss), GFP_KERNEL);
	if (!ss)
		return -ENOMEM;

	ss->dev = dev;
	ss->state = devm_qcom_smem_state_get(dev, NULL, &bit);
	if (IS_ERR(ss->state))
		return dev_err_probe(dev, PTR_ERR(ss->state), "missing sleepstate entry\n");

	/* The vendor binding uses a zero placeholder for the fixed protocol. */
	if (bit)
		return -EINVAL;

	irq = platform_get_irq_byname(pdev, "smp2p-sleepstate-in");
	if (irq < 0)
		return irq;

	ret = devm_device_init_wakeup(dev);
	if (ret)
		return ret;

	ret = devm_request_threaded_irq(dev, irq, NULL, sleepstate_irq,
					IRQF_ONESHOT | IRQF_TRIGGER_RISING,
					dev_name(dev), ss);
	if (ret)
		return dev_err_probe(dev, ret, "cannot request SEE notification\n");

	ret = qcom_smem_state_update_bits(ss->state, AP_AWAKE, AP_AWAKE);
	if (ret)
		return dev_err_probe(dev, ret, "cannot advertise AP awake\n");

	platform_set_drvdata(pdev, ss);
	ss->pm.notifier_call = sleepstate_notify;
	ss->pm.priority = INT_MAX;
	return register_pm_notifier(&ss->pm);
}

static void sleepstate_remove(struct platform_device *pdev)
{
	struct smp2p_sleepstate *ss = platform_get_drvdata(pdev);

	unregister_pm_notifier(&ss->pm);
	qcom_smem_state_update_bits(ss->state, AP_AWAKE, AP_AWAKE);
}

static const struct of_device_id sleepstate_match[] = {
	{ .compatible = "qcom,smp2p-sleepstate" },
	{ }
};
MODULE_DEVICE_TABLE(of, sleepstate_match);

static struct platform_driver sleepstate_driver = {
	.probe = sleepstate_probe,
	.remove = sleepstate_remove,
	.driver = {
		.name = "qcom-smp2p-sleepstate",
		.of_match_table = sleepstate_match,
	},
};
module_platform_driver(sleepstate_driver);

MODULE_DESCRIPTION("Qualcomm SMP2P AP sleep state notifications");
MODULE_LICENSE("GPL");
