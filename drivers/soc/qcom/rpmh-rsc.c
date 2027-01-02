// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2016-2018, The Linux Foundation. All rights reserved.
 * Copyright (c) 2023-2024, Qualcomm Innovation Center, Inc. All rights reserved.
 */

#define pr_fmt(fmt) "%s " fmt, KBUILD_MODNAME

#include <linux/atomic.h>
#include <linux/cpu_pm.h>
#include <linux/delay.h>
#include <linux/devm-helpers.h>
#include <linux/freezer.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/suspend.h>
#include <linux/timekeeping.h>
#include <linux/wait.h>

#include <clocksource/arm_arch_timer.h>
#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>
#include <soc/qcom/tcs.h>
#include <dt-bindings/soc/qcom,rpmh-rsc.h>

#include "rpmh-internal.h"
#ifdef CONFIG_QCOM_DCVS_FP
#include "dcvs/fast.h"
#endif

#define CREATE_TRACE_POINTS
#include "trace-rpmh.h"


#define RSC_DRV_ID			0

#define MAJOR_VER_MASK			0xFF
#define MAJOR_VER_SHIFT			16
#define MINOR_VER_MASK			0xFF
#define MINOR_VER_SHIFT			8

enum {
	RSC_DRV_TCS_OFFSET,
	RSC_DRV_CMD_OFFSET,
	DRV_SOLVER_CONFIG,
	DRV_PRNT_CHLD_CONFIG,
	RSC_DRV_IRQ_ENABLE,
	RSC_DRV_IRQ_STATUS,
	RSC_DRV_IRQ_CLEAR,
	RSC_DRV_CMD_WAIT_FOR_CMPL,
	RSC_DRV_CONTROL,
	RSC_DRV_STATUS,
	RSC_DRV_CMD_ENABLE,
	RSC_DRV_CMD_MSGID,
	RSC_DRV_CMD_ADDR,
	RSC_DRV_CMD_DATA,
	RSC_DRV_CMD_STATUS,
	RSC_DRV_CMD_RESP_DATA,
};

/* DRV HW Solver Configuration Information Register */
#define DRV_HW_SOLVER_MASK		1
#define DRV_HW_SOLVER_SHIFT		24

/* DRV TCS Configuration Information Register */
#define DRV_NUM_TCS_MASK		0x3F
#define DRV_NUM_TCS_SHIFT		6
#define DRV_NCPT_MASK			0x1F
#define DRV_NCPT_SHIFT			27

/* Offsets for CONTROL TCS Registers */
#define RSC_DRV_CTL_TCS_DATA_HI		0x38
#define RSC_DRV_CTL_TCS_DATA_HI_MASK	0xFFFFFF
#define RSC_DRV_CTL_TCS_DATA_HI_VALID	BIT(31)
#define RSC_DRV_CTL_TCS_DATA_LO		0x40
#define RSC_DRV_CTL_TCS_DATA_LO_MASK	0xFFFFFFFF
#define RSC_DRV_CTL_TCS_DATA_SIZE	32

#define TCS_AMC_MODE_ENABLE		BIT(16)
#define TCS_AMC_MODE_TRIGGER		BIT(24)

/* TCS CMD register bit mask */
#define CMD_MSGID_LEN			8
#define CMD_MSGID_RESP_REQ		BIT(8)
#define CMD_MSGID_WRITE			BIT(16)

/*
 * Here's a high level overview of how all the registers in RPMH work
 * together:
 *
 * - The main rpmh-rsc address is the base of a register space that can
 *   be used to find overall configuration of the hardware
 *   (DRV_PRNT_CHLD_CONFIG). Also found within the rpmh-rsc register
 *   space are all the TCS blocks. The offset of the TCS blocks is
 *   specified in the device tree by "qcom,tcs-offset" and used to
 *   compute tcs_base.
 * - TCS blocks come one after another. Type, count, and order are
 *   specified by the device tree as "qcom,tcs-config".
 * - Each TCS block has some registers, then space for up to 16 commands.
 *   Note that though address space is reserved for 16 commands, fewer
 *   might be present. See ncpt (num cmds per TCS).
 *
 * Here's a picture:
 *
 *  +---------------------------------------------------+
 *  |RSC                                                |
 *  | ctrl                                              |
 *  |                                                   |
 *  | Drvs:                                             |
 *  | +-----------------------------------------------+ |
 *  | |DRV0                                           | |
 *  | | ctrl/config                                   | |
 *  | | IRQ                                           | |
 *  | |                                               | |
 *  | | TCSes:                                        | |
 *  | | +------------------------------------------+  | |
 *  | | |TCS0  |  |  |  |  |  |  |  |  |  |  |  |  |  | |
 *  | | | ctrl | 0| 1| 2| 3| 4| 5| .| .| .| .|14|15|  | |
 *  | | |      |  |  |  |  |  |  |  |  |  |  |  |  |  | |
 *  | | +------------------------------------------+  | |
 *  | | +------------------------------------------+  | |
 *  | | |TCS1  |  |  |  |  |  |  |  |  |  |  |  |  |  | |
 *  | | | ctrl | 0| 1| 2| 3| 4| 5| .| .| .| .|14|15|  | |
 *  | | |      |  |  |  |  |  |  |  |  |  |  |  |  |  | |
 *  | | +------------------------------------------+  | |
 *  | | +------------------------------------------+  | |
 *  | | |TCS2  |  |  |  |  |  |  |  |  |  |  |  |  |  | |
 *  | | | ctrl | 0| 1| 2| 3| 4| 5| .| .| .| .|14|15|  | |
 *  | | |      |  |  |  |  |  |  |  |  |  |  |  |  |  | |
 *  | | +------------------------------------------+  | |
 *  | |                    ......                     | |
 *  | +-----------------------------------------------+ |
 *  | +-----------------------------------------------+ |
 *  | |DRV1                                           | |
 *  | | (same as DRV0)                                | |
 *  | +-----------------------------------------------+ |
 *  |                      ......                       |
 *  +---------------------------------------------------+
 */

#define USECS_TO_CYCLES(time_usecs)			\
	xloops_to_cycles((time_usecs) * 0x10C7UL)

static inline unsigned long xloops_to_cycles(u64 xloops)
{
	return (xloops * loops_per_jiffy * HZ) >> 32;
}

static u32 rpmh_rsc_reg_offset_ver_2_7[] = {
	[RSC_DRV_TCS_OFFSET]		= 672,
	[RSC_DRV_CMD_OFFSET]		= 20,
	[DRV_SOLVER_CONFIG]		= 0x04,
	[DRV_PRNT_CHLD_CONFIG]		= 0x0C,
	[RSC_DRV_IRQ_ENABLE]		= 0x00,
	[RSC_DRV_IRQ_STATUS]		= 0x04,
	[RSC_DRV_IRQ_CLEAR]		= 0x08,
	[RSC_DRV_CMD_WAIT_FOR_CMPL]	= 0x10,
	[RSC_DRV_CONTROL]		= 0x14,
	[RSC_DRV_STATUS]		= 0x18,
	[RSC_DRV_CMD_ENABLE]		= 0x1C,
	[RSC_DRV_CMD_MSGID]		= 0x30,
	[RSC_DRV_CMD_ADDR]		= 0x34,
	[RSC_DRV_CMD_DATA]		= 0x38,
	[RSC_DRV_CMD_STATUS]		= 0x3C,
	[RSC_DRV_CMD_RESP_DATA]		= 0x40,
};

static u32 rpmh_rsc_reg_offset_ver_3_0[] = {
	[RSC_DRV_TCS_OFFSET]		= 672,
	[RSC_DRV_CMD_OFFSET]		= 24,
	[DRV_SOLVER_CONFIG]		= 0x04,
	[DRV_PRNT_CHLD_CONFIG]		= 0x0C,
	[RSC_DRV_IRQ_ENABLE]		= 0x00,
	[RSC_DRV_IRQ_STATUS]		= 0x04,
	[RSC_DRV_IRQ_CLEAR]		= 0x08,
	[RSC_DRV_CMD_WAIT_FOR_CMPL]	= 0x20,
	[RSC_DRV_CONTROL]		= 0x24,
	[RSC_DRV_STATUS]		= 0x28,
	[RSC_DRV_CMD_ENABLE]		= 0x2C,
	[RSC_DRV_CMD_MSGID]		= 0x34,
	[RSC_DRV_CMD_ADDR]		= 0x38,
	[RSC_DRV_CMD_DATA]		= 0x3C,
	[RSC_DRV_CMD_STATUS]		= 0x40,
	[RSC_DRV_CMD_RESP_DATA]		= 0x44,
};

static inline void __iomem *
tcs_reg_addr(const struct rsc_drv *drv, int reg, int tcs_id)
{
	return drv->tcs_base + drv->regs[RSC_DRV_TCS_OFFSET] * tcs_id + reg;
}

static inline void __iomem *
tcs_cmd_addr(const struct rsc_drv *drv, int reg, int tcs_id, int cmd_id)
{
	return tcs_reg_addr(drv, reg, tcs_id) + drv->regs[RSC_DRV_CMD_OFFSET] * cmd_id;
}

static u32 read_tcs_cmd(const struct rsc_drv *drv, int reg, int tcs_id,
			int cmd_id)
{
	return readl_relaxed(tcs_cmd_addr(drv, reg, tcs_id, cmd_id));
}

