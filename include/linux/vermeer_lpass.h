/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_LPASS_H
#define _LINUX_VERMEER_LPASS_H

#include <linux/clk.h>
#include <linux/device.h>

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_SUSPEND) && \
	defined(CONFIG_QCOM_STATS) && !defined(MODULE)
void vermeer_lpass_prepare(bool enable);
void vermeer_lpass_finish(void);
unsigned int vermeer_lpass_step(void);
bool vermeer_lpass_idle(void);
void vermeer_lpass_fault(void);
#else
static inline void vermeer_lpass_prepare(bool enable) { }
static inline void vermeer_lpass_finish(void) { }
static inline bool vermeer_lpass_idle(void) { return false; }
static inline void vermeer_lpass_fault(void) { }
static inline unsigned int vermeer_lpass_step(void) { return 0; }
#endif

/* Each consumer drops only its own references, in reverse probe order. */
static inline int vermeer_lpass_sleep(struct device *dev, struct clk *macro,
				      struct clk *dcodec, u8 *released, bool idle)
{
	unsigned int step = vermeer_lpass_step();

	if (!step || !idle ||
	    !macro || !dcodec || *released || !vermeer_lpass_idle())
		return 0;

	clk_disable_unprepare(dcodec);
	if (step == 2)
		clk_disable_unprepare(macro);
	*released = step;
	dev_info(dev, "K70LP drop=%u\n", step);
	return 0;
}

static inline int vermeer_lpass_wake(struct device *dev, struct clk *macro,
				     struct clk *dcodec, u8 *released)
{
	struct clk_bulk_data votes[] = { { .id = "macro", .clk = macro },
					 { .id = "dcodec", .clk = dcodec } };
	unsigned int count = *released;
	int ret;

	if (!count)
		return 0;
	if (WARN_ON(count > ARRAY_SIZE(votes)))
		return -EINVAL;
	ret = clk_bulk_prepare_enable(count, &votes[ARRAY_SIZE(votes) - count]);
	if (ret)
		ret = clk_bulk_prepare_enable(count, &votes[ARRAY_SIZE(votes) - count]);
	if (!ret)
		*released = 0;
	else
		vermeer_lpass_fault();
	dev_info(dev, "K70LP restore=%u rc=%d\n", count, ret);
	return ret;
}
#endif
