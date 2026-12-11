// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal 6.18 compatibility layer for the Qualcomm smcinvoke driver.
 *
 * The vendor driver normally sits on qtee_shmbridge + mem-buf.  This kernel
 * has neither, but it does have qcom_scm_qtee_* and coherent DMA.  Since the
 * firmware on this target accepts plain non-secure physical buffers, the
 * bridge path is deliberately disabled and coherent DMA is used for the
 * inbound/outbound message buffers.
 */
#include <linux/dma-mapping.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/types.h>

#include "smcinvoke_compat.h"
#include "compat/linux/qcom_scm.h"
#include "compat/linux/qtee_shmbridge.h"
#include "compat/linux/mem-buf.h"
#include "smcinvoke_object.h"

static struct device *smcinvoke_dma_dev;

void smcinvoke_compat_set_device(struct device *dev)
{
	smcinvoke_dma_dev = dev;
}
EXPORT_SYMBOL_GPL(smcinvoke_compat_set_device);

int qcom_scm_invoke_smc(phys_addr_t in_buf, size_t in_buf_size,
		phys_addr_t out_buf, size_t out_buf_size, int32_t *result,
		u64 *response_type, unsigned int *data)
{
	u64 res = 0, rsp = 0;
	int ret;

	ret = qcom_scm_qtee_invoke_smc(in_buf, in_buf_size, out_buf,
				       out_buf_size, &res, &rsp);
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
	/* The legacy SMC ABI is not wired up in this tree. */
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL_GPL(qcom_scm_invoke_smc_legacy);

int qcom_scm_invoke_callback_response(phys_addr_t out_buf,
		size_t out_buf_size, int32_t *result, u64 *response_type,
		unsigned int *data)
{
	u64 res = 0, rsp = 0;
	int ret;

	ret = qcom_scm_qtee_callback_response(out_buf, out_buf_size, &res, &rsp);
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
	return -EOPNOTSUPP;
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
	void *vaddr;
	phys_addr_t paddr;

	if (!smcinvoke_dma_dev)
		return -EPROBE_DEFER;

	aligned = PAGE_ALIGN(size);
	vaddr = dma_alloc_coherent(smcinvoke_dma_dev, aligned, &paddr,
				   GFP_KERNEL);
	if (!vaddr)
		return -ENOMEM;

	shm->vaddr = vaddr;
	shm->paddr = paddr;
	shm->size = aligned;
	return 0;
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_allocate_shm);

void qtee_shmbridge_free_shm(struct qtee_shm *shm)
{
	if (shm && shm->vaddr)
		dma_free_coherent(smcinvoke_dma_dev, shm->size, shm->vaddr,
				  shm->paddr);
	if (shm) {
		shm->vaddr = NULL;
		shm->paddr = 0;
		shm->size = 0;
	}
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_free_shm);

void qtee_shmbridge_flush_shm_buf(struct qtee_shm *shm)
{
	/* dma_alloc_coherent() memory does not need cache maintenance. */
}
EXPORT_SYMBOL_GPL(qtee_shmbridge_flush_shm_buf);

void qtee_shmbridge_inv_shm_buf(struct qtee_shm *shm)
{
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
	return -EOPNOTSUPP;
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
