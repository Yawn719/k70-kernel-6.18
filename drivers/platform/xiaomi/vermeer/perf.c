// SPDX-License-Identifier: GPL-2.0-only
/* Kalama perf HAL requests for Vermeer. */
#include <linux/cgroup.h>
#include <linux/cpufreq.h>
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/of.h>
#include <linux/sched/topology.h>
#include <linux/sysctl.h>
#include <linux/vermeer_perf.h>
#include <linux/workqueue.h>

#include "migt.h"

static DEFINE_MUTEX(perf_lock);
static int boost_mode __read_mostly;
static unsigned int votes[3];
static bool release_pending;

static int update_boost(int value)
{
	unsigned int i;

	if (value < -3 || value > 3)
		return -EINVAL;
	if (!value) {
		memset(votes, 0, sizeof(votes));
	} else if (value < 0) {
		if (votes[-value - 1])
			votes[-value - 1]--;
	} else {
		if (votes[value - 1] == UINT_MAX)
			return -EOVERFLOW;
		votes[value - 1]++;
	}
	release_pending = false;
	for (i = 0; i < ARRAY_SIZE(votes); i++)
		if (votes[i])
			break;
	WRITE_ONCE(boost_mode, i == ARRAY_SIZE(votes) ? 0 : i + 1);
	return 0;
}

static int boost_handler(const struct ctl_table *table, int write, void *buf,
			 size_t *lenp, loff_t *pos)
{
	int value, ret;
	const struct ctl_table tmp = { .data = &value, .maxlen = sizeof(value) };
	size_t count = *lenp;

	guard(mutex)(&perf_lock);
	value = boost_mode;
	if (write && (*pos || !*lenp))
		return -EINVAL;
	ret = proc_dointvec(&tmp, write, buf, lenp, pos);
	if (ret || !write)
		return ret;
	if (*lenp != count)
		return -EINVAL;
	return update_boost(value);
}

/*
 * Two boundaries: little to middle, middle to prime. Publish both bytes
 * together so the wakeup path never takes the sysctl writer's mutex.
 */
static unsigned int migrate_up __read_mostly;
static unsigned int migrate_down __read_mostly;

static int set_migration(unsigned int *pair, unsigned int first, unsigned int second)
{
	bool up = pair == &migrate_up;
	unsigned int other = up ? migrate_down : migrate_up;

	if (first < 1 || first > 100 || second < 1 || second > 100)
		return -ERANGE;
	if (up && (first < (other & 255) || second < (other >> 8)))
		return -EINVAL;
	if (!up && (first > (other & 255) || second > (other >> 8)))
		return -EINVAL;
	WRITE_ONCE(*pair, first | (second << 8));
	return 0;
}

static int migration_handler(const struct ctl_table *table, int write, void *buf,
			     size_t *lenp, loff_t *pos)
{
	unsigned int *pair = table->data;
	int values[2] = {};
	const struct ctl_table tmp = { .data = values, .maxlen = sizeof(values) };
	size_t count = *lenp;
	int ret;

	guard(mutex)(&perf_lock);
	if (!write) {
		values[0] = *pair & 255;
		values[1] = *pair >> 8;
	} else if (*pos || !count || count >= PAGE_SIZE || memchr(buf, '\0', count)) {
		return -EINVAL;
	}
	ret = proc_dointvec(&tmp, write, buf, lenp, pos);
	if (ret || !write)
		return ret;
	if (*lenp != count || !values[1])
		return -EINVAL;
	return set_migration(pair, values[0], values[1]);
}

/*
 * EAS tests utilization against a strict 80% capacity limit. Move only
 * the WALT contribution across that boundary when the ROM threshold
 * disagrees. Projected PELT load and uclamp still have the final say.
 */
unsigned long vermeer_fit_demand(unsigned long demand, unsigned long capacity,
				 int prev, int cpu)
{
	unsigned int pair, pct;
	unsigned long limit;

	if (!demand || !capacity || cpu >= 7)
		return demand;
	pair = prev >= (cpu < 3 ? 3 : 7) ? READ_ONCE(migrate_down) : READ_ONCE(migrate_up);
	pct = cpu < 3 ? pair & 255 : pair >> 8;
	if (!pct)
		return demand;
	limit = DIV_ROUND_UP(capacity * 4, 5);
	if (demand * 100 >= capacity * pct)
		return max(demand, limit);
	return min(demand, limit - 1);
}

