/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_CLK_SNAPSHOT_H
#define _LINUX_CLK_SNAPSHOT_H

#include <linux/types.h>

struct clk_snapshot {
	const char *name;
	unsigned int depth;
	unsigned int prepared;
	unsigned int enabled;
	unsigned int children;
	bool boot_hold;
};

/* Called under prepare_lock. Copy names before returning, never call CCF. */
typedef int (*clk_snapshot_fn)(const struct clk_snapshot *sample, void *data);
int clk_snapshot_prepared(const char *name, clk_snapshot_fn visit, void *data);

#endif
