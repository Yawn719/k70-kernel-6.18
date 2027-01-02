# SPDX-License-Identifier: GPL-2.0-only
"""Offline protection tests. No DRM device or ADB access."""
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPTS = Path(__file__).resolve().parent
ROOT = SCRIPTS.parents[3]
MSM = ROOT / "drivers/gpu/drm/msm"
HEADERS = Path(os.environ.get("GPU_HEADERS", "/usr/include"))
TURNIP = SCRIPTS.parent / "hal/turnip/0001-protected-memory-types.patch"


def function(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}", start) + 2] + "\n"


def run_c(source, *flags):
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "test"
        subprocess.run(["gcc", "-std=gnu11", "-O2", "-Wall", "-Werror", *flags,
                        "-x", "c", "-", "-lm", "-o", binary], text=True, input=source, check=True)
        subprocess.run([binary], check=True, timeout=10, stdout=subprocess.PIPE)


class GpuProtectionTest(unittest.TestCase):
    def test_gpu_streams(self):
        tree = ROOT / 'vermeer-assets/vermeer.dtb'

        def cells(device, name):
            raw = subprocess.check_output(['fdtget', '-t', 'x', tree, '/soc/' + device, name])
            return [int(v, 16) for v in raw.split()]

        smmu, = cells('iommu@3da0000', 'phandle')
        self.assertEqual(cells('gpu@3d00000', 'iommus'), [smmu, 0, 0, smmu, 1, 0])
        self.assertEqual(cells('gmu@3d6a000', 'iommus'), [smmu, 5, 0])
        self.assertEqual(cells('gpu-secure', 'iommus'), [smmu, 2, 0])
        self.assertEqual(cells('gpu-secure', 'qcom,iommu-vmid'), [10])

    def test_sid2_page_tables(self):
        board = (ROOT / 'drivers/platform/xiaomi/vermeer/gpu-secure.c').read_text()
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
typedef uint32_t u32;
#define EPROBE_DEFER 517
#define SZ_4G (1ULL << 32)
#define SZ_256M (1ULL << 28)
#define IO_PGTABLE_QUIRK_ARM_TTBR1 1
struct iommu_fwspec { int num_ids, ids[2]; };
struct device_node { bool adreno; u32 vmid; };
struct device { struct device_node *of_node; struct iommu_fwspec *spec; };
struct io_pgtable_cfg { struct device *iommu_dev; int quirks, alloc, free; };
struct iommu_domain { struct { uint64_t aperture_start, aperture_end; } geometry; };
#define dev_iommu_fwspec_get(dev) ((dev)->spec)
#define of_device_is_compatible(np, name) ((np)->adreno)
#define of_property_read_u32(np, name, p) (*(p) = (np)->vmid, 0)
#define dev_err_probe(dev, ret, ...) (ret)
#define dev_info(...) ((void)0)
#define secure_pt_alloc 11
#define secure_pt_free 12
static bool ready;
static int status;
static bool qcom_scm_is_available(void) { return ready; }
static int prepare_pt_pages(void) { return status; }
""" + board[board.index('#define VMID_HLOS'):board.index('\n', board.index('#define SECURE_END')) + 1] +
              function(board, "int vermeer_gpu_secure_init(") + r"""
