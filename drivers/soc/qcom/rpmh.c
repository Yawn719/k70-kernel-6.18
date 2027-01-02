// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2016-2018, The Linux Foundation. All rights reserved.
 */

#include <linux/atomic.h>
#include <linux/bug.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/lockdep.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/vermeer_diag.h>
#include <linux/wait.h>

#include <dt-bindings/soc/qcom,rpmh-rsc.h>
#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>

#include "rpmh-internal.h"

#define DEFINE_RPMH_MSG_ONSTACK(device, s, q, name)	\
	struct rpmh_request name = {			\
		.msg = {				\
			.state = s,			\
			.cmds = name.cmd,		\
			.num_cmds = 0,			\
			.wait_for_compl = true,		\
		},					\
		.cmd = { { 0 } },			\
		.completion = q,			\
		.dev = device,				\
		.needs_free = false,				\
	}

#define ctrlr_to_drv(ctrlr) container_of(ctrlr, struct rsc_drv, client)

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
#include "../../platform/xiaomi/vermeer/rpmh-debug.h"
#endif

/**
 * struct cache_req: the request object for caching
 *
 * @addr: the address of the resource
 * @sleep_val: the sleep vote
 * @wake_val: the wake vote
 * @list: linked list obj
 */
struct cache_req {
	u32 addr;
	u32 sleep_val;
	u32 wake_val;
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	struct vermeer_arc_source source;
#endif
	struct list_head list;
};

/**
 * struct batch_cache_req - An entry in our batch catch
 *
 * @list: linked list obj
 * @mc_floor: MC0 was synthesized by the Vermeer voter
 * @count: number of messages
 * @rpm_msgs: the messages
 */

struct batch_cache_req {
	struct list_head list;
	int count;
	bool mc_floor;
	struct rpmh_request rpm_msgs[];
};

static int is_req_valid(struct cache_req *req)
{
	return (req->sleep_val != UINT_MAX &&
		req->wake_val != UINT_MAX &&
		req->sleep_val != req->wake_val);
}

extern void k70_cmd_db_addr_to_name(u32 addr, char out[9]);

static u32 k70_xo_addr;
static u32 vermeer_mc_addr;
/* A clock handoff alone must not opt into the MC0 floor experiment. */
static bool mc_auto = !IS_ENABLED(CONFIG_XIAOMI_VERMEER_DEBUG);
module_param(mc_auto, bool, 0600);
MODULE_PARM_DESC(mc_auto, "Release the Vermeer MC0 floor during idle M3 s2idle");
static struct rpmh_ctrlr *k70_apps_ctrlr;
static atomic_t k70_rpmh_flush_ok = ATOMIC_INIT(0);
static atomic_t k70_rpmh_flush_err = ATOMIC_INIT(0);
static atomic_t k70_susp_flush_cnt = ATOMIC_INIT(0);
static int k70_susp_flush_seen;
static char k70_susp_rpmh_buf[448];
/* Protected by the apps controller cache_lock. Count completed flushes only. */
static unsigned int k70_mc_drops;
static unsigned int k70_mc_failures;

#ifdef CONFIG_QCOM_RPMH
/* Protected by the apps controller cache_lock, including last-CPU flushes. */
static bool mc_window;
static bool mc_programmed;
static bool mc_idle_m3;
static bool mc_fast_window;
static bool mc_fault;

#if defined(CONFIG_XIAOMI_VERMEER) && (defined(CONFIG_ATH12K) || defined(CONFIG_PCIE_QCOM_VERMEER_DRV))
/* WCN7850 enters idle M3 before noirq and leaves after the idle loop. */
void vermeer_mc_idle_m3(bool active)
{
	WRITE_ONCE(mc_idle_m3, active);
}
#ifdef CONFIG_PCIE_QCOM_VERMEER_DRV
EXPORT_SYMBOL_GPL(vermeer_mc_idle_m3);
#endif
#endif

#ifdef CONFIG_PCIE_QCOM_VERMEER_DRV
bool vermeer_mc_in_m3(void)
{
	return READ_ONCE(mc_idle_m3);
}
#endif

/* Called with the apps cache locked. Only a unique synthetic MC0 command
 * may be suppressed. A real vote can have exactly the same numeric value.
 */
