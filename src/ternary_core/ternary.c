/* Bolt PCHIE (C port) - ternary weights and int8 activations: format, quantizers, scalar reference, dispatch.
 * Port of src/pchie_ternary.cpp; same rules, same float operations in the same order.
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "ternary_internal.h"
#include "pchie_c/g4_kernels.h" /* pchie_round_half_even = round_half_even_f32 */
#include <float.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#if PCHIE_TERNARY_ARM64 && defined(__linux__)
#include <sys/auxv.h>
#endif
#if PCHIE_TERNARY_X86
#if defined(_MSC_VER)
#include <intrin.h>
#include <immintrin.h>
#else
#include <cpuid.h>
#endif
#endif

const char *pt_status_name(pt_status s) {
    switch (s) {
        case PT_OK: return "ok";
        case PT_BAD_ARGUMENT: return "bad argument";
        case PT_TOO_LARGE: return "too large";
        case PT_TRUNCATED: return "truncated";
        case PT_BAD_MAGIC: return "bad magic";
        case PT_BAD_VERSION: return "bad version";
        case PT_BAD_HEADER: return "bad header";
        case PT_BAD_CHECKSUM: return "bad checksum";
        case PT_BAD_CODE: return "bad code";
        case PT_BAD_SCALE: return "bad scale";
        case PT_NON_FINITE: return "non-finite value";
    }
    return "unknown";
}

const char *pt_tier_name(pt_tier t) {
    switch (t) {
        case PT_SCALAR: return "scalar";
        case PT_SSSE3: return "ssse3";
        case PT_AVX2: return "avx2";
        case PT_NEON: return "neon";
    }
    return "unknown";
}

pt_limits pt_default_limits(void) {
    pt_limits l;
    l.max_rows = UINT64_C(1) << 18;
    l.max_cols = UINT64_C(1) << 16;
    l.max_bytes = UINT64_C(1) << 30;
    return l;
}

