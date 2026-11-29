/* Bolt PCHIE (C port) - Archie's ternary measurements (Nov 16, 2026). Prints markdown tables.
 * Port of tools/pchie_ternary_measure.cpp (7227c05).
 * Usage: pchie_ternary_measure <scales|accum|pack|softmax|norm|all> [threads for the multi-thread GEMV, default 4]
 * Toy and synthetic weights only. Random numbers come from mt19937_64 with our own Gaussian / Laplacian
 * transforms, so the inputs are the same on every compiler.
 * AtomicPool is replaced by static ranges (item i belongs to worker i*n/count .. (i+1)*n/count).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/ternary.h"
#include "pchie_c/ternary_research.h"
#include <float.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- mt19937_64, same seed/extract as libstdc++ / C++11 ---- */
typedef struct { uint64_t mt[312]; int i; } mt64;
static void mt64_seed(mt64 *g, uint64_t s) {
    g->mt[0] = s;
    for (int i = 1; i < 312; ++i)
        g->mt[i] = 6364136223846793005ULL * (g->mt[i - 1] ^ (g->mt[i - 1] >> 62)) + (uint64_t)i;
    g->i = 312;
}
static uint64_t mt64_gen(mt64 *g) {
    static const uint64_t mag[2] = {0, UINT64_C(0xB5026F5AA96619E9)};
    if (g->i >= 312) {
        for (int i = 0; i < 312; ++i) {
            uint64_t x = (g->mt[i] & UINT64_C(0xFFFFFFFF80000000)) | (g->mt[(i + 1) % 312] & UINT64_C(0x7FFFFFFF));
            g->mt[i] = g->mt[(i + 156) % 312] ^ (x >> 1) ^ mag[x & 1];
        }
        g->i = 0;
    }
    uint64_t y = g->mt[g->i++];
    y ^= (y >> 29) & UINT64_C(0x5555555555555555);
    y ^= (y << 17) & UINT64_C(0x71D67FFFEDA60000);
    y ^= (y << 37) & UINT64_C(0xFFF7EEE000000000);
    y ^= (y >> 43);
    return y;
}
typedef struct { mt64 g; } Rng;
static void rng_init(Rng *r, uint64_t s) { mt64_seed(&r->g, s); }
static uint64_t rng_u64(Rng *r) { return mt64_gen(&r->g); }
static double rng_u(Rng *r) { return ((double)(rng_u64(r) >> 11) + 0.5) * (1.0 / 9007199254740992.0); }
static double rng_gauss(Rng *r) {
    const double a = rng_u(r), b = rng_u(r);
    return sqrt(-2.0 * log(a)) * cos(6.283185307179586 * b);
}
static double rng_laplace(Rng *r) {
    const double a = rng_u(r) - 0.5;
    return (a < 0 ? 1.0 : -1.0) * log(1.0 - 2.0 * fabs(a)) / sqrt(2.0);
}
static double rng_student4(Rng *r) {
    double s = 0;
    for (int i = 0; i < 4; ++i) { const double z = rng_gauss(r); s += z * z; }
    return rng_gauss(r) / sqrt(s / 4.0) / sqrt(2.0);
}

typedef enum { DIST_GAUSS = 0, DIST_LAPLACE = 1, DIST_STUDENT4 = 2, DIST_Q4GRID = 3 } Dist;
static const char *dist_name(Dist d) {
    switch (d) {
        case DIST_GAUSS: return "Gaussian";
        case DIST_LAPLACE: return "Laplacian";
        case DIST_STUDENT4: return "Student-t (4 dof)";
        case DIST_Q4GRID: return "Q4-style grid";
    }
    return "?";
}

static float *make_matrix(Rng *r, uint64_t rows, uint64_t cols, Dist d, double row_sigma, double blk_sigma, int outlier_cols) {
    float *W = malloc((size_t)(rows * cols) * sizeof *W);
    double *colscale = malloc((size_t)cols * sizeof *colscale);
    for (uint64_t i = 0; i < cols; ++i) colscale[i] = 1.0;
    for (int i = 0; i < outlier_cols; ++i) colscale[(size_t)(rng_u64(r) % cols)] = 6.0;
    for (uint64_t i = 0; i < rows; ++i) {
        const double rs = 0.02 * exp(row_sigma * rng_gauss(r));
        for (uint64_t b = 0; b < cols / 128; ++b) {
            const double bs = rs * exp(blk_sigma * rng_gauss(r));
            if (d == DIST_Q4GRID) {
                for (int g0 = 0; g0 < 128; g0 += 32) {
                    const double dd = bs * 2.0 / 7.0;
                    for (int k = 0; k < 32; ++k) {
                        long v = lround(rng_gauss(r) * 3.5);
                        if (v < -8) v = -8;
                        if (v > 7) v = 7;
                        W[(size_t)(i * cols + b * 128 + (uint64_t)(g0 + k))] =
                            (float)(dd * (double)v * colscale[(size_t)(b * 128 + (uint64_t)(g0 + k))]);
                    }
                }
                continue;
            }
            for (int k = 0; k < 128; ++k) {
                const double z = d == DIST_GAUSS ? rng_gauss(r) : d == DIST_LAPLACE ? rng_laplace(r) : rng_student4(r);
                W[(size_t)(i * cols + b * 128 + (uint64_t)k)] = (float)(bs * z * colscale[(size_t)(b * 128 + (uint64_t)k)]);
            }
        }
    }
    free(colscale);
    return W;
}
static float *make_act(Rng *r, uint64_t n, int outliers, double outlier_mag) {
    float *x = malloc((size_t)n * sizeof *x);
    for (uint64_t i = 0; i < n; ++i) x[i] = (float)rng_gauss(r);
    for (int i = 0; i < outliers; ++i) x[(size_t)(rng_u64(r) % n)] = (float)(outlier_mag * (rng_u64(r) & 1 ? 1 : -1));
    return x;
}
static int8_t *unpack_all(const pt_tensor *t) {
    int8_t *q = malloc((size_t)(t->rows * t->cols));
    const uint64_t rb = pt_tensor_row_bytes(t);
    for (uint64_t r = 0; r < t->rows; ++r)
        (void)pt_unpack_row(t->codes + r * rb, t->cols, t->packing, q + r * t->cols);
    return q;
}
static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}
static int cmp_double(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}
typedef void (*void_fn)(void *);
static double median_ms(int iters, void_fn f, void *ctx) {
    f(ctx); /* warm-up */
    double *v = malloc((size_t)iters * sizeof *v);
    for (int i = 0; i < iters; ++i) {
        const double a = now_ms();
        f(ctx);
        v[i] = now_ms() - a;
    }
    qsort(v, (size_t)iters, sizeof *v, cmp_double);
    const double m = v[iters / 2];
    free(v);
    return m;
}

/* Static ranges: worker w owns [w*count/n, (w+1)*count/n). Joined in index order. */
typedef struct {
    int n, count, w;
    void (*fn)(int i, void *ctx);
    void *ctx;
} pool_job;
static void *pool_worker(void *arg) {
    pool_job *j = arg;
    const int lo = (int)((int64_t)j->w * j->count / j->n);
    const int hi = (int)((int64_t)(j->w + 1) * j->count / j->n);
    for (int i = lo; i < hi; ++i) j->fn(i, j->ctx);
    return NULL;
}
static void static_pool_run(int nthreads, int count, void (*fn)(int, void *), void *ctx) {
    if (nthreads <= 1 || count <= 0) {
        for (int i = 0; i < count; ++i) fn(i, ctx);
        return;
    }
    int n = nthreads;
    if (n > count) n = count;
    if (n > 8) n = 8;
    pthread_t th[8];
    pool_job jobs[8];
    for (int w = 0; w < n; ++w) {
        jobs[w].n = n;
        jobs[w].count = count;
        jobs[w].w = w;
        jobs[w].fn = fn;
        jobs[w].ctx = ctx;
        pthread_create(&th[w], NULL, pool_worker, &jobs[w]);
    }
    for (int w = 0; w < n; ++w) pthread_join(th[w], NULL);
}

