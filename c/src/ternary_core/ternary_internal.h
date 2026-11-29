/* Bolt PCHIE (C port) - ternary path pieces shared by the reference and the SIMD kernels
 * (port of src/pchie_ternary_internal.h). The float tail lives here once. */
#ifndef PCHIE_C_TERNARY_INTERNAL_H
#define PCHIE_C_TERNARY_INTERNAL_H
#include "pchie_c/ternary.h"
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#define PCHIE_TERNARY_X86 1
#else
#define PCHIE_TERNARY_X86 0
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
#define PCHIE_TERNARY_ARM64 1
#else
#define PCHIE_TERNARY_ARM64 0
#endif

static inline float pt_tail_tensor(int32_t isum, float gamma, float sx) {
    const float a = (float)isum * gamma;
    return a * sx;
}
static inline float pt_tail_block_step(float acc, int32_t isum_b, float gamma_b) {
    const float p = (float)isum_b * gamma_b;
    return acc + p;
}
static inline float pt_load_f32_le(const uint8_t *p) {
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static inline int32_t pt_block_dot_i2_reference(const uint8_t *blk, const int8_t *x) {
    int32_t s = 0;
    for (int j = 0; j < PT_BLOCK_BYTES; ++j) {
        const uint8_t byte = blk[j];
        for (int k = 0; k < 4; ++k) {
            const int code = (byte >> (2 * k)) & 3;
            const int w = code - 1;
            s += w * (int32_t)x[k * 32 + j];
        }
    }
    return s;
}
float pt_row_dot_i2_ssse3(const pt_view *w, uint64_t row, const pt_act_row *x);
float pt_row_dot_i2_avx2(const pt_view *w, uint64_t row, const pt_act_row *x);
float pt_row_dot_i2_neon(const pt_view *w, uint64_t row, const pt_act_row *x);
bool pt_simd_compiled(pt_tier t);
#endif
