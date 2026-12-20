// SPDX-License-Identifier: GPL-2.0-only
/* Vermeer MIGT frame timeout votes. No task priority or affinity changes. */
#include <linux/cgroup.h>
#include <linux/cpufreq.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pid.h>
#include <linux/sched/signal.h>
#include <linux/sched/cputime.h>
#include "migt.h"
#include <linux/workqueue.h>
#include <trace/events/sched.h>

static DEFINE_MUTEX(game_lock);
static struct freq_qos_request floors[NR_CPUS];
static unsigned int freq[NR_CPUS], ceiling[NR_CPUS];
static struct freq_qos_request caps[NR_CPUS];
static unsigned int slack_ms = 1000;
static bool capped;
static unsigned long cap_expires;
static unsigned int duration = 50, threshold = 18, policy;
static struct pid *renderer;
static unsigned long deadline, expires;
static bool waiting, boosted;

/* Only threads that have submitted frame or render events are eligible.
 * WALT observes an expiring hint, never a permanent per-task priority.
 */
#define MAX_VIPS 8
static struct {
	struct pid *pid;
	unsigned long until;
	u64 last_runtime, last_frame;
	unsigned int load;
} renders[MAX_VIPS];

static unsigned int vip_count = 2, vip_threshold = 60, render_big;
static unsigned int flw, flw_freq, glk_off = 1;
static unsigned int glk_min[3], glk_max[3], frame_load;
static unsigned int candidates = MAX_VIPS, super_tasks = MAX_VIPS, force_big, reset_runtime;
static unsigned int fps_ratio = 10, delta_us = 1650, fbreak, walt_limit;
static bool frame_break;
static u32 game_uid;
static u64 frames, late_frames;

/* Only propagate a frame hint within its thread group and original deadline.
 * sched_waking runs under p->pi_lock, so never allocate or take game_lock.
 */
struct wake_member {
	pid_t pid;
	u64 start;
	unsigned int depth;
};

#define MAX_WAKE_DEPTH 3
static struct wake_member chain[MAX_VIPS];
static unsigned int members, wake_chain;
static unsigned long chain_until;
static pid_t chain_tgid;
static DEFINE_RAW_SPINLOCK(chain_lock);

static int find_member(pid_t pid, u64 start)
{
	for (unsigned int i = 0; i < members; i++)
		if (chain[i].pid == pid && chain[i].start == start)
			return i;
	return -1;
}

static void follow_wake(pid_t from, u64 from_start, pid_t to, u64 to_start, unsigned int limit)
{
	int source = find_member(from, from_start);
	int dest;
	unsigned int depth;

	if (source < 0 || chain[source].depth >= MAX_WAKE_DEPTH)
		return;
	depth = chain[source].depth + 1;
	dest = find_member(to, to_start);
	if (dest >= 0) {
		chain[dest].depth = min(chain[dest].depth, depth);
	} else if (members < limit && members < ARRAY_SIZE(chain)) {
		chain[members++] = (struct wake_member){ to, to_start, depth };
	}
}

static void frame_waking(void *unused, struct task_struct *task)
{
	if (!in_task() || task_tgid_nr(current) != READ_ONCE(chain_tgid) ||
	    !same_thread_group(current, task))
		return;
	guard(raw_spinlock_irqsave)(&chain_lock);
	if (members && time_before(jiffies, chain_until))
		follow_wake(task_pid_nr(current), current->start_boottime,
			    task_pid_nr(task), task->start_boottime, READ_ONCE(vip_count));
}

static void start_chain(void)
{
	guard(raw_spinlock_irqsave)(&chain_lock);
	chain[0] = (struct wake_member){ task_pid_nr(current), current->start_boottime, 0 };
	members = 1;
	chain_until = jiffies + msecs_to_jiffies(duration);
	WRITE_ONCE(chain_tgid, task_tgid_nr(current));
}

