/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _VERMEER_MIGT_H
#define _VERMEER_MIGT_H
struct task_struct;
struct attribute;
extern const struct attribute *vermeer_migt_aliases[];
bool vermeer_metis_break(void);
bool vermeer_game_vip(struct task_struct *task);
#endif