typedef struct { double err, energy, zeros, n; } GroupStats;
static void gs_clear(GroupStats *st) { st->err = st->energy = st->zeros = st->n = 0; }
static void do_group(const float *src, size_t n, uint64_t seed, ptr_fit fit, ptr_round rnd, GroupStats *st, float *out) {
    float *scratch = malloc(n * sizeof *scratch);
    int8_t *q = malloc(n);
    float g;
    (void)ptr_ternarize_group(src, n, fit, rnd, seed, 8, scratch, q, &g);
    for (size_t i = 0; i < n; ++i) {
        const double wq = (double)g * q[i], d = (double)src[i] - wq;
        st->err += d * d;
        st->energy += (double)src[i] * src[i];
        st->zeros += q[i] == 0;
        st->n += 1;
        if (out) out[i] = (float)wq;
    }
    free(scratch);
    free(q);
}
/* gcols == 0: per tensor. */
static void fit_groups(const float *W, uint64_t rows, uint64_t cols, uint64_t gcols, ptr_fit fit, ptr_round rnd,
                       GroupStats *st, float *deq) {
    if (gcols == 0) {
        do_group(W, (size_t)(rows * cols), 1, fit, rnd, st, deq);
        return;
    }
    for (uint64_t r = 0; r < rows; ++r)
        for (uint64_t c0 = 0; c0 < cols; c0 += gcols)
            do_group(W + r * cols + c0, (size_t)gcols, r * 7919 + c0, fit, rnd, st, deq ? deq + r * cols + c0 : NULL);
}
static double db(double rel) { return -10.0 * log10(rel); }
static double neumaier(const double *v, size_t n) {
    double s = 0, c = 0;
    for (size_t i = 0; i < n; ++i) {
        const double x = v[i], t = s + x;
        c += fabs(s) >= fabs(x) ? (s - t) + x : (x - t) + s;
        s = t;
    }
    return s + c;
}
static double ulp_of(float f) {
    const float a = fabsf(f);
    return (double)(nextafterf(a, FLT_MAX) - a);
}

typedef struct { const float *W; uint64_t rows, cols; ptr_fit f; GroupStats *st; } fit_ctx;
static void fit_ctx_run(void *p) {
    fit_ctx *c = p;
    gs_clear(c->st);
    fit_groups(c->W, c->rows, c->cols, 128, c->f, PTR_ROUND_HALF_EVEN, c->st, NULL);
}

