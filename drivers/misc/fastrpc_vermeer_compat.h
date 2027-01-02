/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __FASTRPC_VERMEER_COMPAT_H__
#define __FASTRPC_VERMEER_COMPAT_H__

#include <linux/completion.h>
#include <linux/types.h>
#include <uapi/misc/fastrpc.h>

/* Freeze an outstanding listener in place so its reverse RPC survives thaw. */
static inline int vermeer_rpc_wait(struct completion *done, bool freezable)
{
	if (freezable)
		return wait_for_completion_state(done, TASK_INTERRUPTIBLE | TASK_FREEZABLE);
	return wait_for_completion_interruptible(done);
}

struct fastrpc_channel_ctx;
struct fastrpc_user;

#ifdef CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
struct vermeer_rpc_stats {
	u32 waiting, clients, release;
	u32 handle, sc;
};

void fastrpc_compat_snapshot(struct fastrpc_channel_ctx *cctx, struct vermeer_rpc_stats *stats);
void vermeer_adsprpc_snapshot(const char *phase, u32 seq);
#endif

void vermeer_adsprpc_adsp_probe(struct fastrpc_channel_ctx *cctx);
void vermeer_adsprpc_adsp_remove(struct fastrpc_channel_ctx *cctx);
void vermeer_adsprpc_cdsp_probe(struct fastrpc_channel_ctx *cctx);
void vermeer_adsprpc_cdsp_remove(struct fastrpc_channel_ctx *cctx);

struct fastrpc_user *fastrpc_compat_open_user(struct fastrpc_channel_ctx *cctx,
					      bool secure, bool vermeer_cdsp);
void fastrpc_compat_release_user(struct fastrpc_user *fl);
bool fastrpc_compat_channel_ready(struct fastrpc_channel_ctx *cctx);
int fastrpc_compat_init_attach(struct fastrpc_user *fl, int pd);
int fastrpc_compat_init_create(struct fastrpc_user *fl,
			       const struct fastrpc_init_create *init);
int fastrpc_compat_invoke(struct fastrpc_user *fl, u32 handle, u32 sc,
			  struct fastrpc_invoke_args *args);
int fastrpc_compat_mmap(struct fastrpc_user *fl,
			struct fastrpc_req_mmap *req);
int fastrpc_compat_map_pages(struct fastrpc_user *fl, struct fastrpc_req_mmap *req);
int fastrpc_compat_unmap_buffer(struct fastrpc_user *fl,
				const struct fastrpc_req_munmap *req, bool *missing);
int fastrpc_compat_unmap_pages(struct fastrpc_user *fl, const struct fastrpc_req_munmap *req);
int fastrpc_compat_mem_map(struct fastrpc_user *fl,
			   struct fastrpc_mem_map *req);
int fastrpc_compat_mem_unmap(struct fastrpc_user *fl,
			     const struct fastrpc_mem_unmap *req);
int fastrpc_compat_get_dsp_info(struct fastrpc_user *fl,
				struct fastrpc_ioctl_capability *cap);
#else
static inline void vermeer_adsprpc_adsp_probe(struct fastrpc_channel_ctx *cctx)
{
}

static inline void vermeer_adsprpc_adsp_remove(struct fastrpc_channel_ctx *cctx)
{
}

static inline void vermeer_adsprpc_cdsp_probe(struct fastrpc_channel_ctx *cctx)
{
}

static inline void vermeer_adsprpc_cdsp_remove(struct fastrpc_channel_ctx *cctx)
{
}
#endif

#endif /* __FASTRPC_VERMEER_COMPAT_H__ */
