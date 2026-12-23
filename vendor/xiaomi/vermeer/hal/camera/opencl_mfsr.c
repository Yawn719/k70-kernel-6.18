// SPDX-License-Identifier: GPL-2.0-only
/*
 * Vermeer OS4.0.2.0.XNKCNXM OpenCL adapter for ArcSoft MFSR on Route-B.
 *
 * On mainline DRM/Freedreno without /dev/kgsl-3d0, stock libOpenCL.so loads
 * libCB.so/libgsl.so in stub-GPU mode where OpenCL kernels silently become
 * no-ops and return zeroed buffers. ArcSoft multi-frame super-resolution
 * (libarcsoft_mf_superresolution.so) computes frame alignment, warping,
 * multi-frame fusion and UV upscaling on CPU, then dispatches two precompiled
 * Adreno OpenCL programs for the final Y-plane pyramid denoise and upscale.
 *
 * This library forwards all OpenCL entry points to libCB.so identically to
 * stock libOpenCL.so, while recognizing the two exact OS4.0.2.0 ArcSoft MFSR
 * program binaries by size and SHA-256 and executing their Y-plane pipeline on
 * CPU so 1.4x+ super-resolution photos retain full luma, color and detail.
 */
#include <stddef.h>
#include <stdint.h>

typedef int32_t cl_int;
typedef uint32_t cl_uint;
typedef uint64_t cl_ulong;
typedef cl_ulong cl_bitfield;
typedef cl_bitfield cl_mem_flags;
typedef cl_bitfield cl_map_flags;
typedef cl_bitfield cl_device_type;
typedef cl_bitfield cl_command_queue_properties;
typedef cl_uint cl_bool;

#define CL_SUCCESS 0
#define CL_DEVICE_NOT_FOUND -1
#define CL_INVALID_VALUE -30
#define CL_INVALID_MEM_OBJECT -38
#define CL_INVALID_EVENT_WAIT_LIST -57
#define CL_INVALID_OPERATION -59
#define F_OK 0
#define CL_MEM_COPY_HOST_PTR (1ULL << 5)
#define CL_MEM_USE_HOST_PTR (1ULL << 3)
#define CL_CONTEXT_REFERENCE_COUNT 0x1080
#define CL_PROGRAM_REFERENCE_COUNT 0x1160
#define CL_KERNEL_REFERENCE_COUNT 0x1192
#define CL_MEM_SIZE 0x1102
#define CL_MEM_HOST_PTR 0x1103
#define CL_MEM_FLAGS 0x1101
#define CL_MEM_REFERENCE_COUNT 0x1105

#define RTLD_NOW 2
#define RTLD_DEFAULT ((void *)0)

typedef struct {
	long opaque[8];
} pthread_mutex_t;

typedef unsigned long pthread_t;

extern void *malloc(size_t size);
extern void *calloc(size_t nmemb, size_t size);
extern void free(void *ptr);
extern int posix_memalign(void **memptr, size_t alignment, size_t size);
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memmove(void *dst, const void *src, size_t n);
extern void *memset(void *s, int c, size_t n);
extern int memcmp(const void *a, const void *b, size_t n);
extern int strcmp(const char *a, const char *b);
extern int strncmp(const char *a, const char *b, size_t n);
extern int pthread_mutex_lock(pthread_mutex_t *m);
extern int pthread_mutex_unlock(pthread_mutex_t *m);
extern int pthread_create(pthread_t *t, const void *attr,
			  void *(*fn)(void *), void *arg);
extern int pthread_join(pthread_t t, void **ret);
struct dl_info {
	const char *dli_fname;
	void *dli_fbase;
	const char *dli_sname;
	void *dli_saddr;
};

extern int access(const char *path, int mode);
extern void *dlopen(const char *filename, int flags);
extern void *dlsym(void *handle, const char *symbol);
extern int dladdr(const void *addr, struct dl_info *info);

/*
 * On Route-B without /dev/kgsl-3d0, libgsl.so falls back to stub-GPU mode
 * and still reports a fake GPU device whose OpenCL kernels silently succeed
 * as no-ops. Refuse to expose that stub GPU to OS4 camera libraries verified
 * to fail OpenCL initialization cleanly on CL_DEVICE_NOT_FOUND rather than
 * executing no-op denoise, tone-mapping, overexposure-mask or segmentation
 * kernels. Leave MFSR (handled on CPU below), AWB, deblur and callers that
 * ignore clGetDeviceIDs errors untouched.
 */
static int hide_stub_gpu_for_caller(const void *caller)
{
	static const char *const libs[] = {
		"libmi_supernight_raw.so",
		"libmialgo_ellc.so",
		"libmialgo_aisn.so",
		"libmialgo_ie_capture.so",
		"libalAI_Seg_CFR.so",
	};
	if (!caller || access("/dev/kgsl-3d0", F_OK) == 0)
		return 0;
	struct dl_info info;
	memset(&info, 0, sizeof(info));
	if (!dladdr(caller, &info) || !info.dli_fname)
		return 0;
	const char *base = info.dli_fname;
	for (const char *p = info.dli_fname; *p; p++)
		if (*p == '/')
			base = p + 1;
	for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]); i++)
		if (strcmp(base, libs[i]) == 0)
			return 1;
	return 0;
}

