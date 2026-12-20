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
