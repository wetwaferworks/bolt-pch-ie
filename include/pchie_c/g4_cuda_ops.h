/* Bolt PCHIE (C port) - the device operations of the optional CUDA backend, as plain C functions.
 * accel/cuda/pchie_g4_cuda.cu implements them (CUDA C, extern "C", no classes/templates/STL);
 * src/runtime/g4_cuda_stub.c implements them for a C-only build (every call reports that this build has no
 * CUDA). accel/cuda/g4_cuda_backend.c is the backend itself, in C, and calls only these functions.
 * Every kernel mirrors one CPU routine op for op (see the .cu file).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation (pchie_cuda.cu): Cortana. */
#ifndef PCHIE_C_G4_CUDA_OPS_H
#define PCHIE_C_G4_CUDA_OPS_H
#define PCHIE_G4_CUDA_MIN_CAP 64
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C"
{
#endif

#define PCHIE_CU_MV_MAX_BLOCKS 128 /* the matvec kernels' shared partial-sum array (kCudaMvMaxBlocks) */

	/* 1 in the CUDA build, 0 in the stub. */
	int pchie_cu_built(void);
	/* Device 0: 0 on success, else a message in err. */
	int pchie_cu_query(
		char *name, size_t name_cap, size_t *free_bytes, size_t *total_bytes, int *sm, char *err, size_t err_cap);
	/* 0 on success, else a CUDA error code (pchie_cu_error_string names it). */
	int pchie_cu_malloc(void **p, size_t bytes);
	void pchie_cu_free(void *p);
	int pchie_cu_h2d(void *dst, const void *src, size_t bytes);
	int pchie_cu_d2h(void *dst, const void *src, size_t bytes);
	int pchie_cu_d2d(void *dst, const void *src, size_t bytes);
	int pchie_cu_sync(void);
	int pchie_cu_last_error(void); /* cudaGetLastError (clears it) */
	const char *pchie_cu_error_string(int e);

	/* Kernel launches (asynchronous; errors surface through pchie_cu_last_error). Shapes as in the CPU path.
	 * matvec: type 8 / 12 / 14 / 30, W rows x n, x is B x n, y is B x rows, xq is device scratch. */
	void pchie_cu_matvec(uint32_t type, const void *W, const float *x, float *y, int rows, int n, int B, void *xq);
	void pchie_cu_rmsnorm(const float *x, const float *w, float *y, int n, int segs, float eps);
	void pchie_cu_rope(float *v, const float *cs, int heads, int hd, int half, int B);
	void pchie_cu_kv_store(float *arena, size_t koff, size_t voff, const float *k, const float *v, int n);
	void pchie_cu_attention(const float *q,
							const float *arena,
							const int32_t *pages,
							int pt_stride,
							size_t page_floats,
							int slot,
							int hkv,
							int hd,
							int group,
							int HQ,
							int B,
							const uint32_t *j0s,
							const uint32_t *ts,
							float *scores,
							int max_ctx,
							float *out);
	void pchie_cu_add(float *x, const float *d, int n);
	void pchie_cu_add_scale(float *x, const float *d, float s, int n);
	void pchie_cu_scale(float *x, float s, int n);
	void pchie_cu_geglu(float *g, const float *up, int n);
	void pchie_cu_gelu_mul(float *g, const float *ple, int l, int NL, int P, int B);
	void pchie_cu_ple_combine(float *p, const float *c, float ple_scale, float comb, int n);

#ifdef __cplusplus
}
#endif
#endif
