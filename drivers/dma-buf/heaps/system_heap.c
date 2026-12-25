// SPDX-License-Identifier: GPL-2.0
/*
 * DMABUF System heap exporter
 *
 * Copyright (C) 2011 Google, Inc.
 * Copyright (C) 2019, 2020 Linaro Ltd.
 *
 * Portions based off of Andrew Davis' SRAM heap:
 * Copyright (C) 2019 Texas Instruments Incorporated - http://www.ti.com/
 *	Andrew F. Davis <afd@ti.com>
 */

#include <linux/dma-buf.h>
#include <linux/dma-direct.h>
#include <linux/dma-mapping.h>
#include <linux/dma-heap.h>
#include <linux/err.h>
#include <linux/highmem.h>
#include <linux/iommu.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/printk.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/swiotlb.h>
#include <linux/vmalloc.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/vermeer_diag.h>
#include <asm/tlbflush.h>
#include <asm/cacheflush.h>
#include <linux/uaccess.h>
#include <linux/set_memory.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/file.h>
#include <linux/dma-map-ops.h>
#include <linux/device.h>
#include <linux/cma.h>
#include <linux/cdev.h>
#include <linux/atomic.h>

#include "recycle_helper.h"

struct system_heap_buffer {
	struct dma_heap *heap;
	struct list_head attachments;
	struct mutex lock;
	unsigned long len;
	struct sg_table sg_table;
	int vmap_cnt;
	void *vaddr;

	bool uncached;
	bool lent;
	bool xpu_unmapped;
	bool is_contiguous;
	struct page *cma_pages;
	u64 lent_vmids;
	u64 memparcel_hdl;
};

struct system_heap_recycle_ctx {
	struct sg_recycle_plan plan;
	struct sg_table **out_tables;
	struct dma_buf **out_bufs;
	u32 out_count;
};

struct dma_heap_attachment {
	struct device *dev;
	struct sg_table table;
	struct list_head list;
	bool mapped;

	bool uncached;
};

#define LOW_ORDER_GFP (GFP_HIGHUSER | __GFP_ZERO)
#define HIGH_ORDER_GFP  (((GFP_HIGHUSER | __GFP_ZERO | __GFP_NOWARN \
				| __GFP_NORETRY) & ~__GFP_RECLAIM) \
				| __GFP_COMP)
static gfp_t order_flags[] = {HIGH_ORDER_GFP, HIGH_ORDER_GFP, LOW_ORDER_GFP};
/*
 * The selection of the orders used for allocation (1MB, 64K, 4K) is designed
 * to match with the sizes often found in IOMMUs. Using order 4 pages instead
 * of order 0 pages can significantly improve the performance of many IOMMUs
 * by reducing TLB pressure and time spent updating page tables.
 *
 * Note: When the order is 0, the minimum allocation is PAGE_SIZE. The possible
 * page sizes for ARM devices could be 4K, 16K and 64K.
 */
#define ORDER_1M (20 - PAGE_SHIFT)
#define ORDER_64K (16 - PAGE_SHIFT)
#define ORDER_FOR_PAGE_SIZE (0)
static const unsigned int orders[] = {ORDER_1M, ORDER_64K, ORDER_FOR_PAGE_SIZE};

#define NUM_ORDERS ARRAY_SIZE(orders)

static bool needs_swiotlb_bounce(struct device *dev, struct sg_table *table)
{
	struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
	struct scatterlist *sg;
	int i;

	for_each_sgtable_dma_sg(table, sg, i) {
		// SG_DMA_SWIOTLB is set only for dma-iommu, not for dma-direct
		if (domain && IS_ENABLED(CONFIG_NEED_SG_DMA_FLAGS)) {
			if (sg_dma_is_swiotlb(table->sgl))
				return true;
		} else {
			phys_addr_t paddr = domain ?
					    iommu_iova_to_phys(domain, sg_dma_address(sg)) :
					    dma_to_phys(dev, sg_dma_address(sg));
			if (swiotlb_find_pool(dev, paddr))
				return true;
		}
	}
	return false;
}

static int dup_sg_table(struct sg_table *from, struct sg_table *to)
{
	struct scatterlist *sg, *new_sg;
	int ret, i;

	ret = sg_alloc_table(to, from->orig_nents, GFP_KERNEL);
	if (ret)
		return ret;

	new_sg = to->sgl;
	for_each_sgtable_sg(from, sg, i) {
		sg_set_page(new_sg, sg_page(sg), sg->length, sg->offset);
		new_sg = sg_next(new_sg);
	}

	return 0;
}

static int system_heap_attach(struct dma_buf *dmabuf,
			      struct dma_buf_attachment *attachment)
{
	struct system_heap_buffer *buffer = dmabuf->priv;
	struct dma_heap_attachment *a;
	int ret;

	a = kzalloc(sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;

	ret = dup_sg_table(&buffer->sg_table, &a->table);
	if (ret) {
		kfree(a);
		return ret;
	}

	a->dev = attachment->dev;
	INIT_LIST_HEAD(&a->list);
	a->mapped = false;
	a->uncached = buffer->uncached;
	attachment->priv = a;

	mutex_lock(&buffer->lock);
	list_add(&a->list, &buffer->attachments);
	mutex_unlock(&buffer->lock);

	return 0;
}

static void system_heap_detach(struct dma_buf *dmabuf,
			       struct dma_buf_attachment *attachment)
{
	struct system_heap_buffer *buffer = dmabuf->priv;
	struct dma_heap_attachment *a = attachment->priv;

	mutex_lock(&buffer->lock);
	list_del(&a->list);
	mutex_unlock(&buffer->lock);

	sg_free_table(&a->table);
	kfree(a);
}


static void k70_xpu_clean_cache_only(struct sg_table *sgt)
{
	struct scatterlist *sg;
	int i;

	for_each_sgtable_sg(sgt, sg, i) {
		struct page *p = sg_page(sg);
		unsigned long start = (unsigned long)page_address(p);
		unsigned long len = sg->length;

		dcache_clean_inval_poc(start, start + len);
	}
	dsb(sy);
}

static void k70_xpu_prep_pages(struct sg_table *sgt)
{
	struct scatterlist *sg;
	int i;

	for_each_sgtable_sg(sgt, sg, i) {
		struct page *p = sg_page(sg);
		unsigned long start = (unsigned long)page_address(p);
		unsigned long len = sg->length;
		unsigned long n, nr_pages = PAGE_ALIGN(len) >> PAGE_SHIFT;

		dcache_clean_inval_poc(start, start + len);
		for (n = 0; n < nr_pages; n++)
			set_direct_map_invalid_noflush(p + n);
		flush_tlb_kernel_range(start, start + (nr_pages << PAGE_SHIFT));
	}
	dsb(sy);
}

static void k70_xpu_restore_pages(struct sg_table *sgt)
{
	struct scatterlist *sg;
	int i;

	for_each_sgtable_sg(sgt, sg, i) {
		struct page *p = sg_page(sg);
		unsigned long start = (unsigned long)page_address(p);
		unsigned long len = sg->length;
		unsigned long n, nr_pages = PAGE_ALIGN(len) >> PAGE_SHIFT;

		for (n = 0; n < nr_pages; n++)
			set_direct_map_default_noflush(p + n);
		flush_tlb_kernel_range(start, start + (nr_pages << PAGE_SHIFT));
		dcache_clean_inval_poc(start, start + len);
	}
	dsb(sy);
}

static struct sg_table *system_heap_map_dma_buf(struct dma_buf_attachment *attachment,
						enum dma_data_direction direction)
{
	struct system_heap_buffer *buffer = attachment->dmabuf->priv;
	struct dma_heap_attachment *a = attachment->priv;
	struct sg_table *table = &a->table;
	int attr = attachment->dma_map_attrs;
	int ret;

	if (buffer->xpu_unmapped) {
		if (!dev_iommu_fwspec_get(attachment->dev)) {
			struct scatterlist *sg;
			int i;

			for_each_sgtable_sg(table, sg, i) {
				sg_dma_address(sg) = sg_phys(sg);
				sg_dma_len(sg) = sg->length;
			}
			a->mapped = true;
			return table;
		}
		attr |= DMA_ATTR_SKIP_CPU_SYNC;
	}

	if (a->uncached)
		attr |= DMA_ATTR_SKIP_CPU_SYNC;

	ret = dma_map_sgtable(attachment->dev, table, direction, attr);
	if (ret)
		return ERR_PTR(ret);

	if (a->uncached && needs_swiotlb_bounce(attachment->dev, table)) {
		pr_err("Cannot map uncached system heap buffer for %s, as it requires SWIOTLB",
			dev_name(attachment->dev));
		dma_unmap_sgtable(attachment->dev, table, direction, attr);
		return ERR_PTR(-EINVAL);
	}

	a->mapped = true;
	if (buffer->xpu_unmapped) {
	}
	return table;
}

static void system_heap_unmap_dma_buf(struct dma_buf_attachment *attachment,
				      struct sg_table *table,
				      enum dma_data_direction direction)
{
	struct system_heap_buffer *buffer = attachment->dmabuf->priv;
	struct dma_heap_attachment *a = attachment->priv;
	int attr = attachment->dma_map_attrs;

