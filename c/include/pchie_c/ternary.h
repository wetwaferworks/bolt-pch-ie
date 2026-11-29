/* Bolt PCHIE (C port) - ternary weights ({-1, 0, +1} with float scales) and int8 activations (port of
 * include/pchie/pchie_ternary.h, pchie::ternary). Same formats, rules and bits; see that header for the full text.
 *   I2: 2 bits per weight, 128-weight blocks of 32 bytes; byte j holds weights j, j+32, j+64, j+96; code = q + 1.
 *   B3: five weights per byte, byte = sum (q_k + 1) * 3^k; bytes 243..255 invalid; padding weights must be 0.
 *   PerTensor: one gamma. PerBlock: one gamma per 128-weight block of each row.
 *   Dot: exact int32 core, fixed float tail; round-half-to-even; FMA contraction off.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_TERNARY_H
#define PCHIE_C_TERNARY_H
#include "pchie_c/dispatch.h"
#include <stddef.h>
#include <stdint.h>

enum { PT_BLOCK = 128, PT_BLOCK_BYTES = 32 };
#define PT_HARD_MAX_COLS (UINT64_C(1) << 20)
#define PT_HARD_MAX_ROWS (UINT64_C(1) << 20)

typedef enum { PT_I2 = 1, PT_B3 = 2 } pt_packing;
typedef enum { PT_PER_TENSOR = 1, PT_PER_BLOCK = 2 } pt_scale_mode;
typedef enum {
    PT_OK = 0, PT_BAD_ARGUMENT, PT_TOO_LARGE, PT_TRUNCATED, PT_BAD_MAGIC, PT_BAD_VERSION, PT_BAD_HEADER,
    PT_BAD_CHECKSUM, PT_BAD_CODE, PT_BAD_SCALE, PT_NON_FINITE
} pt_status;
const char *pt_status_name(pt_status s);

typedef struct { uint64_t max_rows, max_cols, max_bytes; } pt_limits;
pt_limits pt_default_limits(void); /* 2^18 rows, 2^16 cols, 2^30 bytes */

/* An owned ternary matrix (codes: rows * row_bytes; scales: 1 or rows * cols / 128). pt_tensor_free releases it. */
typedef struct {
    pt_packing packing;
    pt_scale_mode scale_mode;
    uint64_t rows, cols;
    uint8_t *codes;
    size_t codes_len;
    float *scales;
    size_t scales_len;
} pt_tensor;
void pt_tensor_init(pt_tensor *t); /* I2, PerTensor, empty */
void pt_tensor_free(pt_tensor *t);
uint64_t pt_tensor_row_bytes(const pt_tensor *t);

/* A validated non-owning view; only make one through pt_parse() or pt_view_of(). */
typedef struct {
    pt_packing packing;
    pt_scale_mode scale_mode;
    uint64_t rows, cols;
    const uint8_t *codes;
    const uint8_t *scales_raw; /* little-endian float32, possibly unaligned */
    uint64_t row_bytes;
} pt_view;
float pt_view_scale_at(const pt_view *v, uint64_t i);

uint64_t pt_row_bytes_for(pt_packing p, uint64_t cols);

/* Absmean ternarization (see the original header). out is reset first; lim NULL = defaults. */
pt_status pt_quantize_absmean(const float *W, uint64_t rows, uint64_t cols, pt_scale_mode mode, pt_packing packing,
                              pt_tensor *out, const pt_limits *lim);

/* One quantized activation row: q (n), bsum (n/128), scale. pt_act_free releases it. */
typedef struct {
    int8_t *q;
    int32_t *bsum;
    float scale;
    uint64_t n;
    uint64_t q_len, bsum_len; /* the sizes of q and bsum (the C++ vector sizes) */
} pt_act_row;
void pt_act_init(pt_act_row *a);
void pt_act_free(pt_act_row *a);
pt_status pt_quantize_activations(const float *x, uint64_t n, pt_act_row *out);

pt_status pt_pack_row(const int8_t *q, uint64_t cols, pt_packing p, uint8_t *dst);
pt_status pt_unpack_row(const uint8_t *src, uint64_t cols, pt_packing p, int8_t *q);
pt_status pt_transcode(const pt_tensor *in, pt_packing to, pt_tensor *out);

/* Serialized PTN1 bytes (malloc; *len set). NULL only when out of memory. */
uint8_t *pt_serialize(const pt_tensor *t, size_t *len);
pt_status pt_parse(const uint8_t *buf, size_t len, const pt_limits *lim, pt_view *out);
pt_status pt_view_of(const pt_tensor *t, pt_view *out);

typedef enum { PT_SCALAR = 0, PT_SSSE3 = 1, PT_AVX2 = 2, PT_NEON = 3 } pt_tier;
const char *pt_tier_name(pt_tier t);
pt_tier pt_detect_tier(void); /* PCHIE_TERNARY_TIER=scalar|ssse3|avx2|neon can only lower it */
bool pt_tier_supported(pt_tier t);

float pt_dot_row_reference(const pt_view *w, uint64_t row, const pt_act_row *x);
float pt_dot_row(const pt_view *w, uint64_t row, const pt_act_row *x, pt_tier tier);
/* y[r] = dot(row r, x); rows in chunks of 16, each output written by one worker. pool may be NULL (serial). */
pt_status pt_matvec(const pt_view *w, const pt_act_row *x, float *y, uint64_t y_len, pt_tier tier,
                    const pchie_dispatcher *pool);

#define PT_FNV_OFFSET UINT64_C(1469598103934665603)
uint64_t pt_fnv1a64(const uint8_t *p, size_t n, uint64_t h);
#endif