static bool vermeer_mc_floor_only(struct rpmh_ctrlr *ctrlr)
{
	struct batch_cache_req *req;
	struct cache_req *p;
	bool found = false;
	int i;

	list_for_each_entry(p, &ctrlr->cache, list)
		if (p->addr == vermeer_mc_addr && p->sleep_val != UINT_MAX)
			return false;

	list_for_each_entry(req, &ctrlr->batch_cache, list) {
		for (i = 0; i < req->count; i++) {
			const struct tcs_request *msg = &req->rpm_msgs[i].msg;
			unsigned int j;

			if (msg->state != RPMH_SLEEP_STATE)
				continue;
			for (j = 0; j < msg->num_cmds; j++) {
				const struct tcs_cmd *cmd = &msg->cmds[j];

				if (cmd->addr != vermeer_mc_addr)
					continue;
				if (found || !req->mc_floor ||
				    cmd->data != BCM_TCS_CMD(true, true, 0, 1))
					return false;
				found = true;
			}
		}
	}
	return found;
}

static bool vermeer_mc_idle(struct rpmh_ctrlr *ctrlr, bool fast)
{
	return (fast ? vermeer_fast_handoff() : READ_ONCE(mc_idle_m3)) &&
	       READ_ONCE(mc_auto) && !mc_fault &&
	       vermeer_mc_floor_only(ctrlr);
}

void vermeer_mc_window(bool entering)
{
	struct rpmh_ctrlr *ctrlr = k70_apps_ctrlr;
	unsigned long flags;

	if (!ctrlr || !vermeer_mc_addr)
		return;

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	vermeer_tcs_window(ctrlr, entering);
#endif
	/* Limit the fast report to this machine_suspend iteration. */
	mc_fast_window = entering && vermeer_mc_idle(ctrlr, true);
	mc_window = mc_fast_window || (entering && vermeer_mc_idle(ctrlr, false));
	if (!entering && mc_programmed)
		ctrlr->dirty = true;
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
}
#endif

void k70_rpmh_register_ctrlr(struct rpmh_ctrlr *ctrlr);
void k70_rpmh_register_ctrlr(struct rpmh_ctrlr *ctrlr)
{
	if (!k70_apps_ctrlr) {
		k70_xo_addr = cmd_db_read_addr("xo.lvl");
		if (of_machine_is_compatible("xiaomi,vermeer"))
			vermeer_mc_addr = cmd_db_read_addr("MC0");
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
		vermeer_tcs_init(ctrlr, vermeer_mc_addr, k70_xo_addr, &k70_susp_flush_cnt);
#endif
		k70_apps_ctrlr = ctrlr;
	}
}

static void k70_format_rpmh_locked(struct rpmh_ctrlr *ctrlr, char *buf, size_t sz)
{
	struct cache_req *p;
	struct batch_cache_req *req;
	int pos = 0, i, j;

	buf[0] = '\0';
	pos += scnprintf(buf + pos, sz - pos, "flush=%d/%d dirty=%d cache: ",
			 atomic_read(&k70_rpmh_flush_ok),
			 atomic_read(&k70_rpmh_flush_err),
			 ctrlr->dirty);
	list_for_each_entry(p, &ctrlr->cache, list) {
		char name[9];
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
		if (buf == k70_susp_rpmh_buf)
			vermeer_tcs_arc(p->addr, p->sleep_val, p->wake_val,
					is_req_valid(p), &p->source);
#endif
		/* A cached equal pair does not program a sleep/wake transition. */
		if (k70_xo_addr && p->addr == k70_xo_addr) {
			pos += scnprintf(buf + pos, sz - pos, "c:xo.lvl=%#x/%#x pair_valid=%d ",
					 p->sleep_val, p->wake_val, is_req_valid(p));
			continue;
		}
		if (p->sleep_val == UINT_MAX || p->sleep_val == 0)
			continue;
		k70_cmd_db_addr_to_name(p->addr, name);
		pos += scnprintf(buf + pos, sz - pos, "c:%s=%#x/%#x ",
				 name, p->sleep_val, p->wake_val);
	}
	list_for_each_entry(req, &ctrlr->batch_cache, list) {
		for (i = 0; i < req->count; i++) {
			struct tcs_request *m = &req->rpm_msgs[i].msg;
			if (m->state != RPMH_SLEEP_STATE)
				continue;
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
			if (buf == k70_susp_rpmh_buf && req->mc_floor)
				vermeer_tcs_tag();
#endif
			for (j = 0; j < m->num_cmds; j++) {
				char name[9];
				if ((m->cmds[j].data & 0x3fffffff) == 0)
					continue;
				k70_cmd_db_addr_to_name(m->cmds[j].addr, name);
				pos += scnprintf(buf + pos, sz - pos,
						 "b:%s=%#x ", name,
						 m->cmds[j].data);
			}
		}
	}
}