	a->mapped = false;
	if (buffer->xpu_unmapped) {
		if (!dev_iommu_fwspec_get(attachment->dev))
			return;
		attr |= DMA_ATTR_SKIP_CPU_SYNC;
	}
	if (a->uncached)
		attr |= DMA_ATTR_SKIP_CPU_SYNC;
	dma_unmap_sgtable(attachment->dev, table, direction, attr);
}

static int system_heap_dma_buf_begin_cpu_access(struct dma_buf *dmabuf,
						enum dma_data_direction direction)
{
	struct system_heap_buffer *buffer = dmabuf->priv;
	struct dma_heap_attachment *a;

	mutex_lock(&buffer->lock);
	if (buffer->xpu_unmapped) {
		mutex_unlock(&buffer->lock);
		return -EPERM;
	}

	if (buffer->vmap_cnt)
		invalidate_kernel_vmap_range(buffer->vaddr, buffer->len);

	if (!buffer->uncached) {
		list_for_each_entry(a, &buffer->attachments, list) {
			if (!a->mapped)
				continue;
			dma_sync_sgtable_for_cpu(a->dev, &a->table, direction);
		}
	}
	mutex_unlock(&buffer->lock);

	return 0;
}

static int system_heap_dma_buf_end_cpu_access(struct dma_buf *dmabuf,
					      enum dma_data_direction direction)
{
	struct system_heap_buffer *buffer = dmabuf->priv;
	struct dma_heap_attachment *a;

	mutex_lock(&buffer->lock);
	if (buffer->xpu_unmapped) {
		mutex_unlock(&buffer->lock);
		return -EPERM;
	}

	if (buffer->vmap_cnt)
		flush_kernel_vmap_range(buffer->vaddr, buffer->len);

	if (!buffer->uncached) {
		list_for_each_entry(a, &buffer->attachments, list) {
			if (!a->mapped)
				continue;
			dma_sync_sgtable_for_device(a->dev, &a->table, direction);
		}
	}
	mutex_unlock(&buffer->lock);

	return 0;
}

static int system_heap_mmap(struct dma_buf *dmabuf, struct vm_area_struct *vma)
{
	struct system_heap_buffer *buffer = dmabuf->priv;

	if (buffer->xpu_unmapped)
		return -EPERM;
	struct sg_table *table = &buffer->sg_table;
	unsigned long addr = vma->vm_start;
	struct sg_page_iter piter;
	int ret;

	if (buffer->uncached)
		vma->vm_page_prot = pgprot_writecombine(vma->vm_page_prot);

	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER)) {
		unsigned long offset = vma->vm_pgoff << PAGE_SHIFT;
		struct scatterlist *sg;
		unsigned int i;

		/*
		 * Remap each physically contiguous scatterlist chunk in one call
		 * instead of walking page tables once per 4 KiB page.
		 */
		for_each_sgtable_sg(table, sg, i) {
			unsigned long sg_len = sg->length;
			unsigned long pfn, map_len;

			if (offset >= sg_len) {
				offset -= sg_len;
				continue;
			}
			pfn = page_to_pfn(sg_page(sg)) +
			      ((sg->offset + offset) >> PAGE_SHIFT);
			map_len = min(sg_len - offset, vma->vm_end - addr);
			offset = 0;

			ret = remap_pfn_range(vma, addr, pfn, map_len,
					      vma->vm_page_prot);
			if (ret)
				return ret;
			addr += map_len;
			if (addr >= vma->vm_end)
				return 0;
		}
		return 0;
	}

	for_each_sgtable_page(table, &piter, vma->vm_pgoff) {
		struct page *page = sg_page_iter_page(&piter);

		ret = remap_pfn_range(vma, addr, page_to_pfn(page), PAGE_SIZE,
				      vma->vm_page_prot);
		if (ret)
			return ret;
		addr += PAGE_SIZE;
		if (addr >= vma->vm_end)
			return 0;
	}
	return 0;
}

static void *system_heap_do_vmap(struct system_heap_buffer *buffer)
{
	struct sg_table *table = &buffer->sg_table;
	int npages = PAGE_ALIGN(buffer->len) / PAGE_SIZE;
	struct page **pages = vmalloc(sizeof(struct page *) * npages);
	struct page **tmp = pages;
	struct sg_page_iter piter;
	pgprot_t pgprot = PAGE_KERNEL;
	void *vaddr;

	if (!pages)
		return ERR_PTR(-ENOMEM);

	if (buffer->uncached)
		pgprot = pgprot_writecombine(PAGE_KERNEL);

	for_each_sgtable_page(table, &piter, 0) {
		WARN_ON(tmp - pages >= npages);
		*tmp++ = sg_page_iter_page(&piter);
	}

	vaddr = vmap(pages, npages, VM_MAP, pgprot);
	vfree(pages);

	if (!vaddr)
		return ERR_PTR(-ENOMEM);

	return vaddr;
}

static int system_heap_vmap(struct dma_buf *dmabuf, struct iosys_map *map)
{
	struct system_heap_buffer *buffer = dmabuf->priv;
	void *vaddr;
	int ret = 0;

	mutex_lock(&buffer->lock);
	if (buffer->xpu_unmapped) {
		ret = -EPERM;
		goto out;
	}
	if (buffer->vmap_cnt) {
		buffer->vmap_cnt++;
		iosys_map_set_vaddr(map, buffer->vaddr);
		goto out;
	}

	vaddr = system_heap_do_vmap(buffer);
	if (IS_ERR(vaddr)) {
		ret = PTR_ERR(vaddr);
		goto out;
	}

	buffer->vaddr = vaddr;
	buffer->vmap_cnt++;
	iosys_map_set_vaddr(map, buffer->vaddr);
out:
	mutex_unlock(&buffer->lock);

	return ret;
}

static void system_heap_vunmap(struct dma_buf *dmabuf, struct iosys_map *map)
{
	struct system_heap_buffer *buffer = dmabuf->priv;

	mutex_lock(&buffer->lock);
	if (!--buffer->vmap_cnt) {
		vunmap(buffer->vaddr);
		buffer->vaddr = NULL;
	}
	mutex_unlock(&buffer->lock);
	iosys_map_clear(map);
}

static int system_heap_reclaim_lent(struct system_heap_buffer *buffer)
{
	struct qcom_scm_vmperm hlos = {
		.vmid = QCOM_SCM_VMID_HLOS,
		.perm = QCOM_SCM_PERM_RWX,
	};
	struct scatterlist *sg;
	int i, first_err = 0;

	if (!buffer->lent)
		return 0;

	for_each_sgtable_sg(&buffer->sg_table, sg, i) {
		u64 src_vmids = buffer->lent_vmids;
		phys_addr_t phys = sg_phys(sg);
		int ret = qcom_scm_assign_mem(phys, sg->length,
					      &src_vmids, &hlos, 1);
		if (ret) {
			pr_err("mem_buf: failed to reclaim sg %d (%pa, %u): %d\n",
			       i, &phys, sg->length, ret);
			if (!first_err)
				first_err = ret;
		}
	}
	if (!first_err) {
		if (buffer->xpu_unmapped)
			k70_xpu_restore_pages(&buffer->sg_table);
		buffer->xpu_unmapped = false;
		buffer->lent = false;
		buffer->lent_vmids = 0;
		buffer->memparcel_hdl = 0;
	}
	return first_err;
}

static void system_heap_dma_buf_release(struct dma_buf *dmabuf)
{
	struct system_heap_buffer *buffer = dmabuf->priv;
	struct sg_table *table;
	struct scatterlist *sg;
	int i, rc;

	rc = system_heap_reclaim_lent(buffer);
	table = &buffer->sg_table;
	if (rc) {
		/* Never return XPU-locked pages back to the kernel allocator. */
		pr_err("mem_buf: leaking %lu bytes after reclaim err=%d\n",
		       buffer->len, rc);
		sg_free_table(table);
		kfree(buffer);
		return;
	}

	if (buffer->cma_pages) {
		cma_release(dev_get_cma_area(NULL), buffer->cma_pages,
			    buffer->len >> PAGE_SHIFT);
	} else if (buffer->is_contiguous) {
		free_pages_exact(page_address(sg_page(table->sgl)), buffer->len);
	} else {
		for_each_sgtable_sg(table, sg, i) {
			struct page *page = sg_page(sg);

			__free_pages(page, compound_order(page));
		}
	}
	sg_free_table(table);
	kfree(buffer);
}

static const struct dma_buf_ops system_heap_buf_ops = {
	.attach = system_heap_attach,
	.detach = system_heap_detach,
	.map_dma_buf = system_heap_map_dma_buf,
	.unmap_dma_buf = system_heap_unmap_dma_buf,
	.begin_cpu_access = system_heap_dma_buf_begin_cpu_access,
	.end_cpu_access = system_heap_dma_buf_end_cpu_access,
	.mmap = system_heap_mmap,
	.vmap = system_heap_vmap,
	.vunmap = system_heap_vunmap,
	.release = system_heap_dma_buf_release,
};