uint64_t pt_fnv1a64(const uint8_t *p, size_t n, uint64_t h) {
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

uint64_t pt_row_bytes_for(pt_packing p, uint64_t cols) {
    if (cols == 0 || cols % PT_BLOCK != 0 || cols > PT_HARD_MAX_COLS) return 0;
    if (p == PT_I2) return cols / 4;
    if (p == PT_B3) return (cols + 4) / 5;
    return 0;
}

void pt_tensor_init(pt_tensor *t) {
    memset(t, 0, sizeof *t);
    t->packing = PT_I2;
    t->scale_mode = PT_PER_TENSOR;
}
void pt_tensor_free(pt_tensor *t) {
    if (!t) return;
    free(t->codes);
    free(t->scales);
    pt_tensor_init(t);
}
uint64_t pt_tensor_row_bytes(const pt_tensor *t) { return pt_row_bytes_for(t->packing, t->cols); }
float pt_view_scale_at(const pt_view *v, uint64_t i) { return pt_load_f32_le(v->scales_raw + 4 * i); }

void pt_act_init(pt_act_row *a) { memset(a, 0, sizeof *a); }
void pt_act_free(pt_act_row *a) {
    if (!a) return;
    free(a->q);
    free(a->bsum);
    pt_act_init(a);
}

static bool valid_packing(uint8_t p) { return p == (uint8_t)PT_I2 || p == (uint8_t)PT_B3; }
static bool valid_mode(uint8_t m) { return m == (uint8_t)PT_PER_TENSOR || m == (uint8_t)PT_PER_BLOCK; }

static pt_status check_shape(uint64_t rows, uint64_t cols, const pt_limits *lim) {
    if (rows == 0 || cols == 0 || cols % PT_BLOCK != 0) return PT_BAD_ARGUMENT;
    if (rows > PT_HARD_MAX_ROWS || cols > PT_HARD_MAX_COLS || rows > lim->max_rows || cols > lim->max_cols)
        return PT_TOO_LARGE;
    return PT_OK;
}
static uint64_t scale_count(pt_scale_mode m, uint64_t rows, uint64_t cols) {
    return m == PT_PER_TENSOR ? 1 : rows * (cols / PT_BLOCK);
}

/* ---- packing ---- */
pt_status pt_pack_row(const int8_t *q, uint64_t cols, pt_packing p, uint8_t *dst) {
    if (!q || !dst || pt_row_bytes_for(p, cols) == 0) return PT_BAD_ARGUMENT;
    for (uint64_t i = 0; i < cols; ++i)
        if (q[i] < -1 || q[i] > 1) return PT_BAD_CODE;
    if (p == PT_I2) {
        for (uint64_t b = 0; b < cols / PT_BLOCK; ++b) {
            const int8_t *qb = q + b * PT_BLOCK;
            uint8_t *db = dst + b * PT_BLOCK_BYTES;
            for (int j = 0; j < PT_BLOCK_BYTES; ++j) {
                uint8_t byte = 0;
                for (int k = 0; k < 4; ++k) byte = (uint8_t)(byte | ((uint8_t)(qb[k * 32 + j] + 1) << (2 * k)));
                db[j] = byte;
            }
        }
    } else {
        const uint64_t nbytes = (cols + 4) / 5;
        for (uint64_t i = 0; i < nbytes; ++i) {
            unsigned v = 0, mul = 1;
            for (int k = 0; k < 5; ++k) {
                const uint64_t idx = i * 5 + (uint64_t)k;
                const unsigned t = idx < cols ? (unsigned)(q[idx] + 1) : 1u;
                v += t * mul;
                mul *= 3;
            }
            dst[i] = (uint8_t)v;
        }
    }
    return PT_OK;
}

static bool decode_b3_byte(uint8_t byte, int8_t out[5]) {
    if (byte > 242) return false;
    unsigned v = byte;
    for (int k = 0; k < 5; ++k) {
        out[k] = (int8_t)((int)(v % 3) - 1);
        v /= 3;
    }
    return true;
}

pt_status pt_unpack_row(const uint8_t *src, uint64_t cols, pt_packing p, int8_t *q) {
    if (!src || !q || pt_row_bytes_for(p, cols) == 0) return PT_BAD_ARGUMENT;
    if (p == PT_I2) {
        for (uint64_t b = 0; b < cols / PT_BLOCK; ++b) {
            const uint8_t *sb = src + b * PT_BLOCK_BYTES;
            for (int j = 0; j < PT_BLOCK_BYTES; ++j)
                for (int k = 0; k < 4; ++k) {
                    const int code = (sb[j] >> (2 * k)) & 3;
                    if (code == 3) return PT_BAD_CODE;
                    q[b * PT_BLOCK + (uint64_t)(k * 32 + j)] = (int8_t)(code - 1);
                }
        }
    } else {
        const uint64_t nbytes = (cols + 4) / 5;
        for (uint64_t i = 0; i < nbytes; ++i) {
            int8_t t[5];
            if (!decode_b3_byte(src[i], t)) return PT_BAD_CODE;
            for (int k = 0; k < 5; ++k) {
                const uint64_t idx = i * 5 + (uint64_t)k;
                if (idx < cols) q[idx] = t[k];
                else if (t[k] != 0) return PT_BAD_CODE;
            }
        }
    }
    return PT_OK;
}

static pt_status validate_codes(const uint8_t *codes, uint64_t rows, uint64_t cols, pt_packing p) {
    const uint64_t rb = pt_row_bytes_for(p, cols);
    if (p == PT_I2) {
        const uint64_t n = rows * rb;
        for (uint64_t i = 0; i < n; ++i) {
            const uint8_t b = codes[i];
            if ((b & (b >> 1) & 0x55u) != 0) return PT_BAD_CODE;
        }
        return PT_OK;
    }
    const uint64_t tail = cols % 5;
    for (uint64_t r = 0; r < rows; ++r) {
        const uint8_t *row = codes + r * rb;
        for (uint64_t i = 0; i < rb; ++i)
            if (row[i] > 242) return PT_BAD_CODE;
        if (tail != 0) {
            int8_t t[5];
            decode_b3_byte(row[rb - 1], t);
            for (uint64_t k = tail; k < 5; ++k)
                if (t[k] != 0) return PT_BAD_CODE;
        }
    }
    return PT_OK;
}

/* ---- quantizers ---- */
static float absmean(const float *W, uint64_t start, uint64_t stride_rows, uint64_t len_cols, uint64_t r0, uint64_t r1) {
    double s = 0.0;
    for (uint64_t r = r0; r < r1; ++r)
        for (uint64_t c = 0; c < len_cols; ++c) s += fabs((double)W[r * stride_rows + start + c]);
    const double cnt = (double)(r1 - r0) * (double)len_cols;
    const float g = (float)(s / cnt);
    return g >= FLT_MIN ? g : 0.0f;
}

pt_status pt_quantize_absmean(const float *W, uint64_t rows, uint64_t cols, pt_scale_mode mode, pt_packing packing,
                              pt_tensor *out, const pt_limits *limp) {
    const pt_limits lim = limp ? *limp : pt_default_limits();
    pt_tensor_free(out);
    if (!W || !valid_packing((uint8_t)packing) || !valid_mode((uint8_t)mode)) return PT_BAD_ARGUMENT;
    pt_status st = check_shape(rows, cols, &lim);
    if (st != PT_OK) return st;
    const uint64_t rb = pt_row_bytes_for(packing, cols);
    if (rows * rb > lim.max_bytes) return PT_TOO_LARGE;
    const uint64_t n = rows * cols;
    for (uint64_t i = 0; i < n; ++i)
        if (!isfinite(W[i])) return PT_NON_FINITE;
    const uint64_t nb = cols / PT_BLOCK;
    const size_t ns = (size_t)scale_count(mode, rows, cols);
    float *scales = (float *)calloc(ns, sizeof(float));
    int8_t *q = (int8_t *)calloc((size_t)cols, 1);
    uint8_t *codes = (uint8_t *)calloc((size_t)(rows * rb), 1);
    if (!scales || !q || !codes) {
        free(scales); free(q); free(codes);
        return PT_TOO_LARGE;
    }
    if (mode == PT_PER_TENSOR) scales[0] = absmean(W, 0, cols, cols, 0, rows);
    else
        for (uint64_t r = 0; r < rows; ++r)
            for (uint64_t b = 0; b < nb; ++b) scales[(size_t)(r * nb + b)] = absmean(W, b * PT_BLOCK, cols, PT_BLOCK, r, r + 1);
    for (uint64_t r = 0; r < rows; ++r) {
        for (uint64_t c = 0; c < cols; ++c) {
            const float g = mode == PT_PER_TENSOR ? scales[0] : scales[(size_t)(r * nb + c / PT_BLOCK)];
            int8_t v = 0;
            if (g > 0.0f) {
                const double t = (double)W[r * cols + c] / (double)g;
                v = t > 0.5 ? 1 : (t < -0.5 ? -1 : 0);
            }
            q[c] = v;
        }
        st = pt_pack_row(q, cols, packing, codes + r * rb);
        if (st != PT_OK) {
            free(scales); free(q); free(codes);
            return st;
        }
    }
    free(q);
    out->packing = packing;
    out->scale_mode = mode;
    out->rows = rows;
    out->cols = cols;
    out->codes = codes;
    out->codes_len = (size_t)(rows * rb);
    out->scales = scales;
    out->scales_len = ns;
    return PT_OK;
}

pt_status pt_quantize_activations(const float *x, uint64_t n, pt_act_row *out) {
    pt_act_free(out);
    if (!x || n == 0 || n % PT_BLOCK != 0) return PT_BAD_ARGUMENT;
    if (n > PT_HARD_MAX_COLS) return PT_TOO_LARGE;
    out->q = (int8_t *)calloc((size_t)n, 1);
    out->bsum = (int32_t *)calloc((size_t)(n / PT_BLOCK), sizeof(int32_t));
    if (!out->q || !out->bsum) {
        pt_act_free(out);
        return PT_TOO_LARGE;
    }
    out->n = n;
    out->q_len = n;
    out->bsum_len = n / PT_BLOCK;
    float amax = 0.0f;
    for (uint64_t i = 0; i < n; ++i) {
        if (!isfinite(x[i])) {
            out->scale = 0.0f;
            return PT_NON_FINITE;
        }
        const float a = fabsf(x[i]);
        if (a > amax) amax = a;
    }
    if (amax == 0.0f) return PT_OK;
    const float iscale = 127.0f / amax;
    out->scale = amax / 127.0f;
    for (uint64_t i = 0; i < n; ++i) {
        int32_t v = pchie_round_half_even(x[i] * iscale);
        if (v > 127) v = 127;
        if (v < -127) v = -127;
        out->q[i] = (int8_t)v;
        out->bsum[i / PT_BLOCK] += v;
    }
    return PT_OK;
}

/* ---- serialization (header layout in the original source) ---- */
enum { K_HEADER_BYTES = 96, K_VERSION = 1, K_ACT_PER_ROW_ABSMAX = 1 };
static void put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_u32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
static void put_u64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
static uint16_t get_u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get_u32(const uint8_t *p) { uint32_t v = 0; for (int i = 3; i >= 0; --i) v = (v << 8) | p[i]; return v; }
static uint64_t get_u64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; --i) v = (v << 8) | p[i]; return v; }
static uint64_t round_up32(uint64_t v) { return (v + 31) & ~(uint64_t)31; }

