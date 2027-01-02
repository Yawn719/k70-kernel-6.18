/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2016-2018, The Linux Foundation. All rights reserved.
 */


#ifndef __RPM_INTERNAL_H__
#define __RPM_INTERNAL_H__

#include <linux/bitmap.h>
#include <linux/wait.h>
#include <linux/timer.h>
#include <linux/workqueue.h>
#include <soc/qcom/tcs.h>

#define TCS_TYPE_NR			4
#define MAX_CMDS_PER_TCS		16
#define MAX_TCS_PER_TYPE		3
#define MAX_TCS_NR			(MAX_TCS_PER_TYPE * TCS_TYPE_NR)
#define MAX_TCS_SLOTS			(MAX_CMDS_PER_TCS * MAX_TCS_PER_TYPE)

struct rsc_drv;

/**
 * struct tcs_group: group of Trigger Command Sets (TCS) to send state requests
 * to the controller
 *
 * @drv:       The controller.
 * @type:      Type of the TCS in this group - active, sleep, wake.
 * @mask:      Mask of the TCSes relative to all the TCSes in the RSC.
 * @offset:    Start of the TCS group relative to the TCSes in the RSC.
 * @num_tcs:   Number of TCSes in this type.
 * @ncpt:      Number of commands in each TCS.
 * @req:       Requests that are sent from the TCS; only used for ACTIVE_ONLY
 *             transfers (could be on a wake/sleep TCS if we are borrowing for
 *             an ACTIVE_ONLY transfer).
 *             Start: grab drv->lock, set req, set tcs_in_use, drop drv->lock,
 *                    trigger
 *             End: get irq, access req,
 *                  grab drv->lock, clear tcs_in_use, drop drv->lock
 * @slots:     Indicates which of @cmd_addr are occupied; only used for
 *             SLEEP / WAKE TCSs.  Things are tightly packed in the
 *             case that (ncpt < MAX_CMDS_PER_TCS).  That is if ncpt = 2 and
 *             MAX_CMDS_PER_TCS = 16 then bit[2] = the first bit in 2nd TCS.
 */
struct tcs_group {
	struct rsc_drv *drv;
	int type;
	u32 mask;
	u32 offset;
	int num_tcs;
	int ncpt;
	const struct tcs_request *req[MAX_TCS_PER_TYPE];
	DECLARE_BITMAP(slots, MAX_TCS_SLOTS);
};

/**
 * struct rpmh_request: the message to be sent to rpmh-rsc
 *
 * @msg: the request
 * @cmd: the payload that will be part of the @msg
 * @completion: triggered when request is done
 * @dev: the device making the request
 * @needs_free: check to free dynamically allocated request object
 */
struct rpmh_request {
	struct tcs_request msg;
	struct tcs_cmd cmd[MAX_RPMH_PAYLOAD];
	struct completion *completion;
	const struct device *dev;
	bool needs_free;
};

/**
 * struct rpmh_ctrlr: our representation of the controller
 *
 * @cache: the list of cached requests
 * @cache_lock: synchronize access to the cache data
 * @dirty: was the cache updated since flush
 * @batch_cache: Cache sleep and wake requests sent as batch
 */
struct rpmh_ctrlr {
	struct list_head cache;
	spinlock_t cache_lock;
	bool dirty;
	struct list_head batch_cache;
};

struct rsc_ver {
	u32 major;
	u32 minor;
};

/**
 * struct rsc_drv: the Direct Resource Voter (DRV) of the
 * Resource State Coordinator controller (RSC)
 *
 * @name:               Controller identifier.
 * @base:               Start address of the DRV registers in this controller.
 * @tcs_base:           Start address of the TCS registers in this controller.
 * @id:                 Instance id in the controller (Direct Resource Voter).
 * @num_tcs:            Number of TCSes in this DRV.
 * @rsc_pm:             CPU PM notifier for controller.
 *                      Used when solver mode is not present.
 * @cpus_in_pm:         Number of CPUs not in idle power collapse.
 *                      Used when solver mode and "power-domains" is not present.
 * @genpd_nb:           PM Domain notifier for cluster genpd notifications.
 * @tcs:                TCS groups.
 * @tcs_in_use:         S/W state of the TCS; only set for ACTIVE_ONLY
 *                      transfers, but might show a sleep/wake TCS in use if
 *                      it was borrowed for an active_only transfer.  You
 *                      must hold the lock in this struct (AKA drv->lock) in
 *                      order to update this.
 * @lock:               Synchronize state of the controller.  If RPMH's cache
 *                      lock will also be held, the order is: drv->lock then
 *                      cache_lock.
 * @tcs_wait:           Wait queue used to wait for @tcs_in_use to free up a
 *                      slot
 * @slot_copy:          Controller-owned commands for asynchronous or detached votes.
 * @deadline_ns:        Active slot deadlines on CLOCK_BOOTTIME.
 * @post_seq:           PM post events completed on this controller.
 * @post_retries:       Clock withdrawals deferred until the PM post event.
 * @wait_pm:            Notify blocked senders before the worker freezes.
 * @freezing:           Do not wait for deferred cleanup during system sleep.
 * @reap_paused:        System sleep has stopped the background timer.
 * @stalled:            Slots already reported during a power collapse veto.
 * @reap_timer:         Deferrable check for overdue active requests.
 * @reap_targets:       Overdue slots still owned by the same transfer.
 * @reap_work:          Check for lost interrupts outside the idle path.
 * @cleanup:            Reserved slots awaiting verified hardware cleanup.
 * @masked:             Slot IRQs masked after a failed clear or disarm.
 * @tcs_armed:          Triggered active transfers awaiting a completion status.
 * @client:             Handle to the DRV's client.
 * @dev:                RSC device.
 */