void k70_dump_rpmh_sleep_votes(void);
void k70_dump_rpmh_sleep_votes(void)
{
	struct rpmh_ctrlr *ctrlr = k70_apps_ctrlr;
	unsigned long flags;
	char buf[448];
	unsigned int drops, failures;
	bool fresh;
	char snapshot[sizeof(k70_susp_rpmh_buf)];
	int scnt;

	if (!ctrlr) {
		pr_info("K70RPMH: no ctrlr\n");
		return;
	}
	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	scnt = atomic_read(&k70_susp_flush_cnt);
	fresh = scnt != k70_susp_flush_seen;
	k70_susp_flush_seen = scnt;
	if (fresh)
		strscpy(snapshot, k70_susp_rpmh_buf);
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	vermeer_tcs_snapshot();
#endif
	drops = k70_mc_drops;
	failures = k70_mc_failures;
	k70_mc_drops = 0;
	k70_mc_failures = 0;
	k70_format_rpmh_locked(ctrlr, buf, sizeof(buf));
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	{
		struct rsc_drv *drv = ctrlr_to_drv(ctrlr);

		pr_info("K70RSCGenpd: seq=%d fresh=%d busy=%d flush_failed=%d off=%d on=%d\n",
			scnt, fresh, atomic_xchg(&drv->vermeer_busy, 0),
			atomic_xchg(&drv->vermeer_failed, 0), atomic_xchg(&drv->vermeer_off, 0),
			atomic_xchg(&drv->vermeer_on, 0));
	}
#endif
	if (fresh) {
		pr_info("K70RPMH(in_susp#%d): %s\n", scnt, snapshot);
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
		vermeer_tcs_report(ctrlr, scnt);
#endif
	}
	pr_info("K70RPMH(post): mc0_idle_writes=%u mc0_idle_errors=%u %s\n",
		drops, failures, buf);
}

static struct rpmh_ctrlr *get_rpmh_ctrlr(const struct device *dev)
{
	struct rsc_drv *drv = dev_get_drvdata(dev->parent);

	return &drv->client;
}

void rpmh_tx_done(const struct tcs_request *msg)
{
	struct rpmh_request *rpm_msg = container_of(msg, struct rpmh_request,
						    msg);
	struct completion *compl = rpm_msg->completion;
	bool free = rpm_msg->needs_free;

	if (!compl)
		goto exit;

	/* Signal the blocking thread we are done */
	complete(compl);

exit:
	if (free)
		kfree(rpm_msg);
}

static struct cache_req *__find_req(struct rpmh_ctrlr *ctrlr, u32 addr)
{
	struct cache_req *p, *req = NULL;

	list_for_each_entry(p, &ctrlr->cache, list) {
		if (p->addr == addr) {
			req = p;
			break;
		}
	}

	return req;
}

static void rpmh_update_cache_locked(struct rpmh_ctrlr *ctrlr, const struct device *dev,
				     struct cache_req *req, enum rpmh_state state,
				     const struct tcs_cmd *cmd)
{
	u32 old_sleep_val, old_wake_val;

	lockdep_assert_held(&ctrlr->cache_lock);
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	/* Track the cache writer, including active writes that replace wake. */
	if (((cmd->addr >> 16) & 7) == CMD_DB_HW_ARC) {
		if (state == RPMH_SLEEP_STATE) {
			strscpy(req->source.sleep, dev_name(dev));
			req->source.sleep_updates++;
		} else {
			strscpy(req->source.wake, dev_name(dev));
			req->source.wake_updates++;
			req->source.active = state == RPMH_ACTIVE_ONLY_STATE;
		}
	}
#endif
	old_sleep_val = req->sleep_val;
	old_wake_val = req->wake_val;

	switch (state) {
	case RPMH_ACTIVE_ONLY_STATE:
	case RPMH_WAKE_ONLY_STATE:
		req->wake_val = cmd->data;
		break;
	case RPMH_SLEEP_STATE:
		req->sleep_val = cmd->data;
		break;
	}

	ctrlr->dirty |= (req->sleep_val != old_sleep_val ||
			 req->wake_val != old_wake_val) &&
			 req->sleep_val != UINT_MAX &&
			 req->wake_val != UINT_MAX;
}