static void section_scales(void) {
    printf("\n## M1. Scales\n\n### M1.1 Absmean vs fitted scale, one group of 128 weights (2,048 groups per row)\n\n");
    printf("| Distribution | Fit | Relative MSE | SQNR (dB) | Zeros | Gain over absmean (dB) |\n|---|---|---|---|---|---|\n");
    const Dist dists4[] = {DIST_GAUSS, DIST_LAPLACE, DIST_STUDENT4, DIST_Q4GRID};
    const ptr_fit fits3[] = {PTR_FIT_ABSMEAN, PTR_FIT_LEAST_SQUARES, PTR_FIT_LLOYD};
    for (int di = 0; di < 4; ++di) {
        Dist d = dists4[di];
        Rng r; rng_init(&r, 100 + (uint64_t)d);
        float *W = make_matrix(&r, 2048, 128, d, 0.0, 0.0, 0);
        double base = 0;
        for (int fi = 0; fi < 3; ++fi) {
            ptr_fit f = fits3[fi];
            GroupStats st; gs_clear(&st);
            fit_groups(W, 2048, 128, 128, f, PTR_ROUND_HALF_EVEN, &st, NULL);
            const double rel = st.err / st.energy;
            if (f == PTR_FIT_ABSMEAN) base = db(rel);
            printf("| %s | %s | %.4f | %.2f | %.1f%% | %+.2f |\n", dist_name(d),
                   f == PTR_FIT_ABSMEAN ? "absmean" : f == PTR_FIT_LEAST_SQUARES ? "least squares (exact, sort)" : "Lloyd, 8 steps",
                   rel, db(rel), 100.0 * st.zeros / st.n, db(rel) - base);
        }
        free(W);
    }
    {
        Rng r; rng_init(&r, 7);
        float *W = make_matrix(&r, 8192, 128, DIST_GAUSS, 0, 0, 0);
        printf("\nConverter cost per weight (one thread): ");
        for (int fi = 0; fi < 3; ++fi) {
            ptr_fit f = fits3[fi];
            GroupStats st;
            fit_ctx ctx = {W, 8192, 128, f, &st};
            const double ms = median_ms(3, fit_ctx_run, &ctx);
            printf("%s %.1f ns%s", f == PTR_FIT_ABSMEAN ? "absmean" : f == PTR_FIT_LEAST_SQUARES ? "least squares" : "Lloyd",
                   ms * 1e6 / (double)(8192 * 128), f == PTR_FIT_LLOYD ? ".\n" : ", ");
        }
        free(W);
    }

    printf("\n### M1.2 Scale granularity, error per byte (1,024 x 2,560, absmean and least squares)\n\n");
    printf("Output error is ||y - W x|| / ||W x|| through the shipping int8-activation path (per-tensor and per-block) "
           "or the same math in double for per-row (not a shipping format).\n\n");
    printf("| Weights | Granularity | Fit | Scale cost (bpw) | I2 total bpw | B3 total bpw | Weight SQNR (dB) | Output error |\n|---|---|---|---|---|---|---|---|\n");
    struct Case { const char *name; Dist d; double rs, bs; int oc; };
    const struct Case cases[] = {{"Gaussian, uniform scale", DIST_GAUSS, 0, 0, 0},
                                 {"Gaussian, row scales vary (sigma 0.5)", DIST_GAUSS, 0.5, 0, 0},
                                 {"Gaussian, row + block scales vary, 16 outlier columns", DIST_GAUSS, 0.5, 0.4, 16},
                                 {"Laplacian, row + block scales vary", DIST_LAPLACE, 0.5, 0.4, 0}};
    const uint64_t rows = 1024, cols = 2560;
    const ptr_fit fits2[] = {PTR_FIT_ABSMEAN, PTR_FIT_LEAST_SQUARES};
    for (int ci = 0; ci < 4; ++ci) {
        const struct Case c = cases[ci];
        Rng r; rng_init(&r, 200);
        float *W = make_matrix(&r, rows, cols, c.d, c.rs, c.bs, c.oc);
        float *xf = make_act(&r, cols, 0, 20.0);
        pt_act_row x; pt_act_init(&x);
        (void)pt_quantize_activations(xf, cols, &x);
        double *yref = malloc((size_t)rows * sizeof *yref);
        for (uint64_t i = 0; i < rows; ++i) {
            double s = 0;
            for (uint64_t k = 0; k < cols; ++k) s += (double)W[(size_t)(i * cols + k)] * xf[(size_t)k];
            yref[i] = s;
        }
        for (int gran = 0; gran < 3; ++gran)
            for (int fi = 0; fi < 2; ++fi) {
                ptr_fit f = fits2[fi];
                GroupStats st; gs_clear(&st);
                float *deq = malloc((size_t)(rows * cols) * sizeof *deq);
                fit_groups(W, rows, cols, gran == 0 ? 0 : gran == 1 ? cols : 128, f, PTR_ROUND_HALF_EVEN, &st, deq);
                double *y = malloc((size_t)rows * sizeof *y);
                if (gran == 1) {
                    for (uint64_t i = 0; i < rows; ++i) {
                        double s = 0;
                        for (uint64_t k = 0; k < cols; ++k) s += (double)deq[(size_t)(i * cols + k)] * (double)x.q[(size_t)k];
                        y[i] = s * x.scale;
                    }
                } else {
                    pt_tensor t;
                    pt_tensor_init(&t);
                    t.packing = PT_I2;
                    t.scale_mode = gran == 0 ? PT_PER_TENSOR : PT_PER_BLOCK;
                    t.rows = rows;
                    t.cols = cols;
                    t.codes_len = (size_t)(rows * cols / 4);
                    t.codes = calloc(t.codes_len, 1);
                    t.scales_len = gran == 0 ? 1 : (size_t)(rows * cols / 128);
                    t.scales = calloc(t.scales_len, sizeof(float));
                    int8_t *qrow = malloc((size_t)cols);
                    for (uint64_t i = 0; i < rows; ++i) {
                        for (uint64_t k = 0; k < cols; ++k) {
                            const float v = deq[(size_t)(i * cols + k)];
                            qrow[k] = v > 0 ? 1 : (v < 0 ? -1 : 0);
                            if (v != 0) t.scales[gran == 0 ? 0 : (size_t)(i * (cols / 128) + k / 128)] = fabsf(v);
                        }
                        (void)pt_pack_row(qrow, cols, PT_I2, t.codes + i * cols / 4);
                    }
                    free(qrow);
                    pt_view v;
                    (void)pt_view_of(&t, &v);
                    float *yf = malloc((size_t)rows * sizeof *yf);
                    (void)pt_matvec(&v, &x, yf, rows, PT_SCALAR, NULL);
                    for (uint64_t i = 0; i < rows; ++i) y[i] = yf[i];
                    free(yf);
                    pt_tensor_free(&t);
                }
                double e = 0, nrm = 0;
                for (uint64_t i = 0; i < rows; ++i) {
                    e += (y[i] - yref[i]) * (y[i] - yref[i]);
                    nrm += yref[i] * yref[i];
                }
                const double sc = gran == 0 ? 32.0 / (double)(rows * cols) : gran == 1 ? 32.0 / (double)cols : 0.25;
                printf("| %s | %s | %s | %.4f | %.3f | %.3f | %.2f | %.4f |\n", c.name,
                       gran == 0 ? "per tensor" : gran == 1 ? "per row" : "per 128 block",
                       f == PTR_FIT_ABSMEAN ? "absmean" : "least squares", sc, 2.0 + sc, 1.6 + sc, db(st.err / st.energy),
                       sqrt(e / nrm));
                free(deq);
                free(y);
            }
        free(W);
        free(xf);
        free(yref);
        pt_act_free(&x);
    }

    printf("\n### M1.3 Conversion precision: absmean in double, stored as float32, and the W / gamma comparison\n\n");
    {
        Rng r; rng_init(&r, 300);
        const uint64_t mrows = 6912, mcols = 2560;
        float *W = make_matrix(&r, mrows, mcols, DIST_GAUSS, 0.5, 0.0, 0);
        const size_t WN = (size_t)(mrows * mcols);
        double sd = 0;
        float sf = 0;
        for (size_t i = 0; i < WN; ++i) { sd += fabs((double)W[i]); sf += fabsf(W[i]); }
        const float gd = (float)(sd / (double)WN), gf = sf / (float)WN;
        uint64_t flips = 0;
        for (size_t i = 0; i < WN; ++i) {
            const double td = (double)W[i] / (double)gd, tf = (double)W[i] / (double)gf;
            const int a = td > 0.5 ? 1 : (td < -0.5 ? -1 : 0), b = tf > 0.5 ? 1 : (tf < -0.5 ? -1 : 0);
            flips += a != b;
        }
        printf("Per-tensor absmean over %llu weights: double sum gives gamma %.9g, a float32 running sum gives %.9g "
               "(relative difference %.2e), which changes %llu codes (%.4f%%).\n\n",
               (unsigned long long)WN, (double)gd, (double)gf, fabs((double)gf / (double)gd - 1.0),
               (unsigned long long)flips, 100.0 * (double)flips / (double)WN);
        printf("| Comparison | Code changes vs exact, 17.7M random weights | Code changes vs exact, 1M boundary weights |\n|---|---|---|\n");
        float *wb = malloc(1000000 * sizeof *wb), *gb = malloc(1000000 * sizeof *gb);
        for (int i = 0; i < 1000000; ++i) {
            const float g = (float)(0.001 + 0.05 * rng_u(&r));
            float h = 0.5f * g;
            const int k = (int)(rng_u64(&r) % 5) - 2;
            const int ak = k < 0 ? -k : k;
            for (int s = 0; s < ak; ++s) h = k > 0 ? nextafterf(h, 1.0f) : nextafterf(h, 0.0f);
            wb[i] = (rng_u64(&r) & 1) ? h : -h;
            gb[i] = g;
        }
        const char *names[4] = {"double division (shipping)", "float division", "float multiply by 1/gamma",
                                "compare |w| with 0.5f * gamma (exact)"};
        for (int m = 0; m < 4; ++m) {
            uint64_t c1 = 0, c2 = 0;
            for (size_t i = 0; i < WN; ++i) {
                int code, exact;
                {
                    const float w = W[i], g = gd;
                    const float h = 0.5f * g;
                    exact = w > h ? 1 : (w < -h ? -1 : 0);
                    if (m == 3) code = exact;
                    else {
                        double t;
                        if (m == 0) t = (double)w / (double)g;
                        else if (m == 1) t = (double)(w / g);
                        else { const float ig = 1.0f / g; t = (double)(w * ig); }
                        code = t > 0.5 ? 1 : (t < -0.5 ? -1 : 0);
                    }
                }
                c1 += code != exact;
            }
            for (size_t i = 0; i < 1000000; ++i) {
                int code, exact;
                const float w = wb[i], g = gb[i];
                const float h = 0.5f * g;
                exact = w > h ? 1 : (w < -h ? -1 : 0);
                if (m == 3) code = exact;
                else {
                    double t;
                    if (m == 0) t = (double)w / (double)g;
                    else if (m == 1) t = (double)(w / g);
                    else { const float ig = 1.0f / g; t = (double)(w * ig); }
                    code = t > 0.5 ? 1 : (t < -0.5 ? -1 : 0);
                }
                c2 += code != exact;
            }
            printf("| %s | %llu | %llu |\n", names[m], (unsigned long long)c1, (unsigned long long)c2);
        }
        free(wb);
        free(gb);
        printf("\nEdge cases through the shipping quantizer and matvec (one 32 x 128 tensor, per-block scales):\n\n");
        printf("| Case | Stored gamma | Codes | Shipping matvec, Gaussian activations | Shipping matvec, flat activations (xq = 127) | Research quantizer and matvec_i2 |\n|---|---|---|---|---|---|\n");
        struct Edge { const char *name; float scale; };
        const struct Edge edges[] = {{"tiny weights (1e-41, subnormal gamma)", 1e-41f},
                                     {"weights near FLT_MIN (1.2e-38)", 1.2e-38f},
                                     {"ordinary (0.02)", 0.02f},
                                     {"huge weights (1e36)", 1e36f},
                                     {"weights near FLT_MAX (2e37, peaks about 8e37)", 2e37f}};
        for (int ei = 0; ei < 5; ++ei) {
            const struct Edge e = edges[ei];
            Rng re; rng_init(&re, 5);
            float *w = malloc(32 * 128 * sizeof *w);
            for (int i = 0; i < 32 * 128; ++i) w[i] = (float)(rng_gauss(&re) * (double)e.scale);
            pt_tensor t; pt_tensor_init(&t);
            const pt_status st = pt_quantize_absmean(w, 32, 128, PT_PER_BLOCK, PT_I2, &t, NULL);
            float *xf = make_act(&re, 128, 1, 40.0);
            pt_act_row x; pt_act_init(&x);
            (void)pt_quantize_activations(xf, 128, &x);
            float xflat[128];
            for (int i = 0; i < 128; ++i) xflat[i] = 1.0f;
            pt_act_row x2; pt_act_init(&x2);
            (void)pt_quantize_activations(xflat, 128, &x2);
            pt_view v;
            const pt_status sv = (st == PT_OK) ? pt_view_of(&t, &v) : PT_BAD_ARGUMENT;
            char runx[128], runx2[128];
            for (int pass = 0; pass < 2; ++pass) {
                pt_act_row *xa = pass ? &x2 : &x;
                char *buf = pass ? runx2 : runx;
                float y[32];
                memset(y, 0, sizeof y);
                pt_status sm = PT_BAD_ARGUMENT;
                if (st == PT_OK && sv == PT_OK) sm = pt_matvec(&v, xa, y, 32, PT_SCALAR, NULL);
                int nonfinite = 0, subn = 0;
                for (int i = 0; i < 32; ++i) {
                    nonfinite += !isfinite(y[i]);
                    subn += (y[i] != 0 && fabsf(y[i]) < FLT_MIN);
                }
                if (st != PT_OK) snprintf(buf, 128, "quantizer refused (%s)", pt_status_name(st));
                else snprintf(buf, 128, "%s; %d of 32 non-finite, %d subnormal", pt_status_name(sm), nonfinite, subn);
            }
            int nz = 0;
            if (st == PT_OK) {
                int8_t *q = unpack_all(&t);
                for (int i = 0; i < 4096; ++i) nz += q[i] != 0;
                free(q);
            }
            float g2, scr[128];
            int8_t q2[128];
            (void)ptr_ternarize_group(w, 128, PTR_FIT_ABSMEAN, PTR_ROUND_HALF_EVEN, 0, 0, scr, q2, &g2);
            pt_tensor t2; pt_tensor_init(&t2);
            t2.packing = PT_I2;
            t2.scale_mode = PT_PER_TENSOR;
            t2.rows = 1;
            t2.cols = 128;
            t2.codes_len = 32;
            t2.codes = calloc(32, 1);
            t2.scales_len = 1;
            t2.scales = malloc(sizeof(float));
            t2.scales[0] = g2;
            (void)pt_pack_row(q2, 128, PT_I2, t2.codes);
            pt_view v2;
            (void)pt_view_of(&t2, &v2);
            float y2 = 1.0f;
            const pt_status s2 = ptr_matvec_i2(&v2, &x2, PTR_K_I2SCALAR, &y2, 1);
            int nz2 = 0;
            for (int i = 0; i < 128; ++i) nz2 += q2[i] != 0;
            printf("| %s | %.3g%s | %d of 4096 non-zero | %s | %s | gamma %.3g, %d of 128 non-zero; flat activations: %s, y = %g |\n",
                   e.name, st == PT_OK ? (double)t.scales[0] : 0.0,
                   (st == PT_OK && t.scales[0] != 0 && t.scales[0] < FLT_MIN) ? " (subnormal)" : "", nz, runx, runx2, (double)g2, nz2,
                   pt_status_name(s2), (double)y2);
            pt_tensor_free(&t);
            pt_tensor_free(&t2);
            pt_act_free(&x);
            pt_act_free(&x2);
            free(w);
            free(xf);
        }
        free(W);
    }
}

