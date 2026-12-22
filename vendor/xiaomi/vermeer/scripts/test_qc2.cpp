// SPDX-License-Identifier: GPL-2.0-only
// Exercise the same QC2 accessors and DMA-BUF boundaries as the device filter.
#define fstat test_stat
#define mmap test_map
#define munmap test_unmap
#define ioctl test_ioctl
#define dlopen test_open
#include "../hal/video/qc2.cpp"
#include <assert.h>
#include <initializer_list>

using namespace qc2;
static Graphic input, output;
static unsigned char src[1920 * 1088 * 3 / 2], dst[sizeof(src)];
static unsigned char p010[sizeof(src) * 2];
static unsigned size = sizeof(src), pitch = 1920, format = 0x23;
static int syncs, delegated, maps;
static bool same_inode, other_device, stat_error, wallpaper;
static uint16_t wallSrc[1280 * 2656 * 3 / 2];
static uint32_t wallDst[1280 * 2656];
static unsigned wallSize = sizeof(wallDst);
extern "C" int test_stat(int fd, struct stat *s)
{
    if (stat_error) return -1;
    s->st_dev = other_device ? fd : 1;
    s->st_ino = same_inode ? 99 : fd;
    return 0;
}

unsigned Graphic::format() const { return this == &input ? ::format : wallpaper ? 0x2b : 0x7fa30c04; }
unsigned Graphic::width() const { return wallpaper ? 1224 : 1920; }
unsigned Graphic::height() const { return wallpaper ? 2656 : 1080; }
unsigned Graphic::stride() const { return this == &input ? pitch : wallpaper ? 5120 : 1920; }
unsigned Graphic::sliceHeight() const { return wallpaper ? 2656 : 1088; }
unsigned Graphic::allocSize() const
{
    if (wallpaper) return this == &input ? sizeof(wallSrc) : wallSize;
    return this == &input && ::format == 0x36 ? 2 * size : size;
}
unsigned Graphic::offset() const { return 0; }
int Graphic::fd() const { return this == &input ? 10 : 11; }

extern "C" void *test_map(void *, size_t n, int, int, int fd, long)
{
    ++maps;
    if (wallpaper) {
        assert(n == (fd == 10 ? sizeof(wallSrc) : sizeof(wallDst)));
        return fd == 10 ? static_cast<void *>(wallSrc) : static_cast<void *>(wallDst);
    }
    if (fd == 10 && format == 0x36) {
        assert(n == sizeof(p010));
        return p010;
    }
    assert(n == sizeof(src));
    return fd == 10 ? src : dst;
}
extern "C" int test_unmap(void *, size_t) { return 0; }
extern "C" int test_ioctl(int, int, ...) { ++syncs; return 0; }
extern "C" void *test_open(const char *, int) { ++delegated; return nullptr; }
extern "C" int *__errno() { static int error; return &error; }
extern "C" int ABGRToNV12(const uint8_t *, int, uint8_t *, int, uint8_t *, int, int, int)
{
    assert(false);
    return -1;
}

static void checkFrame(size_t width, size_t height, size_t rows, size_t pitch)
{
    static uint8_t frame[3840 * 2176 * 3 / 2];
    static uint8_t samples[sizeof(frame) * 2];
    const size_t size = pitch * (rows + height / 2);
    for (size_t i = 0; i < size; ++i) {
        frame[i] = 0;
        samples[2 * i] = 0;
        samples[2 * i + 1] = 1 + i % 251;
    }
    convertP010(samples, frame, width, height, rows, pitch);
    for (size_t i = 0; i < size; ++i) {
        const bool active = i % pitch < width && (i / pitch < height || i / pitch >= rows);
        assert(frame[i] == (active ? samples[2 * i + 1] : 0));
    }
}

static void checkGradient()
{
    constexpr size_t width = 130, height = 64;
    uint8_t samples[width * height * 3], frame[sizeof(samples) / 2];
    for (unsigned code : {400u, 401u, 402u, 403u, 1023u}) {
        for (size_t i = 0; i < sizeof(frame); ++i) {
            samples[2 * i] = (code & 3) << 6;
            samples[2 * i + 1] = code >> 2;
        }
        convertP010(samples, frame, width, height, height, width);
        for (size_t y = 0; y < height * 3 / 2; y += 2) {
            size_t step = y < height ? 1 : 2;
            for (size_t x = 0; x + 2 * step <= width; x += 2 * step) {
                const auto *pair = frame + y * width + x;
                unsigned sum = pair[0] + pair[step] + pair[width] + pair[width + step];
                assert(sum == (code > 1020 ? 1020 : code));
                if (step == 2) {
                    assert(pair[0] == pair[1] && pair[2] == pair[3]);
                    assert(pair[width] == pair[width + 1]);
                }
            }
        }
    }
}

