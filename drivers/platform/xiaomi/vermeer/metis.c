// SPDX-License-Identifier: GPL-2.0-only
/* OS4 TurboSched requests. Placement is a hint, never a new affinity mask. */
#include <linux/cpufreq.h>
#include <linux/compat.h>
#include <linux/interconnect.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_qos.h>
#include <linux/sched/signal.h>
#include <linux/sched/topology.h>
#include <linux/uaccess.h>
#include <trace/hooks/sched.h>
#include "migt.h"

#define MAX_HINTS 64
#define MAX_BOOST_MS 5000

enum hint_type {
	UID_LIT, UID_MID, UID_BIG, TASK_LIT, TASK_MID, TASK_BIG,
	ENQUEUE, PRIORITY, LITTLE, PERSIST, VIP, BLOCKED, WINDOW, BOOST, CLUSTER,
	TOKEN, RESET_UID,
};

struct hint {
	unsigned int id;
	enum hint_type type;
	u64 start;
	unsigned long until;
};

struct hints {
	struct rcu_head rcu;
	int count;
	struct hint items[MAX_HINTS];
};

static DEFINE_MUTEX(metis_lock);
static struct hints __rcu *active_hints;
static unsigned int enabled, link_vip, allow_break, boost_ms = 40;
static unsigned int bw_enable, lat_enable;
static unsigned int vermeer_mi_freq_enable = 1;

static bool admin(void)
{
	unsigned int uid = __kuid_val(current_euid());

	return uid == 0 || uid == 1000;
}

static bool live(const struct hint *h)
{
	return !h->until || time_before(jiffies, h->until);
}

static bool matches(const struct hint *h, struct task_struct *p)
{
	if (h->type <= UID_BIG)
		return h->id == __kuid_val(task_uid(p));
	return h->id == task_pid_nr(p) && h->start == p->start_boottime;
}

/* Called under p->pi_lock. Never take a sleeping lock or touch task affinity. */
static void select_cluster(void *unused, struct task_struct *p, int prev, int sd,
			   int flags, int *target)
{
	const struct hints *set;
	int i, cpu, cluster = -1, rank = -1;

	if (*target >= 0 || !(sd & SD_BALANCE_WAKE) || (p->flags & PF_KTHREAD))
		return;
	guard(rcu)();
	set = rcu_dereference(active_hints);
	if (!set)
		return;
	for (i = 0; i < set->count; i++) {
		const struct hint *h = &set->items[i];
		int choice, priority;

		if (!live(h))
			continue;
		if (!matches(h, p)) {
			if (cluster < 0 && READ_ONCE(link_vip) && same_thread_group(current, p) &&
			    h->type >= VIP && matches(h, current))
				cluster = 1;
			continue;
		}
		if (h->type <= UID_BIG) {
			priority = 0;
			choice = h->type;
		} else if (h->type <= TASK_BIG) {
			priority = 3;
			choice = h->type - TASK_LIT;
		} else if (h->type == LITTLE) {
			priority = 2;
			choice = 0;
		} else {
			priority = 1;
			choice = h->type == PRIORITY || h->type == CLUSTER ||
				 h->type == BLOCKED || h->type == TOKEN ? 2 : 1;
		}
		if (priority > rank) {
			cluster = choice;
			rank = priority;
		}
	}
	if (cluster < 0)
		return;
	for_each_cpu_and(cpu, p->cpus_ptr, cpu_active_mask) {
		if ((cpu < 3 ? 0 : cpu < 7 ? 1 : 2) != cluster || !available_idle_cpu(cpu))
			continue;
		if (*target < 0 || cpu == prev)
			*target = cpu;
	}
}

static bool stale(const struct hint *h)
{
	struct task_struct *p;

	if (!live(h))
		return true;
	if (h->type <= UID_BIG)
		return false;
	guard(rcu)();
	p = find_task_by_vpid(h->id);
	return !p || !matches(h, p);
}

