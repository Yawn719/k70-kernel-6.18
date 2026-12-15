/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_H
#define _SOC_QCOM_VERMEER_H

#include <linux/init.h>
#include <linux/types.h>

#ifdef CONFIG_XIAOMI_VERMEER
bool __init vermeer_setup_fdt(void **virt, phys_addr_t *phys);
extern bool vermeer_firmware_mnt_ready;
static inline bool vermeer_wait_for_firmware(void)
{
	return !READ_ONCE(vermeer_firmware_mnt_ready);
}
#else
static inline bool vermeer_setup_fdt(void **virt, phys_addr_t *phys)
{
	return false;
}

static inline bool vermeer_wait_for_firmware(void)
{
	return false;
}
#endif

#endif
