// Bolt PCHIE - ternary research path: converter fits, B3B and TL3 packings, scalar kernels, integer softmax and
// RMSNorm (clean-room). See include/pchie/pchie_ternary_research.h. Research only: no model uses this file.
#include "ternary_internal.h"
#include "ternary_research_internal.h"
#include "ternary_research_tables.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int cmp_desc(const void *a, const void *b) {
    const float x = *(const float *)a, y = *(const float *)b;
    return (x < y) - (x > y);
}
static inline int64_t min64(int64_t a, int64_t b) { return a < b ? a : b; }
static inline int64_t max64(int64_t a, int64_t b) { return a > b ? a : b; }

void ptr_packed_init(ptr_packed *t) { memset(t, 0, sizeof *t); t->kind = PTR_B3B; t->scale_mode = PT_PER_TENSOR; }
void ptr_packed_free(ptr_packed *t) { if (!t) return; free(t->codes); free(t->scales); ptr_packed_init(t); }
void ptr_b3b_act_free(ptr_b3b_act *a) { if (!a) return; free(a->xp); a->xp = NULL; a->xp_len = 0; }
void ptr_tl3_act_free(ptr_tl3_act *a) { if (!a) return; free(a->lo); free(a->hi); memset(a, 0, sizeof *a); }
static float *dup_scales(const float *s, size_t n) { float *d = (float *)malloc((n ? n : 1) * sizeof(float)); if (d && n) memcpy(d, s, n * sizeof(float)); return d; }


// ------------------------------------------------------------------------------------------------ helpers
int64_t ptr_rshift_rne(int64_t v, int s) {
    if (s <= 0) return v;
    if (s > 62) return 0;                                    // never used with s > 62; documented safe value
    const uint64_t mask = (((uint64_t)(1)) << s) - 1;
    const uint64_t r = ((uint64_t)(v)) & mask;                   // two's complement remainder, 0 <= r < 2^s
    int64_t q = v >> s;                                      // arithmetic shift (floor) on every target
    const uint64_t half = ((uint64_t)(1)) << (s - 1);
    if (r > half || (r == half && (q & 1))) ++q;
    return q;
}
static uint64_t div_rne_u64(uint64_t num, uint64_t den) {   // den > 0
    uint64_t q = num / den, r = num % den;
    if (r > den - r || (r == den - r && (q & 1))) ++q;
    return q;
}
static uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// ------------------------------------------------------------------------------------------------ converter
pt_status ptr_ternarize_group(const float* w, size_t n, ptr_fit fit, ptr_round rnd, uint64_t seed, int lloyd_iters,
                       float* scratch, int8_t* q, float* gamma) {
    if (gamma) *gamma = 0.0f;
    if (q && n > 0 && n <= PTR_MAX_GROUP) memset(q, 0, n);
    if (!w || !q || !gamma || n == 0 || n > PTR_MAX_GROUP) return PT_BAD_ARGUMENT;
    if (((uint8_t)(fit)) > 2 || ((uint8_t)(rnd)) > 2 || lloyd_iters < 0 || lloyd_iters > 64) return PT_BAD_ARGUMENT;
    if (fit == PTR_FIT_LEAST_SQUARES && !scratch) return PT_BAD_ARGUMENT;
    double s = 0.0;
    for (size_t i = 0; i < n; ++i) {
        if (!isfinite(w[i])) return PT_NON_FINITE;
        s += fabs(((double)(w[i])));
    }
    double g = s / ((double)(n));
    if (fit == PTR_FIT_LEAST_SQUARES) {
        // For a fixed set of k non-zeros the best gamma is their mean |w| and the error is
        // sum w^2 - (sum of those |w|)^2 / k, so the best set is the k largest |w| and the best k maximizes P_k^2 / k.
        for (size_t i = 0; i < n; ++i) scratch[i] = fabs(w[i]);
        qsort(scratch, n, sizeof(float), cmp_desc);
        double p = 0.0, best = 0.0; size_t bk = 0; double bp = 0.0;
        for (size_t k = 1; k <= n; ++k) {
            p += ((double)(scratch[k - 1]));
            const double v = p * p / ((double)(k));
            if (v > best) { best = v; bk = k; bp = p; }
        }
        g = bk ? bp / ((double)(bk)) : 0.0;
    } else if (fit == PTR_FIT_LLOYD) {
        for (int it = 0; it < lloyd_iters; ++it) {
            const double thr = 0.5 * g; double sum = 0.0; size_t cnt = 0;
            for (size_t i = 0; i < n; ++i) { const double a = fabs(((double)(w[i]))); if (a > thr) { sum += a; ++cnt; } }
            if (cnt == 0) break;
            const double ng = sum / ((double)(cnt));
            if (ng == g) break;
            g = ng;
        }
    }
    float gf = ((float)(g));
    if (!(gf >= FLT_MIN)) gf = 0.0f;   // subnormal or zero: an exact zero group (no denormal math at inference)
    *gamma = gf;
    if (gf == 0.0f) return PT_OK;
    const double gd = ((double)(gf));
    for (size_t i = 0; i < n; ++i) {
        const double t = ((double)(w[i])) / gd;   // both operands exact in double; the +-0.5 comparison is exact
        int8_t v = 0;
        if (rnd == PTR_ROUND_HALF_EVEN) v = t > 0.5 ? 1 : (t < -0.5 ? -1 : 0);
        else if (rnd == PTR_ROUND_HALF_AWAY) v = t >= 0.5 ? 1 : (t <= -0.5 ? -1 : 0);
        else {
            const double a = (fabs(t) < 1.0 ? fabs(t) : 1.0);
            const double u = ((double)(splitmix64(seed ^ (((uint64_t)(i)) * 0xD1B54A32D192ED03ull)) >> 11)) * (1.0 / 9007199254740992.0);
            v = u < a ? (t > 0 ? 1 : -1) : 0;
        }
        q[i] = v;
    }
    return PT_OK;
}

