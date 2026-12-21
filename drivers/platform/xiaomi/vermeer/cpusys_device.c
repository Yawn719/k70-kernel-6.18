// SPDX-License-Identifier: GPL-2.0-only
/* OS4 qcrosvm ABI for the single pinned, signed Vermeer CPU subsystem guest. */
#include <linux/anon_inodes.h>
#include <linux/completion.h>
#include <linux/cred.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>

#include "cpusys_device.h"

#define GH_CREATE_VM	_IO(0xb2, 0x01)
#define GH_CREATE_VCPU	_IO(0xb2, 0x40)
#define GH_SET_FW_NAME	_IOW(0xb2, 0x41, char[16])
#define GH_GET_VCPUS	_IO(0xb2, 0x43)
#define GH_VCPU_RUN	_IO(0xb2, 0x80)

/* One owner and one attempt per boot. No user-controlled VMID, mappings,
 * firmware paths or hypercalls. The built-in loader owns all RM state.
 */
enum cpusys_state {
	FREE, CREATED, LOADING, PREPARED, VCPU_OPEN, RUN_REQUESTED, RUNNING,
	EXIT_PENDING, FAILED, EXITED,
};
static atomic_t state = ATOMIC_INIT(FREE);
static DECLARE_COMPLETION(prepared);
static DECLARE_COMPLETION(run);
static DECLARE_COMPLETION(stopped);
static int boot_error;

static bool transition(int from, int to)
{
	return atomic_cmpxchg(&state, from, to) == from;
}

static void cancel_preparation(void)
{
	if (transition(PREPARED, FAILED) || transition(VCPU_OPEN, FAILED))
		complete(&run);
}

/* Called after READY and resource discovery. Only VCPU_RUN authorizes START. */
int cpusys_wait_run(void)
{
	if (!transition(LOADING, PREPARED))
		return -ECANCELED;
	complete(&prepared);
	if (!wait_for_completion_timeout(&run, msecs_to_jiffies(5000)))
		cancel_preparation();
	return atomic_read(&state) == RUN_REQUESTED ? 0 : -ECANCELED;
}

void cpusys_boot_complete(int rc)
{
	if (!rc) {
		/* An exit may arrive before the START reply. Publish it only
		 * after knowing whether the start itself was accepted.
		 */
		if (!transition(RUN_REQUESTED, RUNNING) && transition(EXIT_PENDING, EXITED))
			complete_all(&stopped);
		return;
	}
	WRITE_ONCE(boot_error, rc);
	atomic_set(&state, FAILED);
	complete_all(&prepared);
	complete_all(&stopped);
}

void cpusys_guest_exited(void)
{
	cancel_preparation();
	if (!transition(RUN_REQUESTED, EXIT_PENDING) && transition(RUNNING, EXITED))
		complete_all(&stopped);
}

static long vcpu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	int ret;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID))
		return -EPERM;
	if (cmd != GH_VCPU_RUN)
		return -ENOTTY;
	if (transition(VCPU_OPEN, RUN_REQUESTED))
		complete(&run);
	else if (atomic_read(&state) == FAILED)
		return READ_ONCE(boot_error) ?: -ECANCELED;
	/* Pinned vCPUs run on the hypervisor. The OS4 control thread waits
	 * for a real exit notification and can resume waiting after a signal.
	 */
	ret = wait_for_completion_interruptible(&stopped);
	return ret ?: READ_ONCE(boot_error);
}

static int vcpu_release(struct inode *inode, struct file *file)
{
	if (transition(VCPU_OPEN, FAILED))
		complete(&run);
	return 0;
}

static const struct file_operations vcpu_ops = {
	.unlocked_ioctl = vcpu_ioctl,
	.release = vcpu_release,
};

static long vm_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	char name[16];
	int ret;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID))
		return -EPERM;
	switch (cmd) {
	case GH_SET_FW_NAME:
		if (copy_from_user(name, (void __user *)arg, sizeof(name)))
			return -EFAULT;
		if (memcmp(name, "cpusys_vm", sizeof("cpusys_vm")))
			return -EINVAL;
		if (!transition(CREATED, LOADING))
			return -EALREADY;
		ret = cpusys_prepare();
		if (ret) {
			atomic_set(&state, FAILED);
			return ret;
		}
		if (!wait_for_completion_timeout(&prepared, msecs_to_jiffies(5000))) {
			cpusys_abandon();
			if (!transition(LOADING, FAILED))
				cancel_preparation();
			return -ETIMEDOUT;
		}
		return atomic_read(&state) == PREPARED ? 0 : (READ_ONCE(boot_error) ?: -EIO);
	case GH_GET_VCPUS:
		return atomic_read(&state) == PREPARED ? 1 : -EAGAIN;
	case GH_CREATE_VCPU:
		if (arg)
			return -EINVAL;
		if (!transition(PREPARED, VCPU_OPEN))
			return -EAGAIN;
		ret = anon_inode_getfd("gh-vcpu:0", &vcpu_ops, NULL, O_RDWR | O_CLOEXEC);
		if (ret < 0)
			transition(VCPU_OPEN, PREPARED);
		return ret;
	default:
		return -ENOTTY;
	}
}

static int vm_release(struct inode *inode, struct file *file)
{
	if (transition(PREPARED, FAILED))
		complete(&run);
	transition(CREATED, FREE);
	return 0;
}

static const struct file_operations vm_ops = {
	.unlocked_ioctl = vm_ioctl,
	.release = vm_release,
};

static long control_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	int fd;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID))
		return -EPERM;
	if (cmd != GH_CREATE_VM)
		return -ENOTTY;
	if (!transition(FREE, CREATED))
		return -EBUSY;
	fd = anon_inode_getfd("gunyah-vm", &vm_ops, NULL, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		transition(CREATED, FREE);
	return fd;
}

static const struct file_operations control_ops = {
	.unlocked_ioctl = control_ioctl,
};

static struct miscdevice cpusys_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "gunyah",
	.fops = &control_ops,
	.mode = 0600,
};

int cpusys_device_register(void)
{
	return misc_register(&cpusys_device);
}
