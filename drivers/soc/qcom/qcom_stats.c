// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2011-2021, The Linux Foundation. All rights reserved.
 * Copyright (c) 2022-2025, Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include <linux/bitfield.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/seq_file.h>
#include <linux/suspend.h>
#include <linux/vermeer_lpass.h>
#include <linux/syscore_ops.h>
#include <linux/math64.h>
#include <linux/sched.h>

#include <linux/soc/qcom/qcom_aoss.h>
#include <linux/soc/qcom/smem.h>
#include <linux/soc/qcom/vermeer.h>
#include <clocksource/arm_arch_timer.h>

#define RPM_DYNAMIC_ADDR	0x14
#define RPM_DYNAMIC_ADDR_MASK	0xFFFF

#define STAT_TYPE_OFFSET	0x0
#define COUNT_OFFSET		0x4
#define LAST_ENTERED_AT_OFFSET	0x8
#define LAST_EXITED_AT_OFFSET	0x10
#define ACCUMULATED_OFFSET	0x18
#define CLIENT_VOTES_OFFSET	0x20

#define DDR_STATS_MAGIC_KEY		0xA1157A75
#define DDR_STATS_MAX_NUM_MODES		20
#define DDR_STATS_MAGIC_KEY_ADDR	0x0
#define DDR_STATS_NUM_MODES_ADDR	0x4
#define DDR_STATS_ENTRY_START_ADDR	0x8

#define DDR_STATS_CP_IDX(data)		FIELD_GET(GENMASK(4, 0), data)
#define DDR_STATS_LPM_NAME(data)	FIELD_GET(GENMASK(7, 0), data)
#define DDR_STATS_TYPE(data)		FIELD_GET(GENMASK(15, 8), data)
#define DDR_STATS_FREQ(data)		FIELD_GET(GENMASK(31, 16), data)

static struct qmp *qcom_stats_qmp;
static struct stats_data *k70_soc_stats;
static size_t k70_soc_records;
static bool k70_subsys_in_smem;
static struct notifier_block k70_stats_pm_nb;
static char k70_pd_susp_buf[448];
static char k70_clk_susp_buf[448];
static int k70_syscore_ran;

static int k70_pm_syscore_suspend(void)
{
	extern void k70_rpmhpd_snap_active(char *buf, size_t sz);

	k70_rpmhpd_snap_active(k70_pd_susp_buf, sizeof(k70_pd_susp_buf));
	vermeer_xo_summary(k70_clk_susp_buf, sizeof(k70_clk_susp_buf));
	k70_syscore_ran = 1;
	return 0;
}

static struct syscore_ops k70_pm_syscore_ops = {
	.suspend = k70_pm_syscore_suspend,
};

struct subsystem_data {
	const char *name;
	u32 smem_item;
	u32 pid;
};

static const struct subsystem_data subsystems[] = {
	{ "modem", 605, 1 },
	{ "wpss", 605, 13 },
	{ "adsp", 606, 2 },
	{ "cdsp", 607, 5 },
	{ "cdsp1", 607, 12 },
	{ "gpdsp0", 607, 17 },
	{ "gpdsp1", 607, 18 },
	{ "slpi", 608, 3 },
	{ "gpu", 609, 0 },
	{ "display", 610, 0 },
	{ "adsp_island", 613, 2 },
	{ "slpi_island", 613, 3 },
	{ "apss", 631, QCOM_SMEM_HOST_ANY },
};

struct stats_config {
	size_t stats_offset;
	size_t ddr_stats_offset;
	size_t num_records;
	bool appended_stats_avail;
	bool dynamic_offset;
	bool subsystem_stats_in_smem;
};

struct ddr_stats_entry {
	u32 name;
	u32 count;
	u64 duration;
};

struct stats_data {
	struct dentry *root;
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
	struct vermeer_votes *votes;
#endif
	bool appended_stats_avail;
	void __iomem *base;
};

struct sleep_stats {
	u32 stat_type;
	u32 count;
	u64 last_entered_at;
	u64 last_exited_at;
	u64 accumulated;
};

struct appended_stats {
	u32 client_votes;
	u32 reserved[3];
};

