// SPDX-License-Identifier: GPL-2.0-only
// Route-B uses linear buffers and lacks the KGSL conversion engine. The
// Kalama CPU filter accepts RGBA input but leaves the NV12 output untouched.
#include <asm/stat.h>
#include <linux/dma-buf.h>
#include <linux/errno.h>
#include <linux/mman.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif

extern "C" {
void *mmap(void *, size_t, int, int, int, long);
int munmap(void *, size_t);
int fstat(int, struct stat *);
int ioctl(int, int, ...);
int *__errno();
void *memcpy(void *, const void *, size_t);
using pthread_t = long;
struct alignas(8) qc2_mutex_t { int32_t words[10]; };
struct alignas(8) qc2_cond_t { int32_t words[12]; };
int pthread_create(pthread_t *, const void *, void *(*)(void *), void *);
int pthread_join(pthread_t, void **);
int pthread_mutex_lock(qc2_mutex_t *);
int pthread_mutex_unlock(qc2_mutex_t *);
int pthread_cond_wait(qc2_cond_t *, qc2_mutex_t *);
int pthread_cond_signal(qc2_cond_t *);
int pthread_cond_broadcast(qc2_cond_t *);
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

struct P010Stripe {
    const uint8_t *src;
    uint8_t *dst;
    size_t width, srcPitch, dstPitch, height, rows, next, end;
    bool rgb;
};

// Scramble the phase of each 2x2 dither cell to avoid a fixed checkerboard.
// Pair U and V thresholds, and keep them stable across frames.
struct DitherTile {
    alignas(64) uint16_t values[2][64][64]{};

    constexpr DitherTile()
    {
        uint32_t state = 0x12345678;
        for (unsigned plane = 0; plane < 2; ++plane) {
            const unsigned step = 1 + plane;
            for (unsigned y = 0; y < 64; y += 2) {
                for (unsigned x = 0; x < 64; x += 2 * step) {
                    state = state * 1664525u + 1013904223u;
                    unsigned phase = state >> 30;
                    for (unsigned k = 0; k < step; ++k) {
                        values[plane][y][x + k] = phase * 64;
                        values[plane][y][x + step + k] = (phase ^ 2) * 64;
                        values[plane][y + 1][x + k] = (phase ^ 3) * 64;
                        values[plane][y + 1][x + step + k] = (phase ^ 1) * 64;
                    }
                }
            }
        }
    }
};
static constexpr DitherTile tile;

#ifdef __aarch64__
static inline uint8x16_t dither(uint8x16_t a, uint8x16_t b, const uint16_t *threshold)
{
    const auto lo = vqaddq_u16(vreinterpretq_u16_u8(a), vld1q_u16(threshold));
    const auto hi = vqaddq_u16(vreinterpretq_u16_u8(b), vld1q_u16(threshold + 8));
    return vuzp2q_u8(vreinterpretq_u8_u16(lo), vreinterpretq_u8_u16(hi));
}
#endif

static inline void storeBytes(uint8_t *dst, const uint8_t *src, size_t count)
{
#ifdef __aarch64__
    size_t k = 0;
    for (; k + 64 <= count; k += 64)
        vst1q_u8_x4(dst + k, vld1q_u8_x4(src + k));
    for (; k + 16 <= count; k += 16)
        vst1q_u8(dst + k, vld1q_u8(src + k));
    for (; k < count; ++k)
        dst[k] = src[k];
#else
    memcpy(dst, src, count);
#endif
}

static void narrowRows(const P010Stripe &s, size_t first, size_t end)
{
    constexpr size_t tilePx = 1024;
    alignas(64) uint8_t inBuf[2 * tilePx];
    alignas(64) uint8_t outBuf[tilePx];

    for (size_t i = first; i < end; ++i) {
        const size_t row = i < s.height ? i : i + s.rows - s.height;
        const auto *from = s.src + 2 * row * s.srcPitch;
        auto *to = s.dst + row * s.dstPitch;
        const auto *pattern = tile.values[i >= s.height][i & 63];
        for (size_t x = 0; x < s.width; x += tilePx) {
            const size_t n = s.width - x < tilePx ? s.width - x : tilePx;
            // Burst-read uncached DMA-BUF pixels into L1, then stream sequential writes.
            memcpy(inBuf, from + 2 * x, 2 * n);
            size_t k = 0;
#ifdef __aarch64__
            // Add the threshold before extracting the high byte.
            for (; k + 64 <= n; k += 64) {
                auto a = vld1q_u8_x4(inBuf + 2 * k);
                auto b = vld1q_u8_x4(inBuf + 2 * k + 64);
                vst1q_u8(outBuf + k, dither(a.val[0], a.val[1], pattern + 0));
                vst1q_u8(outBuf + k + 16, dither(a.val[2], a.val[3], pattern + 16));
                vst1q_u8(outBuf + k + 32, dither(b.val[0], b.val[1], pattern + 32));
                vst1q_u8(outBuf + k + 48, dither(b.val[2], b.val[3], pattern + 48));
            }
#endif
            for (; k < n; ++k) {
                const unsigned sample = inBuf[2 * k] | (inBuf[2 * k + 1] << 8);
                const unsigned value = (sample + pattern[k & 63]) >> 8;
                outBuf[k] = value > 255 ? 255 : value;
            }
            storeBytes(to + x, outBuf, n);
        }
    }
}

// BT.2020 non-constant luminance, limited-range P010 to full-range RGB.
// Q13 keeps the PQ/HLG code values in their original transfer function.
static constexpr int yScale = 9567, rv = 13792, gu = -1539, gv = -5344, bu = 17597;
static constexpr int rounding = 1 << 12;
static constexpr int rBias = rounding - 64 * yScale - 512 * rv;
static constexpr int gBias = rounding - 64 * yScale - 512 * (gu + gv);
static constexpr int bBias = rounding - 64 * yScale - 512 * bu;

static unsigned clip10(int value)
{
    return value <= 0 ? 0 : value >= (1023 << 13) ? 1023 : value >> 13;
}

#ifdef __aarch64__
static inline uint32x4_t clip10(int32x4_t value)
{
    return vshrq_n_u32(vreinterpretq_u32_s32(vminq_s32(vmaxq_s32(value,
        vdupq_n_s32(0)), vdupq_n_s32(1023 << 13))), 13);
}

static inline uint32x4_t pack10(int16x4_t luma, int32x4_t red, int32x4_t green, int32x4_t blue)
{
    auto y = vmull_n_s16(luma, yScale);
    auto r = clip10(vaddq_s32(y, red));
    auto g = clip10(vaddq_s32(y, green));
    auto b = clip10(vaddq_s32(y, blue));
    return vorrq_u32(vorrq_u32(vdupq_n_u32(0xc0000000), r),
                     vorrq_u32(vshlq_n_u32(g, 10), vshlq_n_u32(b, 20)));
}
#endif

static inline void storeRow(uint32_t *dst, const uint32_t *src, size_t count)
{
#ifdef __aarch64__
    size_t k = 0;
    for (; k + 16 <= count; k += 16)
        vst1q_u32_x4(dst + k, vld1q_u32_x4(src + k));
    for (; k + 4 <= count; k += 4)
        vst1q_u32(dst + k, vld1q_u32(src + k));
    for (; k < count; ++k)
        dst[k] = src[k];
#else
    memcpy(dst, src, count * sizeof(uint32_t));
#endif
}

static void rgbRows(const P010Stripe &s, size_t first, size_t end)
{
    // Burst-read uncached DMA-BUF rows into L1, convert both rows of each 2x2
    // chroma cell purely in cache, then flush each output row contiguously so
    // write-combining buffers coalesce full 64-byte bursts instead of splitting
    // interleaved 32-byte writes across two scanlines.
    constexpr size_t tilePx = 1024;
    alignas(64) uint16_t yBuf[2][tilePx];
    alignas(64) uint16_t uvBuf[tilePx];
    alignas(64) uint32_t outBuf[2][tilePx];

    for (size_t i = first; i < end; i += 2) {
        const auto *src0 = reinterpret_cast<const uint16_t *>(s.src) + i * s.srcPitch;
        const auto *src1 = src0 + s.srcPitch;
        const auto *uv = reinterpret_cast<const uint16_t *>(s.src) + (s.rows + i / 2) * s.srcPitch;
        auto *dst0 = reinterpret_cast<uint32_t *>(s.dst) + i * s.dstPitch;
        auto *dst1 = dst0 + s.dstPitch;
        for (size_t x = 0; x < s.width; x += tilePx) {
            const size_t n = s.width - x < tilePx ? s.width - x : tilePx;
            const size_t copyBytes = n * sizeof(uint16_t);
            memcpy(yBuf[0], src0 + x, copyBytes);
            memcpy(yBuf[1], src1 + x, copyBytes);
            memcpy(uvBuf, uv + x, copyBytes);
            size_t k = 0;
#ifdef __aarch64__
            const auto rBase = vdupq_n_s32(rBias);
            const auto gBase = vdupq_n_s32(gBias);
            const auto bBase = vdupq_n_s32(bBias);
            for (; k + 16 <= n; k += 16) {
                auto c = vld2q_u16(uvBuf + k);
                auto u10 = vreinterpretq_s16_u16(vshrq_n_u16(c.val[0], 6));
                auto v10 = vreinterpretq_s16_u16(vshrq_n_u16(c.val[1], 6));
                auto rLo = vmlal_n_s16(rBase, vget_low_s16(v10), rv);
                auto rHi = vmlal_n_s16(rBase, vget_high_s16(v10), rv);
                auto gLo = vmlal_n_s16(vmlal_n_s16(gBase, vget_low_s16(u10), gu),
                                       vget_low_s16(v10), gv);
                auto gHi = vmlal_n_s16(vmlal_n_s16(gBase, vget_high_s16(u10), gu),
                                       vget_high_s16(v10), gv);
                auto bLo = vmlal_n_s16(bBase, vget_low_s16(u10), bu);
                auto bHi = vmlal_n_s16(bBase, vget_high_s16(u10), bu);
                for (size_t j = 0; j < 2; ++j) {
                    auto y = vld2q_u16(yBuf[j] + k);
                    auto ye = vreinterpretq_s16_u16(vshrq_n_u16(y.val[0], 6));
                    auto yo = vreinterpretq_s16_u16(vshrq_n_u16(y.val[1], 6));
                    uint32x4x2_t pxLo{{pack10(vget_low_s16(ye), rLo, gLo, bLo),
                                       pack10(vget_low_s16(yo), rLo, gLo, bLo)}};
                    uint32x4x2_t pxHi{{pack10(vget_high_s16(ye), rHi, gHi, bHi),
                                       pack10(vget_high_s16(yo), rHi, gHi, bHi)}};
                    vst2q_u32(outBuf[j] + k, pxLo);
                    vst2q_u32(outBuf[j] + k + 8, pxHi);
                }
            }
#endif
            for (; k < n; k += 2) {
                int u = (uvBuf[k] >> 6) - 512, v = (uvBuf[k + 1] >> 6) - 512;
                int r = v * rv, g = u * gu + v * gv, b = u * bu;
                for (size_t j = 0; j < 2; ++j) {
                    for (size_t p = 0; p < 2; ++p) {
                        int y = ((yBuf[j][k + p] >> 6) - 64) * yScale + rounding;
                        outBuf[j][k + p] = 0xc0000000u | clip10(y + r) |
                                           (clip10(y + g) << 10) | (clip10(y + b) << 20);
                    }
                }
            }
            storeRow(dst0 + x, outBuf[0], n);
            storeRow(dst1 + x, outBuf[1], n);
        }
    }
}

static void runP010Job(const P010Stripe &sConst)
{
    // Big and little cores finish at different rates. Claim short runs of
    // complete rows so that no single core holds up the rest of the frame.
    auto &s = const_cast<P010Stripe &>(sConst);
    constexpr size_t chunk = 16;
    for (;;) {
        size_t first = __atomic_fetch_add(&s.next, chunk, __ATOMIC_RELAXED);
        if (first >= s.end)
            break;
        size_t end = first + chunk < s.end ? first + chunk : s.end;
        if (s.rgb)
            rgbRows(s, first, end);
        else
            narrowRows(s, first, end);
    }
}

struct P010Pool {
    qc2_mutex_t runLock{};
    qc2_mutex_t lock{};
    qc2_cond_t startCond{};
    qc2_cond_t doneCond{};
    pthread_t threads[7]{};
    const P010Stripe *job = nullptr;
    size_t started = 0;
    size_t remaining = 0;
    uint64_t generation = 0;
    bool initAttempted = false;
    bool stop = false;
};

static P010Pool p010Pool;

static void *p010Worker(void *)
{
    uint64_t seen = 0;
    pthread_mutex_lock(&p010Pool.lock);
    for (;;) {
        while (!p010Pool.stop && p010Pool.generation == seen)
            pthread_cond_wait(&p010Pool.startCond, &p010Pool.lock);
        if (p010Pool.stop)
            break;
        seen = p010Pool.generation;
        const auto *job = p010Pool.job;
        pthread_mutex_unlock(&p010Pool.lock);
        if (job)
            runP010Job(*job);
        pthread_mutex_lock(&p010Pool.lock);
        if (--p010Pool.remaining == 0)
            pthread_cond_signal(&p010Pool.doneCond);
    }
    pthread_mutex_unlock(&p010Pool.lock);
    return nullptr;
}

__attribute__((destructor)) static void stopP010Pool()
{
    pthread_mutex_lock(&p010Pool.runLock);
    pthread_mutex_lock(&p010Pool.lock);
    p010Pool.stop = true;
    p010Pool.initAttempted = true;
    size_t n = p010Pool.started;
    p010Pool.started = 0;
    if (n)
        pthread_cond_broadcast(&p010Pool.startCond);
    pthread_mutex_unlock(&p010Pool.lock);
    for (size_t i = 0; i < n; ++i)
        pthread_join(p010Pool.threads[i], nullptr);
    pthread_mutex_unlock(&p010Pool.runLock);
}

static void convertP010(const uint8_t *src, uint8_t *dst, size_t width,
                        size_t height, size_t rows, size_t srcPitch, bool rgb = false,
                        size_t dstPitch = 0)
{
    if (!dstPitch)
        dstPitch = srcPitch;
    const size_t lines = rgb ? height : height + height / 2;
    P010Stripe work{src, dst, width, srcPitch, dstPitch, height, rows, 0, lines, rgb};
    if (width * height < 1920 * 1080) {
        runP010Job(work);
        return;
    }

    // Reuse persistent workers across frames (caller participates as the 8th thread)
    // to eliminate per-frame pthread_create/join overhead on 60 fps live wallpapers.
    pthread_mutex_lock(&p010Pool.runLock);
    pthread_mutex_lock(&p010Pool.lock);
    if (!p010Pool.initAttempted) {
        p010Pool.initAttempted = true;
        while (!p010Pool.stop && p010Pool.started < 7) {
            if (pthread_create(&p010Pool.threads[p010Pool.started], nullptr, p010Worker, nullptr))
                break;
            ++p010Pool.started;
        }
    }
    const size_t workers = p010Pool.started;
    if (workers) {
        p010Pool.job = &work;
        p010Pool.remaining = workers;
        ++p010Pool.generation;
        pthread_cond_broadcast(&p010Pool.startCond);
    }
    pthread_mutex_unlock(&p010Pool.lock);

    runP010Job(work);

    if (workers) {
        pthread_mutex_lock(&p010Pool.lock);
        while (p010Pool.remaining)
            pthread_cond_wait(&p010Pool.doneCond, &p010Pool.lock);
        p010Pool.job = nullptr;
        pthread_mutex_unlock(&p010Pool.lock);
    }
    pthread_mutex_unlock(&p010Pool.runLock);
}

int QC2ImageConverter::process(Graphic *src, Graphic *dst)
{
    constexpr unsigned rgba8888 = 1, flexible420 = 0x23, venusNV12 = 0x7fa30c04;
    const bool rgb = src && dst && src->format() == 0x36 && dst->format() == 0x2b;
    if (!src || !dst || (!rgb && dst->format() != venusNV12) ||
        src->width() != dst->width() || src->height() != dst->height() ||
        src->offset() || dst->offset())
        return stock(this, src, dst);

    // Vermeer Route-B gralloc backs flexible 420 camera streams with
    // linear NV12. Do not infer this layout for other flexible YUV buffers.
    const bool camera = src->format() == flexible420;
    const bool p010 = src->format() == 0x36;
    if (!camera && !p010 && src->format() != rgba8888)
        return stock(this, src, dst);

    const size_t width = src->width(), height = src->height();
    const size_t stride = src->stride(), dstStride = dst->stride();
    const size_t rows = rgb ? src->sliceHeight() : dst->sliceHeight();
    const size_t dstRows = dst->sliceHeight();
    const size_t y = rgb ? dstStride / 4 : dstStride;
    if (rgb && dstStride % 4)
        return -1;
    const size_t inSize = src->allocSize(), outSize = dst->allocSize();
    if (!width || !height || ((width | height) & 1) || rows < height || dstRows < height ||
        width > INT32_MAX || height > INT32_MAX || stride > INT32_MAX || dstStride > INT32_MAX)
        return -1;
    const size_t srcPitch = (width + 127) & ~size_t(127);
    if (rgb) {
        // Route-B allocator aligns P010 to 128 px / 32 rows, while linear
        // RGBA1010102 aligns to 64 px (256 bytes) / 16 rows.
        const size_t dstPitch64 = (width + 63) & ~size_t(63);
        if (rows != ((height + 31) & ~size_t(31)) || stride != 2 * srcPitch ||
            (y != dstPitch64 && y != srcPitch))
            return stock(this, src, dst);
        if (rows > SIZE_MAX / stride || height / 2 > SIZE_MAX / stride - rows ||
            height > SIZE_MAX / dstStride ||
            stride * (rows + height / 2) > inSize || dstStride * height > outSize)
            return -1;
    } else {
        if ((camera || p010) && (src->sliceHeight() != rows ||
                rows != ((height + 31) & ~size_t(31)) ||
                y != srcPitch))
            return stock(this, src, dst);
        if (camera && (stride != y || inSize != outSize))
            return stock(this, src, dst);
        if (p010 && (stride != 2 * y || stride * (rows + height / 2) > inSize))
            return stock(this, src, dst);
        if (stride < width * (camera ? 1 : p010 ? 2 : 4) || y < width ||
            stride * height > inSize || y * (rows + height / 2) > outSize)
            return -1;
    }

    const int in = src->fd(), out = dst->fd();
    if ((camera || p010) && in >= 0 && out >= 0) {
        // Duplicate DMA-BUFs need no NV12 copy. Never narrow P010 in place.
        struct stat a, b;
        if (in == out || (!fstat(in, &a) && !fstat(out, &b) && a.st_ino &&
                          a.st_dev == b.st_dev && a.st_ino == b.st_ino))
            return p010 ? -1 : 0;
    }
    auto input = static_cast<uint8_t *>(mmap(nullptr, inSize, PROT_READ, MAP_SHARED, in, 0));
    if (input == reinterpret_cast<void *>(-1))
        return -1;
    auto output = static_cast<uint8_t *>(mmap(nullptr, outSize, PROT_WRITE, MAP_SHARED, out, 0));
    int result = -1;
    if (output != reinterpret_cast<void *>(-1)) {
        if (sync(in, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ)) {
            if (sync(out, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE)) {
                if (p010) {
                    convertP010(input, output, width, height, rows, rgb ? srcPitch : y, rgb, y);
                    result = 0;
                } else if (camera) {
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
