/* SPDX-License-Identifier: GPL-2.0 */
#ifndef VERMEER_RPMH_DEBUG_H
#define VERMEER_RPMH_DEBUG_H

struct vermeer_arc_source {
	char sleep[64], wake[64];
	u32 sleep_updates, wake_updates;
	bool active;
};

struct vermeer_mc_state {
	int result;
	bool dirty, drop, rewritten, fault, automatic, m3;
	bool window, programmed, handoff, fast_idle;
};

void vermeer_tcs_window(struct rpmh_ctrlr *ctrlr, bool entering);
void vermeer_tcs_init(struct rpmh_ctrlr *ctrlr, u32 mc, u32 xo, atomic_t *count);
void vermeer_tcs_arc(u32 addr, u32 sleep, u32 wake, bool valid,
		     const struct vermeer_arc_source *source);
void vermeer_tcs_tag(void);
void vermeer_tcs_snapshot(void);
void vermeer_tcs_report(struct rpmh_ctrlr *ctrlr, int scnt);
void vermeer_tcs_reset(void);
void vermeer_tcs_flush(struct rpmh_ctrlr *ctrlr, const struct vermeer_mc_state *mc,
		       const struct vermeer_banks *banks, bool banks_valid, bool from_pd);

#endif