/* Minimal SHA-256 for verifying exact ArcSoft MFSR binary blobs. */
static const uint32_t sha256_k[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
	0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
	0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
	0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
	0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
	0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
	0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
	0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
	0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
	0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
	0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
	0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
	0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static inline uint32_t rotr32(uint32_t x, uint32_t n)
{
	return (x >> n) | (x << (32u - n));
}

static void sha256_block(uint32_t st[8], const uint8_t blk[64])
{
	uint32_t w[64];
	for (int i = 0; i < 16; i++) {
		w[i] = ((uint32_t)blk[i * 4] << 24) |
		       ((uint32_t)blk[i * 4 + 1] << 16) |
		       ((uint32_t)blk[i * 4 + 2] << 8) |
		       ((uint32_t)blk[i * 4 + 3]);
	}
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
	uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
	for (int i = 0; i < 64; i++) {
		uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t t1 = h + s1 + ch + sha256_k[i] + w[i];
		uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = s0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	st[0] += a; st[1] += b; st[2] += c; st[3] += d;
	st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

static void sha256_compute(const uint8_t *data, size_t len, uint8_t out[32])
{
	uint32_t st[8] = {
		0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
		0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
	};
	size_t off = 0;
	while (len - off >= 64) {
		sha256_block(st, data + off);
		off += 64;
	}
	uint8_t tail[128];
	memset(tail, 0, sizeof(tail));
	size_t rem = len - off;
	if (rem)
		memcpy(tail, data + off, rem);
	tail[rem] = 0x80;
	size_t total = (rem < 56) ? 64 : 128;
	uint64_t bits = (uint64_t)len * 8ULL;
	for (int i = 0; i < 8; i++)
		tail[total - 1 - i] = (uint8_t)(bits >> (i * 8));
	sha256_block(st, tail);
	if (total == 128)
		sha256_block(st, tail + 64);
	for (int i = 0; i < 8; i++) {
		out[i * 4] = (uint8_t)(st[i] >> 24);
		out[i * 4 + 1] = (uint8_t)(st[i] >> 16);
		out[i * 4 + 2] = (uint8_t)(st[i] >> 8);
		out[i * 4 + 3] = (uint8_t)(st[i]);
	}
}

#define MFSR_BIN0_SIZE 99120u
#define MFSR_BIN1_SIZE 69652u
#define MFSR_KEY0 0x6237f0b3u
#define MFSR_KEY1 0x4fdec3c9u

static const uint8_t mfsr_bin0_sha256[32] = {
	0xbb, 0xdd, 0xeb, 0x6c, 0x02, 0xe7, 0xba, 0x5e,
	0xef, 0xe4, 0xda, 0x94, 0xd9, 0x7d, 0x2d, 0xe7,
	0x06, 0xe8, 0x43, 0x82, 0x48, 0xae, 0xbc, 0x7d,
	0x9a, 0x4d, 0x95, 0x5b, 0xb1, 0x89, 0xf5, 0x60,
};

static const uint8_t mfsr_bin1_sha256[32] = {
	0x61, 0xcd, 0xe3, 0x38, 0x2b, 0xc4, 0x3b, 0x50,
	0xfa, 0x23, 0x65, 0x2d, 0xaa, 0x70, 0x82, 0x63,
	0xe9, 0x41, 0xae, 0x42, 0xc8, 0xd9, 0x67, 0xf3,
	0xd4, 0x46, 0x8c, 0x0b, 0x7f, 0x96, 0x76, 0x1f,
};

/* Lazy libCB.so loader matching stock libOpenCL.so sphal path. */
static pthread_mutex_t g_lock;
static pthread_mutex_t g_loader_lock;
static _Atomic(void *) g_cb_handle;

typedef void (*cb_lock_t)(const char *, const char *, int);
typedef void (*cb_unlock_t)(void);
static cb_lock_t cb_lock;
static cb_unlock_t cb_unlock;

static void *load_cb_locked(void)
{
	void *handle = g_cb_handle;
	if (handle)
		return handle;
	void *vndk = dlopen("libvndksupport.so", RTLD_NOW);
	if (vndk) {
		void *(*sphal)(const char *, int) =
			(void *(*)(const char *, int))dlsym(vndk, "android_load_sphal_library");
		if (sphal)
			handle = sphal("libCB.so", RTLD_NOW);
	}
	if (!handle)
		handle = dlopen("/vendor/lib64/libCB.so", RTLD_NOW);
	if (!handle)
		handle = dlopen("libCB.so", RTLD_NOW);
	if (!handle)
		return NULL;

	/* Publish the handle only after both OS4 dispatch hooks are ready. */
	cb_lock = (cb_lock_t)dlsym(handle, "cb_common_lock_global_mutex");
	cb_unlock = (cb_unlock_t)dlsym(handle, "cb_common_unlock_global_mutex");
	if (!cb_lock || !cb_unlock)
		return NULL;
	g_cb_handle = handle;
	return handle;
}

/*
 * OS4 qCLDrvAPI holds libCB's recursive mutex around each driver call.
 * libCB drops and reacquires it internally, including during context
 * creation and buffer destruction. A private shim mutex cannot replace it.
 * Resolve symbols first, and keep our tracking and CPU work outside it.
 */
#define CB_CALL(fn, ...) ({                                      \
	cb_lock(__FILE__, __func__, __LINE__);                   \
	__auto_type cb_result = (fn)(__VA_ARGS__);               \
	cb_unlock();                                             \
	cb_result;                                               \
})

static void *cb_sym(const char *name)
{
	void *h = g_cb_handle;
	if (!h) {
		pthread_mutex_lock(&g_loader_lock);
		h = load_cb_locked();
		pthread_mutex_unlock(&g_loader_lock);
	}
	return h ? dlsym(h, name) : NULL;
}

/* MFSR runtime tracking structures. */
#define MFSR_MEM_MAGIC 0x564d4653524d454dULL /* "VMFSRMEM" */
#define MAX_CTXS 16
#define MAX_PROGS 32
#define MAX_KERNELS 128
#define MAX_ARGS 24
#define MAX_SVMS 128
#define MAX_MEMS 256

struct mfsr_mem {
	uint64_t magic;
	uint8_t *data;
	size_t size;
	cl_mem_flags flags;
	void *host_ptr;
	int refcount;
};

struct mfsr_arg {
	int kind; /* 0=none, 1=scalar4, 2=mem, 3=svm */
	uint32_t u32;
	void *ptr;
	size_t buf_size;
};

struct mfsr_kernel {
	void *handle;
	int prog_id; /* 0 or 1 */
	int kidx;    /* 0..14 */
	struct mfsr_arg args[MAX_ARGS];
};

struct mfsr_prog {
	void *handle;
	void *ctx;
	int prog_id; /* 0 or 1 */
};

struct mfsr_svm {
	void *ptr;
	size_t size;
};

static void *g_mfsr_ctxs[MAX_CTXS];
static struct mfsr_prog g_progs[MAX_PROGS];
static struct mfsr_kernel g_kernels[MAX_KERNELS];
static struct mfsr_svm g_svms[MAX_SVMS];
static struct mfsr_mem *g_mems[MAX_MEMS];

static int is_mfsr_ctx_locked(void *ctx)
{
	if (!ctx)
		return 0;
	for (int i = 0; i < MAX_CTXS; i++)
		if (g_mfsr_ctxs[i] == ctx)
			return 1;
	return 0;
}

static void mark_mfsr_ctx_locked(void *ctx)
{
	if (!ctx || is_mfsr_ctx_locked(ctx))
		return;
	for (int i = 0; i < MAX_CTXS; i++) {
		if (!g_mfsr_ctxs[i]) {
			g_mfsr_ctxs[i] = ctx;
			return;
		}
	}
}

static void unmark_mfsr_ctx_locked(void *ctx)
{
	for (int i = 0; i < MAX_CTXS; i++)
		if (g_mfsr_ctxs[i] == ctx)
			g_mfsr_ctxs[i] = NULL;
}

static struct mfsr_mem *find_mem_locked(void *h)
{
	if (!h)
		return NULL;
	for (int i = 0; i < MAX_MEMS; i++) {
		if (g_mems[i] == (struct mfsr_mem *)h &&
		    g_mems[i]->magic == MFSR_MEM_MAGIC)
			return g_mems[i];
	}
	return NULL;
}

static int add_mem_locked(struct mfsr_mem *m)
{
	for (int i = 0; i < MAX_MEMS; i++) {
		if (!g_mems[i]) {
			g_mems[i] = m;
			return 1;
		}
	}
	return 0;
}

static void remove_mem_locked(struct mfsr_mem *m)
{
	for (int i = 0; i < MAX_MEMS; i++)
		if (g_mems[i] == m)
			g_mems[i] = NULL;
}

static size_t find_svm_size_locked(const void *ptr)
{
	if (!ptr)
		return 0;
	const uint8_t *p = (const uint8_t *)ptr;
	for (int i = 0; i < MAX_SVMS; i++) {
		if (!g_svms[i].ptr)
			continue;
		const uint8_t *base = (const uint8_t *)g_svms[i].ptr;
		if (p >= base && p < base + g_svms[i].size)
			return g_svms[i].size - (size_t)(p - base);
	}
	return 0;
}

static int find_prog_id_locked(void *prog)
{
	for (int i = 0; i < MAX_PROGS; i++)
		if (g_progs[i].handle == prog)
			return g_progs[i].prog_id;
	return -1;
}

static struct mfsr_kernel *find_kernel_locked(void *k)
{
	for (int i = 0; i < MAX_KERNELS; i++)
		if (g_kernels[i].handle == k)
			return &g_kernels[i];
	return NULL;
}

static int parse_auto_name(const char *name)
{
	static const char prefix[] = "__AUTO_NAME_";
	if (!name || strncmp(name, prefix, sizeof(prefix) - 1) != 0)
		return -1;
	const char *p = name + sizeof(prefix) - 1;
	int val = 0;
	int digits = 0;
	while (*p >= '0' && *p <= '9') {
		val = val * 10 + (*p - '0');
		p++;
		digits++;
	}
	if (!digits || strcmp(p, "__") != 0)
		return -1;
	return val;
}

/* Parallel row-strip executor (4 worker slices). */
#define MFSR_THREADS 4

struct strip_task {
	void (*fn)(int y0, int y1, void *ctx);
	void *ctx;
	int y0;
	int y1;
};

static void *strip_worker(void *arg)
{
	struct strip_task *t = (struct strip_task *)arg;
	t->fn(t->y0, t->y1, t->ctx);
	return NULL;
}

static void run_parallel_rows(int h, void (*fn)(int y0, int y1, void *ctx), void *ctx)
{
	if (h <= 0)
		return;
	if (h < 128) {
		fn(0, h, ctx);
		return;
	}
	struct strip_task tasks[MFSR_THREADS];
	pthread_t threads[MFSR_THREADS - 1];
	int launched[MFSR_THREADS - 1];
	int step = (h + MFSR_THREADS - 1) / MFSR_THREADS;
	for (int i = 0; i < MFSR_THREADS; i++) {
		tasks[i].fn = fn;
		tasks[i].ctx = ctx;
		tasks[i].y0 = i * step;
		tasks[i].y1 = (i + 1) * step;
		if (tasks[i].y0 > h)
			tasks[i].y0 = h;
		if (tasks[i].y1 > h)
			tasks[i].y1 = h;
	}
	for (int i = 0; i < MFSR_THREADS - 1; i++) {
		launched[i] = 0;
		if (tasks[i + 1].y0 < tasks[i + 1].y1 &&
		    pthread_create(&threads[i], NULL, strip_worker, &tasks[i + 1]) == 0)
			launched[i] = 1;
	}
	if (tasks[0].y0 < tasks[0].y1)
		fn(tasks[0].y0, tasks[0].y1, ctx);
	for (int i = 0; i < MFSR_THREADS - 1; i++) {
		if (launched[i])
			pthread_join(threads[i], NULL);
		else if (tasks[i + 1].y0 < tasks[i + 1].y1)
			fn(tasks[i + 1].y0, tasks[i + 1].y1, ctx);
	}
}

static inline int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static inline uint32_t dec_u32(const struct mfsr_kernel *k, int idx)
{
	uint32_t key = (k->prog_id == 0) ? MFSR_KEY0 : MFSR_KEY1;
	return (k->args[idx].u32 ^ key) - (key & 0xffu);
}

static inline int dec_i32(const struct mfsr_kernel *k, int idx)
{
	return (int)dec_u32(k, idx);
}

static inline float arg_f32(const struct mfsr_kernel *k, int idx)
{
	union { uint32_t u; float f; } uf;
	uf.u = k->args[idx].u32;
	return uf.f;
}

static inline int check_u16_buf(const struct mfsr_arg *a, int off, int pitch, int h)
{
	if (!a->ptr || off < 0 || pitch <= 0 || h <= 0)
		return 0;
	size_t need = ((size_t)off + (size_t)pitch * (size_t)h) * sizeof(uint16_t);
	return a->buf_size == 0 || need <= a->buf_size;
}

static inline int check_u8_buf(const struct mfsr_arg *a, int off, int pitch, int h)
{
	if (!a->ptr || off < 0 || pitch <= 0 || h <= 0)
		return 0;
	size_t need = (size_t)off + (size_t)pitch * (size_t)h;
	return a->buf_size == 0 || need <= a->buf_size;
}

/* Kernel P0[5]: pad/border-replicate copy src (src_w x src_h) -> dst (dst_w x dst_h). */
static void exec_p0_pad_copy(const struct mfsr_kernel *k)
{
	int sw = dec_i32(k, 1);
	int dw = dec_i32(k, 3);
	int dp = dec_i32(k, 4);
	int dh = dec_i32(k, 5);
	if (sw <= 0 || dw < sw || dp < dw || dh <= 0)
		return;
	int pad = (dw - sw) / 2;
	int sh = dh - 2 * pad;
	if (sh <= 0)
		return;
	if (!check_u16_buf(&k->args[0], 0, sw, sh) ||
	    !check_u16_buf(&k->args[2], 0, dp, dh))
		return;
	const uint16_t *src = (const uint16_t *)k->args[0].ptr;
	uint16_t *dst = (uint16_t *)k->args[2].ptr;

	for (int y = 0; y < dh; y++) {
		int sy = clampi(y - pad, 0, sh - 1);
		const uint16_t *srow = src + (size_t)sy * (size_t)sw;
		uint16_t *drow = dst + (size_t)y * (size_t)dp;
		uint16_t left = srow[0];
		uint16_t right = srow[sw - 1];
		for (int x = 0; x < pad; x++)
			drow[x] = left;
		memcpy(drow + pad, srow, (size_t)sw * sizeof(uint16_t));
		for (int x = pad + sw; x < dw; x++)
			drow[x] = right;
	}
}

/* Kernel P1[5]: circular bilateral pre-filter (high ISO / high zoom). */
struct bilat29_ctx {
	const uint16_t *src;
	uint16_t *dst;
	const float *weights;
	const int32_t *offsets;
	int w, sp, h, dp, rad, count;
	int sigma2;
};

static void bilat29_rows(int y0, int y1, void *arg)
{
	const struct bilat29_ctx *c = (const struct bilat29_ctx *)arg;
	int w = c->w, h = c->h, sp = c->sp, dp = c->dp;
	int rad = c->rad, count = c->count, s2 = c->sigma2;
	for (int y = y0; y < y1; y++) {
		const uint16_t *srow = c->src + (size_t)y * (size_t)sp;
		uint16_t *drow = c->dst + (size_t)y * (size_t)dp;
		if (y < rad || y >= h - rad) {
			memcpy(drow, srow, (size_t)w * sizeof(uint16_t));
			continue;
		}
		for (int x = 0; x < rad && x < w; x++)
			drow[x] = srow[x];
		for (int x = rad; x < w - rad; x++) {
			const uint16_t *p = srow + x;
			int center = (int)p[0];
			float acc = 0.0f;
			float wsum = 0.0f;
			for (int i = 0; i < count; i++) {
				int v = (int)p[c->offsets[i]];
				int d = v - center;
				float rw = 1.0f / (1.0f + (float)(d * d) / (float)s2);
				float wt = c->weights[i] * rw;
				acc += wt * (float)v;
				wsum += wt;
			}
			int out = (wsum > 0.0f) ? (int)(acc / wsum + 0.5f) : center;
			drow[x] = (uint16_t)clampi(out, 0, 1023);
		}
		for (int x = w - rad; x < w; x++)
			if (x >= 0)
				drow[x] = srow[x];
	}
}

static void exec_p1_bilat29(const struct mfsr_kernel *k)
{
	int w = dec_i32(k, 1);
	int sp = dec_i32(k, 2);
	int h = dec_i32(k, 3);
	int rad = dec_i32(k, 7);
	int count = dec_i32(k, 8);
	int dp = dec_i32(k, 12);
	if (!check_u16_buf(&k->args[0], 0, sp, h) ||
	    !check_u16_buf(&k->args[10], 0, dp, h))
		return;
	if (!k->args[5].ptr || !k->args[6].ptr || count <= 0 || count > 49 || rad < 0 || rad > 8) {
		for (int y = 0; y < h; y++)
			memcpy((uint16_t *)k->args[10].ptr + (size_t)y * (size_t)dp,
			       (const uint16_t *)k->args[0].ptr + (size_t)y * (size_t)sp,
			       (size_t)w * sizeof(uint16_t));
		return;
	}
	struct bilat29_ctx ctx = {
		.src = (const uint16_t *)k->args[0].ptr,
		.dst = (uint16_t *)k->args[10].ptr,
		.weights = (const float *)k->args[5].ptr,
		.offsets = (const int32_t *)k->args[6].ptr,
		.w = w, .sp = sp, .h = h, .dp = dp,
		.rad = rad, .count = count, .sigma2 = 576,
	};
	run_parallel_rows(h, bilat29_rows, &ctx);
}

/* Kernel P1[0]: gentle edge-preserving detail sharpening into dst. */
struct sharpen_ctx {
	const uint16_t *src;
	uint16_t *dst;
	int w, sp, h, dp;
};

static void sharpen_rows(int y0, int y1, void *arg)
{
	const struct sharpen_ctx *c = (const struct sharpen_ctx *)arg;
	int w = c->w, h = c->h, sp = c->sp, dp = c->dp;
	for (int y = y0; y < y1; y++) {
		int ym = (y > 0) ? y - 1 : 0;
		int yp = (y + 1 < h) ? y + 1 : h - 1;
		const uint16_t *rm = c->src + (size_t)ym * (size_t)sp;
		const uint16_t *r0 = c->src + (size_t)y * (size_t)sp;
		const uint16_t *rp = c->src + (size_t)yp * (size_t)sp;
		uint16_t *d = c->dst + (size_t)y * (size_t)dp;
		for (int x = 0; x < w; x++) {
			int xm = (x > 0) ? x - 1 : 0;
			int xp = (x + 1 < w) ? x + 1 : w - 1;
			int center = (int)r0[x];
			int blur = (rm[x] + rp[x] + r0[xm] + r0[xp] + 2) >> 2;
			int diff = center - blur;
			/* Softly clamp high-frequency boost to avoid haloing/noise amplification. */
			int boost = clampi(diff / 2, -24, 24);
			if (diff > -4 && diff < 4)
				boost = 0;
			d[x] = (uint16_t)clampi(center + boost, 0, 1023);
		}
	}
}

static void exec_p1_sharpen(const struct mfsr_kernel *k)
{
	int w = dec_i32(k, 1);
	int sp = dec_i32(k, 2);
	int h = dec_i32(k, 3);
	int dp = dec_i32(k, 7);
	if (!check_u16_buf(&k->args[0], 0, sp, h) ||
	    !check_u16_buf(&k->args[5], 0, dp, h))
		return;
	struct sharpen_ctx ctx = {
		.src = (const uint16_t *)k->args[0].ptr,
		.dst = (uint16_t *)k->args[5].ptr,
		.w = w, .sp = sp, .h = h, .dp = dp,
	};
	run_parallel_rows(h, sharpen_rows, &ctx);
}

/* Kernel P1[2]: map-guided blend between imgA (arg0) and imgB (arg8, in/out). */
struct blend_ctx {
	const uint16_t *a;
	uint16_t *b;
	const uint8_t *map;
	int w, ap, bp, h, mw, mp, mh, max_w;
};

static void blend_rows(int y0, int y1, void *arg)
{
	const struct blend_ctx *c = (const struct blend_ctx *)arg;
	int w = c->w, h = c->h, mw = c->mw, mh = c->mh, max_w = c->max_w;
	for (int y = y0; y < y1; y++) {
		int my = (int)(((int64_t)y * mh) / h);
		if (my >= mh)
			my = mh - 1;
		const uint8_t *mrow = c->map + (size_t)my * (size_t)c->mp;
		const uint16_t *arow = c->a + (size_t)y * (size_t)c->ap;
		uint16_t *brow = c->b + (size_t)y * (size_t)c->bp;
		for (int x = 0; x < w; x++) {
			int mx = (int)(((int64_t)x * mw) / w);
			if (mx >= mw)
				mx = mw - 1;
			int alpha = clampi((int)mrow[mx], 0, max_w);
			int va = (int)arow[x];
			int vb = (int)brow[x];
			int out = ((max_w - alpha) * va + alpha * vb + (max_w >> 1)) / max_w;
			brow[x] = (uint16_t)clampi(out, 0, 1023);
		}
	}
}

static void exec_p1_blend(const struct mfsr_kernel *k)
{
	int w = dec_i32(k, 1);
	int ap = dec_i32(k, 2);
	int h = dec_i32(k, 3);
	int mw = dec_i32(k, 5);
	int mp = dec_i32(k, 6);
	int mh = dec_i32(k, 7);
	int bp = dec_i32(k, 10);
	int max_w = dec_i32(k, 13);
	if (max_w <= 0)
		max_w = 32;
	if (!check_u16_buf(&k->args[0], 0, ap, h) ||
	    !check_u16_buf(&k->args[8], 0, bp, h) ||
	    !check_u8_buf(&k->args[4], 0, mp, mh))
		return;
	struct blend_ctx ctx = {
		.a = (const uint16_t *)k->args[0].ptr,
		.b = (uint16_t *)k->args[8].ptr,
		.map = (const uint8_t *)k->args[4].ptr,
		.w = w, .ap = ap, .bp = bp, .h = h,
		.mw = mw, .mp = mp, .mh = mh, .max_w = max_w,
	};
	run_parallel_rows(h, blend_rows, &ctx);
}

/* Kernel P0[0]: noise-map-guided 3x3 edge-preserving bilateral denoise. */
struct denoise_ctx {
	const uint16_t *src;
	uint16_t *dst;
	const uint8_t *map;
	int w, h, sp, dp, mw, mh, mp, strength;
};

static void denoise_rows(int y0, int y1, void *arg)
{
	const struct denoise_ctx *c = (const struct denoise_ctx *)arg;
	int w = c->w, h = c->h, sp = c->sp, dp = c->dp;
	int mw = c->mw, mh = c->mh, mp = c->mp;
	int base_thr = clampi(c->strength / 3, 4, 48);

	for (int y = y0; y < y1; y++) {
		int ym = (y > 0) ? y - 1 : 0;
		int yp = (y + 1 < h) ? y + 1 : h - 1;
		const uint16_t *rm = c->src + (size_t)ym * (size_t)sp;
		const uint16_t *r0 = c->src + (size_t)y * (size_t)sp;
		const uint16_t *rp = c->src + (size_t)yp * (size_t)sp;
		uint16_t *d = c->dst + (size_t)y * (size_t)dp;
		const uint8_t *mrow = NULL;
		if (c->map && mw > 0 && mh > 0) {
			int my = (int)(((int64_t)y * mh) / h);
			if (my >= mh)
				my = mh - 1;
			mrow = c->map + (size_t)my * (size_t)mp;
		}
		for (int x = 0; x < w; x++) {
			int xm = (x > 0) ? x - 1 : 0;
			int xp = (x + 1 < w) ? x + 1 : w - 1;
			int thr = base_thr;
			if (mrow) {
				int mx = (int)(((int64_t)x * mw) / w);
				if (mx >= mw)
					mx = mw - 1;
				thr = (base_thr * (64 + (int)mrow[mx])) >> 8;
				if (thr < 3)
					thr = 3;
			}
			int thr2 = thr * thr;
			int center = (int)r0[x];
			int sum = center * 4;
			int wsum = 4;
			int nb[8] = {
				rm[xm], rm[x], rm[xp],
				r0[xm],        r0[xp],
				rp[xm], rp[x], rp[xp],
			};
			static const int swt[8] = { 1, 2, 1, 2, 2, 1, 2, 1 };
			for (int i = 0; i < 8; i++) {
				int diff = nb[i] - center;
				int d2 = diff * diff;
				if (d2 < thr2 * 4) {
					int rw = (thr2 * 4 - d2) * swt[i];
					sum += nb[i] * rw;
					wsum += rw;
				}
			}
			d[x] = (uint16_t)clampi((sum + (wsum >> 1)) / wsum, 0, 1023);
		}
	}
}

static void exec_p0_denoise(const struct mfsr_kernel *k)
{
	int soff = dec_i32(k, 1);
	int doff = dec_i32(k, 3);
	int w = dec_i32(k, 4);
	int h = dec_i32(k, 5);
	int sp = dec_i32(k, 6);
	int dp = dec_i32(k, 7);
	int strength = dec_i32(k, 8);
	int mw = dec_i32(k, 11);
	int mh = dec_i32(k, 12);
	int mp = dec_i32(k, 13);
	if (!check_u16_buf(&k->args[0], soff, sp, h) ||
	    !check_u16_buf(&k->args[2], doff, dp, h))
		return;
	const uint16_t *src = (const uint16_t *)k->args[0].ptr + soff;
	uint16_t *dst = (uint16_t *)k->args[2].ptr + doff;
	if (strength <= 0) {
		for (int y = 0; y < h; y++)
			memcpy(dst + (size_t)y * (size_t)dp,
			       src + (size_t)y * (size_t)sp,
			       (size_t)w * sizeof(uint16_t));
		return;
	}
	const uint8_t *map = check_u8_buf(&k->args[10], 0, mp, mh) ?
		(const uint8_t *)k->args[10].ptr : NULL;
	struct denoise_ctx ctx = {
		.src = src, .dst = dst, .map = map,
		.w = w, .h = h, .sp = sp, .dp = dp,
		.mw = mw, .mh = mh, .mp = mp, .strength = strength,
	};
	run_parallel_rows(h, denoise_rows, &ctx);
}

/* Kernel P0[9]: 2x pyramid downsample. */
static void exec_p0_downsample(const struct mfsr_kernel *k)
{
	int soff = dec_i32(k, 1);
	int sp = dec_i32(k, 2);
	int doff = dec_i32(k, 4);
	int dw = dec_i32(k, 5);
	int dp = dec_i32(k, 6);
	int dh = dec_i32(k, 7);
	if (!check_u16_buf(&k->args[0], soff, sp, dh * 2) ||
	    !check_u16_buf(&k->args[3], doff, dp, dh))
		return;
	const uint16_t *src = (const uint16_t *)k->args[0].ptr + soff;
	uint16_t *dst = (uint16_t *)k->args[3].ptr + doff;
	int sw = sp;
	for (int y = 0; y < dh; y++) {
		const uint16_t *r0 = src + (size_t)(2 * y) * (size_t)sp;
		const uint16_t *r1 = src + (size_t)(2 * y + 1) * (size_t)sp;
		uint16_t *d = dst + (size_t)y * (size_t)dp;
		for (int x = 0; x < dw; x++) {
			int x0 = 2 * x;
			int x1 = (x0 + 1 < sw) ? x0 + 1 : x0;
			int v = (int)r0[x0] + (int)r0[x1] + (int)r1[x0] + (int)r1[x1];
			d[x] = (uint16_t)((v + 2) >> 2);
		}
	}
}

/* Kernels P0[11] & P0[12]: edge-preserving separable 1D horizontal/vertical filter. */
struct sep_ctx {
	const uint16_t *src;
	uint16_t *dst;
	int w, h, sp, dp, thr, vertical;
};

static void sep_rows(int y0, int y1, void *arg)
{
	const struct sep_ctx *c = (const struct sep_ctx *)arg;
	int w = c->w, h = c->h, sp = c->sp, dp = c->dp, thr = c->thr;
	if (!c->vertical) {
		for (int y = y0; y < y1; y++) {
			const uint16_t *s = c->src + (size_t)y * (size_t)sp;
			uint16_t *d = c->dst + (size_t)y * (size_t)dp;
			for (int x = 0; x < w; x++) {
				int xm = (x > 0) ? x - 1 : 0;
				int xp = (x + 1 < w) ? x + 1 : w - 1;
				int c0 = s[x], l = s[xm], r = s[xp];
				int sum = c0 * 2, wt = 2;
				int dl = l - c0;
				if (dl >= -thr && dl <= thr) { sum += l; wt += 1; }
				int dr = r - c0;
				if (dr >= -thr && dr <= thr) { sum += r; wt += 1; }
				d[x] = (uint16_t)((sum + (wt >> 1)) / wt);
			}
		}
	} else {
		for (int y = y0; y < y1; y++) {
			int ym = (y > 0) ? y - 1 : 0;
			int yp = (y + 1 < h) ? y + 1 : h - 1;
			const uint16_t *sm = c->src + (size_t)ym * (size_t)sp;
			const uint16_t *s0 = c->src + (size_t)y * (size_t)sp;
			const uint16_t *sp_r = c->src + (size_t)yp * (size_t)sp;
			uint16_t *d = c->dst + (size_t)y * (size_t)dp;
			for (int x = 0; x < w; x++) {
				int c0 = s0[x], u = sm[x], dn = sp_r[x];
				int sum = c0 * 2, wt = 2;
				int du = u - c0;
				if (du >= -thr && du <= thr) { sum += u; wt += 1; }
				int dd = dn - c0;
				if (dd >= -thr && dd <= thr) { sum += dn; wt += 1; }
				d[x] = (uint16_t)((sum + (wt >> 1)) / wt);
			}
		}
	}
}

static void exec_p0_sep(const struct mfsr_kernel *k, int vertical)
{
	int soff = dec_i32(k, 1);
	int sp = dec_i32(k, 2);
	int doff = dec_i32(k, 4);
	int w = dec_i32(k, 5);
	int dp = dec_i32(k, 6);
	int h = dec_i32(k, 7);
	int param = dec_i32(k, 8);
	if (!check_u16_buf(&k->args[0], soff, sp, h) ||
	    !check_u16_buf(&k->args[3], doff, dp, h))
		return;
	const uint16_t *src = (const uint16_t *)k->args[0].ptr + soff;
	uint16_t *dst = (uint16_t *)k->args[3].ptr + doff;
	if (param <= 0) {
		for (int y = 0; y < h; y++)
			memcpy(dst + (size_t)y * (size_t)dp,
			       src + (size_t)y * (size_t)sp,
			       (size_t)w * sizeof(uint16_t));
		return;
	}
	struct sep_ctx ctx = {
		.src = src, .dst = dst,
		.w = w, .h = h, .sp = sp, .dp = dp,
		.thr = clampi(param / 2, 4, 24),
		.vertical = vertical,
	};
	run_parallel_rows(h, sep_rows, &ctx);
}

/* Kernel P0[10]: coarse-to-fine Laplacian residual reconstruction. */
static void exec_p0_reconstruct(const struct mfsr_kernel *k)
{
	int off0 = dec_i32(k, 1);
	int p0 = dec_i32(k, 2);
	int off1 = dec_i32(k, 4);
	int p1 = dec_i32(k, 5);
	int off2 = dec_i32(k, 7);
	int fp = dec_i32(k, 8);
	int cw = dec_i32(k, 9);
	int ch = dec_i32(k, 10);
	int fw = cw * 2;
	int fh = ch * 2;
	if (!check_u16_buf(&k->args[0], off0, p0, ch) ||
	    !check_u16_buf(&k->args[3], off1, p1, ch) ||
	    !check_u16_buf(&k->args[6], off2, fp, fh))
		return;
	const uint16_t *c_orig = (const uint16_t *)k->args[0].ptr + off0;
	const uint16_t *c_den = (const uint16_t *)k->args[3].ptr + off1;
	uint16_t *fine = (uint16_t *)k->args[6].ptr + off2;

	for (int y = 0; y < fh; y++) {
		int cy0 = y >> 1;
		int cy1 = (cy0 + 1 < ch) ? cy0 + 1 : cy0;
		int wy1 = (y & 1) ? 3 : 1;
		int wy0 = 4 - wy1;
		const uint16_t *o0 = c_orig + (size_t)cy0 * (size_t)p0;
		const uint16_t *o1 = c_orig + (size_t)cy1 * (size_t)p0;
		const uint16_t *d0 = c_den + (size_t)cy0 * (size_t)p1;
		const uint16_t *d1 = c_den + (size_t)cy1 * (size_t)p1;
		uint16_t *frow = fine + (size_t)y * (size_t)fp;
		for (int x = 0; x < fw; x++) {
			int cx0 = x >> 1;
			int cx1 = (cx0 + 1 < cw) ? cx0 + 1 : cx0;
			int wx1 = (x & 1) ? 3 : 1;
			int wx0 = 4 - wx1;
			int r00 = (int)d0[cx0] - (int)o0[cx0];
			int r01 = (int)d0[cx1] - (int)o0[cx1];
			int r10 = (int)d1[cx0] - (int)o1[cx0];
			int r11 = (int)d1[cx1] - (int)o1[cx1];
			int delta = (wy0 * (wx0 * r00 + wx1 * r01) +
				     wy1 * (wx0 * r10 + wx1 * r11) + 8) >> 4;
			frow[x] = (uint16_t)clampi((int)frow[x] + delta, 0, 1023);
		}
	}
}

/* Kernel P1[6]: in-place tiled int8 film grain / dithering. */
struct grain_ctx {
	uint16_t *img;
	const int8_t *grain;
	int w, p, h, gw, gp, gh;
	float scale;
};

static void grain_rows(int y0, int y1, void *arg)
{
	const struct grain_ctx *c = (const struct grain_ctx *)arg;
	int scale_q8 = (int)(c->scale * 256.0f + 0.5f);
	for (int y = y0; y < y1; y++) {
		uint16_t *row = c->img + (size_t)y * (size_t)c->p;
		const int8_t *grow = c->grain + (size_t)(y % c->gh) * (size_t)c->gp;
		for (int x = 0; x < c->w; x++) {
			int g = (int)grow[x % c->gw];
			int d = (g * scale_q8 + (g >= 0 ? 128 : -128)) / 256;
			row[x] = (uint16_t)clampi((int)row[x] + d, 0, 1023);
		}
	}
}

static void exec_p1_grain(const struct mfsr_kernel *k)
{
	int w = dec_i32(k, 1);
	int p = dec_i32(k, 2);
	int h = dec_i32(k, 3);
	int gw = dec_i32(k, 5);
	int gp = dec_i32(k, 6);
	int gh = dec_i32(k, 7);
	float scale = arg_f32(k, 8);
	if (!check_u16_buf(&k->args[0], 0, p, h) ||
	    !check_u8_buf(&k->args[4], 0, gp, gh) ||
	    gw <= 0 || gh <= 0)
		return;
	struct grain_ctx ctx = {
		.img = (uint16_t *)k->args[0].ptr,
		.grain = (const int8_t *)k->args[4].ptr,
		.w = w, .p = p, .h = h,
		.gw = gw, .gp = gp, .gh = gh,
		.scale = scale,
	};
	run_parallel_rows(h, grain_rows, &ctx);
}

/*
 * Kernels P1[9] (P010 MSB), P1[7] (NV12 8-bit), P1[10] (P010 LSB):
 * Separable 4-tap Catmull-Rom bicubic upscale from 10-bit uint16_t (0..1023)
 * with pixel-center alignment and exact output bit-depth conversion.
 */
struct bicubic_tap {
	int idx[4];
	int w[4]; /* Q10 fixed-point weights summing to 1024 */
};

static void build_bicubic_taps(struct bicubic_tap *taps, int src_n, int dst_n, float scale)
{
	for (int i = 0; i < dst_n; i++) {
		float f = ((float)i + 0.5f) * scale - 0.5f;
		int base = (int)f;
		if ((float)base > f)
			base--;
		float t = f - (float)base;
		float t2 = t * t;
		float t3 = t2 * t;
		float w0 = -0.5f * t + t2 - 0.5f * t3;
		float w1 = 1.0f - 2.5f * t2 + 1.5f * t3;
		float w2 = 0.5f * t + 2.0f * t2 - 1.5f * t3;
		int iw0 = (int)(w0 * 1024.0f + (w0 >= 0 ? 0.5f : -0.5f));
		int iw1 = (int)(w1 * 1024.0f + (w1 >= 0 ? 0.5f : -0.5f));
		int iw2 = (int)(w2 * 1024.0f + (w2 >= 0 ? 0.5f : -0.5f));
		int iw3 = 1024 - iw0 - iw1 - iw2;
		taps[i].idx[0] = clampi(base - 1, 0, src_n - 1);
		taps[i].idx[1] = clampi(base,     0, src_n - 1);
		taps[i].idx[2] = clampi(base + 1, 0, src_n - 1);
		taps[i].idx[3] = clampi(base + 2, 0, src_n - 1);
		taps[i].w[0] = iw0;
		taps[i].w[1] = iw1;
		taps[i].w[2] = iw2;
		taps[i].w[3] = iw3;
	}
}

struct resize_ctx {
	const uint16_t *src;
	void *dst;
	int sw, sp, sh, dw, dp, dh;
	int mode; /* 0=NV12 u8, 1=P010 MSB (<<6), 2=P010 LSB */
	const struct bicubic_tap *xtaps;
	const struct bicubic_tap *ytaps;
	int16_t *hbuf; /* sh x dw intermediate horizontal result */
};

static void resize_h_rows(int y0, int y1, void *arg)
{
	const struct resize_ctx *c = (const struct resize_ctx *)arg;
	int dw = c->dw;
	const struct bicubic_tap *xt = c->xtaps;
	for (int y = y0; y < y1; y++) {
		const uint16_t *srow = c->src + (size_t)y * (size_t)c->sp;
		int16_t *hrow = c->hbuf + (size_t)y * (size_t)dw;
		for (int x = 0; x < dw; x++) {
			const struct bicubic_tap *t = &xt[x];
			int v = srow[t->idx[0]] * t->w[0] +
				srow[t->idx[1]] * t->w[1] +
				srow[t->idx[2]] * t->w[2] +
				srow[t->idx[3]] * t->w[3];
			hrow[x] = (int16_t)((v + 512) >> 10);
		}
	}
}

static void resize_v_rows(int y0, int y1, void *arg)
{
	const struct resize_ctx *c = (const struct resize_ctx *)arg;
	int dw = c->dw, dp = c->dp, mode = c->mode;
	const struct bicubic_tap *yt = c->ytaps;
	for (int y = y0; y < y1; y++) {
		const struct bicubic_tap *t = &yt[y];
		const int16_t *r0 = c->hbuf + (size_t)t->idx[0] * (size_t)dw;
		const int16_t *r1 = c->hbuf + (size_t)t->idx[1] * (size_t)dw;
		const int16_t *r2 = c->hbuf + (size_t)t->idx[2] * (size_t)dw;
		const int16_t *r3 = c->hbuf + (size_t)t->idx[3] * (size_t)dw;
		int w0 = t->w[0], w1 = t->w[1], w2 = t->w[2], w3 = t->w[3];
		if (mode == 1) {
			uint16_t *d = (uint16_t *)c->dst + (size_t)y * (size_t)dp;
			for (int x = 0; x < dw; x++) {
				int v = (r0[x] * w0 + r1[x] * w1 + r2[x] * w2 + r3[x] * w3 + 512) >> 10;
				d[x] = (uint16_t)(clampi(v, 0, 1023) << 6);
			}
		} else if (mode == 0) {
			uint8_t *d = (uint8_t *)c->dst + (size_t)y * (size_t)dp;
			for (int x = 0; x < dw; x++) {
				int v = (r0[x] * w0 + r1[x] * w1 + r2[x] * w2 + r3[x] * w3 + 512) >> 10;
				v = clampi(v, 0, 1023);
				d[x] = (uint8_t)clampi((v + 2) >> 2, 0, 255);
			}
		} else {
			uint16_t *d = (uint16_t *)c->dst + (size_t)y * (size_t)dp;
			for (int x = 0; x < dw; x++) {
				int v = (r0[x] * w0 + r1[x] * w1 + r2[x] * w2 + r3[x] * w3 + 512) >> 10;
				d[x] = (uint16_t)clampi(v, 0, 1023);
			}
		}
	}
}

static void exec_p1_resize(const struct mfsr_kernel *k, int mode)
{
	int sw = dec_i32(k, 1);
	int sp = dec_i32(k, 2);
	int sh = dec_i32(k, 3);
	int dw = dec_i32(k, 5);
	int dp = dec_i32(k, 6);
	int dh = dec_i32(k, 7);
	float sx = arg_f32(k, 8);
	float sy = arg_f32(k, 9);
	if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
		return;
	if (sx <= 0.0f || sx > 16.0f)
		sx = (float)sw / (float)dw;
	if (sy <= 0.0f || sy > 16.0f)
		sy = (float)sh / (float)dh;
	if (!check_u16_buf(&k->args[0], 0, sp, sh))
		return;
	if (mode == 0) {
		if (!check_u8_buf(&k->args[4], 0, dp, dh))
			return;
	} else {
		if (!check_u16_buf(&k->args[4], 0, dp, dh))
			return;
	}

	struct bicubic_tap *xtaps = (struct bicubic_tap *)malloc((size_t)dw * sizeof(*xtaps));
	struct bicubic_tap *ytaps = (struct bicubic_tap *)malloc((size_t)dh * sizeof(*ytaps));
	int16_t *hbuf = (int16_t *)malloc((size_t)sh * (size_t)dw * sizeof(int16_t));
	if (!xtaps || !ytaps || !hbuf) {
		free(xtaps);
		free(ytaps);
		free(hbuf);
		return;
	}
	build_bicubic_taps(xtaps, sw, dw, sx);
	build_bicubic_taps(ytaps, sh, dh, sy);

	struct resize_ctx ctx = {
		.src = (const uint16_t *)k->args[0].ptr,
		.dst = k->args[4].ptr,
		.sw = sw, .sp = sp, .sh = sh,
		.dw = dw, .dp = dp, .dh = dh,
		.mode = mode,
		.xtaps = xtaps, .ytaps = ytaps, .hbuf = hbuf,
	};
	run_parallel_rows(sh, resize_h_rows, &ctx);
	run_parallel_rows(dh, resize_v_rows, &ctx);

	free(xtaps);
	free(ytaps);
	free(hbuf);
}

/* Defensive copy fallback for rarely used alternative P1 filter kernels. */
static void exec_p1_copy_fallback(const struct mfsr_kernel *k, int dst_arg, int dp_arg)
{
	int w = dec_i32(k, 1);
	int sp = dec_i32(k, 2);
	int h = dec_i32(k, 3);
	int dp = dec_i32(k, dp_arg);
	if (!check_u16_buf(&k->args[0], 0, sp, h) ||
	    !check_u16_buf(&k->args[dst_arg], 0, dp, h))
		return;
	const uint16_t *src = (const uint16_t *)k->args[0].ptr;
	uint16_t *dst = (uint16_t *)k->args[dst_arg].ptr;
	if (src == dst && sp == dp)
		return;
	for (int y = 0; y < h; y++)
		memmove(dst + (size_t)y * (size_t)dp,
			src + (size_t)y * (size_t)sp,
			(size_t)w * sizeof(uint16_t));
}

static void execute_mfsr_kernel(const struct mfsr_kernel *k)
{
	if (k->prog_id == 0) {
		switch (k->kidx) {
		case 0: exec_p0_denoise(k); break;
		case 5: exec_p0_pad_copy(k); break;
		case 9: exec_p0_downsample(k); break;
		case 10: exec_p0_reconstruct(k); break;
		case 11: exec_p0_sep(k, 0); break;
		case 12: exec_p0_sep(k, 1); break;
		default: break;
		}
	} else if (k->prog_id == 1) {
		switch (k->kidx) {
		case 0: exec_p1_sharpen(k); break;
		case 1: exec_p1_copy_fallback(k, 5, 7); break;
		case 2: exec_p1_blend(k); break;
		case 3: exec_p1_copy_fallback(k, 5, 7); break;
		case 4: exec_p1_copy_fallback(k, 5, 7); break;
		case 5: exec_p1_bilat29(k); break;
		case 6: exec_p1_grain(k); break;
		case 7: exec_p1_resize(k, 0); break;
		case 8: exec_p1_copy_fallback(k, 5, 7); break;
		case 9: exec_p1_resize(k, 2); break;
		case 10: exec_p1_resize(k, 1); break;
		case 11: exec_p1_bilat29(k); break;
		default: break;
		}
	}
}

/* ==================== Intercepted OpenCL APIs ==================== */

/* A last internal reference can disappear without another clReleaseContext
 * call through this shim. libCB may reuse that address on a mode switch.
 */
static void *new_context(void *ctx)
{
	if (ctx) {
		pthread_mutex_lock(&g_lock);
		unmark_mfsr_ctx_locked(ctx);
		for (int i = 0; i < MAX_PROGS; i++)
			if (g_progs[i].ctx == ctx)
				g_progs[i] = (struct mfsr_prog){0};
		pthread_mutex_unlock(&g_lock);
	}
	return ctx;
}

typedef void (*context_notify_t)(const char *, const void *, size_t, void *);

void *clCreateContext(const intptr_t *props, cl_uint n, void *const *devices,
		      context_notify_t notify, void *data, cl_int *err)
{
	typedef void *(*create_t)(const intptr_t *, cl_uint, void *const *,
				  context_notify_t, void *, cl_int *);
	create_t create = (create_t)cb_sym("cb_create_context");
	if (!create) {
		if (err) *err = CL_INVALID_OPERATION;
		return NULL;
	}
	return new_context(CB_CALL(create, props, n, devices, notify, data, err));
}

void *clCreateContextFromType(const intptr_t *props, cl_device_type type,
			      context_notify_t notify, void *data, cl_int *err)
{
	if (hide_stub_gpu_for_caller(__builtin_return_address(0))) {
		if (err) *err = CL_DEVICE_NOT_FOUND;
		return NULL;
	}
	typedef void *(*create_t)(const intptr_t *, cl_device_type,
				  context_notify_t, void *, cl_int *);
	create_t create = (create_t)cb_sym("cb_create_context_from_type");
	if (!create) {
		if (err) *err = CL_INVALID_OPERATION;
		return NULL;
	}
	return new_context(CB_CALL(create, props, type, notify, data, err));
}

static void forget_program_locked(void *prog)
{
	for (int i = 0; i < MAX_PROGS; i++)
		if (g_progs[i].handle == prog)
			g_progs[i] = (struct mfsr_prog){0};
}

void *clCreateProgramWithSource(void *ctx, cl_uint count, const char **strings,
				const size_t *lengths, cl_int *errcode_ret)
{
	/* OS4.0.2.0 qCLDrvAPI inserts a zero and a null pointer before
	 * errcode_ret. libCB writes status through argument seven (x6).
	 */
	typedef void *(*fn_t)(void *, cl_uint, const char **, const size_t *,
			      cl_uint, const void *, cl_int *);
	fn_t fn = (fn_t)cb_sym("cb_create_program_with_source");
	if (!fn) {
		if (errcode_ret)
			*errcode_ret = CL_INVALID_OPERATION;
		return NULL;
	}
	void *prog = CB_CALL(fn, ctx, count, strings, lengths, 0, NULL, errcode_ret);
	if (prog) {
		/* A source program can reuse a previous binary program's address. */
		pthread_mutex_lock(&g_lock);
		forget_program_locked(prog);
		pthread_mutex_unlock(&g_lock);
	}
	return prog;
}

void *clCreateProgramWithBinary(void *ctx, cl_uint num_devices, void *const *device_list,
				const size_t *lengths, const uint8_t *const *binaries,
				cl_int *binary_status, cl_int *errcode_ret)
{
	typedef void *(*fn_t)(void *, cl_uint, void *const *, const size_t *,
			      const uint8_t *const *, cl_int *, cl_int *);
	fn_t fn = (fn_t)cb_sym("cb_create_program_with_binary");
	if (!fn) {
		if (errcode_ret) *errcode_ret = CL_INVALID_OPERATION;
		return NULL;
	}
	void *prog = CB_CALL(fn, ctx, num_devices, device_list, lengths, binaries,
			binary_status, errcode_ret);
	if (prog && num_devices >= 1 && lengths && binaries && binaries[0]) {
		int pid = -1;
		if (lengths[0] == MFSR_BIN0_SIZE) {
			uint8_t digest[32];
			sha256_compute(binaries[0], lengths[0], digest);
			if (memcmp(digest, mfsr_bin0_sha256, 32) == 0)
				pid = 0;
		} else if (lengths[0] == MFSR_BIN1_SIZE) {
			uint8_t digest[32];
			sha256_compute(binaries[0], lengths[0], digest);
			if (memcmp(digest, mfsr_bin1_sha256, 32) == 0)
				pid = 1;
		}
		pthread_mutex_lock(&g_lock);
		forget_program_locked(prog);
		if (pid >= 0) {
			mark_mfsr_ctx_locked(ctx);
			for (int i = 0; i < MAX_PROGS; i++) {
				if (!g_progs[i].handle) {
					g_progs[i].handle = prog;
					g_progs[i].ctx = ctx;
					g_progs[i].prog_id = pid;
					break;
				}
			}
		}
		pthread_mutex_unlock(&g_lock);
	}
	return prog;
}

cl_int clReleaseProgram(void *prog)
{
	typedef cl_int (*info_t)(void *, cl_uint, size_t, void *, size_t *);
	typedef cl_int (*fn_t)(void *);
	cl_uint rc = 1;
	info_t info = (info_t)cb_sym("cb_get_program_info");
	if (info && prog)
		CB_CALL(info, prog, CL_PROGRAM_REFERENCE_COUNT, sizeof(rc), &rc, NULL);
	if (rc <= 1) {
		pthread_mutex_lock(&g_lock);
		forget_program_locked(prog);
		pthread_mutex_unlock(&g_lock);
	}
	fn_t fn = (fn_t)cb_sym("cb_release_program");
	return fn ? CB_CALL(fn, prog) : CL_INVALID_OPERATION;
}

cl_int clReleaseContext(void *ctx)
{
	typedef cl_int (*info_t)(void *, cl_uint, size_t, void *, size_t *);
	typedef cl_int (*fn_t)(void *);
	cl_uint rc = 1;
	info_t info = (info_t)cb_sym("cb_get_context_info");
	if (info && ctx)
		CB_CALL(info, ctx, CL_CONTEXT_REFERENCE_COUNT, sizeof(rc), &rc, NULL);
	if (rc <= 1) {
		pthread_mutex_lock(&g_lock);
		unmark_mfsr_ctx_locked(ctx);
		pthread_mutex_unlock(&g_lock);
	}
	fn_t fn = (fn_t)cb_sym("cb_release_context");
	return fn ? CB_CALL(fn, ctx) : CL_INVALID_OPERATION;
}

void *clCreateKernel(void *prog, const char *kernel_name, cl_int *errcode_ret)
{
	typedef void *(*fn_t)(void *, const char *, cl_int *);
	fn_t fn = (fn_t)cb_sym("cb_create_kernel");
	if (!fn) {
		if (errcode_ret) *errcode_ret = CL_INVALID_OPERATION;
		return NULL;
	}
	void *k = CB_CALL(fn, prog, kernel_name, errcode_ret);
	if (k) {
		pthread_mutex_lock(&g_lock);
		struct mfsr_kernel *old = find_kernel_locked(k);
		if (old)
			old->handle = NULL;
		int pid = find_prog_id_locked(prog);
		if (pid >= 0) {
			int kidx = parse_auto_name(kernel_name);
			if (kidx >= 0) {
				for (int i = 0; i < MAX_KERNELS; i++) {
					if (!g_kernels[i].handle) {
						memset(&g_kernels[i], 0, sizeof(g_kernels[i]));
						g_kernels[i].handle = k;
						g_kernels[i].prog_id = pid;
						g_kernels[i].kidx = kidx;
						break;
					}
				}
			}
		}
		pthread_mutex_unlock(&g_lock);
	}
	return k;
}

cl_int clReleaseKernel(void *k)
{
	typedef cl_int (*info_t)(void *, cl_uint, size_t, void *, size_t *);
	typedef cl_int (*fn_t)(void *);
	cl_uint rc = 1;
	info_t info = (info_t)cb_sym("cb_get_kernel_info");
	if (info && k)
		CB_CALL(info, k, CL_KERNEL_REFERENCE_COUNT, sizeof(rc), &rc, NULL);
	if (rc <= 1) {
		pthread_mutex_lock(&g_lock);
		for (int i = 0; i < MAX_KERNELS; i++)
			if (g_kernels[i].handle == k)
				g_kernels[i].handle = NULL;
		pthread_mutex_unlock(&g_lock);
	}
	fn_t fn = (fn_t)cb_sym("cb_release_kernel");
	return fn ? CB_CALL(fn, k) : CL_INVALID_OPERATION;
}

void *clCreateBuffer(void *ctx, cl_mem_flags flags, size_t size,
		     void *host_ptr, cl_int *errcode_ret)
{
	pthread_mutex_lock(&g_lock);
	int mfsr = is_mfsr_ctx_locked(ctx);
	pthread_mutex_unlock(&g_lock);

	if (mfsr && size > 0) {
		struct mfsr_mem *m = (struct mfsr_mem *)calloc(1, sizeof(*m));
		uint8_t *data = NULL;
		if (m) {
			if ((flags & CL_MEM_USE_HOST_PTR) && host_ptr) {
				data = (uint8_t *)host_ptr;
			} else {
				data = (uint8_t *)calloc(1, size);
				if (data && (flags & CL_MEM_COPY_HOST_PTR) && host_ptr)
					memcpy(data, host_ptr, size);
			}
		}
		if (m && data) {
			m->magic = MFSR_MEM_MAGIC;
			m->data = data;
			m->size = size;
			m->flags = flags;
			m->host_ptr = host_ptr;
			m->refcount = 1;
			pthread_mutex_lock(&g_lock);
			int ok = add_mem_locked(m);
			pthread_mutex_unlock(&g_lock);
			if (ok) {
				if (errcode_ret) *errcode_ret = CL_SUCCESS;
				return m;
			}
		}
		if (m && data && !((flags & CL_MEM_USE_HOST_PTR) && host_ptr))
			free(data);
		free(m);
		if (errcode_ret) *errcode_ret = CL_INVALID_VALUE;
		return NULL;
	}

	typedef void *(*fn_t)(void *, cl_mem_flags, size_t, void *, cl_int *);
	fn_t fn = (fn_t)cb_sym("cb_create_buffer");
	if (!fn) {
		if (errcode_ret) *errcode_ret = CL_INVALID_OPERATION;
		return NULL;
	}
	return CB_CALL(fn, ctx, flags, size, host_ptr, errcode_ret);
}

cl_int clRetainMemObject(void *mem)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		m->refcount++;
		pthread_mutex_unlock(&g_lock);
		return CL_SUCCESS;
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *);
	fn_t fn = (fn_t)cb_sym("cb_retain_mem_object");
	return fn ? CB_CALL(fn, mem) : CL_INVALID_OPERATION;
}

