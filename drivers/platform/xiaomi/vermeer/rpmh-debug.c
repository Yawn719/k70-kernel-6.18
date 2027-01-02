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
#include <clocksource/arm_arch_timer.h>
#include <soc/qcom/cmd-db.h>
#include "../../../soc/qcom/rpmh-internal.h"
#include "rpmh-debug.h"

#define ctrlr_to_drv(ctrlr) container_of(ctrlr, struct rsc_drv, client)
extern void k70_cmd_db_addr_to_name(u32 addr, char out[9]);

static struct rpmh_ctrlr *k70_apps_ctrlr;
static u32 vermeer_mc_addr;
static atomic_t *flush_count;

enum { ARC_CX, ARC_MX, ARC_EBI, ARC_XO, ARC_COUNT };
static u32 arc_addr[ARC_COUNT];
static const char * const fabric_names[] = { "CN0", "SH0", "SN0", "MC0", "MC4", "SH5" };
/* Preserve K70Extra accounting for the DCVS commands. */
enum { FIRST_DCVS_FABRIC = 4 };
static u32 fabric_addr[ARRAY_SIZE(fabric_names)];
struct fabric_vote {
	u32 data, count, order;
	int tcs, slot;
};
/* Keep raw commands until resume. Duplicate addresses need separate slots. */
struct extra_cmd {
	u32 addr, data, order;
	int tcs, slot;
};

struct fabric_snapshot {
	struct extra_cmd sleep[12], wake[12];
	u32 wake_count, sleep_count;
	u32 writes, sleep_writes, other_nonzero;
	struct fabric_vote votes[ARRAY_SIZE(fabric_names)][2];
};
static struct fabric_snapshot programmed_votes;

/* Apps cache_lock serializes invalidate, slot writes and suspend snapshot. */
void vermeer_record_tcs(struct rsc_drv *drv, const struct tcs_request *msg,
			int tcs, int slot)
{
	unsigned int i, j;

	if (&drv->client != k70_apps_ctrlr)
		return;
	for (i = 0; i < msg->num_cmds; i++) {
		/* Host programming order, independent of firmware execution. */
		programmed_votes.writes++;
		if (msg->state == RPMH_SLEEP_STATE)
			programmed_votes.sleep_writes++;
		for (j = 0; j < ARRAY_SIZE(fabric_names); j++) {
			struct fabric_vote *v;

			if (!fabric_addr[j] || fabric_addr[j] != msg->cmds[i].addr)
				continue;
			v = &programmed_votes.votes[j][msg->state == RPMH_WAKE_ONLY_STATE];
			v->order = programmed_votes.writes;
			v->count++;
			v->data = msg->cmds[i].data;
			v->tcs = tcs;
			v->slot = slot + i;
			break;
		}
		if (j < FIRST_DCVS_FABRIC)
			continue;
		if (msg->state == RPMH_SLEEP_STATE) {
			unsigned int n = programmed_votes.sleep_count++;

			if (msg->cmds[i].data)
				programmed_votes.other_nonzero++;

			if (n < ARRAY_SIZE(programmed_votes.sleep))
				programmed_votes.sleep[n] = (struct extra_cmd) {
					msg->cmds[i].addr, msg->cmds[i].data,
					programmed_votes.writes, tcs, slot + i
				};
		} else if (msg->state == RPMH_WAKE_ONLY_STATE) {
			unsigned int n = programmed_votes.wake_count++;

			if (n < ARRAY_SIZE(programmed_votes.wake))
				programmed_votes.wake[n] = (struct extra_cmd) {
					msg->cmds[i].addr, msg->cmds[i].data,
					programmed_votes.writes, tcs, slot + i
				};
		}
	}
}

static struct vermeer_tcs_status {
	struct fabric_snapshot fabric;
	struct {
		u32 sleep, wake;
		bool seen, valid;
		struct vermeer_arc_source source;
	} arc[ARC_COUNT];
	int result;
	bool dirty, drop, rewritten, fault;
	bool addr, automatic, m3, window, programmed, handoff, fast_idle;
	unsigned int tagged;
} last_tcs;

