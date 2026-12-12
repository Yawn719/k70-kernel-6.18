// SPDX-License-Identifier: GPL-2.0
/*
 * Pure-C Android Anonymous Shared Memory (ashmem) subsystem for Linux 6.18.
 * Implements /dev/ashmem miscdevice + shmem_ashmem_ioctl (ashmem_memfd_ioctl)
 * + exported inspection helpers matching drivers/staging/android/ashmem.h.
 */

#define pr_fmt(fmt) "ashmem: " fmt

#include <linux/capability.h>
#include <linux/compat.h>
#include <linux/dcache.h>
#include <linux/fcntl.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/list.h>
#include <linux/lockdep.h>
#include <linux/memfd.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/personality.h>
#include <linux/sched/mm.h>
#include <linux/security.h>
#include <linux/seq_file.h>
#include <linux/shmem_fs.h>
#include <linux/slab.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/uio.h>

#include "ashmem.h"

#define ASHMEM_PROT_MASK	(PROT_EXEC | PROT_READ | PROT_WRITE)
#define ASHMEM_MAX_SIZE		(ULONG_MAX >> 1)

struct ashmem_range {
	struct list_head list;
	size_t pgstart;
	size_t pgend;
};

struct ashmem_area {
	struct mutex lock;
	char name[ASHMEM_FULL_NAME_LEN];
	struct file *file;
	size_t size;
	unsigned long prot_mask;
	struct list_head unpinned;
};

static struct lock_class_key backing_shmem_inode_class;
static DEFINE_MUTEX(vmfile_fops_lock);
static struct file_operations vmfile_fops;
static bool vmfile_fops_init;

static const struct file_operations ashmem_fops;

static inline bool ashmem_range_overlaps(size_t s1, size_t e1, size_t s2, size_t e2)
{
	return !(e1 < s2 || e2 < s1);
}

static inline bool ashmem_range_adjacent_or_overlaps(size_t s1, size_t e1,
						     size_t s2, size_t e2)
{
	return !(e1 + 1 < s2 || e2 + 1 < s1);
}

static int ashmem_open(struct inode *inode, struct file *file)
{
	struct ashmem_area *asma;

	asma = kzalloc(sizeof(*asma), GFP_KERNEL);
	if (!asma)
		return -ENOMEM;

	mutex_init(&asma->lock);
	memcpy(asma->name, ASHMEM_NAME_PREFIX, ASHMEM_NAME_PREFIX_LEN);
	asma->name[ASHMEM_NAME_PREFIX_LEN] = '\0';
	asma->prot_mask = ASHMEM_PROT_MASK;
	INIT_LIST_HEAD(&asma->unpinned);
	file->private_data = asma;
	return 0;
}

static int ashmem_release(struct inode *inode, struct file *file)
{
	struct ashmem_area *asma = file->private_data;
	struct ashmem_range *range, *next;

	if (!asma)
		return 0;

	list_for_each_entry_safe(range, next, &asma->unpinned, list) {
		list_del(&range->list);
		kfree(range);
	}
	if (asma->file)
		fput(asma->file);
	kfree(asma);
	return 0;
}

static ssize_t ashmem_read_iter(struct kiocb *iocb, struct iov_iter *iter)
{
	struct ashmem_area *asma = iocb->ki_filp->private_data;
	struct file *vmfile = NULL;
	ssize_t ret;

	mutex_lock(&asma->lock);
	if (asma->size == 0) {
		mutex_unlock(&asma->lock);
		return 0;
	}
	if (!asma->file) {
		mutex_unlock(&asma->lock);
		return -EBADF;
	}
	vmfile = get_file(asma->file);
	mutex_unlock(&asma->lock);

	ret = vfs_iter_read(vmfile, iter, &iocb->ki_pos, 0);
	if (ret > 0)
		vmfile->f_pos = iocb->ki_pos;
	fput(vmfile);
	return ret;
}

static loff_t ashmem_llseek(struct file *file, loff_t offset, int origin)
{
	struct ashmem_area *asma = file->private_data;
	struct file *vmfile;
	loff_t ret;

	mutex_lock(&asma->lock);
	if (asma->size == 0) {
		mutex_unlock(&asma->lock);
		return -EINVAL;
	}
	if (!asma->file) {
		mutex_unlock(&asma->lock);
		return -EBADF;
	}
	vmfile = get_file(asma->file);
	mutex_unlock(&asma->lock);

	ret = vfs_llseek(vmfile, offset, origin);
	if (ret >= 0)
		file->f_pos = vmfile->f_pos;
	fput(vmfile);
	return ret;
}