static struct cache_req *cache_rpm_request(struct rpmh_ctrlr *ctrlr, const struct device *dev,
					   enum rpmh_state state,
					   struct tcs_cmd *cmd)
{
	struct cache_req *req;
	unsigned long flags;

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	req = __find_req(ctrlr, cmd->addr);
	if (req)
		goto existing;

	req = kzalloc(sizeof(*req), GFP_ATOMIC);
	if (!req) {
		req = ERR_PTR(-ENOMEM);
		goto unlock;
	}

	req->addr = cmd->addr;
	req->sleep_val = req->wake_val = UINT_MAX;
	list_add_tail(&req->list, &ctrlr->cache);

existing:
	/* Active requests publish in TCS reservation order, not caller order. */
	if (!IS_ENABLED(CONFIG_XIAOMI_VERMEER) || state != RPMH_ACTIVE_ONLY_STATE)
		rpmh_update_cache_locked(ctrlr, dev, req, state, cmd);

unlock:
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);

	return req;
}

#ifdef CONFIG_XIAOMI_VERMEER
/* __rpmh_write preallocates these entries. Batches do not update wake votes. */
void rpmh_commit_active(struct rpmh_ctrlr *ctrlr, const struct tcs_request *msg)
{
	const struct rpmh_request *req = container_of(msg, struct rpmh_request, msg);
	int i;

	if (!req->dev)
		return;

	guard(spinlock_irqsave)(&ctrlr->cache_lock);
	for (i = 0; i < msg->num_cmds; i++) {
		struct cache_req *entry = __find_req(ctrlr, msg->cmds[i].addr);

		if (WARN_ON_ONCE(!entry))
			continue;
		rpmh_update_cache_locked(ctrlr, req->dev, entry, msg->state, &msg->cmds[i]);
	}
}
#endif

/**
 * __rpmh_write: Cache and send the RPMH request
 *
 * @dev: The device making the request
 * @state: Active/Sleep request type
 * @rpm_msg: The data that needs to be sent (cmds).
 *
 * Cache the RPMH request and send if the state is ACTIVE_ONLY.
 * SLEEP/WAKE_ONLY requests are not sent to the controller at
 * this time. Use rpmh_flush() to send them to the controller.
 */
static int __rpmh_write(const struct device *dev, enum rpmh_state state,
			struct rpmh_request *rpm_msg)
{
	struct rpmh_ctrlr *ctrlr = get_rpmh_ctrlr(dev);
	int ret = -EINVAL;
	struct cache_req *req;
	int i;

	/* Cache the request in our store and link the payload */
	for (i = 0; i < rpm_msg->msg.num_cmds; i++) {
		req = cache_rpm_request(ctrlr, dev, state, &rpm_msg->msg.cmds[i]);
		if (IS_ERR(req))
			return PTR_ERR(req);
	}

	if (state == RPMH_ACTIVE_ONLY_STATE) {
		ret = rpmh_rsc_send_data(ctrlr_to_drv(ctrlr), &rpm_msg->msg);
	} else {
		/* Clean up our call by spoofing tx_done */
		ret = 0;
		rpmh_tx_done(&rpm_msg->msg);
	}

	return ret;
}

static int __fill_rpmh_msg(struct rpmh_request *req, enum rpmh_state state,
		const struct tcs_cmd *cmd, u32 n)
{
	if (!cmd || !n || n > MAX_RPMH_PAYLOAD)
		return -EINVAL;

	memcpy(req->cmd, cmd, n * sizeof(*cmd));

	req->msg.state = state;
	req->msg.cmds = req->cmd;
	req->msg.num_cmds = n;

	return 0;
}

