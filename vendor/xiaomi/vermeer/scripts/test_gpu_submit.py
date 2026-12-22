# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the GPU wake and failed replay paths without touching hardware."""
from pathlib import Path
import subprocess
import tempfile
import unittest

MSM = Path(__file__).resolve().parents[4] / "drivers/gpu/drm/msm"


class GpuSubmitTest(unittest.TestCase):
    def test_wake_and_replay_failure(self):
        source = (MSM / "msm_gpu.c").read_text()
        wake = source[source.index("static int msm_gpu_prepare_submit("):
                      source.index("/* add bo's to gpu's ring")]
        cancel = source[source.index("static void fail_pending_submits("):
                        source.index("static void recover_worker(")]
        code = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
struct device { int refs, calls, resume_error, suspend_error, init[2]; bool busy; };
struct platform_device { struct device dev; };
struct dma_fence { int error; bool done; };
struct msm_gem_submit { struct dma_fence *hw_fence; struct msm_gem_submit *next; };
struct context { unsigned last_fence, completed; };
struct memptrs { unsigned fence; };
struct msm_ringbuffer {
    struct msm_gem_submit *submits;
    struct context *fctx;
    struct memptrs *memptrs;
};
struct msm_gpu {
    struct platform_device *pdev;
    int nr_rings;
    struct msm_ringbuffer *rb[2];
};
#define dev_warn_ratelimited(...) ((void)0)
#define lockdep_assert_held(lock) ((void)0)
#define spin_lock_irqsave(lock, flags) ((flags) = 1)
#define spin_unlock_irqrestore(lock, flags) assert(flags)
#define list_for_each_entry(s, head, member) for (s = *(head); s; s = s->next)
#define dma_fence_is_signaled_locked(f) ((f)->done)
#define dma_fence_set_error(f, e) ((f)->error = (e))
#define dma_fence_signal_locked(f) ((f)->done = true)
#define msm_update_fence(ctx, seq) ((ctx)->completed = (seq))
static int pm_runtime_resume_and_get(struct device *d)
{
    if (d->resume_error)
        return d->resume_error;
    assert(!d->refs++);
    return 0;
}
static int pm_runtime_put_sync_suspend(struct device *d)
{
    assert(--d->refs == 0);
    return d->suspend_error;
}
static bool pm_runtime_suspended(struct device *d) { return !d->busy && !d->refs; }
static int msm_gpu_hw_init(struct msm_gpu *gpu)
{
    struct device *d = &gpu->pdev->dev;
    assert(d->refs == 1 && d->calls < 2);
    return d->init[d->calls++];
}
""" + wake + cancel + r"""
int main(void)
{
    struct platform_device p = {};
    struct msm_gpu gpu = { .pdev = &p };
    assert(!msm_gpu_prepare_submit(&gpu) && p.dev.refs == 1 && p.dev.calls == 1);
    p.dev = (struct device){ .resume_error = -EIO };
    assert(msm_gpu_prepare_submit(&gpu) == -EIO && !p.dev.calls && !p.dev.refs);
    p.dev = (struct device){ .init = { -EINVAL } };
    assert(msm_gpu_prepare_submit(&gpu) == -EINVAL && p.dev.calls == 1 && !p.dev.refs);
    p.dev = (struct device){ .init = { -ETIMEDOUT }, .busy = true };
    assert(msm_gpu_prepare_submit(&gpu) == -ETIMEDOUT && p.dev.calls == 1 && !p.dev.refs);
    p.dev = (struct device){ .init = { -ETIMEDOUT }, .suspend_error = -EBUSY };
    assert(msm_gpu_prepare_submit(&gpu) == -ETIMEDOUT && p.dev.calls == 1 && !p.dev.refs);
    p.dev = (struct device){ .init = { -ETIMEDOUT } };
    assert(!msm_gpu_prepare_submit(&gpu) && p.dev.calls == 2 && p.dev.refs == 1);
    p.dev = (struct device){ .init = { -ETIMEDOUT, -ETIMEDOUT } };
    assert(msm_gpu_prepare_submit(&gpu) == -ETIMEDOUT && p.dev.calls == 2 && !p.dev.refs);

    struct dma_fence done = { .done = true }, a = {}, b = {};
    struct msm_gem_submit x = { &a, NULL }, y = { &b, NULL }, z = { &done, &x };
    struct context ctx[] = { { 19, 17 }, { 5, 4 } };
    struct memptrs mem[] = { { 17 }, { 4 } };
    struct msm_ringbuffer rings[] = { { &z, ctx, mem }, { &y, ctx+1, mem+1 } };
    gpu.nr_rings = 2;
    gpu.rb[0] = rings;
    gpu.rb[1] = rings + 1;
    fail_pending_submits(&gpu);
    assert(!done.error && a.done && b.done && a.error == -EIO && b.error == -EIO);
    assert(ctx[0].completed == 19 && ctx[1].completed == 5);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "gpu"
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True, timeout=5)

    def test_vm_bind_prime_reservation(self):
        """Mapped and unmapped objects stay busy without a PRIME deadlock."""
        source = (MSM / "msm_gem_vma.c").read_text()
        start = source.index("static void\nvm_bind_job_attach_fences(")
        attach = source[start:source.index("\n}", start) + 2]
        header = (MSM.parents[3] / "include/linux/dma-resv.h").read_text()
        start = header.index("enum dma_resv_usage {")
        usage = header[start:header.index("\n};", start) + 3]
        code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
