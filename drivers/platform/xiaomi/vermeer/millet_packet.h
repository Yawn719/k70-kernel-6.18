/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _VERMEER_MILLET_PACKET_H
#define _VERMEER_MILLET_PACKET_H

#include <linux/types.h>

#ifdef CONFIG_XIAOMI_VERMEER_MILLET
bool millet_watching_tcp(void);
void millet_tcp_input(u32 uid);
#else
static inline bool millet_watching_tcp(void) { return false; }
static inline void millet_tcp_input(u32 uid) { }
#endif
#endif