// ------------------------------------------------------------------------------------------------ packings
static bool scales_ok(const float *s, size_t ns) {
    // Same rule as the main path (57cf857): subnormal scales are refused, so no result depends on FTZ/DAZ.
    for (size_t i_ = 0; i_ < ns; ++i_) { const float v = s[i_]; if (!isfinite(v) || v < 0.0f || (v != 0.0f && v < FLT_MIN)) return false; }
    return true;
}
static uint64_t expect_scales(pt_scale_mode m, uint64_t rows, uint64_t cols) {
    return m == PT_PER_TENSOR ? 1 : rows * (cols / PT_BLOCK);
}
static void tl3_encode(int a, int b, int c, uint8_t *idx, uint8_t *sign) {
    const int v = 9 * (a + 1) + 3 * (b + 1) + (c + 1);
    if (v > 13) { *sign = 1; *idx = (uint8_t)(26 - v); } else { *sign = 0; *idx = (uint8_t)v; }
}
static void tl3_decode(uint8_t idx, uint8_t sign, int8_t out[3]) {
    int a = idx / 9 - 1, b = (idx / 3) % 3 - 1, c = idx % 3 - 1;
    if (sign) { a = -a; b = -b; c = -c; }
    out[0] = ((int8_t)(a)); out[1] = ((int8_t)(b)); out[2] = ((int8_t)(c));
}
uint64_t ptr_tl3_offset(uint64_t tile, uint64_t nb, uint64_t b, int t) {
    return ((tile * nb + b) * ((uint64_t)(PTR_TL3_TRIPLES)) + ((uint64_t)(t))) * ((uint64_t)(PTR_TL3_TRIPLE_BYTES));
}

pt_status ptr_pack_b3b(const pt_tensor *i2, ptr_packed *out) {
    ptr_packed_free(out);
    pt_view v; pt_status st = pt_view_of(i2, &v);
    if (st != PT_OK) return st;
    if (i2->packing != PT_I2) return PT_BAD_ARGUMENT;
    const uint64_t nb = i2->cols / PT_BLOCK;
    const size_t ncodes = (size_t)(i2->rows * nb * PTR_B3B_BLOCK_BYTES);
    int8_t *q = (int8_t *)calloc((size_t)i2->cols, 1);
    uint8_t *codes = (uint8_t *)calloc(ncodes ? ncodes : 1, 1);
    if (!q || !codes) { free(q); free(codes); return PT_TOO_LARGE; }
    for (uint64_t r = 0; r < i2->rows; ++r) {
        st = pt_unpack_row(i2->codes + r * v.row_bytes, i2->cols, PT_I2, q);
        if (st != PT_OK) { free(q); free(codes); return st; }
        for (uint64_t b = 0; b < nb; ++b) {
            uint8_t* dst = codes + (r * nb + b) * PTR_B3B_BLOCK_BYTES;
            for (int j = 0; j < PTR_B3B_BLOCK_BYTES; ++j) {
                unsigned val = 0, mul = 1;
                for (int k = 0; k < 5; ++k) {
                    const int idx = 26 * k + j;
                    const unsigned t = idx < PT_BLOCK ? ((unsigned)(q[((size_t)(b * PT_BLOCK + ((uint64_t)(idx))))] + 1)) : 1u;
                    val += t * mul; mul *= 3;
                }
                dst[j] = ((uint8_t)(val));
            }
        }
    }
    out->kind = PTR_B3B; out->scale_mode = i2->scale_mode; out->rows = i2->rows; out->cols = i2->cols;
    free(q);
    out->codes = codes; out->codes_len = ncodes; out->scales = dup_scales(i2->scales, i2->scales_len); out->scales_len = i2->scales_len;
    return PT_OK;
}