static u32 read_tcs_reg(const struct rsc_drv *drv, int reg, int tcs_id)
{
	return readl_relaxed(tcs_reg_addr(drv, reg, tcs_id));
}

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
/*
 * Kalama APPS DRV2 has two sleep and two wake TCSes. Keep the two
 * 16-bit masks separate from the active and fast-path TCSes. An ordered
 * read drains posted CMD_ENABLE writes before handing off to firmware.
 * This checks programming, not execution. Never acknowledge an IRQ here.
 */
bool vermeer_read_banks(struct rsc_drv *drv, struct vermeer_banks *banks)
{
	int i, j;

	if (drv->id != 2 || drv->num_tcs != 7)
		return false;
	for (i = 0; i < 2; i++) {
		const struct tcs_group *g = &drv->tcs[i ? WAKE_TCS : SLEEP_TCS];

		if (g->offset != 3 + 2 * i || g->num_tcs != 2 ||
		    g->ncpt <= 0 || g->ncpt > 16)
			return false;
		for (j = 0; j < 2; j++) {
			int id = g->offset + j;
			u32 mask = GENMASK(g->ncpt - 1, 0);
			u32 want = bitmap_read(g->slots, j * g->ncpt, g->ncpt);
			u32 got = readl(tcs_reg_addr(drv, drv->regs[RSC_DRV_CMD_ENABLE], id));

			banks->expected[i] |= want << (16 * j);
			banks->enabled[i] |= (got & mask) << (16 * j);
			if (!read_tcs_reg(drv, drv->regs[RSC_DRV_STATUS], id))
				banks->busy |= BIT(id);
		}
	}
	return true;
}

u32 vermeer_solver_config(struct rsc_drv *drv)
{
	return readl_relaxed(drv->base + drv->regs[DRV_SOLVER_CONFIG]);
}

void vermeer_read_slot(struct rsc_drv *drv, bool wake, int tcs, int slot,
		       struct vermeer_slot *out)
{
	const struct tcs_group *g = &drv->tcs[wake ? WAKE_TCS : SLEEP_TCS];

	if (tcs < 0 || tcs < g->offset || tcs >= g->offset + g->num_tcs ||
	    slot < 0 || slot >= g->ncpt || slot >= 32)
		return;
	out->control = read_tcs_reg(drv, drv->regs[RSC_DRV_CONTROL], tcs);
	out->wait_mask = read_tcs_reg(drv, drv->regs[RSC_DRV_CMD_WAIT_FOR_CMPL], tcs);
	out->msgid = read_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_MSGID], tcs, slot);
	out->rsc = read_tcs_reg(drv, drv->regs[RSC_DRV_STATUS], tcs);
	out->enabled = !!(read_tcs_reg(drv, drv->regs[RSC_DRV_CMD_ENABLE], tcs) & BIT(slot));
	out->addr = read_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_ADDR], tcs, slot);
	out->data = read_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_DATA], tcs, slot);
	out->status = read_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_STATUS], tcs, slot);
	out->sampled = true;
}
#endif

static void write_tcs_cmd(const struct rsc_drv *drv, int reg, int tcs_id,
			  int cmd_id, u32 data)
{
	writel_relaxed(data, tcs_cmd_addr(drv, reg, tcs_id, cmd_id));
}

static void write_tcs_reg(const struct rsc_drv *drv, int reg, int tcs_id,
			  u32 data)
{
	writel_relaxed(data, tcs_reg_addr(drv, reg, tcs_id));
}

static void write_tcs_reg_sync(const struct rsc_drv *drv, int reg, int tcs_id,
			       u32 data)
{
	int i;

	writel(data, tcs_reg_addr(drv, reg, tcs_id));

	/*
	 * Wait until we read back the same value.  Use a counter rather than
	 * ktime for timeout since this may be called after timekeeping stops.
	 */
	for (i = 0; i < USEC_PER_SEC; i++) {
		if (readl(tcs_reg_addr(drv, reg, tcs_id)) == data)
			return;
		udelay(1);
	}
	pr_err("%s: error writing %#x to %d:%#x\n", drv->name,
	       data, tcs_id, reg);
}

/**
 * tcs_invalidate() - Invalidate all TCSes of the given type (sleep or wake).
 * @drv:  The RSC controller.
 * @type: SLEEP_TCS or WAKE_TCS
 *
 * This will clear the "slots" variable of the given tcs_group and also
 * tell the hardware to forget about all entries.
 *
 * The caller must ensure that no other RPMH actions are happening when this
 * function is called, since otherwise the device may immediately become
 * used again even before this function exits.
 */
static void tcs_invalidate(struct rsc_drv *drv, int type)
{
	int m;
	struct tcs_group *tcs = &drv->tcs[type];

	/* Caller ensures nobody else is running so no lock */
	if (bitmap_empty(tcs->slots, MAX_TCS_SLOTS))
		return;

	for (m = tcs->offset; m < tcs->offset + tcs->num_tcs; m++)
		write_tcs_reg_sync(drv, drv->regs[RSC_DRV_CMD_ENABLE], m, 0);

	bitmap_zero(tcs->slots, MAX_TCS_SLOTS);
}

/**
 * rpmh_rsc_invalidate() - Invalidate sleep and wake TCSes.
 * @drv: The RSC controller.
 *
 * The caller must ensure that no other RPMH actions are happening when this
 * function is called, since otherwise the device may immediately become
 * used again even before this function exits.
 */
void rpmh_rsc_invalidate(struct rsc_drv *drv)
{
	tcs_invalidate(drv, SLEEP_TCS);
	tcs_invalidate(drv, WAKE_TCS);
}

/**
 * get_tcs_for_msg() - Get the tcs_group used to send the given message.
 * @drv: The RSC controller.
 * @msg: The message we want to send.
 *
 * This is normally pretty straightforward except if we are trying to send
 * an ACTIVE_ONLY message but don't have any active_only TCSes.
 *
 * Return: A pointer to a tcs_group or an ERR_PTR.
 */
static struct tcs_group *get_tcs_for_msg(struct rsc_drv *drv,
					 const struct tcs_request *msg)
{
	int type;
	struct tcs_group *tcs;

	switch (msg->state) {
	case RPMH_ACTIVE_ONLY_STATE:
		type = ACTIVE_TCS;
		break;
	case RPMH_WAKE_ONLY_STATE:
		type = WAKE_TCS;
		break;
	case RPMH_SLEEP_STATE:
		type = SLEEP_TCS;
		break;
	default:
		return ERR_PTR(-EINVAL);
	}

	/*
	 * If we are making an active request on a RSC that does not have a
	 * dedicated TCS for active state use, then re-purpose a wake TCS to
	 * send active votes. This is safe because we ensure any active-only
	 * transfers have finished before we use it (maybe by running from
	 * the last CPU in PM code).
	 */
	tcs = &drv->tcs[type];
	if (msg->state == RPMH_ACTIVE_ONLY_STATE && !tcs->num_tcs)
		tcs = &drv->tcs[WAKE_TCS];

	return tcs;
}

/**
 * get_req_from_tcs() - Get a stashed request that was xfering on the given TCS.
 * @drv:    The RSC controller.
 * @tcs_id: The global ID of this TCS.
 *
 * For ACTIVE_ONLY transfers we want to call back into the client when the
 * transfer finishes. To do this we need the "request" that the client
 * originally provided us. This function grabs the request that we stashed
 * when we started the transfer.
 *
 * This only makes sense for ACTIVE_ONLY transfers since those are the only
 * ones we track sending (the only ones we enable interrupts for and the only
 * ones we call back to the client for).
 *
 * Return: The stashed request.
 */
static const struct tcs_request *get_req_from_tcs(struct rsc_drv *drv,
						  int tcs_id)
{
	struct tcs_group *tcs;
	int i;

	for (i = 0; i < TCS_TYPE_NR; i++) {
		tcs = &drv->tcs[i];
		if (tcs->mask & BIT(tcs_id))
			return tcs->req[tcs_id - tcs->offset];
	}

	return NULL;
}

/**
 * __tcs_set_trigger() - Start xfer on a TCS or unset trigger on a borrowed TCS
 * @drv:     The controller.
 * @tcs_id:  The global ID of this TCS.
 * @trigger: If true then untrigger/retrigger. If false then just untrigger.
 *
 * In the normal case we only ever call with "trigger=true" to start a
 * transfer. That will un-trigger/disable the TCS from the last transfer
 * then trigger/enable for this transfer.
 *
 * If we borrowed a wake TCS for an active-only transfer we'll also call
 * this function with "trigger=false" to just do the un-trigger/disable
 * before using the TCS for wake purposes again.
 *
 * Note that the AP is only in charge of triggering active-only transfers.
 * The AP never triggers sleep/wake values using this function.
 */