static int change_hint(struct hints *set, enum hint_type type, unsigned int id,
		       unsigned int ms, bool remove, bool own)
{
	struct hint value = { .type = type, .id = id };
	struct task_struct *p;
	int i;

	if (type == RESET_UID) {
		for (i = set->count - 1; i >= 0; i--)
			if (set->items[i].type <= UID_BIG)
				set->items[i] = set->items[--set->count];
		return 0;
	}
	if (!id || id > INT_MAX)
		return -EINVAL;
	if (type > UID_BIG && (!remove || own)) {
		guard(rcu)();
		p = find_task_by_vpid(id);
		if (!p)
			return -ESRCH;
		if ((p->flags & PF_KTHREAD) || (own && !same_thread_group(p, current)))
			return -EPERM;
		value.start = p->start_boottime;
	}
	if (ms)
		value.until = (jiffies + msecs_to_jiffies(ms)) ?: 1;
	for (i = 0; i < set->count; i++) {
		struct hint *h = &set->items[i];

		if (h->id != id || (h->type != type &&
		    (remove || type > TASK_BIG || h->type > TASK_BIG ||
		     (h->type <= UID_BIG) != (type <= UID_BIG))))
			continue;
		*h = remove ? set->items[--set->count] : value;
		return 0;
	}
	if (remove)
		return 0;
	if (set->count == MAX_HINTS)
		return -ENOSPC;
	set->items[set->count++] = value;
	return 0;
}

/* Publish a complete batch only after every PID and duration was checked. */
static struct hints *clone_hints(void)
{
	struct hints *old = rcu_dereference_protected(active_hints,
						     lockdep_is_held(&metis_lock));
	struct hints *set = kzalloc(sizeof(*set), GFP_KERNEL);
	int i;

	if (set && old)
		for (i = 0; i < old->count; i++)
			if (!stale(&old->items[i]))
				set->items[set->count++] = old->items[i];
	return set;
}

static int boost(unsigned int ms);

static int publish(struct hints *set, unsigned int ms)
{
	static bool registered;
	struct hints *old;
	int ret;

	if (!registered && set->count) {
		ret = register_trace_android_rvh_select_task_rq_fair(select_cluster, NULL);
		if (ret) {
			kfree(set);
			return ret;
		}
		registered = true;
	}
	/* A failed bandwidth request must not install a persistent hint. */
	if (ms) {
		ret = boost(ms);
		if (ret) {
			kfree(set);
			return ret;
		}
	}
	if (!set->count) {
		kfree(set);
		set = NULL;
	}
	old = rcu_replace_pointer(active_hints, set, lockdep_is_held(&metis_lock));
	if (old)
		kfree_rcu(old, rcu);
	return 0;
}

static struct miscdevice metis_dev;
static struct freq_qos_request floors[NR_CPUS];
static struct icc_path *ddr;
static struct pm_qos_request latency;
static unsigned long vote_end;
static bool voting, release_pending;
static void expire_vote(struct work_struct *work);
static DECLARE_DELAYED_WORK(vote_work, expire_vote);

static int bandwidth_path(void)
{
	struct device_node *np __free(device_node) = NULL;
	struct icc_path *path;

	if (ddr)
		return 0;
	np = of_find_compatible_node(NULL, NULL, "qcom,sm8550-llcc-bwmon");
	if (!np || !metis_dev.this_device)
		return -ENODEV;
	path = of_icc_get_from_node(metis_dev.this_device, np, NULL);
	if (IS_ERR_OR_NULL(path))
		return path ? PTR_ERR(path) : -ENODEV;
	ddr = path;
	return 0;
}

static int update_vote(bool on)
{
	/* Stock Metis min_cluster_freqs, in kHz. Other QoS caps remain effective. */
	static const unsigned int khz[] = { 1324800, 1785600, 1708800 };
	int cpu, ret = 0;

	if (ddr)
		ret = icc_set_bw(ddr, 0, on && bw_enable ? 2929000 : 0);
	if (ret && on)
		return ret;
	/* ICC restores the previous vote on error. Retry a failed release
	 * independently of CPU floors and latency, which must expire now.
	 */
	release_pending = ret != 0;
	if (release_pending) {
		pr_warn_ratelimited("Metis: DDR vote release failed (%d)\n", ret);
		mod_delayed_work(system_wq, &vote_work, msecs_to_jiffies(1000));
	}
	if (on && lat_enable) {
		if (!cpu_latency_qos_request_active(&latency))
			cpu_latency_qos_add_request(&latency, 100);
	} else if (cpu_latency_qos_request_active(&latency)) {
		cpu_latency_qos_remove_request(&latency);
	}
	for_each_possible_cpu(cpu)
		if (freq_qos_request_active(&floors[cpu]))
			freq_qos_update_request(&floors[cpu],
				on && READ_ONCE(vermeer_mi_freq_enable) ?
				khz[cpu < 3 ? 0 : cpu < 7 ? 1 : 2] : 0);
	WRITE_ONCE(voting, on);
	return ret;
}