static void stop_chain(void)
{
	guard(raw_spinlock_irqsave)(&chain_lock);
	WRITE_ONCE(chain_tgid, 0);
	members = 0;
}

static bool chain_vip(struct task_struct *task)
{
	if (!READ_ONCE(wake_chain) || task_tgid_nr(task) != READ_ONCE(chain_tgid))
		return false;
	guard(raw_spinlock_irqsave)(&chain_lock);
	return time_before(jiffies, chain_until) &&
	       find_member(task_pid_nr(task), task->start_boottime) > 0;
}

bool vermeer_game_vip(struct task_struct *task)
{
	int i;

	if ((!READ_ONCE(render_big) && !READ_ONCE(force_big)) || !READ_ONCE(policy))
		return false;
	for (i = 0; i < READ_ONCE(candidates); i++)
		if (READ_ONCE(renders[i].pid) == task_pid(task) &&
		    time_before(jiffies, READ_ONCE(renders[i].until)))
			return true;
	return chain_vip(task);
}

static void clear_renders(void)
{
	int i;

	for (i = 0; i < MAX_VIPS; i++) {
		struct pid *pid = renders[i].pid;

		WRITE_ONCE(renders[i].pid, NULL);
		WRITE_ONCE(renders[i].until, jiffies);
		renders[i].last_frame = 0;
		renders[i].load = 0;
		put_pid(pid);
	}
	frame_load = 0;
	frame_break = false;
}

static unsigned int update_render(bool frame)
{
	u64 now = ktime_get_ns(), runtime = task_sched_runtime(current);
	int i, slot = 0;

	for (i = 0; i < candidates; i++) {
		if (renders[i].pid == task_pid(current)) {
			slot = i;
			break;
		}
		if (renders[i].last_frame < renders[slot].last_frame)
			slot = i;
	}
	if (i == candidates) {
		struct pid *old = renders[slot].pid;

		WRITE_ONCE(renders[slot].until, jiffies);
		WRITE_ONCE(renders[slot].pid, get_task_pid(current, PIDTYPE_PID));
		put_pid(old);
		renders[slot].load = 0;
	} else {
		u64 elapsed = now - renders[slot].last_frame;
		u64 busy = min(runtime - renders[slot].last_runtime, elapsed);

		if (elapsed && elapsed <= NSEC_PER_SEC) {
			unsigned int load = div64_u64(busy * 100, elapsed);

			renders[slot].load = (renders[slot].load + load * 3) / 4;
		} else {
			renders[slot].load = 0;
		}
	}
	renders[slot].last_frame = now;
	renders[slot].last_runtime = runtime;
	if (frame || force_big || renders[slot].load >= vip_threshold) {
		unsigned int live = 0, weakest = slot;

		for (i = 0; i < candidates; i++) {
			if (i == slot || !renders[i].pid || !time_before(jiffies, renders[i].until))
				continue;
			if (!live || renders[i].load < renders[weakest].load)
				weakest = i;
			live++;
		}
		if (live >= min(vip_count, super_tasks)) {
			if (!frame && renders[slot].load <= renders[weakest].load)
				return renders[slot].load;
			WRITE_ONCE(renders[weakest].until, jiffies);
		}
		WRITE_ONCE(renders[slot].until, jiffies + msecs_to_jiffies(duration));
	}
	return renders[slot].load;
}

static unsigned int frame_floor(unsigned int cpu)
{
	unsigned int cluster = cpu < 3 ? 0 : cpu < 7 ? 1 : 2;
	unsigned int khz = freq[cpu];

	if (flw && flw_freq)
		khz = div_u64((u64)khz * frame_load, 100);
	if (!glk_off) {
		khz = max(khz, glk_min[cluster]);
		if (glk_max[cluster] && !frame_break)
			khz = min(khz, glk_max[cluster]);
	}
	return khz;
}

