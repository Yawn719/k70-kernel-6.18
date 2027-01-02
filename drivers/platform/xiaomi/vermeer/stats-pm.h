/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VERMEER_STATS_PM_H
#define VERMEER_STATS_PM_H

#include <linux/notifier.h>

struct device;
struct vermeer_stats_pm {
	struct notifier_block nb;
	struct device *dev;
	void (*log)(struct device *dev, const char *tag);
	bool *lpass_auto;
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	struct vermeer_votes *votes;
	struct mutex *freq_lock;
#endif
};

int vermeer_stats_register(struct vermeer_stats_pm *pm);
void vermeer_stats_unregister(struct vermeer_stats_pm *pm);

struct vermeer_pd_state {
	struct generic_pm_domain *domain;
	const char *resource;
	unsigned int corner, active_corner;
	bool enabled, active_only;
};

struct mutex;
size_t vermeer_pd_count(void);
bool vermeer_pd_read(size_t index, struct vermeer_pd_state *state);
void vermeer_pd_report(const char *phase, struct mutex *lock);
void vermeer_arc_input(const char *resource, const char *writer, const char *peer,
		       bool synced, unsigned int active, unsigned int sleep,
		       unsigned int peer_active, unsigned int peer_sleep);
void k70_rpmhpd_snap_active(char *buf, size_t sz);
void k70_dump_rpmh_sleep_votes(void);

#endif