static void expire_vote(struct work_struct *work)
{
	guard(mutex)(&metis_lock);
	if (release_pending || (voting && time_after_eq(jiffies, vote_end)))
		update_vote(false);
}

static int boost(unsigned int ms)
{
	unsigned long end = jiffies + msecs_to_jiffies(ms);
	int ret;

	if (voting && time_before_eq(end, vote_end))
		return 0;
	ret = update_vote(true);
	if (ret)
		return ret;
	WRITE_ONCE(vote_end, end);
	mod_delayed_work(system_wq, &vote_work, msecs_to_jiffies(ms));
	return 0;
}

static int policy_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct cpufreq_policy *p = data;
	struct freq_qos_request *req = &floors[cpumask_first(p->related_cpus)];
	int ret;

	guard(mutex)(&metis_lock);
	if (event == CPUFREQ_CREATE_POLICY) {
		ret = freq_qos_add_request(&p->constraints, req, FREQ_QOS_MIN, 0);
		if (ret < 0)
			pr_warn("Metis: cannot register CPU QoS: %d\n", ret);
	} else if (event == CPUFREQ_REMOVE_POLICY && freq_qos_request_active(req)) {
		freq_qos_remove_request(req);
	}
	return NOTIFY_OK;
}

static struct notifier_block policy_nb = { .notifier_call = policy_event };

static int __init metis_policy_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	return cpufreq_register_notifier(&policy_nb, CPUFREQ_POLICY_NOTIFIER);
}
core_initcall_sync(metis_policy_init);

struct boost_request { s32 pid, ms; };

static long metis_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct boost_request req;
	enum hint_type type;
	struct hints *set;
	bool own = !admin();
	unsigned int uid = __kuid_val(current_euid());
	int ret;

	/* Camera and graphics services may only hint their own threads. */
	if (own && uid != 1003 && uid != 1047 && uid != 1006)
		return -EPERM;
	switch (cmd) {
	case _IO('U', 6): {
		guard(mutex)(&metis_lock);
		return enabled ? boost(boost_ms) : 0;
	}
	case _IOW('U', 7, struct boost_request):
	case _IOW('U', 12, struct boost_request):
	case _IOW('U', 13, struct boost_request):
		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		type = _IOC_NR(cmd) == 7 ? BOOST : CLUSTER;
		if (_IOC_NR(cmd) == 13)
			req.ms = 0;
		break;
	case _IO('U', 15):
	case _IO('U', 17):
		type = TOKEN;
		req.pid = task_pid_nr(current);
		req.ms = _IOC_NR(cmd) == 15 ? READ_ONCE(boost_ms) : 0;
		break;
	default:
		return -ENOTTY;
	}
	if (req.pid <= 0 || req.ms < 0)
		return -EINVAL;
	guard(mutex)(&metis_lock);
	if (!enabled)
		return 0;
	set = clone_hints();
	if (!set)
		return -ENOMEM;
	/* TurboSched uses INT_MAX for a start paired with an explicit end. */
	ret = change_hint(set, type, req.pid, req.ms == INT_MAX ? 0 :
			  min_t(unsigned int, req.ms, MAX_BOOST_MS), !req.ms, own);
	if (ret) {
		kfree(set);
		return ret;
	}
	return publish(set, min_t(unsigned int, req.ms, boost_ms));
}

static const struct file_operations metis_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = metis_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static struct miscdevice metis_dev = {
	.minor = MISC_DYNAMIC_MINOR, .name = "metis", .fops = &metis_fops,
};

struct hint_attr {
	struct kobj_attribute attr;
	enum hint_type type;
	bool remove;
};

