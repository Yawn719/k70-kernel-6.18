// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/io.h>
#include <linux/math64.h>
#include <linux/timekeeping.h>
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
void vermeer_sleep_offsets(void __iomem *base, resource_size_t start,
			   resource_size_t size, size_t *soc, size_t *ddr)
{
	u32 sleep, modes;
	bool sleep_ok, modes_ok;

	if (!of_machine_is_compatible("xiaomi,vermeer") || size < 0x400)
		return;

	/* Kalama combines the directory word with the physical base by OR.
	 * This accepts both relative and base-prefixed entries, but does not
	 * mask unrelated high bits into the mapped range.
	 */
	sleep = (start | readl(base + 0x04)) - start;
	modes = (start | readl(base + 0x1c)) - start;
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

/*
 * The ramoops ring cursors can be lost independently of
 * the payload. Use two alternating slots in the existing dedicated PM
 * page, clear of the ring header. Only the serialized PM thread writes.
 * Publish the magic last so a reset mid-write leaves the other slot valid.
 */
#define VERMEER_PM_MAGIC 0x4b375032

struct vermeer_pm_record {
	u32 magic;
	u32 seq, seq_inv;
	u32 phase, phase_inv;
	u32 seconds, seconds_inv;
	u32 aosd, cxsd, ddr, check, check_inv;
};

static_assert(sizeof(struct vermeer_pm_record) <= 64 - 16);

static struct vermeer_pm_record previous;
static bool previous_counts;
static int pm_readback;
static u32 pm_sequence;
static u32 pm_aosd, pm_cxsd, pm_ddr;
static bool pm_have_counts;

/* The PM notifier samples the counters outside the atomic trace callback. */
void vermeer_pm_counts(u32 aosd, u32 cxsd, u32 ddr)
{
	pm_aosd = aosd;
	pm_cxsd = cxsd;
	pm_ddr = ddr;
	pm_have_counts = true;
}

static u32 vermeer_pm_check(const struct vermeer_pm_record *rec)
{
	return rec->seq ^ rec->aosd ^ rec->cxsd ^ rec->ddr ^ VERMEER_PM_MAGIC;
}

static void __iomem *vermeer_pm_slot(void __iomem *page, u32 seq)
{
	return page + 1024 + (seq & 1) * 2048;
}

static void vermeer_pm_commit(void __iomem *slot, const struct vermeer_pm_record *rec)
{
	writel(0, slot);
	/* Invalidate the old slot before overwriting its contents. */
	wmb();
	memcpy_toio(slot, rec, sizeof(*rec));
	/* Publish only after the complete record reaches the WC mapping. */
	wmb();
	writel(VERMEER_PM_MAGIC, slot);
	/* Complete the commit before advancing to the next PM phase. */
	wmb();
}

void vermeer_pm_save(void __iomem *page, u32 phase)
{
	u32 seconds = div_u64(ktime_get_boot_fast_ns(), NSEC_PER_SEC);
	u32 seq = ++pm_sequence;
	void __iomem *slot = vermeer_pm_slot(page, seq);
	struct vermeer_pm_record rec = {
		.seq = seq, .seq_inv = ~seq,
		.phase = phase, .phase_inv = ~phase,
		.seconds = seconds, .seconds_inv = ~seconds,
	};

	if (pm_have_counts) {
		rec.aosd = pm_aosd;
		rec.cxsd = pm_cxsd;
		rec.ddr = pm_ddr;
		rec.check = vermeer_pm_check(&rec);
		rec.check_inv = ~rec.check;
	}
	vermeer_pm_commit(slot, &rec);
	/*
	 * A reset can retain the 12-byte ramoops header but neither distant
	 * slot. Mirror the last committed record in that same cache line.
	 * This dedicated page has no ring payload writers or ECC.
	 */
	vermeer_pm_commit(page + 16, &rec);

	/* Verify the first PM write with counters, not the empty boot marker. */
	if (!pm_readback && pm_have_counts && phase) {
		struct vermeer_pm_record copy;

		rec.magic = VERMEER_PM_MAGIC;
		memcpy_fromio(&copy, slot, sizeof(copy));
		pm_readback = memcmp(&copy, &rec, sizeof(rec)) ? -1 : 1;
		memcpy_fromio(&copy, page + 16, sizeof(copy));
		if (memcmp(&copy, &rec, sizeof(rec)))
			pm_readback = -1;
	}
}

bool vermeer_pm_previous(void __iomem *page, u32 limit, u32 *phase, u32 *seconds)
{
	struct vermeer_pm_record rec, best = {};
	bool found = false;
	u32 latest = 0, i;

	for (i = 0; i < 3; i++) {
		void __iomem *slot = i == 2 ? page + 16 : vermeer_pm_slot(page, i);

		memcpy_fromio(&rec, slot, sizeof(rec));
		writel(0, slot);
		if (rec.magic != VERMEER_PM_MAGIC || (i < 2 && (rec.seq & 1) != i) ||
		    rec.seq != ~rec.seq_inv || rec.phase != ~rec.phase_inv ||
		    rec.seconds != ~rec.seconds_inv || rec.phase >= limit)
			continue;
		if (!found || (s32)(rec.seq - latest) > 0) {
			found = true;
			latest = rec.seq;
			best = rec;
			*phase = rec.phase;
			*seconds = rec.seconds;
		}
	}
	/* Retire all old slots before starting a new sequence. */
	wmb();
	pm_sequence = 0;
	previous = best;
	previous_counts = found && best.check == ~best.check_inv &&
			  best.check == vermeer_pm_check(&best);
	if (previous_counts)
		pr_info("K70STORE previous snapshot aosd=%u cxsd=%u ddr=%u\n",
			best.aosd, best.cxsd, best.ddr);
	return found;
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
	/* Early boot output often rolls off before ADB reconnects. */
	pr_info_once("K70STORE readback=%d previous=%d phase_code=%u uptime=%us\n",
		     pm_readback, previous.magic == VERMEER_PM_MAGIC,
		     previous.phase, previous.seconds);
	if (previous_counts)
		pr_info_once("K70STORE retained aosd=%u cxsd=%u ddr=%u\n",
			     previous.aosd, previous.cxsd, previous.ddr);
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