static u64 qcom_sleep_ticks(const struct sleep_stats *stat)
{
	u64 now, accumulated = stat->accumulated;

	/*
	 * If a subsystem is in sleep when reading the sleep stats adjust
	 * the accumulated sleep duration to show actual sleep time.
	 */
	if (stat->last_entered_at > stat->last_exited_at) {
		now = arch_timer_read_counter();
		if (now >= stat->last_entered_at)
			accumulated += now - stat->last_entered_at;
	}
	return accumulated;
}

static void qcom_print_stats(struct seq_file *s, const struct sleep_stats *stat)
{
	u64 accumulated = qcom_sleep_ticks(stat);

	seq_printf(s, "Count: %u\n", stat->count);
	seq_printf(s, "Last Entered At: %llu\n", stat->last_entered_at);
	seq_printf(s, "Last Exited At: %llu\n", stat->last_exited_at);
	seq_printf(s, "Accumulated Duration: %llu\n", accumulated);
}

static int qcom_subsystem_sleep_stats_show(struct seq_file *s, void *unused)
{
	struct subsystem_data *subsystem = s->private;
	struct sleep_stats *stat, snapshot;
	size_t size;

	/* Items are allocated lazily, so lookup pointer each time */
	stat = qcom_smem_get(subsystem->pid, subsystem->smem_item, &size);
	if (IS_ERR(stat))
		return 0;
	if (size < sizeof(snapshot))
		return -EINVAL;

	snapshot = *stat;
	qcom_print_stats(s, &snapshot);

	return 0;
}

static int qcom_soc_sleep_stats_show(struct seq_file *s, void *unused)
{
	struct stats_data *d = s->private;
	void __iomem *reg = d->base;
	struct sleep_stats stat;

	memcpy_fromio(&stat, reg, sizeof(stat));
	qcom_print_stats(s, &stat);

	if (d->appended_stats_avail) {
		struct appended_stats votes;

		memcpy_fromio(&votes, reg + CLIENT_VOTES_OFFSET, sizeof(votes));
		seq_printf(s, "Client Votes: %#x\n", votes.client_votes);
	}

	return 0;
}

static void qcom_ddr_stats_print(struct seq_file *s, struct ddr_stats_entry *data)
{
	u32 cp_idx;

	/*
	 * DDR statistic have two different types of details encoded.
	 * (1) DDR LPM Stats
	 * (2) DDR Frequency Stats
	 *
	 * The name field have details like which type of DDR stat (bits 8:15)
	 * along with other details as explained below
	 *
	 * In case of DDR LPM stat, name field will be encoded as,
	 * Bits	 -  Meaning
	 * 0:7	 -  DDR LPM name, can be of 0xd4, 0xd3, 0x11 and 0xd0.
	 * 8:15	 -  0x0 (indicates its a LPM stat)
	 * 16:31 -  Unused
	 *
	 * In case of DDR FREQ stats, name field will be encoded as,
	 * Bits  -  Meaning
	 * 0:4   -  DDR Clock plan index (CP IDX)
	 * 5:7   -  Unused
	 * 8:15  -  0x1 (indicates its Freq stat)
	 * 16:31 -  Frequency value in Mhz
	 */
	switch (DDR_STATS_TYPE(data->name)) {
	case 0:
		seq_printf(s, "DDR LPM Stat Name:0x%lx\tcount:%u\tDuration (ticks):%llu\n",
			   DDR_STATS_LPM_NAME(data->name), data->count, data->duration);
		break;
	case 1:
		if (!data->count || !DDR_STATS_FREQ(data->name))
			return;

		cp_idx = DDR_STATS_CP_IDX(data->name);
		seq_printf(s, "DDR Freq %luMhz:\tCP IDX:%u\tcount:%u\tDuration (ticks):%llu\n",
			   DDR_STATS_FREQ(data->name), cp_idx, data->count, data->duration);
		break;
	}
}

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
static DEFINE_MUTEX(vermeer_freq_lock);
#endif