""" + usage + r"""
struct dma_fence { bool done; };
struct dma_resv { struct dma_fence *fence; enum dma_resv_usage usage; };
struct drm_gem_object { struct dma_resv *resv; bool imported; };
struct list_head { struct list_head *next; };
struct msm_vm_op {
    enum { MSM_VM_OP_MAP, MSM_VM_OP_UNMAP } op;
    struct drm_gem_object *obj;
    struct list_head node;
};
struct msm_vm_bind_job {
    unsigned int nr_ops;
    struct { struct drm_gem_object *obj; } ops[3];
    struct dma_fence *fence;
    struct list_head vm_ops;
};
#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))
#define list_for_each_entry(pos, head, member) \
    for (pos = container_of((head)->next, typeof(*pos), member); \
         &pos->member != (head); \
         pos = container_of(pos->member.next, typeof(*pos), member))
#define INIT_LIST_HEAD(h) ((h)->next = (h))
static void list_add_tail(struct list_head *new, struct list_head *head)
{
    struct list_head *tail = head;
    while (tail->next != head)
        tail = tail->next;
    new->next = head;
    tail->next = new;
}
static bool board;
#define vermeer_vm_bind_bookkeep() board
#define drm_gem_is_imported(o) ((o)->imported)
static void dma_resv_add_fence(struct dma_resv *r, struct dma_fence *f,
                               enum dma_resv_usage u)
{
    assert(!r->fence);
    r->fence = f;
    r->usage = u;
}
static bool must_wait(struct dma_resv *r, enum dma_resv_usage query)
{
    return r->usage <= query && !r->fence->done;
}
""" + attach + r"""
int main(void)
{
    for (int i = 0; i < 2; i++) {
        struct dma_fence bind = {};
        struct dma_resv mapped_shared = {}, mapped_local = {};
        struct dma_resv unmapped_shared = {}, unmapped_local = {};
        struct drm_gem_object a = { &mapped_shared, true };
        struct drm_gem_object b = { &mapped_local, false };
        struct drm_gem_object c = { &unmapped_shared, true };
        struct drm_gem_object d = { &unmapped_local, false };
        struct msm_vm_bind_job job = { 3, {{&a}, {NULL}, {&b}}, &bind };
        struct msm_vm_op ops[] = {
            { .op = MSM_VM_OP_UNMAP, .obj = &c },
            { .op = MSM_VM_OP_MAP, .obj = &a },
            { .op = MSM_VM_OP_UNMAP, .obj = &d },
        };

        INIT_LIST_HEAD(&job.vm_ops);
        for (unsigned j = 0; j < 3; j++)
            list_add_tail(&ops[j].node, &job.vm_ops);

        board = i;
        vm_bind_job_attach_fences(&job);
        assert(mapped_shared.fence == &bind && mapped_local.fence == &bind);
        assert(unmapped_shared.fence == &bind && unmapped_local.fence == &bind);
        /* Only imported VM_BIND fences avoid PRIME's KERNEL wait. */
        assert(must_wait(&mapped_shared, DMA_RESV_USAGE_KERNEL) == !board);
        assert(must_wait(&unmapped_shared, DMA_RESV_USAGE_KERNEL) == !board);
        assert(must_wait(&mapped_local, DMA_RESV_USAGE_KERNEL));
        assert(must_wait(&unmapped_local, DMA_RESV_USAGE_KERNEL));
        /* The MSM shrinker queries BOOKKEEP and must see every object. */
        assert(must_wait(&mapped_shared, DMA_RESV_USAGE_BOOKKEEP));
        assert(must_wait(&unmapped_shared, DMA_RESV_USAGE_BOOKKEEP));
        assert(must_wait(&mapped_local, DMA_RESV_USAGE_BOOKKEEP));
        assert(must_wait(&unmapped_local, DMA_RESV_USAGE_BOOKKEEP));
        bind.done = true;
        assert(!must_wait(&mapped_shared, DMA_RESV_USAGE_BOOKKEEP));
        assert(!must_wait(&unmapped_shared, DMA_RESV_USAGE_BOOKKEEP));
    }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "vm-bind"
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True, timeout=5)

    def test_vm_bind_unmap_reserves_fence(self):
        """Queued unmaps reserve and propagate the fence slot they need."""
        source = (MSM / "msm_gem_vma.c").read_text()
        start = source.index("static int\nvm_op_enqueue(")
        enqueue = source[start:source.index("\nstatic struct drm_gpuva *", start)]
        code = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