static void section_accum(void) {
    printf("\n## M2. Accumulation and rounding\n\n### M2.1 Float tail versus higher precision, per-128-block scales\n\n");
    printf("Reference: exact integer block sums, each times its gamma (exact in double), summed with Neumaier "
           "compensation, times the activation scale. Errors in units in the last place of the float32 result "
           "(ulp), 512 rows per width, Gaussian weights with row and block scale variation; 'outliers' adds 8 activation "
           "channels at 20 sigma.\n\n");
    printf("| Width | Activations | Shipping: int32 blocks + float tail, max / mean ulp | same, max error / (sum of block magnitudes x 2^-24) | Double tail, max / mean ulp | Float32 dequantized dot, max / mean ulp | same, max normalized | Float32 sum of integer products exact? | Quantization error, relative to ||y|| |\n|---|---|---|---|---|---|---|---|---|\n");
    const uint64_t widths[] = {2560ull, 4096ull, 6912ull, 8192ull, 16384ull};
    for (int wi = 0; wi < 5; ++wi)
        for (int outl = 0; outl <= 8; outl += 8) {
            const uint64_t cols = widths[wi], rows = 512;
            Rng r; rng_init(&r, 400 + cols + (uint64_t)outl);
            float *W = make_matrix(&r, rows, cols, DIST_GAUSS, 0.5, 0.4, 0);
            pt_tensor t; pt_tensor_init(&t);
            (void)pt_quantize_absmean(W, rows, cols, PT_PER_BLOCK, PT_I2, &t, NULL);
            float *xf = make_act(&r, cols, outl, 20.0);
            pt_act_row x; pt_act_init(&x);
            (void)pt_quantize_activations(xf, cols, &x);
            pt_view v; (void)pt_view_of(&t, &v);
            float *y = malloc((size_t)rows * sizeof *y);
            (void)pt_matvec(&v, &x, y, rows, PT_SCALAR, NULL);
            int8_t *q = unpack_all(&t);
            const uint64_t nb = cols / 128;
            double mx[3] = {0, 0, 0}, mean[3] = {0, 0, 0}, nrm[3] = {0, 0, 0};
            bool int_exact = true;
            double qerr = 0, qn = 0;
            double *parts = malloc((size_t)nb * sizeof *parts);
            for (uint64_t i = 0; i < rows; ++i) {
                double dacc = 0;
                float facc_deq = 0, fint = 0;
                int64_t iexact = 0;
                for (uint64_t b = 0; b < nb; ++b) {
                    int32_t s = 0;
                    for (int k = 0; k < 128; ++k) {
                        const uint64_t c = b * 128 + (uint64_t)k;
                        const int p = q[(size_t)(i * cols + c)] * x.q[(size_t)c];
                        s += p;
                        fint += (float)p;
                        iexact += p;
                        facc_deq = facc_deq + (t.scales[(size_t)(i * nb + b)] * (float)q[(size_t)(i * cols + c)]) *
                                                  (x.scale * (float)x.q[(size_t)c]);
                    }
                    parts[b] = (double)s * (double)t.scales[(size_t)(i * nb + b)];
                    dacc += parts[b];
                }
                if ((double)fint != (double)iexact) int_exact = false;
                const double ref = neumaier(parts, (size_t)nb) * (double)x.scale;
                double mag = 0;
                for (uint64_t b = 0; b < nb; ++b) mag += fabs(parts[b]);
                mag *= (double)x.scale * ldexp(1.0, -24);
                const float cand[3] = {y[i], (float)(dacc * (double)x.scale), facc_deq};
                const double u = ulp_of((float)ref) > 0 ? ulp_of((float)ref) : 1e-45;
                for (int m = 0; m < 3; ++m) {
                    const double ae = fabs((double)cand[m] - ref), e = ae / u;
                    if (e > mx[m]) mx[m] = e;
                    mean[m] += e / (double)rows;
                    if (mag > 0) {
                        const double nm = ae / mag;
                        if (nm > nrm[m]) nrm[m] = nm;
                    }
                }
                double yt = 0;
                for (uint64_t c = 0; c < cols; ++c) yt += (double)W[(size_t)(i * cols + c)] * xf[(size_t)c];
                qerr += (ref - yt) * (ref - yt);
                qn += yt * yt;
            }
            printf("| %llu | %s | %.2f / %.3f | %.2f | %.2f / %.3f | %.1f / %.2f | %.1f | %s | %.4f |\n",
                   (unsigned long long)cols, outl ? "8 outliers" : "Gaussian", mx[0], mean[0], nrm[0], mx[1], mean[1], mx[2],
                   mean[2], nrm[2], int_exact ? "yes" : "NO", sqrt(qerr / qn));
            free(parts);
            free(y);
            free(q);
            free(W);
            free(xf);
            pt_act_free(&x);
            pt_tensor_free(&t);
        }
    printf("\nBound check: |q x| <= 127, so a block sums to at most 16,256 and a 16,384-wide row to 2,080,768, under both "
           "2^31 (int32) and 2^24 (exact in float32).\n");

    printf("\n### M2.2 Rounding rules for offline conversion (inference stays round-half-to-even)\n\n");
    printf("Absmean per 128 block. 'Ties' counts weights with W / gamma exactly +-0.5. 'Slope' is E[W Wq] / E[W^2] (1.0 = no "
           "shrinkage); 'bias' is the mean of (Wq - W) / gamma for positive W (negative W mirrors it).\n\n");
    printf("| Weights | Rule | Ties per million | Relative MSE | Slope | Bias for W > 0 (units of gamma) | Output error |\n|---|---|---|---|---|---|---|\n");
    const Dist d3[] = {DIST_GAUSS, DIST_LAPLACE, DIST_Q4GRID};
    const ptr_round r3[] = {PTR_ROUND_HALF_EVEN, PTR_ROUND_HALF_AWAY, PTR_ROUND_STOCHASTIC};
    for (int di = 0; di < 3; ++di) {
        Dist d = d3[di];
        Rng r; rng_init(&r, 500 + (uint64_t)d);
        const uint64_t rows = 1024, cols = 2560;
        float *W = make_matrix(&r, rows, cols, d, 0.3, 0.2, 0);
        float *xf = make_act(&r, cols, 0, 20.0);
        double *yref = malloc((size_t)rows * sizeof *yref);
        for (uint64_t i = 0; i < rows; ++i) {
            double s = 0;
            for (uint64_t k = 0; k < cols; ++k) s += (double)W[(size_t)(i * cols + k)] * xf[(size_t)k];
            yref[i] = s;
        }
        for (int ri = 0; ri < 3; ++ri) {
            ptr_round rr = r3[ri];
            double err = 0, en = 0, wwq = 0, bias = 0, npos = 0;
            uint64_t ties = 0;
            double *y = calloc((size_t)rows, sizeof *y);
            int8_t q[128];
            float g, scratch[128];
            for (uint64_t i = 0; i < rows; ++i)
                for (uint64_t b = 0; b < cols / 128; ++b) {
                    const float *w = W + i * cols + b * 128;
                    (void)ptr_ternarize_group(w, 128, PTR_FIT_ABSMEAN, rr, i * 131 + b, 0, scratch, q, &g);
                    for (int k = 0; k < 128; ++k) {
                        const double wq = (double)g * q[k];
                        if (g > 0 && fabs((double)w[k] / (double)g) == 0.5) ++ties;
                        err += (w[k] - wq) * (w[k] - wq);
                        en += (double)w[k] * w[k];
                        wwq += (double)w[k] * wq;
                        if (w[k] > 0 && g > 0) { bias += (wq - w[k]) / (double)g; npos += 1; }
                        y[i] += wq * xf[(size_t)(b * 128 + (uint64_t)k)];
                    }
                }
            double oe = 0, on = 0;
            for (uint64_t i = 0; i < rows; ++i) {
                oe += (y[i] - yref[i]) * (y[i] - yref[i]);
                on += yref[i] * yref[i];
            }
            printf("| %s | %s | %.1f | %.4f | %.4f | %+.4f | %.4f |\n", dist_name(d),
                   rr == PTR_ROUND_HALF_EVEN ? "half to even (ties to 0)"
                                             : rr == PTR_ROUND_HALF_AWAY ? "half away (ties to +-1)" : "stochastic",
                   1e6 * (double)ties / (double)(rows * cols), err / en, wwq / en, bias / npos, sqrt(oe / on));
            free(y);
        }
        free(W);
        free(xf);
        free(yref);
    }
    {
        Rng r; rng_init(&r, 600);
        uint64_t t32 = 0, tbf = 0, n = 0;
        double b32 = 0, bbf = 0;
        for (int row = 0; row < 4000; ++row) {
            float *x = make_act(&r, 2560, 0, 20.0);
            float *xb = malloc(2560 * sizeof *xb);
            for (size_t i = 0; i < 2560; ++i) {
                uint32_t u;
                memcpy(&u, &x[i], 4);
                u = (u + 0x7FFF + ((u >> 16) & 1)) & 0xFFFF0000u;
                memcpy(&xb[i], &u, 4);
            }
            for (int pass = 0; pass < 2; ++pass) {
                const float *v = pass ? xb : x;
                float amax = 0;
                for (size_t i = 0; i < 2560; ++i) {
                    const float a = fabsf(v[i]);
                    if (a > amax) amax = a;
                }
                const float is = 127.0f / amax;
                pt_act_row a; pt_act_init(&a);
                (void)pt_quantize_activations(v, 2560, &a);
                for (size_t i = 0; i < 2560; ++i) {
                    const float s = v[i] * is, fl = floorf(s);
                    if (s - fl == 0.5f) { if (pass) tbf++; else t32++; }
                    if (pass) bbf += (double)a.q[i] - (double)s;
                    else b32 += (double)a.q[i] - (double)s;
                }
                pt_act_free(&a);
            }
            n += 2560;
            free(x);
            free(xb);
        }
        printf("\nActivations (inference rule, round half to even): exact ties per million values: float32 inputs %.2f, "
               "bfloat16 inputs %.2f; mean rounding error per value (units of one int8 step): %+.2e / %+.2e.\n",
               1e6 * (double)t32 / (double)n, 1e6 * (double)tbf / (double)n, b32 / (double)n, bbf / (double)n);
    }
}