static int qcom_ddr_stats_show(struct seq_file *s, void *d)
{
	struct ddr_stats_entry data[DDR_STATS_MAX_NUM_MODES];
	void __iomem *reg = (void __iomem *)s->private;
	u32 entry_count;
	int i, ret;
	bool vermeer = IS_ENABLED(CONFIG_XIAOMI_VERMEER) &&
		       of_machine_is_compatible("xiaomi,vermeer");
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
	struct ddr_stats_entry prior[DDR_STATS_MAX_NUM_MODES];
	u64 start = 0;
#endif

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
	guard(mutex)(&vermeer_freq_lock);
#endif
	entry_count = readl_relaxed(reg + DDR_STATS_NUM_MODES_ADDR);
	if (entry_count > DDR_STATS_MAX_NUM_MODES)
		return -EINVAL;

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
	if (vermeer) {
		memcpy_fromio(prior, reg + DDR_STATS_ENTRY_START_ADDR, sizeof(*prior) * entry_count);
		start = arch_timer_read_counter();
	}
#endif
	if (qcom_stats_qmp) {
		/*
		 * Recent SoCs (SM8450 onwards) do not have duration field
		 * populated from boot up onwards for both DDR LPM Stats
		 * and DDR Frequency Stats.
		 *
		 * Send QMP message to Always on processor which will
		 * populate duration field into MSG RAM area.
		 *
		 * Sent every time to read latest data.
		 */
		ret = qmp_send(qcom_stats_qmp, "{class: ddr, action: freqsync}");
		if (ret) {
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
			if (vermeer)
				pr_info("K70FreqSync: err=%d start=%llu\n", ret, start);
#endif
			return ret;
		}
		/* On Vermeer the QMP ACK can precede publication in MSG RAM.
		 * Match the resume reader and reject a changed table layout.
		 */
		if (vermeer) {
			usleep_range(500, 650);
			if (!entry_count ||
			    readl(reg + DDR_STATS_MAGIC_KEY_ADDR) != DDR_STATS_MAGIC_KEY ||
			    readl(reg + DDR_STATS_NUM_MODES_ADDR) != entry_count)
				return -EAGAIN;
		}
	}

	reg += DDR_STATS_ENTRY_START_ADDR;
	memcpy_fromio(data, reg, sizeof(struct ddr_stats_entry) * entry_count);

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
	if (vermeer) {
		u32 counts = 0, durations = 0, names = 0;
		u64 low = 0, freq = 0;

		for (i = 0; i < entry_count; i++) {
			if (!(data[i].name & 0xff00))
				pr_info("K70LPM: sync=%llu row=%d name=%#x/%#x count=%u/%u ticks=%llu/%llu\n",
					start, i, prior[i].name, data[i].name,
					prior[i].count, data[i].count,
					prior[i].duration, data[i].duration);
			if (prior[i].name != data[i].name)
				names |= BIT(i);
			if (prior[i].count != data[i].count)
				counts |= BIT(i);
			if (prior[i].duration != data[i].duration)
				durations |= BIT(i);
			if (!(data[i].name & 0xff00))
				low += data[i].duration;
			else if ((data[i].name & 0xff00) == 0x100)
				freq += data[i].duration;
		}
		pr_info("K70FreqSync: qmp=%d modes=%u names=%#x counts=%#x durations=%#x lpm=%llu freq=%llu start=%llu end=%llu\n",
			!!qcom_stats_qmp, entry_count, names, counts, durations,
			low, freq, start, arch_timer_read_counter());
	}
#endif
	for (i = 0; i < entry_count; i++)
		qcom_ddr_stats_print(s, &data[i]);

	return 0;
}

DEFINE_SHOW_ATTRIBUTE(qcom_soc_sleep_stats);
DEFINE_SHOW_ATTRIBUTE(qcom_subsystem_sleep_stats);
DEFINE_SHOW_ATTRIBUTE(qcom_ddr_stats);

static void qcom_create_ddr_stat_files(struct dentry *root, void __iomem *reg,
				       const struct stats_config *config)
{
	u32 key;

	if (!config->ddr_stats_offset)
		return;

	key = readl_relaxed(reg + config->ddr_stats_offset + DDR_STATS_MAGIC_KEY_ADDR);
	if (key == DDR_STATS_MAGIC_KEY)
		debugfs_create_file("ddr_stats", 0400, root,
				    (__force void *)reg + config->ddr_stats_offset,
				    &qcom_ddr_stats_fops);
}

