// SPDX-License-Identifier: GPL-2.0-only
// Host unit test exercising OpenCL passthrough, refcount guards, and ArcSoft MFSR kernels.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define pthread_mutex_t mfsr_fake_mutex_t
#define pthread_t mfsr_fake_pthread_t
#define pthread_mutex_lock mfsr_fake_mutex_lock
#define pthread_mutex_unlock mfsr_fake_mutex_unlock
#define pthread_create mfsr_fake_pthread_create
#define pthread_join mfsr_fake_pthread_join
#define dlopen test_dlopen
#define dlsym test_dlsym
#define RTLD_NOW 2
#define RTLD_DEFAULT ((void *)0)

static void *test_dlopen(const char *name, int flags);
static void *test_dlsym(void *handle, const char *sym);

#include "../hal/camera/opencl_mfsr.c"

#undef pthread_mutex_t
#undef pthread_t
#undef pthread_mutex_lock
#undef pthread_mutex_unlock
#undef pthread_create
#undef pthread_join
#undef dlopen
#undef dlsym

int mfsr_fake_mutex_lock(mfsr_fake_mutex_t *m) { (void)m; return 0; }
int mfsr_fake_mutex_unlock(mfsr_fake_mutex_t *m) { (void)m; return 0; }
int mfsr_fake_pthread_create(mfsr_fake_pthread_t *t, const void *attr,
			     void *(*fn)(void *), void *arg)
{
	(void)attr;
	*t = 0;
	fn(arg);
	return 0;
}
int mfsr_fake_pthread_join(mfsr_fake_pthread_t t, void **ret)
{
	(void)t;
	(void)ret;
	return 0;
}

static int cb_buf_calls;
static int cb_ndrange_calls;
static int cb_release_ctx_calls;
static cl_uint mock_ctx_refcount = 1;
static int mock_ctx_a, mock_ctx_b;
static int mock_prog_other, mock_prog0, mock_prog1;
static int mock_k_slots[32];
static int mock_k_next;
static int mock_cb_handle;

static void *cb_create_program_with_binary(void *ctx, cl_uint n, void *const *d,
					   const size_t *lens, const uint8_t *const *bins,
					   cl_int *st, cl_int *err)
{
	(void)ctx; (void)n; (void)d; (void)lens; (void)bins;
	if (st) st[0] = CL_SUCCESS;
	if (err) *err = CL_SUCCESS;
	return &mock_prog_other;
}

static void *cb_create_kernel(void *prog, const char *name, cl_int *err)
{
	(void)prog; (void)name;
	if (err) *err = CL_SUCCESS;
	return &mock_k_slots[mock_k_next++ % 32];
}

static void *cb_create_buffer(void *ctx, cl_mem_flags flags, size_t size,
			      void *host_ptr, cl_int *err)
{
	(void)ctx; (void)flags; (void)size; (void)host_ptr;
	cb_buf_calls++;
	if (err) *err = CL_SUCCESS;
	return (void *)(uintptr_t)0xdead0001u;
}

static cl_int cb_enqueue_nd_range_kernel(void *q, void *k, cl_uint d,
					 const size_t *o, const size_t *g, const size_t *l,
					 cl_uint nw, void *const *wl, void **ev)
{
	(void)q; (void)k; (void)d; (void)o; (void)g; (void)l; (void)nw; (void)wl; (void)ev;
	cb_ndrange_calls++;
	return CL_SUCCESS;
}

static cl_int cb_get_context_info(void *ctx, cl_uint p, size_t sz, void *val, size_t *ret)
{
	(void)ctx;
	if (p == CL_CONTEXT_REFERENCE_COUNT && val && sz >= sizeof(cl_uint)) {
		*(cl_uint *)val = mock_ctx_refcount;
		if (ret) *ret = sizeof(cl_uint);
		return CL_SUCCESS;
	}
	return CL_INVALID_VALUE;
}

static cl_int cb_release_context(void *ctx)
{
	(void)ctx;
	cb_release_ctx_calls++;
	return CL_SUCCESS;
}