/* APPS uses genpd and a single channel. CHN_TCS_COMPLETE is a
 * channel-switch handshake and cannot verify this sleep sequence.
 */
struct vermeer_slot_set {
	struct vermeer_slot values[ARRAY_SIZE(fabric_names)][2];
};
static struct vermeer_slot_set sleep_entry, machine_exit;
static u64 entry_tick, flush_tick, exit_tick;
static int entry_seq, exit_seq;
static bool machine_open;

/* cache_lock protects the retry history. Drain only from the PM reporter. */
struct vermeer_psci_sample {
	u64 begin, end;
	u32 state, valid, issued, complete;
	unsigned int cpu;
	int seq;
};

struct vermeer_flush {
	struct vermeer_banks before, after;
	struct vermeer_slot xo[2];
	u32 xo_valid, xo_issued, xo_complete;
	bool banks_valid, banks_on;
	struct vermeer_psci_sample sample;
	u64 on_tick;
	u32 solver, solver_on, on_valid, on_issued, on_complete;
	u64 tick, done;
	int seq, base, result;
	u32 status;
	bool dirty, open, from_pd;
	unsigned int cpu;
};
static struct vermeer_flush retries[8];
static unsigned int retry_head, retry_count;

static void vermeer_sample_set(struct rpmh_ctrlr *ctrlr, struct vermeer_slot_set *set)
{
	unsigned int i, j;

	memset(set, 0, sizeof(*set));
	if (last_tcs.result || !vermeer_mc_addr)
		return;
	for (i = 0; i < ARRAY_SIZE(fabric_names); i++) {
		for (j = 0; j < 2; j++) {
			const struct fabric_vote *vote = &last_tcs.fabric.votes[i][j];
			struct vermeer_slot *sample = &set->values[i][j];

			if (vote->count != 1)
				continue;
			vermeer_read_slot(ctrlr_to_drv(ctrlr), j, vote->tcs, vote->slot, sample);
			sample->matched = sample->sampled && sample->enabled &&
					  sample->addr == fabric_addr[i] && sample->data == vote->data;
		}
	}
}

/* Only rising bits on an unchanged command can give fresh evidence.
 * Missing or sticky bits cannot establish whether firmware ran the TCS.
 */
static bool vermeer_same_command(const struct vermeer_slot *a,
				 const struct vermeer_slot *b)
{
	return a->matched && b->matched && a->msgid == b->msgid &&
	       a->addr == b->addr && a->data == b->data;
}

/* XO is an ARC command, outside the BCM edge masks. Match the recorded
 * address and payload at both ends of the same genpd transaction.
 */
static void vermeer_xo_edge(struct rsc_drv *drv, struct vermeer_flush *f, bool on)
{
	const struct fabric_snapshot *v = &last_tcs.fabric;
	unsigned int i, j;

	if (!arc_addr[ARC_XO])
		return;
	for (i = 0; i < 2; i++) {
		const struct extra_cmd *cmd = i ? v->wake : v->sleep;
		unsigned int n = i ? v->wake_count : v->sleep_count;
		const struct extra_cmd *xo = NULL;
		struct vermeer_slot slot = {};
		u32 rising;

		if (n > ARRAY_SIZE(v->sleep))
			continue;
		for (j = 0; j < n; j++) {
			if (cmd[j].addr != arc_addr[ARC_XO])
				continue;
			if (xo)
				break;
			xo = &cmd[j];
		}
		if (!xo || j != n)
			continue;
		vermeer_read_slot(drv, i, xo->tcs, xo->slot, &slot);
		slot.matched = slot.sampled && slot.enabled &&
			       slot.addr == xo->addr && slot.data == xo->data;
		if (!on) {
			f->xo[i] = slot;
			continue;
		}
		if (!vermeer_same_command(&f->xo[i], &slot))
			continue;
		f->xo_valid |= BIT(i);
		rising = slot.status & ~f->xo[i].status;
		if (rising & CMD_STATUS_ISSUED)
			f->xo_issued |= BIT(i);
		if (rising & CMD_STATUS_COMPL)
			f->xo_complete |= BIT(i);
	}
}