/**
 * rpmh_write_async: Write a set of RPMH commands
 *
 * @dev: The device making the request
 * @state: Active/sleep set
 * @cmd: The payload data
 * @n: The number of elements in payload
 *
 * Write a set of RPMH commands, the order of commands is maintained
 * and will be sent as a single shot.
 */
int rpmh_write_async(const struct device *dev, enum rpmh_state state,
		     const struct tcs_cmd *cmd, u32 n)
{
#ifdef CONFIG_XIAOMI_VERMEER
	/* The RSC copies active commands into the reserved slot before return. */
	struct rpmh_request local = { .dev = dev };
	int ret;

	ret = __fill_rpmh_msg(&local, state, cmd, n);
	if (ret)
		return ret;
	return __rpmh_write(dev, state, &local);
#else
	struct rpmh_request *rpm_msg;
	int ret;

	rpm_msg = kzalloc(sizeof(*rpm_msg), GFP_ATOMIC);
	if (!rpm_msg)
		return -ENOMEM;
	rpm_msg->needs_free = true;

	ret = __fill_rpmh_msg(rpm_msg, state, cmd, n);
	if (ret) {
		kfree(rpm_msg);
		return ret;
	}

	return __rpmh_write(dev, state, rpm_msg);
#endif
}
EXPORT_SYMBOL_GPL(rpmh_write_async);

/**
 * rpmh_write: Write a set of RPMH commands and block until response
 *
 * @dev: The device making the request
 * @state: Active/sleep set
 * @cmd: The payload data
 * @n: The number of elements in @cmd
 *
 * May sleep. Do not call from atomic contexts.
 */
int rpmh_write(const struct device *dev, enum rpmh_state state,
	       const struct tcs_cmd *cmd, u32 n)
{
	DECLARE_COMPLETION_ONSTACK(compl);
	DEFINE_RPMH_MSG_ONSTACK(dev, state, &compl, rpm_msg);
	int ret;

	ret = __fill_rpmh_msg(&rpm_msg, state, cmd, n);
	if (ret)
		return ret;

	ret = __rpmh_write(dev, state, &rpm_msg);
	if (ret)
		return ret;

	ret = wait_for_completion_timeout(&compl, RPMH_TIMEOUT_MS);
#ifdef CONFIG_XIAOMI_VERMEER
	if (!ret) {
		rpmh_rsc_detach(ctrlr_to_drv(get_rpmh_ctrlr(dev)), &rpm_msg, 1);
		dev_err_ratelimited(dev, "RPMh transfer timed out\n");
	}
#else
	WARN_ON(!ret);
#endif
	return (ret > 0) ? 0 : -ETIMEDOUT;
}
EXPORT_SYMBOL_GPL(rpmh_write);

static void cache_batch(struct rpmh_ctrlr *ctrlr, struct batch_cache_req *req)
{
	unsigned long flags;

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	list_add_tail(&req->list, &ctrlr->batch_cache);
	ctrlr->dirty = true;
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
}

/* Use a local command copy so the normal idle votes remain cached. */
static int vermeer_write_idle(struct rsc_drv *drv, const struct tcs_request *msg,
			      bool *rewritten)
{
	struct tcs_cmd cmds[MAX_RPMH_PAYLOAD];
	struct tcs_request idle = *msg;
	unsigned int i;

	if (msg->num_cmds > ARRAY_SIZE(cmds))
		return -EINVAL;

	memcpy(cmds, msg->cmds, msg->num_cmds * sizeof(*cmds));
	idle.cmds = cmds;
	for (i = 0; i < msg->num_cmds; i++) {
		if (cmds[i].addr == vermeer_mc_addr &&
		    cmds[i].data == BCM_TCS_CMD(true, true, 0, 1)) {
			cmds[i].data = BCM_TCS_CMD(true, false, 0, 0);
			*rewritten = true;
		}
	}

	return rpmh_rsc_write_ctrl_data(drv, &idle);
}

static int flush_batch(struct rpmh_ctrlr *ctrlr, bool drop_floor, bool *rewritten)
{
	struct batch_cache_req *req;
	const struct rpmh_request *rpm_msg;
	int ret = 0;
	int i;

	/* Send Sleep/Wake requests to the controller, expect no response */
	list_for_each_entry(req, &ctrlr->batch_cache, list) {
		for (i = 0; i < req->count; i++) {
			rpm_msg = req->rpm_msgs + i;
			if (drop_floor && req->mc_floor && rpm_msg->msg.state == RPMH_SLEEP_STATE)
				ret = vermeer_write_idle(ctrlr_to_drv(ctrlr),
							 &rpm_msg->msg, rewritten);
			else
				ret = rpmh_rsc_write_ctrl_data(ctrlr_to_drv(ctrlr),
							       &rpm_msg->msg);
			if (ret)
				return ret;
		}
	}

	return ret;
}