static int frame_cap(unsigned int cpu, bool active)
{
	unsigned int cluster = cpu < 3 ? 0 : cpu < 7 ? 1 : 2;
	int cap = active && ceiling[cpu] ? ceiling[cpu] : FREQ_QOS_MAX_DEFAULT_VALUE;

	if (active && walt_limit && !glk_off && glk_max[cluster] && !frame_break)
		cap = min(cap, (int)glk_max[cluster]);
	return cap;
}

static bool top_app(struct task_struct *task)
{
	char name[sizeof("top-app")];

	guard(rcu)();
	return cgroup_name(task_cgroup(task, cpuset_cgrp_id), name, sizeof(name)) >= 0 &&
	       !strcmp(name, "top-app");
}

static void vote(bool on)
{
	int cpu;

	for_each_present_cpu(cpu)
		if (freq_qos_request_active(&floors[cpu]))
			freq_qos_update_request(&floors[cpu], on ? frame_floor(cpu) : 0);
	boosted = on;
}

static void limit_frame(bool on)
{
	int cpu;

	for_each_present_cpu(cpu)
		if (freq_qos_request_active(&caps[cpu]))
			freq_qos_update_request(&caps[cpu], frame_cap(cpu, on));
	capped = on;
}

/* FLW advances the frame deadline by target_delta microseconds. */
static unsigned int frame_budget_us(void)
{
	unsigned int budget = threshold * 1000;

	if (flw)
		budget -= min(delta_us, budget - 1000);
	return budget + (flw ? budget * fps_ratio / 100 : 0);
}

static void frame_timeout(struct work_struct *work);
static DECLARE_DELAYED_WORK(frame_work, frame_timeout);

static void arm_timer(void)
{
	unsigned long next = waiting ? deadline : expires;
	unsigned long now = jiffies;

	if (boosted && time_before(expires, next))
		next = expires;
	if (capped && ((!waiting && !boosted) || time_before(cap_expires, next)))
		next = cap_expires;
	if (waiting || boosted || capped)
		mod_delayed_work(system_wq, &frame_work, time_after(next, now) ? next - now : 0);
}

static void frame_timeout(struct work_struct *work)
{
	struct task_struct *task;

	guard(mutex)(&game_lock);
	if (capped && time_after_eq(jiffies, cap_expires))
		limit_frame(false);
	if (boosted && time_after_eq(jiffies, expires)) {
		frame_break = false;
		vote(false);
		if (capped)
			limit_frame(true);
	}
	if (waiting && time_after_eq(jiffies, deadline)) {
		task = get_pid_task(renderer, PIDTYPE_PID);
		if (task && policy && top_app(task)) {
			late_frames++;
			frame_break = fbreak || vermeer_metis_break();
			if (frame_break && capped)
				limit_frame(true);
			frame_load = 100;
			vote(true);
			expires = jiffies + msecs_to_jiffies(duration);
		}
		if (task)
			put_task_struct(task);
		put_pid(renderer);
		renderer = NULL;
		waiting = false;
	}
	arm_timer();
}

static void reset_game(void)
{
	waiting = false;
	stop_chain();
	clear_renders();
	put_pid(renderer);
	renderer = NULL;
	if (boosted)
		vote(false);
	if (capped)
		limit_frame(false);
}

static long frame_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	/* OS4 dispatches the frame event by the low byte, with no payload. */
	if (_IOC_NR(cmd) != 1 && _IOC_NR(cmd) != 3 && _IOC_NR(cmd) != 4)
		return -ENOTTY;
	if (!top_app(current))
		return -EPERM;
	guard(mutex)(&game_lock);
	if (!policy)
		return 0;
	if (game_uid != __kuid_val(current_uid())) {
		reset_game();
		game_uid = __kuid_val(current_uid());
	}
	if (_IOC_NR(cmd) == 4) {
		/* Only privileged sysfs writers can select a nonzero limit. */
		limit_frame(true);
		cap_expires = jiffies + msecs_to_jiffies(slack_ms);
		arm_timer();
		return 0;
	}
	if (_IOC_NR(cmd) == 3) {
		update_render(false);
		return 0;
	}
	frames++;
	frame_load = update_render(true);
	if (wake_chain && (render_big || force_big))
		start_chain();
	if (flw && flw_freq && frame_load >= vip_threshold) {
		vote(true);
		expires = jiffies + msecs_to_jiffies(duration);
	}
	put_pid(renderer);
	renderer = get_task_pid(current, PIDTYPE_PID);
	waiting = true;
	deadline = jiffies + usecs_to_jiffies(frame_budget_us());
	arm_timer();
	return 0;
}