/* Sample before genpd resume can reuse sleep/wake slots. Never wait on
 * a competing flush. Bits 2*i and 2*i+1 are sleep/wake for fabric_names[i].
 */
static struct vermeer_psci_sample psci_edge;

static void vermeer_compare_slots(struct rpmh_ctrlr *ctrlr, struct vermeer_psci_sample *edge)
{
	unsigned int i, j;

	for (i = 0; i < ARRAY_SIZE(fabric_names); i++) {
		for (j = 0; j < 2; j++) {
			const struct vermeer_slot *a = &sleep_entry.values[i][j];
			const struct fabric_vote *v = &last_tcs.fabric.votes[i][j];
			struct vermeer_slot b = {};
			u32 bit = BIT(2 * i + j);

			if (!a->matched)
				continue;
			vermeer_read_slot(ctrlr_to_drv(ctrlr), j, v->tcs, v->slot, &b);
			b.matched = b.sampled && b.enabled;
			if (!vermeer_same_command(a, &b))
				continue;
			edge->valid |= bit;
			if (b.status & ~a->status & CMD_STATUS_ISSUED)
				edge->issued |= bit;
			if (b.status & ~a->status & CMD_STATUS_COMPL)
				edge->complete |= bit;
		}
	}
}

/* A sibling may resume genpd before the last CPU runs the PSCI exit
 * tracepoint. Capture the first ON for each flush, including retries.
 * Never block the notifier on cache_lock or clear hardware status.
 */
void vermeer_genpd_on(struct rsc_drv *drv)
{
	struct rpmh_ctrlr *ctrlr = &drv->client;
	struct vermeer_psci_sample edge = {};
	struct vermeer_flush *f;
	unsigned long flags;

	if (ctrlr != READ_ONCE(k70_apps_ctrlr) ||
	    !spin_trylock_irqsave(&ctrlr->cache_lock, flags))
		return;
	if (!retry_count || !machine_open)
		goto out;
	f = &retries[(retry_head - 1) % ARRAY_SIZE(retries)];
	if (!f->from_pd || !f->open || f->result || f->on_tick ||
	    f->seq != atomic_read(flush_count) || f->tick < entry_tick)
		goto out;
	f->on_tick = arch_timer_read_counter();
	f->solver_on = vermeer_solver_config(drv);
	if (f->banks_valid) {
		f->banks_on = vermeer_read_banks(drv, &f->after);
		vermeer_xo_edge(drv, f, true);
	}
	vermeer_compare_slots(ctrlr, &edge);
	f->on_valid = edge.valid;
	f->on_issued = edge.issued;
	f->on_complete = edge.complete;
out:
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
}

void vermeer_psci_return(unsigned int cpu, u32 state, u64 begin, u64 end)
{
	struct rpmh_ctrlr *ctrlr = READ_ONCE(k70_apps_ctrlr);
	struct vermeer_psci_sample edge = {
		.cpu = cpu, .state = state, .begin = begin, .end = end,
	};
	unsigned long flags;

	if (!ctrlr || !vermeer_mc_addr || !spin_trylock_irqsave(&ctrlr->cache_lock, flags))
		return;
	edge.seq = atomic_read(flush_count);
	if (!machine_open || entry_seq == edge.seq || last_tcs.result ||
	    flush_tick < entry_tick || begin < flush_tick || end < begin ||
	    edge.seq == psci_edge.seq)
		goto out;

	vermeer_compare_slots(ctrlr, &edge);
	psci_edge = edge;
	if (retry_count) {
		struct vermeer_flush *f = &retries[(retry_head - 1) % ARRAY_SIZE(retries)];

		if (f->seq == edge.seq)
			f->sample = edge;
	}
out:
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
}

