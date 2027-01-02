// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2013 ARM Limited */
#include <linux/device.h>
#include <linux/iommu.h>
#include <linux/of.h>
#include <linux/overflow.h>
#include <linux/slab.h>

#include "smmu.h"

int vermeer_smmu_window(struct device *dev, struct iommu_domain *domain)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;

	/*
	 * Honor the context bank's DT DMA window. Keep the 0x5fffffff cap for
	 * context banks without qcom,iommu-vmid except venus_ns_pixel, whose
	 * 4K P010 buffers (32 MiB aligned) exhaust 1.5 GiB alongside
	 * concurrent sessions such as the dynamic wallpaper.
	 */
	if (of_device_is_compatible(dev->of_node, "qcom,msm-cvp,context-bank") ||
	    of_device_is_compatible(dev->of_node, "qcom,msm-vidc,context-bank") ||
	    of_device_is_compatible(dev->of_node, "qcom,smmu_sde_sec")) {
		u32 pool[2];
		u64 end;
		bool is_vidc_ns_pixel =
			of_device_is_compatible(dev->of_node, "qcom,msm-vidc,context-bank") &&
			!of_property_match_string(dev->of_node, "label", "venus_ns_pixel");

		ret = of_property_read_u32_array(dev->of_node,
				"qcom,iommu-dma-addr-pool", pool, ARRAY_SIZE(pool));
		if (ret)
			return ret;

		end = (u64)pool[0] + pool[1] - 1;
		if (!is_vidc_ns_pixel &&
		    !of_property_present(dev->of_node, "qcom,iommu-vmid"))
			end = min_t(u64, end, 0x5fffffffULL);
		if (!pool[1] || !IS_ALIGNED(pool[0], SZ_4K) ||
		    !IS_ALIGNED(pool[1], SZ_4K) ||
		    pool[0] < domain->geometry.aperture_start ||
		    end < pool[0] || end > domain->geometry.aperture_end)
			return -EINVAL;
		domain->geometry.aperture_start = pool[0];
		domain->geometry.aperture_end = end;
	}
	return 0;
}

void vermeer_smmu_reserve(struct device *dev, struct list_head *head)
{
	struct device_node *np = dev->of_node;
	const __be32 *p, *end;
	int len, naddr, nsize;
	struct iommu_resv_region *curr, *prev, *tmp, *rgn;
	LIST_HEAD(pool_list);
	LIST_HEAD(resv_list);

	if (!np || !of_machine_is_compatible("xiaomi,vermeer"))
		return;

	p = of_get_property(np, "qcom,iommu-dma-addr-pool", &len);
	if (!p)
		return;

	len /= sizeof(u32);
	naddr = of_n_addr_cells(np);
	nsize = of_n_size_cells(np);
	if (naddr < 1 || naddr > 2 || nsize < 1 || nsize > 2 || len % (naddr + nsize))
		return;

	end = p + len;
	while (p < end) {
		u64 start = of_read_number(p, naddr);
		u64 length = of_read_number(p + naddr, nsize);
		u64 stop;

		p += naddr + nsize;
		if (!length)
			continue;
		if (check_add_overflow(start, length - 1, &stop))
			goto err_free_pool;

		list_for_each_entry(curr, &pool_list, list) {
			if (stop >= curr->start &&
			    start <= curr->start + (curr->length - 1))
				goto err_free_pool;
			if (start < curr->start)
				break;
		}
		rgn = iommu_alloc_resv_region(start, length, 0,
					      IOMMU_RESV_RESERVED, GFP_KERNEL);
		if (!rgn)
			goto err_free_pool;
		list_add_tail(&rgn->list, &curr->list);
	}

	if (list_empty(&pool_list))
		return;

	/* Reserve [0, first_start), inter-pool gaps, and [last_end, U64_MAX]. */
	curr = list_first_entry(&pool_list, struct iommu_resv_region, list);
	if (curr->start > 0) {
		rgn = iommu_alloc_resv_region(0, curr->start, 0,
					      IOMMU_RESV_RESERVED, GFP_KERNEL);
		if (!rgn)
			goto err_free_all;
		list_add_tail(&rgn->list, &resv_list);
	}

	prev = NULL;
	list_for_each_entry(curr, &pool_list, list) {
		if (prev) {
			u64 gap_start = prev->start + prev->length;
			u64 gap_len = curr->start - gap_start;

			if (gap_len) {
				rgn = iommu_alloc_resv_region(gap_start, gap_len,
							      0, IOMMU_RESV_RESERVED,
							      GFP_KERNEL);
				if (!rgn)
					goto err_free_all;
				list_add_tail(&rgn->list, &resv_list);
			}
		}
		prev = curr;
	}

	if (prev && U64_MAX - prev->start >= prev->length) {
		u64 tail_start = prev->start + prev->length;
		u64 tail_len = -tail_start;

		if (tail_len) {
			rgn = iommu_alloc_resv_region(tail_start, tail_len, 0,
						      IOMMU_RESV_RESERVED, GFP_KERNEL);
			if (!rgn)
				goto err_free_all;
			list_add_tail(&rgn->list, &resv_list);
		}
	}

	list_splice(&resv_list, head);
	goto err_free_pool;

err_free_all:
	list_for_each_entry_safe(curr, tmp, &resv_list, list) {
		list_del(&curr->list);
		kfree(curr);
	}
err_free_pool:
	list_for_each_entry_safe(curr, tmp, &pool_list, list) {
		list_del(&curr->list);
		kfree(curr);
	}
}