static const struct ctl_table boost_table[] = {
	{
		.procname = "sched_upmigrate",
		.data = &migrate_up,
		.maxlen = sizeof(migrate_up),
		.mode = 0644,
		.proc_handler = migration_handler,
	},
	{
		.procname = "sched_downmigrate",
		.data = &migrate_down,
		.maxlen = sizeof(migrate_down),
		.mode = 0644,
		.proc_handler = migration_handler,
	},
	{
		.procname = "sched_boost",
		.data = &boost_mode,
		.maxlen = sizeof(int),
		.mode = 0644,
		.proc_handler = boost_handler,
	},
};

/* Called under RCU in EAS. Bias placement, never change affinity or PELT. */
unsigned long vermeer_boost_demand(struct task_struct *p, unsigned long demand)
{
#ifdef CONFIG_CPUSETS
	int mode = READ_ONCE(boost_mode);
	char name[sizeof("top-app")];

	if (vermeer_game_vip(p))
		mode = 1;
	if (!mode || (mode == 2 && !demand) || (mode == 3 && !thread_group_leader(p)))
		return demand;
	if (cgroup_name(task_cgroup(p, cpuset_cgrp_id), name, sizeof(name)) < 0 ||
	    strcmp(name, "top-app"))
		return demand;
	/* CPU0 belongs to the little cluster. Let EAS pick a fitting larger CPU. */
	demand = max(demand, arch_scale_cpu_capacity(0));
#endif
	return demand;
}

/* Per-CPU votes aggregate naturally on each shared policy's QoS lists. */
struct perf_limit {
	struct freq_qos_request req[2];
};

static struct perf_limit limits[NR_CPUS];

/* Only match the Kalama launcher transition observed on Vermeer. */
static pid_t little_writer;
static unsigned long little_written;

static bool launcher_limits(int middle)
{
	int cpu;

	if (boost_mode || nr_cpu_ids != 8)
		return false;
	for (cpu = 0; cpu < nr_cpu_ids; cpu++) {
		struct freq_qos_request *req = limits[cpu].req;
		int floor = cpu < 3 ? 1555200 : cpu < 7 ? middle : 0;

		if (!freq_qos_request_active(&req[0]) || !freq_qos_request_active(&req[1]) ||
		    req[0].pnode.prio != floor || req[1].pnode.prio != FREQ_QOS_MAX_DEFAULT_VALUE)
			return false;
	}
	return true;
}

static void release_launcher_floor(struct work_struct *work);
static DECLARE_DELAYED_WORK(launcher_work, release_launcher_floor);

static void release_launcher_floor(struct work_struct *work)
{
	int cpu;

	guard(mutex)(&perf_lock);
	/* A newer transition may have requeued this work while we waited. */
	if (!release_pending || delayed_work_pending(&launcher_work))
		return;
	release_pending = false;
	if (!launcher_limits(0))
		return;
	for (cpu = 0; cpu < 3; cpu++)
		freq_qos_update_request(&limits[cpu].req[0], FREQ_QOS_MIN_DEFAULT_VALUE);
}

/*
 * PERFD-SERVER can fail to reset the little cluster after dropping the
 * middle floor ~720 ms later. Never time out a standalone frequency vote.
 * The comm check narrows the workaround, it does not grant write access.
 */
static void track_launcher_floor(const int *values, bool paired)
{
	char comm[TASK_COMM_LEN];

	if (nr_cpu_ids != 8)
		return;
	get_task_comm(comm, current);
	if (values[0] >= 0 || values[1] >= 0 || values[2] >= 0) {
		little_writer = 0;
		if (values[0] == 1555200 && values[1] == 1555200 && values[2] == 1555200 &&
		    !strcmp(comm, "PERFD-SERVER")) {
			little_writer = current->pid;
			little_written = jiffies;
		}
	} else if (paired && little_writer == current->pid &&
		   time_before(jiffies, little_written + 2 * HZ) && launcher_limits(0)) {
		little_writer = 0;
		release_pending = true;
		mod_delayed_work(system_wq, &launcher_work, 5 * HZ);
	}
}

static int policy_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct cpufreq_policy *policy = data;
	int cpu, ret;

	guard(mutex)(&perf_lock);
	release_pending = false;
	little_writer = 0;
	for_each_cpu(cpu, policy->related_cpus) {
		struct freq_qos_request *req = limits[cpu].req;

		if (event == CPUFREQ_CREATE_POLICY) {
			ret = freq_qos_add_request(&policy->constraints, &req[0],
						   FREQ_QOS_MIN, FREQ_QOS_MIN_DEFAULT_VALUE);
			if (ret < 0)
				goto remove;
			ret = freq_qos_add_request(&policy->constraints, &req[1],
						   FREQ_QOS_MAX, FREQ_QOS_MAX_DEFAULT_VALUE);
			if (ret < 0)
				goto remove;
			continue;
		}
remove:
		if (event == CPUFREQ_CREATE_POLICY)
			pr_warn("vermeer: CPU%d frequency vote failed: %d\n", cpu, ret);
		if (freq_qos_request_active(&req[0]))
			freq_qos_remove_request(&req[0]);
		if (freq_qos_request_active(&req[1]))
			freq_qos_remove_request(&req[1]);
	}
	return NOTIFY_OK;
}

