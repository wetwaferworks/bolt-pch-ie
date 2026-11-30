/* Bolt PCHIE (C port) - deterministic scalar math and quantized dot kernels for the Gemma 4 runtime.
 * C11, and also valid CUDA C (nvcc) so the C and CUDA backends share one source of every formula.
 * Port of pchie_det_math.h, pchie_q4_det.h (round/fp16/Q8_0) and pchie_kquants_det.h (scalar paths).
 *
 * Only IEEE-754 round-to-nearest + - * / and exact operations are used (no libm), and every build uses
 * FMA contraction off (gcc -ffp-contract=off, nvcc -fmad=false -prec-div=true -prec-sqrt=true).
 * Every weight x activation inner product is exact int32 inside a block; the float work is one scale
 * multiply per block, summed in block order. The C++ AVX2 paths gave the same bits as these scalar paths.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_G4_KERNELS_H
#define PCHIE_C_G4_KERNELS_H
#include <stdint.h>
#include <math.h>
#include <string.h>

#if defined(__CUDACC__)
#define PCHIE_HD static __host__ __device__ __forceinline__
#else
#define PCHIE_HD static inline
#endif

#define PCHIE_QK_K 256

#pragma pack(push, 1)
typedef struct pchie_block_q4_k { /* 144 bytes / 256 weights */
    uint16_t d_fp16;
    uint16_t dmin_fp16;
    uint8_t scales[12];
    uint8_t qs[PCHIE_QK_K / 2];
} pchie_block_q4_k;
typedef struct pchie_block_q6_k { /* 210 bytes / 256 weights */
    uint8_t ql[PCHIE_QK_K / 2];
    uint8_t qh[PCHIE_QK_K / 4];
    int8_t scales[PCHIE_QK_K / 16];
    uint16_t d_fp16;
} pchie_block_q6_k;
typedef struct pchie_block_q8_0w { /* 34 bytes / 32 weights (weight-side Q8_0) */
    uint16_t d_fp16;
    int8_t qs[32];
} pchie_block_q8_0w;
#pragma pack(pop)

typedef struct pchie_block_q8_k { /* activation super-block */
    float d_fp32;
    int8_t qs[PCHIE_QK_K];
    int16_t bsums[PCHIE_QK_K / 16];
} pchie_block_q8_k;
typedef struct pchie_block_q8_0 { /* activation block */
    float d_fp32;
    int8_t qs[32];
} pchie_block_q8_0;

#if !defined(__cplusplus)
_Static_assert(sizeof(pchie_block_q4_k) == 144, "Q4_K");
_Static_assert(sizeof(pchie_block_q6_k) == 210, "Q6_K");
_Static_assert(sizeof(pchie_block_q8_0w) == 34, "Q8_0");
#endif

PCHIE_HD float pchie_f32_from_bits(uint32_t u) {
#if defined(__CUDA_ARCH__)
    return __uint_as_float(u);
#else
    float f;
    memcpy(&f, &u, 4);
    return f;
#endif
}
PCHIE_HD uint32_t pchie_bits_from_f32(float f) {
#if defined(__CUDA_ARCH__)
    return __float_as_uint(f);
#else
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
#endif
}

/* fp16_to_fp32_exact / det_fp16_to_f32 */
PCHIE_HD float pchie_fp16_to_f32(uint16_t h) {
    const uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    int32_t e = (h >> 10) & 0x1F;
    uint32_t m = h & 0x03FFu;
    uint32_t bits;
    if (e == 0) {
        if (m == 0) bits = sign;
        else {
            e = 1;
            while ((m & 0x0400u) == 0) {
                m <<= 1;
                e--;
            }
            m &= 0x03FFu;
            bits = sign | ((uint32_t)(e + 112) << 23) | (m << 13);
        }
    } else if (e == 0x1F) bits = sign | 0x7F800000u | (m << 13);
    else bits = sign | ((uint32_t)(e + 112) << 23) | (m << 13);
    return pchie_f32_from_bits(bits);
}
PCHIE_HD float pchie_bf16_to_f32(uint16_t h) {
    return pchie_f32_from_bits((uint32_t)h << 16);
}

