/* C11 parity harness, linked unchanged to the original C++ and the C CPU factorizer.
 * Covers square/tall/wide, transpose, Hessian weighting, zero outer iterations, linear/cubic
 * penalty schedules, default rank, signed scales and bad-argument/CUDA refusal paths. */
#include "pchie/pchie_nanoquant.h"
#include "pchie_c/sha256.h"
#include "pchie_c/common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
static uint64_t rng = 19;
static uint64_t nxt(void) {
    rng = rng * 6364136223846793005ull + 1442695040888963407ull;
    return rng;
}
static void hash(const void *p, size_t n) {
    uint8_t s[32];
    char h[65];
    pchie_sha256(p, n, s);
    pchie_hex(s, 32, h);
    printf(" %s", h);
}
static void f64(double x) {
    uint64_t b;
    memcpy(&b, &x, 8);
    printf(" %016llx", (unsigned long long)b);
}
int main(void) {
    for (int test = 0; test < 300; ++test) {
        int m = 1 + (int)(nxt() % 40), n = 1 + (int)(nxt() % 40), r = 1 + (int)(nxt() % (uint64_t)(m < n ? m : n));
        float *w = calloc((size_t)m * n, sizeof *w), *di = calloc((size_t)n, sizeof *di),
              *dout = calloc((size_t)m, sizeof *dout);
        int8_t *u = calloc((size_t)m * r, 1), *v = calloc((size_t)n * r, 1);
        float *s1 = calloc((size_t)m, sizeof *s1), *s2 = calloc((size_t)n, sizeof *s2);
        if (!w || !di || !dout || !u || !v || !s1 || !s2) return 1;
        for (int j = 0; j < m * n; ++j)
            w[j] = (float)((int)(nxt() % 2001) - 1000) / 127.0f;
        if (test % 7 == 0) memset(w, 0, (size_t)m * n * sizeof *w);
        for (int j = 0; j < n; ++j)
            di[j] = (float)(nxt() % 1001) / 127.0f;
        for (int j = 0; j < m; ++j)
            dout[j] = (float)(nxt() % 1001) / 127.0f;
        pchie_nq_config c;
        pchie_nq_config_init(&c);
        c.rank = r;
        c.outer_iters = test % 23;
        c.inner_iters = test % 9;
        c.seed = (uint64_t)test;
        c.transpose_wide = test % 2;
        c.rho_cubic = (test / 2) % 2;
        c.use_cuda = 0;
        if (test % 17 == 0) c.use_cuda = 2;
        if (test % 19 == 0) di[0] = -1;
        pchie_nq_stats st = {0};
        char e[512] = {0};
        pchie_nq_status rc = pchie_nq_factorize(w, m, n, test % 3 ? di : NULL, test % 3 ? dout : NULL, &c, u, v, s1, s2,
                                                &st, e, sizeof e);
        printf("%d %d %d %d %d %s", test, m, n, r, rc, e);
        hash(u, (size_t)m * r);
        hash(v, (size_t)n * r);
        hash(s1, (size_t)m * sizeof *s1);
        hash(s2, (size_t)n * sizeof *s2);
        printf(" %d %d %d %llu %llu %d %d %llu", st.rows, st.cols, st.rank, (unsigned long long)st.weight_count,
               (unsigned long long)st.packed_bytes, st.transposed, st.backend, (unsigned long long)st.device_bytes);
        f64(st.bits_per_weight);
        f64(st.bits_per_weight_fp16);
        f64(st.cosine);
        f64(st.relative_error);
        puts("");
        free(w);
        free(di);
        free(dout);
        free(u);
        free(v);
        free(s1);
        free(s2);
    }
    for (int big = 0; big < 4; ++big) {
        int m = big % 2 ? 96 : 200, n = big % 2 ? 260 : 150, r = big < 2 ? 32 : 48;
        float *w = malloc((size_t)m * n * sizeof *w);
        int8_t *u = malloc((size_t)m * r), *v = malloc((size_t)n * r);
        float *s1 = malloc((size_t)m * 4), *s2 = malloc((size_t)n * 4);
        if (!w || !u || !v || !s1 || !s2) return 1;
        for (int j = 0; j < m * n; ++j)
            w[j] = (float)((int)(nxt() % 2001) - 1000) / 333.0f;
        pchie_nq_config c;
        pchie_nq_config_init(&c);
        c.rank = r;
        c.outer_iters = 5;
        c.seed = (uint64_t)big + 100;
        c.use_cuda = 0;
        c.transpose_wide = big != 1;
        pchie_nq_stats st;
        char e[512] = {0};
        printf("big %d %d", big, pchie_nq_factorize(w, m, n, NULL, NULL, &c, u, v, s1, s2, &st, e, sizeof e));
        hash(u, (size_t)m * r);
        hash(v, (size_t)n * r);
        hash(s1, (size_t)m * 4);
        hash(s2, (size_t)n * 4);
        f64(st.cosine);
        puts("");
        free(w);
        free(u);
        free(v);
        free(s1);
        free(s2);
    }
    for (int m = 0; m < 300; m += 3)
        for (int n = 0; n < 300; n += 7)
            for (int bits = 1; bits < 21; bits += 3)
                printf("rank %d %d %d %d %llu\n", m, n, bits, pchie_nq_choose_rank(m, n, (float)bits * 0.1f),
                       (unsigned long long)pchie_nq_packed_bytes(m, n, 32, 4));
    int8_t signs[1000], back[1000];
    uint8_t pack[125];
    for (int j = 0; j < 1000; ++j)
        signs[j] = (nxt() >> 63) ? 1 : -1;
    for (int n = 1; n <= 1000; ++n) {
        memset(pack, 0xff, sizeof pack);
        pchie_nq_pack_signs(signs, (uint64_t)n, pack);
        memset(back, 0, sizeof back);
        pchie_nq_unpack_signs(pack, (uint64_t)n, back);
        if (memcmp(signs, back, (size_t)n)) return 1;
        printf("pack %d", n);
        hash(pack, sizeof pack);
        puts("");
    }
    return 0;
}
