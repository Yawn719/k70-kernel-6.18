// SPDX-License-Identifier: GPL-2.0-only
/*
 * Goodix optical in-display fingerprint driver for Xiaomi Redmi K70 (vermeer)
 * Implements the exact /dev/goodix_fp ioctl + netlink protocol 25 ABI
 * required by stock libgf_hal.so / mfp-daemon.
 */

#include <linux/cdev.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/init.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/ioctl.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/netlink.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/regulator/consumer.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <net/net_namespace.h>
#include <net/sock.h>

#define GF_DEV_NAME		"goodix_fp"
#define GF_CLASS_NAME		"goodix_fp"
#define GF_INPUT_NAME		"uinput-goodix"

#define GF_NETLINK_PROTO	25
#define GF_NET_EVENT_IRQ	1
#define GF_WAKELOCK_HOLD_MS	2000

#define GF_IOC_MAGIC		'g'
#define GF_IOC_INIT		_IOR(GF_IOC_MAGIC, 0, u8)
#define GF_IOC_EXIT		_IO(GF_IOC_MAGIC, 1)
#define GF_IOC_RESET		_IO(GF_IOC_MAGIC, 2)
#define GF_IOC_ENABLE_IRQ	_IO(GF_IOC_MAGIC, 3)
#define GF_IOC_DISABLE_IRQ	_IO(GF_IOC_MAGIC, 4)
#define GF_IOC_ENABLE_SPI_CLK	_IOW(GF_IOC_MAGIC, 5, u32)
#define GF_IOC_DISABLE_SPI_CLK	_IO(GF_IOC_MAGIC, 6)
#define GF_IOC_ENABLE_POWER	_IO(GF_IOC_MAGIC, 7)
#define GF_IOC_DISABLE_POWER	_IO(GF_IOC_MAGIC, 8)
#define GF_IOC_INPUT_KEY_EVENT	_IOW(GF_IOC_MAGIC, 9, struct gf_key)
#define GF_IOC_SLEEP		_IO(GF_IOC_MAGIC, 10)
#define GF_IOC_GET_FW_INFO	_IOR(GF_IOC_MAGIC, 11, u8)
#define GF_IOC_REMOVE		_IO(GF_IOC_MAGIC, 12)
#define GF_IOC_CHIP_INFO	_IOW(GF_IOC_MAGIC, 13, struct gf_ioc_chip_info)
#define GF_IOC_NAV_EVENT	_IOW(GF_IOC_MAGIC, 14, u32)

struct gf_key {
	u32 key;
	u32 value;
};

struct gf_ioc_chip_info {
	u8 vendor_id;
	u8 mode;
	u8 operation;
	u8 reserved[5];
};

struct gf_dev {
	struct device *dev;
	dev_t devt;
	struct cdev cdev;
	struct class *class;
	struct device *chrdev;
	struct input_dev *input;
	struct regulator *vdd;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *irq_gpio;
	struct wakeup_source *ws;
	struct sock *nl_sk;
	struct mutex lock;
	int irq;
	u32 nl_pid;
	bool irq_enabled;
	bool irq_requested;
	bool wake_enabled;
	bool device_available;
	u32 irq_count;
};

static struct gf_dev *g_gf_dev;

static const unsigned short gf_key_codes[] = {
	KEY_HOME, KEY_MENU, KEY_BACK, KEY_POWER,
	KEY_UP, KEY_DOWN, KEY_RIGHT, KEY_LEFT,
	KEY_CAMERA, KEY_VOLUMEDOWN, KEY_VOLUMEUP,
	KEY_SEARCH, KEY_CHAT,
};

static void gf_send_nl_msg(struct gf_dev *gf, u8 event_code)
{
	struct sk_buff *skb;
	struct nlmsghdr *nlh;
	char msg[2] = { (char)event_code, '\0' };
	u32 pid;
	int ret;

	if (!gf || !gf->nl_sk)
		return;

	pid = READ_ONCE(gf->nl_pid);
	if (!pid)
		return;

	skb = nlmsg_new(32, GFP_ATOMIC);
	if (!skb)
		return;

	nlh = nlmsg_put(skb, 0, 0, NLMSG_DONE, 32, 0);
	if (!nlh) {
		kfree_skb(skb);
		return;
	}

	NETLINK_CB(skb).dst_group = 0;
	memset(nlmsg_data(nlh), 0, 32);
	memcpy(nlmsg_data(nlh), msg, sizeof(msg));

	ret = netlink_unicast(gf->nl_sk, skb, pid, MSG_DONTWAIT);
	if (ret < 0)
		pr_emerg("K70FP: nl_unicast pid=%u evt=%u rc=%d\n", pid, event_code, ret);
}