static struct page *alloc_largest_available(unsigned long size,
					    unsigned int max_order)
{
	struct page *page;
	int i;

	for (i = 0; i < NUM_ORDERS; i++) {
		if (size < (PAGE_SIZE << orders[i]))
			continue;
		if (max_order < orders[i])
			continue;

		page = alloc_pages(order_flags[i], orders[i]);
		if (!page)
			continue;
		return page;
	}
	return NULL;
}

static struct dma_buf *system_heap_do_allocate(struct dma_heap *heap,
					       unsigned long len,
					       u32 fd_flags,
					       u64 heap_flags,
					       bool uncached)
{
	struct system_heap_buffer *buffer;
	DEFINE_DMA_BUF_EXPORT_INFO(exp_info);
	unsigned long size_remaining = len;
	unsigned int max_order = orders[0];
	struct dma_buf *dmabuf;
	struct sg_table *table;
	struct scatterlist *sg;
	struct list_head pages;
	struct page *page, *tmp_page;
	int i, ret = -ENOMEM;

	buffer = kzalloc(sizeof(*buffer), GFP_KERNEL);
	if (!buffer)
		return ERR_PTR(-ENOMEM);

	INIT_LIST_HEAD(&buffer->attachments);
	mutex_init(&buffer->lock);
	buffer->heap = heap;
	buffer->len = len;
	buffer->uncached = uncached;

	INIT_LIST_HEAD(&pages);
	i = 0;
	while (size_remaining > 0) {
		/*
		 * Avoid trying to allocate memory if the process
		 * has been killed by SIGKILL
		 */
		if (fatal_signal_pending(current)) {
			ret = -EINTR;
			goto free_buffer;
		}

		page = alloc_largest_available(size_remaining, max_order);
		if (!page)
			goto free_buffer;

		list_add_tail(&page->lru, &pages);
		size_remaining -= page_size(page);
		max_order = compound_order(page);
		i++;
	}

	table = &buffer->sg_table;
	if (sg_alloc_table(table, i, GFP_KERNEL))
		goto free_buffer;

	sg = table->sgl;
	list_for_each_entry_safe(page, tmp_page, &pages, lru) {
		sg_set_page(sg, page, page_size(page), 0);
		sg = sg_next(sg);
		list_del(&page->lru);
	}

	/* create the dmabuf */
	exp_info.exp_name = dma_heap_get_name(heap);
	exp_info.ops = &system_heap_buf_ops;
	exp_info.size = buffer->len;
	exp_info.flags = fd_flags;
	exp_info.priv = buffer;
	dmabuf = dma_buf_export(&exp_info);
	if (IS_ERR(dmabuf)) {
		ret = PTR_ERR(dmabuf);
		goto free_pages;
	}

	/*
	 * For uncached buffers, we need to initially flush cpu cache, since
	 * the __GFP_ZERO on the allocation means the zeroing was done by the
	 * cpu and thus it is likely cached. Map (and implicitly flush) and
	 * unmap it now so we don't get corruption later on.
	 */
	if (buffer->uncached) {
		dma_map_sgtable(dma_heap_get_dev(heap), table, DMA_BIDIRECTIONAL, 0);
		dma_unmap_sgtable(dma_heap_get_dev(heap), table, DMA_BIDIRECTIONAL, 0);
	}

	return dmabuf;

free_pages:
	for_each_sgtable_sg(table, sg, i) {
		struct page *p = sg_page(sg);

		__free_pages(p, compound_order(p));
	}
	sg_free_table(table);
free_buffer:
	list_for_each_entry_safe(page, tmp_page, &pages, lru)
		__free_pages(page, compound_order(page));
	kfree(buffer);

	return ERR_PTR(ret);
}

static struct dma_buf *system_heap_allocate(struct dma_heap *heap,
					    unsigned long len,
					    u32 fd_flags,
					    u64 heap_flags)
{
	return system_heap_do_allocate(heap, len, fd_flags, heap_flags, false);
}

static struct page *system_heap_alloc_pages_cb(void *priv, unsigned long size_remaining,
					       unsigned int max_order)
{
	return alloc_largest_available(size_remaining, max_order);
}

/* Like system_heap_alloc_pages_cb(), but also flush dirty cache lines from zeroing to RAM. */
static struct page *system_uncached_heap_alloc_pages_cb(void *priv, unsigned long size_remaining,
							unsigned int max_order)
{
	struct device *dev = dma_heap_get_dev(priv);
	struct page *page;
	dma_addr_t addr;

	page = alloc_largest_available(size_remaining, max_order);
	if (!page)
		return NULL;

	/*
	 * Pages are allocated with __GFP_ZERO, so the CPU zeroes them through the cacheable linear
	 * map leaving dirty cache lines. Uncached buffers bypass the CPU cache, so if those dirty
	 * lines were evicted later they would overwrite buffer contents with stale zeros. Map
	 * (which cleans and invalidates the cache) and unmap the page now so RAM holds the zeros
	 * and no dirty cache lines remain.
	 */
	addr = dma_map_page(dev, page, 0, page_size(page), DMA_BIDIRECTIONAL);
	if (dma_mapping_error(dev, addr)) {
		__free_pages(page, compound_order(page));
		return NULL;
	}
	dma_unmap_page(dev, addr, page_size(page), DMA_BIDIRECTIONAL);

	return page;
}

static void system_heap_free_recycle_ctx(struct system_heap_recycle_ctx *ctx)
{
	kfree(ctx->out_bufs);
	kfree(ctx->out_tables);
	kfree(ctx);
}

static void system_heap_abort_recycle(struct dma_heap *heap, void *recycle_priv)
{
	struct system_heap_recycle_ctx *ctx = recycle_priv;

	sg_recycle_plan_abort(&ctx->plan);
	for (u32 i = 0; ctx->out_bufs && i < ctx->out_count; i++) {
		if (ctx->out_bufs[i])
			dma_buf_put(ctx->out_bufs[i]);
	}
	system_heap_free_recycle_ctx(ctx);
}

static int validate_input_bufs(struct dma_heap *heap, bool uncached, u32 in_count,
			       struct dma_buf **in_bufs, struct sg_table **in_tables)
{
	for (u32 i = 0; i < in_count; i++) {
		struct system_heap_buffer *in_buf;
		bool busy;

		if (in_bufs[i]->ops != &system_heap_buf_ops)
			return -EINVAL;

		in_buf = in_bufs[i]->priv;
		if (in_buf->heap != heap || in_buf->uncached != uncached)
			return -EINVAL;

		mutex_lock(&in_buf->lock);
		busy = !list_empty(&in_buf->attachments) || in_buf->vmap_cnt;
		mutex_unlock(&in_buf->lock);
		if (busy)
			return -EBUSY;

		/* A buffer's sg_table never changes, so plan around it while it's held. */
		in_tables[i] = &in_buf->sg_table;
	}

	return 0;
}

static void *system_heap_do_prepare_recycle(struct dma_heap *heap, u32 in_count,
					    struct dma_buf **in_bufs, u32 out_count,
					    const u64 *out_lens, u32 fd_flags, bool uncached)
{
	struct system_heap_recycle_ctx *ctx;
	struct sg_table **in_tables;
	int ret;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return ERR_PTR(-ENOMEM);
	ctx->out_count = out_count;

	in_tables = kmalloc_array(in_count, sizeof(*in_tables), GFP_KERNEL);
	ctx->out_tables = kmalloc_array(out_count, sizeof(*ctx->out_tables), GFP_KERNEL);
	ctx->out_bufs = kcalloc(out_count, sizeof(*ctx->out_bufs), GFP_KERNEL);
	if (!in_tables || !ctx->out_tables || !ctx->out_bufs) {
		ret = -ENOMEM;
		goto err_abort;
	}

	ret = validate_input_bufs(heap, uncached, in_count, in_bufs, in_tables);
	if (ret)
		goto err_abort;

	ret = sg_recycle_plan_prepare(&ctx->plan, in_count, in_tables, out_count, out_lens,
				      orders[0],
				      uncached ? system_uncached_heap_alloc_pages_cb :
						 system_heap_alloc_pages_cb,
				      heap);
	if (ret)
		goto err_abort;

	/*
	 * Export the outputs with empty sg_tables, which system_heap_dma_buf_release() handles if
	 * the recycle is aborted. Nothing can access them before system_heap_recycle() populates
	 * them, since their FDs are only installed afterwards.
	 */
	for (u32 i = 0; i < out_count; i++) {
		DEFINE_DMA_BUF_EXPORT_INFO(exp_info);
		struct system_heap_buffer *buf;
		struct dma_buf *dmabuf;

		buf = kzalloc(sizeof(*buf), GFP_KERNEL);
		if (!buf) {
			ret = -ENOMEM;
			goto err_abort;
		}

		INIT_LIST_HEAD(&buf->attachments);
		mutex_init(&buf->lock);
		buf->heap = heap;
		buf->len = out_lens[i];
		buf->uncached = uncached;

		exp_info.exp_name = dma_heap_get_name(heap);
		exp_info.ops = &system_heap_buf_ops;
		exp_info.size = buf->len;
		exp_info.flags = fd_flags;
		exp_info.priv = buf;

		dmabuf = dma_buf_export(&exp_info);
		if (IS_ERR(dmabuf)) {
			kfree(buf);
			ret = PTR_ERR(dmabuf);
			goto err_abort;
		}

		ctx->out_bufs[i] = dmabuf;
		ctx->out_tables[i] = &buf->sg_table;
	}

	kfree(in_tables);
	return ctx;

err_abort:
	kfree(in_tables);
	system_heap_abort_recycle(heap, ctx);
	return ERR_PTR(ret);
}