typedef struct { uint64_t rows, cols; const uint8_t *codes; uint64_t row_bytes; int8_t *out; int8_t (*lut)[5]; pt_packing pack; const pt_view *vi; const ptr_packed *bb; const ptr_packed *tl; int kind; } dec_ctx;
static void dec_run(void *p) {
    dec_ctx *c = p;
    switch (c->kind) {
        case 0:
            for (uint64_t i = 0; i < c->rows; ++i) (void)pt_unpack_row(c->codes + i * c->row_bytes, c->cols, PT_I2, c->out);
            break;
        case 1:
            for (uint64_t i = 0; i < c->rows; ++i) (void)ptr_decode_row_i2_avx2(c->vi, i, c->out);
            break;
        case 2:
            for (uint64_t i = 0; i < c->rows; ++i) (void)pt_unpack_row(c->codes + i * c->row_bytes, c->cols, PT_B3, c->out);
            break;
        case 3:
            for (uint64_t i = 0; i < c->rows; ++i) {
                const uint8_t *s = c->codes + i * c->row_bytes;
                uint64_t col = 0;
                for (; col + 5 <= c->cols; col += 5) memcpy(c->out + col, c->lut[s[col / 5]], 5);
                for (int k = 0; col < c->cols; ++col, ++k) c->out[(size_t)col] = c->lut[s[col / 5]][k];
            }
            break;
        case 4:
            for (uint64_t i = 0; i < c->rows; ++i) (void)ptr_unpack_row(c->bb, i, c->out);
            break;
        case 5:
            for (uint64_t i = 0; i < c->rows; ++i) (void)ptr_decode_row_b3b_avx2(c->bb, i, c->out);
            break;
        case 6:
            for (uint64_t i = 0; i < c->rows; ++i) (void)ptr_unpack_row(c->tl, i, c->out);
            break;
    }
}

typedef struct {
    int isb, ist;
    ptr_kernel k;
    ptr_packed *sb, *st;
    pt_view *vs;
    pt_tensor *si;
    const pt_act_row *x;
    const ptr_b3b_act *xb;
    const ptr_tl3_act *xt;
    float *y;
    uint64_t per;
} gemv_job;
static void gemv_slice(int i, void *ctx) {
    gemv_job *j = ctx;
    float *yo = j->y + (uint64_t)i * j->per;
    if (j->isb) (void)ptr_matvec_b3b(&j->sb[i], j->x, j->xb, j->k, yo, j->sb[i].rows);
    else if (j->ist) (void)ptr_matvec_tl3(&j->st[i], j->x, j->xt, j->k, yo, j->st[i].rows);
    else (void)ptr_matvec_i2(&j->vs[i], j->x, j->k, yo, j->si[i].rows);
}
typedef struct {
    int isb, ist, th, nslices;
    ptr_kernel k;
    const ptr_packed *bb, *tl;
    const pt_view *v;
    ptr_packed *sb, *st;
    pt_view *vs;
    pt_tensor *si;
    const pt_act_row *x;
    const ptr_b3b_act *xb;
    const ptr_tl3_act *xt;
    float *y;
    uint64_t rows, per;
} gemv_run;
static void gemv_run_fn(void *p) {
    gemv_run *c = p;
    if (c->th == 1) {
        if (c->isb) (void)ptr_matvec_b3b(c->bb, c->x, c->xb, c->k, c->y, c->rows);
        else if (c->ist) (void)ptr_matvec_tl3(c->tl, c->x, c->xt, c->k, c->y, c->rows);
        else (void)ptr_matvec_i2(c->v, c->x, c->k, c->y, c->rows);
    } else {
        gemv_job job = {c->isb, c->ist, c->k, c->sb, c->st, c->vs, c->si, c->x, c->xb, c->xt, c->y, c->per};
        static_pool_run(c->th, c->nslices, gemv_slice, &job);
    }
}

typedef struct { const float *xf; uint64_t cols; } qact_ctx;
static void qact_run(void *p) {
    qact_ctx *c = p;
    pt_act_row a; pt_act_init(&a);
    (void)pt_quantize_activations(c->xf, c->cols, &a);
    pt_act_free(&a);
}
typedef struct { const pt_act_row *x; int kind; } prep_ctx;
static void prep_run(void *p) {
    prep_ctx *c = p;
    if (c->kind == 0) { ptr_b3b_act a; memset(&a, 0, sizeof a); (void)ptr_prepare_b3b(c->x, &a); ptr_b3b_act_free(&a); }
    else { ptr_tl3_act a; memset(&a, 0, sizeof a); (void)ptr_prepare_tl3(c->x, &a); ptr_tl3_act_free(&a); }
}
typedef struct { const pt_view *v; const pt_act_row *x; float *y; uint64_t rows; ptr_kernel k; } i2k_ctx;
static void i2k_run(void *p) {
    i2k_ctx *c = p;
    (void)ptr_matvec_i2(c->v, c->x, c->k, c->y, c->rows);
}
typedef struct { const pt_view *v; const pt_act_row *x; float *y; uint64_t rows; } ship_ctx;
static void ship_run(void *p) {
    ship_ctx *c = p;
    (void)pt_matvec(c->v, c->x, c->y, c->rows, PT_AVX2, NULL);
}