static void qcom_create_soc_sleep_stat_files(struct dentry *root, void __iomem *reg,
					     struct stats_data *d,
					     const struct stats_config *config)
{
	char stat_type[sizeof(u32) + 1] = {0};
	size_t stats_offset = config->stats_offset;
	u32 offset = 0, type;
	int i, j;

	/*
	 * On RPM targets, stats offset location is dynamic and changes from target
	 * to target and sometimes from build to build for same target.
	 *
	 * In such cases the dynamic address is present at 0x14 offset from base
	 * address in devicetree. The last 16bits indicates the stats_offset.
	 */
	if (config->dynamic_offset) {
		stats_offset = readl(reg + RPM_DYNAMIC_ADDR);
		stats_offset &= RPM_DYNAMIC_ADDR_MASK;
	}

	for (i = 0; i < config->num_records; i++) {
		d[i].base = reg + offset + stats_offset;

		/*
		 * Read the low power mode name and create debugfs file for it.
		 * The names read could be of below,
		 * (may change depending on low power mode supported).
		 * For rpmh-sleep-stats: "aosd", "cxsd" and "ddr".
		 * For rpm-sleep-stats: "vmin" and "vlow".
		 */
		type = readl(d[i].base);
		for (j = 0; j < sizeof(u32); j++) {
			stat_type[j] = type & 0xff;
			type = type >> 8;
		}
		strim(stat_type);
		debugfs_create_file(stat_type, 0400, root, &d[i],
				    &qcom_soc_sleep_stats_fops);

		offset += sizeof(struct sleep_stats);
		if (d[i].appended_stats_avail)
			offset += sizeof(struct appended_stats);
	}
}

static void qcom_create_subsystem_stat_files(struct dentry *root,
					     const struct stats_config *config)
{
	int i;

	if (!config->subsystem_stats_in_smem)
		return;

	for (i = 0; i < ARRAY_SIZE(subsystems); i++)
		debugfs_create_file(subsystems[i].name, 0400, root, (void *)&subsystems[i],
				    &qcom_subsystem_sleep_stats_fops);
}

static void k70_log_qcom_stats(const char *tag)
{
	char buf[384] = "";
	int pos = 0;
	size_t i;

	if (k70_soc_stats) {
		for (i = 0; i < k70_soc_records; i++) {
			struct sleep_stats st;
			char name[5] = {};
			u32 type;
			int j;

			memcpy_fromio(&st, k70_soc_stats[i].base, sizeof(st));
			type = st.stat_type;
			for (j = 0; j < 4; j++) {
				name[j] = type & 0xff;
				type >>= 8;
			}
			strim(name);
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
			/* Raw AOSS values from the same read as the K70PM summary. */
			pr_info("K70AOSS(%s): index=%zu type=%#x count=%u entered=%llu exited=%llu ticks=%llu\n",
				tag, i, st.stat_type, st.count, st.last_entered_at,
				st.last_exited_at, st.accumulated);
#endif
			pos += scnprintf(buf + pos, sizeof(buf) - pos,
					 "%s=%u/%llums ", name, st.count,
					 div_u64(qcom_sleep_ticks(&st), 19200));
		}
	}
	if (k70_subsys_in_smem) {
		for (i = 0; i < ARRAY_SIZE(subsystems); i++) {
			struct sleep_stats *st, snapshot;
			size_t size;

			st = qcom_smem_get(subsystems[i].pid,
					   subsystems[i].smem_item, &size);
			if (IS_ERR(st) || size < sizeof(snapshot))
				continue;
			snapshot = *st;
			pos += scnprintf(buf + pos, sizeof(buf) - pos,
					 "%s=%u/%llums ", subsystems[i].name,
					 snapshot.count,
					 div_u64(qcom_sleep_ticks(&snapshot), 19200));
		}
	}
	pr_info("K70PM(%s): %scounter=%llu\n", tag, buf, arch_timer_read_counter());
}

#ifdef CONFIG_QCOM_STATS
static bool lpass_auto = true;
module_param(lpass_auto, bool, 0600);
MODULE_PARM_DESC(lpass_auto, "Release idle Vermeer audio votes during s2idle");
#endif