/* Snapshot before logging. A reused status bit cannot date a transaction. */
static noinline void vermeer_report_slots(struct rpmh_ctrlr *ctrlr, int seq)
{
	/* Keep the three PM_POST_SUSPEND snapshots off the kernel stack. */
	static struct vermeer_slot_set before, after, edge;
	static struct vermeer_flush log[ARRAY_SIZE(retries)];
	struct vermeer_psci_sample psci;
	unsigned int count, lost;
	u64 start, flush, end, post;
	bool paired;
	unsigned long flags;
	unsigned int i, j;

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	if (seq != atomic_read(flush_count)) {
		spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
		return;
	}
	psci = psci_edge;
	before = sleep_entry;
	edge = machine_exit;
	start = entry_tick;
	flush = flush_tick;
	end = exit_tick;
	paired = seq == exit_seq && end >= flush && flush >= start && start;
	vermeer_sample_set(ctrlr, &after);
	post = arch_timer_read_counter();
	count = min_t(unsigned int, retry_count, ARRAY_SIZE(log));
	lost = retry_count - count;
	for (i = 0; i < count; i++)
		log[i] = retries[(retry_head - count + i) % ARRAY_SIZE(log)];
	retry_count = 0;
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
	for (i = 0; i < count; i++)
		pr_info("K70Retry: report=%d seq=%d base=%d open=%d dirty=%d ret=%d tick=%llu done=%llu status=%#x lost=%u source=%s cpu=%u dev=%s\n",
			seq, log[i].seq, log[i].base, log[i].open, log[i].dirty,
			log[i].result, log[i].tick, log[i].done, log[i].status, i ? 0 : lost,
			log[i].from_pd ? "genpd" : "cpu_pm", log[i].cpu,
			dev_name(ctrlr_to_drv(ctrlr)->dev));
	for (i = 0; i < count; i++) {
		const struct vermeer_psci_sample *p = &log[i].sample;

		if (log[i].banks_valid) {
			const struct vermeer_banks *a = &log[i].before;
			const struct vermeer_banks *b = &log[i].after;

			if (log[i].banks_on)
				pr_info("K70XOEdge: seq=%d valid=%#x issued=%#x complete=%#x\n",
					log[i].seq, log[i].xo_valid, log[i].xo_issued,
					log[i].xo_complete);
			pr_info("K70Banks: seq=%d on=%d expected=%#x/%#x pre=%#x/%#x post=%#x/%#x busy=%#x/%#x\n",
				log[i].seq, log[i].banks_on, a->expected[0], a->expected[1],
				a->enabled[0], a->enabled[1], b->enabled[0], b->enabled[1],
				a->busy, b->busy);
		}
		if (log[i].on_tick)
			pr_info("K70RSCOn: seq=%d flush=%llu on=%llu solver_cfg=%#x/%#x valid=%#x issued=%#x complete=%#x\n",
				log[i].seq, log[i].tick, log[i].on_tick, log[i].solver,
				log[i].solver_on, log[i].on_valid, log[i].on_issued,
				log[i].on_complete);
		if (p->begin)
			pr_info("K70PSCIRetry: seq=%d cpu=%u state=%#x begin=%llu end=%llu valid=%#x issued=%#x complete=%#x\n",
				p->seq, p->cpu, p->state, p->begin, p->end,
				p->valid, p->issued, p->complete);
	}
	pr_info("K70TCSClock: seq=%d paired=%d entry=%llu flush=%llu exit=%llu post=%llu\n",
		seq, paired, start, flush, end, post);
	if (paired && psci.seq == seq && psci.begin >= flush && psci.end <= end)
		pr_info("K70PSCI: seq=%d cpu=%u state=%#x begin=%llu end=%llu valid=%#x issued=%#x complete=%#x\n",
			seq, psci.cpu, psci.state, psci.begin, psci.end, psci.valid,
			psci.issued, psci.complete);
	for (i = 0; i < ARRAY_SIZE(fabric_names); i++) {
		for (j = 0; j < 2; j++) {
			const struct vermeer_slot *a = &before.values[i][j];
			const struct vermeer_slot *b = &after.values[i][j];
			const struct vermeer_slot *e = &edge.values[i][j];
			bool first = paired && vermeer_same_command(a, e);
			bool second = paired && vermeer_same_command(e, b);
			u32 early = first ? e->status & ~a->status : 0;
			u32 late = second ? b->status & ~e->status : 0;

			pr_info("K70TCSExec: seq=%d bcm=%s wake=%u valid=%d/%d issued_new=%d/%d complete_new=%d/%d\n",
				seq, fabric_names[i], j, first, second,
				!!(early & CMD_STATUS_ISSUED), !!(late & CMD_STATUS_ISSUED),
				!!(early & CMD_STATUS_COMPL), !!(late & CMD_STATUS_COMPL));
			if (!a->sampled || !b->sampled)
				continue;
			if (paired && e->sampled && !strcmp(fabric_names[i], "MC0"))
				pr_info("K70RSCExec: seq=%d wake=%u ctl=%#x/%#x/%#x wait=%#x/%#x/%#x msg=%#x/%#x/%#x\n",
					seq, j, a->control, e->control, b->control,
					a->wait_mask, e->wait_mask, b->wait_mask,
					a->msgid, e->msgid, b->msgid);
			if (paired && e->sampled)
				pr_info("K70RSCState: seq=%d bcm=%s wake=%u raw=%#x/%#x/%#x cmd=%#x/%#x/%#x\n",
					seq, fabric_names[i], j, a->rsc, e->rsc, b->rsc,
					a->status, e->status, b->status);
			if (paired && e->sampled)
				pr_info("K70SlotExit: seq=%d bcm=%s wake=%u enabled=%d addr=%#x data=%#x status=%#x\n",
					seq, fabric_names[i], j, e->enabled, e->addr, e->data, e->status);
			pr_info("K70Slot: seq=%d bcm=%s wake=%u enabled=%d/%d expected=%#x addr=%#x/%#x data=%#x/%#x status=%#x/%#x\n",
				seq, fabric_names[i], j, a->enabled, b->enabled, fabric_addr[i],
				a->addr, b->addr, a->data, b->data, a->status, b->status);
		}
	}
}