static void section_pack(int threads) {
    printf("\n## M3. Packing\n\n### M3.1 Density\n\n| Format | Weight bits per weight | Notes |\n|---|---|---|\n");
    printf("| I2 (shipping compute) | 2.000 | 32 bytes per 128-weight block |\n");
    printf("| B3 (shipping storage, row-contiguous) | 1.600 | ceil(cols / 5) bytes per row; not block aligned |\n");
    printf("| B3B (research, block aligned) | 1.625 | 26 bytes per 128-weight block |\n");
    printf("| TL3 (research, sign + 4-bit index per 3) | 1.680 | 43 triples per block (1 zero pad), 860 bytes per 32 x 128 tile |\n");
    printf("| Entropy limit for uniform trits | 1.585 | log2(3) |\n");
    printf("\nPer-128-block float32 scales add 0.25 bpw to any of these; per-tensor adds about 0.\n");

    printf("\n### M3.2 Decode throughput (one thread, 2,048 x 8,192 weights, trits to int8)\n\n| Format | Path | Weights per ns | Packed input GB/s |\n|---|---|---|---|\n");
    {
        Rng r; rng_init(&r, 700);
        const uint64_t rows = 2048, cols = 8192;
        float *W = make_matrix(&r, rows, cols, DIST_GAUSS, 0.3, 0.2, 0);
        pt_tensor i2; pt_tensor_init(&i2);
        (void)pt_quantize_absmean(W, rows, cols, PT_PER_BLOCK, PT_I2, &i2, NULL);
        free(W);
        pt_tensor b3; pt_tensor_init(&b3);
        (void)pt_transcode(&i2, PT_B3, &b3);
        ptr_packed bb, tl;
        ptr_packed_init(&bb);
        ptr_packed_init(&tl);
        (void)ptr_pack_b3b(&i2, &bb);
        (void)ptr_pack_tl3(&i2, &tl);
        pt_view vi;
        (void)pt_view_of(&i2, &vi);
        int8_t *out = malloc((size_t)cols);
        static int8_t lut[243][5];
        for (int v = 0; v < 243; ++v) { int t = v; for (int k = 0; k < 5; ++k) { lut[v][k] = (int8_t)(t % 3 - 1); t /= 3; } }
        struct D { const char *f, *p; double bytes; int kind; bool ok; };
        const struct D ds[] = {
            {"I2", "scalar (shipping unpack_row)", (double)i2.codes_len, 0, true},
            {"I2", "AVX2", (double)i2.codes_len, 1, ptr_kernel_available(PTR_K_I2AVX2SIGNED)},
            {"B3", "scalar divide (shipping unpack_row)", (double)b3.codes_len, 2, true},
            {"B3", "scalar 243-entry table", (double)b3.codes_len, 3, true},
            {"B3B", "scalar divide", (double)bb.codes_len, 4, true},
            {"B3B", "AVX2 multiply-high", (double)bb.codes_len, 5, ptr_kernel_available(PTR_K_B3BAVX2)},
            {"TL3", "scalar", (double)tl.codes_len, 6, true},
        };
        for (int di = 0; di < 7; ++di) {
            const struct D d = ds[di];
            if (!d.ok) { printf("| %s | %s | n/a | n/a |\n", d.f, d.p); continue; }
            dec_ctx ctx = {rows, cols, d.kind == 2 || d.kind == 3 ? b3.codes : i2.codes,
                           d.kind == 2 || d.kind == 3 ? pt_tensor_row_bytes(&b3) : pt_tensor_row_bytes(&i2), out, lut, PT_I2, &vi, &bb, &tl, d.kind};
            if (d.kind == 0) ctx.codes = i2.codes, ctx.row_bytes = pt_tensor_row_bytes(&i2);
            const double ms = median_ms(5, dec_run, &ctx);
            printf("| %s | %s | %.2f | %.2f |\n", d.f, d.p, (double)(rows * cols) / (ms * 1e6), d.bytes / (ms * 1e6));
        }
        free(out);
        pt_tensor_free(&i2);
        pt_tensor_free(&b3);
        ptr_packed_free(&bb);
        ptr_packed_free(&tl);
    }

    printf("\n### M3.3 GEMV throughput (per-128-block scales, int8 activations)\n\n");
    printf("Every kernel's output is compared with the shipping scalar reference bit for bit on the same run.\n\n");
    printf("| Shape | Kernel | Threads | Median ms | Weights per ns | Packed weight GB/s | Bits match reference |\n|---|---|---|---|---|---|---|\n");
    const uint64_t nsizes[] = {2048ull, 8192ull};
    const ptr_kernel ks[] = {PTR_K_I2SCALAR, PTR_K_I2AVX2BIASED, PTR_K_I2AVX2SIGNED, PTR_K_I2AVX2ZEROSKIP,
                             PTR_K_B3BSCALAR, PTR_K_B3BAVX2, PTR_K_TL3SCALAR, PTR_K_TL3AVX2};
    for (int ni = 0; ni < 2; ++ni) {
        const uint64_t n = nsizes[ni], rows = n, cols = n;
        Rng r; rng_init(&r, 800 + n);
        float *W = make_matrix(&r, rows, cols, DIST_GAUSS, 0.3, 0.2, 0);
        pt_tensor i2; pt_tensor_init(&i2);
        (void)pt_quantize_absmean(W, rows, cols, PT_PER_BLOCK, PT_I2, &i2, NULL);
        free(W);
        ptr_packed bb, tl;
        ptr_packed_init(&bb);
        ptr_packed_init(&tl);
        (void)ptr_pack_b3b(&i2, &bb);
        (void)ptr_pack_tl3(&i2, &tl);
        pt_view v; (void)pt_view_of(&i2, &v);
        float *xf = make_act(&r, cols, 0, 20.0);
        pt_act_row x; pt_act_init(&x);
        (void)pt_quantize_activations(xf, cols, &x);
        ptr_b3b_act xb; memset(&xb, 0, sizeof xb);
        ptr_tl3_act xt; memset(&xt, 0, sizeof xt);
        (void)ptr_prepare_b3b(&x, &xb);
        (void)ptr_prepare_tl3(&x, &xt);
        float *ref = malloc((size_t)rows * sizeof *ref), *y = malloc((size_t)rows * sizeof *y);
        (void)ptr_matvec_i2(&v, &x, PTR_K_I2SCALAR, ref, rows);

        /* slices for multi-thread, built once per n */
        const uint64_t per = ((rows / (uint64_t)threads + 31) / 32) * 32;
        int nslices = 0;
        for (uint64_t r0 = 0; r0 < rows; r0 += per) ++nslices;
        pt_tensor *si = calloc((size_t)nslices, sizeof *si);
        ptr_packed *sb = calloc((size_t)nslices, sizeof *sb);
        ptr_packed *stl = calloc((size_t)nslices, sizeof *stl);
        pt_view *vs = calloc((size_t)nslices, sizeof *vs);
        int si_i = 0;
        for (uint64_t r0 = 0; r0 < rows; r0 += per, ++si_i) {
            const uint64_t r1 = rows < r0 + per ? rows : r0 + per;
            pt_tensor_init(&si[si_i]);
            si[si_i].packing = PT_I2;
            si[si_i].scale_mode = PT_PER_BLOCK;
            si[si_i].rows = r1 - r0;
            si[si_i].cols = cols;
            si[si_i].codes_len = (size_t)((r1 - r0) * cols / 4);
            si[si_i].codes = malloc(si[si_i].codes_len);
            memcpy(si[si_i].codes, i2.codes + r0 * cols / 4, si[si_i].codes_len);
            si[si_i].scales_len = (size_t)((r1 - r0) * cols / 128);
            si[si_i].scales = malloc(si[si_i].scales_len * sizeof(float));
            memcpy(si[si_i].scales, i2.scales + r0 * cols / 128, si[si_i].scales_len * sizeof(float));
            ptr_packed_init(&sb[si_i]);
            ptr_packed_init(&stl[si_i]);
            (void)ptr_pack_b3b(&si[si_i], &sb[si_i]);
            (void)ptr_pack_tl3(&si[si_i], &stl[si_i]);
            (void)pt_view_of(&si[si_i], &vs[si_i]);
        }

        for (int ki = 0; ki < 8; ++ki) {
            ptr_kernel k = ks[ki];
            if (!ptr_kernel_available(k)) continue;
            const int isb = k == PTR_K_B3BSCALAR || k == PTR_K_B3BAVX2;
            const int ist = k == PTR_K_TL3SCALAR || k == PTR_K_TL3AVX2;
            const double bytes = (double)(isb ? bb.codes_len : ist ? tl.codes_len : i2.codes_len);
            const int ths[2] = {1, threads};
            for (int ti = 0; ti < 2; ++ti) {
                const int th = ths[ti];
                if (th == threads && threads == 1) continue;
                gemv_run ctx = {isb, ist, th, nslices, k, &bb, &tl, &v, sb, stl, vs, si, &x, &xb, &xt, y, rows, si[0].rows};
                const double ms = median_ms(n == 2048 ? (th == 1 ? 15 : 15) : (th == 1 ? 5 : 7), gemv_run_fn, &ctx);
                const bool same = memcmp(y, ref, (size_t)rows * 4) == 0;
                printf("| %llu x %llu | %s | %d | %.3f | %.2f | %.2f | %s |\n", (unsigned long long)rows, (unsigned long long)cols,
                       ptr_kernel_name(k), th, ms, (double)(rows * cols) / (ms * 1e6), bytes / (ms * 1e6), same ? "yes" : "NO");
            }
        }
        if (pt_tier_supported(PT_AVX2)) {
            ship_ctx sc = {&v, &x, y, rows};
            const double ms = median_ms(n == 2048 ? 15 : 5, ship_run, &sc);
            const bool same = memcmp(y, ref, (size_t)rows * 4) == 0;
            printf("| %llu x %llu | shipping matvec() entry point, AVX2 tier | 1 | %.3f | %.2f | %.2f | %s |\n",
                   (unsigned long long)rows, (unsigned long long)cols, ms, (double)(rows * cols) / (ms * 1e6),
                   (double)i2.codes_len / (ms * 1e6), same ? "yes" : "NO");
        }
        qact_ctx qc = {xf, cols};
        prep_ctx pb = {&x, 0}, pt = {&x, 1};
        const double mq = median_ms(50, qact_run, &qc);
        const double mb = median_ms(50, prep_run, &pb);
        const double mt = median_ms(50, prep_run, &pt);
        printf("| %llu x %llu | activation prep: int8 quantize / B3B planes / TL3 tables | 1 | %.4f / %.4f / %.4f | | | |\n",
               (unsigned long long)rows, (unsigned long long)cols, mq, mb, mt);

        for (int i = 0; i < nslices; ++i) {
            pt_tensor_free(&si[i]);
            ptr_packed_free(&sb[i]);
            ptr_packed_free(&stl[i]);
        }
        free(si);
        free(sb);
        free(stl);
        free(vs);
        free(ref);
        free(y);
        free(xf);
        pt_act_free(&x);
        ptr_b3b_act_free(&xb);
        ptr_tl3_act_free(&xt);
        pt_tensor_free(&i2);
        ptr_packed_free(&bb);
        ptr_packed_free(&tl);
    }

    printf("\n### M3.4 Zero-skip\n\n");
    {
        Rng r; rng_init(&r, 900);
        const uint64_t rows = 2048, cols = 8192, nb = cols / 128;
        float *W = make_matrix(&r, rows, cols, DIST_GAUSS, 0.3, 0.2, 0);
        pt_tensor i2; pt_tensor_init(&i2);
        (void)pt_quantize_absmean(W, rows, cols, PT_PER_BLOCK, PT_I2, &i2, NULL);
        free(W);
        int8_t *q = unpack_all(&i2);
        uint64_t zeros = 0, zblocks = 0, z32 = 0;
        for (uint64_t i = 0; i < rows; ++i)
            for (uint64_t b = 0; b < nb; ++b) {
                int zb = 0;
                for (int k = 0; k < 128; ++k) zb += q[(size_t)(i * cols + b * 128 + (uint64_t)k)] == 0;
                zeros += (uint64_t)zb;
                zblocks += zb == 128;
                for (int g = 0; g < 4; ++g) {
                    int z = 0;
                    for (int k = 0; k < 32; ++k) z += q[(size_t)(i * cols + b * 128 + (uint64_t)(g * 32 + k))] == 0;
                    z32 += z == 32;
                }
            }
        printf("Absmean on Gaussian weights: %.1f%% of weights are zero, %llu of %llu 128-blocks and %llu of %llu 32-groups "
               "are all zero (expected about 0.31^128 and 0.31^32, effectively never).\n\n",
               100.0 * (double)zeros / (double)(rows * cols), (unsigned long long)zblocks, (unsigned long long)(rows * nb),
               (unsigned long long)z32, (unsigned long long)(rows * nb * 4));
        printf("| All-zero blocks | Biased AVX2, ms | Biased + zero-skip, ms | Speed-up |\n|---|---|---|---|\n");
        float *xf = make_act(&r, cols, 0, 20.0);
        pt_act_row x; pt_act_init(&x);
        (void)pt_quantize_activations(xf, cols, &x);
        for (int pct = 0; pct <= 99; pct = (pct == 0 ? 50 : pct == 50 ? 90 : pct == 90 ? 99 : 100)) {
            pt_tensor t; pt_tensor_init(&t);
            t.packing = PT_I2;
            t.scale_mode = PT_PER_BLOCK;
            t.rows = rows;
            t.cols = cols;
            t.codes_len = i2.codes_len;
            t.codes = malloc(t.codes_len);
            memcpy(t.codes, i2.codes, t.codes_len);
            t.scales_len = i2.scales_len;
            t.scales = malloc(t.scales_len * sizeof(float));
            memcpy(t.scales, i2.scales, t.scales_len * sizeof(float));
            int8_t *qq = malloc((size_t)(rows * cols));
            memcpy(qq, q, (size_t)(rows * cols));
            Rng rz; rng_init(&rz, 901);
            for (uint64_t i = 0; i < rows; ++i)
                for (uint64_t b = 0; b < nb; ++b)
                    if ((double)(rng_u64(&rz) % 10000) < pct * 100.0) memset(qq + i * cols + b * 128, 0, 128);
            for (uint64_t i = 0; i < rows; ++i) (void)pt_pack_row(qq + i * cols, cols, PT_I2, t.codes + i * cols / 4);
            free(qq);
            pt_view vw; (void)pt_view_of(&t, &vw);
            float *y1 = malloc((size_t)rows * sizeof *y1), *y2 = malloc((size_t)rows * sizeof *y2);
            if (!ptr_kernel_available(PTR_K_I2AVX2ZEROSKIP)) {
                printf("| %d%% | n/a | n/a | |\n", pct);
                free(y1);
                free(y2);
                pt_tensor_free(&t);
                continue;
            }
            i2k_ctx c1 = {&vw, &x, y1, rows, PTR_K_I2AVX2BIASED};
            i2k_ctx c2 = {&vw, &x, y2, rows, PTR_K_I2AVX2ZEROSKIP};
            const double a = median_ms(9, i2k_run, &c1);
            const double b = median_ms(9, i2k_run, &c2);
            printf("| %d%% | %.3f | %.3f | %.2fx%s |\n", pct, a, b, a / b, memcmp(y1, y2, (size_t)rows * 4) ? " (BITS DIFFER)" : "");
            free(y1);
            free(y2);
            pt_tensor_free(&t);
        }
        free(q);
        free(xf);
        pt_act_free(&x);
        pt_tensor_free(&i2);
    }
}