static int k70_stats_pm_notify(struct notifier_block *nb,
			       unsigned long action, void *data)
{
	if (action == PM_SUSPEND_PREPARE && of_machine_is_compatible("xiaomi,vermeer")) {
#ifdef CONFIG_QCOM_STATS
		vermeer_lpass_prepare(READ_ONCE(lpass_auto));
#endif
		k70_log_qcom_stats("pre_suspend");
	}
	if (action == PM_POST_SUSPEND) {
		extern void k70_dump_rpmh_sleep_votes(void);
		k70_log_qcom_stats("post_suspend");
#ifdef CONFIG_QCOM_STATS
		vermeer_lpass_finish();
#endif
		k70_dump_rpmh_sleep_votes();
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
		if (k70_soc_stats && k70_soc_stats->votes) {
			bool acquired = mutex_trylock(&vermeer_freq_lock);

			vermeer_freqsync(k70_soc_stats->votes, acquired);
			if (acquired)
				mutex_unlock(&vermeer_freq_lock);
		}
#endif
		if (k70_syscore_ran) {
			k70_syscore_ran = 0;
			pr_info("K70PD_SUSP: %s\n", k70_pd_susp_buf);
			pr_info("K70CLK_SUSP: %s\n", k70_clk_susp_buf);
		}
	}
	return NOTIFY_DONE;
}

static void k70_stats_release(struct dentry *root)
{
	debugfs_remove_recursive(root);
	qmp_put(qcom_stats_qmp);
	qcom_stats_qmp = NULL;
	k70_soc_stats = NULL;
	k70_soc_records = 0;
	k70_subsys_in_smem = false;
}

