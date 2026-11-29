/* Bolt PCHIE (C port) - CUDA kernels of the optional Gemma 4 GPU backend. Port of src/pchie_cuda.cu.
 * CUDA C subset: extern "C" entry points, plain structs and pointers; no classes, templates, references,
 * lambdas, namespaces, exceptions or STL. Build with -fmad=false -prec-div=true -prec-sqrt=true -ftz=false.
 * Each kernel names the CPU routine it mirrors; the per-element formulas come from the same header the C
 * backend uses (pchie_c/g4_kernels.h), so the two cannot drift apart.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#include "pchie_c/g4_cuda_ops.h"
#include "pchie_c/g4_kernels.h"
#include <cuda_runtime.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MV_WARPS 4
#define MV_MAXNB PCHIE_CU_MV_MAX_BLOCKS

/* ------------------------------------------------------------------ device management */
extern "C" int pchie_cu_built(void) {
    return 1;
}
extern "C" int pchie_cu_query(char *name, size_t name_cap, size_t *free_bytes, size_t *total_bytes, int *sm, char *err,
                              size_t err_cap) {
    int n = 0;
    if (cudaGetDeviceCount(&n) != cudaSuccess || n == 0) {
        snprintf(err, err_cap, "no CUDA device");
        return 1;
    }
    cudaDeviceProp p;
    cudaError_t e = cudaGetDeviceProperties(&p, 0);
    if (e != cudaSuccess) {
        snprintf(err, err_cap, "cudaGetDeviceProperties failed: %s", cudaGetErrorString(e));
        return 1;
    }
    snprintf(name, name_cap, "%s", p.name);
    *sm = p.major * 10 + p.minor;
    e = cudaMemGetInfo(free_bytes, total_bytes);
    if (e != cudaSuccess) {
        snprintf(err, err_cap, "cudaMemGetInfo failed: %s", cudaGetErrorString(e));
        return 1;
    }
    return 0;
}
extern "C" int pchie_cu_malloc(void **p, size_t bytes) {
    return (int)cudaMalloc(p, bytes);
}
extern "C" void pchie_cu_free(void *p) {
    cudaFree(p);
}
extern "C" int pchie_cu_h2d(void *dst, const void *src, size_t bytes) {
    return (int)cudaMemcpy(dst, src, bytes, cudaMemcpyHostToDevice);
}
extern "C" int pchie_cu_d2h(void *dst, const void *src, size_t bytes) {
    return (int)cudaMemcpy(dst, src, bytes, cudaMemcpyDeviceToHost);
}
extern "C" int pchie_cu_d2d(void *dst, const void *src, size_t bytes) {
    return (int)cudaMemcpy(dst, src, bytes, cudaMemcpyDeviceToDevice);
}
extern "C" int pchie_cu_sync(void) {
    return (int)cudaDeviceSynchronize();
}
extern "C" int pchie_cu_last_error(void) {
    return (int)cudaGetLastError();
}
extern "C" const char *pchie_cu_error_string(int e) {
    return cudaGetErrorString((cudaError_t)e);
}

/* ------------------------------------------------------------------ kernels */
/* mirrors quantize_row_q8_K_deterministic (one thread per super-block) */
__global__ void k_quant_q8k(const float *x, pchie_block_q8_k *q, int nb) {
    const int b = blockIdx.x * blockDim.x + threadIdx.x;
    if (b >= nb) return;
    pchie_quant_q8_k_block(x + (size_t)b * PCHIE_QK_K, &q[b]);
}

/* mirrors quantize_row_q8_0_deterministic (one thread per 32-block). As in the C++ kernel, the block maximum
 * is taken with fmaxf (the CPU's std::max differs only for a NaN input). */
__global__ void k_quant_q8_0(const float *x, pchie_block_q8_0 *q, int nb) {
    const int b = blockIdx.x * blockDim.x + threadIdx.x;
    if (b >= nb) return;
    const float *s = x + (size_t)b * 32;
    float amax = 0.0f;
    for (int i = 0; i < 32; ++i) amax = fmaxf(amax, fabsf(s[i]));
    const float d = amax / 127.0f;
    const float id = (amax != 0.0f) ? 127.0f / amax : 0.0f;
    q[b].d_fp32 = d;
    for (int i = 0; i < 32; ++i) {
        int32_t v = pchie_round_half_even(s[i] * id);
        v = v < -127 ? -127 : (v > 127 ? 127 : v);
        q[b].qs[i] = (int8_t)v;
    }
}

