/* Bolt PCHIE (C port) - ternary research internals (port of src/pchie_ternary_research_internal.h). */
#ifndef PCHIE_C_TERNARY_RESEARCH_INTERNAL_H
#define PCHIE_C_TERNARY_RESEARCH_INTERNAL_H
#include "pchie_c/ternary_research.h"
#define kB3BActSlots UINT64_C(160) /* 5 planes x 32 slots per block (slots 26..31 and past weight 127 are 0) */
uint64_t ptr_tl3_offset(uint64_t tile, uint64_t nb, uint64_t b, int t);
float ptr_row_i2_signed_avx2(const pt_view *w, uint64_t row, const pt_act_row *x);
float ptr_row_i2_zeroskip_avx2(const pt_view *w, uint64_t row, const pt_act_row *x);
float ptr_row_b3b_avx2(const ptr_packed *w, uint64_t row, const pt_act_row *x, const ptr_b3b_act *xa);
void ptr_tile_tl3_avx2(const ptr_packed *w, uint64_t tile, const pt_act_row *x, const ptr_tl3_act *xa, float *y);
void ptr_decode_i2_avx2(const uint8_t *row_codes, uint64_t nb, int8_t *q);
void ptr_decode_b3b_avx2(const ptr_packed *w, uint64_t row, int8_t *q);
#endif