static int ashmem_vmfile_mmap(struct file *file, struct vm_area_struct *vma)
{
	return -EPERM;
}

static unsigned long
ashmem_vmfile_get_unmapped_area(struct file *file, unsigned long addr,
				unsigned long len, unsigned long pgoff,
				unsigned long flags)
{
	return mm_get_unmapped_area(current->mm, file, addr, len, pgoff, flags);
}

static int ashmem_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct ashmem_area *asma = file->private_data;
	int ret = 0;

	mutex_lock(&asma->lock);

	if (!asma->size || asma->size >= ASHMEM_MAX_SIZE) {
		ret = -EINVAL;
		goto out;
	}

	if ((vma->vm_end - vma->vm_start) > PAGE_ALIGN(asma->size)) {
		ret = -EINVAL;
		goto out;
	}

	if (!(asma->prot_mask & PROT_WRITE)) {
		if (vma->vm_flags & VM_WRITE) {
			ret = -EPERM;
			goto out;
		}
		vm_flags_clear(vma, VM_MAYWRITE);
	}
	if (!(asma->prot_mask & PROT_EXEC)) {
		if (vma->vm_flags & VM_EXEC) {
			ret = -EPERM;
			goto out;
		}
		vm_flags_clear(vma, VM_MAYEXEC);
	}
	if (!(asma->prot_mask & PROT_READ)) {
		if (vma->vm_flags & VM_READ) {
			ret = -EPERM;
			goto out;
		}
		vm_flags_clear(vma, VM_MAYREAD);
	}

	if (!asma->file) {
		const char *name = ASHMEM_NAME_DEF;
		struct file *vmfile;

		if (asma->name[ASHMEM_NAME_PREFIX_LEN] != '\0')
			name = asma->name;

		vmfile = shmem_file_setup(name, asma->size, vma->vm_flags);
		if (IS_ERR(vmfile)) {
			ret = PTR_ERR(vmfile);
			goto out;
		}
		lockdep_set_class(&file_inode(vmfile)->i_rwsem,
				  &backing_shmem_inode_class);

		mutex_lock(&vmfile_fops_lock);
		if (!vmfile_fops_init) {
			vmfile_fops = *vmfile->f_op;
			vmfile_fops.mmap = ashmem_vmfile_mmap;
			vmfile_fops.get_unmapped_area = ashmem_vmfile_get_unmapped_area;
			vmfile_fops_init = true;
		}
		mutex_unlock(&vmfile_fops_lock);
		vmfile->f_op = &vmfile_fops;
		asma->file = vmfile;
	}

	if (vma->vm_flags & VM_SHARED) {
		ret = shmem_zero_setup(vma);
		if (ret)
			goto out;
	} else {
		vma_set_anonymous(vma);
	}

	vma_set_file(vma, asma->file);
out:
	mutex_unlock(&asma->lock);
	return ret;
}

static int ashmem_set_name(struct ashmem_area *asma, void __user *name)
{
	char local_name[ASHMEM_NAME_LEN];
	long len;

	len = strncpy_from_user(local_name, name, ASHMEM_NAME_LEN);
	if (len < 0)
		return len;
	local_name[ASHMEM_NAME_LEN - 1] = '\0';

	mutex_lock(&asma->lock);
	if (asma->file) {
		mutex_unlock(&asma->lock);
		return -EINVAL;
	}
	strscpy(asma->name + ASHMEM_NAME_PREFIX_LEN, local_name, ASHMEM_NAME_LEN);
	mutex_unlock(&asma->lock);
	return 0;
}

static int ashmem_get_name(struct ashmem_area *asma, void __user *name)
{
	char local_name[ASHMEM_NAME_LEN];
	size_t len;

	mutex_lock(&asma->lock);
	if (asma->name[ASHMEM_NAME_PREFIX_LEN] != '\0')
		strscpy(local_name, asma->name + ASHMEM_NAME_PREFIX_LEN, ASHMEM_NAME_LEN);
	else
		strscpy(local_name, ASHMEM_NAME_DEF, ASHMEM_NAME_LEN);
	mutex_unlock(&asma->lock);

	len = strlen(local_name) + 1;
	if (copy_to_user(name, local_name, len))
		return -EFAULT;
	return 0;
}

