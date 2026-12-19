// SPDX-License-Identifier: GPL-2.0-only
/*
 * Window-assisted load tracking and CPUFreq policy for Qualcomm SoCs.
 *
 * The 20 ms runnable window and frequency policy follow the SM8550 WALT
 * implementation in kernel/sched/walt/{walt,cpufreq_walt}.c.
 * Copyright (c) 2020-2021, The Linux Foundation. All rights reserved.
 * Copyright (c) 2022-2023 Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include <linux/vermeer_perf.h>

#define WALT_WINDOW_NS	(20 * NSEC_PER_MSEC)

struct walt_rq_load {
	seqcount_t seq;
	u64 window_start;
	u64 last_clock_task;
	u32 curr_busy;
	u32 prev_busy;
	bool enabled;
};

static DEFINE_PER_CPU(struct walt_rq_load, walt_rq_load);

#ifdef VERMEER_WALT_WAKEUP
unsigned int sysctl_sched_walt_wakeup __read_mostly = 1;
unsigned int sysctl_sched_walt_history __read_mostly;

/* Vermeer owns task OEM words 4 and 5. dup_task_struct() clears them. */
struct walt_task_load {
	u32 window_id;
	u32 history;
	u32 curr_busy;
	u32 prev_busy;
};

static inline struct walt_task_load *walt_task(struct task_struct *p)
{
	BUILD_BUG_ON(sizeof(struct walt_task_load) != 2 * sizeof(u64));
	BUILD_BUG_ON(ARRAY_SIZE(p->android_oem_data1) < 6);
	return (struct walt_task_load *)&p->android_oem_data1[4];
}

/* Four older windows in units of 1/256 capacity, newest in the low byte. */
static u32 walt_push_history(u32 history, u32 busy)
{
	return (history << 8) | min_t(u32, 255, busy / (WALT_WINDOW_NS / 256));
}

/* Keep work in maximum-capacity nanoseconds across CPU migrations. */
static void walt_account_task(struct task_struct *p, int cpu, u64 start,
			      u64 curr, u64 prev)
{
	struct walt_task_load *load = walt_task(p);
	unsigned long capacity = arch_scale_cpu_capacity(cpu);
	u32 id = div_u64(start, WALT_WINDOW_NS);
	u32 windows = id - load->window_id;

	if (windows) {
		/* Do not revive old bursts after two whole inactive windows. */
		if (!READ_ONCE(sysctl_sched_walt_history) || windows > 2) {
			load->history = 0;
		} else {
			load->history = walt_push_history(load->history, load->prev_busy);
			if (windows == 2)
				load->history = walt_push_history(load->history, load->curr_busy);
		}
		load->prev_busy = windows == 1 ? load->curr_busy : 0;
		load->curr_busy = 0;
		load->window_id = id;
	}
	load->curr_busy = min_t(u64, WALT_WINDOW_NS,
				load->curr_busy + cap_scale(curr, capacity));
	load->prev_busy = min_t(u64, WALT_WINDOW_NS,
				load->prev_busy + cap_scale(prev, capacity));
}

/* TTWU has waited for the task to leave its old CPU before selecting a CPU. */
static unsigned long walt_recent_util(struct task_struct *p)
{
	struct walt_task_load *load = walt_task(p);
	u32 id, age, busy, history, sum;

	if (!READ_ONCE(per_cpu(walt_rq_load, task_cpu(p)).enabled))
		return 0;
	id = div_u64(sched_clock_cpu(task_cpu(p)), WALT_WINDOW_NS);
	age = id - load->window_id;
	if (age >= 2)
		return 0;
	busy = load->curr_busy;
	if (!age)
		busy = max(busy, load->prev_busy);
	if (busy && READ_ONCE(sysctl_sched_walt_history)) {
		/* Simulate a rollover for a sleeping task without mutating it. */
		history = load->history;
		if (age)
			history = walt_push_history(history, load->prev_busy);
		sum = (history & 255) + ((history >> 8) & 255) +
		      ((history >> 16) & 255) + (history >> 24);
		sum = sum * (WALT_WINDOW_NS / 256) +
		      (age ? load->curr_busy : load->prev_busy);
		busy = max(busy, sum / 5);
	}
	return div_u64((u64)busy * SCHED_CAPACITY_SCALE, WALT_WINDOW_NS);
}

unsigned long walt_wakeup_util(struct task_struct *p)
{
	if (!READ_ONCE(sysctl_sched_walt_wakeup))
		return 0;
	return vermeer_boost_demand(p, walt_recent_util(p));
}
#endif