static void system_heap_recycle(struct dma_heap *heap, void *recycle_priv,
				struct dma_buf **out_bufs)
{
	struct system_heap_recycle_ctx *ctx = recycle_priv;

	sg_recycle_plan_commit(&ctx->plan, ctx->out_tables);
	for (u32 i = 0; i < ctx->out_count; i++)
		out_bufs[i] = ctx->out_bufs[i];
	system_heap_free_recycle_ctx(ctx);
}

static void *system_heap_prepare_recycle(struct dma_heap *heap, u32 in_count,
					 struct dma_buf **in_bufs, u32 out_count,
					 const u64 *out_lens, u32 fd_flags, u64 heap_flags)
{
	return system_heap_do_prepare_recycle(heap, in_count, in_bufs, out_count, out_lens,
					      fd_flags, false);
}

static const struct dma_heap_ops_ext system_heap_ops = {
	.ops = {
		.allocate = system_heap_allocate,
	},
	.prepare_recycle = system_heap_prepare_recycle,
	.abort_recycle = system_heap_abort_recycle,
	.recycle = system_heap_recycle,
};

static struct dma_buf *qcom_display_heap_allocate(struct dma_heap *heap,
						  unsigned long len,
						  u32 fd_flags,
						  u64 heap_flags)
{
	struct system_heap_buffer *buffer;
	DEFINE_DMA_BUF_EXPORT_INFO(exp_info);
	unsigned long size = PAGE_ALIGN(len);
	struct page *contig_page = NULL;
	struct page *cma_pages = NULL;
	struct dma_buf *dmabuf;
	void *vaddr = NULL;
	int ret = -ENOMEM;

	if (!size)
		return ERR_PTR(-EINVAL);

	if (size <= (PAGE_SIZE << MAX_PAGE_ORDER)) {
		vaddr = alloc_pages_exact(size, GFP_KERNEL | __GFP_ZERO | __GFP_NOWARN);
		if (vaddr)
			contig_page = virt_to_page(vaddr);
	}

	if (!contig_page) {
		struct cma *cma = dev_get_cma_area(NULL);
		unsigned long nr_pages = size >> PAGE_SHIFT;
		unsigned int align = get_order(size);

		if (align > CONFIG_CMA_ALIGNMENT)
			align = CONFIG_CMA_ALIGNMENT;
		if (cma) {
			cma_pages = cma_alloc(cma, nr_pages, align, false);
			if (cma_pages) {
				memset(page_address(cma_pages), 0, size);
				contig_page = cma_pages;
			}
		}
	}

	if (!contig_page)
		return system_heap_do_allocate(heap, size, fd_flags, heap_flags, false);

	buffer = kzalloc(sizeof(*buffer), GFP_KERNEL);
	if (!buffer)
		goto err_free_pages;

	INIT_LIST_HEAD(&buffer->attachments);
	mutex_init(&buffer->lock);
	buffer->heap = heap;
	buffer->len = size;
	buffer->uncached = false;
	buffer->is_contiguous = !cma_pages;
	buffer->cma_pages = cma_pages;

	ret = sg_alloc_table(&buffer->sg_table, 1, GFP_KERNEL);
	if (ret)
		goto err_free_buf;

	sg_set_page(buffer->sg_table.sgl, contig_page, size, 0);

	exp_info.exp_name = dma_heap_get_name(heap);
	exp_info.ops = &system_heap_buf_ops;
	exp_info.size = size;
	exp_info.flags = fd_flags;
	exp_info.priv = buffer;

	dmabuf = dma_buf_export(&exp_info);
	if (IS_ERR(dmabuf)) {
		ret = PTR_ERR(dmabuf);
		sg_free_table(&buffer->sg_table);
		goto err_free_buf;
	}

	return dmabuf;

err_free_buf:
	kfree(buffer);
err_free_pages:
	if (cma_pages)
		cma_release(dev_get_cma_area(NULL), cma_pages, size >> PAGE_SHIFT);
	else if (vaddr)
		free_pages_exact(vaddr, size);
	return ERR_PTR(ret);
}

static const struct dma_heap_ops_ext qcom_display_heap_ops = {
	.ops.allocate = qcom_display_heap_allocate,
};


static struct dma_buf *system_uncached_heap_allocate(struct dma_heap *heap,
						     unsigned long len,
						     u32 fd_flags,
						     u64 heap_flags)
{
	return system_heap_do_allocate(heap, len, fd_flags, heap_flags, true);
}

static void *system_uncached_heap_prepare_recycle(struct dma_heap *heap, u32 in_count,
						  struct dma_buf **in_bufs, u32 out_count,
						  const u64 *out_lens, u32 fd_flags,
						  u64 heap_flags)
{
	return system_heap_do_prepare_recycle(heap, in_count, in_bufs, out_count, out_lens,
					      fd_flags, true);
}

/* Dummy function to be used until we can call coerce_mask_and_coherent */
static struct dma_buf *system_uncached_heap_not_initialized(struct dma_heap *heap,
							    unsigned long len,
							    u32 fd_flags,
							    u64 heap_flags)
{
	return ERR_PTR(-EBUSY);
}

static void *system_uncached_heap_prepare_recycle_not_initialized(struct dma_heap *heap,
								  u32 in_count,
								  struct dma_buf **in_bufs,
								  u32 out_count,
								  const u64 *out_lens,
								  u32 fd_flags, u64 heap_flags)
{
	return ERR_PTR(-EBUSY);
}

static struct dma_heap_ops_ext system_uncached_heap_ops = {
	/* After system_heap_create is complete, we will swap these */
	.ops = {
		.allocate = system_uncached_heap_not_initialized,
	},
	.prepare_recycle = system_uncached_heap_prepare_recycle_not_initialized,
	.abort_recycle = system_heap_abort_recycle,
	.recycle = system_heap_recycle,
};

static int __init vermeer_secure_heaps_register(void);
static int __init k70_membuf_uapi_init(void);

static int __init system_heap_create(void)
{
	struct dma_heap_export_info_ext exp_info;
	struct dma_heap *sys_uncached_heap;
	struct dma_heap *sys_heap;

	exp_info.name = "system";
	exp_info.ops = &system_heap_ops;
	exp_info.priv = NULL;

	sys_heap = dma_heap_add_ext(&exp_info);
	if (IS_ERR(sys_heap)) {
		pr_err("K70HEAP: system add failed rc=%ld\n", PTR_ERR(sys_heap));
		return PTR_ERR(sys_heap);
	}
	pr_info("K70HEAP: system registered\n");

	exp_info.name = "system-uncached";
	exp_info.ops = &system_uncached_heap_ops;
	exp_info.priv = NULL;

	sys_uncached_heap = dma_heap_add_ext(&exp_info);
	if (IS_ERR(sys_uncached_heap))
		return PTR_ERR(sys_uncached_heap);

	dma_coerce_mask_and_coherent(dma_heap_get_dev(sys_uncached_heap), DMA_BIT_MASK(64));
	mb(); /* make sure we only set allocate/prepare_recycle after dma_mask is set */
	system_uncached_heap_ops.ops.allocate = system_uncached_heap_allocate;
	system_uncached_heap_ops.prepare_recycle = system_uncached_heap_prepare_recycle;

	{
		static const char *const qcom_sys_aliases[] = {
			"qcom,system",
			"qcom,display",
		};
		struct dma_heap *alias;
		size_t i;
		int qrc = 0;

		for (i = 0; i < ARRAY_SIZE(qcom_sys_aliases); i++) {
			exp_info.name = qcom_sys_aliases[i];
			exp_info.ops = !strcmp(qcom_sys_aliases[i], "qcom,display") ?
				       &qcom_display_heap_ops : &system_heap_ops;
			exp_info.priv = NULL;
			alias = dma_heap_add_ext(&exp_info);
			if (IS_ERR(alias))
				qrc = PTR_ERR(alias);
		}
		exp_info.name = "qcom,system-uncached";
		exp_info.ops = &system_uncached_heap_ops;
		exp_info.priv = NULL;
		alias = dma_heap_add_ext(&exp_info);
		if (IS_ERR(alias))
			qrc = PTR_ERR(alias);
		else
			dma_coerce_mask_and_coherent(dma_heap_get_dev(alias), DMA_BIT_MASK(64));
		vermeer_ice_note("qheaps(rc=%d); ", qrc);
	}

	vermeer_secure_heaps_register();
	k70_membuf_uapi_init();

	return 0;
}
struct mem_buf_lend_kernel_arg {
	unsigned int nr_acl_entries;
	int *vmids;
	int *perms;
	u32 memparcel_hdl;
	u32 flags;
	u64 label;
};

