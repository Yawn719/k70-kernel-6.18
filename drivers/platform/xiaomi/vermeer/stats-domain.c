// SPDX-License-Identifier: GPL-2.0
/* Copyright (c) 2018, The Linux Foundation. All rights reserved. */

#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/pm_domain.h>

#include "stats-pm.h"

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_STATS)
/* Last aggregation inputs, protected by rpmhpd_lock. The two peers
 * share a device name at the RPMh layer. These are requests only.
 */
static struct vermeer_arc_input {
	const char *resource;
	const char *writer;
	const char *peer;
	unsigned int active, sleep, peer_active, peer_sleep;
	bool synced;
} arc_inputs[] = {
	{ .resource = "cx.lvl" },
	{ .resource = "mx.lvl" },
	{ .resource = "ebi.lvl" },
};

void vermeer_arc_input(const char *resource, const char *writer, const char *peer,
		       bool synced, unsigned int active, unsigned int sleep,
		       unsigned int peer_active, unsigned int peer_sleep)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(arc_inputs); i++) {
		struct vermeer_arc_input *input = &arc_inputs[i];

		if (strcmp(resource, input->resource))
			continue;
		input->writer = writer;
		input->peer = peer;
		input->active = active;
		input->sleep = sleep;
		input->peer_active = peer_active;
		input->peer_sleep = peer_sleep;
		input->synced = synced;
		break;
	}
}

/* Snapshot each parent separately, never under rpmhpd_lock. Child status is
 * advisory: taking the child lock here would reverse the genpd lock order.
 */
static void vermeer_pd_links(struct generic_pm_domain *pd, const char *phase)
{
	struct gpd_link *link;
	struct pm_domain_data *data;
	char buf[480] = {};
	unsigned int n = 0, children = 0, devices = 0;
	int refs;

	if (pd->flags & (GENPD_FLAG_CPU_DOMAIN | GENPD_FLAG_IRQ_SAFE) ||
	    !mutex_trylock(&pd->mlock)) {
		pr_info("K70Links: phase=%s parent=%s unavailable\n", phase, pd->name);
		return;
	}
	refs = atomic_read(&pd->sd_count);
	list_for_each_entry(link, &pd->parent_links, parent_node) {
		children++;
		n += scnprintf(buf + n, sizeof(buf) - n, " child=%s/on:%d/refs:%d",
			       link->child->name, READ_ONCE(link->child->status) == GENPD_STATE_ON,
			       atomic_read(&link->child->sd_count));
	}
	list_for_each_entry(data, &pd->dev_list, list_node) {
		devices++;
		n += scnprintf(buf + n, sizeof(buf) - n, " dev=%s/rpm:%d/use:%d",
			       dev_name(data->dev), READ_ONCE(data->dev->power.runtime_status),
			       atomic_read(&data->dev->power.usage_count));
	}
	mutex_unlock(&pd->mlock);
	pr_info("K70Links: phase=%s parent=%s refs=%d children=%u devices=%u full=%d%s\n",
		phase, pd->name, refs, children, devices, n == sizeof(buf) - 1, buf);
}

static bool tracked_rail(const char *resource)
{
	return !strcmp(resource, "cx.lvl") || !strcmp(resource, "mx.lvl") ||
	       !strcmp(resource, "ebi.lvl");
}

void vermeer_pd_report(const char *phase, struct mutex *lock)
{
	size_t count = vermeer_pd_count();
	struct vermeer_arc_input inputs[ARRAY_SIZE(arc_inputs)];
	char buf[512];
	int pos = 0;
	size_t i;

	if (!count)
		return;
	mutex_lock(lock);
	for (i = 0; i < count; i++) {
		struct vermeer_pd_state state;

		if (!vermeer_pd_read(i, &state) ||
		    (!state.enabled && !tracked_rail(state.resource)))
			continue;
		pos += scnprintf(buf + pos, sizeof(buf) - pos, " %s=%d/%u/%u/%d",
				 state.domain->name, state.enabled, state.corner,
				 state.active_corner, atomic_read(&state.domain->sd_count));
	}
	memcpy(inputs, arc_inputs, sizeof(inputs));
	mutex_unlock(lock);
	for (i = 0; i < ARRAY_SIZE(inputs); i++) {
		const struct vermeer_arc_input *in = &inputs[i];

		if (in->writer)
			pr_info("K70ARCInput: phase=%s rail=%s writer=%s active=%u sleep_input=%u peer=%s peer_active=%u peer_sleep=%u synced=%d\n",
				phase, in->resource, in->writer, in->active, in->sleep,
				in->peer, in->peer_active, in->peer_sleep, in->synced);
	}
	pr_info("K70Domain: phase=%s full=%d%s\n", phase,
		pos == sizeof(buf) - 1, pos ? buf : " none");
	for (i = 0; i < count; i++) {
		struct vermeer_pd_state state;

		if (vermeer_pd_read(i, &state) &&
		    (tracked_rail(state.resource) || !strcmp(state.resource, "mmcx.lvl")))
			vermeer_pd_links(state.domain, phase);
	}
}
#endif

void k70_rpmhpd_snap_active(char *buf, size_t sz)
{
	size_t count = vermeer_pd_count();
	int pos = 0;
	size_t i;

	buf[0] = '\0';
	if (!count) {
		scnprintf(buf, sz, "none");
		return;
	}
	for (i = 0; i < count; i++) {
		struct vermeer_pd_state state;
		struct gpd_link *link;
		struct pm_domain_data *pdd;

		if (!vermeer_pd_read(i, &state) || state.active_only)
			continue;
		if (!state.enabled && state.domain->status != GENPD_STATE_ON)
			continue;
		pos += scnprintf(buf + pos, sz - pos, "%s(en=%d,c=%u/%u,st=%d,sd=%d",
				 state.domain->name, state.enabled, state.corner,
				 state.active_corner, state.domain->status,
				 atomic_read(&state.domain->sd_count));
		list_for_each_entry(link, &state.domain->parent_links, parent_node) {
			if (link->child && link->child->status == GENPD_STATE_ON)
				pos += scnprintf(buf + pos, sz - pos, ",sub=%s",
						 link->child->name);
		}
		list_for_each_entry(pdd, &state.domain->dev_list, list_node) {
			struct generic_pm_domain_data *gpd = to_gpd_data(pdd);

			if (pdd->dev &&
			    (pdd->dev->power.runtime_status != RPM_SUSPENDED ||
			     gpd->performance_state))
				pos += scnprintf(buf + pos, sz - pos, ",dev=%s(s=%d,u=%d,p=%u)",
						 dev_name(pdd->dev),
						 pdd->dev->power.runtime_status,
						 atomic_read(&pdd->dev->power.usage_count),
						 gpd->performance_state);
		}
		pos += scnprintf(buf + pos, sz - pos, ") ");
	}
	if (!pos)
		scnprintf(buf, sz, "ALL_OFF");
}
