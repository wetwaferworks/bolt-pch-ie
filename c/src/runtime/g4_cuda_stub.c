/* Bolt PCHIE (C port) - the CUDA device operations in a C-only build: none. Every entry point reports that
 * this build has no CUDA (make CUDA=1 builds accel/cuda/pchie_g4_cuda.cu instead). Zero CUDA dependency.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/g4_cuda_ops.h"
#include "pchie_c/gemma4.h"
#include <stdio.h>

#define NO_CUDA 1 /* any nonzero code */

int pchie_cu_built(void) {
    return 0;
}
int pchie_cu_query(char *name, size_t name_cap, size_t *free_bytes, size_t *total_bytes, int *sm, char *err, size_t err_cap) {
    (void)name_cap;
    if (name) name[0] = 0;
    *free_bytes = *total_bytes = 0;
    *sm = 0;
    snprintf(err, err_cap, "this build has no CUDA backend (rebuild with make CUDA=1)");
    return NO_CUDA;
}
int pchie_cu_malloc(void **p, size_t bytes) {
    (void)bytes;
    *p = NULL;
    return NO_CUDA;
}
void pchie_cu_free(void *p) {
    (void)p;
}
int pchie_cu_h2d(void *dst, const void *src, size_t bytes) {
    (void)dst, (void)src, (void)bytes;
    return NO_CUDA;
}
int pchie_cu_d2h(void *dst, const void *src, size_t bytes) {
    (void)dst, (void)src, (void)bytes;
    return NO_CUDA;
}
int pchie_cu_d2d(void *dst, const void *src, size_t bytes) {
    (void)dst, (void)src, (void)bytes;
    return NO_CUDA;
}
int pchie_cu_sync(void) {
    return NO_CUDA;
}
int pchie_cu_last_error(void) {
    return NO_CUDA;
}
const char *pchie_cu_error_string(int e) {
    (void)e;
    return "this build has no CUDA backend";
}
void pchie_cu_matvec(uint32_t type, const void *W, const float *x, float *y, int rows, int n, int B, void *xq) {
    (void)type, (void)W, (void)x, (void)y, (void)rows, (void)n, (void)B, (void)xq;
}
void pchie_cu_rmsnorm(const float *x, const float *w, float *y, int n, int segs, float eps) {
    (void)x, (void)w, (void)y, (void)n, (void)segs, (void)eps;
}
void pchie_cu_rope(float *v, const float *cs, int heads, int hd, int half, int B) {
    (void)v, (void)cs, (void)heads, (void)hd, (void)half, (void)B;
}
void pchie_cu_kv_store(float *arena, size_t koff, size_t voff, const float *k, const float *v, int n) {
    (void)arena, (void)koff, (void)voff, (void)k, (void)v, (void)n;
}
void pchie_cu_attention(const float *q, const float *arena, const int32_t *pages, int pt_stride, size_t page_floats, int slot,
                        int hkv, int hd, int group, int HQ, int B, const uint32_t *j0s, const uint32_t *ts, float *scores,
                        int max_ctx, float *out) {
    (void)q, (void)arena, (void)pages, (void)pt_stride, (void)page_floats, (void)slot, (void)hkv, (void)hd, (void)group;
    (void)HQ, (void)B, (void)j0s, (void)ts, (void)scores, (void)max_ctx, (void)out;
}
void pchie_cu_add(float *x, const float *d, int n) {
    (void)x, (void)d, (void)n;
}
void pchie_cu_add_scale(float *x, const float *d, float s, int n) {
    (void)x, (void)d, (void)s, (void)n;
}
void pchie_cu_scale(float *x, float s, int n) {
    (void)x, (void)s, (void)n;
}
void pchie_cu_geglu(float *g, const float *up, int n) {
    (void)g, (void)up, (void)n;
}
void pchie_cu_gelu_mul(float *g, const float *ple, int l, int NL, int P, int B) {
    (void)g, (void)ple, (void)l, (void)NL, (void)P, (void)B;
}
void pchie_cu_ple_combine(float *p, const float *c, float ple_scale, float comb, int n) {
    (void)p, (void)c, (void)ple_scale, (void)comb, (void)n;
}
bool pchie_g4_cuda_open(pchie_g4_backend *b, pchie_g4_model *m, const pchie_g4_backend_options *o, pchie_err *err) {
    (void)b, (void)m, (void)o;
    pchie_err_set(err, "this build has no CUDA backend (rebuild with make CUDA=1)");
    return false;
}