int mem_buf_lend(struct dma_buf *dmabuf, struct mem_buf_lend_kernel_arg *arg);

int mem_buf_lend(struct dma_buf *dmabuf, struct mem_buf_lend_kernel_arg *arg)
{
	struct system_heap_buffer *buffer;
	struct qcom_scm_vmperm dest[16];
	struct scatterlist *sg;
	u64 dest_mask = 0;
	unsigned int j;
	int i, assigned = 0, ret = 0;

	if (IS_ERR_OR_NULL(dmabuf) || !arg || !arg->vmids || !arg->perms ||
	    !arg->nr_acl_entries || arg->nr_acl_entries > ARRAY_SIZE(dest))
		return -EINVAL;

	if (dmabuf->ops != &system_heap_buf_ops)
		return -EOPNOTSUPP;

	for (j = 0; j < arg->nr_acl_entries; j++) {
		if (arg->vmids[j] < 0 || arg->vmids[j] >= 64)
			return -EINVAL;
		dest[j].vmid = arg->vmids[j];
		dest[j].perm = arg->perms[j];
		dest_mask |= BIT_ULL(arg->vmids[j]);
	}

	buffer = dmabuf->priv;
	mutex_lock(&buffer->lock);
	if (buffer->lent) {
		if (buffer->lent_vmids == dest_mask) {
			arg->memparcel_hdl = (u32)buffer->memparcel_hdl;
			mutex_unlock(&buffer->lock);
			return 0;
		}
		mutex_unlock(&buffer->lock);
		return -EBUSY;
	}

	{
		bool unmap_hlos = !(dest_mask & BIT_ULL(QCOM_SCM_VMID_HLOS));

		if (unmap_hlos)
			k70_xpu_prep_pages(&buffer->sg_table);
		else
			k70_xpu_clean_cache_only(&buffer->sg_table);

		for_each_sgtable_sg(&buffer->sg_table, sg, i) {
			u64 src_vmids = BIT_ULL(QCOM_SCM_VMID_HLOS);

			ret = qcom_scm_assign_mem(sg_phys(sg), sg->length,
						  &src_vmids, dest, arg->nr_acl_entries);
			if (ret) {
				pr_err("mem_buf_lend: qcom_scm_assign_mem failed on sg %d: %d\n",
				       i, ret);
				break;
			}
			assigned++;
		}

		if (ret) {
			struct qcom_scm_vmperm hlos = {
				.vmid = QCOM_SCM_VMID_HLOS,
				.perm = QCOM_SCM_PERM_RWX,
			};

			for_each_sgtable_sg(&buffer->sg_table, sg, i) {
				u64 src_vmids = dest_mask;

				if (i >= assigned)
					break;
				qcom_scm_assign_mem(sg_phys(sg), sg->length,
						    &src_vmids, &hlos, 1);
			}
			if (unmap_hlos)
				k70_xpu_restore_pages(&buffer->sg_table);
			mutex_unlock(&buffer->lock);
			return ret;
		}

		buffer->lent = true;
		buffer->xpu_unmapped = unmap_hlos;
		buffer->lent_vmids = dest_mask;
		if (!buffer->memparcel_hdl)
			buffer->memparcel_hdl = 1;
		arg->memparcel_hdl = (u32)buffer->memparcel_hdl;
	}
	mutex_unlock(&buffer->lock);
	return 0;
}
EXPORT_SYMBOL_GPL(mem_buf_lend);


/* ------------------------------------------------------------------ *
 * K70 face unlock: qcom,secure-pixel protected dma-buf heaps
 *
 * The stock ROM exposes /dev/dma_heap/qcom,secure-pixel and
 * /dev/dma_heap/qcom,secure-non-pixel (vendor_file_contexts:
 * vendor_dmabuf_secure_pixel / vendor_dmabuf_secure_non_pixel) and the
 * stock allocator uses them for GRALLOC_USAGE_PROTECTED buffers.  They are
 * "secure system heaps": physically contiguous pages whose ownership is
 * moved away from HLOS via an SCM memory-protect assign, so only the camera
 * secure context (and optionally TZ) can access the content.
 * ------------------------------------------------------------------ */

#define K70_VMID_TZ		0x1
#define K70_VMID_HLOS		0x3
#define K70_VMID_CP_PIXEL	0xa
#define K70_VMID_CP_NON_PIXEL	0xb
#define K70_VMID_CP_CAMERA	0xd

#define K70_PERM_EXEC		0x1
#define K70_PERM_WRITE		0x2
#define K70_PERM_READ		0x4
#define K70_PERM_RW		(K70_PERM_READ | K70_PERM_WRITE)
#define K70_PERM_RWX		(K70_PERM_RW | K70_PERM_EXEC)

/* Mirrored in the Vermeer AIDL allocator (k70_face_allocator.py). */
#define K70_SEC_FLAG_HLOS_READ		BIT(0)
#define K70_SEC_FLAG_TZ		BIT(1)
#define K70_SEC_FLAG_CP_PIXEL		BIT(2)
#define K70_SEC_FLAG_CP_NON_PIXEL	BIT(3)
#define K70_SEC_FLAG_CP_CAMERA		BIT(4)
#define K70_SEC_FLAG_ALL		(K70_SEC_FLAG_HLOS_READ | \
					 K70_SEC_FLAG_TZ | \
					 K70_SEC_FLAG_CP_PIXEL | \
					 K70_SEC_FLAG_CP_NON_PIXEL | \
					 K70_SEC_FLAG_CP_CAMERA)

#define K70_SEC_MAX_VMIDS	4

struct k70_secure_attachment {
	struct device *dev;
	struct sg_table table;
	struct list_head list;
};

struct k70_secure_buffer {
	struct dma_heap *heap;
	struct list_head attachments;
	struct mutex lock;
	unsigned long len;
	void *vaddr;
	struct sg_table table;
	int nr_vmids;
	u32 vmids[K70_SEC_MAX_VMIDS];
	u64 src_mask;
};

/*
 * Match the stock qcom_dma_heap.c: "qcom,secure-pixel" is owned by
 * VMID_CP_PIXEL and "qcom,secure-non-pixel" by VMID_CP_NON_PIXEL.  The
 * Venus firmware (CP_NON_PIXEL) allocates its ARP storage from the
 * secure-non-pixel heap; assigning it to CP_CAMERA instead makes the
 * firmware's first access an XPU violation and resets the SoC.
 */
static const u32 k70_secure_pixel_vmids[] = {
	K70_VMID_CP_PIXEL
};

static const u32 k70_secure_nonpixel_vmids[] = {
	K70_VMID_CP_NON_PIXEL
};

static int k70_secure_pick_vmids(u64 heap_flags, const u32 *def, int nr_def,
				 u32 *out)
{
	int n = 0;

	if (!(heap_flags & K70_SEC_FLAG_ALL)) {
		for (n = 0; n < nr_def && n < K70_SEC_MAX_VMIDS; n++)
			out[n] = def[n];
		return n;
	}

	if (heap_flags & K70_SEC_FLAG_HLOS_READ)
		out[n++] = K70_VMID_HLOS;
	if (heap_flags & K70_SEC_FLAG_TZ)
		out[n++] = K70_VMID_TZ;
	if (heap_flags & K70_SEC_FLAG_CP_PIXEL)
		out[n++] = K70_VMID_CP_PIXEL;
	if (heap_flags & K70_SEC_FLAG_CP_NON_PIXEL)
		out[n++] = K70_VMID_CP_NON_PIXEL;
	if (heap_flags & K70_SEC_FLAG_CP_CAMERA)
		out[n++] = K70_VMID_CP_CAMERA;

	return n ? n : -EINVAL;
}

static int k70_secure_assign(struct k70_secure_buffer *buffer, u64 *src_mask,
			     const struct qcom_scm_vmperm *vm, int nr)
{
	struct scatterlist *sg;
	int i, ret;

	if (!qcom_scm_is_available())
		return -EPROBE_DEFER;

	for_each_sgtable_sg(&buffer->table, sg, i) {
		ret = qcom_scm_assign_mem(sg_phys(sg), sg->length, src_mask,
					  vm, nr);
		if (ret) {
			pr_err("K70SEC: assign sg%d phys=0x%llx len=%u nr=%d rc=%d\n",
			       i, (u64)sg_phys(sg), sg->length, nr, ret);
			return ret;
		}
	}

	return 0;
}

static void k70_secure_dma_buf_release(struct dma_buf *dmabuf)
{
	struct k70_secure_buffer *buffer = dmabuf->priv;
	struct qcom_scm_vmperm hlos = {
		.vmid = K70_VMID_HLOS,
		.perm = K70_PERM_RWX,
	};
	u64 src_mask;
	int ret;

	mutex_lock(&buffer->lock);
	if (buffer->src_mask && buffer->src_mask != BIT(K70_VMID_HLOS)) {
		src_mask = buffer->src_mask;
		ret = k70_secure_assign(buffer, &src_mask, &hlos, 1);
		if (ret) {
			/* Never give XPU-owned pages back to the page allocator. */
			pr_err("K70SEC: reclaim rc=%d, leaking %lu bytes\n",
			       ret, buffer->len);
			mutex_unlock(&buffer->lock);
			return;
		}
		k70_xpu_restore_pages(&buffer->table);
	}
	mutex_unlock(&buffer->lock);

	pr_info("K70SEC: free heap=%s len=%lu\n",
		dma_heap_get_name(buffer->heap), buffer->len);

	sg_free_table(&buffer->table);
	free_pages_exact(buffer->vaddr, buffer->len);
	kfree(buffer);
}