typedef struct { const int16_t *x; size_t n; uint32_t eps; int32_t *y; } rms_ctx;
static void rms_run(void *p) { rms_ctx *c = p; (void)ptr_rmsnorm_q16(c->x, c->n, c->eps, c->y); }
typedef struct { const int32_t *z; size_t n; ptr_exp2 m; uint32_t *p; } smx_ctx;
static void smx_run(void *p) { smx_ctx *c = p; (void)ptr_softmax_q16(c->z, c->n, c->m, c->p); }

static void section_softmax(void) {
    printf("\n## M4. Integer softmax and RMSNorm\n\n### M4.1 2^f for f in [0, 1), exhaustive over all 65,536 Q16 inputs\n\n");
    printf("| Method | Table bytes | Max relative error | Mean relative error |\n|---|---|---|---|\n");
    const ptr_exp2 methods[3] = {PTR_EXP2_TABLE256, PTR_EXP2_TABLE64LERP, PTR_EXP2_POLY3};
    for (int mi = 0; mi < 3; ++mi) {
        ptr_exp2 m = methods[mi];
        double mx = 0, mean = 0;
        for (uint32_t f = 0; f < 65536; ++f) {
            const double e = fabs((double)ptr_exp2_frac_q30(f, m) / 1073741824.0 / exp2((double)f / 65536.0) - 1.0);
            if (e > mx) mx = e;
            mean += e / 65536.0;
        }
        printf("| %s | %d | %.2e | %.2e |\n", ptr_exp2_name(m), m == PTR_EXP2_TABLE256 ? 1024 : m == PTR_EXP2_TABLE64LERP ? 260 : 16, mx, mean);
    }
    const double l2e = 1.0 / log(2.0);
    printf("\nlog2(e) in fixed point: Q16 relative error %.2e, Q30 relative error %.2e. At a max-subtracted logit of -30 that "
           "moves the exponent by %.2e (Q16) or %.2e (Q30), a relative change in that weight of the same size.\n",
           fabs(round(l2e * 65536.0) / 65536.0 / l2e - 1), fabs(round(l2e * 1073741824.0) / 1073741824.0 / l2e - 1),
           30 * fabs(round(l2e * 65536.0) / 65536.0 - l2e) * log(2.0),
           30 * fabs(round(l2e * 1073741824.0) / 1073741824.0 - l2e) * log(2.0));

    printf("\n### M4.2 Softmax against double (probabilities in Q16; 200 rows per case)\n\n");
    printf("'Downstream' is max |sum (p - p_ref) v| over 64 random value columns in [-1, 1], the error an attention output would see. "
           "The Q16 output grid alone allows up to n / 2 * 2^-16 of L1 error.\n\n");
    printf("| Logits | n | Method | Output | Max abs error in p | Max rel error, p > 1e-3 | Mean L1 error | Max downstream error |\n|---|---|---|---|---|---|---|---|\n");
    struct SC { const char *name; double sigma; int peaked; };
    const struct SC cases[] = {{"N(0, 1)", 1.0, 0}, {"N(0, 3)", 3.0, 0}, {"N(0, 8)", 8.0, 0}, {"one logit +10 above N(0, 1)", 1.0, 1}};
    const size_t ns[3] = {128, 1024, 4096};
    const int obs[2] = {16, 24};
    for (int ci = 0; ci < 4; ++ci) {
        const struct SC c = cases[ci];
        for (int ni = 0; ni < 3; ++ni) {
            const size_t n = ns[ni];
            for (int oi = 0; oi < 2; ++oi) {
                const int ob = obs[oi];
                for (int mi = 0; mi < 3; ++mi) {
                    ptr_exp2 m = methods[mi];
                    if (ob == 24 && c.peaked) continue;
                    Rng r; rng_init(&r, 1000 + n);
                    const double one = ldexp(1.0, ob);
                    double mabs = 0, mrel = 0, l1 = 0, down = 0;
                    int32_t *z = malloc(n * sizeof *z);
                    uint32_t *p = malloc(n * sizeof *p);
                    double *zd = malloc(n * sizeof *zd);
                    double *pr = malloc(n * sizeof *pr);
                    double *vcol = malloc(n * 64 * sizeof *vcol);
                    for (size_t i = 0; i < n * 64; ++i) vcol[i] = 2.0 * rng_u(&r) - 1.0;
                    for (int row = 0; row < 200; ++row) {
                        for (size_t i = 0; i < n; ++i) zd[i] = c.sigma * rng_gauss(&r);
                        if (c.peaked) zd[(size_t)(rng_u64(&r) % n)] += 10.0;
                        for (size_t i = 0; i < n; ++i) {
                            z[i] = (int32_t)lround(zd[i] * 65536.0);
                            zd[i] = (double)z[i] / 65536.0;
                        }
                        (void)ptr_softmax_fixed(z, n, m, ob, p);
                        double mx = zd[0];
                        for (size_t i = 1; i < n; ++i) if (zd[i] > mx) mx = zd[i];
                        double s = 0;
                        for (size_t i = 0; i < n; ++i) { pr[i] = exp(zd[i] - mx); s += pr[i]; }
                        double rl1 = 0;
                        for (size_t i = 0; i < n; ++i) {
                            pr[i] /= s;
                            const double e = fabs((double)p[i] / one - pr[i]);
                            if (e > mabs) mabs = e;
                            rl1 += e;
                            if (pr[i] > 1e-3) {
                                const double re = e / pr[i];
                                if (re > mrel) mrel = re;
                            }
                        }
                        l1 += rl1 / 200.0;
                        for (int col = 0; col < 64; ++col) {
                            double d = 0;
                            for (size_t i = 0; i < n; ++i) d += ((double)p[i] / one - pr[i]) * vcol[i * 64 + (size_t)col];
                            const double ad = fabs(d);
                            if (ad > down) down = ad;
                        }
                    }
                    printf("| %s | %zu | %s | Q%d | %.2e | %.2e | %.2e | %.2e |\n", c.name, n, ptr_exp2_name(m), ob, mabs, mrel, l1, down);
                    free(z);
                    free(p);
                    free(zd);
                    free(pr);
                    free(vcol);
                }
            }
        }
    }
}