uint8_t *pt_serialize(const pt_tensor *t, size_t *len) {
    const uint64_t ns = t->scales_len;
    const uint64_t codes_off = round_up32(K_HEADER_BYTES + 4 * ns);
    const size_t total = (size_t)(codes_off + t->codes_len);
    uint8_t *h = (uint8_t *)calloc(total ? total : 1, 1);
    if (!h) return NULL;
    memcpy(h, "PTN1", 4);
    put_u16(h + 4, K_VERSION);
    h[6] = (uint8_t)t->packing;
    h[7] = (uint8_t)t->scale_mode;
    put_u32(h + 8, K_HEADER_BYTES);
    put_u32(h + 12, K_ACT_PER_ROW_ABSMAX);
    put_u64(h + 16, t->rows);
    put_u64(h + 24, t->cols);
    put_u64(h + 32, K_HEADER_BYTES);
    put_u64(h + 40, ns);
    put_u64(h + 48, codes_off);
    put_u64(h + 56, t->codes_len);
    for (uint64_t i = 0; i < ns; ++i) {
        uint32_t u;
        memcpy(&u, &t->scales[i], 4);
        put_u32(h + K_HEADER_BYTES + 4 * i, u);
    }
    if (t->codes_len) memcpy(h + codes_off, t->codes, t->codes_len);
    put_u64(h + 64, pt_fnv1a64(h + K_HEADER_BYTES, total - K_HEADER_BYTES, PT_FNV_OFFSET));
    *len = total;
    return h;
}