/* The scheduler supplies non-IRQ, non-steal time under the local rq lock. */
static void walt_account_rq(void *data, struct rq *rq, s64 delta, int *ret)
{
	int cpu = cpu_of(rq);
	struct walt_rq_load *load = &per_cpu(walt_rq_load, cpu);
	u64 now, elapsed, curr, prev, task_delta;
	unsigned long scale;

	if (!load->enabled)
		return;

	/*
	 * The PELT hook receives a shifted delta. Use the unscaled task
	 * clock so changing sched_pelt_lshift cannot change WALT load.
	 * Leave *ret untouched so normal PELT accounting still runs.
	 */
	task_delta = rq->clock_task - load->last_clock_task;
	load->last_clock_task = rq->clock_task;
	if (rq->curr == rq->idle)
		task_delta = 0;

	now = rq_clock(rq);
	elapsed = now - load->window_start;
	if (!task_delta && elapsed < WALT_WINDOW_NS)
		return;

	scale = arch_scale_freq_invariant() ? arch_scale_freq_capacity(cpu) :
		SCHED_CAPACITY_SCALE;
	write_seqcount_begin(&load->seq);
	if (elapsed >= WALT_WINDOW_NS) {
		u64 windows = div_u64(elapsed, WALT_WINDOW_NS);

		load->prev_busy = windows == 1 ? load->curr_busy : 0;
		load->curr_busy = 0;
		load->window_start += windows * WALT_WINDOW_NS;
		elapsed = now - load->window_start;
	}

	/* Charge at most the last two windows, including after a long idle. */
	curr = min(task_delta, elapsed);
	prev = min_t(u64, task_delta - curr, WALT_WINDOW_NS);
	curr = cap_scale(curr, scale);
	prev = cap_scale(prev, scale);
	load->curr_busy += curr;
	load->prev_busy += prev;
	write_seqcount_end(&load->seq);
#ifdef VERMEER_WALT_WAKEUP
	if (task_delta && rq->curr->sched_class == &fair_sched_class &&
	    READ_ONCE(sysctl_sched_walt_wakeup))
		walt_account_task(rq->curr, cpu, load->window_start, curr, prev);
#endif
}

static void walt_enable_cpu(int cpu, bool enable)
{
	struct walt_rq_load *load = &per_cpu(walt_rq_load, cpu);
	struct rq *rq = cpu_rq(cpu);
	struct rq_flags rf;

	rq_lock_irqsave(rq, &rf);
	if (enable) {
		u64 now;

		update_rq_clock(rq);
		now = rq_clock(rq);
		load->last_clock_task = rq->clock_task;
		write_seqcount_begin(&load->seq);
		load->window_start = div_u64(now, WALT_WINDOW_NS) * WALT_WINDOW_NS;
		load->prev_busy = 0;
		load->curr_busy = 0;
		write_seqcount_end(&load->seq);
	}
	WRITE_ONCE(load->enabled, enable);
	rq_unlock_irqrestore(rq, &rf);
}

static unsigned long walt_cpu_util(int cpu, u64 time, unsigned long cap)
{
	struct walt_rq_load *load = &per_cpu(walt_rq_load, cpu);
	unsigned long irq = cpu_util_irq(cpu_rq(cpu));
	unsigned long busy;
	unsigned int seq;
	u64 start;
	u32 prev, curr;
	s64 age;

	do {
		seq = read_seqcount_begin(&load->seq);
		start = load->window_start;
		curr = load->curr_busy;
		prev = load->prev_busy;
	} while (read_seqcount_retry(&load->seq, seq));

	/* A sibling can be tickless and leave the last snapshot behind. */
	age = time - start;
	if (age < 0 || age >= 2 * WALT_WINDOW_NS)
		busy = 0;
	else if (age >= WALT_WINDOW_NS)
		busy = curr;
	else
		busy = max(curr, prev);

	if (irq >= cap)
		return cap;

	busy = min_t(unsigned long, busy, WALT_WINDOW_NS);
	busy = mult_frac(busy, cap, WALT_WINDOW_NS);
	return irq + scale_irq_capacity(busy, irq, cap);
}

/* Keep explicit HAL requests in absolute utilization units, including zero. */
static unsigned long walt_threshold(int configured, unsigned long capacity)
{
	return configured < 0 ? capacity * 3 / 4 : (unsigned long)configured;
}

