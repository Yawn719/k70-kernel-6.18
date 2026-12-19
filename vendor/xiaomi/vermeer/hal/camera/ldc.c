// SPDX-License-Identifier: GPL-2.0-only
/* Buffer ABI used by the OS4.0.2.0 Vermeer preview node and capture plugin. */
#include <stdint.h>
#include <stddef.h>

extern void *malloc(size_t size);
extern void free(void *ptr);
extern void *memcpy(void *dst, const void *src, size_t size);
extern int pthread_mutex_lock(void *mutex);
extern int pthread_mutex_unlock(void *mutex);

/* Bionic LP64 PTHREAD_MUTEX_INITIALIZER. Each DSO owns a separate session. */
static long mutex[5];
static struct {
    int width, height, stride, output_stride;
    uint8_t *scratch;
} frame;

struct crop {
    uint16_t left, top, width, height;
};

struct projection {
    float cx, cy, unit_x, unit_y;
};

/* Fit to straight edges on the 3280 x 2464 sensor. The crop is in active
 * array coordinates, including when switching from 0.6x to the main lens. */
static struct projection projection(const struct crop *rect, int width, int height)
{
    struct crop full = {0, 0, 3280, 2464};
    if (!rect || !rect->width || !rect->height || rect->left + rect->width > 3280 ||
        rect->top + rect->height > 2464)
        rect = &full;
    float sx = (float)rect->width / width;
    float sy = (float)rect->height / height;
    return (struct projection){
        (1648.2f - rect->left) / sx - 0.5f, (1210.5f - rect->top) / sy - 0.5f,
        sx / 2051.2f, sy / 2051.2f,
    };
}

struct point { int x, y; };

/* Inverse radial map. Keep four extra fractional bits for interpolation
 * between knots spaced 16 samples apart. */
static inline struct point source(struct projection p, int x, int y)
{
    float dx = x - p.cx, dy = y - p.cy;
    float u = dx * p.unit_x, v = dy * p.unit_y;
    float r2 = u * u + v * v;
    float shift = r2 * (0.10676792f + r2 * (-0.22888108f + r2 * (-0.50848847f +
                  r2 * (2.15990202f + r2 * (-2.0739633f + r2 * 0.63540795f)))));
    return (struct point){(int)((x - dx * shift) * 4096), (int)((y - dy * shift) * 4096)};
}

static inline int blend(int a, int b, int fraction)
{
    return a * 256 + (b - a) * fraction;
}

static inline int coordinate(int value, int length)
{
    int fixed = (value + 8) >> 4;
    int limit = (length - 1) * 256 - 1;
    return fixed < 0 ? 0 : fixed > limit ? limit : fixed;
}

static inline void warp(uint8_t *dst, const uint8_t *src, int channels, struct projection p)
{
    int width = frame.width / channels, height = frame.height / channels;
    int stride = frame.stride;
    /* Camera buffers can be uncached. Copy once before random sampling.
     * Both components of each interleaved chroma pair share the same map. */
    memcpy(frame.scratch, src, (size_t)stride * (height - 1) + frame.width);
    for (int row = 0; row < height; ++row) {
        struct point end = source(p, 0, row);
        for (int col = 0; col < width; col += 16) {
            struct point pos = end;
            end = source(p, col + 16, row);
            int step_x = (end.x - pos.x + 8) >> 4;
            int step_y = (end.y - pos.y + 8) >> 4;
            for (int i = col; i < col + 16 && i < width; ++i) {
                int x = coordinate(pos.x, width), y = coordinate(pos.y, height);
                const uint8_t *pixel = frame.scratch + (y >> 8) * stride + (x >> 8) * channels;
                for (int c = 0; c < channels; ++c) {
                    int a = blend(pixel[c], pixel[c + channels], x & 255);
                    int b = blend(pixel[c + stride], pixel[c + stride + channels], x & 255);
                    dst[i * channels + c] = (blend(a, b, y & 255) + 32768) >> 16;
                }
                pos.x += step_x;
                pos.y += step_y;
            }
        }
        dst += frame.output_stride;
    }
}

#ifdef CAPTURE
#define INIT alAILDC_Buffer_Init_v2
#define RUN alAILDC_Buffer_Run
#define DEINIT alAILDC_Buffer_Deinit
#define VERSION alAILDC_VersionInfo_Get
/* Radial correction is sensor-relative and needs no AI model cache. */
int alAILDC_Set_ScreenOrientation(int id, int angle) { return 0; }
int alAILDC_Set_Working_Path(const char *path, int length) { return 0; }
#else
#define INIT alLDC_Buffer_Init
#define RUN alLDC_Buffer_Run
#define DEINIT alLDC_Buffer_Deinit
#define VERSION alLDC_VersionInfo_Get
int alLDC_Set_Parameters(const void *parameters) { return 0; }
#endif

int VERSION(char *text, int size)
{
    static const char version[] = "Vermeer LDC 1";
    if (!text || size < (int)sizeof(version))
        return 1;
    memcpy(text, version, sizeof(version));
    return 0;
}

int INIT(int id, int width, int height, int out_width, int out_height, int stride,
         int rows, int out_stride, int out_rows, int format, ...)
{
    if (id != 1 || (unsigned)format > 1 || width != out_width || height != out_height ||
        width < 32 || height < 32 || ((width | height) & 1) || height > 3280 ||
        stride < width || stride > 4096 || out_stride < width || out_stride > 4096 ||
        rows < height || out_rows < height)
        return 1;
    uint8_t *scratch = malloc((size_t)stride * height);
    if (!scratch)
        return 1;
    pthread_mutex_lock(mutex);
    free(frame.scratch);
    frame.scratch = scratch;
    frame.width = width;
    frame.height = height;
    frame.stride = stride;
    frame.output_stride = out_stride;
    pthread_mutex_unlock(mutex);
    return 0;
}

int RUN(int id, const uint8_t *y, const uint8_t *uv, uint8_t *out_y, uint8_t *out_uv,
        int rotation, const float *matrix, const struct crop *rect, ...)
{
    if (id != 1 || !y || !uv || !out_y || !out_uv || rotation || matrix)
        return 1;
    pthread_mutex_lock(mutex);
    if (!frame.scratch) {
        pthread_mutex_unlock(mutex);
        return 1;
    }
    warp(out_y, y, 1, projection(rect, frame.width, frame.height));
    warp(out_uv, uv, 2, projection(rect, frame.width / 2, frame.height / 2));
    pthread_mutex_unlock(mutex);
    return 0;
}

int DEINIT(int id)
{
    if (id != 1)
        return 1;
    pthread_mutex_lock(mutex);
    free(frame.scratch);
    frame.scratch = NULL;
    pthread_mutex_unlock(mutex);
    return 0;
}