static pt_status check_scales(const uint8_t *raw, uint64_t n) {
    for (uint64_t i = 0; i < n; ++i) {
        const float s = pt_load_f32_le(raw + 4 * i);
        if (!isfinite(s) || s < 0.0f) return PT_BAD_SCALE;
        if (s != 0.0f && s < FLT_MIN) return PT_BAD_SCALE;
    }
    return PT_OK;
}

pt_status pt_parse(const uint8_t *buf, size_t len, const pt_limits *limp, pt_view *out) {
    const pt_limits lim = limp ? *limp : pt_default_limits();
    memset(out, 0, sizeof *out);
    out->packing = PT_I2;
    out->scale_mode = PT_PER_TENSOR;
    if (!buf) return PT_BAD_ARGUMENT;
    if ((uint64_t)len > lim.max_bytes) return PT_TOO_LARGE;
    if (len < K_HEADER_BYTES) return PT_TRUNCATED;
    if (memcmp(buf, "PTN1", 4) != 0) return PT_BAD_MAGIC;
    if (get_u16(buf + 4) != K_VERSION) return PT_BAD_VERSION;
    const uint8_t pk = buf[6], md = buf[7];
    if (!valid_packing(pk) || !valid_mode(md)) return PT_BAD_HEADER;
    if (get_u32(buf + 8) != K_HEADER_BYTES || get_u32(buf + 12) != K_ACT_PER_ROW_ABSMAX) return PT_BAD_HEADER;
    for (int i = 72; i < 96; ++i)
        if (buf[i] != 0) return PT_BAD_HEADER;
    const uint64_t rows = get_u64(buf + 16), cols = get_u64(buf + 24);
    const uint64_t s_off = get_u64(buf + 32), s_cnt = get_u64(buf + 40);
    const uint64_t c_off = get_u64(buf + 48), c_bytes = get_u64(buf + 56);
    pt_status st = check_shape(rows, cols, &lim);
    if (st == PT_BAD_ARGUMENT) return PT_BAD_HEADER;
    if (st != PT_OK) return st;
    const pt_packing p = (pt_packing)pk;
    const pt_scale_mode m = (pt_scale_mode)md;
    const uint64_t rb = pt_row_bytes_for(p, cols);
    if (s_off != K_HEADER_BYTES || s_cnt != scale_count(m, rows, cols)) return PT_BAD_HEADER;
    const uint64_t s_end = s_off + 4 * s_cnt;
    if (c_off != round_up32(s_end) || c_bytes != rows * rb) return PT_BAD_HEADER;
    if (c_off > (uint64_t)len || c_bytes != (uint64_t)len - c_off)
        return (uint64_t)len < c_off + c_bytes ? PT_TRUNCATED : PT_BAD_HEADER;
    for (uint64_t i = s_end; i < c_off; ++i)
        if (buf[i] != 0) return PT_BAD_HEADER;
    if (get_u64(buf + 64) != pt_fnv1a64(buf + K_HEADER_BYTES, len - K_HEADER_BYTES, PT_FNV_OFFSET)) return PT_BAD_CHECKSUM;
    st = check_scales(buf + s_off, s_cnt);
    if (st != PT_OK) return st;
    st = validate_codes(buf + c_off, rows, cols, p);
    if (st != PT_OK) return st;
    out->packing = p;
    out->scale_mode = m;
    out->rows = rows;
    out->cols = cols;
    out->codes = buf + c_off;
    out->scales_raw = buf + s_off;
    out->row_bytes = rb;
    return PT_OK;
}

