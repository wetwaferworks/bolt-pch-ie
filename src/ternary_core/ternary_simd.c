/* Bolt PCHIE (C port) - ternary I2 row kernels: SSSE3, AVX2 and NEON (port of src/pchie_ternary_simd.cpp).
 * sum(q * x) = sum(c * x) - sum(x) with c = q + 1; the integer block sums are exact and the float tail is the
 * shared code in ternary_internal.h, so every kernel returns the reference bits.
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "ternary_internal.h"

#if PCHIE_TERNARY_X86
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#define PCHIE_TARGET(x)
#else
#define PCHIE_TARGET(x) __attribute__((target(x)))
#endif
#endif
#if PCHIE_TERNARY_ARM64
#include <arm_neon.h>
#endif

#if PCHIE_TERNARY_X86
PCHIE_TARGET("ssse3")
static inline int32_t hsum_epi32_128(__m128i v) {
    __m128i s = _mm_add_epi32(v, _mm_shuffle_epi32(v, 0x4E));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0xB1));
    return _mm_cvtsi128_si32(s);
}

PCHIE_TARGET("ssse3")
static int32_t block_cx_ssse3(const uint8_t *blk, const int8_t *x) {
    const __m128i mask = _mm_set1_epi8(3);
    const __m128i ones = _mm_set1_epi16(1);
    const __m128i v0 = _mm_loadu_si128((const __m128i *)blk);
    const __m128i v1 = _mm_loadu_si128((const __m128i *)(blk + 16));
    __m128i acc = _mm_setzero_si128();
    for (int k = 0; k < 4; ++k) {
        const __m128i sh = _mm_cvtsi32_si128(2 * k);
        const __m128i c0 = _mm_and_si128(_mm_srl_epi16(v0, sh), mask);
        const __m128i c1 = _mm_and_si128(_mm_srl_epi16(v1, sh), mask);
        const __m128i x0 = _mm_loadu_si128((const __m128i *)(x + k * 32));
        const __m128i x1 = _mm_loadu_si128((const __m128i *)(x + k * 32 + 16));
        const __m128i p0 = _mm_madd_epi16(_mm_maddubs_epi16(c0, x0), ones);
        const __m128i p1 = _mm_madd_epi16(_mm_maddubs_epi16(c1, x1), ones);
        acc = _mm_add_epi32(acc, _mm_add_epi32(p0, p1));
    }
    return hsum_epi32_128(acc);
}

PCHIE_TARGET("ssse3")
float pt_row_dot_i2_ssse3(const pt_view *w, uint64_t row, const pt_act_row *x) {
    const uint64_t nb = w->cols / PT_BLOCK;
    const uint8_t *rc = w->codes + row * w->row_bytes;
    const int8_t *xq = x->q;
    if (w->scale_mode == PT_PER_TENSOR) {
        int32_t s = 0;
        for (uint64_t b = 0; b < nb; ++b) s += block_cx_ssse3(rc + b * PT_BLOCK_BYTES, xq + b * PT_BLOCK) - x->bsum[b];
        return pt_tail_tensor(s, pt_view_scale_at(w, 0), x->scale);
    }
    float acc = 0.0f;
    for (uint64_t b = 0; b < nb; ++b)
        acc = pt_tail_block_step(acc, block_cx_ssse3(rc + b * PT_BLOCK_BYTES, xq + b * PT_BLOCK) - x->bsum[b],
                                 pt_view_scale_at(w, row * nb + b));
    return acc * x->scale;
}

PCHIE_TARGET("avx2")
static int32_t block_cx_avx2(const uint8_t *blk, const int8_t *x) {
    const __m256i mask = _mm256_set1_epi8(3);
    const __m256i ones = _mm256_set1_epi16(1);
    const __m256i v = _mm256_loadu_si256((const __m256i *)blk);
    __m256i acc = _mm256_setzero_si256();
    for (int k = 0; k < 4; ++k) {
        const __m128i sh = _mm_cvtsi32_si128(2 * k);
        const __m256i c = _mm256_and_si256(_mm256_srl_epi16(v, sh), mask);
        const __m256i xv = _mm256_loadu_si256((const __m256i *)(x + k * 32));
        acc = _mm256_add_epi32(acc, _mm256_madd_epi16(_mm256_maddubs_epi16(c, xv), ones));
    }
    __m128i s = _mm_add_epi32(_mm256_castsi256_si128(acc), _mm256_extracti128_si256(acc, 1));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0x4E));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0xB1));
    return _mm_cvtsi128_si32(s);
}

PCHIE_TARGET("avx2")
float pt_row_dot_i2_avx2(const pt_view *w, uint64_t row, const pt_act_row *x) {
    const uint64_t nb = w->cols / PT_BLOCK;
    const uint8_t *rc = w->codes + row * w->row_bytes;
    const int8_t *xq = x->q;
    if (w->scale_mode == PT_PER_TENSOR) {
        int32_t s = 0;
        for (uint64_t b = 0; b < nb; ++b) s += block_cx_avx2(rc + b * PT_BLOCK_BYTES, xq + b * PT_BLOCK) - x->bsum[b];
        return pt_tail_tensor(s, pt_view_scale_at(w, 0), x->scale);
    }
    float acc = 0.0f;
    for (uint64_t b = 0; b < nb; ++b)
        acc = pt_tail_block_step(acc, block_cx_avx2(rc + b * PT_BLOCK_BYTES, xq + b * PT_BLOCK) - x->bsum[b],
                                 pt_view_scale_at(w, row * nb + b));
    return acc * x->scale;
}
#else
float pt_row_dot_i2_ssse3(const pt_view *w, uint64_t row, const pt_act_row *x) { (void)w; (void)row; (void)x; return 0.0f; }
float pt_row_dot_i2_avx2(const pt_view *w, uint64_t row, const pt_act_row *x) { (void)w; (void)row; (void)x; return 0.0f; }
#endif

#if PCHIE_TERNARY_ARM64
static inline int32_t block_cx_neon(const uint8_t *blk, const int8_t *x) {
    const uint8x16_t mask = vdupq_n_u8(3);
    const uint8x16_t v0 = vld1q_u8(blk), v1 = vld1q_u8(blk + 16);
    int32x4_t acc = vdupq_n_s32(0);
    uint8x16_t c[8];
    c[0] = vandq_u8(v0, mask);
    c[1] = vandq_u8(v1, mask);
    c[2] = vandq_u8(vshrq_n_u8(v0, 2), mask);
    c[3] = vandq_u8(vshrq_n_u8(v1, 2), mask);
    c[4] = vandq_u8(vshrq_n_u8(v0, 4), mask);
    c[5] = vandq_u8(vshrq_n_u8(v1, 4), mask);
    c[6] = vshrq_n_u8(v0, 6);
    c[7] = vshrq_n_u8(v1, 6);
    for (int i = 0; i < 8; ++i) {
        const int8x16_t cs = vreinterpretq_s8_u8(c[i]);
        const int8x16_t xv = vld1q_s8(x + i * 16);
#if defined(__ARM_FEATURE_DOTPROD)
        acc = vdotq_s32(acc, cs, xv);
#else
        const int16x8_t lo = vmull_s8(vget_low_s8(cs), vget_low_s8(xv));
        const int16x8_t hi = vmull_high_s8(cs, xv);
        acc = vpadalq_s16(acc, lo);
        acc = vpadalq_s16(acc, hi);
#endif
    }
    return vaddvq_s32(acc);
}

float pt_row_dot_i2_neon(const pt_view *w, uint64_t row, const pt_act_row *x) {
    const uint64_t nb = w->cols / PT_BLOCK;
    const uint8_t *rc = w->codes + row * w->row_bytes;
    const int8_t *xq = x->q;
    if (w->scale_mode == PT_PER_TENSOR) {
        int32_t s = 0;
        for (uint64_t b = 0; b < nb; ++b) s += block_cx_neon(rc + b * PT_BLOCK_BYTES, xq + b * PT_BLOCK) - x->bsum[b];
        return pt_tail_tensor(s, pt_view_scale_at(w, 0), x->scale);
    }
    float acc = 0.0f;
    for (uint64_t b = 0; b < nb; ++b)
        acc = pt_tail_block_step(acc, block_cx_neon(rc + b * PT_BLOCK_BYTES, xq + b * PT_BLOCK) - x->bsum[b],
                                 pt_view_scale_at(w, row * nb + b));
    return acc * x->scale;
}
#else
float pt_row_dot_i2_neon(const pt_view *w, uint64_t row, const pt_act_row *x) { (void)w; (void)row; (void)x; return 0.0f; }
#endif

bool pt_simd_compiled(pt_tier t) {
    switch (t) {
        case PT_SCALAR: return true;
        case PT_SSSE3:
        case PT_AVX2: return PCHIE_TERNARY_X86 != 0;
        case PT_NEON: return PCHIE_TERNARY_ARM64 != 0;
    }
    return false;
}