static void vermeer_dump_extra(const struct fabric_snapshot *f, int seq)
{
	unsigned int i, j;

	if (f->sleep_count > ARRAY_SIZE(f->sleep) || f->wake_count > ARRAY_SIZE(f->wake))
		pr_info("K70ExtraOverflow: seq=%d sleep=%u wake=%u\n",
			seq, f->sleep_count, f->wake_count);
	for (i = 0; i < min_t(u32, f->sleep_count, ARRAY_SIZE(f->sleep)); i++) {
		const struct extra_cmd *s = &f->sleep[i];
		struct extra_cmd w = {};
		unsigned int matches = 0;
		char name[9];
		const char *kind;

		for (j = 0; j < min_t(u32, f->wake_count, ARRAY_SIZE(f->wake)); j++) {
			if (f->wake[j].addr == s->addr) {
				w = f->wake[j];
				matches++;
			}
		}
		k70_cmd_db_addr_to_name(s->addr, name);
		switch ((s->addr >> 16) & 7) {
		case CMD_DB_HW_BCM:
			kind = "BCM";
			break;
		case CMD_DB_HW_ARC:
			kind = "ARC";
			break;
		case CMD_DB_HW_VRM:
			kind = "VRM";
			break;
		default:
			kind = "unknown";
		}
		pr_info("K70Extra: seq=%d name=%s addr=%#x kind=%s sleep=%#x order=%u at=%d/%d wake=%#x order=%u at=%d/%d matches=%u\n",
			seq, name, s->addr, kind, s->data, s->order, s->tcs, s->slot,
			w.data, w.order, w.tcs, w.slot, matches);
	}
}

/* Only the serialized PM_POST_SUSPEND notifier consumes this copy. */
static struct vermeer_tcs_status tcs;