pt_status pt_view_of(const pt_tensor *t, pt_view *out) {
    memset(out, 0, sizeof *out);
    out->packing = PT_I2;
    out->scale_mode = PT_PER_TENSOR;
    if (!valid_packing((uint8_t)t->packing) || !valid_mode((uint8_t)t->scale_mode)) return PT_BAD_ARGUMENT;
    pt_limits lim = pt_default_limits();
    lim.max_rows = PT_HARD_MAX_ROWS;
    lim.max_cols = PT_HARD_MAX_COLS;
    pt_status st = check_shape(t->rows, t->cols, &lim);
    if (st != PT_OK) return st;
    const uint64_t rb = pt_row_bytes_for(t->packing, t->cols);
    if (t->codes_len != t->rows * rb || t->scales_len != scale_count(t->scale_mode, t->rows, t->cols)) return PT_BAD_ARGUMENT;
    st = check_scales((const uint8_t *)t->scales, t->scales_len);
    if (st != PT_OK) return st;
    st = validate_codes(t->codes, t->rows, t->cols, t->packing);
    if (st != PT_OK) return st;
    out->packing = t->packing;
    out->scale_mode = t->scale_mode;
    out->rows = t->rows;
    out->cols = t->cols;
    out->codes = t->codes;
    out->scales_raw = (const uint8_t *)t->scales;
    out->row_bytes = rb;
    return PT_OK;
}

pt_status pt_transcode(const pt_tensor *in, pt_packing to, pt_tensor *out) {
    pt_tensor_free(out);
    pt_view v;
    pt_status st = pt_view_of(in, &v);
    if (st != PT_OK) return st;
    if (!valid_packing((uint8_t)to)) return PT_BAD_ARGUMENT;
    const uint64_t rb = pt_row_bytes_for(to, in->cols);
    int8_t *q = (int8_t *)calloc((size_t)in->cols, 1);
    uint8_t *codes = (uint8_t *)calloc((size_t)(in->rows * rb), 1);
    float *scales = (float *)malloc((in->scales_len ? in->scales_len : 1) * sizeof(float));
    if (!q || !codes || !scales) {
        free(q); free(codes); free(scales);
        return PT_TOO_LARGE;
    }
    for (uint64_t r = 0; r < in->rows; ++r) {
        st = pt_unpack_row(in->codes + r * v.row_bytes, in->cols, in->packing, q);
        if (st == PT_OK) st = pt_pack_row(q, in->cols, to, codes + r * rb);
        if (st != PT_OK) {
            free(q); free(codes); free(scales);
            return st;
        }
    }
    free(q);
    memcpy(scales, in->scales, in->scales_len * sizeof(float));
    out->packing = to;
    out->scale_mode = in->scale_mode;
    out->rows = in->rows;
    out->cols = in->cols;
    out->codes = codes;
    out->codes_len = (size_t)(in->rows * rb);
    out->scales = scales;
    out->scales_len = in->scales_len;
    return PT_OK;
}

