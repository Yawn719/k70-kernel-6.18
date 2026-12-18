/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_MOUNT_H
#define _SOC_QCOM_VERMEER_MOUNT_H

#include <linux/types.h>

#ifdef CONFIG_XIAOMI_VERMEER_BOOT_LOG
void vermeer_start_bootlog(void);
#endif

#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
void vermeer_debug_mount(const char *target, int rc);
#else
static inline void vermeer_debug_mount(const char *target, int rc) { }
#endif

int vermeer_mkdir(const char *name, umode_t mode);
void vermeer_unlink(const char *name);
int vermeer_fstab_mount_data(const char *source, const char *target,
			     const char *type, unsigned long flags,
			     const char *data_str);
void vermeer_mount_complete(const char *kernel_dev, const char *target,
			    const char *kernel_type, unsigned long flags, int ret);

#endif
