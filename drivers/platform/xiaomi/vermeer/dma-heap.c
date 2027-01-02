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
#include <linux/of.h>
#include <linux/printk.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/swiotlb.h>
#include <linux/vmalloc.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/vermeer_diag.h>
#include <linux/vermeer_display.h>
#include <linux/vermeer_gpu.h>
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

#include "../../../dma-buf/heaps/system_heap_internal.h"

/* Keep the original exporter identity for recycling and ACL validation. */
static const struct dma_buf_ops *system_buf_ops __ro_after_init;
static const struct dma_heap_ops_ext *system_ops __ro_after_init;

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
		buffer->nr_acl_entries = 0;
		buffer->memparcel_hdl = 0;
	}
	return first_err;
}

/* Returning true means no pages may go back to the buddy allocator. */
bool vermeer_heap_release(struct system_heap_buffer *buffer)
{
	struct sg_table *table = &buffer->sg_table;
	int rc = system_heap_reclaim_lent(buffer);

	if (rc) {
		pr_err("mem_buf: leaking %lu bytes after reclaim err=%d\n",
		       buffer->len, rc);
		return true;
	}
	if (buffer->cma_pages)
		cma_release(dev_get_cma_area(NULL), buffer->cma_pages,
			    buffer->len >> PAGE_SHIFT);
	else if (buffer->is_contiguous)
		free_pages_exact(page_address(sg_page(table->sgl)), buffer->len);
	else
		return false;
	return true;
}