struct rsc_drv {
#ifdef CONFIG_XIAOMI_VERMEER
	struct rpmh_request slot_copy[MAX_TCS_PER_TYPE];
	u64 deadline_ns[MAX_TCS_NR];
	u32 post_seq;
	struct list_head post_retries;
	struct notifier_block wait_pm;
	bool freezing;
	bool reap_paused;
	struct timer_list reap_timer;
	struct work_struct reap_work;
	u32 reap_targets;
	u32 stalled;
	u32 cleanup;
	u32 masked;
	u32 tcs_armed;
#endif
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	atomic_t vermeer_busy, vermeer_failed, vermeer_off, vermeer_on;
#endif
#ifdef CONFIG_QCOM_DCVS_FP
	u32 vermeer_fast_slot;
#endif
	const char *name;
	void __iomem *base;
	void __iomem *tcs_base;
	int id;
	int num_tcs;
	struct notifier_block rsc_pm;
	struct notifier_block genpd_nb;
	atomic_t cpus_in_pm;
	struct tcs_group tcs[TCS_TYPE_NR];
	DECLARE_BITMAP(tcs_in_use, MAX_TCS_NR);
	spinlock_t lock;
	wait_queue_head_t tcs_wait;
	struct rpmh_ctrlr client;
	struct device *dev;
	struct rsc_ver ver;
	u32 *regs;
};

#define RPMH_TIMEOUT_MSEC 10000
#define RPMH_TIMEOUT_MS msecs_to_jiffies(RPMH_TIMEOUT_MSEC)
#define RPMH_TIMEOUT_NS (RPMH_TIMEOUT_MSEC * (u64)NSEC_PER_MSEC)
int rpmh_rsc_send_data(struct rsc_drv *drv, const struct tcs_request *msg);
#ifdef CONFIG_XIAOMI_VERMEER
void rpmh_commit_active(struct rpmh_ctrlr *ctrlr, const struct tcs_request *msg);
void rpmh_rsc_detach(struct rsc_drv *drv, struct rpmh_request *msgs, int count);
#endif
#define CMD_STATUS_ISSUED		BIT(8)
#define CMD_STATUS_COMPL		BIT(16)

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
struct vermeer_banks {
	u32 expected[2], enabled[2], busy;
};

bool vermeer_read_banks(struct rsc_drv *drv, struct vermeer_banks *banks);
struct vermeer_slot {
	u32 addr, data, status, rsc, control, wait_mask, msgid;
	bool enabled, sampled, matched;
};
void vermeer_read_slot(struct rsc_drv *drv, bool wake, int tcs, int slot,
		       struct vermeer_slot *out);
u32 vermeer_solver_config(struct rsc_drv *drv);
void vermeer_genpd_on(struct rsc_drv *drv);
void vermeer_record_tcs(struct rsc_drv *drv, const struct tcs_request *msg,
			int tcs, int slot);
#endif
int rpmh_rsc_write_ctrl_data(struct rsc_drv *drv,
			     const struct tcs_request *msg);
struct platform_device;
extern const struct dev_pm_ops rpmh_reap_pm_ops;
int rpmh_claim_tcs_for_req(struct rsc_drv *drv, struct tcs_group *tcs,
			   const struct tcs_request *msg);
int rpmh_wait_for_tcs(struct rsc_drv *drv, struct tcs_group *tcs,
		      const struct tcs_request *msg);
const struct tcs_request *rpmh_slot_copy(struct rsc_drv *drv, int index,
					 const struct tcs_request *msg);
bool rpmh_write_checked(void __iomem *addr, u32 value, bool can_sleep);
u32 rpmh_pending_irqs(struct rsc_drv *drv);
void rpmh_reap_pending(struct rsc_drv *drv);
int vermeer_rpmh_pm_init(struct platform_device *pdev, struct rsc_drv *drv,
			 work_func_t reap);
bool vermeer_s2idle_entering(void);
void rpmh_rsc_invalidate(struct rsc_drv *drv);
void rpmh_rsc_write_next_wakeup(struct rsc_drv *drv);

void rpmh_tx_done(const struct tcs_request *msg);
int rpmh_flush(struct rpmh_ctrlr *ctrlr, bool from_pd);

#endif /* __RPM_INTERNAL_H__ */
