#ifndef __SMCINVOKE_COMPAT_MEM_BUF_H
#define __SMCINVOKE_COMPAT_MEM_BUF_H
#include <linux/types.h>
struct dma_buf;

bool mem_buf_dma_buf_exclusive_owner(struct dma_buf *dmabuf);
int mem_buf_dma_buf_copy_vmperm(struct dma_buf *dmabuf, int **vmids,
		int **perms, int *nr_acl_entries);
typedef int (*mem_buf_dma_buf_destructor)(void *dtor_data);
int mem_buf_dma_buf_set_destructor(struct dma_buf *dmabuf,
		mem_buf_dma_buf_destructor dtor, void *dtor_data);
#endif
