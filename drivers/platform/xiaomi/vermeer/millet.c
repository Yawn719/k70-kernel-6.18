// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi Millet Binder, signal and one-shot TCP notifications for Vermeer.
 *
 * HyperOS decides when to thaw cached application cgroups. The registered
 * monitor receives Binder and signal events for frozen apps, plus one TCP
 * notification for each explicitly watched UID.
 */

#include <linux/cgroup.h>
#include <linux/cred.h>
#include <linux/freezer.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/netlink.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/seq_file.h>
#include <linux/skbuff.h>
#include <linux/timekeeping.h>
#include <net/net_namespace.h>
#include <net/netlink.h>
#include <net/sock.h>
#include <trace/hooks/binder.h>
#include <trace/events/signal.h>

#include "millet_packet.h"

#include "../../../android/binder_internal.h"
#include "millet_wire.h"

#define VERMEER_MILLET_MIN_APP_UID 10000
#define VERMEER_MILLET_MAX_APP_UID 20000

static struct sock *millet_nl;
static atomic_t millet_binder_port;
static atomic_t signal_port;
static u32 packet_port;
static DEFINE_SPINLOCK(packet_lock);
static u32 packet_uids[128];
static unsigned int packet_count;
static atomic64_t signal_sent;
static atomic64_t packet_sent;
static atomic64_t millet_report_count;
static atomic64_t millet_send_count;
static atomic64_t millet_drop_count;

static bool millet_valid_module(u32 module)
{
	return module == VERMEER_MILLET_MODULE_SIG ||
	       module == VERMEER_MILLET_MODULE_BINDER ||
	       module == VERMEER_MILLET_MODULE_BINDER_STAT ||
	       module == VERMEER_MILLET_MODULE_PKG ||
	       module == VERMEER_MILLET_MODULE_HS;
}

static bool millet_task_is_frozen(struct task_struct *task)
{
	/* Neither a job-control stop nor system suspend implies an app freeze. */
	guard(rcu)();
	return test_bit(CGRP_FREEZE, &task_dfl_cgroup(task)->flags) ||
	       cgroup_freezing(task);
}

static bool millet_send_user(u32 portid, struct vermeer_millet_report *report)
{
	struct timespec64 now;
	struct sk_buff *skb;
	struct nlmsghdr *nlh;

	ktime_get_ts64(&now);
	report->source = cpu_to_le64(VERMEER_MILLET_MAGIC_SOURCE);
	report->dest = cpu_to_le64(VERMEER_MILLET_MAGIC_DEST);
	report->mono_sec = cpu_to_le64(now.tv_sec);
	report->mono_nsec = cpu_to_le64(now.tv_nsec);

	skb = nlmsg_new(sizeof(*report), GFP_ATOMIC);
	if (!skb)
		return false;
	nlh = nlmsg_put(skb, 0, 0, 0, sizeof(*report), 0);
	if (!nlh) {
		kfree_skb(skb);
		return false;
	}
	memcpy(nlmsg_data(nlh), report, sizeof(*report));
	return netlink_unicast(millet_nl, skb, portid, MSG_DONTWAIT) >= 0;
}

/* OS4 millet_pkg consumes a watch on the first incoming TCP packet. */
static void packet_command(u32 port, u32 op, u32 uid)
{
	unsigned int i;

	guard(spinlock_bh)(&packet_lock);
	if (port != packet_port)
		return;
	if (op == 3) {
		WRITE_ONCE(packet_count, 0);
		return;
	}
	if (uid < VERMEER_MILLET_MIN_APP_UID || uid == U32_MAX)
		return;
	for (i = 0; i < packet_count; i++)
		if (packet_uids[i] == uid)
			break;
	if (op == 1 && i == packet_count && i < ARRAY_SIZE(packet_uids)) {
		packet_uids[i] = uid;
		WRITE_ONCE(packet_count, i + 1);
	} else if (op == 2 && i < packet_count) {
		packet_uids[i] = packet_uids[packet_count - 1];
		WRITE_ONCE(packet_count, packet_count - 1);
	}
}

bool millet_watching_tcp(void)
{
	return READ_ONCE(packet_count) != 0;
}