static void section_norm(void) {
    printf("\n### M4.3 Integer RMSNorm\n\n");
    printf("| Newton steps from the 64-entry seed | Max relative error of 1/sqrt, dense sweep of [1, 4) |\n|---|---|\n");
    for (int s = 0; s < 4; ++s) {
        double w = 0;
        for (uint64_t u = 1ull << 30; u < (1ull << 32); u += 1021) {
            const double e = fabs((double)ptr_rsqrt_q30((uint32_t)u, s) / 1073741824.0 * sqrt((double)u / 1073741824.0) - 1.0);
            if (e > w) w = e;
        }
        printf("| %d | %.2e |\n", s, w);
    }
    printf("\nEnd-to-end against double on the float row (2,560 wide, 2,000 rows, Gaussian plus 4 outlier channels at 30 sigma). "
           "The input is quantized per row (absmax) to int8 or int16 first; the norm itself is exact integer math.\n\n");
    printf("| Input | Max abs error (units of the normalized value) | RMS error | Max error on the outlier channels |\n|---|---|---|---|\n");
    for (int bits = 8; bits <= 16; bits += 8) {
        Rng r; rng_init(&r, 1100);
        double mx = 0, se = 0, cnt = 0, mo = 0;
        const size_t n = 2560;
        const double lim = bits == 8 ? 127.0 : 32767.0;
        int16_t *xi = malloc(n * sizeof *xi);
        int32_t *y = malloc(n * sizeof *y);
        for (int row = 0; row < 2000; ++row) {
            float *x = make_act(&r, n, 0, 20.0);
            size_t outl[4];
            for (int k = 0; k < 4; ++k) {
                const size_t i = (size_t)(rng_u64(&r) % n);
                x[i] = (float)(30.0 * (rng_u64(&r) & 1 ? 1 : -1));
                outl[k] = i;
            }
            double amax = 0;
            for (size_t i = 0; i < n; ++i) {
                const double a = fabs((double)x[i]);
                if (a > amax) amax = a;
            }
            for (size_t i = 0; i < n; ++i) xi[i] = (int16_t)nearbyint((double)x[i] / amax * lim);
            const double scale = lim / amax;
            const uint32_t eps = (uint32_t)fmax(1.0, round(1e-6 * scale * scale * 256.0));
            (void)ptr_rmsnorm_q16(xi, n, eps, y);
            double ss = 0;
            for (size_t i = 0; i < n; ++i) ss += (double)x[i] * (double)x[i];
            const double rs = 1.0 / sqrt(ss / (double)n + 1e-6);
            for (size_t i = 0; i < n; ++i) {
                const double e = fabs((double)y[i] / 65536.0 - (double)x[i] * rs);
                if (e > mx) mx = e;
                se += e * e;
                cnt += 1;
            }
            for (int k = 0; k < 4; ++k) {
                const size_t i = outl[k];
                const double e = fabs((double)y[i] / 65536.0 - (double)x[i] * rs);
                if (e > mo) mo = e;
            }
            free(x);
        }
        printf("| int%d | %.2e | %.2e | %.2e |\n", bits, mx, sqrt(se / cnt), mo);
        free(xi);
        free(y);
    }
    printf("\nSafe input bounds (enforced, refused otherwise with zeroed output) and the largest intermediates they allow:\n\n");
    printf("| Quantity | Bound | Worst case | Fits |\n|---|---|---|---|\n");
    printf("| x_i | -32767..32767 (int16, -32768 refused) | 2^15 | |\n");
    printf("| n | 1..2^20 | 2^20 | |\n");
    printf("| sum of squares | int64 | 32767^2 x 2^20 < 2^50 | yes, 2^13 headroom |\n");
    printf("| mean with S fractional bits | S even, 12..30, chosen so ss << S < 2^62 | < 2^62 | yes |\n");
    printf("| eps term | eps_q8 (1..2^32-1) << (S - 8) | < 2^54 | yes, v < 2^63 |\n");
    printf("| Newton intermediates | u < 2^32, y <= 2^30 | u * y^2 < 2^62, y * (3 - u y^2) < 2^62 | yes |\n");
    printf("| x_i * R | |x| < 2^15, R <= 2^30 | < 2^45 | yes |\n");
    printf("| output | |x| / rms <= sqrt(n) | 2^10 in Q16 = 2^26 | yes (int32; clamped at 2^30 anyway) |\n");
    {
        const size_t n = PTR_MAX_NORM;
        int16_t *x = malloc(n * sizeof *x);
        int32_t *y = malloc(n * sizeof *y);
        for (size_t i = 0; i < n; ++i) x[i] = 32767;
        const pt_status a = ptr_rmsnorm_q16(x, n, 0xFFFFFFFFu, y);
        const double ya = (double)y[0] / 65536.0;
        for (size_t i = 0; i < n; ++i) x[i] = 0;
        x[0] = 32767;
        const pt_status b = ptr_rmsnorm_q16(x, n, 1, y);
        printf("\nWorst cases run: all 32767 at n = 2^20 with the largest eps: %s, y[0] = %.6f; one spike at n = 2^20: %s, "
               "y[0] = %.4f (double: %.4f).\n", pt_status_name(a), ya, pt_status_name(b),
               (double)y[0] / 65536.0, 32767.0 / sqrt(32767.0 * 32767.0 / 1048576.0 + 1.0 / 256.0));
        free(x);
        free(y);
    }
    {
        Rng r; rng_init(&r, 1200);
        const size_t n = 4096;
        int16_t *x = malloc(n * sizeof *x);
        int32_t *y = malloc(n * sizeof *y);
        int32_t *z = malloc(n * sizeof *z);
        uint32_t *p = malloc(n * sizeof *p);
        for (size_t i = 0; i < n; ++i) x[i] = (int16_t)lround(rng_gauss(&r) * 3000);
        for (size_t i = 0; i < n; ++i) z[i] = (int32_t)lround(rng_gauss(&r) * 3 * 65536);
        rms_ctx rc = {x, n, 1, y};
        const double a = median_ms(200, rms_run, &rc);
        printf("\nScalar speed, one thread, n = 4,096: RMSNorm %.2f ns per element", a * 1e6 / (double)n);
        const ptr_exp2 methods[3] = {PTR_EXP2_TABLE256, PTR_EXP2_TABLE64LERP, PTR_EXP2_POLY3};
        const char *shortn[3] = {"table 256", "table 64 + lerp", "poly 3"};
        for (int mi = 0; mi < 3; ++mi) {
            smx_ctx sc = {z, n, methods[mi], p};
            const double b = median_ms(200, smx_run, &sc);
            printf("; softmax (%s) %.2f ns", shortn[mi], b * 1e6 / (double)n);
        }
        printf(" per element.\n");
        free(x);
        free(y);
        free(z);
        free(p);
    }
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "all";
    int threads = 4;
    if (argc > 2) {
        threads = atoi(argv[2]);
        if (threads < 1) threads = 1;
        if (threads > 8) threads = 8;
    }
    printf("# Ternary measurements\n\nTier detected: %s. AVX2 research kernels: %s. Threads for multi-thread rows: %d.\n",
           pt_tier_name(pt_detect_tier()), ptr_kernel_available(PTR_K_I2AVX2SIGNED) ? "yes" : "no", threads);
    const double t0 = now_ms();
    if (!strcmp(what, "scales") || !strcmp(what, "all")) section_scales();
    if (!strcmp(what, "accum") || !strcmp(what, "all")) section_accum();
    if (!strcmp(what, "pack") || !strcmp(what, "all")) section_pack(threads);
    if (!strcmp(what, "softmax") || !strcmp(what, "all")) section_softmax();
    if (!strcmp(what, "norm") || !strcmp(what, "all")) section_norm();
    printf("\n(section run time %.1f s)\n", (now_ms() - t0) / 1000.0);
    return 0;
}