cl_int clReleaseMemObject(void *mem)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		int rc = --m->refcount;
		if (rc <= 0) {
			remove_mem_locked(m);
			m->magic = 0;
		}
		pthread_mutex_unlock(&g_lock);
		if (rc <= 0) {
			if (!((m->flags & CL_MEM_USE_HOST_PTR) && m->host_ptr))
				free(m->data);
			free(m);
		}
		return CL_SUCCESS;
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *);
	fn_t fn = (fn_t)cb_sym("cb_release_mem_object");
	return fn ? CB_CALL(fn, mem) : CL_INVALID_OPERATION;
}

cl_int clGetMemObjectInfo(void *mem, cl_uint param_name, size_t param_value_size,
			  void *param_value, size_t *param_value_size_ret)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		size_t sz = m->size;
		cl_mem_flags fl = m->flags;
		void *hp = m->host_ptr;
		cl_uint rc = (cl_uint)m->refcount;
		pthread_mutex_unlock(&g_lock);
		const void *src = NULL;
		size_t need = 0;
		switch (param_name) {
		case CL_MEM_SIZE: src = &sz; need = sizeof(sz); break;
		case CL_MEM_FLAGS: src = &fl; need = sizeof(fl); break;
		case CL_MEM_HOST_PTR: src = &hp; need = sizeof(hp); break;
		case CL_MEM_REFERENCE_COUNT: src = &rc; need = sizeof(rc); break;
		default: return CL_INVALID_VALUE;
		}
		if (param_value_size_ret)
			*param_value_size_ret = need;
		if (param_value) {
			if (param_value_size < need)
				return CL_INVALID_VALUE;
			memcpy(param_value, src, need);
		}
		return CL_SUCCESS;
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, cl_uint, size_t, void *, size_t *);
	fn_t fn = (fn_t)cb_sym("cb_get_mem_object_info");
	return fn ? CB_CALL(fn, mem, param_name, param_value_size, param_value, param_value_size_ret)
		  : CL_INVALID_OPERATION;
}