/* ---- reference compute ---- */
static bool row_ok(const pt_view *w, uint64_t row, const pt_act_row *x) {
    return w->codes && w->scales_raw && row < w->rows && x->n == w->cols && x->q_len == w->cols &&
           x->bsum_len == w->cols / PT_BLOCK;
}

static int32_t block_isum(const pt_view *w, const uint8_t *rc, const pt_act_row *x, uint64_t b) {
    if (w->packing == PT_I2) return pt_block_dot_i2_reference(rc + b * PT_BLOCK_BYTES, x->q + b * PT_BLOCK);
    int8_t blockq[PT_BLOCK];
    for (int i = 0; i < PT_BLOCK; ++i) {
        const uint64_t idx = b * PT_BLOCK + (uint64_t)i;
        unsigned v = rc[idx / 5];
        for (uint64_t k = 0; k < idx % 5; ++k) v /= 3;
        blockq[i] = (int8_t)((int)(v % 3) - 1);
    }
    int32_t s = 0;
    for (int i = 0; i < PT_BLOCK; ++i) s += (int32_t)blockq[i] * (int32_t)x->q[b * PT_BLOCK + (uint64_t)i];
    return s;
}

float pt_dot_row_reference(const pt_view *w, uint64_t row, const pt_act_row *x) {
    if (!row_ok(w, row, x)) return 0.0f;
    const uint64_t nb = w->cols / PT_BLOCK;
    const uint8_t *rc = w->codes + row * w->row_bytes;
    if (w->scale_mode == PT_PER_TENSOR) {
        int32_t s = 0;
        for (uint64_t b = 0; b < nb; ++b) s += block_isum(w, rc, x, b);
        return pt_tail_tensor(s, pt_view_scale_at(w, 0), x->scale);
    }
    float acc = 0.0f;
    for (uint64_t b = 0; b < nb; ++b) acc = pt_tail_block_step(acc, block_isum(w, rc, x, b), pt_view_scale_at(w, row * nb + b));
    return acc * x->scale;
}

/* ---- dispatch ---- */
#if PCHIE_TERNARY_X86
static void cpuid(uint32_t leaf, uint32_t sub, uint32_t r[4]) {
#if defined(_MSC_VER)
    int t[4];
    __cpuidex(t, (int)leaf, (int)sub);
    for (int i = 0; i < 4; ++i) r[i] = (uint32_t)t[i];
#else
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!__get_cpuid_count(leaf, sub, &a, &b, &c, &d)) { a = b = c = d = 0; }
    r[0] = a; r[1] = b; r[2] = c; r[3] = d;
#endif
}
static uint64_t xgetbv0(void) {
#if defined(_MSC_VER)
    return _xgetbv(0);
#else
    uint32_t lo = 0, hi = 0;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return ((uint64_t)hi << 32) | lo;
#endif
}
static pt_tier probe_hw_tier(void) {
    uint32_t r[4];
    cpuid(0, 0, r);
    const uint32_t max_leaf = r[0];
    if (max_leaf < 1) return PT_SCALAR;
    cpuid(1, 0, r);
    const bool ssse3 = (r[2] >> 9) & 1, osxsave = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1;
    if (!ssse3) return PT_SCALAR;
    bool avx2 = false;
    if (max_leaf >= 7 && osxsave && avx && (xgetbv0() & 6) == 6) {
        cpuid(7, 0, r);
        avx2 = (r[1] >> 5) & 1;
    }
    return avx2 ? PT_AVX2 : PT_SSSE3;
}
#elif PCHIE_TERNARY_ARM64
static pt_tier probe_hw_tier(void) {
#if defined(__ARM_FEATURE_DOTPROD) && defined(__linux__)
    if ((getauxval(AT_HWCAP) & (1ul << 20)) == 0) return PT_SCALAR;
#endif
    return PT_NEON;
}
#else
static pt_tier probe_hw_tier(void) { return PT_SCALAR; }
#endif

