/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_THERMAL_H
#define _LINUX_VERMEER_THERMAL_H

#include <linux/init.h>
#include <linux/types.h>

struct class;

#ifdef CONFIG_XIAOMI_VERMEER_THERMAL
const struct class *__init vermeer_thermal_class(void);
void vermeer_thermal_screen(bool on);
int vermeer_charger_board_temp(int decicelsius);
#else
static inline void vermeer_thermal_screen(bool on) { }
#endif
#endif
