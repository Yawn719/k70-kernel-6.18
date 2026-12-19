/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_PERF_H
#define _LINUX_VERMEER_PERF_H

struct task_struct;

unsigned long vermeer_boost_demand(struct task_struct *p, unsigned long demand);

#endif