/* Probe once; a relaxed atomic caches Tier + 1 (no lock, idempotent store), as in the original. */
static atomic_int g_hw_tier_plus1;
static pt_tier hw_tier(void) {
    int v = atomic_load_explicit(&g_hw_tier_plus1, memory_order_relaxed);
    if (v == 0) {
        v = (int)probe_hw_tier() + 1;
        atomic_store_explicit(&g_hw_tier_plus1, v, memory_order_relaxed);
    }
    return (pt_tier)(v - 1);
}

bool pt_tier_supported(pt_tier t) {
    if (t == PT_SCALAR) return true;
    if (!pt_simd_compiled(t)) return false;
    const pt_tier hw = hw_tier();
    if (t == PT_NEON) return hw == PT_NEON;
    if (hw == PT_NEON) return false;
    return (int)t <= (int)hw;
}

pt_tier pt_detect_tier(void) {
    pt_tier best = PT_SCALAR;
    const pt_tier order[3] = {PT_NEON, PT_AVX2, PT_SSSE3};
    for (int i = 0; i < 3; ++i)
        if (pt_tier_supported(order[i])) {
            best = order[i];
            break;
        }
    const char *env = getenv("PCHIE_TERNARY_TIER");
    if (env) {
        pt_tier want = best;
        if (strcmp(env, "scalar") == 0) want = PT_SCALAR;
        else if (strcmp(env, "ssse3") == 0) want = PT_SSSE3;
        else if (strcmp(env, "avx2") == 0) want = PT_AVX2;
        else if (strcmp(env, "neon") == 0) want = PT_NEON;
        if (want == PT_SCALAR || (pt_tier_supported(want) && (int)want <= (int)best)) best = want;
    }
    return best;
}

float pt_dot_row(const pt_view *w, uint64_t row, const pt_act_row *x, pt_tier tier) {
    if (!row_ok(w, row, x)) return 0.0f;
    if (w->packing != PT_I2 || !pt_tier_supported(tier)) return pt_dot_row_reference(w, row, x);
    switch (tier) {
        case PT_SSSE3: return pt_row_dot_i2_ssse3(w, row, x);
        case PT_AVX2: return pt_row_dot_i2_avx2(w, row, x);
        case PT_NEON: return pt_row_dot_i2_neon(w, row, x);
        default: return pt_dot_row_reference(w, row, x);
    }
}

typedef struct {
    const pt_view *w;
    const pt_act_row *x;
    float *y;
    uint64_t rows;
    pt_tier tier;
} mv_ctx;
enum { MV_CH = 16 };
static bool mv_chunk(void *vctx, int c) {
    const mv_ctx *m = (const mv_ctx *)vctx;
    const uint64_t r0 = (uint64_t)c * MV_CH;
    const uint64_t r1 = m->rows < r0 + MV_CH ? m->rows : r0 + MV_CH;
    for (uint64_t r = r0; r < r1; ++r) m->y[r] = pt_dot_row(m->w, r, m->x, m->tier);
    return true;
}

pt_status pt_matvec(const pt_view *w, const pt_act_row *x, float *y, uint64_t y_len, pt_tier tier,
                    const pchie_dispatcher *pool) {
    if (!y) return PT_BAD_ARGUMENT;
    if (!w->codes || !w->scales_raw || y_len != w->rows || x->n != w->cols || x->q_len != w->cols ||
        x->bsum_len != w->cols / PT_BLOCK) {
        for (uint64_t i = 0; i < y_len; ++i) y[i] = 0.0f;
        return PT_BAD_ARGUMENT;
    }
    if (!pt_tier_supported(tier)) tier = PT_SCALAR;
    const uint64_t rows = w->rows;
    const int chunks = (int)((rows + MV_CH - 1) / MV_CH);
    mv_ctx m = {w, x, y, rows, tier};
    pchie_dispatch(pool, chunks, mv_chunk, &m);
    for (uint64_t i = 0; i < y_len; ++i)
        if (!isfinite(y[i])) {
            for (uint64_t j = 0; j < y_len; ++j) y[j] = 0.0f;
            return PT_NON_FINITE;
        }
    return PT_OK;
}