/* round_half_even_f32 / det_round_half_even: NaN gives 0, out-of-range values saturate. */
PCHIE_HD int32_t pchie_round_half_even(float x) {
    if (!(x == x)) return 0;
    if (x >= 2147483648.0f) return 2147483647;
    if (x < -2147483648.0f) return -2147483647 - 1;
    const float fl = floorf(x);
    const float diff = x - fl;
    int32_t r = (int32_t)fl;
    if (diff > 0.5f) r += 1;
    else if (diff == 0.5f && (r & 1)) r += 1;
    return r;
}

/* Archie's Pade tanh, clamped to [-1, 1] (max abs error 9.6e-5). */
PCHIE_HD float pchie_tanh_det(float x) {
    x = (x > 9.0f) ? 9.0f : ((x < -9.0f) ? -9.0f : x);
    const float x2 = x * x;
    const float num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
    const float den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + x2 * 28.0f));
    const float r = num / den;
    return (r > 1.0f) ? 1.0f : ((r < -1.0f) ? -1.0f : r);
}
PCHIE_HD float pchie_gelu_tanh_det(float z) {
    const float k0 = 0.7978845608028654f; /* sqrt(2/pi) */
    const float z3 = z * z * z;
    const float inner = k0 * (z + 0.044715f * z3);
    return 0.5f * z * (1.0f + pchie_tanh_det(inner));
}
/* exp from + - * / only: x = k ln2 + r, degree-6 Taylor, 2^k through the exponent bits. */
PCHIE_HD float pchie_exp_det(float x) {
    if (!(x == x)) return x;
    if (x < -87.0f) return 0.0f;
    if (x > 88.0f) x = 88.0f;
    const int32_t k = pchie_round_half_even(x * 1.44269504f);
    const float kf = (float)k;
    const float r = (x - kf * 0.693145752f) - kf * 1.42860677e-6f;
    float p = 1.0f / 720.0f;
    p = 1.0f / 120.0f + r * p;
    p = 1.0f / 24.0f + r * p;
    p = 1.0f / 6.0f + r * p;
    p = 0.5f + r * p;
    p = 1.0f + r * p;
    p = 1.0f + r * p;
    int32_t e = k + 127;
    if (e < 1) {
        const float half = pchie_f32_from_bits((uint32_t)(e + 64) << 23);
        return (p * half) * pchie_f32_from_bits((uint32_t)(127 - 64) << 23);
    }
    if (e > 254) e = 254;
    return p * pchie_f32_from_bits((uint32_t)e << 23);
}

/* quantize_row_q8_K_deterministic, one super-block. */
PCHIE_HD void pchie_quant_q8_k_block(const float *x, pchie_block_q8_k *d) {
    float amax = 0.0f, max_val = 0.0f;
    for (int i = 0; i < PCHIE_QK_K; ++i) {
        const float ax = fabsf(x[i]);
        if (ax > amax) {
            amax = ax;
            max_val = x[i];
        }
    }
    if (amax == 0.0f) {
        d->d_fp32 = 0.0f;
        for (int i = 0; i < PCHIE_QK_K; ++i) d->qs[i] = 0;
        for (int j = 0; j < PCHIE_QK_K / 16; ++j) d->bsums[j] = 0;
        return;
    }
    const float iscale = -127.0f / max_val;
    d->d_fp32 = 1.0f / iscale;
    for (int i = 0; i < PCHIE_QK_K; ++i) {
        int32_t v = pchie_round_half_even(iscale * x[i]);
        v = v < -127 ? -127 : (v > 127 ? 127 : v);
        d->qs[i] = (int8_t)v;
    }
    for (int j = 0; j < PCHIE_QK_K / 16; ++j) {
        int32_t s = 0;
        for (int i = 0; i < 16; ++i) s += d->qs[j * 16 + i];
        d->bsums[j] = (int16_t)s;
    }
}
/* quantize_row_q8_0_deterministic, one 32-block. */
PCHIE_HD void pchie_quant_q8_0_block(const float *x, pchie_block_q8_0 *d) {
    float amax = 0.0f;
    for (int i = 0; i < 32; ++i) {
        const float a = fabsf(x[i]);
        amax = (amax < a) ? a : amax; /* std::max(amax, |x|) */
    }
    const float dd = amax / 127.0f;
    const float id = (amax != 0.0f) ? 127.0f / amax : 0.0f;
    d->d_fp32 = dd;
    for (int i = 0; i < 32; ++i) {
        int32_t q = pchie_round_half_even(x[i] * id);
        q = q < -127 ? -127 : (q > 127 ? 127 : q);
        d->qs[i] = (int8_t)q;
    }
}

