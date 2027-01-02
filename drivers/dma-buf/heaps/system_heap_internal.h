/* SPDX-License-Identifier: GPL-2.0 */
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

#ifndef _SYSTEM_HEAP_INTERNAL_H
#define _SYSTEM_HEAP_INTERNAL_H

#include <linux/dma-heap.h>
#include <linux/scatterlist.h>

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_DMABUF_HEAPS_SYSTEM)
#define VERMEER_SYSTEM_HEAP
#endif

struct system_heap_buffer {
	struct dma_heap *heap;
	struct list_head attachments;
	struct mutex lock;
	unsigned long len;
	struct sg_table sg_table;
	int vmap_cnt;
	void *vaddr;

	bool uncached;
#ifdef VERMEER_SYSTEM_HEAP
	bool lent;
	bool xpu_unmapped;
	bool is_contiguous;
	struct page *cma_pages;
	u64 lent_vmids;
	unsigned int nr_acl_entries;
	int lent_vmid_list[16];
	int lent_perm_list[16];
	u64 memparcel_hdl;
#endif
};

static inline int dup_sg_table(struct sg_table *from, struct sg_table *to)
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

#ifdef VERMEER_SYSTEM_HEAP
void vermeer_heap_init(const struct dma_heap_ops_ext *cached,
		       const struct dma_heap_ops_ext *uncached,
		       const struct dma_buf_ops *buf_ops);
bool vermeer_heap_release(struct system_heap_buffer *buffer);
int vermeer_heap_mmap(struct sg_table *table, struct vm_area_struct *vma);
static inline bool system_heap_cpu_blocked(struct system_heap_buffer *buffer)
{
	return buffer->xpu_unmapped;
}
#else
static inline bool system_heap_cpu_blocked(struct system_heap_buffer *buffer)
{
	return false;
}
#endif

#endif