static int k70_secure_attach(struct dma_buf *dmabuf,
			     struct dma_buf_attachment *attachment)
{
	struct k70_secure_buffer *buffer = dmabuf->priv;
	struct k70_secure_attachment *a;
	int ret;

	a = kzalloc(sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;

	a->dev = attachment->dev;
	ret = dup_sg_table(&buffer->table, &a->table);
	if (ret) {
		kfree(a);
		return ret;
	}
	INIT_LIST_HEAD(&a->list);

	mutex_lock(&buffer->lock);
	list_add_tail(&a->list, &buffer->attachments);
	mutex_unlock(&buffer->lock);

	attachment->priv = a;
	return 0;
}

static void k70_secure_detach(struct dma_buf *dmabuf,
			      struct dma_buf_attachment *attachment)
{
	struct k70_secure_buffer *buffer = dmabuf->priv;
	struct k70_secure_attachment *a = attachment->priv;

	if (!a)
		return;

	mutex_lock(&buffer->lock);
	list_del(&a->list);
	mutex_unlock(&buffer->lock);
	sg_free_table(&a->table);
	kfree(a);
	attachment->priv = NULL;
}

static struct sg_table *k70_secure_map_dma_buf(
		struct dma_buf_attachment *attachment,
		enum dma_data_direction direction)
{
	struct k70_secure_attachment *a = attachment->priv;
	struct scatterlist *sg;
	int i, ret;

	if (!dev_iommu_fwspec_get(attachment->dev)) {
		for_each_sgtable_sg(&a->table, sg, i) {
			sg_dma_address(sg) = sg_phys(sg);
			sg_dma_len(sg) = sg->length;
		}
		return &a->table;
	}

	ret = dma_map_sgtable(attachment->dev, &a->table, direction,
			      attachment->dma_map_attrs | DMA_ATTR_SKIP_CPU_SYNC);
	if (ret)
		return ERR_PTR(ret);

	return &a->table;
}

static void k70_secure_unmap_dma_buf(struct dma_buf_attachment *attachment,
				     struct sg_table *table,
				     enum dma_data_direction direction)
{
	if (!dev_iommu_fwspec_get(attachment->dev))
		return;

	dma_unmap_sgtable(attachment->dev, table, direction,
			  attachment->dma_map_attrs | DMA_ATTR_SKIP_CPU_SYNC);
}

static const struct dma_buf_ops k70_secure_buf_ops = {
	.attach = k70_secure_attach,
	.detach = k70_secure_detach,
	.map_dma_buf = k70_secure_map_dma_buf,
	.unmap_dma_buf = k70_secure_unmap_dma_buf,
	.release = k70_secure_dma_buf_release,
};

/*
 * The Kalama TZ rejects some ACL combinations with -EINVAL.  Explore the
 * plausible protected-vmid sets until one is accepted and remember the
 * owners in buffer->src_mask (reclaim uses the same owner set).
 */
static int k70_secure_retry(struct k70_secure_buffer *buffer, u32 *primary,
			    int nr_primary)
{
	static const u32 sets[][K70_SEC_MAX_VMIDS] = {
		{ K70_VMID_CP_PIXEL },
		{ K70_VMID_CP_NON_PIXEL },
		{ K70_VMID_CP_CAMERA },
		{ K70_VMID_CP_CAMERA, K70_VMID_CP_PIXEL },
		{ K70_VMID_CP_CAMERA, K70_VMID_CP_NON_PIXEL },
		{ K70_VMID_HLOS, K70_VMID_CP_CAMERA },
	};
	static const int set_nr[] = { 1, 1, 1, 2, 2, 2 };
	struct qcom_scm_vmperm vm[K70_SEC_MAX_VMIDS];
	int s, i, ret = -EINVAL;

	(void)primary;
	(void)nr_primary;

	for (s = 0; s < ARRAY_SIZE(set_nr); s++) {
		for (i = 0; i < set_nr[s]; i++) {
			vm[i].vmid = sets[s][i];
			vm[i].perm = (sets[s][i] == K70_VMID_HLOS) ?
				     K70_PERM_RWX : K70_PERM_RW;
		}
		buffer->src_mask = BIT(K70_VMID_HLOS);
		ret = k70_secure_assign(buffer, &buffer->src_mask, vm,
					set_nr[s]);
		pr_info("K70SEC: retry set%d nr=%d rc=%d owners=0x%llx\n",
			s, set_nr[s], ret, buffer->src_mask);
		if (!ret)
			return 0;
	}

	/*
	 * Diagnostic only: does the SCM ACL path work at all?  A HLOS->HLOS
	 * reassign must succeed; it is not a usable protected owner set, so the
	 * allocation still fails (and the pages stay with HLOS).
	 */
	{
		struct qcom_scm_vmperm hlos = {
			.vmid = K70_VMID_HLOS,
			.perm = K70_PERM_RWX,
		};

		buffer->src_mask = BIT(K70_VMID_HLOS);
		ret = k70_secure_assign(buffer, &buffer->src_mask, &hlos, 1);
		pr_info("K70SEC: diag hlos-only rc=%d\n", ret);
		buffer->src_mask = BIT(K70_VMID_HLOS);
	}

	return -EINVAL;
}

static struct dma_buf *k70_secure_heap_do_allocate(struct dma_heap *heap,
						   unsigned long len,
						   u32 fd_flags, u64 heap_flags,
						   const u32 *def_vmids,
						   int nr_def)
{
	struct k70_secure_buffer *buffer;
	struct dma_buf_export_info exp_info = {};
	struct qcom_scm_vmperm vm[K70_SEC_MAX_VMIDS];
	struct dma_buf *dmabuf;
	int i, ret;
	u32 vmids[K70_SEC_MAX_VMIDS];
	int nr_vmids;

	len = PAGE_ALIGN(len);
	if (!len)
		return ERR_PTR(-EINVAL);

	pr_info("K70SEC: enter heap=%s len=%lu flags=0x%llx\n",
		dma_heap_get_name(heap), len, heap_flags);

	nr_vmids = k70_secure_pick_vmids(heap_flags, def_vmids, nr_def, vmids);
	if (nr_vmids <= 0) {
		pr_err("K70SEC: no vmid heap=%s flags=0x%llx\n",
		       dma_heap_get_name(heap), heap_flags);
		return ERR_PTR(-EINVAL);
	}

	buffer = kzalloc(sizeof(*buffer), GFP_KERNEL);
	if (!buffer)
		return ERR_PTR(-ENOMEM);

	INIT_LIST_HEAD(&buffer->attachments);
	mutex_init(&buffer->lock);
	buffer->heap = heap;
	buffer->len = len;

	/* One contiguous region: cam_smmu secure mapping only consumes sg[0]. */
	buffer->vaddr = alloc_pages_exact(len, GFP_KERNEL | __GFP_ZERO);
	if (!buffer->vaddr) {
		pr_err("K70SEC: contiguous alloc failed heap=%s len=%lu\n",
		       dma_heap_get_name(heap), len);
		ret = -ENOMEM;
		goto err_free_buffer;
	}

	ret = sg_alloc_table(&buffer->table, 1, GFP_KERNEL);
	if (ret)
		goto err_free_pages;

	sg_set_page(buffer->table.sgl, virt_to_page(buffer->vaddr), len, 0);

	for (i = 0; i < nr_vmids; i++) {
		vm[i].vmid = vmids[i];
		vm[i].perm = (vmids[i] == K70_VMID_HLOS) ?
			     K70_PERM_RWX : K70_PERM_RW;
	}

	exp_info.exp_name = dma_heap_get_name(heap);
	exp_info.ops = &k70_secure_buf_ops;
	exp_info.size = len;
	exp_info.flags = fd_flags;
	exp_info.priv = buffer;

	dmabuf = dma_buf_export(&exp_info);
	if (IS_ERR(dmabuf)) {
		ret = PTR_ERR(dmabuf);
		goto err_free_sg;
	}

	buffer->nr_vmids = nr_vmids;
	memcpy(buffer->vmids, vmids, sizeof(vmids[0]) * nr_vmids);
	buffer->src_mask = BIT(K70_VMID_HLOS);

	k70_xpu_prep_pages(&buffer->table);

	ret = k70_secure_assign(buffer, &buffer->src_mask, vm, nr_vmids);
	if (ret) {
		/* Explore the TZ-accepted ACL combinations (see k70_secure_retry). */
		ret = k70_secure_retry(buffer, vmids, nr_vmids);
		if (ret) {
			k70_xpu_restore_pages(&buffer->table);
			pr_err("K70SEC: assign failed heap=%s len=%lu rc=%d\n",
			       dma_heap_get_name(heap), len, ret);
			goto err_put_dmabuf;
		}
	}

	pr_info("K70SEC: alloc heap=%s len=%lu phys=0x%llx vmids=%u,%u owners=0x%llx\n",
		dma_heap_get_name(heap), len, (u64)sg_phys(buffer->table.sgl),
		vmids[0], nr_vmids > 1 ? vmids[1] : 0, buffer->src_mask);
	return dmabuf;

err_put_dmabuf:
	buffer->src_mask = 0;
	dma_buf_put(dmabuf);
	return ERR_PTR(ret);
err_free_sg:
	sg_free_table(&buffer->table);
err_free_pages:
	free_pages_exact(buffer->vaddr, len);
err_free_buffer:
	kfree(buffer);
	return ERR_PTR(ret);
}

static struct dma_buf *k70_secure_pixel_allocate(struct dma_heap *heap,
						 unsigned long len,
						 u32 fd_flags, u64 heap_flags)
{
	return k70_secure_heap_do_allocate(heap, len, fd_flags, heap_flags,
					   k70_secure_pixel_vmids,
					   ARRAY_SIZE(k70_secure_pixel_vmids));
}

static struct dma_buf *k70_secure_nonpixel_allocate(struct dma_heap *heap,
						    unsigned long len,
						    u32 fd_flags,
						    u64 heap_flags)
{
	return k70_secure_heap_do_allocate(heap, len, fd_flags, heap_flags,
					   k70_secure_nonpixel_vmids,
					   ARRAY_SIZE(k70_secure_nonpixel_vmids));
}

static const struct dma_heap_ops k70_secure_pixel_ops = {
	.allocate = k70_secure_pixel_allocate,
};

static const struct dma_heap_ops k70_secure_nonpixel_ops = {
	.allocate = k70_secure_nonpixel_allocate,
};

static int __init vermeer_secure_heaps_register(void)
{
	struct dma_heap_export_info exp_info = {};
	struct dma_heap *heap;

	exp_info.name = "qcom,secure-pixel";
	exp_info.ops = &k70_secure_pixel_ops;
	heap = dma_heap_add(&exp_info);
	if (IS_ERR(heap))
		pr_err("K70SEC: qcom,secure-pixel add rc=%ld\n", PTR_ERR(heap));
	else
		pr_info("K70SEC: qcom,secure-pixel registered\n");

	exp_info.name = "qcom,secure-non-pixel";
	exp_info.ops = &k70_secure_nonpixel_ops;
	heap = dma_heap_add(&exp_info);
	if (IS_ERR(heap))
		pr_err("K70SEC: qcom,secure-non-pixel add rc=%ld\n",
		       PTR_ERR(heap));
	else
		pr_info("K70SEC: qcom,secure-non-pixel registered\n");

	return 0;
}

/* ------------------------------------------------------------------ *
 * K70 Qualcomm /dev/membuf and /dev/mem_buf_vm UAPI (stock libvmmem.so)
 * ------------------------------------------------------------------ */

#define K70_MEM_BUF_IOC_MAGIC		'M'
#define K70_MEM_BUF_PERM_READ		(1U << 0)
#define K70_MEM_BUF_PERM_WRITE		(1U << 1)
#define K70_MEM_BUF_PERM_EXEC		(1U << 2)
#define K70_MEM_BUF_PERM_VALID		(K70_MEM_BUF_PERM_READ | \
					 K70_MEM_BUF_PERM_WRITE | \
					 K70_MEM_BUF_PERM_EXEC)