void millet_tcp_input(u32 uid)
{
	struct vermeer_millet_report report = {
		.module = cpu_to_le32(VERMEER_MILLET_MODULE_PKG),
		.route = cpu_to_le32(VERMEER_MILLET_MODULE_PKG),
		.msg = cpu_to_le32(VERMEER_MILLET_MSG_REPORT),
		.target_uid = cpu_to_le32(uid),
		.packet_uid = cpu_to_le32(uid),
	};
	unsigned int i;
	u32 port;

	scoped_guard(spinlock_bh, &packet_lock) {
		for (i = 0; i < packet_count; i++)
			if (packet_uids[i] == uid)
				break;
		if (i == packet_count)
			return;
		packet_uids[i] = packet_uids[packet_count - 1];
		WRITE_ONCE(packet_count, packet_count - 1);
		port = packet_port;
	}
	if (millet_send_user(port, &report))
		atomic64_inc(&packet_sent);
}

static void millet_signal(void *unused, int sig, struct kernel_siginfo *info,
			  struct task_struct *task, int group, int result)
{
	struct vermeer_millet_report report = {};
	u32 port = atomic_read(&signal_port);
	u32 uid;

	if (!port || result != TRACE_SIGNAL_DELIVERED ||
	    (sig != SIGQUIT && sig != SIGABRT && sig != SIGKILL && sig != SIGTERM) ||
	    !millet_task_is_frozen(task))
		return;
	uid = __kuid_val(task_uid(task));
	if (uid % 100000 < VERMEER_MILLET_MIN_APP_UID)
		return;
	report.module = cpu_to_le32(VERMEER_MILLET_MODULE_SIG);
	report.route = report.module;
	report.msg = cpu_to_le32(VERMEER_MILLET_MSG_REPORT);
	report.target_uid = cpu_to_le32(uid);
	/* The signal union puts the target TGID at byte 120. */
	report.caller_uid = cpu_to_le32(task_tgid_nr(task));
	if (millet_send_user(port, &report))
		atomic64_inc(&signal_sent);
}

/* binder_preset supplies the two static objects used by binder_open(). */
static struct hlist_head *binder_list;
static struct mutex *binder_list_lock;
static atomic64_t binder_queries;

static void millet_binder_preset(void *unused, struct hlist_head *head,
				 struct mutex *lock, struct binder_proc *proc)
{
	WRITE_ONCE(binder_list, head);
	smp_store_release(&binder_list_lock, lock);
}

/* Called with binder_procs_lock held. Follow Binder's inner -> transaction
 * lock ordering. A caller waiting for its own reply isn't a busy receiver.
 */
static bool binder_receiver_busy(struct binder_proc *proc)
{
	struct rb_node *node;

	guard(spinlock)(&proc->inner_lock);
	if (!list_empty(&proc->todo))
		return true;
	for (node = rb_first(&proc->threads); node; node = rb_next(node)) {
		struct binder_thread *thread = rb_entry(node, struct binder_thread, rb_node);
		struct binder_transaction *t = thread->transaction_stack;

		if (!list_empty(&thread->todo))
			return true;
		if (t) {
			guard(spinlock)(&t->lock);
			if (t->to_thread == thread)
				return true;
		}
	}
	return false;
}

static void binder_query(u32 uid)
{
	struct mutex *lock = smp_load_acquire(&binder_list_lock);
	struct vermeer_millet_report reply = {
		.module = cpu_to_le32(VERMEER_MILLET_MODULE_BINDER_STAT),
		.route = cpu_to_le32(VERMEER_MILLET_MODULE_BINDER),
		.msg = cpu_to_le32(VERMEER_MILLET_MSG_REPORT),
		.target_uid = cpu_to_le32(uid),
		.stat_pid = cpu_to_le32(task_pid_nr(current)),
	};
	struct binder_proc *proc;
	u32 port = atomic_read(&millet_binder_port);

	if (!port || !lock || uid == U32_MAX)
		return;
	scoped_guard(mutex, lock) {
		hlist_for_each_entry(proc, READ_ONCE(binder_list), proc_node) {
			if (__kuid_val(task_uid(proc->tsk)) == uid && binder_receiver_busy(proc)) {
				reply.stat_busy = cpu_to_le32(1);
				break;
			}
		}
	}
	/* The querying socket can differ from the registered monitor. */
	if (port == atomic_read(&millet_binder_port) && millet_send_user(port, &reply))
		atomic64_inc(&binder_queries);
}