PCHIE_HD void pchie_unpack_q4_k_scales(const uint8_t s[12], uint8_t sc[8], uint8_t m[8]) {
    for (int j = 0; j < 4; ++j) {
        sc[j] = s[j] & 63u;
        m[j] = s[j + 4] & 63u;
    }
    for (int j = 4; j < 8; ++j) {
        sc[j] = (uint8_t)((s[j + 4] & 0x0Fu) | ((s[j - 4] >> 6) << 4));
        m[j] = (uint8_t)((s[j + 4] >> 4) | ((s[j] >> 6) << 4));
    }
}

/* ---- integer cores (exact) */
PCHIE_HD void pchie_q4k_int(const pchie_block_q4_k *wb, const pchie_block_q8_k *xb, int32_t *isc_out, int32_t *imn_out) {
    uint8_t sc[8], m[8];
    pchie_unpack_q4_k_scales(wb->scales, sc, m);
    const uint8_t *q4 = wb->qs;
    const int8_t *q8 = xb->qs;
    int32_t isc = 0, imn = 0;
    for (int j = 0; j < 4; ++j) {
        int32_t d0 = 0, d1 = 0;
        for (int l = 0; l < 32; ++l) {
            d0 += (int32_t)(q4[l] & 0x0Fu) * q8[l];
            d1 += (int32_t)(q4[l] >> 4) * q8[l + 32];
        }
        const int s0 = 2 * j, s1 = 2 * j + 1;
        isc += (int32_t)sc[s0] * d0 + (int32_t)sc[s1] * d1;
        imn += (int32_t)m[s0] * (xb->bsums[2 * s0] + xb->bsums[2 * s0 + 1]) +
               (int32_t)m[s1] * (xb->bsums[2 * s1] + xb->bsums[2 * s1 + 1]);
        q4 += 32;
        q8 += 64;
    }
    *isc_out = isc;
    *imn_out = imn;
}
PCHIE_HD int32_t pchie_q6k_int(const pchie_block_q6_k *wb, const pchie_block_q8_k *xb) {
    const uint8_t *ql = wb->ql;
    const uint8_t *qh = wb->qh;
    const int8_t *sc = wb->scales;
    const int8_t *q8 = xb->qs;
    int32_t s = 0;
    for (int half = 0; half < 2; ++half) {
        for (int l = 0; l < 32; ++l) {
            const int is = l / 16;
            const int32_t q1 = (int32_t)((ql[l] & 0x0Fu) | (((qh[l] >> 0) & 3u) << 4)) - 32;
            const int32_t q2 = (int32_t)((ql[l + 32] & 0x0Fu) | (((qh[l] >> 2) & 3u) << 4)) - 32;
            const int32_t q3 = (int32_t)((ql[l] >> 4) | (((qh[l] >> 4) & 3u) << 4)) - 32;
            const int32_t q4 = (int32_t)((ql[l + 32] >> 4) | (((qh[l] >> 6) & 3u) << 4)) - 32;
            s += sc[is + 0] * q1 * q8[l + 0];
            s += sc[is + 2] * q2 * q8[l + 32];
            s += sc[is + 4] * q3 * q8[l + 64];
            s += sc[is + 6] * q4 * q8[l + 96];
        }
        ql += 64;
        qh += 32;
        sc += 8;
        q8 += 128;
    }
    return s;
}
PCHIE_HD int32_t pchie_q8_0_int(const pchie_block_q8_0w *wb, const pchie_block_q8_0 *xb) {
    int32_t s = 0;
    for (int i = 0; i < 32; ++i) s += (int32_t)wb->qs[i] * xb->qs[i];
    return s;
}