static int ashmem_set_prot_mask(struct ashmem_area *asma, unsigned long prot)
{
	int ret = 0;

	mutex_lock(&asma->lock);
	if ((prot & PROT_READ) && (current->personality & READ_IMPLIES_EXEC))
		prot |= PROT_EXEC;

	if ((asma->prot_mask & prot) != prot) {
		ret = -EINVAL;
		goto out;
	}
	asma->prot_mask = prot;
out:
	mutex_unlock(&asma->lock);
	return ret;
}

static int ashmem_pin_range(struct ashmem_area *asma, size_t pgstart, size_t pgend)
{
	struct ashmem_range *range, *next;

	list_for_each_entry_safe(range, next, &asma->unpinned, list) {
		if (!ashmem_range_overlaps(range->pgstart, range->pgend, pgstart, pgend))
			continue;

		if (pgstart <= range->pgstart && pgend >= range->pgend) {
			list_del(&range->list);
			kfree(range);
		} else if (pgstart <= range->pgstart) {
			range->pgstart = pgend + 1;
		} else if (pgend >= range->pgend) {
			range->pgend = pgstart - 1;
		} else {
			struct ashmem_range *right = kmalloc(sizeof(*right), GFP_KERNEL);

			if (!right)
				return -ENOMEM;
			right->pgstart = pgend + 1;
			right->pgend = range->pgend;
			range->pgend = pgstart - 1;
			list_add(&right->list, &range->list);
		}
	}
	return ASHMEM_NOT_PURGED;
}

static int ashmem_unpin_range(struct ashmem_area *asma, size_t pgstart, size_t pgend)
{
	struct ashmem_range *range, *next, *merged;

	merged = kmalloc(sizeof(*merged), GFP_KERNEL);
	if (!merged)
		return -ENOMEM;
	merged->pgstart = pgstart;
	merged->pgend = pgend;

	list_for_each_entry_safe(range, next, &asma->unpinned, list) {
		if (!ashmem_range_adjacent_or_overlaps(range->pgstart, range->pgend,
						       merged->pgstart, merged->pgend))
			continue;
		merged->pgstart = min(merged->pgstart, range->pgstart);
		merged->pgend = max(merged->pgend, range->pgend);
		list_del(&range->list);
		kfree(range);
	}
	list_add(&merged->list, &asma->unpinned);
	return 0;
}

static int ashmem_get_pin_status(struct ashmem_area *asma, size_t pgstart, size_t pgend)
{
	struct ashmem_range *range;

	list_for_each_entry(range, &asma->unpinned, list) {
		if (ashmem_range_overlaps(range->pgstart, range->pgend, pgstart, pgend))
			return ASHMEM_IS_UNPINNED;
	}
	return ASHMEM_IS_PINNED;
}

static int ashmem_pin_unpin(struct ashmem_area *asma, unsigned int cmd, void __user *p)
{
	struct ashmem_pin pin;
	size_t pgstart, pgend, len;
	int ret;

	if (copy_from_user(&pin, p, sizeof(pin)))
		return -EFAULT;

	mutex_lock(&asma->lock);
	if (!asma->file) {
		ret = -EINVAL;
		goto out;
	}
	if (!PAGE_ALIGNED(pin.offset) || !PAGE_ALIGNED(pin.len)) {
		ret = -EINVAL;
		goto out;
	}

	len = pin.len;
	if (!len)
		len = PAGE_ALIGN(asma->size) - pin.offset;

	if ((pin.offset + len) < pin.offset || (pin.offset + len) > PAGE_ALIGN(asma->size)) {
		ret = -EINVAL;
		goto out;
	}
	if (len == 0) {
		ret = (cmd == ASHMEM_GET_PIN_STATUS) ? ASHMEM_IS_PINNED : 0;
		goto out;
	}

	pgstart = pin.offset / PAGE_SIZE;
	pgend = pgstart + (len / PAGE_SIZE) - 1;

	switch (cmd) {
	case ASHMEM_PIN:
		ret = ashmem_pin_range(asma, pgstart, pgend);
		break;
	case ASHMEM_UNPIN:
		ret = ashmem_unpin_range(asma, pgstart, pgend);
		break;
	case ASHMEM_GET_PIN_STATUS:
		ret = ashmem_get_pin_status(asma, pgstart, pgend);
		break;
	default:
		ret = -EINVAL;
		break;
	}
out:
	mutex_unlock(&asma->lock);
	return ret;
}

