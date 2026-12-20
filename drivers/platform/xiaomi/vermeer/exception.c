// SPDX-License-Identifier: GPL-2.0-only
/* OS4 mi_exception_log: a bounded volatile text queue, never a printk sink. */
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/poll.h>
#include <linux/uio.h>

#define LOG_SLOTS 100
#define LOG_SIZE 1024
static char records[LOG_SLOTS][LOG_SIZE];
static unsigned int head, tail;
static DEFINE_MUTEX(log_lock);
static DECLARE_WAIT_QUEUE_HEAD(log_wait);

static ssize_t exception_write(struct kiocb *iocb, struct iov_iter *from)
{
	char text[LOG_SIZE];
	size_t len = min_t(size_t, iov_iter_count(from), LOG_SIZE - 2);
	size_t end;

	if (!len)
		return 0;
	if (!copy_from_iter_full(text, len, from))
		return -EFAULT;
	end = strnlen(text, len);
	text[end++] = '\n';
	text[end] = 0;
	scoped_guard(mutex, &log_lock) {
		memcpy(records[head], text, end + 1);
		head = (head + 1) % LOG_SLOTS;
		if (head == tail)
			tail = (tail + 1) % LOG_SLOTS;
	}
	wake_up_interruptible_poll(&log_wait, EPOLLIN | EPOLLRDNORM | EPOLLPRI);
	return len;
}

static ssize_t exception_read(struct file *file, char __user *buf, size_t count, loff_t *off)
{
	char text[LOG_SIZE];
	size_t len;

	if (!count)
		return 0;
	scoped_guard(mutex, &log_lock) {
		if (head == tail) {
			len = strscpy(text, "empty\n");
		} else {
			len = strscpy(text, records[tail]);
			memzero_explicit(records[tail], LOG_SIZE);
			tail = (tail + 1) % LOG_SLOTS;
		}
	}
	len = min(len, count);
	if (copy_to_user(buf, text, len))
		return -EFAULT;
	return len;
}

static __poll_t exception_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &log_wait, wait);
	guard(mutex)(&log_lock);
	return EPOLLOUT | EPOLLWRNORM | (head == tail ? 0 : EPOLLIN | EPOLLRDNORM | EPOLLPRI);
}

static const struct file_operations exception_ops = {
	.owner = THIS_MODULE,
	.read = exception_read,
	.write_iter = exception_write,
	.poll = exception_poll,
	.open = nonseekable_open,
};

static struct miscdevice exception_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "mi_exception_log",
	.mode = 0600,
	.fops = &exception_ops,
};

static int __init exception_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	return misc_register(&exception_dev);
}
late_initcall(exception_init);