static void gf_nl_data_ready(struct sk_buff *skb)
{
	struct nlmsghdr *nlh;

	if (!skb || !g_gf_dev)
		return;

	if (skb->len < NLMSG_HDRLEN)
		return;

	nlh = nlmsg_hdr(skb);
	WRITE_ONCE(g_gf_dev->nl_pid, nlh->nlmsg_pid);
	pr_emerg("K70FP: netlink registered pid=%u\n", nlh->nlmsg_pid);
}

/* MSM GPIO can unmask disabled wake IRQs during system suspend. */
static int gf_set_irq_locked(struct gf_dev *gf, bool enable)
{
	int ret;

	if (!gf->irq_requested)
		return 0;

	if (!enable && gf->irq_enabled) {
		disable_irq_nosync(gf->irq);
		gf->irq_enabled = false;
	}

	if (gf->wake_enabled != enable) {
		ret = irq_set_irq_wake(gf->irq, enable);
		if (ret) {
			dev_err_ratelimited(gf->dev, "IRQ wake=%d failed: %d\n",
					    enable, ret);
			return ret;
		}
		gf->wake_enabled = enable;
	}

	if (enable && !gf->irq_enabled) {
		enable_irq(gf->irq);
		gf->irq_enabled = true;
	}

	return 0;
}

static void gf_hw_reset(struct gf_dev *gf, unsigned int delay_ms)
{
	if (!gf->reset_gpio)
		return;

	/* Stock goodix_fod: low -> 3ms -> high -> delay_ms */
	gpiod_set_value_cansleep(gf->reset_gpio, 0);
	usleep_range(3000, 3500);
	gpiod_set_value_cansleep(gf->reset_gpio, 1);
	if (delay_ms)
		msleep(delay_ms);
}

static irqreturn_t gf_irq_thread(int irq, void *handle)
{
	struct gf_dev *gf = handle;

	if (gf->ws)
		__pm_wakeup_event(gf->ws, GF_WAKELOCK_HOLD_MS);

	gf->irq_count++;
	if (gf->irq_count <= 20)
		pr_emerg("K70FP: irq#%u pid=%u\n", gf->irq_count, READ_ONCE(gf->nl_pid));

	gf_send_nl_msg(gf, GF_NET_EVENT_IRQ);
	return IRQ_HANDLED;
}

static int gf_open(struct inode *inode, struct file *filp)
{
	struct gf_dev *gf = container_of(inode->i_cdev, struct gf_dev, cdev);
	int ret = 0;

	mutex_lock(&gf->lock);
	filp->private_data = gf;

	if (!gf->irq_requested && gf->irq > 0) {
		ret = request_threaded_irq(gf->irq, NULL, gf_irq_thread,
					   IRQF_TRIGGER_RISING | IRQF_ONESHOT |
					   IRQF_NO_AUTOEN,
					   "gf", gf);
		if (ret) {
			pr_emerg("K70FP: request_threaded_irq(%d) failed rc=%d\n",
				 gf->irq, ret);
			mutex_unlock(&gf->lock);
			return ret;
		}
		/* The HAL arms both delivery and wake via GF_IOC_ENABLE_IRQ. */
		gf->irq_requested = true;
	}

	pr_emerg("K70FP: open ok irq=%d\n", gf->irq);
	mutex_unlock(&gf->lock);
	return 0;
}

static int gf_release(struct inode *inode, struct file *filp)
{
	struct gf_dev *gf = filp->private_data;

	if (!gf)
		return 0;

	mutex_lock(&gf->lock);
	gf_set_irq_locked(gf, false);
	if (gf->irq_requested && gf->irq > 0) {
		free_irq(gf->irq, gf);
		gf->irq_requested = false;
	}
	gf->device_available = false;
	mutex_unlock(&gf->lock);
	pr_emerg("K70FP: release\n");
	return 0;
}