static unsigned long walt_target_util(struct sugov_cpu *sg_cpu,
				      unsigned long util, unsigned long min_perf,
				      unsigned long max_perf)
{
	const struct walt_tunables *walt = &sg_cpu->sg_policy->tunables->walt;
	struct cpufreq_policy *policy = sg_cpu->sg_policy->policy;
	unsigned long cap = arch_scale_cpu_capacity(sg_cpu->cpu);
	unsigned long thresh = walt_threshold(READ_ONCE(walt->target_load_thresh), cap);
	unsigned int hispeed = READ_ONCE(walt->hispeed_freq);
	unsigned int shift = READ_ONCE(walt->target_load_shift);
	unsigned int fmax = policy->cpuinfo.max_freq;
	unsigned long floor = 0;

	/*
	 * Compare against the frequency-invariant capacity: util is in the same
	 * domain, while scaling the threshold by the current frequency would make
	 * the hispeed floor self-latching (the lower the frequency, the easier it
	 * triggers) and turn it into a permanent floor.
	 */
	if (hispeed && util >= mult_frac(cap, READ_ONCE(walt->hispeed_load), 100))
		floor = mult_frac(cap, min(hispeed, fmax), fmax);

	util = mult_frac(util, 100 + READ_ONCE(walt->boost), 100);
	if (util >= thresh && cpu_util_rt(cpu_rq(sg_cpu->cpu)) < (cap >> 2))
		util = max(util + (util >> shift), map_util_perf(thresh));
	else
		util = map_util_perf(util);

	return max(min_perf, min(max_perf, max(util, floor)));
}

static unsigned int walt_adaptive_freq(const struct walt_tunables *walt,
				      unsigned int freq)
{
	unsigned int high = READ_ONCE(walt->adaptive_high_freq);
	unsigned int low = min_t(unsigned int, high, READ_ONCE(walt->adaptive_low_freq));

	/*
	 * Only honour a real band. With low == 0 (the usual half-configured
	 * state) clamping everything below high would pin the CPU above high.
	 */
	if (!high || !low || low >= high)
		return freq;

	if (freq < low)
		return low;
	if (freq <= high)
		return high;
	return freq;
}

static s64 walt_update_delay(struct sugov_policy *sg_policy, unsigned int next)
{
	const struct walt_tunables *walt = &sg_policy->tunables->walt;
	int up = READ_ONCE(walt->up_rate_limit_us);
	int down = READ_ONCE(walt->down_rate_limit_us);

	/* A zero frequency means the direction has yet to be determined. */
	if (!next)
		return (s64)min(up, down) * NSEC_PER_USEC;
	return (s64)(next > sg_policy->next_freq ? up : down) * NSEC_PER_USEC;
}

/* Use the sysfs tunable names consumed by the SM8550 vendor power HAL. */
#define WALT_TUNABLE_VALUE(_name, _min, _max, _value)					\
static ssize_t walt_##_name##_show(struct gov_attr_set *set, char *buf)	\
{										\
	struct sugov_tunables *tunables = to_sugov_tunables(set);		\
	return sysfs_emit(buf, "%d\n", (int)(_value));			\
}										\
static ssize_t walt_##_name##_store(struct gov_attr_set *set,		\
				   const char *buf, size_t count)	\
{										\
	struct sugov_tunables *tunables = to_sugov_tunables(set);		\
	int value;								\
										\
	if (kstrtoint(buf, 10, &value) || value < (_min) || value > (_max)) \
		return -EINVAL;							\
	WRITE_ONCE(tunables->walt._name, value);				\
	return count;								\
}										\
static struct governor_attr walt_attr_##_name =				\
	__ATTR(_name, 0644, walt_##_name##_show, walt_##_name##_store)

#define WALT_TUNABLE(_name, _min, _max) \
	WALT_TUNABLE_VALUE(_name, _min, _max, READ_ONCE(tunables->walt._name))

WALT_TUNABLE(up_rate_limit_us, 0, INT_MAX);
WALT_TUNABLE(down_rate_limit_us, 0, INT_MAX);
WALT_TUNABLE(hispeed_load, 0, 100);
WALT_TUNABLE(hispeed_freq, 0, INT_MAX);
WALT_TUNABLE_VALUE(target_load_thresh, -1, SCHED_CAPACITY_SCALE,
		   walt_threshold(READ_ONCE(tunables->walt.target_load_thresh),
				  arch_scale_cpu_capacity(tunables->walt.policy_cpu)));
WALT_TUNABLE(target_load_shift, 0, SCHED_CAPACITY_SHIFT);
WALT_TUNABLE(adaptive_low_freq, 0, INT_MAX);
WALT_TUNABLE(adaptive_high_freq, 0, INT_MAX);
WALT_TUNABLE(boost, -100, 1000);
#undef WALT_TUNABLE
#undef WALT_TUNABLE_VALUE

static struct attribute *walt_attrs[] = {
	&walt_attr_up_rate_limit_us.attr,
	&walt_attr_down_rate_limit_us.attr,
	&walt_attr_hispeed_load.attr,
	&walt_attr_hispeed_freq.attr,
	&walt_attr_target_load_thresh.attr,
	&walt_attr_target_load_shift.attr,
	&walt_attr_adaptive_low_freq.attr,
	&walt_attr_adaptive_high_freq.attr,
	&walt_attr_boost.attr,
	NULL
};
ATTRIBUTE_GROUPS(walt);
