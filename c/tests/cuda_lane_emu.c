/* Bolt PCHIE (C port) - host emulation of the CUDA matvec warp/8-lane partitions.
 * This is NOT a GPU test. It runs the kernels' own shared integer lane functions, emulates each
 * shfl_xor stage simultaneously (not an in-place prefix sum), and sums block terms in lane-0 order.
 * Covers every nb=1..128, inactive lanes of tail groups, row tail warps, batches and Q8_0 striding.
 * Finite input only (NaN quantization is not part of the numerical parity contract).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana;
 * architecture: Jaydee Wetwork. */
#include "pchie_c/g4_cuda_ops.h"
#include "pchie_c/g4_kernels.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t rng = 1;
static uint32_t rnd(void) {
    rng = rng * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (uint32_t)(rng >> 32);
}
static void bytes(void *p, size_t n) {
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0; i < n; ++i) b[i] = (uint8_t)rnd();
}
static float real(void) { return (float)((int32_t)(rnd() % 4097) - 2048) / 512.0f; }
static void warp8(int32_t v[32]) {
    for (int d = 1; d <= 4; d *= 2) {
        int32_t nx[32];
        for (int lane = 0; lane < 32; ++lane) nx[lane] = v[lane] + v[lane ^ d];
        memcpy(v, nx, sizeof nx);
    }
}
static uint64_t checks = 0, digest = UINT64_C(14695981039346656037);
static bool same(float a, float b, const char *what, int nb, int row, int bt) {
    uint32_t x, y;
    memcpy(&x, &a, 4);
    memcpy(&y, &b, 4);
    ++checks;
    digest = (digest ^ x) * UINT64_C(1099511628211);
    if (x == y) return true;
    fprintf(stderr, "%s nb=%d row=%d batch=%d: %08x != %08x\n", what, nb, row, bt, x, y);
    return false;
}
int main(void) {
    enum { R = 7, B = 3, NB = PCHIE_CU_MV_MAX_BLOCKS };
    pchie_block_q4_k *w4 = malloc(sizeof(*w4) * R * NB);
    pchie_block_q6_k *w6 = malloc(sizeof(*w6) * R * NB);
    pchie_block_q8_0w *w8 = malloc(sizeof(*w8) * R * NB);
    pchie_block_q8_k *xk = malloc(sizeof(*xk) * B * NB);
    pchie_block_q8_0 *x8 = malloc(sizeof(*x8) * B * NB);
    if (!w4 || !w6 || !w8 || !xk || !x8) return 2;
    bool ok = true;
    for (int trial = 0; ok && trial < 4; ++trial) {
        bytes(w4, sizeof(*w4) * R * NB);
        bytes(w6, sizeof(*w6) * R * NB);
        bytes(w8, sizeof(*w8) * R * NB);
        for (int i = 0; i < R * NB; ++i) {
            /* Valid finite FP16 scales, including signed and zero. Integer payload spans all bits. */
            w4[i].d_fp16 = (uint16_t)(rnd() % 0x7800u);
            w4[i].dmin_fp16 = (uint16_t)(rnd() % 0x7800u);
            w6[i].d_fp16 = (uint16_t)((rnd() % 0x7800u) | (rnd() & 0x8000u));
            w8[i].d_fp16 = (uint16_t)((rnd() % 0x7800u) | (rnd() & 0x8000u));
        }
        for (int i = 0; i < B * NB; ++i) {
            float f[256];
            for (int j = 0; j < 256; ++j) f[j] = trial == 0 ? 0.0f : real();
            pchie_quant_q8_k_block(f, &xk[i]);
            pchie_quant_q8_0_block(f, &x8[i]);
        }
        for (int nb = 1; ok && nb <= NB; ++nb) {
            /* CUDA uses four warps per CTA; the last row-tail warp must not write anything. */
            for (int cta = 0; ok && cta < (R + 3) / 4; ++cta) {
                for (int warp = 0; ok && warp < 4; ++warp) {
                    const int row = cta * 4 + warp;
                    if (row >= R) continue;
                    const pchie_block_q4_k *a4 = w4 + row * nb;
                    const pchie_block_q6_k *a6 = w6 + row * nb;
                    const pchie_block_q8_0w *a8 = w8 + row * nb;
                    for (int bt = 0; ok && bt < B; ++bt) {
                        const pchie_block_q8_k *x = xk + bt * nb;
                        const pchie_block_q8_0 *z = x8 + bt * nb;
                        float s4[NB] = {0}, s6[NB] = {0}, s8[NB] = {0};
                        for (int b0 = 0; b0 < nb; b0 += 4) {
                            int32_t isc[32] = {0}, imn[32] = {0}, is6[32] = {0};
                            for (int lane = 0; lane < 32; ++lane) {
                                const int b = b0 + lane / 8;
                                if (b < nb) {
                                    pchie_q4k_lane(&a4[b], &x[b], lane % 8, &isc[lane], &imn[lane]);
                                    is6[lane] = pchie_q6k_lane(&a6[b], &x[b], lane % 8);
                                }
                            }
                            warp8(isc);
                            warp8(imn);
                            warp8(is6);
                            for (int lane = 0; lane < 32; lane += 8) {
                                const int b = b0 + lane / 8;
                                if (b >= nb) continue;
                                int32_t refc, refm;
                                pchie_q4k_int(&a4[b], &x[b], &refc, &refm);
                                if (isc[lane] != refc || imn[lane] != refm || is6[lane] != pchie_q6k_int(&a6[b], &x[b])) {
                                    fprintf(stderr, "integer lane core mismatch\n");
                                    ok = false;
                                }
                                s4[b] = pchie_q4k_term(&a4[b], &x[b], isc[lane], imn[lane]);
                                s6[b] = pchie_q6k_term(&a6[b], &x[b], is6[lane]);
                            }
                        }
                        for (int lane = 0; lane < 32; ++lane)
                            for (int b = lane; b < nb; b += 32) s8[b] = pchie_q8_0_term(&a8[b], &z[b], pchie_q8_0_int(&a8[b], &z[b]));
                        float y4 = 0.0f, y6 = 0.0f, y8 = 0.0f;
                        for (int b = 0; b < nb; ++b) {
                            y4 = y4 + s4[b];
                            y6 = y6 + s6[b];
                            y8 = y8 + s8[b];
                        }
                        ok = same(y4, pchie_dot_q4_k(a4, x, nb), "Q4_K", nb, row, bt) && ok;
                        ok = same(y6, pchie_dot_q6_k(a6, x, nb), "Q6_K", nb, row, bt) && ok;
                        ok = same(y8, pchie_dot_q8_0(a8, z, nb), "Q8_0", nb, row, bt) && ok;
                    }
                }
            }
        }
    }
    free(w4); free(w6); free(w8); free(xk); free(x8);
    printf("cuda_lane_emu: %llu row dots, nb=1..128, bit-exact=%d, hash=%016llx (HOST ONLY)\n",
           (unsigned long long)checks, ok ? 1 : 0, (unsigned long long)digest);
    return ok ? 0 : 1;
}
