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

static void narrowRows(const P010Stripe &s, size_t first, size_t end)
{
    for (size_t i = first; i < end; ++i) {
        const size_t row = i < s.height ? i : i + s.rows - s.height;
        const auto *from = s.src + 2 * row * s.srcPitch;
        auto *to = s.dst + row * s.dstPitch;
        const auto *pattern = tile.values[i >= s.height][i & 63];
        size_t x = 0;
#ifdef __aarch64__
        // Add the threshold before extracting the high byte.
        for (; x + 64 <= s.width; x += 64) {
            if (x + 256 < s.width)
                __builtin_prefetch(from + 2 * x + 512, 0, 0);
            auto a = vld1q_u8_x4(from + 2 * x);
            auto b = vld1q_u8_x4(from + 2 * x + 64);
            vst1q_u8(to + x, dither(a.val[0], a.val[1], pattern + 0));
            vst1q_u8(to + x + 16, dither(a.val[2], a.val[3], pattern + 16));
            vst1q_u8(to + x + 32, dither(b.val[0], b.val[1], pattern + 32));
            vst1q_u8(to + x + 48, dither(b.val[2], b.val[3], pattern + 48));
        }
#endif
        for (; x < s.width; ++x) {
            const unsigned sample = from[2 * x] | (from[2 * x + 1] << 8);
            const unsigned value = (sample + pattern[x & 63]) >> 8;
            to[x] = value > 255 ? 255 : value;
        }
    }
}

// BT.2020 non-constant luminance, limited-range P010 to full-range RGB.
// Q13 keeps the PQ/HLG code values in their original transfer function.
static constexpr int yScale = 9567, rv = 13792, gu = -1539, gv = -5344, bu = 17597;
static constexpr int rounding = 1 << 12;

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
    auto y = vmlal_n_s16(vdupq_n_s32(rounding), luma, yScale);
    auto r = clip10(vaddq_s32(y, red));
    auto g = clip10(vaddq_s32(y, green));
    auto b = clip10(vaddq_s32(y, blue));
    return vorrq_u32(vorrq_u32(vdupq_n_u32(0xc0000000), r),
                     vorrq_u32(vshlq_n_u32(g, 10), vshlq_n_u32(b, 20)));
}
#endif

static void rgbRows(const P010Stripe &s, size_t first, size_t end)
{
    // Each worker owns whole 2x2 chroma cells. Read the interleaved UV
    // plane once for both luma rows, skipping padding before that plane.
    for (size_t i = first; i < end; i += 2) {
        const auto *src = reinterpret_cast<const uint16_t *>(s.src) + i * s.srcPitch;
        const auto *uv = reinterpret_cast<const uint16_t *>(s.src) + (s.rows + i / 2) * s.srcPitch;
        auto *dst = reinterpret_cast<uint32_t *>(s.dst) + i * s.dstPitch;
        size_t x = 0;
#ifdef __aarch64__
        // Burst 128 bytes at a time from uncached DMA-BUFs. Copy only
        // the input, keeping stores sequential for each output scanline.
        alignas(64) uint16_t pixels[3][64];
        for (; x + 64 <= s.width; x += 64) {
            for (size_t plane = 0; plane < 3; ++plane) {
                const auto *p = (plane == 2 ? uv : src + plane * s.srcPitch) + x;
                auto a = vld1q_u16_x4(p);
                auto b = vld1q_u16_x4(p + 32);
                vst1q_u16_x4(pixels[plane], a);
                vst1q_u16_x4(pixels[plane] + 32, b);
            }
            for (size_t k = 0; k < 64; k += 8) {
                auto c = vsubq_s16(vreinterpretq_s16_u16(vshrq_n_u16(vld1q_u16(pixels[2] + k), 6)),
                                    vdupq_n_s16(512));
                auto u = vuzp1_s16(vget_low_s16(c), vget_high_s16(c));
                auto v = vuzp2_s16(vget_low_s16(c), vget_high_s16(c));
                auto r = vmull_n_s16(v, rv);
                auto g = vmlal_n_s16(vmull_n_s16(u, gu), v, gv);
                auto b = vmull_n_s16(u, bu);
                for (size_t j = 0; j < 2; ++j) {
                    auto y = vsubq_s16(vreinterpretq_s16_u16(vshrq_n_u16(vld1q_u16(pixels[j] + k), 6)),
                                       vdupq_n_s16(64));
                    auto even = pack10(vuzp1_s16(vget_low_s16(y), vget_high_s16(y)), r, g, b);
                    auto odd = pack10(vuzp2_s16(vget_low_s16(y), vget_high_s16(y)), r, g, b);
                    vst1q_u32(dst + j * s.dstPitch + x + k, vzip1q_u32(even, odd));
                    vst1q_u32(dst + j * s.dstPitch + x + k + 4, vzip2q_u32(even, odd));
                }
            }
        }
#endif
        for (; x < s.width; x += 2) {
            int u = (uv[x] >> 6) - 512, v = (uv[x + 1] >> 6) - 512;
            for (size_t row = 0; row < 2; ++row) {
                const auto *in = src + row * s.srcPitch + x;
                auto *out = dst + row * s.dstPitch + x;
                for (size_t k = 0; k < 2; ++k) {
                    int y = ((in[k] >> 6) - 64) * yScale + rounding;
                    out[k] = 0xc0000000u | clip10(y + v * rv) |
                             (clip10(y + u * gu + v * gv) << 10) | (clip10(y + u * bu) << 20);
                }
            }
        }
    }
}

static void *convertP010Stripe(void *arg)
{
    // Big and little cores finish at different rates. Claim short runs of
    // complete rows so that no single core holds up the rest of the frame.
    auto &s = *static_cast<P010Stripe *>(arg);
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
    return nullptr;
}

static void convertP010(const uint8_t *src, uint8_t *dst, size_t width,
                        size_t height, size_t rows, size_t srcPitch, bool rgb = false,
                        size_t dstPitch = 0)
{
    if (!dstPitch)
        dstPitch = srcPitch;
    const size_t lines = rgb ? height : height + height / 2;
    const size_t count = width * height >= 3840 * 2160 ? 8 :
                         width * height >= 1920 * 1080 ? 4 : 1;
    P010Stripe work{src, dst, width, srcPitch, dstPitch, height, rows, 0, lines, rgb};
    pthread_t threads[7];
    size_t started = 0;
    for (size_t i = 1; i < count; ++i)
        if (!pthread_create(&threads[started], nullptr, convertP010Stripe, &work))
            ++started;
    convertP010Stripe(&work);
    for (size_t i = 0; i < started; ++i)
        pthread_join(threads[i], nullptr);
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