static const struct file_operations game_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = frame_ioctl,
	.compat_ioctl = frame_ioctl,
};

static struct miscdevice game_dev = {
	.minor = MISC_DYNAMIC_MINOR, .name = "migt", .fops = &game_fops,
};

static bool game_admin(void)
{
	/* Stock init changes the DAC modes of these parameters after boot. */
	uid_t uid = __kuid_val(current_euid());

	return uid == 0 || uid == 1000;
}

static struct kobj_attribute migt_ceiling_freq;

static ssize_t migt_freq_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	unsigned int *table = attr == &migt_ceiling_freq ? ceiling : freq;
	int n = 0, cpu;

	guard(mutex)(&game_lock);
	for_each_present_cpu(cpu)
		n += sysfs_emit_at(buf, n, "%d:%u ", cpu, table[cpu]);
	return n + sysfs_emit_at(buf, n, "\n");
}

static int parse_freq(char *buf, unsigned int *values)
{
	char *pair, *key;
	unsigned int cpu, khz;
	bool found = false;

	buf = strim(buf);
	if (!strchr(buf, ':')) {
		if (kstrtouint(buf, 10, &khz) || khz > INT_MAX)
			return -EINVAL;
		for_each_present_cpu(cpu)
			values[cpu] = khz;
		return 0;
	}
	while ((pair = strsep(&buf, " \t"))) {
		if (!*pair)
			continue;
		key = strsep(&pair, ":");
		if (!pair || kstrtouint(key, 10, &cpu) || cpu >= nr_cpu_ids ||
		    !cpu_present(cpu) || kstrtouint(pair, 10, &khz) || khz > INT_MAX)
			return -EINVAL;
		values[cpu] = khz;
		found = true;
	}
	return found ? 0 : -EINVAL;
}

static ssize_t migt_freq_store(struct kobject *kobj, struct kobj_attribute *attr,
			       const char *buf, size_t count)
{
	unsigned int *table = attr == &migt_ceiling_freq ? ceiling : freq;
	unsigned int values[NR_CPUS];
	char *copy __free(kfree) = NULL;

	if (!game_admin())
		return -EPERM;
	if (memchr(buf, 0, count))
		return -EINVAL;
	copy = kstrdup(buf, GFP_KERNEL);
	if (!copy)
		return -ENOMEM;
	guard(mutex)(&game_lock);
	memcpy(values, table, sizeof(values));
	if (parse_freq(copy, values))
		return -EINVAL;
	memcpy(table, values, sizeof(values));
	if (table == ceiling && capped)
		limit_frame(true);
	if (table == freq && boosted)
		vote(true);
	return count;
}

struct game_param {
	struct kobj_attribute attr;
	unsigned int *value;
	unsigned int min, max;
};

static ssize_t param_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct game_param *p = container_of(attr, struct game_param, attr);

	guard(mutex)(&game_lock);
	return sysfs_emit(buf, "%u\n", *p->value);
}

