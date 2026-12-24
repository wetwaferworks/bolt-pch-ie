/* Bolt PCHIE (C port) - ternary research path (port of include/pchie/pchie_ternary_research.h): converter fits,
 * B3B and TL3 packings, scalar and AVX2 kernels, integer softmax and RMSNorm. Research only: no model uses it.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_TERNARY_RESEARCH_H
#define PCHIE_C_TERNARY_RESEARCH_H
#include "pchie_c/ternary.h"

typedef enum
{
	PTR_FIT_ABSMEAN = 0,
	PTR_FIT_LEAST_SQUARES = 1,
	PTR_FIT_LLOYD = 2
} ptr_fit;
typedef enum
{
	PTR_ROUND_HALF_EVEN = 0,
	PTR_ROUND_HALF_AWAY = 1,
	PTR_ROUND_STOCHASTIC = 2
} ptr_round;
#define PTR_MAX_GROUP ((size_t)1 << 26)
pt_status ptr_ternarize_group(const float *w,
							  size_t n,
							  ptr_fit fit,
							  ptr_round rnd,
							  uint64_t seed,
							  int lloyd_iters,
							  float *scratch,
							  int8_t *q,
							  float *gamma);

enum
{
	PTR_B3B_BLOCK_BYTES = 26,
	PTR_TL3_TRIPLES = 43,
	PTR_TL3_TILE_ROWS = 32,
	PTR_TL3_TRIPLE_BYTES = 20,
	PTR_TL3_BLOCK_BYTES = 43 * 20
};

typedef enum
{
	PTR_B3B = 1,
	PTR_TL3 = 2
} ptr_kind;
typedef struct
{
	ptr_kind kind;
	pt_scale_mode scale_mode;
	uint64_t rows, cols;
	uint8_t *codes;
	size_t codes_len;
	float *scales;
	size_t scales_len;
} ptr_packed;
void ptr_packed_init(ptr_packed *t);
void ptr_packed_free(ptr_packed *t);
pt_status ptr_pack_b3b(const pt_tensor *i2, ptr_packed *out);
pt_status ptr_pack_tl3(const pt_tensor *i2, ptr_packed *out);
pt_status ptr_validate(const ptr_packed *t);
pt_status ptr_unpack_row(const ptr_packed *t, uint64_t row, int8_t *q);

typedef struct
{
	int8_t *xp;
	size_t xp_len;
} ptr_b3b_act;
typedef struct
{
	uint8_t *lo;
	size_t lo_len;
	int8_t *hi;
	size_t hi_len;
} ptr_tl3_act;
void ptr_b3b_act_free(ptr_b3b_act *a);
void ptr_tl3_act_free(ptr_tl3_act *a);
pt_status ptr_prepare_b3b(const pt_act_row *x, ptr_b3b_act *out);
pt_status ptr_prepare_tl3(const pt_act_row *x, ptr_tl3_act *out);

typedef enum
{
	PTR_K_I2SCALAR = 0,
	PTR_K_I2AVX2BIASED,
	PTR_K_I2AVX2SIGNED,
	PTR_K_I2AVX2ZEROSKIP,
	PTR_K_B3BSCALAR,
	PTR_K_B3BAVX2,
	PTR_K_TL3SCALAR,
	PTR_K_TL3AVX2
} ptr_kernel;
const char *ptr_kernel_name(ptr_kernel k);
bool ptr_kernel_available(ptr_kernel k);
pt_status ptr_matvec_i2(const pt_view *w, const pt_act_row *x, ptr_kernel k, float *y, uint64_t y_len);
pt_status
ptr_matvec_b3b(const ptr_packed *w, const pt_act_row *x, const ptr_b3b_act *xa, ptr_kernel k, float *y, uint64_t y_len);
pt_status
ptr_matvec_tl3(const ptr_packed *w, const pt_act_row *x, const ptr_tl3_act *xa, ptr_kernel k, float *y, uint64_t y_len);
pt_status ptr_decode_row_i2_avx2(const pt_view *w, uint64_t row, int8_t *q);
pt_status ptr_decode_row_b3b_avx2(const ptr_packed *w, uint64_t row, int8_t *q);

typedef enum
{
	PTR_EXP2_TABLE256 = 0,
	PTR_EXP2_TABLE64LERP = 1,
	PTR_EXP2_POLY3 = 2
} ptr_exp2;
const char *ptr_exp2_name(ptr_exp2 m);
uint32_t ptr_exp2_frac_q30(uint32_t f, ptr_exp2 m);
#define PTR_MAX_SOFTMAX ((size_t)1 << 20)
pt_status ptr_softmax_fixed(const int32_t *z, size_t n, ptr_exp2 m, int out_bits, uint32_t *p);
static inline pt_status ptr_softmax_q16(const int32_t *z, size_t n, ptr_exp2 m, uint32_t *p)
{
	return ptr_softmax_fixed(z, n, m, 16, p);
}
#define PTR_MAX_NORM ((size_t)1 << 20)
pt_status ptr_rmsnorm_q16(const int16_t *x, size_t n, uint32_t eps_q8, int32_t *y);
uint32_t ptr_rsqrt_q30(uint32_t u, int steps);
int64_t ptr_rshift_rne(int64_t v, int s);
#endif
