// SPDX-License-Identifier: GPL-2.0-only
/* Vermeer Consumer IR HAL sends a pre-encoded waveform, not rc-core pulses. */
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/sizes.h>
#include <linux/spi/spi.h>
#include <linux/uaccess.h>

#define IR_SET_LENGTH _IOW('i', 0x11, __u32)
#define IR_SPEED_HZ 1920000

struct vermeer_ir {
	struct miscdevice misc;
	struct kref ref;
	struct mutex lock;
	struct spi_device *spi;
	bool busy;
	u32 length;
};

static void ir_free(struct kref *ref)
{
	kfree(container_of(ref, struct vermeer_ir, ref));
}

static int ir_open(struct inode *inode, struct file *file)
{
	struct vermeer_ir *ir = container_of(file->private_data, struct vermeer_ir, misc);

	guard(mutex)(&ir->lock);
	if (!ir->spi)
		return -ENODEV;
	if (ir->busy)
		return -EBUSY;
	kref_get(&ir->ref);
	ir->busy = true;
	ir->length = 0;
	file->private_data = ir;
	return nonseekable_open(inode, file);
}

static int ir_release(struct inode *inode, struct file *file)
{
	struct vermeer_ir *ir = file->private_data;

	scoped_guard(mutex, &ir->lock)
		ir->busy = false;
	kref_put(&ir->ref, ir_free);
	return 0;
}

static long ir_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct vermeer_ir *ir = file->private_data;
	u32 length;

	if (cmd != IR_SET_LENGTH)
		return -ENOTTY;
	if (get_user(length, (u32 __user *)arg))
		return -EFAULT;
	if (length > SZ_512K || !IS_ALIGNED(length, sizeof(u32)))
		return -EINVAL;
	guard(mutex)(&ir->lock);
	if (!ir->spi)
		return -ENODEV;
	ir->length = length;
	return 0;
}

static ssize_t ir_write(struct file *file, const char __user *buf, size_t count,
			loff_t *pos)
{
	struct vermeer_ir *ir = file->private_data;
	struct spi_transfer xfer = { .bits_per_word = 32, .speed_hz = IR_SPEED_HZ };
	void *data;
	int ret;

	if (!count || count > SZ_512K || !IS_ALIGNED(count, sizeof(u32)))
		return -EINVAL;
	data = memdup_user(buf, count);
	if (IS_ERR(data))
		return PTR_ERR(data);
	scoped_guard(mutex, &ir->lock) {
		if (!ir->spi)
			ret = -ENODEV;
		else if (ir->length && ir->length != count)
			ret = -EINVAL;
		else {
			xfer.tx_buf = data;
			xfer.len = count;
			ret = spi_sync_transfer(ir->spi, &xfer, 1);
		}
	}
	kfree(data);
	return ret ? ret : (ssize_t)count;
}

static const struct file_operations ir_fops = {
	.owner = THIS_MODULE,
	.open = ir_open,
	.release = ir_release,
	.unlocked_ioctl = ir_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
	.write = ir_write,
};

static int ir_probe(struct spi_device *spi)
{
	struct vermeer_ir *ir;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer") ||
	    !of_device_is_compatible(spi->dev.of_node, "xiaomi,vermeer-ir"))
		return -ENODEV;
	ir = kzalloc(sizeof(*ir), GFP_KERNEL);
	if (!ir)
		return -ENOMEM;
	kref_init(&ir->ref);
	mutex_init(&ir->lock);
	ir->spi = spi;
	ir->misc.minor = MISC_DYNAMIC_MINOR;
	ir->misc.name = "ir_spi";
	ir->misc.fops = &ir_fops;
	ir->misc.parent = &spi->dev;
	spi_set_drvdata(spi, ir);
	ret = misc_register(&ir->misc);
	if (ret)
		kref_put(&ir->ref, ir_free);
	return ret;
}

static void ir_remove(struct spi_device *spi)
{
	struct vermeer_ir *ir = spi_get_drvdata(spi);

	misc_deregister(&ir->misc);
	scoped_guard(mutex, &ir->lock)
		ir->spi = NULL;
	kref_put(&ir->ref, ir_free);
}

static const struct of_device_id ir_match[] = {
	{ .compatible = "xiaomi,vermeer-ir" },
	{}
};

static struct spi_driver vermeer_ir_driver = {
	.driver = { .name = "vermeer-ir", .of_match_table = ir_match },
	.probe = ir_probe,
	.remove = ir_remove,
};
module_spi_driver(vermeer_ir_driver);
MODULE_LICENSE("GPL");
