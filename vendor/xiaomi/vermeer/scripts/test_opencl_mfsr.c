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
#define access test_access
#define dlopen test_dlopen
#define dlsym test_dlsym
#define dladdr test_dladdr
#define RTLD_NOW 2
#define RTLD_DEFAULT ((void *)0)

struct dl_info;
static int test_access(const char *path, int mode);
static void *test_dlopen(const char *name, int flags);
static void *test_dlsym(void *handle, const char *sym);
static int test_dladdr(const void *addr, struct dl_info *info);

#include "../hal/camera/opencl_mfsr.c"

#undef pthread_mutex_t
#undef pthread_t
#undef pthread_mutex_lock
#undef pthread_mutex_unlock
#undef pthread_create
#undef pthread_join
#undef access
#undef dlopen
#undef dlsym
#undef dladdr

static pthread_mutex_t host_loader = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t host_tracking = PTHREAD_MUTEX_INITIALIZER;

static pthread_mutex_t *host_mutex(mfsr_fake_mutex_t *m)
{
	assert(m == &g_lock || m == &g_loader_lock);
	return m == &g_lock ? &host_tracking : &host_loader;
}

int mfsr_fake_mutex_lock(mfsr_fake_mutex_t *m)
{
	return pthread_mutex_lock(host_mutex(m));
}

int mfsr_fake_mutex_unlock(mfsr_fake_mutex_t *m)
{
	return pthread_mutex_unlock(host_mutex(m));
}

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
static int cb_device_ids_calls;
static int cb_ctx_type_calls;
static int mock_kgsl_present;
static const char *mock_caller_fname;
static int mock_dladdr_ok = 1;
static cl_uint mock_ctx_refcount = 1;
static int mock_ctx_a, mock_ctx_b;
static int mock_prog_other, mock_prog0, mock_prog1;
static int mock_k_slots[32];
static int mock_k_next;
static int mock_cb_handle;
static int omit_unlock;
static pthread_mutex_t driver_lock = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local int held;

static void mock_lock(const char *file, const char *name, int line)
{
	assert(file && name && line > 0 && !held);
	assert(pthread_mutex_lock(&driver_lock) == 0);
	held = 1;
}

static void mock_unlock(void)
{
	assert(held);
	held = 0;
	assert(pthread_mutex_unlock(&driver_lock) == 0);
}

/* Simulate libCB dropping the caller's lock during slow operations. */
static void driver_yield(void)
{
	mock_unlock();
	mock_lock(__FILE__, __func__, __LINE__);
}

static cl_int mock_release_mem(void *mem)
{
	assert(mem == &mock_cb_handle);
	driver_yield();
	return CL_SUCCESS;
}

static cl_int mock_set_arg(void *k, cl_uint index, size_t size, const void *value)
{
	(void)k; (void)index; (void)size; (void)value;
	assert(!held);
	return CL_SUCCESS;
}

static void *switch_modes(void *unused)
{
	(void)unused;
	for (int i = 0; i < 500; i++) {
		cl_int err;
		assert(clCreateContext(NULL, 0, NULL, NULL, NULL, &err) == &mock_ctx_a);
		assert(err == CL_SUCCESS && !held);
		assert(clReleaseMemObject(&mock_cb_handle) == CL_SUCCESS && !held);
	}
	return NULL;
}

static int omit_source;
static cl_int *expected_status;

static void *mock_create_source(void *ctx, cl_uint count, const char **strings,
				const size_t *lengths, cl_uint extra_count,
				const void *extra, cl_int *status)
{
	assert(held && ctx == &mock_ctx_a);
	assert(!extra_count && !extra && status == expected_status);
	assert(count == 2 && !strcmp(strings[0], "abc") && !strcmp(strings[1], "def"));
	if (lengths)
		assert(lengths[0] == 3 && lengths[1] == 3);
	if (status)
		*status = lengths ? CL_SUCCESS : CL_INVALID_VALUE;
	return lengths ? &mock_prog_other : NULL;
}

static void test_create_source(void)
{
	const char *strings[] = { "abc", "def" };
	const size_t lengths[] = { 3, 3 };
	cl_int status = 42;
	expected_status = &status;
	omit_source = 1;
	assert(!clCreateProgramWithSource(&mock_ctx_a, 2, strings, lengths, &status));
	assert(status == CL_INVALID_OPERATION && !held);
	omit_source = 0;
	g_progs[0] = (struct mfsr_prog){ &mock_prog_other, &mock_ctx_b, 1 };
	assert(!clCreateProgramWithSource(&mock_ctx_a, 2, strings, NULL, &status));
	assert(status == CL_INVALID_VALUE && !held);
	assert(find_prog_id_locked(&mock_prog_other) == 1);
	assert(clCreateProgramWithSource(&mock_ctx_a, 2, strings, lengths, &status)
	       == &mock_prog_other);
	assert(status == CL_SUCCESS && !held);
	assert(find_prog_id_locked(&mock_prog_other) == -1);
	expected_status = NULL;
	assert(clCreateProgramWithSource(&mock_ctx_a, 2, strings, lengths, NULL)
	       == &mock_prog_other);
	assert(!held && !is_mfsr_ctx_locked(&mock_ctx_a));
}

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

