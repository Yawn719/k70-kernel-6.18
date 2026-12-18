// SPDX-License-Identifier: GPL-2.0-only
/*
 * 6.18 compatibility layer for the Qualcomm smcinvoke driver.
 *
 * Matches stock SM8550 qcom-scm.ko (qtee_shmbridge_probe / allocate_shm):
 * allocates Normal Write-Back Cacheable (Inner-Shareable) memory via
 * __get_free_pages() backed by a gen_pool, and zeroes every allocation.
 * QTEE on SM8550 accesses HLOS shared buffers cache-coherently; using
 * dma_alloc_coherent() on a non-coherent device creates a Normal-NC vs
 * Normal-WB-WA attribute mismatch that breaks callback round-trips.
 */
#include <asm/barrier.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/errno.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/genalloc.h>
#include <linux/gfp.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/types.h>

#include "smcinvoke_compat.h"
#include "compat/linux/qcom_scm.h"
#include "compat/linux/qtee_shmbridge.h"
#include "compat/linux/mem-buf.h"
#include "smcinvoke_object.h"

static struct device *smcinvoke_dma_dev;
static struct gen_pool *smcinvoke_shm_pool;
static void *smcinvoke_pool_vaddr;
static phys_addr_t smcinvoke_pool_paddr;
static size_t smcinvoke_pool_size;

void smcinvoke_compat_set_device(struct device *dev)
{
	size_t sizes[] = { SZ_4M, SZ_2M, SZ_1M };
	unsigned long va = 0;
	size_t sz = 0;
	int i, ret;

	smcinvoke_dma_dev = dev;
	if (smcinvoke_shm_pool)
		return;

	for (i = 0; i < ARRAY_SIZE(sizes); i++) {
		unsigned int order = get_order(sizes[i]);

		va = __get_free_pages(GFP_KERNEL | __GFP_COMP | __GFP_ZERO |
				      GFP_DMA32, order);
		if (!va)
			va = __get_free_pages(GFP_KERNEL | __GFP_COMP |
					      __GFP_ZERO, order);
		if (va) {
			sz = sizes[i];
			break;
		}
	}
	if (!va) {
		pr_err("K70SHM: failed to alloc cached pool\n");
		return;
	}

	smcinvoke_shm_pool = gen_pool_create(PAGE_SHIFT, -1);
	if (!smcinvoke_shm_pool) {
		free_pages(va, get_order(sz));
		pr_err("K70SHM: gen_pool_create failed\n");
		return;
	}
	gen_pool_set_algo(smcinvoke_shm_pool, gen_pool_best_fit, NULL);

	smcinvoke_pool_vaddr = (void *)va;
	smcinvoke_pool_paddr = virt_to_phys(smcinvoke_pool_vaddr);
	smcinvoke_pool_size = sz;

	ret = gen_pool_add_virt(smcinvoke_shm_pool, va, smcinvoke_pool_paddr,
				sz, -1);
	if (ret) {
		gen_pool_destroy(smcinvoke_shm_pool);
		smcinvoke_shm_pool = NULL;
		free_pages(va, get_order(sz));
		smcinvoke_pool_vaddr = NULL;
		smcinvoke_pool_paddr = 0;
		smcinvoke_pool_size = 0;
		pr_err("K70SHM: gen_pool_add_virt failed %d\n", ret);
		return;
	}

	pr_info("K70SHM: cached pool ready pa=%pa size=%zu\n",
		&smcinvoke_pool_paddr, smcinvoke_pool_size);
}
EXPORT_SYMBOL_GPL(smcinvoke_compat_set_device);

int qcom_scm_invoke_smc(phys_addr_t in_buf, size_t in_buf_size,
		phys_addr_t out_buf, size_t out_buf_size, int32_t *result,
		u64 *response_type, unsigned int *data)
{
	u64 res = 0, rsp = 0;
	int ret;

	dsb(ish);
	ret = qcom_scm_qtee_invoke_smc(in_buf, in_buf_size, out_buf,
				       out_buf_size, &res, &rsp);
	dsb(ish);
	if (result)
		*result = (int32_t)res;
	if (response_type)
		*response_type = rsp;
	if (data)
		*data = 0;
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_scm_invoke_smc);