static ssize_t param_store(struct kobject *kobj, struct kobj_attribute *attr,
			   const char *buf, size_t count)
{
	struct game_param *p = container_of(attr, struct game_param, attr);
	unsigned int value;

	if (!game_admin())
		return -EPERM;
	if (memchr(buf, 0, count) || kstrtouint(buf, 10, &value) ||
	    value < p->min || value > p->max)
		return -EINVAL;
	guard(mutex)(&game_lock);
	if (p->value == &reset_runtime) {
		if (value)
			reset_game();
		return count;
	}
	if (p->value == &wake_chain && value != wake_chain) {
		if (value) {
			int ret = register_trace_sched_waking(frame_waking, NULL);

			if (ret)
				return ret;
		} else {
			unregister_trace_sched_waking(frame_waking, NULL);
			tracepoint_synchronize_unregister();
			stop_chain();
		}
	}
	if (p->value == &render_big && !value)
		stop_chain();
	WRITE_ONCE(*p->value, value);
	if (!policy || p->value == &vip_count || p->value == &candidates ||
	    p->value == &super_tasks)
		reset_game();
	else {
		if (boosted)
			vote(true);
		if (capped)
			limit_frame(true);
	}
	return count;
}

#define GAME_PARAM(name, var, low, high) \
	static struct game_param name = { __ATTR(name, 0644, param_show, param_store), \
					  &var, low, high }
GAME_PARAM(force_reset_runtime, reset_runtime, 0, 1);
GAME_PARAM(force_stask_to_big, force_big, 0, 1);
GAME_PARAM(fps_variance_ratio, fps_ratio, 0, 100);
GAME_PARAM(glk_fbreak_enable, fbreak, 0, 1);
GAME_PARAM(glk_freq_limit_walt, walt_limit, 0, 1);
GAME_PARAM(stask_candidate_num, candidates, 1, MAX_VIPS);
GAME_PARAM(super_task_max_num, super_tasks, 1, MAX_VIPS);
GAME_PARAM(target_delta, delta_us, 0, 1000000);
GAME_PARAM(wake_chain_enable, wake_chain, 0, 1);
GAME_PARAM(ceiling_slack_ms, slack_ms, 1, 5000);
GAME_PARAM(migt_ms, duration, 1, 500);
GAME_PARAM(migt_thresh, threshold, 1, 1000);
GAME_PARAM(boost_policy, policy, 0, 1);
GAME_PARAM(flw_enable, flw, 0, 1);
GAME_PARAM(flw_freq_enable, flw_freq, 0, 1);
GAME_PARAM(glk_disable, glk_off, 0, 1);
GAME_PARAM(set_render_as_stask, render_big, 0, 1);
GAME_PARAM(vip_task_max_num, vip_count, 1, MAX_VIPS);
GAME_PARAM(migt_viptask_thresh, vip_threshold, 0, 100);

static ssize_t cluster_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	unsigned int *v = !strcmp(attr->attr.name, "glk_minfreq") ? glk_min : glk_max;

	guard(mutex)(&game_lock);
	return sysfs_emit(buf, "%u,%u,%u\n", v[0], v[1], v[2]);
}

static ssize_t cluster_store(struct kobject *kobj, struct kobj_attribute *attr,
			     const char *buf, size_t count)
{
	bool lower = !strcmp(attr->attr.name, "glk_minfreq");
	unsigned int values[3];
	char *copy __free(kfree) = NULL;
	char *next, *token;
	int i;

	if (!game_admin())
		return -EPERM;
	if (memchr(buf, 0, count))
		return -EINVAL;
	copy = kstrdup(buf, GFP_KERNEL);
	if (!copy)
		return -ENOMEM;
	next = strim(copy);
	guard(mutex)(&game_lock);
	for (i = 0; i < ARRAY_SIZE(values); i++) {
		token = strsep(&next, ",");
		if (!token || kstrtouint(strim(token), 10, &values[i]) || values[i] > INT_MAX)
			return -EINVAL;
		if (lower ? (glk_max[i] && values[i] > glk_max[i]) :
			    (values[i] && values[i] < glk_min[i]))
			return -ERANGE;
	}
	if (next)
		return -EINVAL;
	memcpy(lower ? glk_min : glk_max, values, sizeof(values));
	if (capped)
		limit_frame(true);
	if (boosted)
		vote(true);
	return count;
}

