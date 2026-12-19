// SPDX-License-Identifier: GPL-2.0-only
// Exercise the same QC2 accessors and DMA-BUF boundaries as the device filter.
#define mmap test_map
#define munmap test_unmap
#define ioctl test_ioctl
#define dlopen test_open
#include "../hal/video/qc2.cpp"
#include <assert.h>

using namespace qc2;
static Graphic input, output;
static unsigned char src[1920 * 1088 * 3 / 2], dst[sizeof(src)];
static unsigned size = sizeof(src), pitch = 1920, format = 0x23;
static int syncs, delegated;

unsigned Graphic::format() const { return this == &input ? ::format : 0x7fa30c04; }
unsigned Graphic::width() const { return 1920; }
unsigned Graphic::height() const { return 1080; }
unsigned Graphic::stride() const { return this == &input ? pitch : 1920; }
unsigned Graphic::sliceHeight() const { return 1088; }
unsigned Graphic::allocSize() const { return size; }
unsigned Graphic::offset() const { return 0; }
int Graphic::fd() const { return this == &input ? 10 : 11; }

extern "C" void *test_map(void *, size_t n, int, int, int fd, long)
{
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

int main()
{
    QC2ImageConverter converter;
    for (size_t i = 0; i < sizeof(src); i++)
        src[i] = 1 + i % 251;
    assert(!converter.process(&input, &output));
    assert(syncs == 4 && !delegated);
    for (size_t i = 0; i < sizeof(src); i++) {
        bool active = i < 1920 * 1080 || (i >= 1920 * 1088 && i < 1920 * (1088 + 540));
        assert(dst[i] == (active ? src[i] : 0));
    }
    size = 1920 * (1088 + 540) - 1;
    assert(converter.process(&input, &output) == -1 && syncs == 4);
    size = sizeof(src);
    pitch = 2048;
    assert(converter.process(&input, &output) == -1 && delegated == 1);
    pitch = 1920;
    format = 0x7fa30c09;
    assert(converter.process(&input, &output) == -1 && delegated == 2);
}