int main(void)
{
    struct device_node node = { true, 10 };
    struct iommu_fwspec spec = { 1, { 2 } };
    struct device dev = { &node, &spec };
    struct io_pgtable_cfg cfg = { .iommu_dev = &dev };
    struct iommu_domain dom = { .geometry = {0, (1ULL << 48) - 1} };
#define INIT(cb) vermeer_gpu_secure_init(&dev, &cfg, &dom, cb)
    assert(INIT(1) == -EPROBE_DEFER);
    ready = true;
    assert(INIT(0) == -EINVAL);
    spec.ids[0] = 0;
    assert(INIT(1) == -EINVAL);
    spec.ids[0] = 0x10002;
    assert(INIT(1) == -EINVAL);
    spec.ids[0] = 2;
    spec.num_ids = 2;
    assert(INIT(1) == -EINVAL);
    spec.num_ids = 1;
    node.vmid = 13;
    assert(INIT(1) == -EINVAL);
    node.vmid = 10;
    cfg.quirks = 1;
    assert(INIT(1) == -EINVAL);
    cfg.quirks = 0;
    status = -EACCES;
    assert(INIT(1) == -EACCES && !cfg.alloc && !cfg.free);
    assert(!dom.geometry.aperture_start);
    status = 0;
    assert(INIT(1) == 0 && cfg.alloc == 11 && cfg.free == 12);
    assert(dom.geometry.aperture_start == 0xf0000000);
    assert(dom.geometry.aperture_end == 0xffffffff);
    assert(INIT(1) == -EINVAL);
}
""")

    def test_a740_secure_commands(self):
        driver = (MSM / 'adreno/a6xx_gpu.c').read_text()
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
#define PAGE_SIZE 4096
struct vermeer_gpu_job { u32 addr, value, base, size, records; };
struct msm_ringbuffer { u32 words[1300]; unsigned n; };
struct msm_gpu { struct msm_ringbuffer *rb[1]; };
enum { CP_THREAD_CONTROL=1, CP_SET_SECURE_MODE, CP_MEM_WRITE, CP_WAIT_MEM_WRITES,
       CP_WAIT_FOR_IDLE, CP_SET_THREAD_BOTH=3 };
#define A6XX_RBBM_INT_0_MASK_TSBWRITEERROR 1
#define A6XX_RBBM_INT_0_MASK_CP_HW_ERROR 2
#define A6XX_RBBM_INT_0_MASK_CP_AHB_ERROR 4
#define A6XX_RBBM_INT_0_MASK_RBBM_HANG_DETECT 8
#define A6XX_RBBM_INT_0_MASK_SWFUSEVIOLATION 16
#define CP_THREAD_CONTROL_0_SYNC_THREADS (1u << 31)
#define CP_THREAD_CONTROL_0_CONCURRENT_BIN_DISABLE (1u << 27)
#define A5XX_CP_MEM_WRITE_ADDR_LO(x) (x)
#define A5XX_CP_MEM_WRITE_ADDR_HI(x) (x)
#define OUT_RING(r,x) ((r)->words[(r)->n++] = (x))
#define OUT_PKT7(r,op,n) OUT_RING(r, (op)*100+(n))
static int fail, flushed;
#define gpu_read(g,r) ((fail==1 || (fail==4 && flushed)) ? 1 : 0)
#define a6xx_flush(g,r) (flushed++, fail==2 ? -EBUSY : 0)
#define a6xx_idle(g,r) (fail != 3)
""" + function(driver, 'static int a740_secure_test(') + r"""
int main(void)
{
    const u32 expected[] = {
        101, 0x88000000, 201, 1, 303, 0xfffff000, 0, 0x53494432,
        400, 500, 101, 0x08000000, 201, 0, 101, 0x80000000, 101, 3
    };
    const int results[] = { 0, -EIO, -EBUSY, -ETIMEDOUT, -EIO };
    for (fail=0; fail<5; fail++) {
        struct msm_ringbuffer ring = {};
        struct msm_gpu gpu = { { &ring } };
        flushed = 0;
        struct vermeer_gpu_job job = { .addr = 0xfffff000, .value = 0x53494432 };
        assert(a740_secure_test(&gpu, &job) == results[fail]);
        assert(flushed == (fail != 1));
        if (fail == 1) {
            assert(!ring.n);
        } else {
            assert(ring.n * sizeof(u32) == sizeof(expected));
            assert(!memcmp(ring.words, expected, sizeof(expected)));
            job.records = 0xf0000000;
            job.value = 0xffffffff;
            ring.n = flushed = 0;
            assert(a740_secure_test(&gpu, &job) == results[fail]);
            assert(ring.n == 4 + 64 * 19 + 10);
            assert(!memcmp(ring.words, expected, 4 * sizeof(u32)));
            for (unsigned b = 0; b < 64; b++) {
                const u32 *packet = &ring.words[4 + 19 * b];
                assert(packet[0] == 318 && packet[1] == job.addr + b * 64 && !packet[2]);
                for (int i = 3; i < 19; i++)
                    assert(packet[i] == job.value);
            }
            assert(!memcmp(ring.words + ring.n - 10, expected + 8, 10 * sizeof(u32)));
        }
    }
}
""")

    def test_sid2_mapping_cleanup(self):
        board = (ROOT / 'drivers/platform/xiaomi/vermeer/gpu-secure.c').read_text()
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint64_t phys_addr_t, dma_addr_t;
#define PAGE_SIZE 4096
#define SECURE_START 0xf0000000ULL
#define SECURE_END 0xffffffffULL
#define O_RDWR 2
#define O_CLOEXEC 4
#define EPROBE_DEFER 517
#define IS_ERR(p) ((uintptr_t)(p) > (uintptr_t)-4096)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define IS_ALIGNED(a, n) (!((a) % (n)))
struct device {} dev;
struct iommu_domain {} domain;
struct dma_heap {} pixel_heap;
struct dma_buf {} buffer;
struct dma_buf_attachment {
    struct device *dev;
    struct dma_buf *dmabuf;
} attachment = {&dev, &buffer};
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d) { assert(d == &dev); return &domain; }
#define dev_err(...) ((void)0)
struct sg_table { int nents; unsigned long sgl; } table;
static int fail, puts_count, detached, unmapped;
#define dma_heap_find(name) (strcmp(name, "qcom,secure-pixel") ? NULL : &pixel_heap)
#define dma_heap_buffer_alloc(h,n,f,a) ((h)==&pixel_heap && !(a) && (n)==PAGE_SIZE ? &buffer : NULL)
#define dma_heap_put(h) assert((h)==&pixel_heap)
#define k70_dmabuf_secure_phys(b) 4096
#define k70_dmabuf_is_secure_cam(b) (fail==1)
#define dma_buf_attach(b,d) ((fail==2 || !(d)) ? (void *)-EACCES : &attachment)
#define dma_buf_map_attachment_unlocked(a,d) (fail==3 ? (void *)-ENOMEM : &table)
#define sg_dma_address(p) (p)
#define sg_dma_len(p) PAGE_SIZE
static phys_addr_t iommu_iova_to_phys(struct iommu_domain *d, dma_addr_t a)
{
    assert(d == &domain && a == table.sgl);
    return (!unmapped || fail==4) ? 4096 : 0;
}
#define dma_buf_unmap_attachment_unlocked(a,t,d) assert(!unmapped++ && (a)==&attachment)
#define dma_buf_detach(b,a) assert(!detached++ && (a)==&attachment)
#define dma_buf_put(b) assert(!puts_count++ && (b)==&buffer)
""" + board[board.index('struct pixel_mapping {'):board.index('#if defined(CONFIG_XIAOMI_VERMEER_DEBUG)')] + r"""
int main(void)
{
    for (fail=0; fail<9; fail++) {
        puts_count = detached = unmapped = 0;
        table.nents = fail==5 ? 2 : 1;
        table.sgl = fail==6 ? SECURE_START-4096 : fail==7 ? SECURE_START+1 :
                    fail==8 ? SECURE_END+1 : SECURE_END-4095;
        struct pixel_mapping mapping = {};
        int rc = map_pixel_page(&dev, &domain, &mapping);
        if (!rc) {
            assert(!unmapped && !detached && !puts_count);
            rc = release_pixel_mapping(&mapping);
        }
        assert((rc == 0) == !fail);
        assert(puts_count == (fail!=4));
        assert(detached == (fail!=1 && fail!=2 && fail!=4));
        assert(unmapped == (fail==0 || fail>=4));
    }
}
""")

    def test_sid2_command_lifetime(self):
        board = (ROOT / 'drivers/platform/xiaomi/vermeer/gpu-secure.c').read_text()
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t dma_addr_t;
struct device {} device;
struct iommu_domain { int type, handler; } test_domain;
struct attachment { struct device *dev; int dmabuf; } attach = { &device, 9 };
static bool submit, available;
static int status, output, done, refs;
#define complete(p) (++done)
#define get_dma_buf(b) (refs++)
struct table { dma_addr_t sgl; } table;
struct pixel_mapping {
    struct iommu_domain *domain;
    struct attachment *attach;
    struct table *sgt;
} scratch = { &test_domain, &attach, &table };
static bool test, armed, faulted, moved, released, test_lock;
#define mutex_lock(lock) do { assert(!*(lock)); *(lock) = true; } while (0)
#define mutex_unlock(lock) do { assert(*(lock)); *(lock) = false; } while (0)
#define lockdep_assert_held(lock) assert(*(lock))
#define sg_dma_address(sgl) (sgl)
#define upper_32_bits(x) ((x)>>32)
#define READ_ONCE(x) (x)
#define IOMMU_DOMAIN_DMA 1
#define test_fault 2
#define iommu_get_domain_for_dev(d) ((d)==&device ? &test_domain : NULL)
#define iommu_iova_to_phys(d,a) (moved ? 0 : 4096)
#define k70_dmabuf_secure_phys(buf) 4096
#define dev_err(...) ((void)0)
#define pr_err(...) ((void)0)
#define pr_info(...) ((void)0)
static int release_pixel_mapping(struct pixel_mapping *m)
{
    assert(m == &scratch && test_lock && !released);
    released = true;
    return 0;
}
""" + function(board, "u32 vermeer_gpu_test_begin(") +
              function(board, "int vermeer_gpu_test_end(") + r"""
int main(void)
{
    armed = true;
    assert(!vermeer_gpu_test_begin() && armed && !test_lock);
    test = true;
    for (int i = 0; i < 9; i++) {
        test_domain.type = i == 3 ? 0 : IOMMU_DOMAIN_DMA;
        test_domain.handler = i == 4 ? 0 : test_fault;
        table.sgl = i == 5 ? 0 : i == 6 ? 1ULL << 32 : 0xfffff000;
        moved = i == 7;
        faulted = i == 8;
        released = false;
        armed = true;
        u32 addr = vermeer_gpu_test_begin();
        assert(!armed && !released);
        if (i < 3) {
            assert(addr == 0xfffff000 && test_lock);
            faulted = i == 2;
            int ret = vermeer_gpu_test_end(i == 1 ? -ETIMEDOUT : 0);
            assert(ret == (i == 1 ? -ETIMEDOUT : i == 2 ? -EIO : 0));
            assert(released == (i == 0));
        } else {
            assert(!addr);
        }
        assert(!test_lock && !vermeer_gpu_test_begin() && !test_lock);
    }
    submit = true;
    test = false;
    for (int i = 0; i < 4; i++) {
        armed = available = true;
        done = output = refs = 0;
        released = false;
        moved = i == 3;
        faulted = false;
        if (i == 3) {
            assert(!vermeer_gpu_test_begin() && done && !available && !armed);
            continue;
        }
        assert(vermeer_gpu_test_begin() == 0xfffff000);
        faulted = i == 1;
        int rc = vermeer_gpu_test_end(i == 2 ? -ETIMEDOUT : 0);
        assert(status == rc && done == 1 && !armed && !test_lock);
        assert(!rc == !i && released == !i && refs == !i && output == (i ? 0 : 9));
    }
}
""")

    def test_fill_submission(self):
        board = (ROOT / 'drivers/platform/xiaomi/vermeer/gpu-secure.c').read_text()
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef uint32_t u32;
struct file {};
struct dma_buf {} result;
static struct dma_buf *output;
static bool authorized, available, armed, test_lock, submit_lock, faulted;
static int wait_result, status, result_fd, releases, exports, scenario;
static u32 fill;
#define VERMEER_FILL 1
#define capable(x) authorized
#define get_user(x,p) (arg ? (x = arg, 0) : -1)
#define mutex_trylock(m) (*(m) ? 0 : (*(m)=true))
#define mutex_lock(m) do { assert(!*(m)); *(m)=true; } while (0)
#define mutex_unlock(m) do { assert(*(m)); *(m)=false; } while (0)
#define READ_ONCE(x) (x)
#define reinit_completion(c) ((void)0)
#define O_CLOEXEC 1
#define dma_buf_fd(b,f) (assert((f)==O_CLOEXEC && (b)==&result), exports++, result_fd)
#define dma_buf_put(b) (assert((b)==&result), releases++)
static int wait_mock(void)
{
    assert(submit_lock && !test_lock && armed && fill==0xff204060);
    if (scenario==1) return wait_result;
    armed = available = false;
    status = scenario==2 ? -EIO : 0;
    output = scenario==3 ? NULL : &result;
    faulted = scenario==4;
    return wait_result;
}
#define wait_for_completion_interruptible_timeout(c,t) wait_mock()
""" + function(board, 'static long submit_fill(') + r"""
int main(void)
{
#define SEND() submit_fill(NULL,1,0xff204060)
    assert(submit_fill(NULL,0,1)==-ENOTTY);
    assert(SEND()==-EPERM);
    authorized = true;
    assert(submit_fill(NULL,1,0)==-EFAULT);
    submit_lock = true;
    assert(SEND()==-EBUSY);
    submit_lock = false;
    assert(SEND()==-ENODEV);
    for (scenario=0; scenario<=7; scenario++) {
        int expected[] = {17, -ETIMEDOUT, -EIO, -EIO, -EIO, -EMFILE, -EINTR, -ETIMEDOUT};
        available = true;
        faulted = false;
        exports = releases = 0;
        result_fd = scenario==5 ? -EMFILE : 17;
        wait_result = scenario==1 || scenario==7 ? 0 : scenario==6 ? -EINTR : 1;
        assert(SEND() == expected[scenario]);
        assert(exports == (scenario==0 || scenario==5));
        assert(releases == (scenario>=2 && scenario!=3));
        assert(!test_lock && !submit_lock && !armed && !output);
        assert(available == (scenario==1));
    }
}
""")

    def test_record_layout(self):
        board = (ROOT / 'drivers/platform/xiaomi/vermeer/gpu-secure.c').read_text()
        header = (ROOT / 'include/linux/vermeer_gpu.h').read_text()
        msm = (MSM / 'adreno/a6xx_gpu.h').read_text()
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define SZ_1K 1024
#define PAGE_SIZE 4096
#define SECURE_START 0xf0000000ULL
#define SECURE_END 0xffffffffULL
#define CONFIG_XIAOMI_VERMEER_DEBUG
#define READ_ONCE(x) (x)
#define IS_ALIGNED(x,n) (!((x) % (n)))
struct a6xx_gpu { u32 secure_records; };
struct scatterlist { u64 dma, phys; unsigned length; };
struct record_bank {
    bool mapped;
    int dev, domain;
    u32 base;
    struct scatterlist table[2];
} records;
#define iommu_get_domain_for_dev(d) (d)
#define for_each_sgtable_sg(t,s,i) for (i=0,s=*(t); i<2; i++,s++)
#define for_each_sgtable_dma_sg for_each_sgtable_sg
#define sg_dma_address(s) ((s)->dma)
#define sg_dma_len(s) ((s)->length)
#define sg_phys(s) ((s)->phys)
static u64 mismatch;
static u64 iommu_iova_to_phys(int d, u64 addr)
{
    return addr == mismatch ? 0 : addr - records.base + 0x100000000ULL;
}
static bool submit = true, available;
static int status, completed;
static u32 fill = 77;
#define min(a,b) ((a)<(b)?(a):(b))
#define max(a,b) ((a)>(b)?(a):(b))
#define complete(c) (completed++)
#define mutex_unlock(m) ((void)0)
static u32 scratch;
static u32 vermeer_gpu_test_begin(void) { return scratch; }
""" + header[header.index('#define VERMEER_GPU_RINGS'):header.index('struct io_pgtable_cfg;')] +
              function(board, "static bool record_span(") +
              function(board, "static bool verify_records(") +
              function(board, "void vermeer_gpu_prepare(") +
              function(msm, "static inline u32 a740_secure_record(") + r"""
int main(void)
{
    struct a6xx_gpu gpu = {};
    assert(!a740_secure_record(&gpu, 1));
    gpu.secure_records = SECURE_START;
    for (int i=0; i<4; i++)
        assert(a740_secure_record(&gpu, i) == SECURE_START + i*4192*1024);
    assert(!a740_secure_record(&gpu, 4));
    assert(!record_span(SECURE_START-4096, 4096));
    assert(!record_span(SECURE_START+1, 4096));
    assert(!record_span(0xfffff000, 8192));
    assert(record_span(SECURE_END+1-VERMEER_BANK_SIZE, VERMEER_BANK_SIZE));
    for (int i=0; i<9; i++) {
        struct vermeer_gpu_job job = {};
        records.mapped = true;
        records.base = SECURE_START;
        records.domain = i == 1;
        records.table[0] = (struct scatterlist){SECURE_START, 0x100000000ULL, PAGE_SIZE};
        records.table[1] = (struct scatterlist){SECURE_START+PAGE_SIZE+(i==2 ? 4096 : 0),
            0x100001000ULL, VERMEER_BANK_SIZE-PAGE_SIZE-(i==3 ? 4096 : 0)};
        mismatch = i==4 ? SECURE_START+VERMEER_BANK_SIZE-PAGE_SIZE : 0;
        scratch = i == 5 ? SECURE_START + PAGE_SIZE : 0xfffff000;
        if (i == 8) {
            records.base += PAGE_SIZE;
            records.table[0].dma += PAGE_SIZE;
            records.table[1].dma += PAGE_SIZE;
            scratch = SECURE_START;
        }
        completed = status = 0;
        vermeer_gpu_prepare(&job, i == 6 ? 1 : 4, i == 7 ? PAGE_SIZE : VERMEER_RECORD_SIZE);
        if (i > 0 && i < 8) {
            assert(!job.addr && !job.records && completed && status == -EIO);
        } else {
            assert(job.addr == scratch && job.value == 77 && !completed);
            assert(job.base == SECURE_START && job.records == records.base);
            assert(job.size == (i == 8 ? VERMEER_BANK_SIZE + PAGE_SIZE : 0x10000000));
        }
    }
}
""")

    def test_gpu_allocator(self):
        import turnip
        with self.assertRaises(ValueError):
            turnip.gpu_allocator(bytes(0x19000))
        if not all(shutil.which(t) for t in ('qemu-aarch64', 'clang', 'ld.lld')):
            self.skipTest("needs arm64 QEMU and Clang")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ('GPU_SELECTOR', 'GPU_CACHED', 'GPU_STORE'):
                (root / name).write_bytes(getattr(turnip, name))
            # Execute the same instructions at their original relative offsets.
            asm = r"""
.text
.global _start
_start:
    sub sp,sp,#192
    mov x12,#0
loop:
    and x27,x12,#0xffff
    tbz x12,#16,low
    orr x27,x27,#0x100000000
low:
    mov x8,#0x1234
    str x8,[sp,#0x20]
    str xzr,[sp,#0xa0]
    str xzr,[sp,#0xa8]
    tbnz x12,#17,cached
entry:
    .incbin "GPU_SELECTOR"
    .org entry+0x60
cached:
    .incbin "GPU_CACHED"
    nop
    nop
    nop
    nop
    .incbin "GPU_STORE"
    ldp x13,x14,[sp,#0xa0]
    mov x8,#0x1234
    cmp x8,x13
    b.ne fail
    mov x15,#0x10
    tbz x27,#11,check
    mov x15,#0x30
check:
    mov x16,#0x4200
    cmp x27,x16
    b.eq pixel
    add x16,x16,#0x100
    cmp x27,x16
    b.eq pixel
    add x16,x16,#0x700
    cmp x27,x16
    b.eq pixel
    add x16,x16,#0x100
    cmp x27,x16
    b.ne done
pixel:
    mov x15,#4
done:
    cmp x14,x15
    b.ne fail
    add x12,x12,#1
    cmp x12,#0x40,lsl #12
    b.ne loop
    mov x0,#0
    b exit
fail:
    mov x0,#1
exit:
    mov x8,#93
    svc #0
"""
            subprocess.run(['clang', '--target=aarch64-linux-gnu', '-fuse-ld=lld', '-nostdlib',
                            '-static', '-x', 'assembler', '-', '-o', 'usage'], cwd=root, text=True,
                           input=asm, check=True)
            subprocess.run(['qemu-aarch64', './usage'], cwd=root, timeout=10, check=True)

    def test_fp64_readback(self):
        probe = (SCRIPTS / "native/gpu_fp64.c").read_text()
        shader = (SCRIPTS / "native/gpu_fp64.comp").read_text()
        self.assertIn("gl_GlobalInvocationID.x * 34", shader)
        self.assertIn("local_size_x=16", shader)
        run_c(r"""
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
""" + probe[probe.index('#define COUNT'):probe.index('#define CHECK')] +
              probe[probe.index('static double input'):probe.index('int main(')] + r"""
int main(void)
{
    static double data[COUNT * WORDS];
    assert(WORDS == 34 && COUNT % 16 == 0);
    for (unsigned i = 0; i < COUNT; i++) {
        double x = input(i), y = factor(i), t;
        int e;
        double m = frexp(x, &e), frac = modf(y, &t);
        double row[WORDS] = {
            x, y, x+y, x-y, x*y, x/y, sqrt(x), 1/sqrt(x), floor(y),
            x < y ? trunc(y) : -y, ceil(y), y-floor(y), t, rint(y),
            y-2*floor(y/2), (float)y, fmin(x,y)+0.5, fmin(x,y)+1,
            m, e, ldexp(m,e), fma(x,2,y), 2*x+y, fabs(y), copysign(1,y),
            fmax(x,y), frac, t, fmax(-2,fmin(y,2)), trunc(fabs(y)),
            1/y, y>0 ? y : x, isinf(x), isnan(y)
        };
        memcpy(data+i*WORDS, row, sizeof(row));
    }
    assert(!validate(data) && data[2] == 0x1p-48);
    data[5] = nextafter(nextafter(data[5], 0), 0);
    assert(!validate(data));
    data[5] = nextafter(data[5], 0);
    assert(validate(data));
    data[5] = input(0)/factor(0);
    data[2] = (float)input(0) + (float)factor(0);
    assert(validate(data));
    data[2] = 0x1p-48;
    data[WORDS+15] = factor(1);
    assert(validate(data));
    data[WORDS+15] = (float)factor(1);
    data[WORDS+33] = NAN;
    assert(validate(data));
}
""")

    def test_turnip_image_readback(self):
        import turnip
        from unittest.mock import patch
        files = {'/' + str(turnip.HAL): b'hal', '/' + turnip.NOTICE: b'notice'}
        labels = {turnip.HAL: turnip.LABEL}
        with patch.object(turnip, 'candidate', return_value=b'hal'), \
                patch.object(turnip, 'checked_file', return_value=b'notice'):
            def read(image, name):
                return image[name]

            turnip.verify(labels, None, files, read)
            with self.assertRaises(ValueError):
                turnip.verify({}, None, files, read)
            for key in files:
                with self.assertRaises(ValueError):
                    turnip.verify(labels, None, {**files, key: b'changed'}, read)

    def test_turnip_hal(self):
        import turnip
        data = b'\x7fELF\x02\x01\x01' + bytes(9) + b'\x03\x00\xb7\x00'
        info = '1: 0123 248 OBJECT GLOBAL DEFAULT 25 HMI\n' + ''.join(
            f'(NEEDED) Shared library: [{lib}]\n' for lib in turnip.DEPS)
        turnip.check_abi(data, info)
        for bad in (info.replace('HMI', 'UND'), info.replace('liblog.so', 'libdrm.so'),
                    info + '(RUNPATH) [$ORIGIN/../../android_stub]', info + '(TEXTREL)'):
            with self.assertRaises(ValueError):
                turnip.check_abi(data, bad)
        with self.assertRaises(ValueError):
            turnip.check_abi(data[:-2] + b'\x3e\x00', info)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / turnip.HAL.name).write_bytes(data)
            (root / 'SHA256SUMS').write_text('bad hash')
            with self.assertRaisesRegex(ValueError, 'hash mismatch'):
                turnip.candidate(root)
            with self.assertRaisesRegex(ValueError, 'OS4.0.2.0'):
                turnip.install(root, root, False)

    def test_heap_acl(self):
        heap = (ROOT / "drivers/platform/xiaomi/vermeer/dma-heap.c").read_text()
        self.assertNotIn("k70_secure_retry(", heap)
        run_c(r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
typedef uint64_t u64;
typedef uint32_t u32;
#define BIT(n) (1u << (n))
#define hweight64 __builtin_popcountll
""" + heap[heap.index("#define K70_VMID_TZ"):heap.index("struct k70_secure_attachment {")] +
              function(heap, "static int k70_secure_pick_vmids(") + r"""
int main(void)
{
    u32 owners[4], perms[4], def = K70_VMID_CP_PIXEL;
    assert(k70_secure_pick_vmids(0, &def, 1, owners, perms) == 1);
    assert(owners[0] == K70_VMID_CP_PIXEL && perms[0] == K70_PERM_RW);
    assert(k70_secure_pick_vmids(0x30, &def, 1, owners, perms) == 2);
    assert(owners[0] == K70_VMID_CP_CAMERA && owners[1] == K70_VMID_CP_CAMERA_PREVIEW);
    assert(k70_secure_pick_vmids(0x40, &def, 1, owners, perms) == 1);
    assert(owners[0] == K70_VMID_CP_PIXEL && perms[0] == K70_PERM_READ);
    assert(k70_secure_pick_vmids(0x44, &def, 1, owners, perms) == -EINVAL);
    assert(k70_secure_pick_vmids(0x3e, &def, 1, owners, perms) == -EINVAL);
    assert(k70_secure_pick_vmids(0, &def, 5, owners, perms) == -EINVAL);
}
""")

    def test_domain_and_batch_rollback(self):
        gem = (MSM / "msm_gem.c").read_text()
        lookup = (MSM / "msm_gem_vma.c").read_text()
        self.assertIn("msm_gem_is_secure(obj)", function(gem, "static int msm_gem_object_mmap("))
        self.assertIn("msm_gem_vm_allows(obj, vm)", function(gem, "static struct drm_gpuva *get_vma_locked("))
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <string.h>
#define CONFIG_DRM_MSM_KMS 1
#define IS_ENABLED(x) 1
struct msm_kms { struct drm_gpuvm *sec_vm; };
struct msm_drm_private { struct msm_kms *kms; };
struct drm_device { struct msm_drm_private *dev_private; };
struct drm_gpuvm { struct drm_device *drm; };
struct dma_buf_attachment { bool dmabuf; };
struct drm_gem_object {
    struct drm_device *dev;
    struct dma_buf_attachment *import_attach;
    int size, refs;
};
#define drm_gem_is_imported(o) ((o)->import_attach != NULL)
#define k70_dmabuf_is_secure(b) (b)
#define drm_gem_object_get(o) ((o)->refs++)
#define drm_gem_object_put(o) assert((o)->refs-- == 1)
struct drm_file { struct drm_gem_object *object_idr[3]; bool table_lock; };
struct drm_msm_vm_bind_op { int handle; };
struct drm_msm_vm_bind { int nr_ops; struct drm_msm_vm_bind_op op; unsigned long ops; };
struct msm_vm_bind_op { int flags, handle, range, obj_offset; struct drm_gem_object *obj; };
struct msm_vm_bind_job { struct drm_gpuvm *vm; struct msm_vm_bind_op ops[3]; int nr_ops; };
#define __user
#define u64_to_user_ptr(n) ((void *)(n))
#define copy_from_user(a,b,c) (memcpy(a,b,c),0)
#define size_add(a,b) ((a)+(b))
#define UERR(e,d,...) ((void)(d),-(e))
#define idr_find(p,h) ((*(p))[h])
#define spin_lock(l) (*(l) = true)
#define spin_unlock(l) (*(l) = false)
static int lookup_op(struct msm_vm_bind_job *j, struct drm_msm_vm_bind_op *op)
{
    j->ops[j->nr_ops++].handle = op->handle;
    return 0;
}
""" + function((MSM / "msm_gem.h").read_text(), "static inline bool msm_gem_is_secure(") +
              function(gem, "static bool msm_gem_vm_allows(") +
              function(lookup, "static int\nvm_bind_job_lookup_ops(") + r"""
int main(void)
{
    struct msm_kms kms = {0};
    struct msm_drm_private priv = { &kms };
    struct drm_device dev = { &priv };
    struct drm_gpuvm display = { &dev }, gpu = { &dev };
    struct dma_buf_attachment a = { true }, b = { false };
    struct drm_gem_object secure = { &dev, &a }, ordinary = { &dev, &b };
    assert(!msm_gem_vm_allows(&secure, NULL));
    assert(!msm_gem_vm_allows(&secure, &gpu));
    kms.sec_vm = &display;
    assert(msm_gem_vm_allows(&secure, &display));
    assert(!msm_gem_vm_allows(&secure, &gpu));
    assert(msm_gem_vm_allows(&ordinary, &gpu));
    ordinary.import_attach = NULL;
    assert(msm_gem_vm_allows(&ordinary, &gpu));
    struct drm_file file = { .object_idr = {NULL, &ordinary, &secure} };
    struct msm_vm_bind_job job = { .vm = &gpu };
    struct drm_msm_vm_bind_op ops[3] = { {1}, {0}, {2} };
    struct drm_msm_vm_bind args = { .nr_ops = 3, .ops = (unsigned long)ops };
    int count = 0;
    assert(vm_bind_job_lookup_ops(&job, &args, &file, &count) == -EACCES);
    assert(!file.table_lock && !job.nr_ops && !ordinary.refs && !secure.refs);
    assert(!job.ops[0].obj && !job.ops[2].obj);
    args.nr_ops = 1;
    args.op.handle = 1;
    assert(!vm_bind_job_lookup_ops(&job, &args, &file, &count));
    assert(count == 1 && ordinary.refs == 1);
    drm_gem_object_put(&ordinary);
}
""")

    @unittest.skipUnless((HEADERS / "vulkan/vulkan_core.h").exists(), "needs Vulkan headers")
    def test_turnip_type_filter(self):
        added = "\n".join(line[1:] for line in TURNIP.read_text().splitlines()
                          if line.startswith("+") and not line.startswith("+++"))
        run_c(r"""
#include <assert.h>
#include <stdbool.h>
#include <vulkan/vulkan_core.h>
struct tu_physical_device {
    struct { uint32_t type_count, non_lazy_type_count; VkMemoryPropertyFlags types[32]; } memory;
};
""" + function(added, "static inline uint32_t\ntu_resource_memory_types(") + r"""
int main(void)
{
    const uint32_t p = VK_MEMORY_PROPERTY_PROTECTED_BIT;
    const uint32_t h = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    const uint32_t l = VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
    struct tu_physical_device d = { .memory = { 5, 4, { h, 0, p, p | h, l } } };
    assert(tu_resource_memory_types(&d, false, false) == 3);
    assert(tu_resource_memory_types(&d, false, true) == 19);
    assert(tu_resource_memory_types(&d, true, false) == 4);
    d.memory.types[2] = h;
    assert(!tu_resource_memory_types(&d, true, true));
}
""", "-I", HEADERS)

    @unittest.skipUnless((HEADERS / "vulkan/vulkan_android.h").exists(), "needs Android Vulkan headers")
    def test_ahb_properties_do_not_fall_through(self):
        added = "\n".join(line[1:] for line in TURNIP.read_text().splitlines()
                          if line.startswith("+") and not line.startswith("+++"))
        run_c(r"""
#include <assert.h>
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_android.h>
struct AHardwareBuffer { uint64_t usage; };
typedef struct AHardwareBuffer AHardwareBuffer_Desc;
#define AHARDWAREBUFFER_USAGE_PROTECTED_CONTENT (1u << 14)
#define AHardwareBuffer_describe(b,d) (*(d) = *(b))
#define VK_FROM_HANDLE(t,n,h) VkDevice n = (h)
#define vk_error(d,e) ((void)(d), (e))
static unsigned calls;
static VkResult vk_common_GetAndroidHardwareBufferPropertiesANDROID(
    VkDevice d, const struct AHardwareBuffer *b, VkAndroidHardwareBufferPropertiesANDROID *p)
{
    calls++;
    p->memoryTypeBits = 7;
    return VK_SUCCESS;
}
""" + function(added, "VKAPI_ATTR VkResult VKAPI_CALL\ntu_GetAndroidHardwareBufferPropertiesANDROID(") + r"""
int main(void)
{
    struct AHardwareBuffer b = { 0x4300 };
    VkAndroidHardwareBufferPropertiesANDROID p = {0};
    assert(tu_GetAndroidHardwareBufferPropertiesANDROID(NULL, &b, &p) ==
           VK_ERROR_INVALID_EXTERNAL_HANDLE);
    assert(!calls && !p.memoryTypeBits);
    b.usage = 0x300;
    assert(tu_GetAndroidHardwareBufferPropertiesANDROID(NULL, &b, &p) == VK_SUCCESS);
    assert(calls == 1 && p.memoryTypeBits == 7);
}
""", "-I", HEADERS)

    def test_software_control(self):
        icd = Path("/usr/share/vulkan/icd.d/lvp_icd.json")
        if not icd.exists() or not (HEADERS / "vulkan/vulkan_core.h").exists():
            self.skipTest("needs lavapipe and Vulkan headers")
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "render"
            subprocess.run(["gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-I", HEADERS,
                            SCRIPTS / "native/gpu_render.c", "-l:libvulkan.so.1", "-o", binary], check=True)
            env = dict(os.environ, VK_DRIVER_FILES=str(icd), VK_ICD_FILENAMES=str(icd))
            for argv, rc in [(["--control"], 0), ([], 1)]:
                proc = subprocess.run([binary, *argv], env=env, capture_output=True, text=True, timeout=20)
                self.assertEqual(proc.returncode, rc, proc.stdout + proc.stderr)
                self.assertIn("controlRender=passed pixels=4096", proc.stdout)
                self.assertNotIn("protectedRender=submitted", proc.stdout)