void vermeer_tcs_window(struct rpmh_ctrlr *ctrlr, bool entering)
{
	/* No QMP or printing here. Pair only a fresh flush within this retry. */
	if (entering) {
		entry_tick = arch_timer_read_counter();
		entry_seq = atomic_read(flush_count);
		exit_seq = -1;
		exit_tick = 0;
		machine_open = true;
	} else if (machine_open) {
		int seq = atomic_read(flush_count);

		machine_open = false;
		if (entry_seq != seq && !last_tcs.result) {
			exit_tick = arch_timer_read_counter();
			vermeer_sample_set(ctrlr, &machine_exit);
			exit_seq = seq;
			retries[(retry_head - 1) % ARRAY_SIZE(retries)].done = exit_tick;
		}
	}
}

void vermeer_tcs_init(struct rpmh_ctrlr *ctrlr, u32 mc, u32 xo, atomic_t *count)
{
	vermeer_mc_addr = mc;
	flush_count = count;
	if (vermeer_mc_addr) {
		unsigned int i;

		for (i = 0; i < ARRAY_SIZE(fabric_names); i++)
			fabric_addr[i] = cmd_db_read_addr(fabric_names[i]);
		arc_addr[ARC_CX] = cmd_db_read_addr("cx.lvl");
		arc_addr[ARC_MX] = cmd_db_read_addr("mx.lvl");
		arc_addr[ARC_EBI] = cmd_db_read_addr("ebi.lvl");
		arc_addr[ARC_XO] = xo;
	}
	WRITE_ONCE(k70_apps_ctrlr, ctrlr);
}

void vermeer_tcs_arc(u32 addr, u32 sleep, u32 wake, bool valid,
		     const struct vermeer_arc_source *source)
{
	int i;

	for (i = 0; i < ARC_COUNT; i++) {
		if (!arc_addr[i] || addr != arc_addr[i])
			continue;
		last_tcs.arc[i].seen = true;
		last_tcs.arc[i].source = *source;
		last_tcs.arc[i].sleep = sleep;
		last_tcs.arc[i].wake = wake;
		last_tcs.arc[i].valid = valid;
	}
}

void vermeer_tcs_tag(void)
{
	last_tcs.tagged++;
}

void vermeer_tcs_snapshot(void)
{
	tcs = last_tcs;
}