static void __maybe_unused __tcs_set_trigger(struct rsc_drv *drv, int tcs_id, bool trigger)
{
	u32 enable;
	u32 reg = drv->regs[RSC_DRV_CONTROL];

	/*
	 * HW req: Clear the DRV_CONTROL and enable TCS again
	 * While clearing ensure that the AMC mode trigger is cleared
	 * and then the mode enable is cleared.
	 */
	enable = read_tcs_reg(drv, reg, tcs_id);
	enable &= ~TCS_AMC_MODE_TRIGGER;
	write_tcs_reg_sync(drv, reg, tcs_id, enable);
	enable &= ~TCS_AMC_MODE_ENABLE;
	write_tcs_reg_sync(drv, reg, tcs_id, enable);

	if (trigger) {
		/* Enable the AMC mode on the TCS and then trigger the TCS */
		enable = TCS_AMC_MODE_ENABLE;
		write_tcs_reg_sync(drv, reg, tcs_id, enable);
		enable |= TCS_AMC_MODE_TRIGGER;
		write_tcs_reg(drv, reg, tcs_id, enable);
	}
}

/**
 * enable_tcs_irq() - Enable or disable interrupts on the given TCS.
 * @drv:     The controller.
 * @tcs_id:  The global ID of this TCS.
 * @enable:  If true then enable; if false then disable
 *
 * We only ever call this when we borrow a wake TCS for an active-only
 * transfer. For active-only TCSes interrupts are always left enabled.
 */
static void enable_tcs_irq(struct rsc_drv *drv, int tcs_id, bool enable)
{
	u32 data;
	u32 reg = drv->regs[RSC_DRV_IRQ_ENABLE];

	data = readl_relaxed(drv->tcs_base + reg);
	if (enable)
		data |= BIT(tcs_id);
	else
		data &= ~BIT(tcs_id);
	writel_relaxed(data, drv->tcs_base + reg);
}

#ifdef CONFIG_XIAOMI_VERMEER
/*
 * A missing IRQ must not pin caller memory. Keep the exact command list
 * for resource exclusion even if CMD_ENABLE subsequently reads as zero.
 * Only one of ACTIVE and borrowed WAKE can serve a given controller.
 */
static const struct tcs_request *rpmh_slot_copy(struct rsc_drv *drv, int index,
						const struct tcs_request *msg)
{
	struct rpmh_request *copy = &drv->slot_copy[index];

	lockdep_assert_held(&drv->lock);
	memcpy(copy->cmd, msg->cmds, msg->num_cmds * sizeof(*copy->cmd));
	copy->msg = *msg;
	copy->msg.cmds = copy->cmd;
	return &copy->msg;
}

/* Device prepare runs after the freezer has waited for active workers. */
static bool rpmh_poll_interrupted(void)
{
#if defined(CONFIG_FREEZER) && IS_BUILTIN(CONFIG_QCOM_RPMH)
	if (READ_ONCE(pm_freezing))
		return true;
#endif
	return pm_suspend_in_progress();
}

/* Bound IRQ latency even if a control register stops accepting writes. */
static bool rpmh_active_write(struct rsc_drv *drv, int reg, int id, u32 value, bool can_sleep)
{
	void __iomem *addr = tcs_reg_addr(drv, reg, id);
	u32 actual;
	int i;

	writel(value, addr);
	for (i = 0; i < 10; i++) {
		if (readl(addr) == value)
			return true;
		udelay(1);
	}
	if (readl(addr) == value)
		return true;
	if (!can_sleep || rpmh_poll_interrupted())
		return false;

	/* Only a submitting task may sleep. Stop polling when suspend starts. */
	if (readl_poll_timeout(addr, actual, actual == value || rpmh_poll_interrupted(),
			       1000, USEC_PER_SEC))
		return false;
	return actual == value;
}

static bool rpmh_disarm(struct rsc_drv *drv, int id, bool can_sleep)
{
	u32 reg = drv->regs[RSC_DRV_CONTROL];
	u32 value = read_tcs_reg(drv, reg, id) & ~TCS_AMC_MODE_TRIGGER;

	/* Hardware requires trigger low before clearing AMC mode. */
	return rpmh_active_write(drv, reg, id, value, can_sleep) &&
	       rpmh_active_write(drv, reg, id, value & ~TCS_AMC_MODE_ENABLE, can_sleep);
}

/* Only the selected bit is stable across concurrent slot completions. */
static bool rpmh_irq_matches(struct rsc_drv *drv, int reg, int id, bool set)
{
	int i;

	lockdep_assert_held(&drv->lock);
	for (i = 0; i < 10; i++) {
		if (!!(readl(drv->tcs_base + drv->regs[reg]) & BIT(id)) == set)
			return true;
		udelay(1);
	}
	return !!(readl(drv->tcs_base + drv->regs[reg]) & BIT(id)) == set;
}

static void rpmh_mask_slot(struct rsc_drv *drv, int id)
{
	lockdep_assert_held(&drv->lock);
	enable_tcs_irq(drv, id, false);
	/* A delayed disable can land even if the immediate read still says on. */
	drv->masked |= BIT(id);
	if (!rpmh_irq_matches(drv, RSC_DRV_IRQ_ENABLE, id, false))
		dev_err_ratelimited(drv->dev, "RPMh TCS %d IRQ mask failed\n", id);
}

static void rpmh_defer_cleanup(struct rsc_drv *drv, int id, bool backoff)
{
	lockdep_assert_held(&drv->lock);
	rpmh_mask_slot(drv, id);
	drv->cleanup |= BIT(id);
	/* First retry on the next natural tick, then back off on worker failure. */
	drv->deadline_ns[id] = backoff ? ktime_get_boottime_ns() + RPMH_TIMEOUT_NS : 0;
	if (!drv->reap_paused)
		timer_reduce(&drv->reap_timer, jiffies + (backoff ? RPMH_TIMEOUT_MS : 1));
	/* A sender may already be asleep when the IRQ hands off cleanup. */
	if (drv->freezing)
		wake_up(&drv->tcs_wait);
	dev_err_ratelimited(drv->dev, "RPMh TCS %d cleanup deferred\n", id);
}

enum rpmh_reap_source {
	RPMH_REAP_IRQ,
	RPMH_REAP_POLL,
	RPMH_REAP_WORK,
};

/*
 * IRQ and timeout recovery compete for the same latched status. Claim it
 * once, retaining tcs_in_use throughout the slow hardware disarm sequence.
 * No caller-owned pointer may escape the final locked section.
 */
static u32 rpmh_rsc_reap(struct rsc_drv *drv, enum rpmh_reap_source source)
{
	struct tcs_group *tcs = &drv->tcs[ACTIVE_TCS];
	unsigned long pending, stale, retry;
	bool released = false;
	u32 status, remaining;
	int i;

	if (!tcs->num_tcs)
		tcs = &drv->tcs[WAKE_TCS];

	scoped_guard(spinlock_irqsave, &drv->lock) {
		if (source == RPMH_REAP_POLL && !drv->tcs_armed && !drv->cleanup)
			return 0;
		if (source == RPMH_REAP_WORK && !drv->reap_targets)
			return 0;
		status = readl(drv->tcs_base + drv->regs[RSC_DRV_IRQ_STATUS]) & tcs->mask;
		pending = status & drv->tcs_armed;
		/* Cleanup owns only completed or never-triggered reservations. */
		retry = drv->cleanup;
		if (source == RPMH_REAP_WORK) {
			pending = (pending | retry) & drv->reap_targets;
		} else if (source == RPMH_REAP_POLL) {
			/* Backoff can expire while the timer and worker are frozen. */
			u64 now = retry ? ktime_get_boottime_ns() : 0;

			for_each_set_bit(i, &retry, MAX_TCS_NR)
				if (drv->deadline_ns[i] <= now)
					pending |= BIT(i);
		}
		drv->cleanup &= ~pending;
		drv->tcs_armed &= ~pending;
		drv->reap_targets &= ~pending;
		remaining = drv->reap_targets;
		drv->stalled &= ~pending;
		if (source == RPMH_REAP_IRQ && (status & ~pending)) {
			writel_relaxed(status & ~pending,
				       drv->tcs_base + drv->regs[RSC_DRV_IRQ_CLEAR]);
			stale = readl(drv->tcs_base + drv->regs[RSC_DRV_IRQ_STATUS]) &
				status & ~pending;
			if (stale & drv->masked)
				stale &= ~drv->masked |
					 readl(drv->tcs_base + drv->regs[RSC_DRV_IRQ_ENABLE]);
			for_each_set_bit(i, &stale, MAX_TCS_NR)
				rpmh_mask_slot(drv, i);
		}
	}

	for_each_set_bit(i, &pending, MAX_TCS_NR) {
		const struct tcs_request *req;
		bool backoff = source == RPMH_REAP_WORK && (retry & BIT(i));
		bool clean;

		/* Never hold other claimed completions across a sleeping poll. */
		clean = rpmh_disarm(drv, i, false) &&
			rpmh_active_write(drv, drv->regs[RSC_DRV_CMD_ENABLE], i, 0, false);

		guard(spinlock_irqsave)(&drv->lock);
		if (!clean) {
			rpmh_defer_cleanup(drv, i, backoff);
			continue;
		}
		writel_relaxed(BIT(i), drv->tcs_base + drv->regs[RSC_DRV_IRQ_CLEAR]);
		if (!drv->tcs[ACTIVE_TCS].num_tcs) {
			enable_tcs_irq(drv, i, false);
			clean = rpmh_irq_matches(drv, RSC_DRV_IRQ_ENABLE, i, false);
		}
		if (!clean || !rpmh_irq_matches(drv, RSC_DRV_IRQ_STATUS, i, false)) {
			rpmh_defer_cleanup(drv, i, backoff);
			continue;
		}

		req = get_req_from_tcs(drv, i);
		tcs->req[i - tcs->offset] = NULL;
		clear_bit(i, drv->tcs_in_use);
		released = true;
		if (req) {
			trace_rpmh_tx_done(drv, i, req);
			if (req != &drv->slot_copy[i - tcs->offset].msg)
				rpmh_tx_done(req);
		}
	}
	if (released)
		wake_up(&drv->tcs_wait);
	return remaining;
}