static int dependency, completion, queue, wait_error, marker_error;

static cl_int mock_wait(cl_uint n, void *const *events)
{
	assert(held);
	assert(n == 1 && (events[0] == &dependency || events[0] == &completion));
	return wait_error;
}

static cl_int mock_marker(void *q, void **event)
{
	assert(held && q == &queue);
	if (marker_error)
		return marker_error;
	*event = &completion;
	return CL_SUCCESS;
}

static void *mock_create_context(const intptr_t *props, cl_uint n, void *const *devices,
				 context_notify_t notify, void *data, cl_int *err)
{
	driver_yield();
	(void)props; (void)n; (void)devices; (void)notify; (void)data;
	*err = CL_SUCCESS;
	return &mock_ctx_a;
}

static int test_access(const char *path, int mode)
{
	assert(path && strcmp(path, "/dev/kgsl-3d0") == 0 && mode == F_OK);
	return mock_kgsl_present ? 0 : -1;
}

static int test_dladdr(const void *addr, struct dl_info *info)
{
	assert(addr && info);
	if (!mock_dladdr_ok)
		return 0;
	info->dli_fname = mock_caller_fname;
	return 1;
}

static cl_int mock_get_device_ids(void *platform, cl_device_type type,
				  cl_uint num_entries, void **devices, cl_uint *num_devices)
{
	(void)platform; (void)type; (void)num_entries; (void)devices;
	assert(held);
	cb_device_ids_calls++;
	if (num_devices)
		*num_devices = 1;
	return CL_SUCCESS;
}

static void *mock_create_context_from_type(const intptr_t *props, cl_device_type type,
					   context_notify_t notify, void *data, cl_int *err)
{
	(void)props; (void)type; (void)notify; (void)data;
	assert(held);
	cb_ctx_type_calls++;
	if (err)
		*err = CL_SUCCESS;
	return &mock_ctx_a;
}