static void millet_netlink_input(struct sk_buff *skb)
{
	struct vermeer_millet_report reply = {};
	const struct nlmsghdr *nlh = nlmsg_hdr(skb);
	const struct vermeer_millet_user_msg *msg;
	u32 portid = NETLINK_CB(skb).portid;
	u32 uid = __kuid_val(NETLINK_CREDS(skb)->uid);
	u32 module;

	if (!portid || (uid != 0 && uid != 1000) ||
	    !nlmsg_ok(nlh, skb->len) || nlmsg_len(nlh) != sizeof(*msg))
		return;

	msg = nlmsg_data(nlh);
	module = le32_to_cpu(msg->module);
	if (!millet_valid_module(module) ||
	    le64_to_cpu(msg->source) != VERMEER_MILLET_MAGIC_SOURCE ||
	    le64_to_cpu(msg->dest) != VERMEER_MILLET_MAGIC_DEST)
		return;

	if (le32_to_cpu(msg->msg) == VERMEER_MILLET_MSG_COMMAND &&
	    module == VERMEER_MILLET_MODULE_BINDER_STAT) {
		binder_query(le32_to_cpu(msg->arg0));
		return;
	}
	if (le32_to_cpu(msg->msg) == VERMEER_MILLET_MSG_COMMAND &&
	    module == VERMEER_MILLET_MODULE_PKG) {
		packet_command(portid, le32_to_cpu(msg->arg0), le32_to_cpu(msg->arg1));
		return;
	}
	if (le32_to_cpu(msg->msg) != VERMEER_MILLET_MSG_REGISTER)
		return;

	/* The library learns the route from loopback before accepting events. */
	reply.module = msg->module;
	reply.route = msg->module;
	reply.msg = cpu_to_le32(VERMEER_MILLET_MSG_REGISTER);
	if (!millet_send_user(portid, &reply))
		return;
	if (module == VERMEER_MILLET_MODULE_BINDER)
		atomic_set(&millet_binder_port, portid);
	else if (module == VERMEER_MILLET_MODULE_SIG)
		atomic_set(&signal_port, portid);
	else if (module == VERMEER_MILLET_MODULE_PKG) {
		guard(spinlock_bh)(&packet_lock);
		if (portid != packet_port)
			WRITE_ONCE(packet_count, 0);
		WRITE_ONCE(packet_port, portid);
	}
}

static int millet_netlink_notify(struct notifier_block *nb,
				 unsigned long event, void *data)
{
	struct netlink_notify *notify = data;

	if (event != NETLINK_URELEASE || !notify ||
	    notify->protocol != VERMEER_MILLET_NETLINK ||
	    notify->net != &init_net)
		return NOTIFY_DONE;

	atomic_cmpxchg(&millet_binder_port, notify->portid, 0);
	atomic_cmpxchg(&signal_port, notify->portid, 0);
	scoped_guard(spinlock_bh, &packet_lock) {
		if (packet_port == notify->portid) {
			WRITE_ONCE(packet_port, 0);
			WRITE_ONCE(packet_count, 0);
		}
	}
	return NOTIFY_OK;
}

static struct notifier_block millet_netlink_nb = {
	.notifier_call = millet_netlink_notify,
};

static void millet_report_binder(struct task_struct *target, u64 subtype,
				 bool oneway, u32 code)
{
	struct vermeer_millet_report report = {};
	u32 portid = atomic_read(&millet_binder_port);
	u32 uid, appid;

	if (!portid || !target || same_thread_group(target, current) ||
	    !millet_task_is_frozen(target))
		return;
	uid = __kuid_val(task_uid(target));
	appid = uid % 100000;
	if (appid < VERMEER_MILLET_MIN_APP_UID || appid >= VERMEER_MILLET_MAX_APP_UID)
		return;

	report.module = cpu_to_le32(VERMEER_MILLET_MODULE_BINDER);
	report.route = report.module;
	report.msg = cpu_to_le32(VERMEER_MILLET_MSG_REPORT);
	report.target_uid = cpu_to_le32(uid);
	report.subtype = cpu_to_le64(subtype);
	report.caller_uid = cpu_to_le32(__kuid_val(current_uid()));
	report.caller_tgid = cpu_to_le32(task_tgid_nr(current));
	report.caller_tid = cpu_to_le32(task_pid_nr(current));
	report.target_tgid = cpu_to_le32(task_tgid_nr(target));
	report.oneway = oneway;
	report.code = cpu_to_le32(code);

	/* Binder may hold the node and inner proc locks here. */
	atomic64_inc(&millet_report_count);
	if (millet_send_user(portid, &report))
		atomic64_inc(&millet_send_count);
	else
		atomic64_inc(&millet_drop_count);
}