static cl_int cb_release_kernel(void *k) { (void)k; return CL_SUCCESS; }
static cl_int cb_release_program(void *p) { (void)p; return CL_SUCCESS; }
static cl_int cb_get_kernel_info(void *k, cl_uint p, size_t sz, void *v, size_t *r)
{
	(void)k; (void)p; (void)sz; (void)v; (void)r;
	return CL_INVALID_VALUE;
}
static cl_int cb_get_program_info(void *k, cl_uint p, size_t sz, void *v, size_t *r)
{
	(void)k; (void)p; (void)sz; (void)v; (void)r;
	return CL_INVALID_VALUE;
}

static void *test_dlopen(const char *name, int flags)
{
	(void)flags;
	if (name && strstr(name, "libCB.so"))
		return &mock_cb_handle;
	return NULL;
}

static void *test_dlsym(void *handle, const char *sym)
{
	if (handle != &mock_cb_handle || !sym)
		return NULL;
	if (strcmp(sym, "cb_create_program_with_binary") == 0)
		return (void *)cb_create_program_with_binary;
	if (strcmp(sym, "cb_create_kernel") == 0) return (void *)cb_create_kernel;
	if (strcmp(sym, "cb_create_buffer") == 0) return (void *)cb_create_buffer;
	if (strcmp(sym, "cb_enqueue_nd_range_kernel") == 0)
		return (void *)cb_enqueue_nd_range_kernel;
	if (strcmp(sym, "cb_get_context_info") == 0) return (void *)cb_get_context_info;
	if (strcmp(sym, "cb_release_context") == 0) return (void *)cb_release_context;
	if (strcmp(sym, "cb_release_kernel") == 0) return (void *)cb_release_kernel;
	if (strcmp(sym, "cb_release_program") == 0) return (void *)cb_release_program;
	if (strcmp(sym, "cb_get_kernel_info") == 0) return (void *)cb_get_kernel_info;
	if (strcmp(sym, "cb_get_program_info") == 0) return (void *)cb_get_program_info;
	return NULL;
}

static uint32_t enc(uint32_t key, int val)
{
	return ((uint32_t)val + (key & 0xffu)) ^ key;
}

static void set_i32(void *k, cl_uint idx, uint32_t key, int val)
{
	uint32_t raw = enc(key, val);
	assert(clSetKernelArg(k, idx, 4, &raw) == CL_SUCCESS);
}

static void set_f32(void *k, cl_uint idx, float val)
{
	assert(clSetKernelArg(k, idx, 4, &val) == CL_SUCCESS);
}

