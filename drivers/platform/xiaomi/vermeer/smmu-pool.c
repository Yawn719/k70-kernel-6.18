// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2019, The Linux Foundation. All rights reserved.
 */

#include <linux/device.h>
#include <linux/io-pgtable.h>
#include <linux/of.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/workqueue.h>
#include <linux/mm.h>
#include "smmu.h"

#define K70_VMID_HLOS		0x3
#define K70_SEC_PT_MAX_DOMAINS	8
#define K70_SEC_PT_POOL_PAGES	64
#define K70_SEC_PT_INIT_PAGES	8
#define K70_SEC_PT_LOW_WATERMARK	6
#define K70_SEC_PT_REFILL_START_MS	15000
#define K70_SEC_PT_REFILL_STEP_MS	20

struct k70_sec_pt_pool {
	struct arm_smmu_domain *domain;
	u32 vmid;
	spinlock_t lock;
	struct list_head free_pages;
	unsigned int free_count;
	unsigned int total_pages;
};

static struct k70_sec_pt_pool k70_sec_pt_pools[K70_SEC_PT_MAX_DOMAINS];
static DEFINE_MUTEX(k70_sec_pt_table_lock);
static struct delayed_work k70_sec_pt_refill_work;
static bool k70_sec_pt_refill_ready;
static bool k70_sec_pt_refill_backoff;
static int k70_sec_pt_rr_index;

static struct k70_sec_pt_pool *k70_sec_pt_find(struct arm_smmu_domain *dom)
{
	int i;

	for (i = 0; i < K70_SEC_PT_MAX_DOMAINS; i++) {
		if (READ_ONCE(k70_sec_pt_pools[i].domain) == dom)
			return &k70_sec_pt_pools[i];
	}
	return NULL;
}

static struct page *k70_sec_pt_alloc_one(u32 vmid, gfp_t gfp)
{
	const struct qcom_scm_vmperm perms[2] = {
		{ .vmid = K70_VMID_HLOS, .perm = QCOM_SCM_PERM_RW },
		{ .vmid = vmid,          .perm = QCOM_SCM_PERM_READ },
	};
	u64 src = BIT_ULL(K70_VMID_HLOS);
	struct page *p;
	int ret;

	p = alloc_page(gfp | __GFP_ZERO);
	if (!p)
		return NULL;

	ret = qcom_scm_assign_mem(page_to_phys(p), PAGE_SIZE, &src, perms, 2);
	if (ret) {
		pr_err("K70SMMU-VMID: qcom_scm_assign_mem(vmid=%#x, pa=%pa) failed: %d\n",
		       vmid, &(phys_addr_t){ page_to_phys(p) }, ret);
		__free_page(p);
		return NULL;
	}
	return p;
}

static void *k70_sec_pt_alloc(void *cookie, size_t size, gfp_t gfp)
{
	struct arm_smmu_domain *dom = cookie;
	struct k70_sec_pt_pool *pool = k70_sec_pt_find(dom);
	struct page *p = NULL;
	unsigned int free_after, total_after;
	unsigned long flags;

	if (!pool || size > PAGE_SIZE) {
		pr_err("K70SMMU-VMID: bad alloc pool=%p size=%zu\n", pool, size);
		return NULL;
	}

	spin_lock_irqsave(&pool->lock, flags);
	if (!list_empty(&pool->free_pages)) {
		p = list_first_entry(&pool->free_pages, struct page, lru);
		list_del_init(&p->lru);
		pool->free_count--;
	}
	free_after = pool->free_count;
	total_after = pool->total_pages;
	spin_unlock_irqrestore(&pool->lock, flags);

	if (!p && gfpflags_allow_blocking(gfp)) {
		p = k70_sec_pt_alloc_one(pool->vmid, gfp);
		if (p) {
			spin_lock_irqsave(&pool->lock, flags);
			pool->total_pages++;
			total_after = pool->total_pages;
			spin_unlock_irqrestore(&pool->lock, flags);
		}
	}

	if (free_after < K70_SEC_PT_LOW_WATERMARK &&
	    total_after < K70_SEC_PT_POOL_PAGES &&
	    READ_ONCE(k70_sec_pt_refill_ready) &&
	    !READ_ONCE(k70_sec_pt_refill_backoff))
		mod_delayed_work(system_wq, &k70_sec_pt_refill_work, 0);

	if (!p) {
		pr_err_ratelimited("K70SMMU-VMID: pool empty for vmid=%#x gfp=%#x total=%u\n",
				   pool->vmid, gfp, total_after);
		return NULL;
	}

	memset(page_address(p), 0, PAGE_SIZE);
	return page_address(p);
}

static void k70_sec_pt_free(void *cookie, void *pages, size_t size)
{
	struct arm_smmu_domain *dom = cookie;
	struct k70_sec_pt_pool *pool = k70_sec_pt_find(dom);
	struct page *p;
	unsigned long flags;

	if (!pool || !pages)
		return;

	p = virt_to_page(pages);
	spin_lock_irqsave(&pool->lock, flags);
	list_add(&p->lru, &pool->free_pages);
	pool->free_count++;
	spin_unlock_irqrestore(&pool->lock, flags);
}

