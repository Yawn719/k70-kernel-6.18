// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi Millet Binder notifications for Vermeer.
 *
 * HyperOS freezes cached application cgroups through Millet. The stock
 * Binder extension reports a transaction targeting a frozen application so
 * userspace can thaw it. This driver only emits that notification.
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

#include "../../../android/binder_internal.h"
#include "millet_wire.h"

#define VERMEER_MILLET_MIN_APP_UID 10000
#define VERMEER_MILLET_MAX_APP_UID 20000

static struct sock *millet_nl;
static atomic_t millet_binder_port;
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
	    le32_to_cpu(msg->msg) != VERMEER_MILLET_MSG_REGISTER ||
	    le64_to_cpu(msg->source) != VERMEER_MILLET_MAGIC_SOURCE ||
	    le64_to_cpu(msg->dest) != VERMEER_MILLET_MAGIC_DEST)
		return;

	/* The library learns the route from loopback before accepting events. */
	reply.module = msg->module;
	reply.route = msg->module;
	reply.msg = cpu_to_le32(VERMEER_MILLET_MSG_REGISTER);
	if (millet_send_user(portid, &reply) && module == VERMEER_MILLET_MODULE_BINDER)
		atomic_set(&millet_binder_port, portid);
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

	dir = proc_mkdir("millet", NULL);
	if (dir) {
		proc_create_single("version", 0444, dir, millet_version_show);
		proc_create_single("millet_stat", 0444, dir, millet_stat_show);
	}
	pr_info("K70MILLET: Binder freeze notifications enabled\n");
	return 0;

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
