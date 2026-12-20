// SPDX-License-Identifier: GPL-2.0-only
/* Observe requested frequency limits. Never change or release another owner's vote. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_qos.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/workqueue.h>
#include <trace/hooks/power.h>

struct vote {
	unsigned long key; /* Identity only. Never dereference a saved request. */
	unsigned long since;
	int type;
	int value;
	pid_t pid;
	bool expired;
};

static struct vote votes[128];
static DEFINE_SPINLOCK(vote_lock);
static unsigned int fqos_enable, fqos_debug, dropped;
static unsigned int fqos_wdg_timeout = 10000;
module_param(fqos_debug, uint, 0600);
module_param(fqos_wdg_timeout, uint, 0600);
MODULE_PARM_DESC(fqos_wdg_timeout, "Timeout in jiffies, minimum one tick");

static void track_vote(unsigned long key, int type, int value, unsigned long now, pid_t pid)
{
	struct vote *slot = NULL;
	bool clear = !type || value == PM_QOS_DEFAULT_VALUE ||
		     (type == FREQ_QOS_MIN && value == FREQ_QOS_MIN_DEFAULT_VALUE) ||
		     (type == FREQ_QOS_MAX && value == FREQ_QOS_MAX_DEFAULT_VALUE);

	for (int i = 0; i < ARRAY_SIZE(votes); i++) {
		if (votes[i].key == key) {
			slot = &votes[i];
			break;
		}
		if (!slot && !votes[i].key)
			slot = &votes[i];
	}
	if (clear) {
		if (slot)
			*slot = (struct vote){};
	} else if (slot) {
		*slot = (struct vote){ .key = key, .since = now, .pid = pid,
				       .type = type, .value = value };
	} else {
		dropped++;
	}
}

static void update_vote(void *unused, struct freq_qos_request *req, int value)
{
	if (!READ_ONCE(fqos_enable))
		return;
	guard(spinlock_irqsave)(&vote_lock);
	if (fqos_enable)
		track_vote((unsigned long)req, req->type, value, jiffies, current->pid);
}

static void add_vote(void *unused, struct freq_constraints *qos, struct freq_qos_request *req,
		     enum freq_qos_req_type type, int value, int ret)
{
	if (ret >= 0)
		update_vote(NULL, req, value);
}

static void remove_vote(void *unused, struct freq_qos_request *req)
{
	update_vote(NULL, req, PM_QOS_DEFAULT_VALUE);
}

static void scan_votes(struct work_struct *work);
static DECLARE_DEFERRABLE_WORK(scan_work, scan_votes);

static void scan_votes(struct work_struct *work)
{
	unsigned int expired = 0, timeout = max(1U, READ_ONCE(fqos_wdg_timeout));

	scoped_guard(spinlock_irqsave, &vote_lock) {
		if (!fqos_enable)
			return;
		for (int i = 0; i < ARRAY_SIZE(votes); i++) {
			struct vote *v = &votes[i];

			if (v->key && !v->expired && time_after_eq(jiffies, v->since + timeout)) {
				v->expired = true;
				expired++;
			}
		}
		schedule_delayed_work(&scan_work, HZ);
	}
	if (expired && READ_ONCE(fqos_debug))
		pr_info_ratelimited("mi_freqwdg: %u requests exceeded timeout\n", expired);
}

static bool ready;

static int set_enabled(const char *val, const struct kernel_param *kp)
{
	unsigned int enable;

	if (kstrtouint(val, 0, &enable) || enable > 1)
		return -EINVAL;
	if (!READ_ONCE(ready))
		return -ENODEV;
	scoped_guard(spinlock_irqsave, &vote_lock) {
		if (enable == fqos_enable)
			return 0;
		WRITE_ONCE(fqos_enable, enable);
		memset(votes, 0, sizeof(votes));
		dropped = 0;
	}
	if (enable)
		schedule_delayed_work(&scan_work, HZ);
	else
		cancel_delayed_work_sync(&scan_work);
	return 0;
}

static const struct kernel_param_ops enable_ops = {
	.set = set_enabled,
	.get = param_get_uint,
};
module_param_cb(fqos_enable, &enable_ops, &fqos_enable, 0600);

static int show_votes(struct seq_file *m, void *unused)
{
	struct vote *snapshot;
	unsigned int lost;
	unsigned long now;

	snapshot = kmalloc(sizeof(votes), GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;
	scoped_guard(spinlock_irqsave, &vote_lock) {
		memcpy(snapshot, votes, sizeof(votes));
		lost = dropped;
		now = jiffies;
	}
	seq_printf(m, "dropped=%u\ntype value pid age_ms expired\n", lost);
	for (int i = 0; i < ARRAY_SIZE(votes); i++) {
		struct vote *v = &snapshot[i];

		if (v->key)
			seq_printf(m, "%s %d %d %u %u\n", v->type == FREQ_QOS_MIN ? "min" : "max",
				   v->value, v->pid, jiffies_to_msecs(now - v->since), v->expired);
	}
	kfree(snapshot);
	return 0;
}

static int __init mi_freqwdg_init(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	ret = register_trace_android_vh_freq_qos_remove_request(remove_vote, NULL);
	if (ret)
		return ret;
	ret = register_trace_android_vh_freq_qos_update_request(update_vote, NULL);
	if (ret)
		goto remove;
	ret = register_trace_android_vh_freq_qos_add_request(add_vote, NULL);
	if (ret)
		goto update;
	if (proc_create_single("show_mi_freq_qos", 0400, NULL, show_votes)) {
		WRITE_ONCE(ready, true);
		return 0;
	}
	ret = -ENOMEM;
	unregister_trace_android_vh_freq_qos_add_request(add_vote, NULL);
update:
	unregister_trace_android_vh_freq_qos_update_request(update_vote, NULL);
remove:
	unregister_trace_android_vh_freq_qos_remove_request(remove_vote, NULL);
	return ret;
}
late_initcall(mi_freqwdg_init);