static void *test_dlsym(void *handle, const char *sym)
{
	if (handle != &mock_cb_handle || !sym)
		return NULL;
	assert(!held);
	if (strcmp(sym, "cb_common_lock_global_mutex") == 0) return (void *)mock_lock;
	if (strcmp(sym, "cb_common_unlock_global_mutex") == 0)
		return omit_unlock ? NULL : (void *)mock_unlock;
	if (strcmp(sym, "cb_get_device_ids") == 0) return (void *)mock_get_device_ids;
	if (strcmp(sym, "cb_create_context_from_type") == 0)
		return (void *)mock_create_context_from_type;
	if (strcmp(sym, "cb_release_mem_object") == 0) return (void *)mock_release_mem;
	if (strcmp(sym, "cb_set_kernel_arg") == 0) return (void *)mock_set_arg;
	if (strcmp(sym, "cb_create_context") == 0) return (void *)mock_create_context;
	if (strcmp(sym, "cb_wait_for_events") == 0) return (void *)mock_wait;
	if (strcmp(sym, "cb_enqueue_marker") == 0) return (void *)mock_marker;
	if (strcmp(sym, "cb_create_program_with_source") == 0)
		return omit_source ? NULL : (void *)mock_create_source;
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
	omit_unlock = 1;
	assert(!clCreateContext(NULL, 0, NULL, NULL, NULL, &err));
	assert(err == CL_INVALID_OPERATION && !g_cb_handle);
	omit_unlock = 0;
	pthread_t thread;
	assert(pthread_create(&thread, NULL, switch_modes, NULL) == 0);
	switch_modes(NULL);
	assert(pthread_join(thread, NULL) == 0);
	assert(!pthread_mutex_trylock(&driver_lock));
	assert(!pthread_mutex_unlock(&driver_lock));

	test_create_source();

	/* Stub-GPU hiding: only verified mialgo_engine / alAI_Seg_CFR callers
	 * receive CL_DEVICE_NOT_FOUND when /dev/kgsl-3d0 is absent. */
	static const char *const hidden_callers[] = {
		"/odm/lib64/libmi_supernight_raw.so",
		"/odm/lib64/libmialgo_ellc.so",
		"/odm/lib64/libmialgo_aisn.so",
		"/odm/lib64/libmialgo_ie_capture.so",
		"/odm/lib64/libalAI_Seg_CFR.so",
		"libmi_supernight_raw.so",
	};
	static const char *const passthrough_callers[] = {
		"/odm/lib64/libarcsoft_mf_superresolution.so",
		"/odm/lib64/libmiai_deblur.so",
		"/odm/lib64/camera/components/com.qti.stats.awb.so",
		"/odm/lib64/librawnrv2_shared.so",
		"/odm/lib64/foo_libmi_supernight_raw.so",
		NULL,
	};
	cl_uint num_dev = 99;
	mock_kgsl_present = 1;
	mock_caller_fname = hidden_callers[0];
	assert(clGetDeviceIDs(NULL, 4, 0, NULL, &num_dev) == CL_SUCCESS && num_dev == 1);
	assert(clCreateContextFromType(NULL, 4, NULL, NULL, &err) == &mock_ctx_a && err == CL_SUCCESS);
	assert(cb_device_ids_calls == 1 && cb_ctx_type_calls == 1);

	mock_kgsl_present = 0;
	for (size_t i = 0; i < sizeof(hidden_callers) / sizeof(hidden_callers[0]); i++) {
		mock_caller_fname = hidden_callers[i];
		num_dev = 99;
		err = 99;
		assert(clGetDeviceIDs(NULL, 4, 0, NULL, &num_dev) == CL_DEVICE_NOT_FOUND && num_dev == 0);
		assert(clGetDeviceIDs(NULL, 0xffffffffu, 0, NULL, NULL) == CL_DEVICE_NOT_FOUND);
		assert(clCreateContextFromType(NULL, 4, NULL, NULL, &err) == NULL && err == CL_DEVICE_NOT_FOUND);
		assert(clCreateContextFromType(NULL, 2, NULL, NULL, NULL) == NULL);
		assert(cb_device_ids_calls == 1 && cb_ctx_type_calls == 1 && !held);
	}
	mock_dladdr_ok = 0;
	mock_caller_fname = hidden_callers[0];
	num_dev = 99;
	assert(clGetDeviceIDs(NULL, 4, 0, NULL, &num_dev) == CL_SUCCESS && num_dev == 1);
	mock_dladdr_ok = 1;
	for (size_t i = 0; i < sizeof(passthrough_callers) / sizeof(passthrough_callers[0]); i++) {
		int before_dev = cb_device_ids_calls;
		int before_ctx = cb_ctx_type_calls;
		mock_caller_fname = passthrough_callers[i];
		num_dev = 99;
		assert(clGetDeviceIDs(NULL, 4, 0, NULL, &num_dev) == CL_SUCCESS && num_dev == 1);
		assert(clCreateContextFromType(NULL, 4, NULL, NULL, &err) == &mock_ctx_a && err == CL_SUCCESS);
		assert(cb_device_ids_calls == before_dev + 1 && cb_ctx_type_calls == before_ctx + 1);
	}
	mock_caller_fname = NULL;

	/* Reuse addresses after a mode switch with outstanding internal refs. */
	mark_mfsr_ctx_locked(&mock_ctx_a);
	g_progs[0] = (struct mfsr_prog){ &mock_prog0, &mock_ctx_a, 0 };
	assert(clCreateContext(NULL, 0, NULL, NULL, NULL, &err) == &mock_ctx_a);
	assert(!is_mfsr_ctx_locked(&mock_ctx_a));
	assert(find_prog_id_locked(&mock_prog0) == -1);
	g_progs[0] = (struct mfsr_prog){ &mock_prog_other, &mock_ctx_b, 0 };
	g_kernels[0].handle = &mock_k_slots[0];
	void *p_other = clCreateProgramWithBinary(&mock_ctx_a, 1, NULL, &other_len,
						  other_ptrs, NULL, &err);
	assert(p_other == &mock_prog_other && err == CL_SUCCESS);
	assert(!is_mfsr_ctx_locked(&mock_ctx_a));
	assert(find_prog_id_locked(p_other) == -1);
	void *k_other = clCreateKernel(p_other, "__AUTO_NAME_9__", &err);
	assert(clSetKernelArg(k_other, 0, 0, NULL) == CL_SUCCESS);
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
	void *input = &dependency, *done = NULL;
	svm_pad[0] = 0;
	wait_error = -14;
	assert(clEnqueueNDRangeKernel(&queue, k_pad, 2, NULL, gws, NULL, 1, &input, &done) == -14);
	assert(!done && !svm_pad[0]);
	wait_error = 0;
	assert(clEnqueueNDRangeKernel(&queue, k_pad, 2, NULL, gws, NULL, 1, &input, &done) == CL_SUCCESS);
	assert(done == &completion && clWaitForEvents(1, &done) == CL_SUCCESS);
	assert(clEnqueueSVMUnmap(&queue, svm_pad, 1, NULL, NULL) == CL_INVALID_EVENT_WAIT_LIST);
	marker_error = -5;
	assert(clEnqueueSVMUnmap(&queue, svm_pad, 1, &done, &input) == -5);
	marker_error = 0;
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
	assert(!is_mfsr_ctx_locked(&mock_ctx_b) && !held);
	return 0;
}