pt_status ptr_pack_tl3(const pt_tensor *i2, ptr_packed *out) {
    ptr_packed_free(out);
    pt_view v; pt_status st = pt_view_of(i2, &v);
    if (st != PT_OK) return st;
    if (i2->packing != PT_I2 || i2->rows % PTR_TL3_TILE_ROWS != 0) return PT_BAD_ARGUMENT;
    const uint64_t nb = i2->cols / PT_BLOCK, tiles = i2->rows / PTR_TL3_TILE_ROWS;
    const size_t ncodes = (size_t)(tiles * nb * PTR_TL3_BLOCK_BYTES);
    int8_t *q = (int8_t *)calloc((size_t)i2->cols * PTR_TL3_TILE_ROWS, 1);
    uint8_t *codes = (uint8_t *)calloc(ncodes ? ncodes : 1, 1);
    if (!q || !codes) { free(q); free(codes); return PT_TOO_LARGE; }
    for (uint64_t tile = 0; tile < tiles; ++tile) {
        for (int r = 0; r < PTR_TL3_TILE_ROWS; ++r) {
            st = pt_unpack_row(i2->codes + (tile * PTR_TL3_TILE_ROWS + ((uint64_t)(r))) * v.row_bytes, i2->cols,
                                     PT_I2, q + ((size_t)(r)) * ((size_t)(i2->cols)));
            if (st != PT_OK) { free(q); free(codes); return st; }
        }
        for (uint64_t b = 0; b < nb; ++b)
            for (int t = 0; t < PTR_TL3_TRIPLES; ++t) {
                uint8_t* dst = codes + ptr_tl3_offset(tile, nb, b, t);
                for (int r = 0; r < PTR_TL3_TILE_ROWS; ++r) {
                    const int8_t* qr = q + ((size_t)(r)) * ((size_t)(i2->cols)) + ((size_t)(b * PT_BLOCK));
                    const int a = qr[3 * t], bb = qr[3 * t + 1], c = (3 * t + 2) < PT_BLOCK ? qr[3 * t + 2] : 0;
                    uint8_t idx, sign; tl3_encode(a, bb, c, &idx, &sign);
                    if (r < 16) dst[r] = ((uint8_t)(dst[r] | idx)); else dst[r - 16] = ((uint8_t)(dst[r - 16] | (idx << 4)));
                    if (sign) dst[16 + r / 8] = ((uint8_t)(dst[16 + r / 8] | (1u << (r % 8))));
                }
            }
    }
    out->kind = PTR_TL3; out->scale_mode = i2->scale_mode; out->rows = i2->rows; out->cols = i2->cols;
    free(q);
    out->codes = codes; out->codes_len = ncodes; out->scales = dup_scales(i2->scales, i2->scales_len); out->scales_len = i2->scales_len;
    return PT_OK;
}

pt_status ptr_validate(const ptr_packed *t) {
    if (t->rows == 0 || t->cols == 0 || t->cols % PT_BLOCK != 0) return PT_BAD_ARGUMENT;
    if (t->rows > PT_HARD_MAX_ROWS || t->cols > PT_HARD_MAX_COLS) return PT_TOO_LARGE;
    if (t->scale_mode != PT_PER_TENSOR && t->scale_mode != PT_PER_BLOCK) return PT_BAD_ARGUMENT;
    if (t->scales_len != expect_scales(t->scale_mode, t->rows, t->cols)) return PT_BAD_ARGUMENT;
    if (!scales_ok(t->scales, t->scales_len)) return PT_BAD_SCALE;
    const uint64_t nb = t->cols / PT_BLOCK;
    if (t->kind == PTR_B3B) {
        if (t->codes_len != t->rows * nb * PTR_B3B_BLOCK_BYTES) return PT_BAD_ARGUMENT;
        for (uint64_t i = 0; i < t->codes_len; ++i) {
            const uint8_t c = t->codes[((size_t)(i))];
            if (c > 242) return PT_BAD_CODE;
            const int j = ((int)(i % PTR_B3B_BLOCK_BYTES));
            if (j >= 24 && c / 81 != 1) return PT_BAD_CODE;   // slots past weight 127 must be the zero weight
        }
        return PT_OK;
    }
    if (t->kind != PTR_TL3) return PT_BAD_ARGUMENT;
    if (t->rows % PTR_TL3_TILE_ROWS != 0) return PT_BAD_ARGUMENT;
    const uint64_t tiles = t->rows / PTR_TL3_TILE_ROWS;
    if (t->codes_len != tiles * nb * PTR_TL3_BLOCK_BYTES) return PT_BAD_ARGUMENT;
    for (uint64_t tile = 0; tile < tiles; ++tile)
        for (uint64_t b = 0; b < nb; ++b)
            for (int tr = 0; tr < PTR_TL3_TRIPLES; ++tr) {
                const uint8_t* p = t->codes + ptr_tl3_offset(tile, nb, b, tr);
                for (int r = 0; r < PTR_TL3_TILE_ROWS; ++r) {
                    const uint8_t idx = r < 16 ? (p[r] & 15) : (p[r - 16] >> 4);
                    const uint8_t sign = (p[16 + r / 8] >> (r % 8)) & 1;
                    if (idx > 13) return PT_BAD_CODE;
                    if (idx == 13 && sign) return PT_BAD_CODE;            // non-canonical zero
                    if (tr == PTR_TL3_TRIPLES - 1 && idx % 3 != 1) return PT_BAD_CODE;   // padding weight not zero
                }
            }
    return PT_OK;
}