static long gf_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct gf_dev *gf = filp->private_data;
	int ret = 0;

	if (!gf)
		return -ENODEV;

	if (_IOC_TYPE(cmd) != GF_IOC_MAGIC)
		return -ENOTTY;

	mutex_lock(&gf->lock);
	switch (cmd) {
	case GF_IOC_INIT: {
		u8 nl_proto = GF_NETLINK_PROTO;

		if (copy_to_user((void __user *)arg, &nl_proto, sizeof(nl_proto)))
			ret = -EFAULT;
		pr_emerg("K70FP: ioctl INIT -> nl=%u rc=%d\n", nl_proto, ret);
		break;
	}
	case GF_IOC_EXIT:
		ret = gf_set_irq_locked(gf, false);
		break;
	case GF_IOC_RESET:
		gf_hw_reset(gf, 3);
		pr_emerg("K70FP: ioctl RESET\n");
		break;
	case GF_IOC_ENABLE_IRQ:
		ret = gf_set_irq_locked(gf, true);
		pr_emerg("K70FP: ioctl ENABLE_IRQ\n");
		break;
	case GF_IOC_DISABLE_IRQ:
		ret = gf_set_irq_locked(gf, false);
		pr_emerg("K70FP: ioctl DISABLE_IRQ\n");
		break;
	case GF_IOC_ENABLE_SPI_CLK:
		pr_emerg("K70FP: ioctl ENABLE_SPI_CLK\n");
		break;
	case GF_IOC_DISABLE_SPI_CLK:
		pr_emerg("K70FP: ioctl DISABLE_SPI_CLK\n");
		break;
	case GF_IOC_ENABLE_POWER:
		if (!gf->device_available) {
			if (gf->vdd && !regulator_is_enabled(gf->vdd)) {
				ret = regulator_enable(gf->vdd);
				if (ret)
					pr_emerg("K70FP: vdd enable rc=%d\n", ret);
			}
			gf->device_available = true;
			msleep(10);
			pr_emerg("K70FP: ioctl ENABLE_POWER\n");
		}
		break;
	case GF_IOC_DISABLE_POWER:
		if (gf->device_available) {
			gf->device_available = false;
			pr_emerg("K70FP: ioctl DISABLE_POWER\n");
		}
		break;
	case GF_IOC_INPUT_KEY_EVENT: {
		struct gf_key key;
		unsigned int code = 0;

		if (copy_from_user(&key, (void __user *)arg, sizeof(key))) {
			ret = -EFAULT;
			break;
		}
		if (key.key == 1)
			code = KEY_HOME;
		else if (key.key == 2)
			code = KEY_POWER;
		else if (key.key == 5)
			code = KEY_CAMERA;
		if (code && gf->input) {
			input_report_key(gf->input, code, key.value ? 1 : 0);
			input_sync(gf->input);
		}
		break;
	}
	case GF_IOC_GET_FW_INFO: {
		u8 fw_info = 0;

		if (copy_to_user((void __user *)arg, &fw_info, sizeof(fw_info)))
			ret = -EFAULT;
		break;
	}
	case GF_IOC_SLEEP:
	case GF_IOC_REMOVE:
	case GF_IOC_CHIP_INFO:
	case GF_IOC_NAV_EVENT:
		break;
	default:
		ret = -EINVAL;
		break;
	}
	mutex_unlock(&gf->lock);
	return ret;
}