static void checkRgb10()
{
    constexpr size_t width = 130, height = 34, rows = 64, pitch = 256;
    uint16_t samples[pitch * (rows + height / 2)] = {};
    uint32_t frame[pitch * rows] = {};
    for (size_t i = pitch * rows; i < sizeof(samples) / 2; ++i)
        samples[i] = 512 << 6;
    // First chroma cell is saturated. Remaining cells form a neutral ramp.
    samples[pitch * rows] = 0;
    samples[pitch * rows + 1] = 1023 << 6;
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x)
            samples[y * pitch + x] = (x == 2 ? 64 : x == 3 ? 940 : 400 + x % 4) << 6;
    }
    convertP010(reinterpret_cast<const uint8_t *>(samples), reinterpret_cast<uint8_t *>(frame),
                width, height, rows, pitch, true);
    for (size_t i = 0; i < pitch * rows; ++i) {
        if (i % pitch >= width || i / pitch >= height) {
            assert(frame[i] == 0);
        } else if (i % pitch < 2 && i / pitch < 2) {
            assert((frame[i] & 0xfff003ffu) == 0xc00003ffu);
        } else {
            unsigned gray = (((samples[i] >> 6) - 64) * 1023 + 438) / 876;
            assert(frame[i] == (0xc0000000u | gray | (gray << 10) | (gray << 20)));
        }
    }
}

int main()
{
    checkRgb10();
    checkGradient();
    checkFrame(3840, 2176, 2176, 3840);
    checkFrame(642, 360, 384, 768);
    QC2ImageConverter converter;
    for (size_t i = 0; i < sizeof(src); i++)
        src[i] = 1 + i % 251;
    assert(!converter.process(&input, &output));
    assert(syncs == 4 && !delegated);
    for (size_t i = 0; i < sizeof(src); i++) {
        bool active = i < 1920 * 1080 || (i >= 1920 * 1088 && i < 1920 * (1088 + 540));
        assert(dst[i] == (active ? src[i] : 0));
    }
    same_inode = true;
    assert(!converter.process(&input, &output) && maps == 2 && syncs == 4);
    other_device = true;
    assert(!converter.process(&input, &output) && maps == 4 && syncs == 8);
    other_device = false;
    stat_error = true;
    assert(!converter.process(&input, &output) && maps == 6 && syncs == 12);
    stat_error = false;
    size = 1920 * (1088 + 540) - 1;
    assert(converter.process(&input, &output) == -1 && syncs == 12);
    size = sizeof(src);
    pitch = 2048;
    assert(converter.process(&input, &output) == -1 && delegated == 1);
    pitch = 1920;
    format = 0x7fa30c09;
    assert(converter.process(&input, &output) == -1 && delegated == 2);

    format = 0x36;
    pitch = 3840;
    for (size_t i = 0; i < sizeof(dst); ++i) {
        p010[2 * i] = 0;
        p010[2 * i + 1] = i < 1920 * 1088 ? 64 : (i & 1 ? 192 : 96);
        dst[i] = 0;
    }
    same_inode = false;
    assert(!converter.process(&input, &output) && syncs == 16);
    for (size_t i = 0; i < sizeof(dst); ++i) {
        bool active = i < 1920 * 1080 || (i >= 1920 * 1088 && i < 1920 * (1088 + 540));
        assert(dst[i] == (active ? p010[2 * i + 1] : 0));
    }
    same_inode = true;
    assert(converter.process(&input, &output) == -1 && syncs == 16);
    pitch = 1920;
    assert(converter.process(&input, &output) == -1 && delegated == 3);

    // Xiaomi live wallpaper uses a portrait surface with padded scanlines.
    wallpaper = true;
    same_inode = false;
    pitch = 2560;
    for (size_t i = 0; i < sizeof(wallSrc) / 2; ++i)
        wallSrc[i] = (i < 1280 * 2656 ? 940 : 512) << 6;
    assert(!converter.process(&input, &output) && syncs == 20 && delegated == 3);
    for (size_t i = 0; i < 1280 * 2656; ++i)
        assert(wallDst[i] == (i % 1280 < 1224 ? 0xffffffffu : 0));
    --wallSize;
    assert(converter.process(&input, &output) == -1 && syncs == 20);
}