pt_status ptr_unpack_row(const ptr_packed *t, uint64_t row, int8_t* q) {
    if (!q || row >= t->rows || t->cols % PT_BLOCK != 0 || t->cols == 0) return PT_BAD_ARGUMENT;
    const uint64_t nb = t->cols / PT_BLOCK;
    if (t->kind == PTR_B3B) {
        if (t->codes_len != t->rows * nb * PTR_B3B_BLOCK_BYTES) return PT_BAD_ARGUMENT;
        for (uint64_t b = 0; b < nb; ++b) {
            const uint8_t* s = t->codes + (row * nb + b) * PTR_B3B_BLOCK_BYTES;
            for (int j = 0; j < PTR_B3B_BLOCK_BYTES; ++j) {
                unsigned v = s[j];
                if (v > 242) return PT_BAD_CODE;
                for (int k = 0; k < 5; ++k) {
                    const int idx = 26 * k + j;
                    if (idx < PT_BLOCK) q[b * PT_BLOCK + ((uint64_t)(idx))] = ((int8_t)(((int)(v % 3)) - 1));
                    v /= 3;
                }
            }
        }
        return PT_OK;
    }
    if (t->rows % PTR_TL3_TILE_ROWS != 0 || t->codes_len != (t->rows / PTR_TL3_TILE_ROWS) * nb * PTR_TL3_BLOCK_BYTES) return PT_BAD_ARGUMENT;
    const uint64_t tile = row / PTR_TL3_TILE_ROWS; const int r = ((int)(row % PTR_TL3_TILE_ROWS));
    for (uint64_t b = 0; b < nb; ++b)
        for (int tr = 0; tr < PTR_TL3_TRIPLES; ++tr) {
            const uint8_t* p = t->codes + ptr_tl3_offset(tile, nb, b, tr);
            const uint8_t idx = r < 16 ? (p[r] & 15) : (p[r - 16] >> 4);
            const uint8_t sign = (p[16 + r / 8] >> (r % 8)) & 1;
            if (idx > 13) return PT_BAD_CODE;
            int8_t d[3]; tl3_decode(idx, sign, d);
            for (int k = 0; k < 3; ++k) { const int w = 3 * tr + k; if (w < PT_BLOCK) q[b * PT_BLOCK + ((uint64_t)(w))] = d[k]; }
        }
    return PT_OK;
}

static bool act_ok(const pt_act_row *x, uint64_t cols) {
    return x->n == cols && x->q_len == cols && x->bsum_len == cols / PT_BLOCK;
}

pt_status ptr_prepare_b3b(const pt_act_row *x, ptr_b3b_act *out) {
    ptr_b3b_act_free(out);
    if (x->n == 0 || x->n % PT_BLOCK != 0 || !act_ok(x, x->n)) return PT_BAD_ARGUMENT;
    const uint64_t nb = x->n / PT_BLOCK;
    out->xp_len = ((size_t)(nb * kB3BActSlots)); out->xp = (int8_t *)calloc(out->xp_len ? out->xp_len : 1, 1); if (!out->xp) return PT_TOO_LARGE;
    for (uint64_t b = 0; b < nb; ++b)
        for (int k = 0; k < 5; ++k)
            for (int j = 0; j < PTR_B3B_BLOCK_BYTES; ++j) {
                const int idx = 26 * k + j;
                if (idx < PT_BLOCK) out->xp[((size_t)(b * kB3BActSlots + ((uint64_t)(k * 32 + j))))] = x->q[((size_t)(b * PT_BLOCK + ((uint64_t)(idx))))];
            }
    return PT_OK;
}