static irqreturn_t tcs_tx_done(int irq, void *p)
{
	rpmh_rsc_reap(p, RPMH_REAP_IRQ);
	return IRQ_HANDLED;
}

/* Detach without freeing hardware slots or waiting on an unrelated IRQ. */
void rpmh_rsc_detach(struct rsc_drv *drv, struct rpmh_request *msgs, int count)
{
	struct tcs_group *tcs = get_tcs_for_msg(drv, &msgs->msg);
	int i;

	if (IS_ERR(tcs) || count <= 0)
		return;

	rpmh_rsc_reap(drv, RPMH_REAP_POLL);
	guard(spinlock_irqsave)(&drv->lock);
	for (i = 0; i < tcs->num_tcs; i++) {
		const struct tcs_request *req = tcs->req[i];

		/* Bound IRQ-off work by the slot count, even for large batches. */
		if (req && (unsigned long)req >= (unsigned long)&msgs[0].msg &&
		    (unsigned long)req <= (unsigned long)&msgs[count - 1].msg)
			tcs->req[i] = rpmh_slot_copy(drv, i, req);
	}
}

/*
 * CPU PM and genpd can run with the tick frozen and RCU idle. Check for
 * missed completions on a natural wakeup, outside both notifier chains.
 */
static void rpmh_scan_stalled(struct rsc_drv *drv)
{
	unsigned long armed, delay;
	u64 now, delay_ns = RPMH_TIMEOUT_NS;
	u32 targets = 0;
	int i;

	scoped_guard(spinlock_irqsave, &drv->lock) {
		armed = drv->tcs_armed | drv->cleanup;
		if (drv->reap_paused || !armed)
			return;

		now = ktime_get_boottime_ns();
		for_each_set_bit(i, &armed, MAX_TCS_NR) {
			u64 deadline = drv->deadline_ns[i];

			if (deadline > now) {
				if (deadline - now < delay_ns)
					delay_ns = deadline - now;
			} else if (!(drv->stalled & BIT(i))) {
				targets |= BIT(i);
			}
		}
		/* Already reported slots need work only on a late completion. */
		if (drv->stalled & armed)
			targets |= readl(drv->tcs_base + drv->regs[RSC_DRV_IRQ_STATUS]) &
				   drv->stalled & armed;
		targets &= ~drv->reap_targets;
		drv->reap_targets |= targets;
		delay = nsecs_to_jiffies(delay_ns);
		mod_timer(&drv->reap_timer, jiffies + (delay ?: 1));
	}
	if (targets)
		queue_work(system_freezable_wq, &drv->reap_work);
}

/* Keep the exported retry ABI with the RSC type definitions. */
EXPORT_SYMBOL_GPL(devm_vermeer_rpmh_retry_init);
EXPORT_SYMBOL_GPL(vermeer_rpmh_defer_retry);

static void rpmh_check_stalled(struct timer_list *timer)
{
	struct rsc_drv *drv = timer_container_of(drv, timer, reap_timer);

	rpmh_scan_stalled(drv);
}

#ifdef CONFIG_PM_SLEEP
static int rpmh_reap_prepare(struct device *dev)
{
	struct rsc_drv *drv = dev_get_drvdata(dev);

	/* Block both rearm paths before waiting for a running callback. */
	scoped_guard(spinlock_irqsave, &drv->lock)
		drv->reap_paused = true;
	timer_delete_sync(&drv->reap_timer);

	/*
	 * The timer queues outside drv->lock. Stop it before removing work
	 * stranded by the freezer. Never flush a frozen queue or hold the
	 * RSC lock while cancelling. Complete rebuilds targets from deadlines.
	 */
	cancel_work_sync(&drv->reap_work);
	scoped_guard(spinlock_irqsave, &drv->lock)
		drv->reap_targets = 0;

	return 0;
}

static int rpmh_reap_pm_pending(struct device *dev)
{
	struct rsc_drv *drv = dev_get_drvdata(dev);

	/* Drain latched completions while the background worker is frozen. */
	rpmh_rsc_reap(drv, RPMH_REAP_POLL);

	return 0;
}

static void rpmh_reap_complete(struct device *dev)
{
	struct rsc_drv *drv = dev_get_drvdata(dev);

	/*
	 * A completion can latch after resume_early, or an aborted suspend
	 * can skip it entirely. Drain before rebuilding the frozen work.
	 */
	rpmh_rsc_reap(drv, RPMH_REAP_POLL);
	scoped_guard(spinlock_irqsave, &drv->lock)
		drv->reap_paused = false;

	/* Jiffies can stand still across s2idle. Also handle suspend abort. */
	rpmh_scan_stalled(drv);
}

static const struct dev_pm_ops rpmh_reap_pm_ops = {
	.prepare = rpmh_reap_prepare,
	.suspend_late = rpmh_reap_pm_pending,
	.resume_early = rpmh_reap_pm_pending,
	.complete = rpmh_reap_complete,
};
#endif

static void rpmh_stop_reap_timer(void *data)
{
	struct rsc_drv *drv = data;

	timer_shutdown_sync(&drv->reap_timer);
}

static void rpmh_reap_work(struct work_struct *work)
{
	struct rsc_drv *drv = container_of(work, struct rsc_drv, reap_work);
	unsigned long armed;
	int i;

	/* A new timeout queued during disarm belongs to the next run. */
	armed = rpmh_rsc_reap(drv, RPMH_REAP_WORK);

	for_each_set_bit(i, &armed, MAX_TCS_NR) {
		unsigned long enabled;
		u32 idle, issued = 0, complete = 0;
		int j;

		/* An IRQ may have retired the old transfer and reused the slot. */
		scoped_guard(spinlock_irqsave, &drv->lock) {
			if (!(drv->reap_targets & BIT(i)))
				goto next_slot;
			drv->reap_targets &= ~BIT(i);
			if (drv->stalled & BIT(i))
				goto next_slot;
			drv->stalled |= BIT(i);
			idle = read_tcs_reg(drv, drv->regs[RSC_DRV_STATUS], i);
			enabled = read_tcs_reg(drv, drv->regs[RSC_DRV_CMD_ENABLE], i);
			for_each_set_bit(j, &enabled, MAX_CMDS_PER_TCS) {
				u32 state = read_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_STATUS], i, j);

				if (state & CMD_STATUS_ISSUED)
					issued |= BIT(j);
				if (state & CMD_STATUS_COMPL)
					complete |= BIT(j);
			}
		}
		/* Command flags are diagnostic only, never authority to reuse a TCS. */
		dev_err_ratelimited(drv->dev,
				    "RPMh stalled TCS=%d idle=%u enabled=%#lx issued=%#x complete=%#x\n",
				    i, !!idle, enabled, issued, complete);
next_slot:
		;
	}
}
#else
/**
 * tcs_tx_done() - TX Done interrupt handler.
 * @irq: The IRQ number (ignored).
 * @p:   Pointer to "struct rsc_drv".
 *
 * Called for ACTIVE_ONLY transfers (those are the only ones we enable the
 * IRQ for) when a transfer is done.
 *
 * Return: IRQ_HANDLED
 */
static irqreturn_t tcs_tx_done(int irq, void *p)
{
	struct rsc_drv *drv = p;
	int i;
	unsigned long irq_status;
	const struct tcs_request *req;

	irq_status = readl_relaxed(drv->tcs_base + drv->regs[RSC_DRV_IRQ_STATUS]);

	for_each_set_bit(i, &irq_status, BITS_PER_TYPE(u32)) {
		req = get_req_from_tcs(drv, i);
		if (WARN_ON(!req))
			goto skip;

		trace_rpmh_tx_done(drv, i, req);

		/* Clear AMC trigger & enable modes and
		 * disable interrupt for this TCS
		 */
		__tcs_set_trigger(drv, i, false);
skip:
		/* Reclaim the TCS */
		write_tcs_reg(drv, drv->regs[RSC_DRV_CMD_ENABLE], i, 0);
		writel_relaxed(BIT(i), drv->tcs_base + drv->regs[RSC_DRV_IRQ_CLEAR]);
		spin_lock(&drv->lock);
		clear_bit(i, drv->tcs_in_use);
		/*
		 * Disable interrupt for WAKE TCS to avoid being
		 * spammed with interrupts coming when the solver
		 * sends its wake votes.
		 */
		if (!drv->tcs[ACTIVE_TCS].num_tcs)
			enable_tcs_irq(drv, i, false);
		spin_unlock(&drv->lock);
		wake_up(&drv->tcs_wait);
		if (req)
			rpmh_tx_done(req);
	}

	return IRQ_HANDLED;
}
#endif

/**
 * __tcs_buffer_write() - Write to TCS hardware from a request; don't trigger.
 * @drv:    The controller.
 * @tcs_id: The global ID of this TCS.
 * @cmd_id: The index within the TCS to start writing.
 * @msg:    The message we want to send, which will contain several addr/data
 *          pairs to program (but few enough that they all fit in one TCS).
 *
 * This is used for all types of transfers (active, sleep, and wake).
 */