static ssize_t frame_stats_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	guard(mutex)(&game_lock);
	return sysfs_emit(buf, "frames=%llu timeouts=%llu load=%u boosted=%u capped=%u\n",
			  frames, late_frames, frame_load, boosted, capped);
}
static struct kobj_attribute frame_stats = __ATTR_RO(frame_stats);
static struct kobj_attribute glk_minfreq = __ATTR(glk_minfreq, 0644, cluster_show, cluster_store);
static struct kobj_attribute glk_maxfreq = __ATTR(glk_maxfreq, 0644, cluster_show, cluster_store);
static struct kobj_attribute migt_freq = __ATTR_RW(migt_freq);
static struct kobj_attribute migt_ceiling_freq =
	__ATTR(migt_ceiling_freq, 0644, migt_freq_show, migt_freq_store);
static struct attribute *game_attrs[] = {
	&force_reset_runtime.attr.attr, &force_stask_to_big.attr.attr,
	&fps_variance_ratio.attr.attr, &glk_fbreak_enable.attr.attr,
	&glk_freq_limit_walt.attr.attr, &stask_candidate_num.attr.attr,
	&super_task_max_num.attr.attr, &target_delta.attr.attr,
	&migt_ceiling_freq.attr, &ceiling_slack_ms.attr.attr,
	&wake_chain_enable.attr.attr, &migt_ms.attr.attr, &migt_thresh.attr.attr, &boost_policy.attr.attr, &migt_freq.attr,
	&flw_enable.attr.attr, &flw_freq_enable.attr.attr, &glk_disable.attr.attr,
	&glk_minfreq.attr, &glk_maxfreq.attr, &set_render_as_stask.attr.attr,
	&vip_task_max_num.attr.attr, &migt_viptask_thresh.attr.attr, &frame_stats.attr, NULL,
};
static const struct attribute_group game_group = { .attrs = game_attrs };

static int game_policy(struct notifier_block *nb, unsigned long event, void *data)
{
	struct cpufreq_policy *p = data;
	int cpu, ret;

	guard(mutex)(&game_lock);
	for_each_cpu(cpu, p->related_cpus) {
		if (event == CPUFREQ_CREATE_POLICY) {
			ret = freq_qos_add_request(&p->constraints, &floors[cpu], FREQ_QOS_MIN, 0);
			if (ret < 0)
				pr_warn("MIGT: CPU%d QoS unavailable: %d\n", cpu, ret);
			ret = freq_qos_add_request(&p->constraints, &caps[cpu], FREQ_QOS_MAX,
						   frame_cap(cpu, capped));
			if (ret < 0)
				pr_warn("MIGT: CPU%d ceiling unavailable: %d\n", cpu, ret);
		} else if (event == CPUFREQ_REMOVE_POLICY) {
			if (freq_qos_request_active(&floors[cpu]))
				freq_qos_remove_request(&floors[cpu]);
			if (freq_qos_request_active(&caps[cpu]))
				freq_qos_remove_request(&caps[cpu]);
		}
	}
	return NOTIFY_OK;
}

static struct notifier_block game_nb = { .notifier_call = game_policy };

static int __init game_votes_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	return cpufreq_register_notifier(&game_nb, CPUFREQ_POLICY_NOTIFIER);
}
core_initcall_sync(game_votes_init);

static int __init game_init(void)
{
	struct module_kobject *mk;
	struct kobject *dir;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	mk = lookup_or_create_module_kobject("migt");
	if (!mk)
		return -ENOMEM;
	dir = kobject_create_and_add("parameters", &mk->kobj);
	kobject_put(&mk->kobj);
	if (!dir)
		return -ENOMEM;
	ret = sysfs_create_group(dir, &game_group);
	if (!ret)
		ret = sysfs_create_files(dir, vermeer_migt_aliases);
	if (!ret)
		ret = misc_register(&game_dev);
	if (ret)
		kobject_put(dir);
	return ret;
}
late_initcall(game_init);