pt_status ptr_prepare_tl3(const pt_act_row *x, ptr_tl3_act *out) {
    ptr_tl3_act_free(out);
    if (x->n == 0 || x->n % PT_BLOCK != 0 || !act_ok(x, x->n)) return PT_BAD_ARGUMENT;
    const uint64_t nb = x->n / PT_BLOCK;
    out->lo_len = ((size_t)(nb * PTR_TL3_TRIPLES * 16)); out->lo = (uint8_t *)calloc(out->lo_len ? out->lo_len : 1, 1);
    out->hi_len = ((size_t)(nb * PTR_TL3_TRIPLES * 16)); out->hi = (int8_t *)calloc(out->hi_len ? out->hi_len : 1, 1); if (!out->lo || !out->hi) { ptr_tl3_act_free(out); return PT_TOO_LARGE; }
    for (uint64_t b = 0; b < nb; ++b)
        for (int t = 0; t < PTR_TL3_TRIPLES; ++t) {
            const int8_t* xb = x->q + b * PT_BLOCK;
            const int x0 = xb[3 * t], x1 = xb[3 * t + 1], x2 = (3 * t + 2) < PT_BLOCK ? xb[3 * t + 2] : 0;
            const size_t base = ((size_t)((b * PTR_TL3_TRIPLES + ((uint64_t)(t))) * 16));
            for (int idx = 0; idx < 14; ++idx) {
                int8_t d[3]; tl3_decode(((uint8_t)(idx)), 0, d);
                const int s = d[0] * x0 + d[1] * x1 + d[2] * x2;   // |s| <= 381: fits int16
                const uint16_t u = ((uint16_t)(((int16_t)(s))));
                out->lo[base + ((size_t)(idx))] = ((uint8_t)(u & 0xFF));
                out->hi[base + ((size_t)(idx))] = ((int8_t)(((uint8_t)(u >> 8))));
            }
        }
    return PT_OK;
}

// ------------------------------------------------------------------------------------------------ kernels
const char* ptr_kernel_name(ptr_kernel k) {
    switch (k) {
        case PTR_K_I2SCALAR: return "I2 scalar (reference)";
        case PTR_K_I2AVX2BIASED: return "I2 AVX2 biased (shipping)";
        case PTR_K_I2AVX2SIGNED: return "I2 AVX2 signed";
        case PTR_K_I2AVX2ZEROSKIP: return "I2 AVX2 biased + zero-skip";
        case PTR_K_B3BSCALAR: return "B3B scalar";
        case PTR_K_B3BAVX2: return "B3B AVX2";
        case PTR_K_TL3SCALAR: return "TL3 scalar";
        case PTR_K_TL3AVX2: return "TL3 AVX2";
    }
    return "unknown";
}
bool ptr_kernel_available(ptr_kernel k) {
    switch (k) {
        case PTR_K_I2SCALAR: case PTR_K_B3BSCALAR: case PTR_K_TL3SCALAR: return true;
        case PTR_K_I2AVX2BIASED: case PTR_K_I2AVX2SIGNED: case PTR_K_I2AVX2ZEROSKIP:
        case PTR_K_B3BAVX2: case PTR_K_TL3AVX2: return pt_tier_supported(PT_AVX2);
    }
    return false;
}

static pt_status finish(float* y, uint64_t n) {
    for (uint64_t i = 0; i < n; ++i)
        if (!isfinite(y[i])) { for (uint64_t j = 0; j < n; ++j) y[j] = 0.0f; return PT_NON_FINITE; }
    return PT_OK;
}
static pt_status fail(float* y, uint64_t n) {
    if (y) for (uint64_t i = 0; i < n; ++i) y[i] = 0.0f;
    return PT_BAD_ARGUMENT;
}

pt_status ptr_matvec_i2(const pt_view *w, const pt_act_row *x, ptr_kernel k, float* y, uint64_t y_len) {
    if (!y || !w->codes || !w->scales_raw || w->packing != PT_I2 || y_len != w->rows || !act_ok(x, w->cols) ||
        !ptr_kernel_available(k))
        return fail(y, y_len);
    for (uint64_t r = 0; r < w->rows; ++r) {
        switch (k) {
            case PTR_K_I2SCALAR: y[r] = pt_dot_row_reference(w, r, x); break;
            case PTR_K_I2AVX2BIASED: y[r] = pt_row_dot_i2_avx2(w, r, x); break;   // the shipping row kernel itself
            case PTR_K_I2AVX2SIGNED: y[r] = ptr_row_i2_signed_avx2(w, r, x); break;
            case PTR_K_I2AVX2ZEROSKIP: y[r] = ptr_row_i2_zeroskip_avx2(w, r, x); break;
            default: return fail(y, y_len);
        }
    }
    return finish(y, y_len);
}