static void __tcs_buffer_write(struct rsc_drv *drv, int tcs_id, int cmd_id,
			       const struct tcs_request *msg)
{
	u32 msgid;
	u32 cmd_msgid = CMD_MSGID_LEN | CMD_MSGID_WRITE;
	u32 cmd_enable = 0;
	struct tcs_cmd *cmd;
	int i, j;

	/* Convert all commands to RR when the request has wait_for_compl set */
	cmd_msgid |= msg->wait_for_compl ? CMD_MSGID_RESP_REQ : 0;

	for (i = 0, j = cmd_id; i < msg->num_cmds; i++, j++) {
		cmd = &msg->cmds[i];
		cmd_enable |= BIT(j);
		msgid = cmd_msgid;
		/*
		 * Additionally, if the cmd->wait is set, make the command
		 * response reqd even if the overall request was fire-n-forget.
		 */
		msgid |= cmd->wait ? CMD_MSGID_RESP_REQ : 0;

		write_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_MSGID], tcs_id, j, msgid);
		write_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_ADDR], tcs_id, j, cmd->addr);
		write_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_DATA], tcs_id, j, cmd->data);
		trace_rpmh_send_msg(drv, tcs_id, msg->state, j, msgid, cmd);
	}

	cmd_enable |= read_tcs_reg(drv, drv->regs[RSC_DRV_CMD_ENABLE], tcs_id);
	write_tcs_reg(drv, drv->regs[RSC_DRV_CMD_ENABLE], tcs_id, cmd_enable);
}

#ifdef CONFIG_XIAOMI_VERMEER
static int rpmh_start_active(struct rsc_drv *drv, struct tcs_group *tcs, int id,
			     const struct tcs_request *msg)
{
	u32 reg = drv->regs[RSC_DRV_CONTROL];
	bool ready;

	/* The reservation excludes both reuse and conflicting addresses. */
	ready = rpmh_disarm(drv, id, true);
	if (ready && tcs->type != ACTIVE_TCS)
		ready = rpmh_active_write(drv, drv->regs[RSC_DRV_CMD_ENABLE], id, 0, true);
	if (ready) {
		__tcs_buffer_write(drv, id, 0, msg);
		ready = rpmh_active_write(drv, reg, id, TCS_AMC_MODE_ENABLE, true);
	}

	guard(spinlock_irqsave)(&drv->lock);
	if (ready) {
		writel_relaxed(BIT(id), drv->tcs_base + drv->regs[RSC_DRV_IRQ_CLEAR]);
		ready = rpmh_irq_matches(drv, RSC_DRV_IRQ_STATUS, id, false);
	}
	if (ready && (tcs->type != ACTIVE_TCS || (drv->masked & BIT(id)))) {
		enable_tcs_irq(drv, id, true);
		ready = rpmh_irq_matches(drv, RSC_DRV_IRQ_ENABLE, id, true);
		if (ready)
			drv->masked &= ~BIT(id);
	}
	if (!ready) {
		/* No trigger was sent. Never complete the rejected caller later. */
		tcs->req[id - tcs->offset] = rpmh_slot_copy(drv, id - tcs->offset, msg);
		rpmh_defer_cleanup(drv, id, false);
		return -EIO;
	}

	rpmh_commit_active(&drv->client, msg);
	drv->deadline_ns[id] = ktime_get_boottime_ns() + RPMH_TIMEOUT_NS;
	if (!drv->reap_paused && !timer_pending(&drv->reap_timer))
		mod_timer(&drv->reap_timer, jiffies + RPMH_TIMEOUT_MS);
	drv->reap_targets &= ~BIT(id);
	drv->stalled &= ~BIT(id);
	drv->tcs_armed |= BIT(id);
	write_tcs_reg(drv, reg, id, TCS_AMC_MODE_ENABLE | TCS_AMC_MODE_TRIGGER);
	return 0;
}
#endif

#ifdef CONFIG_QCOM_DCVS_FP
/*
 * Kalama DRV2 channel 0 has one extra polled TCS after the seven ACK
 * slots. Never add it to the AMC bitmap or the sleep/wake allocator.
 * Only the built-in DCVS voter supplies this fixed pair of commands.
 */
int vermeer_rpmh_fast(struct device *dev, struct tcs_cmd *cmds, u32 mask)
{
	struct rsc_drv *drv = dev_get_drvdata(dev->parent);
	struct tcs_request msg = {
		.state = RPMH_ACTIVE_ONLY_STATE,
		.num_cmds = 2,
		.cmds = cmds,
	};
	unsigned long flags;
	u32 slot, status;
	int ret, i;

	if (!drv || !drv->vermeer_fast_slot || mask & ~GENMASK(1, 0))
		return -ENODEV;
	slot = drv->vermeer_fast_slot;
	spin_lock_irqsave(&drv->lock, flags);
	ret = readl_poll_timeout_atomic(tcs_reg_addr(drv, drv->regs[RSC_DRV_STATUS], slot),
					status, status, 1, 5);
	if (ret)
		goto out;
	if (!mask) {
		enable_tcs_irq(drv, slot, false);
		write_tcs_reg_sync(drv, drv->regs[RSC_DRV_CMD_ENABLE], slot, 0);
		__tcs_buffer_write(drv, slot, 0, &msg);
	} else {
		for (i = 0; i < msg.num_cmds; i++)
			if (mask & BIT(i))
				write_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_DATA],
					      slot, i, cmds[i].data);
		__tcs_set_trigger(drv, slot, true);
	}
out:
	spin_unlock_irqrestore(&drv->lock, flags);
	return ret;
}
#endif

/**
 * check_for_req_inflight() - Look to see if conflicting cmds are in flight.
 * @drv: The controller.
 * @tcs: A pointer to the tcs_group used for ACTIVE_ONLY transfers.
 * @msg: The message we want to send, which will contain several addr/data
 *       pairs to program (but few enough that they all fit in one TCS).
 *
 * This will walk through the TCSes in the group and check if any of them
 * appear to be sending to addresses referenced in the message. If it finds
 * one it'll return -EBUSY.
 *
 * Only for use for active-only transfers.
 *
 * Must be called with the drv->lock held since that protects tcs_in_use.
 *
 * Return: 0 if nothing conflicts, -EBUSY for an active conflict or
 * -EAGAIN if the caller must assist cleanup during a sleep transition.
 */
static int check_for_req_inflight(struct rsc_drv *drv, struct tcs_group *tcs,
				  const struct tcs_request *msg)
{
	unsigned long curr_enabled;
	u32 addr;
	int j, k;
	int i = tcs->offset;

	for_each_set_bit_from(i, drv->tcs_in_use, tcs->offset + tcs->num_tcs) {
#ifdef CONFIG_XIAOMI_VERMEER
		const struct tcs_request *pending = tcs->req[i - tcs->offset];

		/* The reservation is visible before CMD_ENABLE is programmed. */
		if (pending) {
			bool cleanup = drv->freezing && (drv->cleanup & BIT(i));

			for (j = 0; j < pending->num_cmds; j++)
				for (k = 0; k < msg->num_cmds; k++)
					if (cmd_db_match_resource_addr(msg->cmds[k].addr,
								       pending->cmds[j].addr))
						return cleanup ? -EAGAIN : -EBUSY;
			continue;
		}
		/* A detached transfer still owns its programmed addresses. */
#endif
		curr_enabled = read_tcs_reg(drv, drv->regs[RSC_DRV_CMD_ENABLE], i);

		for_each_set_bit(j, &curr_enabled, MAX_CMDS_PER_TCS) {
			addr = read_tcs_cmd(drv, drv->regs[RSC_DRV_CMD_ADDR], i, j);
			for (k = 0; k < msg->num_cmds; k++) {
				if (cmd_db_match_resource_addr(msg->cmds[k].addr, addr))
					return -EBUSY;
			}
		}
	}

	return 0;
}

/**
 * find_free_tcs() - Find free tcs in the given tcs_group; only for active.
 * @tcs: A pointer to the active-only tcs_group (or the wake tcs_group if
 *       we borrowed it because there are zero active-only ones).
 *
 * Must be called with the drv->lock held since that protects tcs_in_use.
 *
 * Return: The first tcs that's free or -EBUSY if all in use.
 */
static int find_free_tcs(struct tcs_group *tcs)
{
	const struct rsc_drv *drv = tcs->drv;
	unsigned long i;
	unsigned long max = tcs->offset + tcs->num_tcs;

	i = find_next_zero_bit(drv->tcs_in_use, max, tcs->offset);
	if (i >= max)
		return -EBUSY;

	return i;
}

/**
 * claim_tcs_for_req() - Claim a tcs in the given tcs_group; only for active.
 * @drv: The controller.
 * @tcs: The tcs_group used for ACTIVE_ONLY transfers.
 * @msg: The data to be sent.
 *
 * Claims a tcs in the given tcs_group while making sure that no existing cmd
 * is in flight that would conflict with the one in @msg.
 *
 * Context: Must be called with the drv->lock held since that protects
 * tcs_in_use.
 *
 * Return: The id of the claimed tcs or -EBUSY if a matching msg is in flight
 * or the tcs_group is full. During system sleep -EAGAIN requests cleanup.
 */