/* ---- the CUDA matvec lane splits (k_mv_q4k / k_mv_q6k): lane s (0..7) of an 8-lane group computes one
 * sub-block's integer parts; the 8 parts summed (exact) equal pchie_q4k_int / pchie_q6k_int. Shared here so
 * tests/cuda_lane_emu.c runs the kernels' own lane code on the host. */
PCHIE_HD void pchie_q4k_lane(const pchie_block_q4_k *wb, const pchie_block_q8_k *xb, int s, int32_t *isc, int32_t *imn) {
    uint8_t sc, m;
    if (s < 4) {
        sc = wb->scales[s] & 63u;
        m = wb->scales[s + 4] & 63u;
    } else {
        sc = (uint8_t)((wb->scales[s + 4] & 0x0Fu) | ((wb->scales[s - 4] >> 6) << 4));
        m = (uint8_t)((wb->scales[s + 4] >> 4) | ((wb->scales[s] >> 6) << 4));
    }
    const int j = s / 2, hi = s % 2;
    const uint8_t *q4 = wb->qs + 32 * j;
    const int8_t *q8 = xb->qs + 64 * j + 32 * hi;
    int32_t dot = 0;
    for (int l = 0; l < 32; ++l) dot += (int32_t)(hi ? (q4[l] >> 4) : (q4[l] & 0x0Fu)) * q8[l];
    *isc = (int32_t)sc * dot;
    *imn = (int32_t)m * (xb->bsums[2 * s] + xb->bsums[2 * s + 1]);
}
PCHIE_HD int32_t pchie_q6k_lane(const pchie_block_q6_k *wb, const pchie_block_q8_k *xb, int s) {
    const int half = s / 4, g = s % 4;
    const uint8_t *ql = wb->ql + 64 * half;
    const uint8_t *qh = wb->qh + 32 * half;
    const int8_t *sc = wb->scales + 8 * half;
    const int8_t *q8 = xb->qs + 128 * half + 32 * g;
    int32_t is = 0;
    for (int l = 0; l < 32; ++l) {
        int32_t q;
        if (g == 0) q = (int32_t)((ql[l] & 0x0Fu) | (((qh[l] >> 0) & 3u) << 4)) - 32;
        else if (g == 1) q = (int32_t)((ql[l + 32] & 0x0Fu) | (((qh[l] >> 2) & 3u) << 4)) - 32;
        else if (g == 2) q = (int32_t)((ql[l] >> 4) | (((qh[l] >> 4) & 3u) << 4)) - 32;
        else q = (int32_t)((ql[l + 32] >> 4) | (((qh[l] >> 6) & 3u) << 4)) - 32;
        is += sc[l / 16 + 2 * g] * q * q8[l];
    }
    return is;
}

