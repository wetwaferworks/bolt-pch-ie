/* Bolt PCHIE (C port) - NanoQuant LB-ADMM initialization tests. C port of
 * tests/pchie_nanoquant_test.cpp: same cases, same thresholds, same output lines. */
#include "pchie/pchie_nanoquant.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static void *xcalloc(size_t n, size_t sz) {
    void *p = calloc(n ? n : 1, sz);
    if (!p) { printf("out of memory\n"); exit(1); }
    return p;
}

static void test_rank_and_pack(void) {
    CHECK(pchie_nq_choose_rank(0, 16, 1.0f) == 0);
    CHECK(pchie_nq_choose_rank(4096, 4096, 1.0f) == 2016); /* (4096/2) - 16 = 2032, floored to 32: 2016 */
    const int r = pchie_nq_choose_rank(2560, 10240, 1.0f);
    /* (2560*10240)/(2560+10240) - 16 = 2048 - 16 = 2032 -> 2016 */
    CHECK(r == 2016);
    const int r08 = pchie_nq_choose_rank(2560, 10240, 0.8f);
    /* 0.8*2048 - 16 = 1638.4 - 16 = 1622.4 -> 1600 */
    CHECK(r08 == 1600);
    CHECK(pchie_nq_choose_rank(16, 16, 1.0f) == 16); /* min(cap, max(32, ...)) capped by 16 */

    const int8_t s[9] = {1, -1, 1, 1, -1, -1, 1, -1, 1};
    uint8_t b[2] = {0xFF, 0xFF};
    pchie_nq_pack_signs(s, 9, b);
    int8_t back[9] = {0};
    pchie_nq_unpack_signs(b, 9, back);
    CHECK(memcmp(back, s, sizeof s) == 0);
    const uint64_t pb = pchie_nq_packed_bytes(32, 64, 16, 4);
    /* U 32*16 bits = 64 bytes, V 64*16 bits = 128 bytes, scales 4*(32+64)=384, total 576 */
    CHECK(pb == 576);
}

static void test_bad_args(void) {
    pchie_nq_config cfg;
    pchie_nq_config_init(&cfg);
    cfg.use_cuda = 0;
    cfg.rank = 4;
    cfg.outer_iters = 2;
    float w[4] = {1, 2, 3, 4};
    int8_t u[8], v[8];
    float s1[4], s2[4];
    pchie_nq_stats st;
    char err[PCHIE_NQ_ERROR_CAPACITY];
    CHECK(pchie_nq_factorize(NULL, 2, 2, NULL, NULL, &cfg, u, v, s1, s2, &st, err, sizeof err) == PCHIE_NQ_BAD_ARGUMENT);
    CHECK(u[0] == 0 && s1[0] == 0.0f);
    CHECK(pchie_nq_factorize(w, 2, 2, NULL, NULL, &cfg, u, v, s1, s2, &st, err, sizeof err) == PCHIE_NQ_OK);
}

typedef struct exact { float *W, *s1, *s2; int8_t *U, *V; } exact;

static void exact_free(exact *e) { free(e->W); free(e->s1); free(e->s2); free(e->U); free(e->V); }

static uint64_t g_x;
static uint64_t nxt(void) { g_x = g_x * 6364136223846793005ULL + 1; return g_x; }

