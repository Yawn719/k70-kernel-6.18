// SPDX-License-Identifier: GPL-2.0-only
// Route-B uses linear buffers and lacks the KGSL conversion engine. The
// Kalama CPU filter accepts RGBA input but leaves the NV12 output untouched.
#include <asm/stat.h>
#include <linux/dma-buf.h>
#include <linux/errno.h>
#include <linux/mman.h>
#include <stddef.h>
#include <stdint.h>

extern "C" {
void *mmap(void *, size_t, int, int, int, long);
int munmap(void *, size_t);
int fstat(int, struct stat *);
int ioctl(int, int, ...);
int *__errno();
void *memcpy(void *, const void *, size_t);
using pthread_t = long;
int pthread_create(pthread_t *, const void *, void *(*)(void *), void *);
int pthread_join(pthread_t, void **);
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
int dlclose(void *);
int ABGRToNV12(const uint8_t *, int, uint8_t *, int, uint8_t *, int, int, int);
}

namespace qc2 {
// Only use exported QC2 accessors. No dependency on object layout.
struct QC2Buffer {
    struct Graphic {
        unsigned format() const;
        unsigned width() const;
        unsigned height() const;
        unsigned stride() const;
        unsigned sliceHeight() const;
        unsigned allocSize() const;
        unsigned offset() const;
        int fd() const;
    };
};
using Graphic = QC2Buffer::Graphic;
struct QC2ImageConverter {
    int process(Graphic *, Graphic *);
};

static int stock(QC2ImageConverter *self, Graphic *src, Graphic *dst)
{
    // Look up the implementation in the original dependency, outside this filter.
    constexpr int rtldNow = 2;
    void *utils = dlopen("libqcodec2_utils.so", rtldNow);
    if (!utils)
        return -1;
    using Process = int (*)(QC2ImageConverter *, Graphic *, Graphic *);
    auto process = reinterpret_cast<Process>(dlsym(utils,
        "_ZN3qc217QC2ImageConverter7processEPNS_9QC2Buffer7GraphicES3_"));
    int result = process ? process(self, src, dst) : -1;
    dlclose(utils);
    return result;
}

static bool sync(int fd, uint64_t flags)
{
    dma_buf_sync request{flags};
    int result;
    do {
        result = ioctl(fd, DMA_BUF_IOCTL_SYNC, &request);
    } while (result < 0 && (*__errno() == EINTR || *__errno() == EAGAIN));
    return result == 0;
}

struct Stripe {
    const uint8_t *src;
    uint8_t *y, *uv;
    int srcStride, dstStride, width, height;
    int result;
};

static void *convertStripe(void *arg)
{
    auto &s = *static_cast<Stripe *>(arg);
    // Read uncached DMA-BUF rows once. Batch whole chroma pairs to amortize
    // libyuv setup and scratch allocation without increasing the stack budget.
    alignas(64) uint8_t tile[32768];
    const int bytes = 4 * s.width;
    const int capacity = (int(sizeof(tile)) / bytes) & ~1;
    for (int row = 0; row < s.height; row += capacity) {
        const int lines = s.height - row < capacity ? s.height - row : capacity;
        const auto *input = s.src + size_t(row) * s.srcStride;
        if (s.srcStride == bytes)
            memcpy(tile, input, lines * bytes);
        else
            for (int i = 0; i < lines; ++i)
                memcpy(tile + i * bytes, input + size_t(i) * s.srcStride, bytes);
        s.result = ABGRToNV12(tile, bytes, s.y + size_t(row) * s.dstStride, s.dstStride,
                             s.uv + size_t(row / 2) * s.dstStride, s.dstStride, s.width, lines);
        if (s.result)
            break;
    }
    return nullptr;
}

static int convert(const uint8_t *src, int rgba, uint8_t *y, int stride, uint8_t *uv,
                   int width, int height)
{
    if (width > 4096 || width * int64_t(height) < 1920 * 1080 || height < 8)
        return ABGRToNV12(src, rgba, y, stride, uv, stride, width, height);

    // Each pair of luma rows owns one chroma row. Include the caller in the work.
    Stripe stripes[4];
    pthread_t threads[3];
    int started = 0;
    for (int i = 0; i < 4; ++i) {
        int row = (height / 8 * 2) * i;
        int lines = i == 3 ? height - row : height / 8 * 2;
        stripes[i] = {src + size_t(row) * rgba, y + size_t(row) * stride,
                      uv + size_t(row / 2) * stride, rgba, stride, width, lines, -1};
        if (i < 3 && !pthread_create(&threads[started], nullptr, convertStripe, &stripes[i]))
            ++started;
        else
            convertStripe(&stripes[i]);
    }
    for (int i = 0; i < started; ++i)
        pthread_join(threads[i], nullptr);
    for (const auto &stripe : stripes)
        if (stripe.result)
            return stripe.result;
    return 0;
}

int QC2ImageConverter::process(Graphic *src, Graphic *dst)
{
    constexpr unsigned rgba8888 = 1, flexible420 = 0x23, venusNV12 = 0x7fa30c04;
    if (!src || !dst || dst->format() != venusNV12 ||
        src->width() != dst->width() || src->height() != dst->height() ||
        src->offset() || dst->offset())
        return stock(this, src, dst);

    // Vermeer Route-B gralloc backs flexible 420 camera streams with
    // linear NV12. Do not infer this layout for other flexible YUV buffers.
    const bool camera = src->format() == flexible420;
    if (!camera && src->format() != rgba8888)
        return stock(this, src, dst);

    const size_t width = src->width(), height = src->height();
    const size_t stride = src->stride(), y = dst->stride(), rows = dst->sliceHeight();
    const size_t inSize = src->allocSize(), outSize = dst->allocSize();
    if (camera && (stride != y || src->sliceHeight() != rows || inSize != outSize ||
                   rows != ((height + 31) & ~size_t(31)) ||
                   y != ((width + 127) & ~size_t(127))))
        return stock(this, src, dst);
    if (!width || !height || ((width | height) & 1) || rows < height ||
        stride < width * (camera ? 1 : 4) || y < width || stride > INT32_MAX ||
        y > INT32_MAX || stride * height > inSize || y * (rows + height / 2) > outSize)
        return -1;

    const int in = src->fd(), out = dst->fd();
    if (camera && in >= 0 && out >= 0) {
        // Binder can deliver duplicate descriptors for one DMA-BUF. Both
        // planes already have the requested layout and offset in this case.
        struct stat a, b;
        if (in == out || (!fstat(in, &a) && !fstat(out, &b) && a.st_ino &&
                          a.st_dev == b.st_dev && a.st_ino == b.st_ino))
            return 0;
    }
    auto input = static_cast<uint8_t *>(mmap(nullptr, inSize, PROT_READ, MAP_SHARED, in, 0));
    if (input == reinterpret_cast<void *>(-1))
        return -1;
    auto output = static_cast<uint8_t *>(mmap(nullptr, outSize, PROT_WRITE, MAP_SHARED, out, 0));
    int result = -1;
    if (output != reinterpret_cast<void *>(-1)) {
        if (sync(in, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ)) {
            if (sync(out, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE)) {
                if (camera) {
                    // The UV plane starts after the aligned luma scanlines.
                    memcpy(output, input, stride * height);
                    memcpy(output + y * rows, input + stride * rows, stride * (height / 2));
                    result = 0;
                } else {
                    // Android RGBA byte order is libyuv ABGR on little-endian arm64.
                    result = convert(input, stride, output, y, output + y * rows, width, height);
                }
                if (!sync(out, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE))
                    result = -1;
            }
            if (!sync(in, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ))
                result = -1;
        }
        munmap(output, outSize);
    }
    munmap(input, inSize);
    return result;
}
} // namespace qc2