/* ---- per-block float terms (the only float work of a dot), and row dots in block order */
PCHIE_HD float pchie_q4k_term(const pchie_block_q4_k *w, const pchie_block_q8_k *x, int32_t isc, int32_t imn) {
    const float d_all = x->d_fp32 * pchie_fp16_to_f32(w->d_fp16);
    const float dmin_all = x->d_fp32 * pchie_fp16_to_f32(w->dmin_fp16);
    const float tp = d_all * (float)isc;
    const float tn = dmin_all * (float)imn;
    return tp - tn;
}
PCHIE_HD float pchie_q6k_term(const pchie_block_q6_k *w, const pchie_block_q8_k *x, int32_t is) {
    const float d_all = x->d_fp32 * pchie_fp16_to_f32(w->d_fp16);
    return d_all * (float)is;
}
PCHIE_HD float pchie_q8_0_term(const pchie_block_q8_0w *w, const pchie_block_q8_0 *x, int32_t is) {
    const float sc = pchie_fp16_to_f32(w->d_fp16) * x->d_fp32;
    return sc * (float)is;
}
PCHIE_HD float pchie_dot_q4_k(const pchie_block_q4_k *w, const pchie_block_q8_k *x, int nb) {
    float total = 0.0f;
    for (int b = 0; b < nb; ++b) {
        int32_t isc, imn;
        pchie_q4k_int(&w[b], &x[b], &isc, &imn);
        total = total + pchie_q4k_term(&w[b], &x[b], isc, imn);
    }
    return total;
}
PCHIE_HD float pchie_dot_q6_k(const pchie_block_q6_k *w, const pchie_block_q8_k *x, int nb) {
    float total = 0.0f;
    for (int b = 0; b < nb; ++b) total = total + pchie_q6k_term(&w[b], &x[b], pchie_q6k_int(&w[b], &x[b]));
    return total;
}
PCHIE_HD float pchie_dot_q8_0(const pchie_block_q8_0w *w, const pchie_block_q8_0 *x, int nb) {
    float total = 0.0f;
    for (int b = 0; b < nb; ++b) total = total + pchie_q8_0_term(&w[b], &x[b], pchie_q8_0_int(&w[b], &x[b]));
    return total;
}
/* BF16 x fp32: 8 fixed lanes, combined in a fixed tree. */
PCHIE_HD float pchie_dot_bf16(const uint16_t *w, const float *x, int n) {
    float lane[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    int i = 0;
    for (; i + 8 <= n; i += 8)
        for (int k = 0; k < 8; ++k) {
            const float p = pchie_bf16_to_f32(w[i + k]) * x[i + k];
            lane[k] = lane[k] + p;
        }
    for (int k = 0; i + k < n; ++k) {
        const float p = pchie_bf16_to_f32(w[i + k]) * x[i + k];
        lane[k] = lane[k] + p;
    }
    const float a = (lane[0] + lane[1]) + (lane[2] + lane[3]);
    const float b = (lane[4] + lane[5]) + (lane[6] + lane[7]);
    return a + b;
}

/* ---- dequantizers (embedding rows, tests) */
PCHIE_HD void pchie_dequant_q8_0_row(const pchie_block_q8_0w *w, float *y, int n) {
    for (int b = 0; b < n / 32; ++b) {
        const float d = pchie_fp16_to_f32(w[b].d_fp16);
        for (int i = 0; i < 32; ++i) y[b * 32 + i] = d * (float)w[b].qs[i];
    }
}

PCHIE_HD void pchie_dequant_q4_k_row(const pchie_block_q4_k *w, float *y, int n) {
    for (int b = 0; b < n / PCHIE_QK_K; ++b) {
        uint8_t sc[8], m[8];
        pchie_unpack_q4_k_scales(w[b].scales, sc, m);
        const float d = pchie_fp16_to_f32(w[b].d_fp16), dm = pchie_fp16_to_f32(w[b].dmin_fp16);
        for (int j = 0; j < 4; ++j)
            for (int l = 0; l < 32; ++l) {
                const uint8_t q = w[b].qs[32 * j + l];
                y[b * PCHIE_QK_K + 64 * j + l] = d * sc[2 * j] * (q & 0xF) - dm * m[2 * j];
                y[b * PCHIE_QK_K + 64 * j + 32 + l] = d * sc[2 * j + 1] * (q >> 4) - dm * m[2 * j + 1];
            }
    }
}
PCHIE_HD void pchie_dequant_q6_k_row(const pchie_block_q6_k *w, float *y, int n) {
    for (int b = 0; b < n / PCHIE_QK_K; ++b) {
        const float d = pchie_fp16_to_f32(w[b].d_fp16);
        const uint8_t *ql = w[b].ql;
        const uint8_t *qh = w[b].qh;
        const int8_t *sc = w[b].scales;
        float *o = y + b * PCHIE_QK_K;
        for (int half = 0; half < 2; ++half) {
            for (int l = 0; l < 32; ++l) {
                const int is = l / 16;
                o[l] = d * sc[is + 0] * ((int)((ql[l] & 0xF) | (((qh[l] >> 0) & 3) << 4)) - 32);
                o[l + 32] = d * sc[is + 2] * ((int)((ql[l + 32] & 0xF) | (((qh[l] >> 2) & 3) << 4)) - 32);
                o[l + 64] = d * sc[is + 4] * ((int)((ql[l] >> 4) | (((qh[l] >> 4) & 3) << 4)) - 32);
                o[l + 96] = d * sc[is + 6] * ((int)((ql[l + 32] >> 4) | (((qh[l] >> 6) & 3) << 4)) - 32);
            }
            ql += 64;
            qh += 32;
            sc += 8;
            o += 128;
        }
    }
}

#endif