static int claim_tcs_for_req(struct rsc_drv *drv, struct tcs_group *tcs,
			     const struct tcs_request *msg)
{
	int ret;

	/*
	 * The h/w does not like if we send a request to the same address,
	 * when one is already in-flight or being processed.
	 */
	ret = check_for_req_inflight(drv, tcs, msg);
	if (ret)
		return ret;

#ifdef CONFIG_XIAOMI_VERMEER
	if (drv->freezing && (drv->cleanup & tcs->mask) == tcs->mask)
		return -EAGAIN;
#endif
	return find_free_tcs(tcs);
}

#ifdef CONFIG_XIAOMI_VERMEER
/* Return with drv->lock held so the caller can immediately reserve the slot. */
static int rpmh_wait_for_tcs(struct rsc_drv *drv, struct tcs_group *tcs,
			     const struct tcs_request *msg)
{
	unsigned long deadline = jiffies + RPMH_TIMEOUT_MS;
	long left = RPMH_TIMEOUT_MS;
	int id;

	for (;;) {
		left = wait_event_lock_irq_timeout(drv->tcs_wait,
				(id = claim_tcs_for_req(drv, tcs, msg)) != -EBUSY,
				drv->lock, left);
		if (id >= 0)
			return id;

		/* Recheck a missed IRQ or help a worker that cannot run until thaw. */
		spin_unlock_irq(&drv->lock);
		rpmh_rsc_reap(drv, RPMH_REAP_POLL);
		spin_lock_irq(&drv->lock);
		id = claim_tcs_for_req(drv, tcs, msg);
		if (id >= 0)
			return id;
		left = deadline - jiffies;
		if (left <= 0)
			return -ETIMEDOUT;
		if (id == -EAGAIN)
			return -EBUSY;
		/* A concurrent voter won the slot. Keep the remaining budget. */
	}
}
#endif

/**
 * rpmh_rsc_send_data() - Write / trigger active-only message.
 * @drv: The controller.
 * @msg: The data to be sent.
 *
 * NOTES:
 * - This is only used for "ACTIVE_ONLY" since the limitations of this
 *   function don't make sense for sleep/wake cases.
 * - To do the transfer, we will grab a whole TCS for ourselves--we don't
 *   try to share. Vermeer bounds the wait for a free slot to avoid
 *   wedging a regulator caller behind a lost completion.
 * - This function will not wait for the commands to be finished, only for
 *   data to be programmed into the RPMh. See rpmh_tx_done() which will
 *   be called when the transfer is fully complete.
 * - This function must be called with interrupts enabled. If the hardware
 *   is busy doing someone else's transfer we need that transfer to fully
 *   finish so that we can have the hardware, and to fully finish it needs
 *   the interrupt handler to run. If the interrupts is set to run on the
 *   active CPU this can never happen if interrupts are disabled.
 *
 * Return: 0 on success, -EINVAL on invalid input, -ETIMEDOUT if busy,
 * -EBUSY for blocked cleanup during sleep, -EWOULDBLOCK for atomic
 * callers, or -EIO if slot preparation failed.
 */
int rpmh_rsc_send_data(struct rsc_drv *drv, const struct tcs_request *msg)
{
	struct tcs_group *tcs;
	int tcs_id;

#ifdef CONFIG_XIAOMI_VERMEER
	/* Both slot allocation and active register preparation may sleep. */
	if (!in_task() || irqs_disabled())
		return -EWOULDBLOCK;
	if (IS_ENABLED(CONFIG_PREEMPT_COUNT) && !preemptible())
		return -EWOULDBLOCK;
#endif

	might_sleep();

	tcs = get_tcs_for_msg(drv, msg);
	if (IS_ERR(tcs))
		return PTR_ERR(tcs);
	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER) &&
	    (!msg->num_cmds || msg->num_cmds > tcs->ncpt || !tcs->num_tcs))
		return -EINVAL;

	spin_lock_irq(&drv->lock);

#ifdef CONFIG_XIAOMI_VERMEER
	tcs_id = rpmh_wait_for_tcs(drv, tcs, msg);
	if (tcs_id < 0) {
		spin_unlock_irq(&drv->lock);
		return tcs_id;
	}
#else
	/* Wait forever for a free tcs. It better be there eventually! */
	wait_event_lock_irq(drv->tcs_wait,
			    (tcs_id = claim_tcs_for_req(drv, tcs, msg)) >= 0,
			    drv->lock);
#endif

#ifdef CONFIG_XIAOMI_VERMEER
	if (!container_of(msg, struct rpmh_request, msg)->completion)
		tcs->req[tcs_id - tcs->offset] = rpmh_slot_copy(drv, tcs_id - tcs->offset, msg);
	else
#endif
		tcs->req[tcs_id - tcs->offset] = msg;
	set_bit(tcs_id, drv->tcs_in_use);
#ifdef CONFIG_XIAOMI_VERMEER
	spin_unlock_irq(&drv->lock);
	return rpmh_start_active(drv, tcs, tcs_id, msg);
#else
	if (msg->state == RPMH_ACTIVE_ONLY_STATE && tcs->type != ACTIVE_TCS) {
		/*
		 * Clear previously programmed WAKE commands in selected
		 * repurposed TCS to avoid triggering them. tcs->slots will be
		 * cleaned from rpmh_flush() by invoking rpmh_rsc_invalidate()
		 */
		write_tcs_reg_sync(drv, drv->regs[RSC_DRV_CMD_ENABLE], tcs_id, 0);
		enable_tcs_irq(drv, tcs_id, true);
	}
	spin_unlock_irq(&drv->lock);

	/*
	 * These two can be done after the lock is released because:
	 * - We marked "tcs_in_use" under lock.
	 * - Once "tcs_in_use" has been marked nobody else could be writing
	 *   to these registers until the interrupt goes off.
	 * - The interrupt can't go off until we trigger w/ the last line
	 *   of __tcs_set_trigger() below.
	 */
	__tcs_buffer_write(drv, tcs_id, 0, msg);
	__tcs_set_trigger(drv, tcs_id, true);

	return 0;
#endif
}

/**
 * find_slots() - Find a place to write the given message.
 * @tcs:    The tcs group to search.
 * @msg:    The message we want to find room for.
 * @tcs_id: If we return 0 from the function, we return the global ID of the
 *          TCS to write to here.
 * @cmd_id: If we return 0 from the function, we return the index of
 *          the command array of the returned TCS where the client should
 *          start writing the message.
 *
 * Only for use on sleep/wake TCSes since those are the only ones we maintain
 * tcs->slots for.
 *
 * Return: -ENOMEM if there was no room, else 0.
 */
static int find_slots(struct tcs_group *tcs, const struct tcs_request *msg,
		      int *tcs_id, int *cmd_id)
{
	int slot, offset;
	int i = 0;

	/* Do over, until we can fit the full payload in a single TCS */
	do {
		slot = bitmap_find_next_zero_area(tcs->slots, MAX_TCS_SLOTS,
						  i, msg->num_cmds, 0);
		if (slot >= tcs->num_tcs * tcs->ncpt)
			return -ENOMEM;
		i += tcs->ncpt;
	} while (slot + msg->num_cmds - 1 >= i);

	bitmap_set(tcs->slots, slot, msg->num_cmds);

	offset = slot / tcs->ncpt;
	*tcs_id = offset + tcs->offset;
	*cmd_id = slot % tcs->ncpt;

	return 0;
}

/**
 * rpmh_rsc_write_ctrl_data() - Write request to controller but don't trigger.
 * @drv: The controller.
 * @msg: The data to be written to the controller.
 *
 * This should only be called for sleep/wake state, never active-only
 * state.
 *
 * The caller must ensure that no other RPMH actions are happening and the
 * controller is idle when this function is called since it runs lockless.
 *
 * Return: 0 if no error; else -error.
 */
int rpmh_rsc_write_ctrl_data(struct rsc_drv *drv, const struct tcs_request *msg)
{
	struct tcs_group *tcs;
	int tcs_id = 0, cmd_id = 0;
	int ret;

	tcs = get_tcs_for_msg(drv, msg);
	if (IS_ERR(tcs))
		return PTR_ERR(tcs);

	/* find the TCS id and the command in the TCS to write to */
	ret = find_slots(tcs, msg, &tcs_id, &cmd_id);
	if (!ret) {
		__tcs_buffer_write(drv, tcs_id, cmd_id, msg);
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
		vermeer_record_tcs(drv, msg, tcs_id, cmd_id);
#endif
	}

	return ret;
}

bool vermeer_s2idle_entering(void)
{
#if IS_BUILTIN(CONFIG_QCOM_RPMH)
	return idle_should_enter_s2idle();
#else
	return false;
#endif
}

/**
 * rpmh_rsc_ctrlr_is_busy() - Check if any of the AMCs are busy.
 * @drv: The controller
 *
 * Checks if any of the AMCs are busy in handling ACTIVE sets.
 * This is called from the last cpu powering down before flushing
 * SLEEP and WAKE sets. If AMCs are busy, controller can not enter
 * power collapse, so deny from the last cpu's pm notification.
 *
 * Context: Must be called with the drv->lock held.
 *
 * Return:
 * * False		- AMCs are idle
 * * True		- AMCs are busy
 */