static exact make_exact(int rows, int cols, int rank, uint64_t seed) {
    /* Deterministic +/-1 and positive scales. */
    exact e;
    e.U = xcalloc((size_t)rows * (size_t)rank, 1);
    e.V = xcalloc((size_t)cols * (size_t)rank, 1);
    e.s1 = xcalloc((size_t)rows, sizeof(float));
    e.s2 = xcalloc((size_t)cols, sizeof(float));
    g_x = seed ? seed : 1;
    for (int i = 0; i < rows; ++i)
        for (int k = 0; k < rank; ++k)
            e.U[(size_t)i * (size_t)rank + (size_t)k] = (nxt() & 1) ? (int8_t)1 : (int8_t)-1;
    for (int j = 0; j < cols; ++j)
        for (int k = 0; k < rank; ++k)
            e.V[(size_t)j * (size_t)rank + (size_t)k] = (nxt() & 1) ? (int8_t)1 : (int8_t)-1;
    for (int i = 0; i < rows; ++i) e.s1[i] = 0.25f + (float)((nxt() % 1000) / 1000.0);
    for (int j = 0; j < cols; ++j) e.s2[j] = 0.25f + (float)((nxt() % 1000) / 1000.0);
    e.W = xcalloc((size_t)rows * (size_t)cols, sizeof(float));
    for (int i = 0; i < rows; ++i) {
        for (int j = 0; j < cols; ++j) {
            int acc = 0;
            for (int k = 0; k < rank; ++k)
                acc += (int)e.U[(size_t)i * (size_t)rank + (size_t)k] * (int)e.V[(size_t)j * (size_t)rank + (size_t)k];
            e.W[(size_t)i * (size_t)cols + (size_t)j] = e.s1[i] * (float)acc * e.s2[j];
        }
    }
    return e;
}

static void test_error_helper(void) {
    const int rows = 8, cols = 12, rank = 3;
    exact e = make_exact(rows, cols, rank, 42);
    pchie_nq_stats st;
    memset(&st, 0, sizeof st);
    pchie_nq_accumulate_error(e.W, e.U, e.V, e.s1, e.s2, rows, cols, rank, &st);
    CHECK(st.weight_count == (uint64_t)rows * cols);
    CHECK(st.cosine > 0.999999);
    CHECK(st.relative_error < 1e-6);
    exact_free(&e);
}

static float *random_w(int rows, int cols, uint64_t seed, int mod, int off, float div) {
    float *W = xcalloc((size_t)rows * (size_t)cols, sizeof(float));
    uint64_t x = seed;
    for (size_t i = 0; i < (size_t)rows * (size_t)cols; ++i) {
        x = x * 6364136223846793005ULL + 1;
        W[i] = (float)((int)(x % (uint64_t)mod) - off) / div;
    }
    return W;
}

static void test_factorize_random(void) {
    const int rows = 24, cols = 40, rank = 16;
    float *W = random_w(rows, cols, 99, 2000, 1000, 200.0f);
    pchie_nq_config cfg;
    pchie_nq_config_init(&cfg);
    cfg.use_cuda = 0;
    cfg.rank = rank;
    cfg.outer_iters = 60;
    cfg.seed = 7;
    cfg.transpose_wide = 1;
    int8_t *U = xcalloc((size_t)rows * (size_t)rank, 1), *V = xcalloc((size_t)cols * (size_t)rank, 1);
    float *s1 = xcalloc((size_t)rows, sizeof(float)), *s2 = xcalloc((size_t)cols, sizeof(float));
    pchie_nq_stats st;
    char err[PCHIE_NQ_ERROR_CAPACITY] = {0};
    const pchie_nq_status ok = pchie_nq_factorize(W, rows, cols, NULL, NULL, &cfg, U, V, s1, s2, &st, err, sizeof err);
    CHECK(ok == PCHIE_NQ_OK);
    CHECK(st.rank == rank);
    CHECK(st.rows == rows && st.cols == cols);
    CHECK(st.transposed == 1); /* 24 < 40 */
    int bad_sign = 0, nonfinite = 0;
    for (int i = 0; i < rows * rank; ++i) if (U[i] != 1 && U[i] != -1) ++bad_sign;
    for (int i = 0; i < cols * rank; ++i) if (V[i] != 1 && V[i] != -1) ++bad_sign;
    for (int i = 0; i < rows; ++i) if (!isfinite(s1[i])) ++nonfinite;
    for (int j = 0; j < cols; ++j) if (!isfinite(s2[j])) ++nonfinite;
    CHECK(bad_sign == 0);
    CHECK(nonfinite == 0);
    CHECK(st.cosine > 0.70); /* init-only ADMM on a small random matrix */
    CHECK(st.bits_per_weight > 0.0 && st.bits_per_weight < 4.0);
    CHECK(st.bits_per_weight_fp16 < st.bits_per_weight);
    free(W); free(U); free(V); free(s1); free(s2);
}