static ssize_t hint_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct hint_attr *a = container_of(attr, struct hint_attr, attr);
	const struct hints *set;
	int i, n = 0;

	if (!admin())
		return -EPERM;
	guard(rcu)();
	set = rcu_dereference(active_hints);
	if (set)
		for (i = 0; i < set->count; i++)
			if (set->items[i].type == a->type && !stale(&set->items[i]))
				n += sysfs_emit_at(buf, n, "%u ", set->items[i].id);
	return n + sysfs_emit_at(buf, n, "\n");
}

static int parse_hint_list(struct hints *set, enum hint_type type, bool remove, char *buf)
{
	char *item;
	unsigned int id, ms;
	int i, ret;

	if (type == RESET_UID) {
		if (kstrtouint(buf, 10, &id))
			return -EINVAL;
		return change_hint(set, type, 0, 0, true, false);
	}
	if (type == BLOCKED || type == WINDOW || (type == VIP && !strcmp(buf, "0"))) {
		for (i = set->count - 1; i >= 0; i--)
			if (set->items[i].type == type)
				set->items[i] = set->items[--set->count];
		if (!strcmp(buf, "0"))
			return 0;
	}
	while ((item = strsep(&buf, ":"))) {
		char *time = strchr(item, '-');

		ms = 0;
		if (time) {
			*time++ = 0;
			if (type != VIP || kstrtouint(time, 10, &ms) || ms > MAX_BOOST_MS)
				return -EINVAL;
		}
		if (kstrtouint(item, 10, &id))
			return -EINVAL;
		ret = change_hint(set, type, id, ms, remove || (time && !ms), false);
		if (ret)
			return ret;
	}
	return 0;
}

static ssize_t hint_store(struct kobject *kobj, struct kobj_attribute *attr,
			  const char *buf, size_t count)
{
	struct hint_attr *a = container_of(attr, struct hint_attr, attr);
	char *copy __free(kfree) = NULL;
	struct hints *set;
	int ret;

	if (!admin())
		return -EPERM;
	if (!count || count > 1024 || memchr(buf, 0, count))
		return -EINVAL;
	copy = kstrndup(buf, count, GFP_KERNEL);
	if (!copy)
		return -ENOMEM;
	guard(mutex)(&metis_lock);
	set = clone_hints();
	if (!set)
		return -ENOMEM;
	ret = parse_hint_list(set, a->type, a->remove, strim(copy));
	if (ret) {
		kfree(set);
		return ret;
	}
	ret = publish(set, 0);
	return ret ? ret : count;
}

#define HINT(name, kind, del) \
	static struct hint_attr name = { __ATTR(name, 0644, hint_show, hint_store), kind, del }
#define PAIR(name, kind) HINT(add_##name, kind, false); HINT(del_##name, kind, true)
PAIR(lclus_affinity_uidlist, UID_LIT);
PAIR(mclus_affinity_uidlist, UID_MID);
PAIR(bclus_affinity_uidlist, UID_BIG);
PAIR(rebind_task_lit, TASK_LIT);
PAIR(rebind_task_mid, TASK_MID);
PAIR(rebind_task_big, TASK_BIG);
PAIR(mi_viptask_enqueue_boost, ENQUEUE);
PAIR(mi_viptask_sched_priority, PRIORITY);
PAIR(mi_viptask_sched_lit_core, LITTLE);
HINT(reset_clus_affinity_uidlist, RESET_UID, true);
HINT(common_persist_vip_task, PERSIST, false);
HINT(clear_persist_vip_task, PERSIST, true);
HINT(mi_lock_blocked_pid, BLOCKED, false);
HINT(minor_window_app, WINDOW, false);
HINT(mi_viptask, VIP, false);

struct knob {
	struct kobj_attribute attr;
	unsigned int *value;
};

static ssize_t knob_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct knob *k = container_of(attr, struct knob, attr);

	return sysfs_emit(buf, "%u\n", READ_ONCE(*k->value));
}