static bool rpmh_rsc_ctrlr_is_busy(struct rsc_drv *drv)
{
	unsigned long set;
	const struct tcs_group *tcs = &drv->tcs[ACTIVE_TCS];
	unsigned long max;

#ifdef CONFIG_QCOM_DCVS_FP
	if (drv->vermeer_fast_slot &&
	    !read_tcs_reg(drv, drv->regs[RSC_DRV_STATUS], drv->vermeer_fast_slot))
		return true;
#endif

	/*
	 * If we made an active request on a RSC that does not have a
	 * dedicated TCS for active state use, then re-purposed wake TCSes
	 * should be checked for not busy, because we used wake TCSes for
	 * active requests in this case.
	 */
	if (!tcs->num_tcs)
		tcs = &drv->tcs[WAKE_TCS];

	max = tcs->offset + tcs->num_tcs;
	set = find_next_bit(drv->tcs_in_use, max, tcs->offset);

	return set < max;
}

/**
 * rpmh_rsc_write_next_wakeup() - Write next wakeup in CONTROL_TCS.
 * @drv: The controller
 *
 * Writes maximum wakeup cycles when called from suspend.
 * Writes earliest hrtimer wakeup when called from idle.
 */
void rpmh_rsc_write_next_wakeup(struct rsc_drv *drv)
{
	ktime_t now, wakeup;
	u64 wakeup_us, wakeup_cycles = ~0;
	u32 lo, hi;

	if (!drv->tcs[CONTROL_TCS].num_tcs || !drv->genpd_nb.notifier_call)
		return;

	/* Set highest time when system (timekeeping) is suspended */
	if (system_state == SYSTEM_SUSPEND)
		goto exit;

	/* Find the earliest hrtimer wakeup from online cpus */
	wakeup = dev_pm_genpd_get_next_hrtimer(drv->dev);

	/* Find the relative wakeup in kernel time scale */
	now = ktime_get();
	wakeup = ktime_sub(wakeup, now);
	wakeup_us = ktime_to_us(wakeup);

	/* Convert the wakeup to arch timer scale */
	wakeup_cycles = USECS_TO_CYCLES(wakeup_us);
	wakeup_cycles += arch_timer_read_counter();

exit:
	lo = wakeup_cycles & RSC_DRV_CTL_TCS_DATA_LO_MASK;
	hi = wakeup_cycles >> RSC_DRV_CTL_TCS_DATA_SIZE;
	hi &= RSC_DRV_CTL_TCS_DATA_HI_MASK;
	hi |= RSC_DRV_CTL_TCS_DATA_HI_VALID;

	writel_relaxed(lo, drv->base + RSC_DRV_CTL_TCS_DATA_LO);
	writel_relaxed(hi, drv->base + RSC_DRV_CTL_TCS_DATA_HI);
}

/**
 * rpmh_rsc_cpu_pm_callback() - Check if any of the AMCs are busy.
 * @nfb:    Pointer to the notifier block in struct rsc_drv.
 * @action: CPU_PM_ENTER, CPU_PM_ENTER_FAILED, or CPU_PM_EXIT.
 * @v:      Unused
 *
 * This function is given to cpu_pm_register_notifier so we can be informed
 * about when CPUs go down. When all CPUs go down we know no more active
 * transfers will be started so we write sleep/wake sets. This function gets
 * called from cpuidle code paths and also at system suspend time.
 *
 * If its last CPU going down and AMCs are not busy then writes cached sleep
 * and wake messages to TCSes. The firmware then takes care of triggering
 * them when entering deepest low power modes.
 *
 * Return: See cpu_pm_register_notifier()
 */
static int rpmh_rsc_cpu_pm_callback(struct notifier_block *nfb,
				    unsigned long action, void *v)
{
	struct rsc_drv *drv = container_of(nfb, struct rsc_drv, rsc_pm);
	int ret = NOTIFY_OK;
	int cpus_in_pm;

	switch (action) {
	case CPU_PM_ENTER:
		cpus_in_pm = atomic_inc_return(&drv->cpus_in_pm);
		/*
		 * NOTE: comments for num_online_cpus() point out that it's
		 * only a snapshot so we need to be careful. It should be OK
		 * for us to use, though.  It's important for us not to miss
		 * if we're the last CPU going down so it would only be a
		 * problem if a CPU went offline right after we did the check
		 * AND that CPU was not idle AND that CPU was the last non-idle
		 * CPU. That can't happen. CPUs would have to come out of idle
		 * before the CPU could go offline.
		 */
		if (cpus_in_pm < num_online_cpus())
			return NOTIFY_OK;
		break;
	case CPU_PM_ENTER_FAILED:
	case CPU_PM_EXIT:
		atomic_dec(&drv->cpus_in_pm);
		return NOTIFY_OK;
	default:
		return NOTIFY_DONE;
	}

	/*
	 * It's likely we're on the last CPU. Grab the drv->lock and write
	 * out the sleep/wake commands to RPMH hardware. Grabbing the lock
	 * means that if we race with another CPU coming up we are still
	 * guaranteed to be safe. If another CPU came up just after we checked
	 * and has grabbed the lock or started an active transfer then we'll
	 * notice we're busy and abort. If another CPU comes up after we start
	 * flushing it will be blocked from starting an active transfer until
	 * we're done flushing. If another CPU starts an active transfer after
	 * we release the lock we're still OK because we're no longer the last
	 * CPU.
	 */
	if (spin_trylock(&drv->lock)) {
		if (rpmh_rsc_ctrlr_is_busy(drv) || rpmh_flush(&drv->client, false))
			ret = NOTIFY_BAD;
		spin_unlock(&drv->lock);
	} else {
		/* Another CPU must be up */
		return NOTIFY_OK;
	}

	if (ret == NOTIFY_BAD) {
		/* Double-check if we're here because someone else is up */
		if (cpus_in_pm < num_online_cpus())
			ret = NOTIFY_OK;
		else
			/* We won't be called w/ CPU_PM_ENTER_FAILED */
			atomic_dec(&drv->cpus_in_pm);
	}

	return ret;
}

/**
 * rpmh_rsc_pd_callback() - Check if any of the AMCs are busy.
 * @nfb:    Pointer to the genpd notifier block in struct rsc_drv.
 * @action: GENPD_NOTIFY_PRE_OFF, GENPD_NOTIFY_OFF, GENPD_NOTIFY_PRE_ON or GENPD_NOTIFY_ON.
 * @v:      Unused
 *
 * This function is given to dev_pm_genpd_add_notifier() so we can be informed
 * about when cluster-pd is going down. When cluster go down we know no more active
 * transfers will be started so we write sleep/wake sets. This function gets
 * called from cpuidle code paths and also at system suspend time.
 *
 * If AMCs are not busy then writes cached sleep and wake messages to TCSes.
 * The firmware then takes care of triggering them when entering deepest low power modes.
 *
 * Return:
 * * NOTIFY_OK          - success
 * * NOTIFY_BAD         - failure
 */
static int rpmh_rsc_pd_callback(struct notifier_block *nfb,
				unsigned long action, void *v)
{
	struct rsc_drv *drv = container_of(nfb, struct rsc_drv, genpd_nb);

	/* genpd serializes the transitions. Preserve the busy veto before flush. */
	if (action == GENPD_NOTIFY_PRE_OFF) {
		bool busy, failed;

#ifdef CONFIG_XIAOMI_VERMEER
		unsigned long flags;

		/* Serialize the busy check and sleep/wake programming with claims. */
		if (!spin_trylock_irqsave(&drv->lock, flags))
			return NOTIFY_BAD;
#endif
		busy = rpmh_rsc_ctrlr_is_busy(drv);
		failed = busy || rpmh_flush(&drv->client, true);
#ifdef CONFIG_XIAOMI_VERMEER
		spin_unlock_irqrestore(&drv->lock, flags);
#endif
		if (failed) {
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
			if (pm_suspend_target_state == PM_SUSPEND_TO_IDLE)
				atomic_inc(busy ? &drv->vermeer_busy : &drv->vermeer_failed);
#endif
			return NOTIFY_BAD;
		}
	}
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	if (pm_suspend_target_state == PM_SUSPEND_TO_IDLE) {
		if (action == GENPD_NOTIFY_OFF)
			atomic_inc(&drv->vermeer_off);
		else if (action == GENPD_NOTIFY_ON) {
			atomic_inc(&drv->vermeer_on);
			vermeer_genpd_on(drv);
		}
	}
#endif
	return NOTIFY_OK;
}

static void rpmh_rsc_pd_detach(void *data)
{
	dev_pm_genpd_remove_notifier(data);
}

static int rpmh_rsc_pd_attach(struct rsc_drv *drv, struct device *dev)
{
	int ret;

	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	drv->genpd_nb.notifier_call = rpmh_rsc_pd_callback;
	ret = dev_pm_genpd_add_notifier(dev, &drv->genpd_nb);
	if (ret)
		return ret;

#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	if (of_machine_is_compatible("xiaomi,vermeer"))
		dev_info(dev, "K70RSCBind: drv=%u domain=%s\n", drv->id,
			 pd_to_genpd(dev->pm_domain)->name);
#endif
	return devm_add_action_or_reset(dev, rpmh_rsc_pd_detach, dev);
}

static void rpmh_rsc_cpu_pm_unregister(void *data)
{
	cpu_pm_unregister_notifier(data);
}

