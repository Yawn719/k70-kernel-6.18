// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/soc/qcom/vermeer.h>
#include <linux/suspend.h>
#include <linux/vermeer_diag.h>
#include <trace/events/power.h>

/*
 * Kalama AOSS message RAM publishes offsets for three 32-byte sleep
 * records and a separate DDR mode table. Never follow an offset outside
 * the mapped resource. Older firmware may only have the fixed ACK layout.
 */
void vermeer_sleep_offsets(void __iomem *base, resource_size_t size,
			   size_t *soc, size_t *ddr)
{
	u32 sleep, modes;
	bool sleep_ok, modes_ok;

	if (!of_machine_is_compatible("xiaomi,vermeer") || size < 0x400)
		return;

	sleep = readl(base + 0x04);
	modes = readl(base + 0x1c);
	sleep_ok = sleep >= 0x20 && IS_ALIGNED(sleep, 8) &&
		   sleep <= size - 3 * 32 &&
		   readl(base + sleep) == 0x64736f61 && /* aosd */
		   readl(base + sleep + 32) == 0x64737863 && /* cxsd */
		   (readl(base + sleep + 64) & 0xffffff) == 0x726464; /* ddr */
	/* Reserve room for the header and all 20 DDR entries. */
	modes_ok = modes >= 0x20 && IS_ALIGNED(modes, 8) &&
		   modes <= size - (8 + 20 * 16) &&
		   readl(base + modes) == 0xa1157a75 &&
		   readl(base + modes + 4) <= 20;
	if (sleep_ok)
		*soc = sleep;
	if (modes_ok)
		*ddr = modes;

	pr_info("K70AOSS: sleep=%#zx (%s) ddr_modes=%#zx (%s)\n",
		*soc, sleep_ok ? "firmware" : "default",
		*ddr, modes_ok ? "firmware" : "default");
}

static void vermeer_suspend_resume(void *unused, const char *action,
				   int val, bool start)
{
	if (start && !strcmp(action, "console_resume_all"))
		vermeer_apm_thaw();
}

/* Clock and SMEM snapshots need process context, outside the tracepoint. */
static int vermeer_prepare_late(void)
{
	vermeer_xo_s2idle(true);
	vermeer_dsp_s2idle(true);
	return 0;
}

static void vermeer_restore_early(void)
{
	vermeer_dsp_s2idle(false);
	vermeer_xo_s2idle(false);
}

static const struct platform_s2idle_ops vermeer_s2idle_ops = {
	.prepare_late = vermeer_prepare_late,
	.restore_early = vermeer_restore_early,
};

static int __init vermeer_suspend_init(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;

	ret = register_trace_suspend_resume(vermeer_suspend_resume, NULL);
	if (ret)
		return ret;

	s2idle_set_ops(&vermeer_s2idle_ops);
	return 0;
}
subsys_initcall(vermeer_suspend_init);