static long ashmem_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct ashmem_area *asma = file->private_data;
	long ret = -ENOTTY;

	switch (cmd) {
	case ASHMEM_SET_NAME:
		ret = ashmem_set_name(asma, (void __user *)arg);
		break;
	case ASHMEM_GET_NAME:
		ret = ashmem_get_name(asma, (void __user *)arg);
		break;
	case ASHMEM_SET_SIZE:
		mutex_lock(&asma->lock);
		if (!asma->file) {
			asma->size = arg;
			ret = 0;
		} else {
			ret = -EINVAL;
		}
		mutex_unlock(&asma->lock);
		break;
	case ASHMEM_GET_SIZE:
		mutex_lock(&asma->lock);
		ret = asma->size;
		mutex_unlock(&asma->lock);
		break;
	case ASHMEM_SET_PROT_MASK:
		ret = ashmem_set_prot_mask(asma, arg);
		break;
	case ASHMEM_GET_PROT_MASK:
		mutex_lock(&asma->lock);
		ret = asma->prot_mask;
		mutex_unlock(&asma->lock);
		break;
	case ASHMEM_PIN:
	case ASHMEM_UNPIN:
	case ASHMEM_GET_PIN_STATUS:
		ret = ashmem_pin_unpin(asma, cmd, (void __user *)arg);
		break;
	case ASHMEM_PURGE_ALL_CACHES:
		if (!capable(CAP_SYS_ADMIN))
			ret = -EPERM;
		else
			ret = 0;
		break;
	case ASHMEM_GET_FILE_ID: {
		unsigned long ino;

		mutex_lock(&asma->lock);
		if (!asma->file) {
			mutex_unlock(&asma->lock);
			return -EINVAL;
		}
		ino = file_inode(asma->file)->i_ino;
		mutex_unlock(&asma->lock);
		if (copy_to_user((void __user *)arg, &ino, sizeof(ino)))
			return -EFAULT;
		ret = 0;
		break;
	}
	}

	return ret;
}

#ifdef CONFIG_COMPAT
static long compat_ashmem_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct ashmem_area *asma = file->private_data;

	switch (cmd) {
	case COMPAT_ASHMEM_SET_SIZE:
		cmd = ASHMEM_SET_SIZE;
		break;
	case COMPAT_ASHMEM_SET_PROT_MASK:
		cmd = ASHMEM_SET_PROT_MASK;
		break;
	case COMPAT_ASHMEM_GET_FILE_ID: {
		compat_uptr_t ino32;

		mutex_lock(&asma->lock);
		if (!asma->file) {
			mutex_unlock(&asma->lock);
			return -EINVAL;
		}
		ino32 = (compat_uptr_t)file_inode(asma->file)->i_ino;
		mutex_unlock(&asma->lock);
		if (copy_to_user(compat_ptr(arg), &ino32, sizeof(ino32)))
			return -EFAULT;
		return 0;
	}
	default:
		break;
	}
	return ashmem_ioctl(file, cmd, arg);
}
#endif

static void ashmem_show_fdinfo(struct seq_file *m, struct file *file)
{
	struct ashmem_area *asma = file->private_data;

	mutex_lock(&asma->lock);
	if (asma->file)
		seq_printf(m, "inode:\t%lu\n", file_inode(asma->file)->i_ino);
	if (asma->name[ASHMEM_NAME_PREFIX_LEN] != '\0')
		seq_printf(m, "name:\t%s\n", asma->name + ASHMEM_NAME_PREFIX_LEN);
	seq_printf(m, "size\t%zu\n", asma->size);
	mutex_unlock(&asma->lock);
}

static const struct file_operations ashmem_fops = {
	.owner = THIS_MODULE,
	.open = ashmem_open,
	.release = ashmem_release,
	.read_iter = ashmem_read_iter,
	.llseek = ashmem_llseek,
	.mmap = ashmem_mmap,
	.unlocked_ioctl = ashmem_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = compat_ashmem_ioctl,
#endif
	.show_fdinfo = ashmem_show_fdinfo,
};

static struct miscdevice ashmem_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "ashmem",
	.fops = &ashmem_fops,
};

/* Exported helpers & memfd compat ioctl declared in ashmem.h */
bool is_ashmem_file(struct file *file)
{
	return file && file->f_op == &ashmem_fops;
}

int ashmem_area_name(struct file *file, char *name)
{
	struct ashmem_area *asma;

	if (!name || !is_ashmem_file(file))
		return -EINVAL;

	asma = file->private_data;
	mutex_lock(&asma->lock);
	if (asma->name[ASHMEM_NAME_PREFIX_LEN] != '\0')
		strscpy(name, asma->name, ASHMEM_FULL_NAME_LEN);
	else
		strscpy(name, ASHMEM_NAME_DEF, ASHMEM_FULL_NAME_LEN);
	mutex_unlock(&asma->lock);
	return 0;
}