static ssize_t knob_store(struct kobject *kobj, struct kobj_attribute *attr,
			  const char *buf, size_t count)
{
	struct knob *k = container_of(attr, struct knob, attr);
	unsigned int val, old;
	int ret;

	if (!admin())
		return -EPERM;
	if (memchr(buf, 0, count) || kstrtouint(buf, 10, &val))
		return -EINVAL;
	if (k->value == &boost_ms ? !val || val > MAX_BOOST_MS : val > 1)
		return -ERANGE;
	guard(mutex)(&metis_lock);
	if (k->value == &bw_enable && val) {
		ret = bandwidth_path();
		if (ret)
			return ret;
	}
	old = *k->value;
	WRITE_ONCE(*k->value, val);
	if (k->value == &enabled && !val) {
		struct hints *set = clone_hints();
		int i;

		if (!set) {
			WRITE_ONCE(enabled, old);
			return -ENOMEM;
		}
		for (i = set->count - 1; i >= 0; i--)
			if (set->items[i].type >= BOOST)
				set->items[i] = set->items[--set->count];
		publish(set, 0);
	}
	if (voting) {
		ret = update_vote(enabled);
		if (ret) {
			if (enabled)
				WRITE_ONCE(*k->value, old);
			return ret;
		}
	}
	return count;
}

#define KNOB(name, var) static struct knob name = { __ATTR(name, 0644, knob_show, knob_store), &var }
KNOB(mi_boost_duration, boost_ms);
KNOB(mi_fboost_enable, enabled);
KNOB(mi_freq_enable, vermeer_mi_freq_enable);
KNOB(vip_link_enable, link_vip);
KNOB(is_break_enable, allow_break);
KNOB(dflt_bw_enable, bw_enable);
KNOB(dflt_lat_enable, lat_enable);

bool vermeer_metis_break(void)
{
	return READ_ONCE(allow_break) && READ_ONCE(voting) &&
	       time_before(jiffies, READ_ONCE(vote_end));
}

#define ATTR_PTR(n) (&n.attr.attr)
#define PAIR_PTR(n) ATTR_PTR(add_##n), ATTR_PTR(del_##n)
static struct attribute *metis_attrs[] = {
	PAIR_PTR(lclus_affinity_uidlist), PAIR_PTR(mclus_affinity_uidlist),
	PAIR_PTR(bclus_affinity_uidlist), ATTR_PTR(reset_clus_affinity_uidlist),
	PAIR_PTR(rebind_task_lit), PAIR_PTR(rebind_task_mid), PAIR_PTR(rebind_task_big),
	PAIR_PTR(mi_viptask_enqueue_boost), PAIR_PTR(mi_viptask_sched_priority),
	PAIR_PTR(mi_viptask_sched_lit_core), ATTR_PTR(common_persist_vip_task),
	ATTR_PTR(clear_persist_vip_task), ATTR_PTR(mi_lock_blocked_pid),
	ATTR_PTR(minor_window_app), ATTR_PTR(mi_viptask), ATTR_PTR(mi_boost_duration),
	ATTR_PTR(mi_fboost_enable), ATTR_PTR(mi_freq_enable), ATTR_PTR(vip_link_enable),
	ATTR_PTR(is_break_enable), NULL,
};
static struct attribute *mist_attrs[] = {
	ATTR_PTR(dflt_bw_enable), ATTR_PTR(dflt_lat_enable), NULL,
};
const struct attribute *vermeer_migt_aliases[] = {
	ATTR_PTR(mi_freq_enable), ATTR_PTR(mi_viptask), NULL,
};

static int __init install_group(const char *name, struct attribute **attrs)
{
	struct module_kobject *mk = lookup_or_create_module_kobject(name);
	const struct attribute_group group = { .attrs = attrs };
	struct kobject *dir;
	int ret;

	if (!mk)
		return -ENOMEM;
	dir = kobject_create_and_add("parameters", &mk->kobj);
	kobject_put(&mk->kobj);
	if (!dir)
		return -ENOMEM;
	ret = sysfs_create_group(dir, &group);
	if (ret)
		kobject_put(dir);
	return ret;
}

static int __init metis_init(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	ret = misc_register(&metis_dev);
	if (ret)
		return ret;
	ret = install_group("metis", metis_attrs);
	if (ret) {
		misc_deregister(&metis_dev);
		return ret;
	}
	return install_group("mist", mist_attrs);
}
late_initcall(metis_init);