static int rpmh_do_batch(const struct device *dev, enum rpmh_state state,
			 const struct tcs_cmd *cmd, u32 *n, bool mc_floor,
			 struct batch_cache_req **prepared)
{
	struct batch_cache_req *req;
	struct rpmh_request *rpm_msgs;
	struct completion *compls;
	struct rpmh_ctrlr *ctrlr = get_rpmh_ctrlr(dev);
	unsigned long time_left;
	int count = 0;
	int ret, i;
	void *ptr;

	if (!cmd || !n)
		return -EINVAL;

	while (n[count] > 0) {
#ifdef CONFIG_XIAOMI_VERMEER
		/* Validate the entire batch before any slot can be triggered. */
		if (n[count] > MAX_RPMH_PAYLOAD ||
		    n[count] > ctrlr_to_drv(ctrlr)->tcs[ACTIVE_TCS].ncpt)
			return -EINVAL;
#endif
		count++;
	}
	if (!count)
		return -EINVAL;

	ptr = kzalloc(sizeof(*req) +
		      count * (sizeof(req->rpm_msgs[0]) + sizeof(*compls)),
		      GFP_ATOMIC);
	if (!ptr)
		return -ENOMEM;

	req = ptr;
	compls = ptr + sizeof(*req) + count * sizeof(*rpm_msgs);

	req->count = count;
	req->mc_floor = mc_floor;
	rpm_msgs = req->rpm_msgs;

	for (i = 0; i < count; i++) {
		ret = __fill_rpmh_msg(rpm_msgs + i, state, cmd, n[i]);
		if (IS_ENABLED(CONFIG_XIAOMI_VERMEER) && ret)
			goto exit;
		cmd += n[i];
	}

	if (state != RPMH_ACTIVE_ONLY_STATE) {
		if (prepared)
			*prepared = req;
		else
			cache_batch(ctrlr, req);
		return 0;
	}

	for (i = 0; i < count; i++) {
		struct completion *compl = &compls[i];

		init_completion(compl);
		rpm_msgs[i].completion = compl;
		ret = rpmh_rsc_send_data(ctrlr_to_drv(ctrlr), &rpm_msgs[i].msg);
		if (ret) {
			pr_err("Error(%d) sending RPMH message addr=%#x\n",
			       ret, rpm_msgs[i].msg.cmds[0].addr);
			break;
		}
	}

	time_left = RPMH_TIMEOUT_MS;
	while (i--) {
		time_left = wait_for_completion_timeout(&compls[i], time_left);
		if (!time_left) {
#ifdef CONFIG_XIAOMI_VERMEER
			rpmh_rsc_detach(ctrlr_to_drv(ctrlr), rpm_msgs, i + 1);
			dev_err_ratelimited(dev, "RPMh batch timed out\n");
#else
			/*
			 * Better hope they never finish because they'll signal
			 * the completion that we're going to free once
			 * we've returned from this function.
			 */
			WARN_ON(1);
#endif
			ret = -ETIMEDOUT;
			goto exit;
		}
	}

exit:
	kfree(ptr);

	return ret;
}

/**
 * rpmh_write_batch: Write multiple sets of RPMH commands and wait for the
 * batch to finish.
 *
 * @dev: the device making the request
 * @state: Active/sleep set
 * @cmd: The payload data
 * @n: The array of count of elements in each batch, 0 terminated.
 *
 * Write a request to the RSC controller without caching. If the request
 * state is ACTIVE, then the requests are treated as completion request
 * and sent to the controller immediately. The function waits until all the
 * commands are complete. If the request was to SLEEP or WAKE_ONLY, then the
 * request is sent as fire-n-forget and no ack is expected.
 *
 * May sleep. Do not call from atomic contexts for ACTIVE_ONLY requests.
 */
