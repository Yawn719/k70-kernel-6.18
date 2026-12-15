// SPDX-License-Identifier: GPL-2.0-only
/* XO diagnostics for system suspend and s2idle. */
#include <linux/clk-snapshot.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/kernel.h>
#include <linux/soc/qcom/vermeer.h>
#include <linux/vermeer_diag.h>

struct xo_summary {
	char *leaves;
	size_t size;
	size_t used;
	unsigned int prepared;
	unsigned int enabled;
};

static int xo_leaf(const struct clk_snapshot *s, void *data)
{
	struct xo_summary *summary = data;

	if (!s->depth) {
		summary->prepared = s->prepared;
		summary->enabled = s->enabled;
	}
	if (s->prepared && !s->children && s->depth <= 10)
		summary->used += scnprintf(summary->leaves + summary->used,
					    summary->size - summary->used,
					    "%s(%u/%u) ", s->name, s->prepared, s->enabled);
	return 0;
}

void vermeer_xo_summary(char *buf, size_t size)
{
	char leaves[448] = {};
	struct xo_summary summary = { .leaves = leaves, .size = sizeof(leaves) };
	int ret;

	ret = clk_snapshot_prepared("bi_tcxo", xo_leaf, &summary);
	if (ret) {
		scnprintf(buf, size, "bi_tcxo unavailable (%d)", ret);
		return;
	}
	scnprintf(buf, size, "bi_tcxo(%u/%u): %s", summary.prepared,
		  summary.enabled, summary.prepared ? leaves : "OFF");
}

/* The PM thread serializes entry/exit. Print only after leaving idle. */
static struct {
	char name[64];
	unsigned int prepared;
	bool held;
} xo_refs[64];
static unsigned int xo_count;
static bool xo_truncated;

static int xo_direct(const struct clk_snapshot *s, void *unused)
{
	if (s->prepared <= s->children)
		return 0;
	if (xo_count == ARRAY_SIZE(xo_refs))
		return -ENOSPC;

	strscpy(xo_refs[xo_count].name, s->name, sizeof(xo_refs[xo_count].name));
	xo_refs[xo_count].prepared = s->prepared - s->children;
	xo_refs[xo_count].held = s->boot_hold;
	xo_count++;
	return 0;
}

void vermeer_xo_s2idle(bool entering)
{
	unsigned int i;

	if (entering) {
		xo_count = 0;
		xo_truncated = clk_snapshot_prepared("bi_tcxo", xo_direct, NULL) != 0;
		return;
	}

	pr_info("K70XO: refs=%u incomplete=%d\n", xo_count, xo_truncated);
	for (i = 0; i < xo_count; i++)
		pr_info("K70XO: %s direct=%u boot_hold=%d\n",
			xo_refs[i].name, xo_refs[i].prepared, xo_refs[i].held);
}
