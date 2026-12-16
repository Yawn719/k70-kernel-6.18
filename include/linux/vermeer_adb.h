/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_ADB_H
#define _LINUX_VERMEER_ADB_H

struct vermeer_adb_pm;

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_SUSPEND) && defined(CONFIG_USB_F_FS)
struct vermeer_adb_pm *vermeer_adb_create(const char *name);
void vermeer_adb_open(struct vermeer_adb_pm *pm);
void vermeer_adb_activity(struct vermeer_adb_pm *pm);
void vermeer_adb_disconnect(struct vermeer_adb_pm *pm);
void vermeer_adb_destroy(struct vermeer_adb_pm *pm);
#else
static inline struct vermeer_adb_pm *vermeer_adb_create(const char *name) { return NULL; }
static inline void vermeer_adb_open(struct vermeer_adb_pm *pm) {}
static inline void vermeer_adb_activity(struct vermeer_adb_pm *pm) {}
static inline void vermeer_adb_disconnect(struct vermeer_adb_pm *pm) {}
static inline void vermeer_adb_destroy(struct vermeer_adb_pm *pm) {}
#endif
#endif