int rpmh_write_batch(const struct device *dev, enum rpmh_state state,
		     const struct tcs_cmd *cmd, u32 *n)
{
	return rpmh_do_batch(dev, state, cmd, n, false, NULL);
}
EXPORT_SYMBOL_GPL(rpmh_write_batch);

#if IS_ENABLED(CONFIG_INTERCONNECT_QCOM_BCM_VOTER_VERMEER)
int vermeer_cache_mc_floor(const struct device *dev, const struct tcs_cmd *cmd, u32 *n)
{
	return rpmh_do_batch(dev, RPMH_SLEEP_STATE, cmd, n, true, NULL);
}
EXPORT_SYMBOL_GPL(vermeer_cache_mc_floor);
#endif

#ifdef CONFIG_XIAOMI_VERMEER
/* Never expose a partial BCM pair to rpmh_flush(), even on allocation failure. */
int vermeer_rpmh_replace_batch(const struct device *dev, const struct tcs_cmd *wake,
			       const struct tcs_cmd *sleep, u32 *n, bool mc_floor)
{
	struct rpmh_ctrlr *ctrlr = get_rpmh_ctrlr(dev);
	struct batch_cache_req *w, *s, *req, *tmp;
	LIST_HEAD(old);
	int ret;

	ret = rpmh_do_batch(dev, RPMH_WAKE_ONLY_STATE, wake, n, false, &w);
	if (ret)
		return ret;
	ret = rpmh_do_batch(dev, RPMH_SLEEP_STATE, sleep, n, mc_floor, &s);
	if (ret) {
		kfree(w);
		return ret;
	}

	scoped_guard(spinlock_irqsave, &ctrlr->cache_lock) {
		list_splice_init(&ctrlr->batch_cache, &old);
		list_add_tail(&w->list, &ctrlr->batch_cache);
		list_add_tail(&s->list, &ctrlr->batch_cache);
		ctrlr->dirty = true;
	}
	list_for_each_entry_safe(req, tmp, &old, list)
		kfree(req);
	return 0;
}
EXPORT_SYMBOL_GPL(vermeer_rpmh_replace_batch);
#endif

static int send_single(struct rpmh_ctrlr *ctrlr, enum rpmh_state state,
		       u32 addr, u32 data)
{
	DEFINE_RPMH_MSG_ONSTACK(NULL, state, NULL, rpm_msg);

	/* Wake sets are always complete and sleep sets are not */
	rpm_msg.msg.wait_for_compl = (state == RPMH_WAKE_ONLY_STATE);
	rpm_msg.cmd[0].addr = addr;
	rpm_msg.cmd[0].data = data;
	rpm_msg.msg.num_cmds = 1;

	return rpmh_rsc_write_ctrl_data(ctrlr_to_drv(ctrlr), &rpm_msg.msg);
}

/**
 * rpmh_flush() - Flushes the buffered sleep and wake sets to TCSes
 *
 * @ctrlr: Controller making request to flush cached data
 * @from_pd: True for the genpd notifier, false for CPU PM
 *
 * Return:
 * * 0          - Success
 * * Error code - Otherwise
 */