static void k70_sec_pt_refill_workfn(struct work_struct *work)
{
	struct k70_sec_pt_pool *pool = NULL;
	unsigned long flags;
	struct page *p;
	int i, idx = -1;

	/* Prioritize pools below the atomic watermark before round-robin fill. */
	mutex_lock(&k70_sec_pt_table_lock);
	for (i = 0; i < K70_SEC_PT_MAX_DOMAINS; i++) {
		int slot = (k70_sec_pt_rr_index + i) % K70_SEC_PT_MAX_DOMAINS;

		if (k70_sec_pt_pools[slot].domain &&
		    READ_ONCE(k70_sec_pt_pools[slot].free_count) < K70_SEC_PT_LOW_WATERMARK &&
		    READ_ONCE(k70_sec_pt_pools[slot].total_pages) < K70_SEC_PT_POOL_PAGES) {
			pool = &k70_sec_pt_pools[slot];
			idx = slot;
			break;
		}
	}
	for (i = 0; !pool && i < K70_SEC_PT_MAX_DOMAINS; i++) {
		int slot = (k70_sec_pt_rr_index + i) % K70_SEC_PT_MAX_DOMAINS;

		if (k70_sec_pt_pools[slot].domain &&
		    READ_ONCE(k70_sec_pt_pools[slot].total_pages) < K70_SEC_PT_POOL_PAGES) {
			pool = &k70_sec_pt_pools[slot];
			idx = slot;
			break;
		}
	}
	if (pool)
		k70_sec_pt_rr_index = (idx + 1) % K70_SEC_PT_MAX_DOMAINS;
	mutex_unlock(&k70_sec_pt_table_lock);

	if (!pool) {
		WRITE_ONCE(k70_sec_pt_refill_backoff, false);
		return;
	}

	p = k70_sec_pt_alloc_one(pool->vmid, GFP_KERNEL);
	if (!p) {
		WRITE_ONCE(k70_sec_pt_refill_backoff, true);
		queue_delayed_work(system_wq, &k70_sec_pt_refill_work,
				   msecs_to_jiffies(1000));
		return;
	}
	WRITE_ONCE(k70_sec_pt_refill_backoff, false);

	spin_lock_irqsave(&pool->lock, flags);
	list_add_tail(&p->lru, &pool->free_pages);
	pool->free_count++;
	pool->total_pages++;
	spin_unlock_irqrestore(&pool->lock, flags);

	/* Single global worker: one MP_ASSIGN at a time, paced by a delay. */
	queue_delayed_work(system_wq, &k70_sec_pt_refill_work,
			   msecs_to_jiffies(K70_SEC_PT_REFILL_STEP_MS));
}

void vermeer_sec_pt_setup(struct arm_smmu_domain *smmu_domain,
			     struct io_pgtable_cfg *pgtbl_cfg,
			     struct device *dev, int cbndx)
{
	u32 sec_vmid = 0;
	struct k70_sec_pt_pool *pool = NULL;
	unsigned int i;

	if (!of_machine_is_compatible("xiaomi,vermeer") || !dev->of_node ||
	    of_property_read_u32(dev->of_node, "qcom,iommu-vmid", &sec_vmid) ||
	    !sec_vmid || !qcom_scm_is_available())
		return;

	mutex_lock(&k70_sec_pt_table_lock);
	if (!k70_sec_pt_refill_ready) {
		INIT_DELAYED_WORK(&k70_sec_pt_refill_work,
				  k70_sec_pt_refill_workfn);
		k70_sec_pt_refill_ready = true;
	}
	pool = k70_sec_pt_find(smmu_domain);
	if (!pool) {
		for (i = 0; i < K70_SEC_PT_MAX_DOMAINS; i++) {
			if (!k70_sec_pt_pools[i].domain) {
				pool = &k70_sec_pt_pools[i];
				spin_lock_init(&pool->lock);
				INIT_LIST_HEAD(&pool->free_pages);
				pool->vmid = sec_vmid;
				pool->free_count = 0;
				pool->total_pages = 0;
				WRITE_ONCE(pool->domain, smmu_domain);
				break;
			}
		}
	}
	mutex_unlock(&k70_sec_pt_table_lock);

	if (!pool) {
		pr_err("K70SMMU-VMID: no pool slot for %s vmid=%#x\n",
		       dev_name(dev), sec_vmid);
		return;
	}

	/*
	 * Preallocate enough pages synchronously for the root PGD plus an
	 * initial atomic mapping (e.g. EVA/Venus 3 MiB ARP); refill the rest
	 * serially after a delay.
	 */
	for (i = 0; i < K70_SEC_PT_INIT_PAGES; i++) {
		struct page *p = k70_sec_pt_alloc_one(sec_vmid, GFP_KERNEL);
		unsigned long flags;

		if (!p)
			break;
		spin_lock_irqsave(&pool->lock, flags);
		list_add_tail(&p->lru, &pool->free_pages);
		pool->free_count++;
		pool->total_pages++;
		spin_unlock_irqrestore(&pool->lock, flags);
	}

	if (pool->total_pages) {
		pgtbl_cfg->alloc = k70_sec_pt_alloc;
		pgtbl_cfg->free = k70_sec_pt_free;
	}
	dev_info(dev, "K70SMMU-VMID cb=%d vmid=%#x prealloc=%u/%u serial-refill=%ums@%ums\n",
		 cbndx, sec_vmid, pool->total_pages, K70_SEC_PT_POOL_PAGES,
		 K70_SEC_PT_REFILL_STEP_MS, K70_SEC_PT_REFILL_START_MS);
	schedule_delayed_work(&k70_sec_pt_refill_work,
			      msecs_to_jiffies(K70_SEC_PT_REFILL_START_MS));
}