static int rpmh_probe_tcs_config(struct platform_device *pdev, struct rsc_drv *drv)
{
	struct tcs_type_config {
		u32 type;
		u32 n;
	} tcs_cfg[TCS_TYPE_NR] = { { 0 } };
	struct device_node *dn = pdev->dev.of_node;
	u32 config, max_tcs, ncpt, offset;
	int i, ret, n, st = 0;
	struct tcs_group *tcs;

	ret = of_property_read_u32(dn, "qcom,tcs-offset", &offset);
	if (ret)
		return ret;
	drv->tcs_base = drv->base + offset;

	config = readl_relaxed(drv->base + drv->regs[DRV_PRNT_CHLD_CONFIG]);

	max_tcs = config;
	max_tcs &= DRV_NUM_TCS_MASK << (DRV_NUM_TCS_SHIFT * drv->id);
	max_tcs = max_tcs >> (DRV_NUM_TCS_SHIFT * drv->id);

	ncpt = config & (DRV_NCPT_MASK << DRV_NCPT_SHIFT);
	ncpt = ncpt >> DRV_NCPT_SHIFT;

	n = of_property_count_u32_elems(dn, "qcom,tcs-config");
	if (n != 2 * TCS_TYPE_NR)
		return -EINVAL;

	for (i = 0; i < TCS_TYPE_NR; i++) {
		ret = of_property_read_u32_index(dn, "qcom,tcs-config",
						 i * 2, &tcs_cfg[i].type);
		if (ret)
			return ret;
		if (tcs_cfg[i].type >= TCS_TYPE_NR)
			return -EINVAL;

		ret = of_property_read_u32_index(dn, "qcom,tcs-config",
						 i * 2 + 1, &tcs_cfg[i].n);
		if (ret)
			return ret;
		if (tcs_cfg[i].n > MAX_TCS_PER_TYPE)
			return -EINVAL;
	}

	for (i = 0; i < TCS_TYPE_NR; i++) {
		tcs = &drv->tcs[tcs_cfg[i].type];
		if (tcs->drv)
			return -EINVAL;
		tcs->drv = drv;
		tcs->type = tcs_cfg[i].type;
		tcs->num_tcs = tcs_cfg[i].n;
		tcs->ncpt = ncpt;

		if (!tcs->num_tcs || tcs->type == CONTROL_TCS)
			continue;

		if (st + tcs->num_tcs > max_tcs ||
		    st + tcs->num_tcs >= BITS_PER_BYTE * sizeof(tcs->mask))
			return -EINVAL;

		tcs->mask = ((1 << tcs->num_tcs) - 1) << st;
		tcs->offset = st;
		st += tcs->num_tcs;
	}

	drv->num_tcs = st;
#ifdef CONFIG_QCOM_DCVS_FP
	if (of_machine_is_compatible("xiaomi,vermeer") && drv->id == 2 &&
	    st == 7 && max_tcs > st && ncpt >= 2 && offset == 0xd00 &&
	    !of_property_read_u32(dn, "xiaomi,fast-path-tcs", &config) && config == st)
		drv->vermeer_fast_slot = st;
#endif

	return 0;
}

static int rpmh_rsc_probe(struct platform_device *pdev)
{
	struct device_node *dn = pdev->dev.of_node;
	struct rsc_drv *drv;
	char drv_id[10] = {0};
	int ret, irq;
	u32 solver_config;
	u32 rsc_id;

	/*
	 * Even though RPMh doesn't directly use cmd-db, all of its children
	 * do. To avoid adding this check to our children we'll do it now.
	 */
	ret = cmd_db_ready();
	if (ret)
		return dev_err_probe(&pdev->dev, ret,
				     "Command DB not available\n");

	drv = devm_kzalloc(&pdev->dev, sizeof(*drv), GFP_KERNEL);
	if (!drv)
		return -ENOMEM;

	ret = of_property_read_u32(dn, "qcom,drv-id", &drv->id);
	if (ret)
		return ret;

	drv->name = of_get_property(dn, "label", NULL);
	if (!drv->name)
		drv->name = dev_name(&pdev->dev);

	snprintf(drv_id, ARRAY_SIZE(drv_id), "drv-%d", drv->id);
	drv->base = devm_platform_ioremap_resource_byname(pdev, drv_id);
	if (IS_ERR(drv->base))
		return PTR_ERR(drv->base);

	rsc_id = readl_relaxed(drv->base + RSC_DRV_ID);
	drv->ver.major = rsc_id & (MAJOR_VER_MASK << MAJOR_VER_SHIFT);
	drv->ver.major >>= MAJOR_VER_SHIFT;
	drv->ver.minor = rsc_id & (MINOR_VER_MASK << MINOR_VER_SHIFT);
	drv->ver.minor >>= MINOR_VER_SHIFT;

	if (drv->ver.major >= 3)
		drv->regs = rpmh_rsc_reg_offset_ver_3_0;
	else
		drv->regs = rpmh_rsc_reg_offset_ver_2_7;

	ret = rpmh_probe_tcs_config(pdev, drv);
	if (ret)
		return ret;

	spin_lock_init(&drv->lock);
	init_waitqueue_head(&drv->tcs_wait);
	bitmap_zero(drv->tcs_in_use, MAX_TCS_NR);

#ifdef CONFIG_XIAOMI_VERMEER
	ret = devm_work_autocancel(&pdev->dev, &drv->reap_work, rpmh_reap_work);
	if (ret)
		return ret;
	/* Devres shuts down the timer before cancelling queued work. */
	timer_setup(&drv->reap_timer, rpmh_check_stalled, TIMER_DEFERRABLE);
	ret = devm_add_action_or_reset(&pdev->dev, rpmh_stop_reap_timer, drv);
	if (ret)
		return ret;
	ret = vermeer_rpmh_pm_init(pdev, drv);
	if (ret)
		return ret;
#endif
	irq = platform_get_irq(pdev, drv->id);
	if (irq < 0)
		return irq;

	ret = devm_request_irq(&pdev->dev, irq, tcs_tx_done,
			       IRQF_TRIGGER_HIGH | IRQF_NO_SUSPEND,
			       drv->name, drv);
	if (ret)
		return ret;

	/*
	 * CPU PM/genpd notification are not required for controllers that support
	 * 'HW solver' mode where they can be in autonomous mode executing low
	 * power mode to power down.
	 */
	solver_config = readl_relaxed(drv->base + drv->regs[DRV_SOLVER_CONFIG]);
	solver_config &= DRV_HW_SOLVER_MASK << DRV_HW_SOLVER_SHIFT;
	solver_config = solver_config >> DRV_HW_SOLVER_SHIFT;
#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_RPMH)
	if (drv->id == 2 && of_machine_is_compatible("xiaomi,vermeer"))
		dev_info(&pdev->dev, "K70RSCMode: version=%u.%u solver=%u hw_channel=%d genpd=%d\n",
			 drv->ver.major, drv->ver.minor, solver_config,
			 of_property_present(dn, "qcom,hw-channel"),
			 !solver_config && !!pdev->dev.pm_domain);
#endif
	if (!solver_config) {
		if (pdev->dev.pm_domain) {
			ret = rpmh_rsc_pd_attach(drv, &pdev->dev);
			if (ret)
				return ret;
		} else {
			drv->rsc_pm.notifier_call = rpmh_rsc_cpu_pm_callback;
			ret = cpu_pm_register_notifier(&drv->rsc_pm);
			if (ret)
				return ret;

			ret = devm_add_action_or_reset(&pdev->dev,
						       rpmh_rsc_cpu_pm_unregister,
						       &drv->rsc_pm);
			if (ret)
				return ret;
		}
	}

	/* Enable the active TCS to send requests immediately */
	writel_relaxed(drv->tcs[ACTIVE_TCS].mask,
		       drv->tcs_base + drv->regs[RSC_DRV_IRQ_ENABLE]);

	spin_lock_init(&drv->client.cache_lock);
	INIT_LIST_HEAD(&drv->client.cache);
	INIT_LIST_HEAD(&drv->client.batch_cache);

	dev_set_drvdata(&pdev->dev, drv);
	drv->dev = &pdev->dev;
	dev_info(&pdev->dev, "K70RPMH: rsc probe solver=%u pm_domain=%d\n", solver_config, !!pdev->dev.pm_domain);
	{
		extern void k70_rpmh_register_ctrlr(struct rpmh_ctrlr *ctrlr);
		k70_rpmh_register_ctrlr(&drv->client);
	}

	return devm_of_platform_populate(&pdev->dev);
}

static const struct of_device_id rpmh_drv_match[] = {
	{ .compatible = "qcom,rpmh-rsc", },
	{ }
};
MODULE_DEVICE_TABLE(of, rpmh_drv_match);

static struct platform_driver rpmh_driver = {
	.probe = rpmh_rsc_probe,
	.driver = {
		  .name = "rpmh",
#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_PM_SLEEP)
		  .pm = &rpmh_reap_pm_ops,
#endif
		  .of_match_table = rpmh_drv_match,
		  .suppress_bind_attrs = true,
	},
};

static int __init rpmh_driver_init(void)
{
	return platform_driver_register(&rpmh_driver);
}
core_initcall(rpmh_driver_init);

MODULE_DESCRIPTION("Qualcomm Technologies, Inc. RPMh Driver");
MODULE_LICENSE("GPL v2");