/* CPU commands run synchronously. Never wait under g_lock: callbacks
 * can re-enter this adapter. Keep completion events owned by libCB so
 * callbacks, profiling and mixed wait lists all see native handles.
 */
static cl_int wait_cpu_inputs(cl_uint nw, void *const *wl)
{
	if (!nw && !wl)
		return CL_SUCCESS;
	if (!nw || !wl)
		return CL_INVALID_EVENT_WAIT_LIST;
	for (cl_uint i = 0; i < nw; i++)
		if (!wl[i])
			return CL_INVALID_EVENT_WAIT_LIST;
	typedef cl_int (*wait_t)(cl_uint, void *const *);
	wait_t wait = (wait_t)cb_sym("cb_wait_for_events");
	return wait ? CB_CALL(wait, nw, wl) : CL_INVALID_OPERATION;
}

static cl_int complete_cpu_command(void *q, void **ev)
{
	if (!ev)
		return CL_SUCCESS;
	typedef cl_int (*marker_t)(void *, void **);
	marker_t marker = (marker_t)cb_sym("cb_enqueue_marker");
	void *done = NULL;
	cl_int rc = marker ? CB_CALL(marker, q, &done) : CL_INVALID_OPERATION;
	if (rc != CL_SUCCESS)
		return rc;
	if (!done)
		return CL_INVALID_OPERATION;
	*ev = done;
	return CL_SUCCESS;
}

