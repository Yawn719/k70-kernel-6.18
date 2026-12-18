/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_BLOCK_H
#define _SOC_QCOM_VERMEER_BLOCK_H

#include <linux/types.h>

struct bio;
struct block_device;

#if defined(CONFIG_XIAOMI_VERMEER) && !defined(MODULE)
bool vermeer_cycle_dm_minors(void);
#else
static inline bool vermeer_cycle_dm_minors(void) { return false; }
#endif

#ifdef CONFIG_XIAOMI_VERMEER
void vermeer_protect_userdata(struct block_device *bdev);
void vermeer_enable_writable_userdata(void);
bool vermeer_block_write_denied(struct bio *bio);
#else
static inline void vermeer_protect_userdata(struct block_device *bdev) { }
static inline bool vermeer_block_write_denied(struct bio *bio) { return false; }
#endif

#endif