void vermeer_tcs_report(struct rpmh_ctrlr *ctrlr, int scnt)
{
	vermeer_report_slots(ctrlr, scnt);
	pr_info("K70TCS: seq=%d dirty=%d ret=%d mc_drop=%d mc_rewritten=%d mc_fault=%d\n",
		scnt, tcs.dirty, tcs.result, tcs.drop, tcs.rewritten, tcs.fault);
	pr_info("K70RSC: seq=%d id=%d dev=%s mc_addr=%#x\n",
		scnt, ctrlr_to_drv(ctrlr)->id, dev_name(ctrlr_to_drv(ctrlr)->dev),
		vermeer_mc_addr);
	for (int i = 0; i < ARC_COUNT; i++) {
		static const char * const names[] = { "cx", "mx", "ebi", "xo" };

		const struct vermeer_arc_source *src = &tcs.arc[i].source;
		const struct fabric_snapshot *f = &tcs.fabric;
		unsigned int ns = 0, nw = 0, j;
		const char *pair;

		if (!tcs.arc[i].seen)
			pair = "absent";
		else if (tcs.arc[i].sleep == UINT_MAX || tcs.arc[i].wake == UINT_MAX)
			pair = "partial";
		else
			pair = tcs.arc[i].valid ? "transition" : "equal";
		for (j = 0; j < min_t(u32, f->sleep_count, ARRAY_SIZE(f->sleep)); j++)
			ns += f->sleep[j].addr == arc_addr[i];
		for (j = 0; j < min_t(u32, f->wake_count, ARRAY_SIZE(f->wake)); j++)
			nw += f->wake[j].addr == arc_addr[i];
		pr_info("K70ARCSource: seq=%d rail=%s addr=%#x pair=%s sleep=%s/%u wake=%s/%u active=%d slots=%u/%u overflow=%d\n",
			scnt, names[i], arc_addr[i], pair, src->sleep, src->sleep_updates,
			src->wake, src->wake_updates, src->active, ns, nw,
			f->sleep_count > ARRAY_SIZE(f->sleep) || f->wake_count > ARRAY_SIZE(f->wake));

		pr_info("K70ARC: seq=%d rail=%s addr=%d seen=%d sleep=%#x wake=%#x valid=%d\n",
			scnt, names[i], !!arc_addr[i], tcs.arc[i].seen,
			tcs.arc[i].sleep, tcs.arc[i].wake, tcs.arc[i].valid);
	}
	for (unsigned int n = 0; n < ARRAY_SIZE(fabric_names); n++) {
		const struct fabric_vote *v = tcs.fabric.votes[n];

		pr_info("K70Vote: seq=%d bcm=%s addr=%d sleep=%#x n=%u at=%d/%d wake=%#x n=%u at=%d/%d ret=%d\n",
			scnt, fabric_names[n], !!fabric_addr[n],
			v[0].data, v[0].count, v[0].tcs, v[0].slot,
			v[1].data, v[1].count, v[1].tcs, v[1].slot, tcs.result);
	}
	pr_info("K70Order: seq=%d rewrite=%d writes=%u sleep=%u other_nonzero=%u extra_total=%u CN=%u/%u SH=%u/%u SN=%u/%u MC=%u/%u\n",
		scnt, tcs.rewritten, tcs.fabric.writes, tcs.fabric.sleep_writes,
		tcs.fabric.other_nonzero, tcs.fabric.sleep_count,
		tcs.fabric.votes[0][0].order, tcs.fabric.votes[0][1].order,
		tcs.fabric.votes[1][0].order, tcs.fabric.votes[1][1].order,
		tcs.fabric.votes[2][0].order, tcs.fabric.votes[2][1].order,
		tcs.fabric.votes[3][0].order, tcs.fabric.votes[3][1].order);
	vermeer_dump_extra(&tcs.fabric, scnt);
	pr_info("K70FastMC: seq=%d handoff=%d idle=%d\n",
		scnt, tcs.handoff, tcs.fast_idle);
	pr_info("K70MC0: seq=%d addr=%d auto=%d idle_m3=%d window=%d programmed=%d tagged=%u\n",
		scnt, tcs.addr, tcs.automatic, tcs.m3, tcs.window,
		tcs.programmed, tcs.tagged);
}

void vermeer_tcs_reset(void)
{
	memset(&programmed_votes, 0, sizeof(programmed_votes));
}

void vermeer_tcs_flush(struct rpmh_ctrlr *ctrlr, const struct vermeer_mc_state *mc,
		       const struct vermeer_banks *banks, bool banks_valid, bool from_pd)
{
	last_tcs = (struct vermeer_tcs_status) {
		.fabric = programmed_votes,
		.result = mc->result, .dirty = mc->dirty, .drop = mc->drop,
		.rewritten = mc->rewritten, .fault = mc->fault,
		.addr = !!vermeer_mc_addr, .automatic = mc->automatic,
		.handoff = mc->handoff, .fast_idle = mc->fast_idle,
		.m3 = mc->m3, .window = mc->window, .programmed = mc->programmed,
	};
	vermeer_sample_set(ctrlr, &sleep_entry);
	flush_tick = arch_timer_read_counter();
	{
		struct vermeer_flush *f = &retries[retry_head++ % ARRAY_SIZE(retries)];
		unsigned int n;

		*f = (struct vermeer_flush) {
			.before = *banks, .banks_valid = banks_valid,
			.solver = vermeer_solver_config(ctrlr_to_drv(ctrlr)),
			.tick = flush_tick, .seq = atomic_read(flush_count),
			.base = entry_seq, .open = machine_open,
			.from_pd = from_pd, .cpu = raw_smp_processor_id(),
			.dirty = mc->dirty, .result = mc->result,
		};
		if (banks_valid && !mc->result)
			vermeer_xo_edge(ctrlr_to_drv(ctrlr), f, false);
		for (n = 0; n < ARRAY_SIZE(fabric_names); n++)
			f->status |= sleep_entry.values[n][0].status;
		retry_count++;
	}
}