static void test_factorize_lowrank_binary(void) {
    const int rows = 32, cols = 32, rank = 8;
    exact e = make_exact(rows, cols, rank, 12345);
    pchie_nq_config cfg;
    pchie_nq_config_init(&cfg);
    cfg.use_cuda = 0;
    cfg.rank = rank;
    cfg.outer_iters = 120;
    cfg.seed = 3;
    cfg.transpose_wide = 0;
    int8_t *U = xcalloc((size_t)rows * (size_t)rank, 1), *V = xcalloc((size_t)cols * (size_t)rank, 1);
    float *s1 = xcalloc((size_t)rows, sizeof(float)), *s2 = xcalloc((size_t)cols, sizeof(float));
    pchie_nq_stats st;
    char err[PCHIE_NQ_ERROR_CAPACITY] = {0};
    CHECK(pchie_nq_factorize(e.W, rows, cols, NULL, NULL, &cfg, U, V, s1, s2, &st, err, sizeof err) == PCHIE_NQ_OK);
    CHECK(st.cosine > 0.95);
    CHECK(st.relative_error < 0.25);
    exact_free(&e);
    free(U); free(V); free(s1); free(s2);
}

static void test_hessian_ones_match(void) {
    const int rows = 16, cols = 20, rank = 8;
    float *W = random_w(rows, cols, 5, 201, 100, 50.0f);
    float *din = xcalloc((size_t)cols, sizeof(float)), *dout = xcalloc((size_t)rows, sizeof(float));
    for (int j = 0; j < cols; ++j) din[j] = 1.0f;
    for (int i = 0; i < rows; ++i) dout[i] = 1.0f;
    pchie_nq_config cfg;
    pchie_nq_config_init(&cfg);
    cfg.use_cuda = 0;
    cfg.rank = rank;
    cfg.outer_iters = 20;
    cfg.seed = 11;
    cfg.transpose_wide = 0;
    int8_t *Ua = xcalloc((size_t)rows * rank, 1), *Va = xcalloc((size_t)cols * rank, 1);
    int8_t *Ub = xcalloc((size_t)rows * rank, 1), *Vb = xcalloc((size_t)cols * rank, 1);
    float *s1a = xcalloc((size_t)rows, 4), *s2a = xcalloc((size_t)cols, 4), *s1b = xcalloc((size_t)rows, 4), *s2b = xcalloc((size_t)cols, 4);
    pchie_nq_stats sa, sb;
    CHECK(pchie_nq_factorize(W, rows, cols, NULL, NULL, &cfg, Ua, Va, s1a, s2a, &sa, NULL, 0) == PCHIE_NQ_OK);
    CHECK(pchie_nq_factorize(W, rows, cols, din, dout, &cfg, Ub, Vb, s1b, s2b, &sb, NULL, 0) == PCHIE_NQ_OK);
    CHECK(memcmp(Ua, Ub, (size_t)rows * rank) == 0 && memcmp(Va, Vb, (size_t)cols * rank) == 0);
    int same = 1;
    for (int i = 0; i < rows; ++i) if (fabsf(s1a[i] - s1b[i]) > 1e-5f) same = 0;
    for (int j = 0; j < cols; ++j) if (fabsf(s2a[j] - s2b[j]) > 1e-5f) same = 0;
    CHECK(same);
    free(W); free(din); free(dout); free(Ua); free(Va); free(Ub); free(Vb); free(s1a); free(s2a); free(s1b); free(s2b);
}

/* CPU vs CUDA parity (C++ test_cuda_parity). This build has no CUDA backend, so the section is
 * skipped (not failed) exactly as the C++ test does on a build without a device. */
static void test_cuda_parity(void) {
    const pchie_nq_cuda_info info = pchie_nq_query_cuda();
    if (!pchie_nq_cuda_available()) {
        printf("CUDA parity skipped (built=%d devices=%d)\n", info.built, info.device_count);
        return;
    }
    printf("FAIL CUDA reported available in a CPU-only build\n");
    ++g_fail;
}

int main(void) {
    test_rank_and_pack();
    test_bad_args();
    test_error_helper();
    test_factorize_random();
    test_factorize_lowrank_binary();
    test_hessian_ones_match();
    test_cuda_parity();
    printf("pchie_nanoquant_test: %d pass, %d fail\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