void *clEnqueueMapBuffer(void *q, void *mem, cl_bool blocking, cl_map_flags flags,
			 size_t offset, size_t size, cl_uint nw, void *const *wl,
			 void **ev, cl_int *errcode_ret)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		uint8_t *base = m->data;
		size_t msz = m->size;
		pthread_mutex_unlock(&g_lock);
		if (offset > msz || size > msz - offset) {
			if (errcode_ret) *errcode_ret = CL_INVALID_VALUE;
			return NULL;
		}
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc == CL_SUCCESS)
			rc = complete_cpu_command(q, ev);
		if (errcode_ret) *errcode_ret = rc;
		return rc == CL_SUCCESS ? base + offset : NULL;
	}
	pthread_mutex_unlock(&g_lock);
	typedef void *(*fn_t)(void *, void *, cl_bool, cl_map_flags, size_t, size_t,
			      cl_uint, void *const *, void **, cl_int *);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_map_buffer");
	if (!fn) {
		if (errcode_ret) *errcode_ret = CL_INVALID_OPERATION;
		return NULL;
	}
	return CB_CALL(fn, q, mem, blocking, flags, offset, size, nw, wl, ev, errcode_ret);
}

cl_int clEnqueueUnmapMemObject(void *q, void *mem, void *mapped_ptr,
			       cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	pthread_mutex_unlock(&g_lock);
	if (m) {
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		return complete_cpu_command(q, ev);
	}
	typedef cl_int (*fn_t)(void *, void *, void *, cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_unmap_mem_object");
	return fn ? CB_CALL(fn, q, mem, mapped_ptr, nw, wl, ev) : CL_INVALID_OPERATION;
}

cl_int clEnqueueReadBuffer(void *q, void *mem, cl_bool blocking, size_t offset,
			   size_t size, void *ptr, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		uint8_t *base = m->data;
		size_t msz = m->size;
		pthread_mutex_unlock(&g_lock);
		if (!ptr || offset > msz || size > msz - offset)
			return CL_INVALID_VALUE;
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		memcpy(ptr, base + offset, size);
		return complete_cpu_command(q, ev);
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, void *, cl_bool, size_t, size_t, void *,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_read_buffer");
	return fn ? CB_CALL(fn, q, mem, blocking, offset, size, ptr, nw, wl, ev) : CL_INVALID_OPERATION;
}

cl_int clEnqueueWriteBuffer(void *q, void *mem, cl_bool blocking, size_t offset,
			    size_t size, const void *ptr, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		uint8_t *base = m->data;
		size_t msz = m->size;
		pthread_mutex_unlock(&g_lock);
		if (!ptr || offset > msz || size > msz - offset)
			return CL_INVALID_VALUE;
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		memcpy(base + offset, ptr, size);
		return complete_cpu_command(q, ev);
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, void *, cl_bool, size_t, size_t, const void *,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_write_buffer");
	return fn ? CB_CALL(fn, q, mem, blocking, offset, size, ptr, nw, wl, ev) : CL_INVALID_OPERATION;
}

cl_int clEnqueueCopyBuffer(void *q, void *src_mem, void *dst_mem, size_t src_off,
			   size_t dst_off, size_t size, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *sm = find_mem_locked(src_mem);
	struct mfsr_mem *dm = find_mem_locked(dst_mem);
	if (sm && dm) {
		uint8_t *sd = sm->data;
		size_t ss = sm->size;
		uint8_t *dd = dm->data;
		size_t ds = dm->size;
		pthread_mutex_unlock(&g_lock);
		if (src_off > ss || size > ss - src_off || dst_off > ds || size > ds - dst_off)
			return CL_INVALID_VALUE;
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		memmove(dd + dst_off, sd + src_off, size);
		return complete_cpu_command(q, ev);
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, void *, void *, size_t, size_t, size_t,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_copy_buffer");
	return fn ? CB_CALL(fn, q, src_mem, dst_mem, src_off, dst_off, size, nw, wl, ev)
		  : CL_INVALID_OPERATION;
}

static int copy_rect_3d(uint8_t *dst, size_t dst_limit,
			const size_t dst_origin[3], size_t dst_row_pitch, size_t dst_slice_pitch,
			const uint8_t *src, size_t src_limit,
			const size_t src_origin[3], size_t src_row_pitch, size_t src_slice_pitch,
			const size_t region[3])
{
	if (!dst || !src || !dst_origin || !src_origin || !region)
		return 0;
	size_t w = region[0], h = region[1], d = region[2];
	if (w == 0 || h == 0 || d == 0)
		return 0;
	if (dst_row_pitch == 0) dst_row_pitch = w;
	if (src_row_pitch == 0) src_row_pitch = w;
	if (dst_slice_pitch == 0) dst_slice_pitch = h * dst_row_pitch;
	if (src_slice_pitch == 0) src_slice_pitch = h * src_row_pitch;
	for (size_t z = 0; z < d; z++) {
		size_t dz = (dst_origin[2] + z) * dst_slice_pitch;
		size_t sz = (src_origin[2] + z) * src_slice_pitch;
		for (size_t y = 0; y < h; y++) {
			size_t doff = dz + (dst_origin[1] + y) * dst_row_pitch + dst_origin[0];
			size_t soff = sz + (src_origin[1] + y) * src_row_pitch + src_origin[0];
			if ((dst_limit && (doff > dst_limit || w > dst_limit - doff)) ||
			    (src_limit && (soff > src_limit || w > src_limit - soff)))
				return 0;
			memmove(dst + doff, src + soff, w);
		}
	}
	return 1;
}

cl_int clEnqueueReadBufferRect(void *q, void *mem, cl_bool blocking,
			       const size_t buffer_origin[3], const size_t host_origin[3],
			       const size_t region[3], size_t buffer_row_pitch,
			       size_t buffer_slice_pitch, size_t host_row_pitch,
			       size_t host_slice_pitch, void *ptr, cl_uint nw,
			       void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		uint8_t *base = m->data;
		size_t msz = m->size;
		pthread_mutex_unlock(&g_lock);
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		if (!copy_rect_3d((uint8_t *)ptr, 0, host_origin, host_row_pitch, host_slice_pitch,
				  base, msz, buffer_origin, buffer_row_pitch, buffer_slice_pitch,
				  region))
			return CL_INVALID_VALUE;
		return complete_cpu_command(q, ev);
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, void *, cl_bool, const size_t *, const size_t *,
			       const size_t *, size_t, size_t, size_t, size_t, void *,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_read_buffer_rect");
	return fn ? CB_CALL(fn, q, mem, blocking, buffer_origin, host_origin, region,
		       buffer_row_pitch, buffer_slice_pitch, host_row_pitch,
		       host_slice_pitch, ptr, nw, wl, ev)
		  : CL_INVALID_OPERATION;
}

cl_int clEnqueueWriteBufferRect(void *q, void *mem, cl_bool blocking,
				const size_t buffer_origin[3], const size_t host_origin[3],
				const size_t region[3], size_t buffer_row_pitch,
				size_t buffer_slice_pitch, size_t host_row_pitch,
				size_t host_slice_pitch, const void *ptr, cl_uint nw,
				void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		uint8_t *base = m->data;
		size_t msz = m->size;
		pthread_mutex_unlock(&g_lock);
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		if (!copy_rect_3d(base, msz, buffer_origin, buffer_row_pitch, buffer_slice_pitch,
				  (const uint8_t *)ptr, 0, host_origin, host_row_pitch,
				  host_slice_pitch, region))
			return CL_INVALID_VALUE;
		return complete_cpu_command(q, ev);
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, void *, cl_bool, const size_t *, const size_t *,
			       const size_t *, size_t, size_t, size_t, size_t, const void *,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_write_buffer_rect");
	return fn ? CB_CALL(fn, q, mem, blocking, buffer_origin, host_origin, region,
		       buffer_row_pitch, buffer_slice_pitch, host_row_pitch,
		       host_slice_pitch, ptr, nw, wl, ev)
		  : CL_INVALID_OPERATION;
}

cl_int clEnqueueCopyBufferRect(void *q, void *src_mem, void *dst_mem,
			       const size_t src_origin[3], const size_t dst_origin[3],
			       const size_t region[3], size_t src_row_pitch,
			       size_t src_slice_pitch, size_t dst_row_pitch,
			       size_t dst_slice_pitch, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *sm = find_mem_locked(src_mem);
	struct mfsr_mem *dm = find_mem_locked(dst_mem);
	if (sm && dm) {
		uint8_t *sd = sm->data;
		size_t ss = sm->size;
		uint8_t *dd = dm->data;
		size_t ds = dm->size;
		pthread_mutex_unlock(&g_lock);
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		if (!copy_rect_3d(dd, ds, dst_origin, dst_row_pitch, dst_slice_pitch,
				  sd, ss, src_origin, src_row_pitch, src_slice_pitch, region))
			return CL_INVALID_VALUE;
		return complete_cpu_command(q, ev);
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, void *, void *, const size_t *, const size_t *,
			       const size_t *, size_t, size_t, size_t, size_t,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_copy_buffer_rect");
	return fn ? CB_CALL(fn, q, src_mem, dst_mem, src_origin, dst_origin, region,
		       src_row_pitch, src_slice_pitch, dst_row_pitch, dst_slice_pitch,
		       nw, wl, ev)
		  : CL_INVALID_OPERATION;
}

cl_int clEnqueueFillBuffer(void *q, void *mem, const void *pattern, size_t pattern_size,
			   size_t offset, size_t size, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_mem *m = find_mem_locked(mem);
	if (m) {
		uint8_t *base = m->data;
		size_t msz = m->size;
		pthread_mutex_unlock(&g_lock);
		if (!pattern || pattern_size == 0 || offset > msz || size > msz - offset ||
		    (size % pattern_size) != 0)
			return CL_INVALID_VALUE;
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		for (size_t off = 0; off < size; off += pattern_size)
			memcpy(base + offset + off, pattern, pattern_size);
		return complete_cpu_command(q, ev);
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, void *, const void *, size_t, size_t, size_t,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_fill_buffer");
	return fn ? CB_CALL(fn, q, mem, pattern, pattern_size, offset, size, nw, wl, ev)
		  : CL_INVALID_OPERATION;
}

void *clSVMAlloc(void *ctx, cl_mem_flags flags, size_t size, cl_uint alignment)
{
	pthread_mutex_lock(&g_lock);
	int mfsr = is_mfsr_ctx_locked(ctx);
	pthread_mutex_unlock(&g_lock);

	if (mfsr && size > 0) {
		size_t align = alignment < 64 ? 64 : (size_t)alignment;
		void *ptr = NULL;
		if (posix_memalign(&ptr, align, size) == 0 && ptr) {
			memset(ptr, 0, size);
			pthread_mutex_lock(&g_lock);
			int ok = 0;
			for (int i = 0; i < MAX_SVMS; i++) {
				if (!g_svms[i].ptr) {
					g_svms[i].ptr = ptr;
					g_svms[i].size = size;
					ok = 1;
					break;
				}
			}
			pthread_mutex_unlock(&g_lock);
			if (ok)
				return ptr;
			free(ptr);
			return NULL;
		}
		return NULL;
	}

	typedef void *(*fn_t)(void *, cl_mem_flags, size_t, cl_uint);
	fn_t fn = (fn_t)cb_sym("cb_svm_alloc");
	return fn ? CB_CALL(fn, ctx, flags, size, alignment) : NULL;
}

void clSVMFree(void *ctx, void *svm_pointer)
{
	if (!svm_pointer)
		return;
	pthread_mutex_lock(&g_lock);
	int ours = 0;
	for (int i = 0; i < MAX_SVMS; i++) {
		if (g_svms[i].ptr == svm_pointer) {
			g_svms[i].ptr = NULL;
			g_svms[i].size = 0;
			ours = 1;
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
	if (ours) {
		free(svm_pointer);
		return;
	}
	typedef void (*fn_t)(void *, void *);
	fn_t fn = (fn_t)cb_sym("cb_svm_free");
	if (fn) {
		cb_lock(__FILE__, __func__, __LINE__);
		fn(ctx, svm_pointer);
		cb_unlock();
	}
}

cl_int clEnqueueSVMMap(void *q, cl_bool blocking, cl_map_flags flags, void *svm_ptr,
		       size_t size, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	size_t avail = find_svm_size_locked(svm_ptr);
	pthread_mutex_unlock(&g_lock);
	if (avail > 0) {
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		return complete_cpu_command(q, ev);
	}
	typedef cl_int (*fn_t)(void *, cl_bool, cl_map_flags, void *, size_t,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_svm_map");
	return fn ? CB_CALL(fn, q, blocking, flags, svm_ptr, size, nw, wl, ev) : CL_INVALID_OPERATION;
}

cl_int clEnqueueSVMUnmap(void *q, void *svm_ptr, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	size_t avail = find_svm_size_locked(svm_ptr);
	pthread_mutex_unlock(&g_lock);
	if (avail > 0) {
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		return complete_cpu_command(q, ev);
	}
	typedef cl_int (*fn_t)(void *, void *, cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_svm_unmap");
	return fn ? CB_CALL(fn, q, svm_ptr, nw, wl, ev) : CL_INVALID_OPERATION;
}

cl_int clEnqueueSVMMemcpy(void *q, cl_bool blocking, void *dst_ptr, const void *src_ptr,
			  size_t size, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	int ours = find_svm_size_locked(dst_ptr) > 0 || find_svm_size_locked(src_ptr) > 0;
	pthread_mutex_unlock(&g_lock);
	if (ours) {
		if (!dst_ptr || !src_ptr)
			return CL_INVALID_VALUE;
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		memmove(dst_ptr, src_ptr, size);
		return complete_cpu_command(q, ev);
	}
	typedef cl_int (*fn_t)(void *, cl_bool, void *, const void *, size_t,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_svm_memcpy");
	return fn ? CB_CALL(fn, q, blocking, dst_ptr, src_ptr, size, nw, wl, ev) : CL_INVALID_OPERATION;
}

cl_int clEnqueueSVMMemFill(void *q, void *svm_ptr, const void *pattern, size_t pattern_size,
			   size_t size, cl_uint nw, void *const *wl, void **ev)
{
	pthread_mutex_lock(&g_lock);
	size_t avail = find_svm_size_locked(svm_ptr);
	pthread_mutex_unlock(&g_lock);
	if (avail > 0) {
		if (!pattern || pattern_size == 0 || size > avail || (size % pattern_size) != 0)
			return CL_INVALID_VALUE;
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		for (size_t off = 0; off < size; off += pattern_size)
			memcpy((uint8_t *)svm_ptr + off, pattern, pattern_size);
		return complete_cpu_command(q, ev);
	}
	typedef cl_int (*fn_t)(void *, void *, const void *, size_t, size_t,
			       cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_svm_mem_fill");
	return fn ? CB_CALL(fn, q, svm_ptr, pattern, pattern_size, size, nw, wl, ev)
		  : CL_INVALID_OPERATION;
}

/* OS4 dispatches the three kernel argument setters without the global lock. */
cl_int clSetKernelArg(void *kernel, cl_uint arg_index, size_t arg_size, const void *arg_value)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_kernel *k = find_kernel_locked(kernel);
	if (k) {
		if (arg_index < MAX_ARGS) {
			struct mfsr_arg *a = &k->args[arg_index];
			memset(a, 0, sizeof(*a));
			if (arg_size == 4 && arg_value) {
				a->kind = 1;
				memcpy(&a->u32, arg_value, 4);
			} else if (arg_size == sizeof(void *) && arg_value) {
				void *p = NULL;
				memcpy(&p, arg_value, sizeof(p));
				struct mfsr_mem *m = find_mem_locked(p);
				if (m) {
					a->kind = 2;
					a->ptr = m->data;
					a->buf_size = m->size;
				} else {
					a->kind = 2;
					a->ptr = p;
					a->buf_size = find_svm_size_locked(p);
				}
			}
		}
		pthread_mutex_unlock(&g_lock);
		return CL_SUCCESS;
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, cl_uint, size_t, const void *);
	fn_t fn = (fn_t)cb_sym("cb_set_kernel_arg");
	return fn ? fn(kernel, arg_index, arg_size, arg_value) : CL_INVALID_OPERATION;
}

cl_int clSetKernelArgSVMPointer(void *kernel, cl_uint arg_index, const void *arg_value)
{
	pthread_mutex_lock(&g_lock);
	struct mfsr_kernel *k = find_kernel_locked(kernel);
	if (k) {
		if (arg_index < MAX_ARGS) {
			struct mfsr_arg *a = &k->args[arg_index];
			a->kind = 3;
			a->u32 = 0;
			a->ptr = (void *)arg_value;
			a->buf_size = find_svm_size_locked(arg_value);
		}
		pthread_mutex_unlock(&g_lock);
		return CL_SUCCESS;
	}
	pthread_mutex_unlock(&g_lock);
	typedef cl_int (*fn_t)(void *, cl_uint, const void *);
	fn_t fn = (fn_t)cb_sym("cb_set_kernel_arg_svm_pointer");
	return fn ? fn(kernel, arg_index, arg_value) : CL_INVALID_OPERATION;
}

cl_int clEnqueueNDRangeKernel(void *q, void *kernel, cl_uint work_dim,
			      const size_t *global_work_offset,
			      const size_t *global_work_size,
			      const size_t *local_work_size,
			      cl_uint nw, void *const *wl, void **ev)
{
	struct mfsr_kernel snap;
	int matched = 0;
	pthread_mutex_lock(&g_lock);
	struct mfsr_kernel *k = find_kernel_locked(kernel);
	if (k) {
		snap = *k;
		matched = 1;
	}
	pthread_mutex_unlock(&g_lock);
	if (matched) {
		cl_int rc = wait_cpu_inputs(nw, wl);
		if (rc != CL_SUCCESS)
			return rc;
		execute_mfsr_kernel(&snap);
		return complete_cpu_command(q, ev);
	}
	typedef cl_int (*fn_t)(void *, void *, cl_uint, const size_t *, const size_t *,
			       const size_t *, cl_uint, void *const *, void **);
	fn_t fn = (fn_t)cb_sym("cb_enqueue_nd_range_kernel");
	return fn ? CB_CALL(fn, q, kernel, work_dim, global_work_offset, global_work_size,
		       local_work_size, nw, wl, ev)
		  : CL_INVALID_OPERATION;
}

cl_int clWaitForEvents(cl_uint num_events, void *const *event_list)
{
	typedef cl_int (*fn_t)(cl_uint, void *const *);
	fn_t fn = (fn_t)cb_sym("cb_wait_for_events");
	return fn ? CB_CALL(fn, num_events, event_list) : CL_INVALID_OPERATION;
}

cl_int clReleaseEvent(void *ev)
{
	typedef cl_int (*fn_t)(void *);
	fn_t fn = (fn_t)cb_sym("cb_release_event");
	return fn ? CB_CALL(fn, ev) : CL_INVALID_OPERATION;
}

/* ==================== Standard OpenCL -> libCB.so Forwarders ==================== */

typedef long (*cb_any_t)(long, long, long, long, long, long, long, long,
			 long, long, long, long, long, long, long, long);

cl_int clSetKernelExecInfo(void *kernel, cl_uint name, size_t size, const void *value)
{
	typedef cl_int (*fn_t)(void *, cl_uint, size_t, const void *);
	fn_t fn = (fn_t)cb_sym("cb_set_kernel_exec_info");
	return fn ? fn(kernel, name, size, value) : CL_INVALID_OPERATION;
}

#define FWD_CL(cl_name, cb_name)                                                        \
	long cl_name(long a0, long a1, long a2, long a3, long a4, long a5,              \
		     long a6, long a7, long a8, long a9, long a10, long a11,            \
		     long a12, long a13, long a14, long a15)                            \
	{                                                                               \
		cb_any_t fn = (cb_any_t)cb_sym(#cb_name);                               \
		if (!fn)                                                                \
			return CL_INVALID_OPERATION;                                    \
		return CB_CALL(fn, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11,    \
			  a12, a13, a14, a15);                                          \
	}

FWD_CL(clGetPlatformIDs, cb_get_platform_ids)
FWD_CL(clIcdGetPlatformIDsKHR, cb_get_platform_ids)
FWD_CL(clGetPlatformInfo, cb_get_platform_info)

cl_int clGetDeviceIDs(void *platform, cl_device_type device_type,
		      cl_uint num_entries, void **devices, cl_uint *num_devices)
{
	if (hide_stub_gpu_for_caller(__builtin_return_address(0))) {
		if (num_devices)
			*num_devices = 0;
		return CL_DEVICE_NOT_FOUND;
	}
	typedef cl_int (*fn_t)(void *, cl_device_type, cl_uint, void **, cl_uint *);
	fn_t fn = (fn_t)cb_sym("cb_get_device_ids");
	return fn ? CB_CALL(fn, platform, device_type, num_entries, devices, num_devices)
		  : CL_INVALID_OPERATION;
}

FWD_CL(clGetDeviceInfo, cb_get_device_info)
FWD_CL(clCreateSubDevices, cb_create_sub_devices)
FWD_CL(clRetainDevice, cb_retain_device)
FWD_CL(clReleaseDevice, cb_release_device)
FWD_CL(clRetainContext, cb_retain_context)
FWD_CL(clGetContextInfo, cb_get_context_info)
FWD_CL(clCreateCommandQueue, cb_create_command_queue)
FWD_CL(clCreateCommandQueueWithProperties, cb_create_command_queue_with_properties)
FWD_CL(clRetainCommandQueue, cb_retain_command_queue)
FWD_CL(clReleaseCommandQueue, cb_release_command_queue)
FWD_CL(clGetCommandQueueInfo, cb_get_command_queue_info)
FWD_CL(clCreateBufferWithProperties, cb_create_buffer_with_properties)
FWD_CL(clCreateSubBuffer, cb_create_sub_buffer)
FWD_CL(clCreateImage, cb_create_image)
FWD_CL(clCreateImageWithProperties, cb_create_image_with_properties)
FWD_CL(clCreateImage2D, cb_create_image2d)
FWD_CL(clCreateImage3D, cb_create_image3d)
FWD_CL(clCreatePipe, cb_create_pipe)
FWD_CL(clGetSupportedImageFormats, cb_get_supported_image_formats)
FWD_CL(clGetImageInfo, cb_get_image_info)
FWD_CL(clGetPipeInfo, cb_get_pipe_info)
FWD_CL(clSetMemObjectDestructorCallback, cb_set_mem_object_destructor_callback)
FWD_CL(clCreateSampler, cb_create_sampler)
FWD_CL(clCreateSamplerWithProperties, cb_create_sampler_with_properties)
FWD_CL(clRetainSampler, cb_retain_sampler)
FWD_CL(clReleaseSampler, cb_release_sampler)
FWD_CL(clGetSamplerInfo, cb_get_sampler_info)
FWD_CL(clCreateProgramWithBuiltInKernels, cb_create_program_with_builtinkernels)
FWD_CL(clCreateProgramWithIL, cb_create_program_with_il)
FWD_CL(clRetainProgram, cb_retain_program)
FWD_CL(clBuildProgram, cb_build_program)
FWD_CL(clCompileProgram, cb_compile_program)
FWD_CL(clLinkProgram, cb_link_program)
FWD_CL(clUnloadCompiler, cb_unload_compiler)
FWD_CL(clGetProgramInfo, cb_get_program_info)
FWD_CL(clGetProgramBuildInfo, cb_get_program_build_info)
FWD_CL(clCreateKernelsInProgram, cb_create_kernels_in_program)
FWD_CL(clCloneKernel, cb_clone_kernel)
FWD_CL(clRetainKernel, cb_retain_kernel)

FWD_CL(clGetKernelInfo, cb_get_kernel_info)
FWD_CL(clGetKernelArgInfo, cb_get_kernel_arg_info)
FWD_CL(clGetKernelWorkGroupInfo, cb_get_kernel_work_group_info)
FWD_CL(clGetKernelSubGroupInfo, cb_get_kernel_sub_group_info)
FWD_CL(clGetEventInfo, cb_get_event_info)
FWD_CL(clCreateUserEvent, cb_create_user_event)
FWD_CL(clRetainEvent, cb_retain_event)
FWD_CL(clSetUserEventStatus, cb_set_user_event_status)
FWD_CL(clSetEventCallback, cb_set_event_callback)
FWD_CL(clGetEventProfilingInfo, cb_get_event_profiling_info)
FWD_CL(clFlush, cb_flush)
FWD_CL(clFinish, cb_finish)
FWD_CL(clEnqueueReadImage, cb_enqueue_read_image)
FWD_CL(clEnqueueWriteImage, cb_enqueue_write_image)
FWD_CL(clEnqueueFillImage, cb_enqueue_fill_image)
FWD_CL(clEnqueueCopyImage, cb_enqueue_copy_image)
FWD_CL(clEnqueueCopyImageToBuffer, cb_enqueue_copy_image_to_buffer)
FWD_CL(clEnqueueCopyBufferToImage, cb_enqueue_copy_buffer_to_image)
FWD_CL(clEnqueueMapImage, cb_enqueue_map_image)
FWD_CL(clEnqueueMigrateMemObjects, cb_enqueue_migrate_mem_objects)
FWD_CL(clEnqueueTask, cb_enqueue_task)
FWD_CL(clEnqueueNativeKernel, cb_enqueue_native_kernel)
FWD_CL(clEnqueueMarker, cb_enqueue_marker)
FWD_CL(clEnqueueMarkerWithWaitList, cb_enqueue_marker_with_wait_list)
FWD_CL(clEnqueueWaitForEvents, cb_enqueue_wait_for_events)
FWD_CL(clEnqueueBarrier, cb_enqueue_barrier)
FWD_CL(clEnqueueBarrierWithWaitList, cb_enqueue_barrier_with_wait_list)
FWD_CL(clEnqueueSVMFree, cb_enqueue_svm_free)
FWD_CL(clEnqueueSVMMigrateMem, cb_enqueue_svm_migrate_mem)
FWD_CL(clCreateSubDevicesEXT, cb_create_sub_devices)
FWD_CL(clRetainDeviceEXT, cb_retain_device)
FWD_CL(clReleaseDeviceEXT, cb_release_device)
FWD_CL(clSetCommandQueueProperty, cb_set_command_queue_property)
FWD_CL(clSetContextDestructorCallback, cb_set_context_destructor_callback)
FWD_CL(clSetProgramReleaseCallback, cb_set_program_release_callback)
FWD_CL(clSetProgramSpecializationConstant, cb_set_program_specialization_constant)
FWD_CL(clGetKernelSubGroupInfoKHR, cb_get_kernel_sub_group_info_khr)
FWD_CL(clGetImageRequirementsInfoEXT, cb_get_image_requirements_info_ext)
FWD_CL(clQueryImageInfoQCOM, cb_query_image_info_qcom)
FWD_CL(clSetPerfHintQCOM, cb_set_perf_hint_qcom)
FWD_CL(clEventWaitForSubmissionQCOM, cb_event_wait_for_submission_qcom)
FWD_CL(clGetSyncObjFromCLEventQCOM, cb_get_sync_obj_from_cl_event_qcom)
FWD_CL(clDataExtensionQCOM, cb_data_extension_qcom)
FWD_CL(clGetDeviceAndHostTimer, cb_get_device_and_host_timer)
FWD_CL(clGetHostTimer, cb_get_host_timer)
FWD_CL(clSetDefaultDeviceCommandQueue, cb_set_default_device_command_queue)
FWD_CL(clGetDeviceImageInfoQCOM, cb_get_device_image_info_qcom)
FWD_CL(clCreateBufferFromImageQCOM, cb_create_buffer_from_image_qcom)
FWD_CL(clCreateFromEGLImageKHR, cb_create_from_egl_image_khr)
FWD_CL(clCreateFromEGLImageIMG, cb_create_from_egl_image_img)
FWD_CL(clEnqueueAcquireEGLObjectsKHR, cb_enqueue_acquire_egl_objects_khr)
FWD_CL(clEnqueueReleaseEGLObjectsKHR, cb_enqueue_release_egl_objects_khr)
FWD_CL(clCreateEventFromEGLSyncKHR, cb_create_event_from_egl_sync_khr)
FWD_CL(clCreateFromGLBuffer, cb_create_from_gl_buffer)
FWD_CL(clCreateFromGLTexture, cb_create_from_gl_texture)
FWD_CL(clCreateFromGLTexture2D, cb_create_from_gl_texture2d)
FWD_CL(clCreateFromGLTexture3D, cb_create_from_gl_texture3d)
FWD_CL(clCreateFromGLRenderbuffer, cb_create_from_gl_renderbuffer)
FWD_CL(clGetGLObjectInfo, cb_get_gl_object_info)
FWD_CL(clGetGLTextureInfo, cb_get_gl_texture_info)
FWD_CL(clEnqueueAcquireGLObjects, cb_enqueue_acquire_gl_objects)
FWD_CL(clEnqueueReleaseGLObjects, cb_enqueue_release_gl_objects)
FWD_CL(clGetGLContextInfoKHR, cb_get_gl_context_info_khr)
FWD_CL(clNewRecordingQCOM, cb_new_recording_qcom)
FWD_CL(clEndRecordingQCOM, cb_end_recording_qcom)
FWD_CL(clReleaseRecordingQCOM, cb_release_recording_qcom)
FWD_CL(clRetainRecordingQCOM, cb_retain_recording_qcom)
FWD_CL(clEnqueueRecordingSVMQCOM, cb_enqueue_recording_svm_qcom)
FWD_CL(clEnqueueXNDRangeKernelQCOM, cb_enqueue_x_nd_range_kernel_qcom)
FWD_CL(clCreatePerfMonitorQCOM, cb_create_perf_monitor_qcom)
FWD_CL(clRetainPerfMonitorQCOM, cb_retain_perf_monitor_qcom)
FWD_CL(clReleasePerfMonitorQCOM, cb_release_perf_monitor_qcom)
FWD_CL(clGetPerfMonitorGroupInfoQCOM, cb_get_perf_monitor_group_info_qcom)
FWD_CL(clGetPerfMonitorCounterInfoQCOM, cb_get_perf_monitor_counter_info_qcom)
FWD_CL(clGetPerfMonitorInfoQCOM, cb_get_perf_monitor_info_qcom)
FWD_CL(clEnqueueBeginPerfMonitorQCOM, cb_enqueue_begin_perf_monitor_qcom)
FWD_CL(clEnqueueEndPerfMonitorQCOM, cb_enqueue_end_perf_monitor_qcom)
FWD_CL(clEnqueueReadPerfMonitorQCOM, cb_enqueue_read_perf_monitor_qcom)

cl_int clUnloadPlatformCompiler(void *platform)
{
	(void)platform;
	return CL_SUCCESS;
}

void *clGetExtensionFunctionAddress(const char *func_name)
{
	if (!func_name)
		return NULL;
	void *p = dlsym(RTLD_DEFAULT, func_name);
	return p;
}

void *clGetExtensionFunctionAddressForPlatform(void *platform, const char *func_name)
{
	(void)platform;
	return clGetExtensionFunctionAddress(func_name);
}
