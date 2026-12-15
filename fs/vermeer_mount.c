// SPDX-License-Identifier: GPL-2.0-only
/* Keep access to private VFS entry points inside fs/. */
#include <linux/fs.h>
#include <linux/mount.h>
#include <linux/namei.h>
#include <linux/slab.h>
#include <linux/soc/qcom/vermeer_mount.h>
#include <linux/uaccess.h>

#include "internal.h"

int vermeer_mkdir(const char *name, umode_t mode)
{
	return do_mkdirat(AT_FDCWD, getname_kernel(name), mode);
}

void vermeer_unlink(const char *name)
{
	do_unlinkat(AT_FDCWD, getname_kernel(name));
}

int vermeer_fstab_mount_data(const char *source, const char *target,
			     const char *type, unsigned long flags,
			     const char *data_str)
{
	struct path path __free(path_put) = {};
	char *data_page __free(kfree) = NULL;
	int ret = kern_path(target, LOOKUP_FOLLOW, &path);

	if (ret)
		return ret;
	if (data_str) {
		data_page = kzalloc(PAGE_SIZE, GFP_KERNEL);
		if (!data_page)
			return -ENOMEM;
		strscpy(data_page, data_str, PAGE_SIZE);
	}
	return path_mount(source, &path, type, flags, data_page);
}

int vermeer_mount(const char *kernel_dev, const char __user *dir_name,
		  const char *kernel_type, unsigned long flags, void *options)
{
	char target[96];
	long copied;
	int ret;

	copied = strncpy_from_user(target, dir_name, sizeof(target));
	ret = do_mount(kernel_dev, dir_name, kernel_type, flags, options);

	/* The callback may mount additional files. No mount locks are held. */
	if (copied < 0 || copied >= sizeof(target))
		target[0] = '\0';
	vermeer_mount_complete(kernel_dev, target, kernel_type, flags, ret);
	return ret;
}