int main(void)
{
	/* 1. Verify SHA-256 against NIST "abc" test vector. */
	static const uint8_t abc_sha256[32] = {
		0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
		0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
		0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
		0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
	};
	uint8_t digest[32];
	sha256_compute((const uint8_t *)"abc", 3, digest);
	assert(memcmp(digest, abc_sha256, 32) == 0);

	/* 2. Non-MFSR binaries must pass straight through to libCB.so. */
	const uint8_t other_bin[16] = { 1, 2, 3, 4 };
	const size_t other_len = sizeof(other_bin);
	const uint8_t *other_ptrs[1] = { other_bin };
	cl_int err = 0;
	void *p_other = clCreateProgramWithBinary(&mock_ctx_a, 1, NULL, &other_len,
						  other_ptrs, NULL, &err);
	assert(p_other == &mock_prog_other && err == CL_SUCCESS);
	assert(!is_mfsr_ctx_locked(&mock_ctx_a));
	void *k_other = clCreateKernel(p_other, "__AUTO_NAME_9__", &err);
	void *b_other = clCreateBuffer(&mock_ctx_a, 1, 1024, NULL, &err);
	assert(b_other == (void *)(uintptr_t)0xdead0001u && cb_buf_calls == 1);
	size_t gws[2] = { 16, 16 };
	assert(clEnqueueNDRangeKernel(NULL, k_other, 2, NULL, gws, NULL, 0, NULL, NULL) == CL_SUCCESS);
	assert(cb_ndrange_calls == 1);

	/* 3. Register MFSR context + both programs and exercise full CPU Y pipeline. */
	mark_mfsr_ctx_locked(&mock_ctx_b);
	g_progs[0].handle = &mock_prog0;
	g_progs[0].ctx = &mock_ctx_b;
	g_progs[0].prog_id = 0;
	g_progs[1].handle = &mock_prog1;
	g_progs[1].ctx = &mock_ctx_b;
	g_progs[1].prog_id = 1;

	/* Context refcount guard: refcount > 1 must keep MFSR context active. */
	mock_ctx_refcount = 2;
	assert(clReleaseContext(&mock_ctx_b) == CL_SUCCESS);
	assert(is_mfsr_ctx_locked(&mock_ctx_b));

	/* Allocate SVM buffers (64x48 -> padded 80x64) and test P0[5] pad copy + P0[0] denoise. */
	uint16_t *svm_in = (uint16_t *)clSVMAlloc(&mock_ctx_b, 0, 64 * 48 * 2, 64);
	uint16_t *svm_pad = (uint16_t *)clSVMAlloc(&mock_ctx_b, 0, 80 * 64 * 2, 64);
	uint16_t *svm_den = (uint16_t *)clSVMAlloc(&mock_ctx_b, 0, 80 * 64 * 2, 64);
	uint8_t *svm_map = (uint8_t *)clSVMAlloc(&mock_ctx_b, 0, 10 * 8, 64);
	assert(svm_in && svm_pad && svm_den && svm_map);
	for (int i = 0; i < 64 * 48; i++)
		svm_in[i] = 766;
	memset(svm_map, 128, 10 * 8);

	void *k_pad = clCreateKernel(&mock_prog0, "__AUTO_NAME_5__", &err);
	assert(clSetKernelArgSVMPointer(k_pad, 0, svm_in) == CL_SUCCESS);
	set_i32(k_pad, 1, MFSR_KEY0, 64);
	assert(clSetKernelArgSVMPointer(k_pad, 2, svm_pad) == CL_SUCCESS);
	set_i32(k_pad, 3, MFSR_KEY0, 80);
	set_i32(k_pad, 4, MFSR_KEY0, 80);
	set_i32(k_pad, 5, MFSR_KEY0, 64);
	assert(clEnqueueNDRangeKernel(NULL, k_pad, 2, NULL, gws, NULL, 0, NULL, NULL) == CL_SUCCESS);
	assert(cb_ndrange_calls == 1); /* Handled on CPU, not stub GPU. */
	assert(svm_pad[0] == 766 && svm_pad[80 * 64 - 1] == 766);

	void *k_den = clCreateKernel(&mock_prog0, "__AUTO_NAME_0__", &err);
	assert(clSetKernelArgSVMPointer(k_den, 0, svm_pad) == CL_SUCCESS);
	set_i32(k_den, 1, MFSR_KEY0, 0);
	assert(clSetKernelArgSVMPointer(k_den, 2, svm_den) == CL_SUCCESS);
	set_i32(k_den, 3, MFSR_KEY0, 0);
	set_i32(k_den, 4, MFSR_KEY0, 80);
	set_i32(k_den, 5, MFSR_KEY0, 64);
	set_i32(k_den, 6, MFSR_KEY0, 80);
	set_i32(k_den, 7, MFSR_KEY0, 80);
	set_i32(k_den, 8, MFSR_KEY0, 48);
	assert(clSetKernelArgSVMPointer(k_den, 10, svm_map) == CL_SUCCESS);
	set_i32(k_den, 11, MFSR_KEY0, 10);
	set_i32(k_den, 12, MFSR_KEY0, 8);
	set_i32(k_den, 13, MFSR_KEY0, 10);
	assert(clEnqueueNDRangeKernel(NULL, k_den, 2, NULL, gws, NULL, 0, NULL, NULL) == CL_SUCCESS);
	assert(svm_den[80 * 32 + 40] == 766);

	/* Test clEnqueueWriteBufferRect (unpad 64x48 from 80x64) -> P1[9] 10-bit upscale -> readback. */
	void *b_crop = clCreateBuffer(&mock_ctx_b, 1, 64 * 48 * 2, NULL, &err);
	void *b_out10 = clCreateBuffer(&mock_ctx_b, 1, 128 * 96 * 2, NULL, &err);
	void *b_out8 = clCreateBuffer(&mock_ctx_b, 1, 128 * 96, NULL, &err);
	assert(b_crop && b_out10 && b_out8 && cb_buf_calls == 1);

	const size_t origin0[3] = { 0, 0, 0 };
	const size_t region[3] = { 64 * 2, 48, 1 };
	assert(clEnqueueWriteBufferRect(NULL, b_crop, 1, origin0, origin0, region,
					64 * 2, 0, 80 * 2, 0, svm_den + 8 * 80 + 8,
					0, NULL, NULL) == CL_SUCCESS);

	void *k_up10 = clCreateKernel(&mock_prog1, "__AUTO_NAME_9__", &err);
	assert(clSetKernelArg(k_up10, 0, sizeof(void *), &b_crop) == CL_SUCCESS);
	set_i32(k_up10, 1, MFSR_KEY1, 64);
	set_i32(k_up10, 2, MFSR_KEY1, 64);
	set_i32(k_up10, 3, MFSR_KEY1, 48);
	assert(clSetKernelArg(k_up10, 4, sizeof(void *), &b_out10) == CL_SUCCESS);
	set_i32(k_up10, 5, MFSR_KEY1, 128);
	set_i32(k_up10, 6, MFSR_KEY1, 128);
	set_i32(k_up10, 7, MFSR_KEY1, 96);
	set_f32(k_up10, 8, 0.5f);
	set_f32(k_up10, 9, 0.5f);
	assert(clEnqueueNDRangeKernel(NULL, k_up10, 2, NULL, gws, NULL, 0, NULL, NULL) == CL_SUCCESS);

	uint16_t out10[128 * 96];
	assert(clEnqueueReadBuffer(NULL, b_out10, 1, 0, sizeof(out10), out10, 0, NULL, NULL) == CL_SUCCESS);
	/* P1[9] outputs unshifted 10-bit 0..1023; ArcSoft performs <<6 to P010 on CPU. */
	assert(out10[0] == 766 && out10[128 * 48 + 64] == 766 && out10[128 * 96 - 1] == 766);

	/* Also verify P1[7] NV12 8-bit upscale output. */
	void *k_up8 = clCreateKernel(&mock_prog1, "__AUTO_NAME_7__", &err);
	assert(clSetKernelArg(k_up8, 0, sizeof(void *), &b_crop) == CL_SUCCESS);
	set_i32(k_up8, 1, MFSR_KEY1, 64);
	set_i32(k_up8, 2, MFSR_KEY1, 64);
	set_i32(k_up8, 3, MFSR_KEY1, 48);
	assert(clSetKernelArg(k_up8, 4, sizeof(void *), &b_out8) == CL_SUCCESS);
	set_i32(k_up8, 5, MFSR_KEY1, 128);
	set_i32(k_up8, 6, MFSR_KEY1, 128);
	set_i32(k_up8, 7, MFSR_KEY1, 96);
	set_f32(k_up8, 8, 0.5f);
	set_f32(k_up8, 9, 0.5f);
	assert(clEnqueueNDRangeKernel(NULL, k_up8, 2, NULL, gws, NULL, 0, NULL, NULL) == CL_SUCCESS);

	uint8_t out8[128 * 96];
	assert(clEnqueueReadBuffer(NULL, b_out8, 1, 0, sizeof(out8), out8, 0, NULL, NULL) == CL_SUCCESS);
	assert(out8[0] == 192 && out8[128 * 48 + 64] == 192);

	/* Final context release unmarks MFSR context cleanly. */
	assert(clReleaseMemObject(b_crop) == CL_SUCCESS);
	assert(clReleaseMemObject(b_out10) == CL_SUCCESS);
	assert(clReleaseMemObject(b_out8) == CL_SUCCESS);
	clSVMFree(&mock_ctx_b, svm_in);
	clSVMFree(&mock_ctx_b, svm_pad);
	clSVMFree(&mock_ctx_b, svm_den);
	clSVMFree(&mock_ctx_b, svm_map);
	assert(clReleaseKernel(k_pad) == CL_SUCCESS);
	assert(clReleaseKernel(k_den) == CL_SUCCESS);
	assert(clReleaseKernel(k_up10) == CL_SUCCESS);
	assert(clReleaseKernel(k_up8) == CL_SUCCESS);
	assert(clReleaseProgram(&mock_prog0) == CL_SUCCESS);
	assert(clReleaseProgram(&mock_prog1) == CL_SUCCESS);
	mock_ctx_refcount = 1;
	assert(clReleaseContext(&mock_ctx_b) == CL_SUCCESS);
	assert(!is_mfsr_ctx_locked(&mock_ctx_b));
	return 0;
}