int qcom_scm_invoke_smc_legacy(phys_addr_t in_buf, size_t in_buf_size,
		phys_addr_t out_buf, size_t out_buf_size, int32_t *result,
		u64 *response_type, unsigned int *data)
{
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL_GPL(qcom_scm_invoke_smc_legacy);

int qcom_scm_invoke_callback_response(phys_addr_t out_buf,
		size_t out_buf_size, int32_t *result, u64 *response_type,
		unsigned int *data)
{
	u64 res = 0, rsp = 0;
	int ret;

	dsb(ish);
	ret = qcom_scm_qtee_callback_response(out_buf, out_buf_size, &res, &rsp);
	dsb(ish);
	if (result)
		*result = (int32_t)res;
	if (response_type)
		*response_type = rsp;
	if (data)
		*data = 0;
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_scm_invoke_callback_response);

bool qtee_shmbridge_is_enabled(void)
{
	return false;
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_is_enabled);

int32_t qtee_shmbridge_query(phys_addr_t paddr)
{
	return 0;
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_query);

int32_t qtee_shmbridge_register(phys_addr_t paddr, size_t size,
		uint32_t *ns_vmid_list, uint32_t *ns_vm_perm_list,
		uint32_t ns_vmid_num, uint32_t tz_perm, uint64_t *handle)
{
	return 0;
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_register);

int32_t qtee_shmbridge_deregister(uint64_t handle)
{
	return 0;
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_deregister);

int32_t qtee_shmbridge_allocate_shm(size_t size, struct qtee_shm *shm)
{
	size_t aligned;
	unsigned long va = 0;
	phys_addr_t pa = 0;

	if (!smcinvoke_dma_dev || !shm || !size)
		return -EINVAL;

	aligned = PAGE_ALIGN(size);
	if (smcinvoke_shm_pool) {
		va = gen_pool_alloc(smcinvoke_shm_pool, aligned);
		if (va) {
			pa = gen_pool_virt_to_phys(smcinvoke_shm_pool, va);
			memset((void *)va, 0, aligned);
			shm->vaddr = (void *)va;
			shm->paddr = pa;
			shm->size = aligned;
			shm->from_pool = true;
			return 0;
		}
	}

	va = __get_free_pages(GFP_KERNEL | __GFP_COMP | __GFP_ZERO | GFP_DMA32,
			      get_order(aligned));
	if (!va)
		va = __get_free_pages(GFP_KERNEL | __GFP_COMP | __GFP_ZERO,
				      get_order(aligned));
	if (!va)
		return -ENOMEM;

	shm->vaddr = (void *)va;
	shm->paddr = virt_to_phys(shm->vaddr);
	shm->size = aligned;
	shm->from_pool = false;
	return 0;
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_allocate_shm);

void qtee_shmbridge_free_shm(struct qtee_shm *shm)
{
	if (shm && shm->vaddr) {
		if (shm->from_pool && smcinvoke_shm_pool)
			gen_pool_free(smcinvoke_shm_pool,
				      (unsigned long)shm->vaddr, shm->size);
		else
			free_pages((unsigned long)shm->vaddr,
				   get_order(shm->size));
	}
	if (shm) {
		shm->vaddr = NULL;
		shm->paddr = 0;
		shm->size = 0;
		shm->from_pool = false;
	}
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_free_shm);

void qtee_shmbridge_flush_shm_buf(struct qtee_shm *shm)
{
	dsb(ish);
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_flush_shm_buf);

void qtee_shmbridge_inv_shm_buf(struct qtee_shm *shm)
{
	dsb(ish);
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_inv_shm_buf);

bool mem_buf_dma_buf_exclusive_owner(struct dma_buf *dmabuf)
{
	return true;
}
EXPORT_SYMBOL_GPL(mem_buf_dma_buf_exclusive_owner);

int mem_buf_dma_buf_copy_vmperm(struct dma_buf *dmabuf, int **vmids,
		int **perms, int *nr_acl_entries)
{
	int *v, *p;

	v = kzalloc(sizeof(*v), GFP_KERNEL);
	p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (!v || !p) {
		kfree(v);
		kfree(p);
		return -ENOMEM;
	}
	*v = QCOM_SCM_VMID_HLOS;
	*p = QCOM_SCM_PERM_RW;
	*vmids = v;
	*perms = p;
	*nr_acl_entries = 1;
	return 0;
}
EXPORT_SYMBOL_GPL(mem_buf_dma_buf_copy_vmperm);

int mem_buf_dma_buf_set_destructor(struct dma_buf *dmabuf,
		mem_buf_dma_buf_destructor dtor, void *dtor_data)
{
	return 0;
}
EXPORT_SYMBOL_GPL(mem_buf_dma_buf_set_destructor);

int get_root_obj(struct Object *rootObj)
{
	/* ADCI is optional; normal smcinvoke invokes do not need this thread. */
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL_GPL(get_root_obj);

MODULE_IMPORT_NS("DMA_BUF");