static int qcom_stats_probe(struct platform_device *pdev)
{
	void __iomem *reg;
	struct resource *res;
	struct dentry *root;
	const struct stats_config *config;
	struct stats_data *d;
	int i, ret;

	config = device_get_match_data(&pdev->dev);
	if (!config)
		return -ENODEV;

	reg = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(reg))
		return -ENOMEM;

	d = devm_kcalloc(&pdev->dev, config->num_records,
			 sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;

	for (i = 0; i < config->num_records; i++)
		d[i].appended_stats_avail = config->appended_stats_avail;
	/*
	 * QMP is used for DDR stats syncing to MSG RAM for recent SoCs (SM8450 onwards).
	 * The prior SoCs do not need QMP handle as the required stats are already present
	 * in MSG RAM, provided the DDR_STATS_MAGIC_KEY matches.
	 */
	qcom_stats_qmp = qmp_get(&pdev->dev);
	if (IS_ERR(qcom_stats_qmp)) {
		/* We ignore error if QMP is not defined/needed */
		if (!of_property_present(pdev->dev.of_node, "qcom,qmp"))
			qcom_stats_qmp = NULL;
		else if (PTR_ERR(qcom_stats_qmp) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		else
			return PTR_ERR(qcom_stats_qmp);
	}

	root = debugfs_create_dir("qcom_stats", NULL);

	qcom_create_subsystem_stat_files(root, config);
	qcom_create_soc_sleep_stat_files(root, reg, d, config);
	qcom_create_ddr_stat_files(root, reg, config);
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
	/* Share the mapped MSG RAM and the lifetime of the stats directory. */
	d->votes = vermeer_sleep_debugfs(&pdev->dev, root, reg, res, qcom_stats_qmp);
	if (!d->votes)
#endif
		device_set_pm_not_required(&pdev->dev);

	d->root = root;
	platform_set_drvdata(pdev, d);
	k70_soc_stats = d;
	k70_soc_records = config->num_records;
	k70_subsys_in_smem = config->subsystem_stats_in_smem;
	k70_stats_pm_nb.notifier_call = k70_stats_pm_notify;
	ret = register_pm_notifier(&k70_stats_pm_nb);
	if (ret) {
		k70_stats_release(root);
		return ret;
	}
	register_syscore_ops(&k70_pm_syscore_ops);
	k70_log_qcom_stats("probe");

	return 0;
}

static void qcom_stats_remove(struct platform_device *pdev)
{
	struct stats_data *d = platform_get_drvdata(pdev);

	unregister_pm_notifier(&k70_stats_pm_nb);
	unregister_syscore_ops(&k70_pm_syscore_ops);
	k70_stats_release(d->root);
}

static const struct stats_config rpm_data = {
	.stats_offset = 0,
	.num_records = 2,
	.appended_stats_avail = true,
	.dynamic_offset = true,
	.subsystem_stats_in_smem = false,
};

/* Older RPM firmwares have the stats at a fixed offset instead */
static const struct stats_config rpm_data_dba0 = {
	.stats_offset = 0xdba0,
	.num_records = 2,
	.appended_stats_avail = true,
	.dynamic_offset = false,
	.subsystem_stats_in_smem = false,
};

static const struct stats_config rpmh_data_sdm845 = {
	.stats_offset = 0x48,
	.num_records = 2,
	.appended_stats_avail = false,
	.dynamic_offset = false,
	.subsystem_stats_in_smem = true,
};

static const struct stats_config rpmh_data = {
	.stats_offset = 0x48,
	.ddr_stats_offset = 0xb8,
	.num_records = 3,
	.appended_stats_avail = false,
	.dynamic_offset = false,
	.subsystem_stats_in_smem = true,
};

static const struct of_device_id qcom_stats_table[] = {
	{ .compatible = "qcom,apq8084-rpm-stats", .data = &rpm_data_dba0 },
	{ .compatible = "qcom,msm8226-rpm-stats", .data = &rpm_data_dba0 },
	{ .compatible = "qcom,msm8916-rpm-stats", .data = &rpm_data_dba0 },
	{ .compatible = "qcom,msm8974-rpm-stats", .data = &rpm_data_dba0 },
	{ .compatible = "qcom,rpm-stats", .data = &rpm_data },
	{ .compatible = "qcom,rpmh-stats", .data = &rpmh_data },
	{ .compatible = "qcom,sdm845-rpmh-stats", .data = &rpmh_data_sdm845 },
	{ }
};
MODULE_DEVICE_TABLE(of, qcom_stats_table);

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
/* QMP waits for an interrupt. Keep both reads outside the noirq interval. */
static int k70_votes_pm(struct device *dev, bool resume)
{
	struct stats_data *d = dev_get_drvdata(dev);

	if (d->votes && pm_suspend_target_state == PM_SUSPEND_TO_IDLE) {
		const char *phase = resume ? "early" : "late";
		size_t i;

		/* Read before the QMP transaction, including on suspend unwind. */
		for (i = 0; k70_soc_stats && i < k70_soc_records; i++) {
			struct sleep_stats st;

			memcpy_fromio(&st, k70_soc_stats[i].base, sizeof(st));
			pr_info("K70Boundary: phase=%s type=%#x count=%u ticks=%llu entered=%llu exited=%llu now=%llu\n",
				phase, st.stat_type, st.count, st.accumulated,
				st.last_entered_at, st.last_exited_at, arch_timer_read_counter());
			if (k70_soc_stats[i].appended_stats_avail)
				pr_info("K70AOSSClients: phase=%s type=%#x votes=%#x\n", phase,
					st.stat_type, readl_relaxed(k70_soc_stats[i].base + sizeof(st)));
		}
		vermeer_ddr_boundary(d->votes, phase);
		vermeer_pd_boundary(phase);
		vermeer_snapshot_votes(d->votes, resume);
	}
	return 0;
}

static int k70_votes_suspend_late(struct device *dev)
{
	return k70_votes_pm(dev, false);
}

static int k70_votes_resume_early(struct device *dev)
{
	return k70_votes_pm(dev, true);
}

static const struct dev_pm_ops k70_votes_ops = {
	.suspend_late = k70_votes_suspend_late,
	.resume_early = k70_votes_resume_early,
};
#endif

static struct platform_driver qcom_stats = {
	.probe = qcom_stats_probe,
	.remove = qcom_stats_remove,
	.driver = {
		.name = "qcom_stats",
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
		.pm = &k70_votes_ops,
#endif
		.of_match_table = qcom_stats_table,
	},
};

static int __init qcom_stats_init(void)
{
	return platform_driver_register(&qcom_stats);
}
late_initcall(qcom_stats_init);

static void __exit qcom_stats_exit(void)
{
	platform_driver_unregister(&qcom_stats);
}
module_exit(qcom_stats_exit)

MODULE_DESCRIPTION("Qualcomm Technologies, Inc. (QTI) Stats driver");
MODULE_LICENSE("GPL v2");