static int32_t b3b_blk(const ptr_packed *w, const ptr_b3b_act *xa, uint64_t row, uint64_t nb, uint64_t b) {
        const uint8_t* c = w->codes + (row * nb + b) * PTR_B3B_BLOCK_BYTES;
        const int8_t* xp = xa->xp + b * kB3BActSlots;
        int32_t s = 0;
        for (int j = 0; j < PTR_B3B_BLOCK_BYTES; ++j) {
            unsigned v = c[j];
            for (int k = 0; k < 5; ++k) { s += (((int)(v % 3)) - 1) * ((int32_t)(xp[k * 32 + j])); v /= 3; }
        }
        return s;
}
static float row_b3b_scalar(const ptr_packed *w, uint64_t row, const pt_act_row *x, const ptr_b3b_act *xa) {
    const uint64_t nb = w->cols / PT_BLOCK;
    if (w->scale_mode == PT_PER_TENSOR) {
        int32_t s = 0;
        for (uint64_t b = 0; b < nb; ++b) s += b3b_blk(w, xa, row, nb, b);
        return pt_tail_tensor(s, w->scales[0], x->scale);
    }
    float acc = 0.0f;
    for (uint64_t b = 0; b < nb; ++b) acc = pt_tail_block_step(acc, b3b_blk(w, xa, row, nb, b), w->scales[((size_t)(row * nb + b))]);
    return acc * x->scale;
}

pt_status ptr_matvec_b3b(const ptr_packed *w, const pt_act_row *x, const ptr_b3b_act *xa, ptr_kernel k, float* y, uint64_t y_len) {
    const uint64_t nb = w->cols / PT_BLOCK;
    if (!y || w->kind != PTR_B3B || y_len != w->rows || w->cols == 0 || w->cols % PT_BLOCK != 0 ||
        !act_ok(x, w->cols) || xa->xp_len != nb * kB3BActSlots || w->codes_len != w->rows * nb * PTR_B3B_BLOCK_BYTES ||
        w->scales_len != expect_scales(w->scale_mode, w->rows, w->cols) || !ptr_kernel_available(k) ||
        (k != PTR_K_B3BSCALAR && k != PTR_K_B3BAVX2))
        return fail(y, y_len);
    for (uint64_t r = 0; r < w->rows; ++r)
        y[r] = k == PTR_K_B3BSCALAR ? row_b3b_scalar(w, r, x, xa) : ptr_row_b3b_avx2(w, r, x, xa);
    return finish(y, y_len);
}

static void tile_tl3_scalar(const ptr_packed *w, uint64_t tile, const pt_act_row *x, const ptr_tl3_act *xa, float* y) {
    const uint64_t nb = w->cols / PT_BLOCK;
    for (int r = 0; r < PTR_TL3_TILE_ROWS; ++r) {
        const uint64_t row = tile * PTR_TL3_TILE_ROWS + ((uint64_t)(r));
        int32_t tot = 0; float acc = 0.0f;
        for (uint64_t b = 0; b < nb; ++b) {
            int32_t s = 0;
            for (int t = 0; t < PTR_TL3_TRIPLES; ++t) {
                const uint8_t* p = w->codes + ptr_tl3_offset(tile, nb, b, t);
                const uint8_t idx = r < 16 ? (p[r] & 15) : (p[r - 16] >> 4);
                const uint8_t sign = (p[16 + r / 8] >> (r % 8)) & 1;
                const size_t e = ((size_t)((b * PTR_TL3_TRIPLES + ((uint64_t)(t))) * 16 + idx));
                const int16_t v = ((int16_t)(((uint16_t)(xa->lo[e])) | ((uint16_t)(((uint16_t)(((uint8_t)(xa->hi[e])))) << 8))));
                s += sign ? -((int32_t)(v)) : ((int32_t)(v));
            }
            if (w->scale_mode == PT_PER_TENSOR) tot += s;
            else acc = pt_tail_block_step(acc, s, w->scales[((size_t)(row * nb + b))]);
        }
        y[r] = w->scale_mode == PT_PER_TENSOR ? pt_tail_tensor(tot, w->scales[0], x->scale) : acc * x->scale;
    }
}

pt_status ptr_matvec_tl3(const ptr_packed *w, const pt_act_row *x, const ptr_tl3_act *xa, ptr_kernel k, float* y, uint64_t y_len) {
    const uint64_t nb = w->cols / PT_BLOCK;
    if (!y || w->kind != PTR_TL3 || y_len != w->rows || w->rows % PTR_TL3_TILE_ROWS != 0 || w->cols == 0 ||
        w->cols % PT_BLOCK != 0 || !act_ok(x, w->cols) || xa->lo_len != nb * PTR_TL3_TRIPLES * 16 ||
        xa->hi_len != nb * PTR_TL3_TRIPLES * 16 ||
        w->codes_len != (w->rows / PTR_TL3_TILE_ROWS) * nb * PTR_TL3_BLOCK_BYTES ||
        w->scales_len != expect_scales(w->scale_mode, w->rows, w->cols) || !ptr_kernel_available(k) ||
        (k != PTR_K_TL3SCALAR && k != PTR_K_TL3AVX2))
        return fail(y, y_len);
    for (uint64_t tile = 0; tile < w->rows / PTR_TL3_TILE_ROWS; ++tile) {
        if (k == PTR_K_TL3SCALAR) tile_tl3_scalar(w, tile, x, xa, y + tile * PTR_TL3_TILE_ROWS);
        else ptr_tile_tl3_avx2(w, tile, x, xa, y + tile * PTR_TL3_TILE_ROWS);
    }
    return finish(y, y_len);
}