int vermeer_heap_mmap(struct sg_table *table, struct vm_area_struct *vma)
{
	unsigned long addr = vma->vm_start;
	int ret;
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
		return system_ops->ops.allocate(heap, size, fd_flags, heap_flags);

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
	exp_info.ops = system_buf_ops;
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

	if (dmabuf->ops != system_buf_ops)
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
		buffer->nr_acl_entries = arg->nr_acl_entries;
		memcpy(buffer->lent_vmid_list, arg->vmids,
		       sizeof(buffer->lent_vmid_list[0]) * arg->nr_acl_entries);
		memcpy(buffer->lent_perm_list, arg->perms,
		       sizeof(buffer->lent_perm_list[0]) * arg->nr_acl_entries);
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
#define K70_VMID_CP_SEC_DISPLAY	0x11
#define K70_VMID_CP_CAMERA_PREVIEW	0x1d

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
#define K70_SEC_FLAG_CP_CAMERA_PREVIEW	BIT(5)
#define K70_SEC_FLAG_CP_PIXEL_RO	BIT(6)
#define K70_SEC_FLAG_ALL		(K70_SEC_FLAG_HLOS_READ | \
					 K70_SEC_FLAG_TZ | \
					 K70_SEC_FLAG_CP_PIXEL | \
					 K70_SEC_FLAG_CP_NON_PIXEL | \
					 K70_SEC_FLAG_CP_CAMERA | \
					 K70_SEC_FLAG_CP_CAMERA_PREVIEW | \
					 K70_SEC_FLAG_CP_PIXEL_RO)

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
	u32 perms[K70_SEC_MAX_VMIDS];
	u64 src_mask;
	bool pixel_rw;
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
				 u32 *out, u32 *out_perms)
{
	int n = 0;

	if (hweight64(heap_flags & K70_SEC_FLAG_ALL) > K70_SEC_MAX_VMIDS ||
	    ((heap_flags & K70_SEC_FLAG_CP_PIXEL) && (heap_flags & K70_SEC_FLAG_CP_PIXEL_RO)))
		return -EINVAL;

	if (!(heap_flags & K70_SEC_FLAG_ALL)) {
		if (nr_def > K70_SEC_MAX_VMIDS)
			return -EINVAL;
		for (n = 0; n < nr_def; n++) {
			out[n] = def[n];
			out_perms[n] = K70_PERM_RW;
		}
		return n;
	}

	if (heap_flags & K70_SEC_FLAG_HLOS_READ) {
		out[n] = K70_VMID_HLOS;
		out_perms[n++] = K70_PERM_RWX;
	}
	if (heap_flags & K70_SEC_FLAG_TZ) {
		out[n] = K70_VMID_TZ;
		out_perms[n++] = K70_PERM_RW;
	}
	if (heap_flags & K70_SEC_FLAG_CP_PIXEL) {
		out[n] = K70_VMID_CP_PIXEL;
		out_perms[n++] = K70_PERM_RW;
	} else if (heap_flags & K70_SEC_FLAG_CP_PIXEL_RO) {
		out[n] = K70_VMID_CP_PIXEL;
		out_perms[n++] = K70_PERM_READ;
	}
	if (heap_flags & K70_SEC_FLAG_CP_NON_PIXEL) {
		out[n] = K70_VMID_CP_NON_PIXEL;
		out_perms[n++] = K70_PERM_RW;
	}
	if (heap_flags & K70_SEC_FLAG_CP_CAMERA) {
		out[n] = K70_VMID_CP_CAMERA;
		out_perms[n++] = K70_PERM_RW;
	}
	if (heap_flags & K70_SEC_FLAG_CP_CAMERA_PREVIEW) {
		out[n] = K70_VMID_CP_CAMERA_PREVIEW;
		out_perms[n++] = K70_PERM_READ;
	}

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
			pr_err_ratelimited("K70SEC: assign sg%d len=%u nr=%d rc=%d\n",
					   i, sg->length, nr, ret);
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

	if (vermeer_gpu_secure_device(attachment->dev) &&
	    (!buffer->pixel_rw || buffer->src_mask != BIT_ULL(K70_VMID_CP_PIXEL)))
		return -EACCES;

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

bool k70_dmabuf_is_secure(struct dma_buf *dmabuf)
{
	return dmabuf && dmabuf->ops == &k70_secure_buf_ops;
}
EXPORT_SYMBOL_GPL(k70_dmabuf_is_secure);

bool k70_dmabuf_is_secure_cam(struct dma_buf *dmabuf)
{
	struct k70_secure_buffer *buffer;
	int i;

	if (!k70_dmabuf_is_secure(dmabuf))
		return false;
	buffer = dmabuf->priv;
	if (!buffer)
		return false;
	for (i = 0; i < buffer->nr_vmids && i < K70_SEC_MAX_VMIDS; i++) {
		if (buffer->vmids[i] == K70_VMID_CP_CAMERA_PREVIEW)
			return true;
	}
	return false;
}
EXPORT_SYMBOL_GPL(k70_dmabuf_is_secure_cam);

phys_addr_t k70_dmabuf_secure_phys(struct dma_buf *dmabuf)
{
	struct k70_secure_buffer *buffer;

	if (!k70_dmabuf_is_secure(dmabuf))
		return 0;
	buffer = dmabuf->priv;
	if (!buffer || !buffer->table.sgl)
		return 0;
	return sg_phys(buffer->table.sgl);
}
EXPORT_SYMBOL_GPL(k70_dmabuf_secure_phys);

bool k70_dmabuf_is_exclusive_owner(struct dma_buf *dmabuf)
{
	if (!dmabuf)
		return true;
	if (dmabuf->ops == &k70_secure_buf_ops) {
		struct k70_secure_buffer *sbuf = dmabuf->priv;

		return sbuf && READ_ONCE(sbuf->src_mask) == BIT_ULL(K70_VMID_HLOS);
	}
	if (dmabuf->ops == system_buf_ops) {
		struct system_heap_buffer *buffer = dmabuf->priv;

		return buffer && (!READ_ONCE(buffer->lent) ||
				  READ_ONCE(buffer->lent_vmids) == BIT_ULL(QCOM_SCM_VMID_HLOS));
	}
	return true;
}
EXPORT_SYMBOL_GPL(k70_dmabuf_is_exclusive_owner);

int k70_dmabuf_copy_vmperm(struct dma_buf *dmabuf, int **vmids, int **perms,
			   int *nr_acl_entries)
{
	int *v, *p, n, i;

	if (!dmabuf || !vmids || !perms || !nr_acl_entries)
		return -EINVAL;

	if (dmabuf->ops == &k70_secure_buf_ops) {
		struct k70_secure_buffer *sbuf = dmabuf->priv;

		if (!sbuf)
			return -ENOENT;
		mutex_lock(&sbuf->lock);
		if (sbuf->src_mask == BIT_ULL(K70_VMID_HLOS)) {
			mutex_unlock(&sbuf->lock);
			return -ENOENT;
		}
		n = sbuf->nr_vmids;
		if (n <= 0 || n > K70_SEC_MAX_VMIDS) {
			mutex_unlock(&sbuf->lock);
			return -EINVAL;
		}
		v = kcalloc(n, sizeof(*v), GFP_KERNEL);
		p = kcalloc(n, sizeof(*p), GFP_KERNEL);
		if (!v || !p) {
			mutex_unlock(&sbuf->lock);
			kfree(v);
			kfree(p);
			return -ENOMEM;
		}
		for (i = 0; i < n; i++) {
			v[i] = sbuf->vmids[i];
			p[i] = sbuf->perms[i];
		}
		mutex_unlock(&sbuf->lock);
		*vmids = v;
		*perms = p;
		*nr_acl_entries = n;
		return 0;
	}

	if (dmabuf->ops == system_buf_ops) {
		struct system_heap_buffer *buffer = dmabuf->priv;

		if (!buffer)
			return -ENOENT;
		mutex_lock(&buffer->lock);
		if (!buffer->lent ||
		    buffer->lent_vmids == BIT_ULL(QCOM_SCM_VMID_HLOS)) {
			mutex_unlock(&buffer->lock);
			return -ENOENT;
		}
		n = buffer->nr_acl_entries;
		if (n <= 0 || n > ARRAY_SIZE(buffer->lent_vmid_list)) {
			mutex_unlock(&buffer->lock);
			return -EINVAL;
		}
		v = kcalloc(n, sizeof(*v), GFP_KERNEL);
		p = kcalloc(n, sizeof(*p), GFP_KERNEL);
		if (!v || !p) {
			mutex_unlock(&buffer->lock);
			kfree(v);
			kfree(p);
			return -ENOMEM;
		}
		for (i = 0; i < n; i++) {
			v[i] = buffer->lent_vmid_list[i];
			p[i] = buffer->lent_perm_list[i];
		}
		mutex_unlock(&buffer->lock);
		*vmids = v;
		*perms = p;
		*nr_acl_entries = n;
		return 0;
	}

	return -ENOENT;
}
EXPORT_SYMBOL_GPL(k70_dmabuf_copy_vmperm);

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
	u32 perms[K70_SEC_MAX_VMIDS];
	int nr_vmids;

	len = PAGE_ALIGN(len);
	if (!len)
		return ERR_PTR(-EINVAL);

	pr_info("K70SEC: enter heap=%s len=%lu flags=0x%llx\n",
		dma_heap_get_name(heap), len, heap_flags);

	nr_vmids = k70_secure_pick_vmids(heap_flags, def_vmids, nr_def, vmids,
					 perms);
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

	/*
	 * One contiguous region: cam_smmu secure mapping only consumes sg[0],
	 * and DPU SSPP_SRC*_ADDR direct-PA scanout for CP_CAMERA_PREVIEW is
	 * limited to 32-bit physical addresses (< 4 GiB).
	 */
	{
		gfp_t gfp = GFP_KERNEL | __GFP_ZERO;

		for (i = 0; i < nr_vmids; i++) {
			if (vmids[i] == K70_VMID_CP_CAMERA_PREVIEW) {
				gfp |= GFP_DMA32;
				break;
			}
		}
		buffer->vaddr = alloc_pages_exact(len, gfp);
	}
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
		vm[i].perm = perms[i];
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

	buffer->pixel_rw = nr_vmids == 1 && vmids[0] == K70_VMID_CP_PIXEL &&
			   perms[0] == K70_PERM_RW;
	buffer->nr_vmids = nr_vmids;
	memcpy(buffer->vmids, vmids, sizeof(vmids[0]) * nr_vmids);
	memcpy(buffer->perms, perms, sizeof(perms[0]) * nr_vmids);
	buffer->src_mask = BIT(K70_VMID_HLOS);

	k70_xpu_prep_pages(&buffer->table);

	ret = k70_secure_assign(buffer, &buffer->src_mask, vm, nr_vmids);
	if (ret) {
		/*
		 * Never retry with a different set of owners. Consumers choose
		 * a translation domain based on the requested ACL.
		 */
		k70_xpu_restore_pages(&buffer->table);
		pr_err_ratelimited("K70SEC: assign failed heap=%s rc=%d\n",
				   dma_heap_get_name(heap), ret);
		goto err_put_dmabuf;
	}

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
	{ "qcom,cp_spss_hlos_shared", 0x24 },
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

	if (dmabuf->ops == system_buf_ops) {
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
		if (dmabuf->ops == system_buf_ops) {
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
		if (dmabuf->ops == system_buf_ops) {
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

void __init vermeer_heap_init(const struct dma_heap_ops_ext *cached,
			      const struct dma_heap_ops_ext *uncached,
			      const struct dma_buf_ops *buf_ops)
{
	struct dma_heap_export_info_ext info = { .ops = cached };
	struct dma_heap *alias;
	int ret = 0;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;
	system_buf_ops = buf_ops;
	system_ops = cached;
	info.name = "qcom,system";
	alias = dma_heap_add_ext(&info);
	if (IS_ERR(alias))
		ret = PTR_ERR(alias);
	info.name = "qcom,display";
	info.ops = &qcom_display_heap_ops;
	alias = dma_heap_add_ext(&info);
	if (IS_ERR(alias))
		ret = PTR_ERR(alias);
	info.name = "qcom,system-uncached";
	info.ops = uncached;
	alias = dma_heap_add_ext(&info);
	if (IS_ERR(alias))
		ret = PTR_ERR(alias);
	else
		dma_coerce_mask_and_coherent(dma_heap_get_dev(alias), DMA_BIT_MASK(64));
	vermeer_ice_note("qheaps(rc=%d); ", ret);
	vermeer_secure_heaps_register();
	k70_membuf_uapi_init();
}