long ashmem_area_size(struct file *file)
{
	struct ashmem_area *asma;
	long sz;

	if (!is_ashmem_file(file))
		return 0;

	asma = file->private_data;
	mutex_lock(&asma->lock);
	sz = asma->size;
	mutex_unlock(&asma->lock);
	return sz;
}

struct file *ashmem_area_vmfile(struct file *file)
{
	struct ashmem_area *asma;
	struct file *vmfile = NULL;

	if (!is_ashmem_file(file))
		return NULL;

	asma = file->private_data;
	mutex_lock(&asma->lock);
	if (asma->file)
		vmfile = get_file(asma->file);
	mutex_unlock(&asma->lock);
	return vmfile;
}

#define MEMFD_WRITE_SEALS_MASK	(F_SEAL_WRITE | F_SEAL_FUTURE_WRITE)

long ashmem_memfd_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
#ifdef CONFIG_COMPAT
	switch (cmd) {
	case COMPAT_ASHMEM_SET_SIZE:
		cmd = ASHMEM_SET_SIZE;
		break;
	case COMPAT_ASHMEM_SET_PROT_MASK:
		cmd = ASHMEM_SET_PROT_MASK;
		break;
	case COMPAT_ASHMEM_GET_FILE_ID: {
		compat_uptr_t ino32 = (compat_uptr_t)file_inode(file)->i_ino;

		if (copy_to_user(compat_ptr(arg), &ino32, sizeof(ino32)))
			return -EFAULT;
		return 0;
	}
	default:
		break;
	}
#endif

	switch (cmd) {
	case ASHMEM_GET_NAME: {
		struct name_snapshot snap;
		const char *p;
		char buf[ASHMEM_NAME_LEN];

		take_dentry_name_snapshot(&snap, file->f_path.dentry);
		p = snap.name.name;
		if (!strncmp(p, "memfd:", 6))
			p += 6;
		strscpy(buf, p, sizeof(buf));
		release_dentry_name_snapshot(&snap);
		if (copy_to_user((void __user *)arg, buf, strlen(buf) + 1))
			return -EFAULT;
		return 0;
	}
	case ASHMEM_GET_SIZE:
		return (long)i_size_read(file_inode(file));
	case ASHMEM_SET_PROT_MASK: {
		long seals = memfd_fcntl(file, F_GET_SEALS, 0);
		unsigned long prot = arg | PROT_READ | PROT_EXEC;
		bool is_writable, should_be_writable;

		if (seals < 0)
			return seals;
		is_writable = (seals & MEMFD_WRITE_SEALS_MASK) == 0;
		should_be_writable = (prot & PROT_WRITE) != 0;
		if (!is_writable && should_be_writable)
			return -EINVAL;
		if (is_writable && !should_be_writable) {
			long r = memfd_fcntl(file, F_ADD_SEALS, F_SEAL_FUTURE_WRITE);
			if (r < 0)
				return r;
		}
		return 0;
	}
	case ASHMEM_GET_PROT_MASK: {
		long seals = memfd_fcntl(file, F_GET_SEALS, 0);
		unsigned long prot = PROT_READ | PROT_EXEC;

		if (seals < 0)
			return seals;
		if ((seals & MEMFD_WRITE_SEALS_MASK) == 0)
			prot |= PROT_WRITE;
		return prot;
	}
	case ASHMEM_GET_FILE_ID: {
		unsigned long ino = file_inode(file)->i_ino;

		if (copy_to_user((void __user *)arg, &ino, sizeof(ino)))
			return -EFAULT;
		return 0;
	}
	case ASHMEM_PIN:
		return ASHMEM_NOT_PURGED;
	case ASHMEM_UNPIN:
		return 0;
	case ASHMEM_GET_PIN_STATUS:
		return ASHMEM_IS_PINNED;
	case ASHMEM_PURGE_ALL_CACHES:
		return capable(CAP_SYS_ADMIN) ? 0 : -EPERM;
	case ASHMEM_SET_NAME:
	case ASHMEM_SET_SIZE:
		return -EINVAL;
	default:
		return -ENOTTY;
	}
}

static int __init ashmem_init(void)
{
	int ret = misc_register(&ashmem_misc);

	if (ret) {
		pr_err("failed to register /dev/ashmem misc device: %d\n", ret);
		return ret;
	}
	pr_info("registered /dev/ashmem (pure-C Linux 6.18 driver)\n");
	return 0;
}
device_initcall(ashmem_init);