pt_status ptr_decode_row_i2_avx2(const pt_view *w, uint64_t row, int8_t* q) {
    if (!q || !w->codes || w->packing != PT_I2 || row >= w->rows || !pt_tier_supported(PT_AVX2)) return PT_BAD_ARGUMENT;
    ptr_decode_i2_avx2(w->codes + row * w->row_bytes, w->cols / PT_BLOCK, q);
    return PT_OK;
}
pt_status ptr_decode_row_b3b_avx2(const ptr_packed *w, uint64_t row, int8_t* q) {
    const uint64_t nb = w->cols / PT_BLOCK;
    if (!q || w->kind != PTR_B3B || row >= w->rows || w->codes_len != w->rows * nb * PTR_B3B_BLOCK_BYTES ||
        !pt_tier_supported(PT_AVX2))
        return PT_BAD_ARGUMENT;
    ptr_decode_b3b_avx2(w, row, q);
    return PT_OK;
}

// ------------------------------------------------------------------------------------------------ softmax
const char* ptr_exp2_name(ptr_exp2 m) {
    switch (m) {
        case PTR_EXP2_TABLE256: return "256-entry table (bin-centred)";
        case PTR_EXP2_TABLE64LERP: return "64-entry table + linear interpolation";
        case PTR_EXP2_POLY3: return "degree-3 polynomial (minimax relative)";
    }
    return "unknown";
}
// Degree-3 fit of 2^f on [0, 1), minimax in relative error (Lawson iteration, our own fit), Q30.
static const int64_t kPoly3[4] = {1073661380, 747146361, 242737318, 83777698};

uint32_t ptr_exp2_frac_q30(uint32_t f, ptr_exp2 m) {
    if (f > 65535u) f = 65535u;   // out of contract: clamp, never read past a table
    switch (m) {
        case PTR_EXP2_TABLE256: return kExp2T256[f >> 8];
        case PTR_EXP2_TABLE64LERP: {
            const uint32_t i = f >> 10, r = f & 1023u;
            const int64_t a = kExp2T64[i], b = kExp2T64[i + 1];
            return ((uint32_t)(a + ptr_rshift_rne((b - a) * ((int64_t)(r)), 10)));
        }
        case PTR_EXP2_POLY3: {
            const int64_t x = ((int64_t)(f)) << 14;                  // Q30, < 2^30
            int64_t p = kPoly3[3];                               // every product below is < 2^62
            p = kPoly3[2] + ptr_rshift_rne(p * x, 30);
            p = kPoly3[1] + ptr_rshift_rne(p * x, 30);
            p = kPoly3[0] + ptr_rshift_rne(p * x, 30);
            return ((uint32_t)(p));
        }
    }
    return 1u << 30;
}

pt_status ptr_softmax_fixed(const int32_t* z, size_t n, ptr_exp2 m, int out_bits, uint32_t* p) {
    if (p && n > 0 && n <= PTR_MAX_SOFTMAX) memset(p, 0, n * sizeof(uint32_t));
    if (!z || !p || n == 0 || n > PTR_MAX_SOFTMAX || ((uint8_t)(m)) > 2 || out_bits < 8 || out_bits > 30) return PT_BAD_ARGUMENT;
    int32_t mx = z[0];
    for (size_t i = 1; i < n; ++i) mx = (z[i] > mx ? z[i] : mx);
    static const int64_t kFloor = -(((int64_t)(64)) << 16);   // below -64.0 the weight is exactly 0
    uint64_t sum = 0;                                   // each e <= 2^30, n <= 2^20: sum <= 2^50
    for (size_t i = 0; i < n; ++i) {
        const int64_t d = ((int64_t)(z[i])) - ((int64_t)(mx));  // in [-2^32, 0]
        uint32_t e = 0;
        if (d >= kFloor) {
            const int64_t yq = ptr_rshift_rne(d * ((int64_t)(kLog2eQ30)), 30);   // |d * log2e| < 2^53
            const int64_t a = -yq;                       // >= 0, < 2^23
            const int64_t ni = a >> 16, fr = a & 0xFFFF;
            int64_t v; int64_t sh;
            if (fr == 0) { v = ((int64_t)(1)) << 30; sh = ni; }
            else { v = ptr_exp2_frac_q30(((uint32_t)(65536 - fr)), m); sh = ni + 1; }
            e = sh >= 40 ? 0u : ((uint32_t)(ptr_rshift_rne(v, ((int)(sh)))));
        }
        p[i] = e;
        sum += e;
    }
    if (sum == 0) { memset(p, 0, n * sizeof(uint32_t)); return PT_BAD_ARGUMENT; }   // cannot happen: max gives 2^30
    // e <= 2^30 and out_bits <= 30, so e << out_bits <= 2^60; sum >= 2^30, so each p <= 2^out_bits.
    for (size_t i = 0; i < n; ++i) p[i] = ((uint32_t)(div_rne_u64(((uint64_t)(p[i])) << out_bits, sum)));
    return PT_OK;
}