__device__ __forceinline__ int32_t warp8_sum(int32_t v) { /* exact integer sum over 8-lane groups */
    v += __shfl_xor_sync(0xffffffffu, v, 1);
    v += __shfl_xor_sync(0xffffffffu, v, 2);
    v += __shfl_xor_sync(0xffffffffu, v, 4);
    return v;
}

/* mirrors dot_q4_K_q8_K: integer parts split over 8 lanes (exact), float combine sequential in lane 0 */
__global__ void k_mv_q4k(const pchie_block_q4_k *W, const pchie_block_q8_k *X0, float *y0, int rows, int nb, int B) {
    __shared__ float sb[MV_WARPS][MV_MAXNB];
    const int warp = threadIdx.x / 32, lane = threadIdx.x % 32;
    const int row = blockIdx.x * MV_WARPS + warp;
    if (row >= rows) return;
    const pchie_block_q4_k *w = W + (size_t)row * nb;
    const int s = lane % 8;
    for (int bt = 0; bt < B; ++bt) { /* same weights, one activation row per branch */
        const pchie_block_q8_k *X = X0 + (size_t)bt * nb;
        float *y = y0 + (size_t)bt * rows;
        __syncwarp();
        for (int b0 = 0; b0 < nb; b0 += 4) {
            const int b = b0 + lane / 8;
            int32_t isc = 0, imn = 0;
            if (b < nb) pchie_q4k_lane(&w[b], &X[b], s, &isc, &imn);
            isc = warp8_sum(isc);
            imn = warp8_sum(imn);
            if (b < nb && s == 0) sb[warp][b] = pchie_q4k_term(&w[b], &X[b], isc, imn);
        }
        __syncwarp();
        if (lane == 0) {
            float total = 0.0f;
            for (int b = 0; b < nb; ++b) total = total + sb[warp][b];
            y[row] = total;
        }
    }
}

/* mirrors dot_q6_K_q8_K */
__global__ void k_mv_q6k(const pchie_block_q6_k *W, const pchie_block_q8_k *X0, float *y0, int rows, int nb, int B) {
    __shared__ float sb[MV_WARPS][MV_MAXNB];
    const int warp = threadIdx.x / 32, lane = threadIdx.x % 32;
    const int row = blockIdx.x * MV_WARPS + warp;
    if (row >= rows) return;
    const pchie_block_q6_k *w = W + (size_t)row * nb;
    const int s = lane % 8;
    for (int bt = 0; bt < B; ++bt) {
        const pchie_block_q8_k *X = X0 + (size_t)bt * nb;
        float *y = y0 + (size_t)bt * rows;
        __syncwarp();
        for (int b0 = 0; b0 < nb; b0 += 4) {
            const int b = b0 + lane / 8;
            int32_t is = 0;
            if (b < nb) is = pchie_q6k_lane(&w[b], &X[b], s);
            is = warp8_sum(is);
            if (b < nb && s == 0) sb[warp][b] = pchie_q6k_term(&w[b], &X[b], is);
        }
        __syncwarp();
        if (lane == 0) {
            float total = 0.0f;
            for (int b = 0; b < nb; ++b) total = total + sb[warp][b];
            y[row] = total;
        }
    }
}

/* mirrors dot_q8_0_q8_0 (one lane per 32-block) */
__global__ void k_mv_q8_0(const pchie_block_q8_0w *W, const pchie_block_q8_0 *X0, float *y0, int rows, int nb, int B) {
    __shared__ float sb[MV_WARPS][MV_MAXNB];
    const int warp = threadIdx.x / 32, lane = threadIdx.x % 32;
    const int row = blockIdx.x * MV_WARPS + warp;
    if (row >= rows) return;
    const pchie_block_q8_0w *w = W + (size_t)row * nb;
    for (int bt = 0; bt < B; ++bt) {
        const pchie_block_q8_0 *X = X0 + (size_t)bt * nb;
        float *y = y0 + (size_t)bt * rows;
        __syncwarp();
        for (int b = lane; b < nb; b += 32) sb[warp][b] = pchie_q8_0_term(&w[b], &X[b], pchie_q8_0_int(&w[b], &X[b]));
        __syncwarp();
        if (lane == 0) {
            float total = 0.0f;
            for (int b = 0; b < nb; ++b) total = total + sb[warp][b];
            y[row] = total;
        }
    }
}

/* mirrors dot_bf16_f32 (one thread per row, 8 fixed lanes, fixed tree) */
__global__ void k_mv_bf16(const uint16_t *W, const float *x0, float *y0, int rows, int n, int B) {
    const int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= rows * B) return;
    const int r = idx % rows, bt = idx / rows;
    y0[(size_t)bt * rows + r] = pchie_dot_bf16(W + (size_t)r * n, x0 + (size_t)bt * n, n);
}