static void millet_binder_transaction_finish(void *unused,
					     struct binder_proc *proc,
					     struct binder_transaction *t,
					     struct task_struct *binder_th_task,
					     bool pending_async, bool sync)
{
	if (!proc || !t)
		return;
	millet_report_binder(proc->tsk, 2, !sync, t->code);
}

static void millet_binder_reply(void *unused, struct binder_proc *target_proc,
					struct binder_proc *proc,
					struct binder_thread *thread,
					struct binder_transaction_data *tr)
{
	if (!target_proc || !tr)
		return;
	millet_report_binder(target_proc->tsk, 1, tr->flags & TF_ONE_WAY, tr->code);
}

static int millet_version_show(struct seq_file *m, void *v)
{
	seq_puts(m, "1\n");
	return 0;
}

static int millet_stat_show(struct seq_file *m, void *v)
{
	seq_printf(m, "binder_registered %d\nreports %lld\nsent %lld\ndropped %lld\n",
		   !!atomic_read(&millet_binder_port),
		   atomic64_read(&millet_report_count),
		   atomic64_read(&millet_send_count),
		   atomic64_read(&millet_drop_count));
	seq_printf(m, "binder_queries %lld\n", atomic64_read(&binder_queries));
	seq_printf(m, "signal_registered %d\nsignals %lld\npacket_registered %d\nwatches %u\npackets %lld\n",
		   !!atomic_read(&signal_port), atomic64_read(&signal_sent),
		   !!READ_ONCE(packet_port), READ_ONCE(packet_count), atomic64_read(&packet_sent));
	return 0;
}

static int __init millet_init(void)
{
	static struct netlink_kernel_cfg cfg = {
		.input = millet_netlink_input,
		.flags = NL_CFG_F_NONROOT_SEND,
	};
	struct proc_dir_entry *dir;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;

	millet_nl = netlink_kernel_create(&init_net, VERMEER_MILLET_NETLINK, &cfg);
	if (!millet_nl)
		return -ENOMEM;
	ret = netlink_register_notifier(&millet_netlink_nb);
	if (ret)
		goto err_nl;
	ret = register_trace_android_vh_binder_proc_transaction_finish(
		millet_binder_transaction_finish, NULL);
	if (ret)
		goto err_notifier;
	ret = register_trace_android_vh_binder_reply(millet_binder_reply, NULL);
	if (ret)
		goto err_transaction;

	ret = register_trace_signal_generate(millet_signal, NULL);
	if (ret)
		goto err_reply;
	ret = register_trace_android_vh_binder_preset(millet_binder_preset, NULL);
	if (ret) {
		unregister_trace_signal_generate(millet_signal, NULL);
		goto err_reply;
	}
	dir = proc_mkdir("millet", NULL);
	if (dir) {
		proc_create_single("version", 0444, dir, millet_version_show);
		proc_create_single("millet_stat", 0444, dir, millet_stat_show);
	}
	pr_info("K70MILLET: Binder, signal and TCP notifications enabled\n");
	return 0;

err_reply:
	unregister_trace_android_vh_binder_reply(millet_binder_reply, NULL);
err_transaction:
	unregister_trace_android_vh_binder_proc_transaction_finish(
		millet_binder_transaction_finish, NULL);
	tracepoint_synchronize_unregister();
err_notifier:
	netlink_unregister_notifier(&millet_netlink_nb);
err_nl:
	netlink_kernel_release(millet_nl);
	millet_nl = NULL;
	return ret;
}
late_initcall(millet_init);