static struct notifier_block policy_nb = { .notifier_call = policy_event };

static struct kobj_attribute cpu_min_freq, cpu_max_freq;

static ssize_t limit_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	int cpu, len = 0;
	bool upper = attr == &cpu_max_freq;

	guard(mutex)(&perf_lock);
	for_each_present_cpu(cpu) {
		struct freq_qos_request *req = &limits[cpu].req[upper];

		if (freq_qos_request_active(req))
			len += sysfs_emit_at(buf, len, "%d:%d ", cpu, req->pnode.prio);
	}
	return len + sysfs_emit_at(buf, len, "\n");
}

static int parse_limits(char *buf, bool upper, int *values)
{
	char *pair, *key;
	unsigned int cpu, freq;
	bool found = false;

	while ((pair = strsep(&buf, " \t\n"))) {
		if (!*pair)
			continue;
		key = strsep(&pair, ":");
		if (!pair || kstrtouint(key, 10, &cpu) || cpu >= nr_cpu_ids ||
		    !cpu_present(cpu) || kstrtouint(pair, 10, &freq))
			return -EINVAL;
		if (upper && (!freq || freq == UINT_MAX))
			freq = FREQ_QOS_MAX_DEFAULT_VALUE;
		if (freq > INT_MAX)
			return -ERANGE;
		values[cpu] = freq;
		found = true;
	}
	return found ? 0 : -EINVAL;
}

static ssize_t limit_store(struct kobject *kobj, struct kobj_attribute *attr,
			   const char *buf, size_t count)
{
	char *copy __free(kfree) = NULL;
	bool upper = attr == &cpu_max_freq;
	int values[NR_CPUS], cpu, ret;
	bool paired;

	if (memchr(buf, '\0', count))
		return -EINVAL;
	copy = kstrdup(buf, GFP_KERNEL);

	if (!copy)
		return -ENOMEM;
	memset(values, -1, sizeof(values));
	ret = parse_limits(copy, upper, values);
	if (ret)
		return ret;

	guard(mutex)(&perf_lock);
	for_each_present_cpu(cpu)
		if (values[cpu] >= 0 && !freq_qos_request_active(&limits[cpu].req[upper]))
			return -ENODEV;
	release_pending = false;
	paired = !upper && little_writer && launcher_limits(1536000);
	for_each_present_cpu(cpu) {
		if (values[cpu] < 0)
			continue;
		ret = freq_qos_update_request(&limits[cpu].req[upper], values[cpu]);
		if (ret < 0)
			return ret;
	}
	if (!upper)
		track_launcher_floor(values, paired);
	return count;
}

static struct kobj_attribute cpu_min_freq = __ATTR(cpu_min_freq, 0644, limit_show, limit_store);
static struct kobj_attribute cpu_max_freq = __ATTR(cpu_max_freq, 0644, limit_show, limit_store);
static struct attribute *perf_attrs[] = {
	&cpu_min_freq.attr, &cpu_max_freq.attr, NULL,
};
static const struct attribute_group perf_group = {
	.name = "parameters",
	.attrs = perf_attrs,
};

static int __init vermeer_perf_init(void)
{
	struct kobject *kobj;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	kobj = kobject_create_and_add("msm_performance", kernel_kobj);
	if (!kobj)
		return -ENOMEM;
	ret = sysfs_create_group(kobj, &perf_group);
	if (ret)
		goto put;
	ret = cpufreq_register_notifier(&policy_nb, CPUFREQ_POLICY_NOTIFIER);
	if (ret) {
		sysfs_remove_group(kobj, &perf_group);
		goto put;
	}
	WRITE_ONCE(migrate_up, 95 | (95 << 8));
	WRITE_ONCE(migrate_down, 85 | (85 << 8));
	register_sysctl_init("walt", boost_table);
	return 0;
put:
	kobject_put(kobj);
	return ret;
}
/* Before qcom-cpufreq-hw registers at postcore_initcall. */
core_initcall_sync(vermeer_perf_init);
