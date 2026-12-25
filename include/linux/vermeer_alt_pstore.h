/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_ALT_PSTORE_H
#define _LINUX_VERMEER_ALT_PSTORE_H

#ifdef CONFIG_XIAOMI_VERMEER_ALT_PSTORE
void vermeer_alt_pstore_mount(const char *target);
void vermeer_alt_pstore_panic(void);
#else
static inline void vermeer_alt_pstore_mount(const char *target) { }
static inline void vermeer_alt_pstore_panic(void) { }
#endif

#endif /* _LINUX_VERMEER_ALT_PSTORE_H */