static const struct file_operations gf_fops = {
	.owner = THIS_MODULE,
	.open = gf_open,
	.release = gf_release,
	.unlocked_ioctl = gf_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static int gf_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct gf_dev *gf;
	struct netlink_kernel_cfg nl_cfg = {
		.input = gf_nl_data_ready,
	};
	int ret, i;

	gf = devm_kzalloc(dev, sizeof(*gf), GFP_KERNEL);
	if (!gf)
		return -ENOMEM;

	gf->dev = dev;
	mutex_init(&gf->lock);
	platform_set_drvdata(pdev, gf);

	gf->vdd = devm_regulator_get_optional(dev, "l11c_vdd");
	if (IS_ERR(gf->vdd)) {
		ret = PTR_ERR(gf->vdd);
		if (ret == -EPROBE_DEFER)
			return ret;
		pr_emerg("K70FP: l11c_vdd get failed rc=%d\n", ret);
		gf->vdd = NULL;
	} else if (gf->vdd) {
		ret = regulator_set_load(gf->vdd, 200000);
		if (ret)
			pr_emerg("K70FP: vdd set_load rc=%d\n", ret);
		ret = regulator_enable(gf->vdd);
		if (ret)
			pr_emerg("K70FP: vdd enable rc=%d\n", ret);
	}

	gf->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(gf->reset_gpio)) {
		ret = PTR_ERR(gf->reset_gpio);
		pr_emerg("K70FP: reset gpio failed rc=%d\n", ret);
		return ret;
	}

	gf->irq_gpio = devm_gpiod_get(dev, "irq", GPIOD_IN);
	if (IS_ERR(gf->irq_gpio)) {
		ret = PTR_ERR(gf->irq_gpio);
		pr_emerg("K70FP: irq gpio failed rc=%d\n", ret);
		return ret;
	}

	gf->irq = gpiod_to_irq(gf->irq_gpio);
	if (gf->irq < 0) {
		pr_emerg("K70FP: gpiod_to_irq failed rc=%d\n", gf->irq);
		return gf->irq;
	}

	/* Initial hardware reset so sensor is ready when TA connects over SPI */
	gf_hw_reset(gf, 5);

	gf->input = devm_input_allocate_device(dev);
	if (!gf->input)
		return -ENOMEM;

	gf->input->name = GF_INPUT_NAME;
	__set_bit(EV_KEY, gf->input->evbit);
	for (i = 0; i < ARRAY_SIZE(gf_key_codes); i++)
		__set_bit(gf_key_codes[i], gf->input->keybit);

	ret = input_register_device(gf->input);
	if (ret)
		return ret;

	gf->ws = wakeup_source_register(dev, "fp_wakelock");

	ret = alloc_chrdev_region(&gf->devt, 0, 1, GF_DEV_NAME);
	if (ret)
		goto err_ws;

	cdev_init(&gf->cdev, &gf_fops);
	gf->cdev.owner = THIS_MODULE;
	ret = cdev_add(&gf->cdev, gf->devt, 1);
	if (ret)
		goto err_unreg;

	gf->class = class_create(GF_CLASS_NAME);
	if (IS_ERR(gf->class)) {
		ret = PTR_ERR(gf->class);
		goto err_cdev;
	}

	gf->chrdev = device_create(gf->class, dev, gf->devt, gf, GF_DEV_NAME);
	if (IS_ERR(gf->chrdev)) {
		ret = PTR_ERR(gf->chrdev);
		goto err_class;
	}

	g_gf_dev = gf;
	gf->nl_sk = netlink_kernel_create(&init_net, GF_NETLINK_PROTO, &nl_cfg);
	if (!gf->nl_sk) {
		pr_emerg("K70FP: netlink_kernel_create(%d) failed\n", GF_NETLINK_PROTO);
		ret = -ENOMEM;
		goto err_dev;
	}

	pr_emerg("K70FP: probe OK /dev/%s irq=%d nl=%d vdd=%d\n",
		 GF_DEV_NAME, gf->irq, GF_NETLINK_PROTO,
		 gf->vdd ? regulator_is_enabled(gf->vdd) : -1);
	return 0;

err_dev:
	g_gf_dev = NULL;
	device_destroy(gf->class, gf->devt);
err_class:
	class_destroy(gf->class);
err_cdev:
	cdev_del(&gf->cdev);
err_unreg:
	unregister_chrdev_region(gf->devt, 1);
err_ws:
	if (gf->ws)
		wakeup_source_unregister(gf->ws);
	return ret;
}

static void gf_remove(struct platform_device *pdev)
{
	struct gf_dev *gf = platform_get_drvdata(pdev);

	if (gf->nl_sk)
		netlink_kernel_release(gf->nl_sk);
	g_gf_dev = NULL;
	device_destroy(gf->class, gf->devt);
	class_destroy(gf->class);
	cdev_del(&gf->cdev);
	unregister_chrdev_region(gf->devt, 1);
	if (gf->ws)
		wakeup_source_unregister(gf->ws);
}

static const struct of_device_id gf_of_match[] = {
	{ .compatible = "goodix,fingerprint" },
	{}
};
MODULE_DEVICE_TABLE(of, gf_of_match);

static struct platform_driver gf_driver = {
	.probe = gf_probe,
	.remove = gf_remove,
	.driver = {
		.name = "goodix_fp",
		.of_match_table = gf_of_match,
	},
};
module_platform_driver(gf_driver);

MODULE_DESCRIPTION("Goodix optical FOD fingerprint driver for Xiaomi Redmi K70");
MODULE_LICENSE("GPL");