#define K70_MEM_BUF_MAX_ACL		16

struct k70_mem_buf_acl_entry {
	__u32 vmid;
	__u32 perms;
};

struct k70_mem_buf_alloc_arg {
	__u64 size;
	__u64 acl_list;
	__u32 nr_acl_entries;
	__u32 src_mem_type;
	__u64 src_data;
	__u32 dst_mem_type;
	__u32 mem_buf_fd;
	__u64 dst_data;
	__u64 reserved0;
	__u64 reserved1;
	__u64 reserved2;
};

struct k70_mem_buf_excl_arg {
	__u32 dma_buf_fd;
	__u32 is_exclusive_owner;
};

struct k70_mem_buf_lend_arg {
	__u32 dma_buf_fd;
	__u32 nr_acl_entries;
	__u64 acl_list;
	__u64 memparcel_hdl;
	__u64 reserved0;
	__u64 reserved1;
	__u64 reserved2;
};

struct k70_mem_buf_reclaim_arg {
	__u64 memparcel_hdl;
	__u32 dma_buf_fd;
	__u32 reserved0;
	__u64 reserved1;
	__u64 reserved2;
};

struct k70_mem_buf_retrieve_arg {
	__u32 sender_vm_fd;
	__u32 nr_acl_entries;
	__u64 acl_list;
	__u64 memparcel_hdl;
	__u32 dma_buf_import_fd;
	__u32 fd_flags;
	__u64 reserved0;
	__u64 reserved1;
	__u64 reserved2;
};

struct k70_mem_buf_share_arg {
	__u32 dma_buf_fd;
	__u32 nr_acl_entries;
	__u64 acl_list;
	__u64 memparcel_hdl;
	__u64 reserved0;
	__u64 reserved1;
	__u64 reserved2;
};

#define K70_MEM_BUF_IOC_ALLOC		_IOWR(K70_MEM_BUF_IOC_MAGIC, 0, struct k70_mem_buf_alloc_arg)
#define K70_MEM_BUF_IOC_EXCLUSIVE_OWNER	_IOWR(K70_MEM_BUF_IOC_MAGIC, 2, struct k70_mem_buf_excl_arg)
#define K70_MEM_BUF_IOC_LEND		_IOWR(K70_MEM_BUF_IOC_MAGIC, 3, struct k70_mem_buf_lend_arg)
#define K70_MEM_BUF_IOC_RECLAIM		_IOWR(K70_MEM_BUF_IOC_MAGIC, 3, struct k70_mem_buf_reclaim_arg)
#define K70_MEM_BUF_IOC_RETRIEVE	_IOWR(K70_MEM_BUF_IOC_MAGIC, 4, struct k70_mem_buf_retrieve_arg)
#define K70_MEM_BUF_IOC_SHARE		_IOWR(K70_MEM_BUF_IOC_MAGIC, 6, struct k70_mem_buf_share_arg)

static const struct {
	const char *name;
	int vmid;
} k70_vm_table[] = {
	{ "qcom,self",               0x03 },
	{ "qcom,hlos",               0x03 },
	{ "qcom,cp_touch",           0x08 },
	{ "qcom,cp_bitstream",       0x09 },
	{ "qcom,cp_pixel",           0x0a },
	{ "qcom,cp_non_pixel",       0x0b },
	{ "qcom,cp_camera",          0x0d },
	{ "qcom,cp_sec_display",     0x11 },
	{ "qcom,cp_app",             0x12 },
	{ "qcom,cp_spss_sp",         0x1a },
	{ "qcom,cp_camera_preview",  0x1d },
	{ "qcom,cp_spss_sp_shared",  0x22 },
	{ "qcom,cp_spss_hlos_shared",0x24 },
	{ "qcom,cp_cdsp",            0x2a },
	{ "qcom,trusted_vm",         0x2d },
};

static dev_t k70_vm_devt;
static struct cdev k70_vm_cdev;
static struct class *k70_vm_class;
static atomic64_t k70_memparcel_seq = ATOMIC64_INIT(0x1000);

static int k70_vm_open(struct inode *inode, struct file *file)
{
	unsigned int minor = iminor(inode);

	if (minor >= ARRAY_SIZE(k70_vm_table))
		return -ENODEV;
	file->private_data = (void *)(uintptr_t)k70_vm_table[minor].vmid;
	return 0;
}

static const struct file_operations k70_vm_fops = {
	.owner = THIS_MODULE,
	.open = k70_vm_open,
};

static int k70_resolve_vmid(u32 fd_or_id)
{
	struct fd f = fdget(fd_or_id);

	if (!fd_empty(f)) {
		struct file *filp = fd_file(f);
		int vmid = -EINVAL;

		if (filp->f_op == &k70_vm_fops)
			vmid = (int)(uintptr_t)filp->private_data;
		fdput(f);
		if (vmid >= 0)
			return vmid;
	}

	if (fd_or_id == 0)
		return QCOM_SCM_VMID_HLOS;
	if (fd_or_id == 1)
		return 0x2d;
	return -EINVAL;
}

static int k70_translate_uapi_perms(u32 uapi_perms)
{
	int perm = 0;

	if (!uapi_perms || (uapi_perms & ~K70_MEM_BUF_PERM_VALID))
		return -EINVAL;
	if (uapi_perms & K70_MEM_BUF_PERM_READ)
		perm |= QCOM_SCM_PERM_READ;
	if (uapi_perms & K70_MEM_BUF_PERM_WRITE)
		perm |= QCOM_SCM_PERM_WRITE;
	if (uapi_perms & K70_MEM_BUF_PERM_EXEC)
		perm |= QCOM_SCM_PERM_EXEC;
	return perm;
}