int rpmh_flush(struct rpmh_ctrlr *ctrlr, bool from_pd)
{
	bool drop_floor = false, rewritten = false;
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	struct vermeer_banks banks = {};
	bool dirty, banks_valid = false;
#endif
	struct cache_req *p;
	int ret = 0;

	lockdep_assert_irqs_disabled();

	/*
	 * Currently rpmh_flush() is only called when we think we're running
	 * on the last processor.  If the lock is busy it means another
	 * processor is up and it's better to abort than spin.
	 */
	if (!spin_trylock(&ctrlr->cache_lock))
		return -EBUSY;

#if defined(CONFIG_XIAOMI_VERMEER) && IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_ENABLED(CONFIG_SUSPEND)
	if (ctrlr == k70_apps_ctrlr && vermeer_mc_addr) {
		/* Recheck after late votes and before reusing a programmed TCS. */
		if (mc_window && !vermeer_mc_idle(ctrlr, mc_fast_window)) {
			mc_fast_window = false;
			mc_window = false;
		}
		drop_floor = mc_window && vermeer_s2idle_entering();
		if (drop_floor != mc_programmed)
			ctrlr->dirty = true;
	}
#endif
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	dirty = ctrlr->dirty;
	if (dirty && ctrlr == k70_apps_ctrlr)
		vermeer_tcs_reset();
#endif
	if (!ctrlr->dirty) {
		pr_debug("Skipping flush, TCS has latest data.\n");
		goto write_next_wakeup;
	}

	/* Invalidate the TCSes first to avoid stale data */
	rpmh_rsc_invalidate(ctrlr_to_drv(ctrlr));

	/* First flush the cached batch requests */
	ret = flush_batch(ctrlr, drop_floor, &rewritten);
	if (ret)
		goto exit;

	list_for_each_entry(p, &ctrlr->cache, list) {
		if (!is_req_valid(p)) {
			pr_debug("%s: skipping RPMH req: a:%#x s:%#x w:%#x",
				 __func__, p->addr, p->sleep_val, p->wake_val);
			continue;
		}
		ret = send_single(ctrlr, RPMH_SLEEP_STATE, p->addr,
				  p->sleep_val);
		if (ret)
			goto exit;
		ret = send_single(ctrlr, RPMH_WAKE_ONLY_STATE, p->addr,
				  p->wake_val);
		if (ret)
			goto exit;
	}

	ctrlr->dirty = false;
#ifdef CONFIG_QCOM_RPMH
	if (ctrlr == k70_apps_ctrlr)
		mc_programmed = drop_floor;
#endif

write_next_wakeup:
	rpmh_rsc_write_next_wakeup(ctrlr_to_drv(ctrlr));
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	if (from_pd && ctrlr == k70_apps_ctrlr && vermeer_mc_addr &&
	    system_state == SYSTEM_SUSPEND) {
		banks_valid = vermeer_read_banks(ctrlr_to_drv(ctrlr), &banks);
		/* Never hand off a partial wake set. Retry through the normal
		 * invalidation path, without changing the cached votes.
		 */
		if (banks_valid && ((banks.expected[0] & ~banks.enabled[0]) ||
				    (banks.expected[1] & ~banks.enabled[1]))) {
			ctrlr->dirty = true;
			ret = -EIO;
		}
	}
#endif
exit:
#ifdef CONFIG_QCOM_RPMH
	if (!ret && rewritten)
		k70_mc_drops++;
	/* After a partial write retry only with the original cached votes. */
	if (ret && drop_floor) {
		k70_mc_failures++;
		mc_fault = true;
		mc_fast_window = false;
		mc_window = false;
		ctrlr->dirty = true;
	}
#endif
	if (ret)
		atomic_inc(&k70_rpmh_flush_err);
	else
		atomic_inc(&k70_rpmh_flush_ok);
	if (ctrlr == k70_apps_ctrlr && system_state == SYSTEM_SUSPEND) {
		atomic_inc(&k70_susp_flush_cnt);
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
		vermeer_tcs_flush(ctrlr, &(struct vermeer_mc_state) {
			.result = ret, .dirty = dirty, .drop = drop_floor,
			.rewritten = rewritten, .fault = mc_fault,
			.automatic = READ_ONCE(mc_auto),
			.handoff = vermeer_fast_handoff(), .fast_idle = mc_fast_window,
			.m3 = READ_ONCE(mc_idle_m3) || mc_fast_window,
			.window = mc_window,
			.programmed = mc_programmed,
		}, &banks, banks_valid, from_pd);
#endif
		k70_format_rpmh_locked(ctrlr, k70_susp_rpmh_buf, sizeof(k70_susp_rpmh_buf));
	}
	spin_unlock(&ctrlr->cache_lock);
	return ret;
}

/**
 * rpmh_invalidate: Invalidate sleep and wake sets in batch_cache
 *
 * @dev: The device making the request
 *
 * Invalidate the sleep and wake values in batch_cache.
 */
void rpmh_invalidate(const struct device *dev)
{
	struct rpmh_ctrlr *ctrlr = get_rpmh_ctrlr(dev);
	struct batch_cache_req *req, *tmp;
	unsigned long flags;

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	list_for_each_entry_safe(req, tmp, &ctrlr->batch_cache, list)
		kfree(req);
	INIT_LIST_HEAD(&ctrlr->batch_cache);
	ctrlr->dirty = true;
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
}
EXPORT_SYMBOL_GPL(rpmh_invalidate);