// ------------------------------------------------------------------------------------------------ RMSNorm
uint32_t ptr_rsqrt_q30(uint32_t u, int steps) {
    if (u < (1u << 30)) u = 1u << 30;   // out of contract: clamp into [1, 4)
    if (steps < 0) steps = 0;
    if (steps > 3) steps = 3;
    const uint32_t i = u < (1u << 31) ? ((u - (1u << 30)) >> 25) : 32u + ((u - (1u << 31)) >> 26);
    int64_t y = kRsqrtSeed64[i];                     // in (2^29, 2^30]
    for (int s = 0; s < steps; ++s) {
        // y <- y (3 - u y^2) / 2. y <= 2^30, so y*y <= 2^60; u < 2^32 and y2 <= 2^30, so u*y2 < 2^62;
        // f <= 3 * 2^30, so y*f < 2^62. Every intermediate fits int64.
        const int64_t y2 = ptr_rshift_rne(y * y, 30);
        const int64_t t = ptr_rshift_rne(((int64_t)(u)) * y2, 30);
        int64_t f = (((int64_t)(3)) << 30) - t;
        if (f < 0) f = 0;
        y = ptr_rshift_rne(y * f, 31);
        y = min64(max64(y, ((int64_t)(1)) << 29), ((int64_t)(1)) << 30);
    }
    return ((uint32_t)(y));
}

pt_status ptr_rmsnorm_q16(const int16_t* x, size_t n, uint32_t eps_q8, int32_t* y) {
    if (y && n > 0 && n <= PTR_MAX_NORM) memset(y, 0, n * sizeof(int32_t));
    if (!x || !y || n == 0 || n > PTR_MAX_NORM || eps_q8 == 0) return PT_BAD_ARGUMENT;
    // Bounds: |x| <= 32767 and n <= 2^20, so ss <= 32767^2 * 2^20 < 2^50.
    int64_t ss = 0;
    for (size_t i = 0; i < n; ++i) {
        if (x[i] == INT16_MIN) return PT_BAD_ARGUMENT;   // symmetric range only
        ss += ((int64_t)(x[i])) * ((int64_t)(x[i]));
    }
    // Mean with S fractional bits, S even (so the square root splits exactly) and as large as fits:
    // ss << S < 2^62, S in [12, 30] because ss < 2^50. eps_q8 << (S - 8) <= 2^32 * 2^22 = 2^54, so v < 2^63.
    int lss = 0; for (uint64_t t = ((uint64_t)(ss)); t; t >>= 1) ++lss;
    int S = 30;
    while (S > 8 && lss + S > 62) S -= 2;
    const uint64_t v = div_rne_u64(((uint64_t)(ss)) << S, ((uint64_t)(n))) + (((uint64_t)(eps_q8)) << (S - 8));   // >= 2^(S-8)
    int len = 0; for (uint64_t t = v; t; t >>= 1) ++len;                                                // 1..63
    // Pick an even shift 2k so that u = v * 2^-2k lands in [2^30, 2^32).
    const int two_k = ((len - 31) % 2 == 0) ? len - 31 : len - 32;
    const uint64_t u = two_k >= 0 ? (v >> two_k) : (v << (-two_k));   // truncation: relative error < 2^-30
    const int k = two_k / 2;                                            // two_k is even, so this is exact
    const int64_t R = ptr_rsqrt_q30(((uint32_t)(u)), 2);                        // 1/sqrt(u) = R * 2^-45
    // mean = v * 2^-S, so y = x * 2^(S/2) / sqrt(v) = x * R * 2^(S/2 - 45 - k); in Q16 the right shift is
    // 29 + k - S/2. v >= 2^(S-8) gives k >= S/2 - 19.5, so the shift is >= 9; k <= 16 and S >= 12 keep it <= 39.
    const int sh = 29 + k - S / 2;
    for (size_t i = 0; i < n; ++i) {
        int64_t r = ptr_rshift_rne(((int64_t)(x[i])) * R, sh);           // |x * R| < 2^45
        // |x| / rms <= sqrt(n) <= 2^10, so |y| <= 2^26 in Q16; clamp anyway (safe state, never reached).
        r = min64(max64(r, -(((int64_t)(1)) << 30)), ((int64_t)(1)) << 30);
        y[i] = ((int32_t)(r));
    }
    return PT_OK;
}