/* mirrors Gemma4Model::rmsnorm, one block per segment (sequential sum in thread 0) */
__global__ void k_rmsnorm(const float *x, const float *w, float *y, int n, float eps) {
    __shared__ float inv_s;
    const float *xs = x + (size_t)blockIdx.x * n;
    float *ys = y + (size_t)blockIdx.x * n;
    if (threadIdx.x == 0) {
        float ss = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float p = xs[i] * xs[i];
            ss = ss + p;
        }
        const float mean = ss / (float)n;
        inv_s = 1.0f / sqrtf(mean + eps);
    }
    __syncthreads();
    const float inv = inv_s;
    for (int i = threadIdx.x; i < n; i += blockDim.x) ys[i] = w ? (xs[i] * inv) * w[i] : xs[i] * inv;
}

/* mirrors Gemma4Model::rope with the host-built cos/sin table (2048 floats per branch) */
__global__ void k_rope(float *v0, const float *c0, int heads, int hd, int half, int B) {
    const int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= B * heads * half) return;
    const int bt = idx / (heads * half), h = (idx / half) % heads, i = idx % half;
    const float *c = c0 + (size_t)bt * 2048;
    const float *s = c + 512;
    float *x = v0 + (size_t)bt * heads * hd + (size_t)h * hd;
    const float x0 = x[i], x1 = x[i + half];
    const float a = x0 * c[i], b = x1 * s[i], d = x0 * s[i], e = x1 * c[i];
    x[i] = a - b;
    x[i + half] = d + e;
}

__global__ void k_kv_store(float *arena, size_t koff, size_t voff, const float *k, const float *v, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) {
        arena[koff + i] = k[i];
        arena[voff + i] = v[i];
    }
}

/* The K (vsel 0) or V (vsel 1) row of token j of kv head kh (the C++ kernel's base() lambda). */
__device__ __forceinline__ const float *kv_base(const float *arena, const int32_t *pages, size_t page_floats, int slot,
                                                int hkv, int hd, int kh, uint32_t j, int vsel) {
    return arena + (size_t)pages[j / 16] * page_floats + (((size_t)slot * 2 + vsel) * 16 + (j % 16)) * (size_t)hkv * hd +
           (size_t)kh * hd;
}

/* mirrors the attention lambda in Gemma4Model::layer: one block per query head */
__global__ void k_attention(const float *q0, const float *arena, const int32_t *pages0, int pt_stride, size_t page_floats,
                            int slot, int hkv, int hd, int group, const uint32_t *j0s, const uint32_t *ts, float *scores,
                            int max_ctx, float *out0) {
    const int h = blockIdx.x, kh = h / group, bt = blockIdx.y, HQ = gridDim.x;
    const uint32_t j0 = j0s[bt], t = ts[bt];
    const int32_t *pages = pages0 + (size_t)bt * pt_stride;
    const float *qh = q0 + ((size_t)bt * HQ + h) * hd;
    float *out = out0 + (size_t)bt * HQ * hd;
    float *sc = scores + ((size_t)bt * HQ + h) * max_ctx;
    const uint32_t n = t - j0 + 1;
    for (uint32_t jj = threadIdx.x; jj < n; jj += blockDim.x) {
        const float *kj = kv_base(arena, pages, page_floats, slot, hkv, hd, kh, j0 + jj, 0);
        float s = 0.0f;
        for (int i = 0; i < hd; ++i) {
            const float p = qh[i] * kj[i];
            s = s + p;
        }
        sc[jj] = s;
    }
    __syncthreads();
    __shared__ float mx_s, den_s;
    if (threadIdx.x == 0) {
        float mx = -INFINITY;
        for (uint32_t jj = 0; jj < n; ++jj) mx = fmaxf(mx, sc[jj]);
        mx_s = mx;
    }
    __syncthreads();
    for (uint32_t jj = threadIdx.x; jj < n; jj += blockDim.x) sc[jj] = pchie_exp_det(sc[jj] - mx_s);
    __syncthreads();
    if (threadIdx.x == 0) {
        float den = 0.0f;
        for (uint32_t jj = 0; jj < n; ++jj) den = den + sc[jj];
        den_s = den;
    }
    __syncthreads();
    const float den = den_s;
    for (int i = threadIdx.x; i < hd; i += blockDim.x) {
        float o = 0.0f;
        for (uint32_t jj = 0; jj < n; ++jj) {
            const float p = sc[jj] / den;
            const float m = p * kv_base(arena, pages, page_floats, slot, hkv, hd, kh, j0 + jj, 1)[i];
            o = o + m;
        }
        out[(size_t)h * hd + i] = o;
    }
}