static int k70_membuf_do_lend_or_share(u32 dmabuf_fd, u32 nr_acl,
				       u64 acl_list_ptr, bool is_share,
				       u64 *out_hdl)
{
	struct k70_mem_buf_acl_entry uacl[K70_MEM_BUF_MAX_ACL];
	int vmids[K70_MEM_BUF_MAX_ACL];
	int perms[K70_MEM_BUF_MAX_ACL];
	struct dma_buf *dmabuf;
	const char *op_name __maybe_unused = is_share ? "SHARE" : "LEND";
	u64 hdl = 0;
	u32 i;
	int ret = 0;

	if (!nr_acl || nr_acl > K70_MEM_BUF_MAX_ACL || !acl_list_ptr)
		return -EINVAL;

	if (copy_from_user(uacl, u64_to_user_ptr(acl_list_ptr),
			   nr_acl * sizeof(uacl[0])))
		return -EFAULT;

	for (i = 0; i < nr_acl; i++) {
		vmids[i] = k70_resolve_vmid(uacl[i].vmid);
		if (vmids[i] < 0)
			return -EINVAL;
		perms[i] = k70_translate_uapi_perms(uacl[i].perms);
		if (perms[i] < 0)
			return -EINVAL;
	}

	dmabuf = dma_buf_get(dmabuf_fd);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	if (dmabuf->ops == &system_heap_buf_ops) {
		struct system_heap_buffer *buffer = dmabuf->priv;
		struct mem_buf_lend_kernel_arg karg = {
			.nr_acl_entries = nr_acl,
			.vmids = vmids,
			.perms = perms,
		};

		ret = mem_buf_lend(dmabuf, &karg);
		if (!ret) {
			mutex_lock(&buffer->lock);
			if (buffer->memparcel_hdl <= 1)
				buffer->memparcel_hdl = atomic64_inc_return(&k70_memparcel_seq);
			hdl = buffer->memparcel_hdl;
			mutex_unlock(&buffer->lock);
		}
	} else if (dmabuf->ops == &k70_secure_buf_ops) {
		/* Already SCM-protected via qcom,secure-* heap */
		hdl = atomic64_inc_return(&k70_memparcel_seq);
		ret = 0;
	} else {
		ret = -EOPNOTSUPP;
	}

	dma_buf_put(dmabuf);
	if (!ret)
		*out_hdl = hdl;
	return ret;
}

static long k70_membuf_ioctl(struct file *file, unsigned int cmd,
			     unsigned long arg)
{
	void __user *uarg = (void __user *)arg;

	BUILD_BUG_ON(K70_MEM_BUF_IOC_ALLOC != 0xc0484d00U);
	BUILD_BUG_ON(K70_MEM_BUF_IOC_EXCLUSIVE_OWNER != 0xc0084d02U);
	BUILD_BUG_ON(K70_MEM_BUF_IOC_LEND != 0xc0304d03U);
	BUILD_BUG_ON(K70_MEM_BUF_IOC_RECLAIM != 0xc0204d03U);
	BUILD_BUG_ON(K70_MEM_BUF_IOC_RETRIEVE != 0xc0384d04U);
	BUILD_BUG_ON(K70_MEM_BUF_IOC_SHARE != 0xc0304d06U);

	switch (cmd) {
	case K70_MEM_BUF_IOC_LEND: {
		struct k70_mem_buf_lend_arg req;
		u64 hdl = 0;
		int ret;

		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		if (req.reserved0 || req.reserved1 || req.reserved2)
			return -EINVAL;
		ret = k70_membuf_do_lend_or_share(req.dma_buf_fd,
						  req.nr_acl_entries,
						  req.acl_list, false, &hdl);
		if (ret)
			return ret;
		req.memparcel_hdl = hdl;
		if (copy_to_user(uarg, &req, sizeof(req)))
			return -EFAULT;
		return 0;
	}
	case K70_MEM_BUF_IOC_SHARE: {
		struct k70_mem_buf_share_arg req;
		u64 hdl = 0;
		int ret;

		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		if (req.reserved0 || req.reserved1 || req.reserved2)
			return -EINVAL;
		ret = k70_membuf_do_lend_or_share(req.dma_buf_fd,
						  req.nr_acl_entries,
						  req.acl_list, true, &hdl);
		if (ret)
			return ret;
		req.memparcel_hdl = hdl;
		if (copy_to_user(uarg, &req, sizeof(req)))
			return -EFAULT;
		return 0;
	}
	case K70_MEM_BUF_IOC_RECLAIM: {
		struct k70_mem_buf_reclaim_arg req;
		struct dma_buf *dmabuf;
		int ret = 0;

		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		if (req.reserved0 || req.reserved1 || req.reserved2)
			return -EINVAL;
		dmabuf = dma_buf_get(req.dma_buf_fd);
		if (IS_ERR(dmabuf))
			return PTR_ERR(dmabuf);
		if (dmabuf->ops == &system_heap_buf_ops) {
			struct system_heap_buffer *buffer = dmabuf->priv;

			mutex_lock(&buffer->lock);
			ret = system_heap_reclaim_lent(buffer);
			mutex_unlock(&buffer->lock);
		}
		dma_buf_put(dmabuf);
		return ret;
	}
	case K70_MEM_BUF_IOC_EXCLUSIVE_OWNER: {
		struct k70_mem_buf_excl_arg req;
		struct dma_buf *dmabuf;

		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		dmabuf = dma_buf_get(req.dma_buf_fd);
		if (IS_ERR(dmabuf))
			return PTR_ERR(dmabuf);
		if (dmabuf->ops == &system_heap_buf_ops) {
			struct system_heap_buffer *buffer = dmabuf->priv;

			req.is_exclusive_owner = !READ_ONCE(buffer->lent);
		} else if (dmabuf->ops == &k70_secure_buf_ops) {
			struct k70_secure_buffer *sbuf = dmabuf->priv;

			req.is_exclusive_owner =
				(READ_ONCE(sbuf->src_mask) == BIT(K70_VMID_HLOS));
		} else {
			req.is_exclusive_owner = 1;
		}
		dma_buf_put(dmabuf);
		if (copy_to_user(uarg, &req, sizeof(req)))
			return -EFAULT;
		return 0;
	}
	case K70_MEM_BUF_IOC_ALLOC:
	case K70_MEM_BUF_IOC_RETRIEVE:
		pr_warn_ratelimited("K70MEMBUF: unsupported ioctl 0x%x\n", cmd);
		return -EOPNOTSUPP;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations k70_membuf_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = k70_membuf_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static struct miscdevice k70_membuf_miscdev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "membuf",
	.fops = &k70_membuf_fops,
};

static int __init k70_membuf_uapi_init(void)
{
	size_t i;
	int ret;

	ret = misc_register(&k70_membuf_miscdev);
	if (ret) {
		pr_err("K70MEMBUF: misc_register /dev/membuf failed: %d\n", ret);
		return ret;
	}

	ret = alloc_chrdev_region(&k70_vm_devt, 0, ARRAY_SIZE(k70_vm_table),
				  "mem_buf_vm");
	if (ret) {
		pr_err("K70MEMBUF: alloc_chrdev_region failed: %d\n", ret);
		misc_deregister(&k70_membuf_miscdev);
		return ret;
	}

	cdev_init(&k70_vm_cdev, &k70_vm_fops);
	k70_vm_cdev.owner = THIS_MODULE;
	ret = cdev_add(&k70_vm_cdev, k70_vm_devt, ARRAY_SIZE(k70_vm_table));
	if (ret) {
		pr_err("K70MEMBUF: cdev_add failed: %d\n", ret);
		unregister_chrdev_region(k70_vm_devt, ARRAY_SIZE(k70_vm_table));
		misc_deregister(&k70_membuf_miscdev);
		return ret;
	}

	k70_vm_class = class_create("mem_buf_vm");
	if (IS_ERR(k70_vm_class)) {
		ret = PTR_ERR(k70_vm_class);
		pr_err("K70MEMBUF: class_create failed: %d\n", ret);
		cdev_del(&k70_vm_cdev);
		unregister_chrdev_region(k70_vm_devt, ARRAY_SIZE(k70_vm_table));
		misc_deregister(&k70_membuf_miscdev);
		return ret;
	}

	for (i = 0; i < ARRAY_SIZE(k70_vm_table); i++) {
		struct device *dev = device_create(k70_vm_class, NULL,
						   MKDEV(MAJOR(k70_vm_devt), i),
						   NULL, "%s",
						   k70_vm_table[i].name);
		if (IS_ERR(dev))
			pr_err("K70MEMBUF: device_create %s failed: %ld\n",
			       k70_vm_table[i].name, PTR_ERR(dev));
	}

	pr_info("K70MEMBUF: /dev/membuf and %zu /dev/mem_buf_vm/* nodes registered\n",
		ARRAY_SIZE(k70_vm_table));
	return 0;
}

module_init(system_heap_create);
MODULE_LICENSE("GPL v2");
MODULE_IMPORT_NS("DMA_BUF");
MODULE_IMPORT_NS("DMA_BUF_HEAP");