struct dma_resv {};
struct drm_gem_object { struct dma_resv *resv; int gets; };
struct list_head { struct list_head *next; };
enum msm_vm_op_type { MSM_VM_OP_MAP = 1, MSM_VM_OP_UNMAP = 2 };
struct msm_vm_op {
    enum msm_vm_op_type op;
    int tag;
    struct drm_gem_object *obj;
    struct list_head node;
};
struct msm_vm_bind_job { struct list_head vm_ops; };
struct op_arg { struct msm_vm_bind_job *job; };
static struct msm_vm_op allocated;
static struct msm_vm_bind_job job;
static struct op_arg arg = { .job = &job };
static bool alloc_fail;
static int reserve_error, reserve_calls;
static struct dma_resv *reserve_resv;
#define GFP_KERNEL 0
#define kmalloc(size, flags) (alloc_fail ? NULL : &allocated)
#define INIT_LIST_HEAD(h) ((h)->next = (h))
static void list_add_tail(struct list_head *new, struct list_head *head)
{
    new->next = head;
    head->next = new;
}
static int dma_resv_reserve_fences(struct dma_resv *resv, unsigned int nr)
{
    assert(nr == 1);
    reserve_calls++;
    reserve_resv = resv;
    return reserve_error;
}
static void drm_gem_object_get(struct drm_gem_object *obj) { obj->gets++; }
""" + enqueue + r"""
int main(void)
{
    struct dma_resv resv = {};
    struct drm_gem_object obj = { &resv };
    INIT_LIST_HEAD(&job.vm_ops);

    reserve_error = -ENOMEM;
    assert(vm_op_enqueue(&arg, (struct msm_vm_op){
        .op = MSM_VM_OP_UNMAP, .tag = 1, .obj = &obj }) == -ENOMEM);
    assert(reserve_calls == 1 && reserve_resv == &resv);
    assert(job.vm_ops.next == &job.vm_ops && !obj.gets);

    reserve_error = 0;
    reserve_calls = 0;
    alloc_fail = true;
    assert(vm_op_enqueue(&arg, (struct msm_vm_op){
        .op = MSM_VM_OP_UNMAP, .tag = 2, .obj = &obj }) == -ENOMEM);
    assert(reserve_calls == 1 && !obj.gets);
    assert(job.vm_ops.next == &job.vm_ops);

    alloc_fail = false;
    reserve_calls = 0;
    assert(!vm_op_enqueue(&arg, (struct msm_vm_op){
        .op = MSM_VM_OP_MAP, .tag = 3, .obj = &obj }));
    assert(!reserve_calls && obj.gets == 1 && allocated.tag == 3);
    assert(job.vm_ops.next == &allocated.node && allocated.obj == &obj);

    INIT_LIST_HEAD(&job.vm_ops);
    obj.gets = 0;
    assert(!vm_op_enqueue(&arg, (struct msm_vm_op){
        .op = MSM_VM_OP_UNMAP, .tag = 4, .obj = NULL }));
    assert(!reserve_calls && !obj.gets && allocated.tag == 4);

    INIT_LIST_HEAD(&job.vm_ops);
    obj.gets = 0;
    assert(!vm_op_enqueue(&arg, (struct msm_vm_op){
        .op = MSM_VM_OP_UNMAP, .tag = 5, .obj = &obj }));
    assert(reserve_calls == 1 && obj.gets == 1 && allocated.tag == 5);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "vm-op"
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True, timeout=5)

    def test_vm_bind_import_release_order(self):
        """A final imported GEM put can wait for a submit holding dma_resv."""
        source = (MSM / "msm_gem_vma.c").read_text()
        run = source[source.index("static void vm_op_free("):
                     source.index("static void\nmsm_vma_job_free(")]
        code = r"""
#include <assert.h>
#include <errno.h>
#include <linux/list.h>
struct drm_gem_object { bool imported; int puts; };
struct msm_vm_op {
    enum { MSM_VM_OP_MAP, MSM_VM_OP_UNMAP } op;
    int map, unmap;
    struct drm_gem_object *obj;
    struct list_head node;
};
struct msm_drm_private { struct { int lock; } lru; };
struct drm_device { struct msm_drm_private *dev_private; };
struct mmu { int *prealloc; };
struct msm_gem_vm { struct drm_device *drm; struct mmu *mmu; int mmu_lock, unusable; };
struct drm_sched_job { int unused; };
struct msm_vm_bind_job {
    struct drm_sched_job base;
    struct msm_gem_vm *vm;
    int prealloc;
    struct list_head vm_ops;
};
static bool board, fail;
static int maps, unmaps, frees;
static struct msm_gem_vm vm;
#define vermeer_vm_bind_bookkeep() board
#define drm_gem_is_imported(o) ((o)->imported)
#define to_msm_vm(v) (v)
#define to_msm_vm_bind_job(j) container_of(j, struct msm_vm_bind_job, base)
#define vm_dbg(...)
#define mutex_lock(p) assert(!(*p)++)
#define mutex_unlock(p) assert((*p)-- == 1)
#define vm_map_op(v, m) (assert((v)->mmu_lock), maps++, fail ? -EIO : 0)
#define vm_unmap_op(v, u) do { assert((v)->mmu_lock); unmaps++; } while (0)
#define msm_gem_vm_unusable(v) ((v)->unusable = 1)
#define job_foreach_bo(o, j) for ((o) = NULL; (o); )
#define msm_gem_unpin_active(o) assert(0)
#define kfree(p) do { frees++; } while (0)
static void drm_gem_object_put(struct drm_gem_object *obj)
{
    if (!obj) return;
    assert(vm.mmu_lock == !(board && obj->imported));
    assert(!!vm.mmu->prealloc == !!vm.mmu_lock);
    if (!vm.mmu_lock) assert(unmaps == 2);
    obj->puts++;
}
""" + run + r"""
int main(void)
{
    for (int i = 0; i < 4; i++) {
        struct msm_drm_private priv = {};
        struct drm_device dev = { &priv };
        struct mmu mmu = {};
        struct drm_gem_object imported = { .imported = true }, local = {};
        struct msm_vm_bind_job job = { .vm = &vm };
        struct msm_vm_op ops[] = {
            { .op = MSM_VM_OP_MAP, .obj = &imported },
            { .op = MSM_VM_OP_UNMAP, .obj = &local },
            { .op = MSM_VM_OP_MAP, .obj = NULL },
            { .op = MSM_VM_OP_UNMAP, .obj = &imported },
        };
        vm = (struct msm_gem_vm){ .drm = &dev, .mmu = &mmu };
        maps = unmaps = frees = 0;
        board = i & 1;
        fail = i & 2;
        INIT_LIST_HEAD(&job.vm_ops);
        for (int j = 0; j < 4; j++)
            list_add_tail(&ops[j].node, &job.vm_ops);
        assert(!msm_vma_job_run(&job.base));
        assert(list_empty(&job.vm_ops) && !vm.mmu_lock && !mmu.prealloc);
        assert(imported.puts == 2 && local.puts == 1 && frees == 4);
        assert(vm.unusable == fail && maps == 2 - fail && unmaps == 2);
    }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "vm-bind"
            subprocess.run(["cc", "-Wall", "-Werror", "-I", MSM.parents[3] / "tools/include",
                            "-x", "c", "-", "-o", exe], input=code, text=True, check=True)
            subprocess.run([exe], check=True, timeout=5)

    def test_suspend_releases_cancelled_boost(self):
        source = (MSM / "msm_gpu_devfreq.c").read_text()
        start = source.index("void msm_devfreq_suspend(")
        suspend = source[start:source.index("static void msm_devfreq_boost_work(", start)]
        code = r"""
#include <assert.h>
#include <stdbool.h>
struct msm_gpu_devfreq { bool suspended; int lock, boost_freq, devfreq; };
struct msm_gpu { struct msm_gpu_devfreq devfreq; };
static int step, board;
#define has_devfreq(g) ((g)->devfreq.devfreq)
#define mutex_lock(p) assert(!(*p)++)
#define mutex_unlock(p) assert((*p)-- == 1)
#define devfreq_suspend_device(dev) assert((dev) && df->suspended && !df->lock && step++ == 0)
#define cancel_idle_work(d) assert(step++ == 1)
#define cancel_boost_work(d) assert(step++ == 2)
#define vermeer_devfreq() board
#define dev_pm_qos_update_request(p,v) do { assert(!df->lock && step++ == 3); *(p) = (v); } while (0)
""" + suspend + r"""
int main(void)
{
    for (board = 0; board <= 1; board++) {
        struct msm_gpu g = { .devfreq.boost_freq = 680000 };
        step = 0;
        msm_devfreq_suspend(&g);
        assert(!step);
        g.devfreq.devfreq = 1;
        msm_devfreq_suspend(&g);
        assert(step == 3 + board && g.devfreq.boost_freq == (board ? 0 : 680000));
    }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "suspend"
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)