__global__ void k_add(float *x, const float *d, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) x[i] = x[i] + d[i];
}
__global__ void k_add_scale(float *x, const float *d, float s, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) x[i] = (x[i] + d[i]) * s;
}
__global__ void k_scale(float *x, float s, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) x[i] = x[i] * s;
}
__global__ void k_geglu(float *g, const float *up, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) g[i] = pchie_gelu_tanh_det(g[i]) * up[i];
}
__global__ void k_gelu_mul(float *g, const float *ple, int l, int NL, int P, int B) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= B * P) return;
    const int bt = i / P;
    g[i] = pchie_gelu_tanh_det(g[i]) * ple[((size_t)bt * NL + l) * P + (i % P)];
}
__global__ void k_ple_combine(float *p, const float *c, float ple_scale, float comb, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) {
        const float a = p[i] * ple_scale;
        p[i] = (a + c[i]) * comb;
    }
}

/* ------------------------------------------------------------------ launch wrappers */
static int nblk(int n) {
    return (n + 255) / 256;
}
extern "C" void pchie_cu_matvec(uint32_t type, const void *W, const float *x, float *y, int rows, int n, int B, void *xq) {
    const int grid = (rows + MV_WARPS - 1) / MV_WARPS;
    if (type == 12 || type == 14) {
        const int nb = n / PCHIE_QK_K;
        k_quant_q8k<<<(nb * B + 31) / 32, 32>>>(x, (pchie_block_q8_k *)xq, nb * B);
        if (type == 12)
            k_mv_q4k<<<grid, 32 * MV_WARPS>>>((const pchie_block_q4_k *)W, (const pchie_block_q8_k *)xq, y, rows, nb, B);
        else
            k_mv_q6k<<<grid, 32 * MV_WARPS>>>((const pchie_block_q6_k *)W, (const pchie_block_q8_k *)xq, y, rows, nb, B);
    } else if (type == 8) {
        const int nb = n / 32;
        k_quant_q8_0<<<(nb * B + 63) / 64, 64>>>(x, (pchie_block_q8_0 *)xq, nb * B);
        k_mv_q8_0<<<grid, 32 * MV_WARPS>>>((const pchie_block_q8_0w *)W, (const pchie_block_q8_0 *)xq, y, rows, nb, B);
    } else if (type == 30) {
        k_mv_bf16<<<(rows * B + 127) / 128, 128>>>((const uint16_t *)W, x, y, rows, n, B);
    }
}
extern "C" void pchie_cu_rmsnorm(const float *x, const float *w, float *y, int n, int segs, float eps) {
    k_rmsnorm<<<segs, 256>>>(x, w, y, n, eps);
}
extern "C" void pchie_cu_rope(float *v, const float *cs, int heads, int hd, int half, int B) {
    k_rope<<<nblk(B * heads * half), 256>>>(v, cs, heads, hd, half, B);
}
extern "C" void pchie_cu_kv_store(float *arena, size_t koff, size_t voff, const float *k, const float *v, int n) {
    k_kv_store<<<nblk(n), 256>>>(arena, koff, voff, k, v, n);
}
extern "C" void pchie_cu_attention(const float *q, const float *arena, const int32_t *pages, int pt_stride, size_t page_floats,
                                   int slot, int hkv, int hd, int group, int HQ, int B, const uint32_t *j0s, const uint32_t *ts,
                                   float *scores, int max_ctx, float *out) {
    k_attention<<<dim3(HQ, B), 256>>>(q, arena, pages, pt_stride, page_floats, slot, hkv, hd, group, j0s, ts, scores, max_ctx,
                                      out);
}
extern "C" void pchie_cu_add(float *x, const float *d, int n) {
    k_add<<<nblk(n), 256>>>(x, d, n);
}
extern "C" void pchie_cu_add_scale(float *x, const float *d, float s, int n) {
    k_add_scale<<<nblk(n), 256>>>(x, d, s, n);
}
extern "C" void pchie_cu_scale(float *x, float s, int n) {
    k_scale<<<nblk(n), 256>>>(x, s, n);
}
extern "C" void pchie_cu_geglu(float *g, const float *up, int n) {
    k_geglu<<<nblk(n), 256>>>(g, up, n);
}
extern "C" void pchie_cu_gelu_mul(float *g, const float *ple, int l, int NL, int P, int B) {
    k_gelu_mul<<<nblk(B * P), 256>>>(g, ple, l, NL, P, B);
}
extern "C" void pchie_cu_ple_combine(float *p, const float *c, float ple_scale, float comb, int n) {
    k_ple_combine<<<nblk(n), 256>>>(p, c, ple_scale, comb, n);
}
