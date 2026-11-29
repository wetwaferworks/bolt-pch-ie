/* Bolt PCHIE - NanoQuant LB-ADMM initialization (C11 port of Cortana's clean-room implementation). See pchie_nanoquant.h. */
#include "pchie_c/pc_math.h"
#include "pchie/pchie_nanoquant.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nq_memory.h"
#define nq_sqrt(x) _Generic((x), float: sqrtf, default: sqrt)(x)
#define nq_fabs(x) _Generic((x), float: fabsf, default: fabs)(x)
#ifdef _OPENMP
#include <omp.h>
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#pragma float_control(precise, on)
#pragma fp_contract(off)
#endif

static void set_error(char *error, size_t cap, const char *msg) {
    if (!error || cap == 0) return;
    snprintf(error, cap, "%s", msg ? msg : "");
}

static void zero_outputs(int8_t *u_sign, int8_t *v_sign, float *s1, float *s2, int rows, int cols, int rank,
                         pchie_nq_stats *stats) {
    const uint64_t ur = (uint64_t)rows * (uint64_t)(rank > 0 ? rank : 0);
    const uint64_t vr = (uint64_t)cols * (uint64_t)(rank > 0 ? rank : 0);
    if (u_sign && ur) memset(u_sign, 0, (size_t)ur);
    if (v_sign && vr) memset(v_sign, 0, (size_t)vr);
    if (s1 && rows > 0) memset(s1, 0, (size_t)rows * sizeof(float));
    if (s2 && cols > 0) memset(s2, 0, (size_t)cols * sizeof(float));
    if (stats) memset(stats, 0, sizeof(*stats));
}

void pchie_nq_config_init(pchie_nq_config *config) {
    if (!config) return;
    memset(config, 0, sizeof(*config));
    config->bits = 1.0f;
    config->rank = 0;
    config->outer_iters = 400;
    config->inner_iters = 5;
    config->reg = 0.03f;
    config->eps = 1e-12f;
    config->rho_cubic = 0;
    config->seed = 0;
    config->transpose_wide = 1;
    config->use_cuda = 1;
}

int pchie_nq_choose_rank(int rows, int cols, float bits) {
    if (rows <= 0 || cols <= 0 || !(bits > 0.0f) || !isfinite(bits)) return 0;
    const double a = (double)rows;
    const double b = (double)cols;
    double rank = (bits * a * b) / (a + b) - 16.0;
    int r = (int)rank;
    if (r < 0) r = 0;
    r = (r / 32) * 32;
    if (r == 0) r = 32;
    const int cap = rows < cols ? rows : cols;
    if (r > cap) r = cap;
    if (r <= 0) r = cap < 32 ? cap : 32;
    return r;
}

uint64_t pchie_nq_packed_bytes(int rows, int cols, int rank, int scale_bytes) {
    if (rows <= 0 || cols <= 0 || rank <= 0 || scale_bytes <= 0) return 0;
    const uint64_t ubits = (uint64_t)rows * (uint64_t)rank;
    const uint64_t vbits = (uint64_t)cols * (uint64_t)rank;
    const uint64_t ubytes = (ubits + 7) / 8;
    const uint64_t vbytes = (vbits + 7) / 8;
    const uint64_t scales = (uint64_t)scale_bytes * ((uint64_t)rows + (uint64_t)cols);
    return ubytes + vbytes + scales;
}

void pchie_nq_pack_signs(const int8_t *signs, uint64_t count, uint8_t *bytes) {
    if (!signs || !bytes) return;
    const uint64_t nbytes = (count + 7) / 8;
    memset(bytes, 0, (size_t)nbytes);
    for (uint64_t i = 0; i < count; ++i) {
        if (signs[i] > 0) bytes[i / 8] = (uint8_t)(bytes[i / 8] | (uint8_t)(1u << (i % 8)));
    }
}

void pchie_nq_unpack_signs(const uint8_t *bytes, uint64_t count, int8_t *signs) {
    if (!bytes || !signs) return;
    for (uint64_t i = 0; i < count; ++i) {
        signs[i] = (bytes[i / 8] & (uint8_t)(1u << (i % 8))) ? (int8_t)1 : (int8_t)-1;
    }
}

/* ---------- RNG (SplitMix64 + Box-Muller) ---------- */

typedef struct NqRng {
    uint64_t state;
} NqRng;

static uint64_t splitmix64(uint64_t *state) {
    uint64_t z = (*state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static double rng_uniform(NqRng *rng) {
    return (splitmix64(&rng->state) >> 11) * (1.0 / 9007199254740992.0);
}

static float rng_normal(NqRng *rng) {
    double u, v, s;
    do {
        u = 2.0 * rng_uniform(rng) - 1.0;
        v = 2.0 * rng_uniform(rng) - 1.0;
        s = u * u + v * v;
    } while (s >= 1.0 || s == 0.0);
    return (float)(u * nq_sqrt(-2.0 * pc_log(s) / s));
}

static void fill_randn(float *a, uint64_t n, NqRng *rng) {
    for (uint64_t i = 0; i < n; ++i) a[i] = rng_normal(rng);
}

/* ---------- small dense linear algebra (row-major) ---------- */

static float dot(const float *a, const float *b, int n) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += (double)a[i] * (double)b[i];
    return (float)s;
}

static float nrm2(const float *a, int n) {
    return nq_sqrt(dot(a, a, n));
}

/* C[m,n] = alpha * op(A) * op(B) + beta * C. All row-major.
 * transA/transB 0: A is m x k / B is k x n; 1: A is k x m / B is n x k. */
static void gemm(int transA, int transB, int m, int n, int k, float alpha,
                 const float *A, const float *B, float beta, float *C) {
    if (beta == 0.0f) {
        memset(C, 0, (size_t)m * (size_t)n * sizeof(float));
    } else if (beta != 1.0f) {
        for (int i = 0, t = m * n; i < t; ++i) C[i] *= beta;
    }
    if (alpha == 0.0f) return;

    const int lda = transA ? m : k;
    const int ldb = transB ? k : n;
    /* Tiled over i,j to keep the inner product in cache. */
    const int TS = 64;
    const int ntiles = (m + TS - 1) / TS;
#ifdef _OPENMP
#pragma omp parallel for schedule(static)
#endif
    for (int tile = 0; tile < ntiles; ++tile) {
        const int i0 = tile * TS;
        const int i1 = i0 + TS < m ? i0 + TS : m;
        for (int j0 = 0; j0 < n; j0 += TS) {
            const int j1 = j0 + TS < n ? j0 + TS : n;
            for (int p0 = 0; p0 < k; p0 += TS) {
                const int p1 = p0 + TS < k ? p0 + TS : k;
                for (int i = i0; i < i1; ++i) {
                    for (int p = p0; p < p1; ++p) {
                        const float a = alpha * (transA ? A[p * lda + i] : A[i * lda + p]);
                        float *crow = C + (size_t)i * (size_t)n;
                        if (!transB) {
                            const float *brow = B + (size_t)p * (size_t)ldb;
                            for (int j = j0; j < j1; ++j) crow[j] += a * brow[j];
                        } else {
                            for (int j = j0; j < j1; ++j) crow[j] += a * B[(size_t)j * (size_t)ldb + (size_t)p];
                        }
                    }
                }
            }
        }
    }
}

static void gemm_auto(int transA, int transB, int m, int n, int k, float alpha,
                      const float *A, const float *B, float beta, float *C) {
    gemm(transA, transB, m, n, k, alpha, A, B, beta, C);
}

/* Cholesky solve (A + stab I) X = B, A is r x r symmetric (we form it as XtX), B and X are r x nrhs, row-major. */
static int cholesky_solve(int r, float *A, int nrhs, float *B, float stab, float eps) {
    /* Symmetrize and add stabilizer on the diagonal. */
    for (int i = 0; i < r; ++i) {
        for (int j = i + 1; j < r; ++j) {
            const float s = 0.5f * (A[i * r + j] + A[j * r + i]);
            A[i * r + j] = A[j * r + i] = s;
        }
        float d = A[i * r + i] + stab;
        if (d < eps) d = eps;
        A[i * r + i] = d;
    }
    /* In-place Cholesky (lower). */
    for (int i = 0; i < r; ++i) {
        for (int j = 0; j <= i; ++j) {
            double s = A[i * r + j];
            for (int p = 0; p < j; ++p) s -= (double)A[i * r + p] * (double)A[j * r + p];
            if (i == j) {
                if (s < (double)eps) s = (double)eps;
                A[i * r + i] = (float)nq_sqrt(s);
            } else {
                A[i * r + j] = (float)(s / (double)A[j * r + j]);
            }
        }
        for (int j = i + 1; j < r; ++j) A[i * r + j] = 0.0f;
    }
    /* Solve L Y = B, then L^T X = Y, overwriting B. */
    for (int c = 0; c < nrhs; ++c) {
        for (int i = 0; i < r; ++i) {
            double s = B[i * nrhs + c];
            for (int p = 0; p < i; ++p) s -= (double)A[i * r + p] * (double)B[p * nrhs + c];
            B[i * nrhs + c] = (float)(s / (double)A[i * r + i]);
        }
        for (int i = r - 1; i >= 0; --i) {
            double s = B[i * nrhs + c];
            for (int p = i + 1; p < r; ++p) s -= (double)A[p * r + i] * (double)B[p * nrhs + c];
            B[i * nrhs + c] = (float)(s / (double)A[i * r + i]);
        }
    }
    return 1;
}

/* Solve (X^T X + stab I) Factor = X^T Y + rho (Z - U)
 * X is n x r, Y is n x m, Z,U,Factor are r x m? In the official code Factor has the same shape as Z (which is
 * passed as A.T so r x out). We'll keep:
 *   X: n x r  (row-major)
 *   Y: n x m
 *   Z, U, Out: r x m   ... actually official Z is mid x out if we pass A.T, but then they transpose back.
 * Easier: work with factors as (dim x rank) row-major, matching U (rows x r).
 *
 * Official: (X^T X + stab I) Factor = X^T Y + rho (Z - U) with Factor, Z, U all (k x m) if Y is (n x m), X is (n x k).
 * Then A = Factor^T is (m x k).
 *
 * We'll implement that and transpose around it.
 */
static void admm_solve_factor(nq_memory *mem, const float *X, int n, int r, const float *Y, int m,
                              const float *Z, const float *U, float rho, float reg, float eps, float *Out) {
    nq_node *mark = mem->head;
    /* system r x r = X^T X */
    float *sys = nq_alloc(mem, ((size_t)r * (size_t)r), sizeof(float));
    gemm_auto(1, 0, r, r, n, 1.0f, X, X, 0.0f, sys);
    double diag_mean = 0.0;
    for (int i = 0; i < r; ++i) diag_mean += nq_fabs((double)sys[i * r + i]);
    diag_mean = (r > 0) ? diag_mean / (double)r : 0.0;
    float stab = (float)(rho * diag_mean + (double)reg);
    if (stab < eps) stab = eps;

    /* rhs = X^T Y + rho (Z - U), shape r x m */
    float *rhs = nq_alloc(mem, ((size_t)r * (size_t)m), sizeof(float));
    gemm_auto(1, 0, r, m, n, 1.0f, X, Y, 0.0f, rhs);
    const float prho = rho;
    for (int i = 0, t = r * m; i < t; ++i) rhs[i] += prho * (Z[i] - U[i]);

    cholesky_solve(r, sys, m, rhs, stab, eps);
    memcpy(Out, rhs, (size_t)r * (size_t)m * sizeof(float));
    nq_release(mem, mark);
}

/* SVID rank-1 approximation of a p x q matrix: sign(W) * outer(u, v) of |W|. */
static void svid_rank1(nq_memory *mem, const float *W, int p, int q, int iters, NqRng *rng, float eps, float *Z) {
    nq_node *mark = mem->head;
    float *absW = nq_alloc(mem, ((size_t)p * (size_t)q), sizeof(float));
    for (int i = 0, t = p * q; i < t; ++i) absW[i] = nq_fabs(W[i]);
    float *v = nq_alloc(mem, ((size_t)q), sizeof(float));
    float *u = nq_alloc(mem, ((size_t)p), sizeof(float));
    fill_randn(v, (uint64_t)q, rng);
    float vn = nrm2(v, q);
    if (vn < eps) v[0] = 1.0f;
    else for (int j = 0; j < q; ++j) v[j] /= vn;
    for (int t = 0; t < iters; ++t) {
        /* u = absW * v */
        memset(u, 0, (size_t)p * sizeof(float));
        for (int i = 0; i < p; ++i) {
            const float *row = absW + (size_t)i * (size_t)q;
            u[i] = dot(row, v, q);
        }
        float un = nrm2(u, p);
        if (un < eps) u[0] = 1.0f;
        else for (int i = 0; i < p; ++i) u[i] /= un;
        /* v = absW^T * u */
        memset(v, 0, (size_t)q * sizeof(float));
        for (int i = 0; i < p; ++i) {
            const float *row = absW + (size_t)i * (size_t)q;
            const float ui = u[i];
            for (int j = 0; j < q; ++j) v[j] += ui * row[j];
        }
        vn = nrm2(v, q);
        if (vn < eps) v[0] = 1.0f;
        else for (int j = 0; j < q; ++j) v[j] /= vn;
    }
    /* sigma = |absW v|, u_scaled = (absW v) */
    float *Av = nq_alloc(mem, ((size_t)p), sizeof(float));
    for (int i = 0; i < p; ++i) Av[i] = dot(absW + (size_t)i * (size_t)q, v, q);
    const float sigma = nrm2(Av, p);
    for (int i = 0; i < p; ++i) {
        const float ui = Av[i]; /* already u * sigma */
        const float *row = W + (size_t)i * (size_t)q;
        float *zrow = Z + (size_t)i * (size_t)q;
        for (int j = 0; j < q; ++j) {
            const float sg = (row[j] >= 0.0f) ? 1.0f : -1.0f;
            zrow[j] = ui * v[j] * sg;
        }
    }
    (void)sigma;
    nq_release(mem, mark);
}

static void col_normalize_transpose(const float *B, int r, int n, float eps, float *X) {
    /* B is r x n (rows = rank components). X is n x r, X[:,k] = B[k,:]^T / ||B[k,:]|| */
    for (int k = 0; k < r; ++k) {
        const float *brow = B + (size_t)k * (size_t)n;
        float nrm = nrm2(brow, n);
        if (nrm < eps) nrm = eps;
        const float inv = 1.0f / nrm;
        for (int j = 0; j < n; ++j) X[(size_t)j * (size_t)r + (size_t)k] = brow[j] * inv;
    }
}

static void row_normalize_as_X(nq_memory *mem, const float *A, int m, int r, float eps, float *X) {
    nq_node *mark = mem->head;
    /* A is m x r. X is m x r, X[:,k] = A[:,k] / ||A[:,k]|| */
    float *nrm = nq_alloc(mem, ((size_t)r), sizeof(float));
    for (int i = 0; i < m; ++i) {
        const float *arow = A + (size_t)i * (size_t)r;
        for (int k = 0; k < r; ++k) nrm[k] += arow[k] * arow[k];
    }
    for (int k = 0; k < r; ++k) {
        float s = nq_sqrt(nrm[k]);
        if (s < eps) s = eps;
        nrm[k] = 1.0f / s;
    }
    for (int i = 0; i < m; ++i) {
        const float *arow = A + (size_t)i * (size_t)r;
        float *xrow = X + (size_t)i * (size_t)r;
        for (int k = 0; k < r; ++k) xrow[k] = arow[k] * nrm[k];
    }
    nq_release(mem, mark);
}

static void transpose(const float *A, int m, int n, float *At) {
    for (int i = 0; i < m; ++i)
        for (int j = 0; j < n; ++j)
            At[(size_t)j * (size_t)m + (size_t)i] = A[(size_t)i * (size_t)n + (size_t)j];
}

static float frobenius(const float *A, uint64_t n) {
    double s = 0.0;
    for (uint64_t i = 0; i < n; ++i) s += (double)A[i] * (double)A[i];
    return (float)nq_sqrt(s);
}

void pchie_nq_accumulate_error(const float *w, const int8_t *u_sign, const int8_t *v_sign, const float *s1,
                               const float *s2, int rows, int cols, int rank, pchie_nq_stats *stats) {
    if (!w || !u_sign || !v_sign || !s1 || !s2 || !stats || rows <= 0 || cols <= 0 || rank <= 0) return;
    double sw2 = 0.0, se2 = 0.0, swr = 0.0, sr2 = 0.0;
    for (int i = 0; i < rows; ++i) {
        const int8_t *ui = u_sign + (size_t)i * (size_t)rank;
        const float si = s1[i];
        for (int j = 0; j < cols; ++j) {
            const int8_t *vj = v_sign + (size_t)j * (size_t)rank;
            int acc = 0;
            for (int k = 0; k < rank; ++k) acc += (int)ui[k] * (int)vj[k];
            const double what = (double)si * (double)acc * (double)s2[j];
            const double ww = (double)w[(size_t)i * (size_t)cols + (size_t)j];
            const double e = ww - what;
            sw2 += ww * ww;
            se2 += e * e;
            swr += ww * what;
            sr2 += what * what;
        }
    }
    stats->weight_count = (uint64_t)rows * (uint64_t)cols;
    const double den = nq_sqrt(sw2) * nq_sqrt(sr2);
    stats->cosine = (den > 0.0) ? (swr / den) : 0.0;
    stats->relative_error = (sw2 > 0.0) ? nq_sqrt(se2 / sw2) : 0.0;
}

static float rho_at(const pchie_nq_config *c, int it, int n) {
    if (n <= 0) return 1.0f;
    const double x = (double)it / (double)n;
    if (c->rho_cubic) {
        const double y = x < 1.0 ? x : 1.0;
        return (float)(y * y * y);
    }
    return (float)x;
}

static int nq_gdot(const int8_t *us, const int8_t *vs, int r, int i, int j) {
    const int8_t *ui = us + (size_t)i*(size_t)r;
    const int8_t *vj = vs + (size_t)j*(size_t)r;
    int acc = 0;
    for(int k=0;k<r;++k) acc += (int)ui[k]*(int)vj[k];
    return acc;
}

static pchie_nq_status factorize_core(nq_memory *mem, const float *W, int rows, int cols, const float *d_in, const float *d_out,
                                      const pchie_nq_config *cfg, int rank, int8_t *u_sign, int8_t *v_sign,
                                      float *s1, float *s2, pchie_nq_stats *stats, char *error, size_t errcap) {
    const float eps = cfg->eps > 0.0f ? cfg->eps : 1e-12f;
    const int r = rank;
    const int m = rows;
    const int n = cols;
    float *Wn = nq_alloc(mem, ((size_t)m * (size_t)n), sizeof(float));
    float *norm_i = nq_alloc(mem, ((size_t)n), sizeof(float)); for (size_t nq_i=0; nq_i<(size_t)((size_t)n); ++nq_i) norm_i[nq_i] = 1.0f;
    float *norm_o = nq_alloc(mem, ((size_t)m), sizeof(float)); for (size_t nq_i=0; nq_i<(size_t)((size_t)m); ++nq_i) norm_o[nq_i] = 1.0f;
    for (int j = 0; j < n; ++j) {
        const float v = d_in ? d_in[j] : 1.0f;
        if (!(v >= 0.0f) || !isfinite(v)) {
            set_error(error, errcap, "a Hessian diagonal entry is not a finite non-negative number");
            return PCHIE_NQ_BAD_ARGUMENT;
        }
        float s = nq_sqrt(v);
        if (s < eps) s = eps;
        norm_i[j] = s;
    }
    for (int i = 0; i < m; ++i) {
        const float v = d_out ? d_out[i] : 1.0f;
        if (!(v >= 0.0f) || !isfinite(v)) {
            set_error(error, errcap, "a Hessian diagonal entry is not a finite non-negative number");
            return PCHIE_NQ_BAD_ARGUMENT;
        }
        float s = nq_sqrt(v);
        if (s < eps) s = eps;
        norm_o[i] = s;
    }
    for (int i = 0; i < m; ++i) {
        const float no = norm_o[i];
        for (int j = 0; j < n; ++j) Wn[(size_t)i * (size_t)n + (size_t)j] = W[(size_t)i * (size_t)n + (size_t)j] * no * norm_i[j];
    }

    NqRng rng = {cfg->seed ? cfg->seed : 0xA5F1C3D2E4B60789ULL};
    /* Advance a little so seed 0 is still mixed. */
    splitmix64(&rng.state);

    float *A = nq_alloc(mem, ((size_t)m * (size_t)r), sizeof(float));
    float *B = nq_alloc(mem, ((size_t)r * (size_t)n), sizeof(float));
    float *Az = nq_alloc(mem, ((size_t)m * (size_t)r), sizeof(float));
    float *Bz = nq_alloc(mem, ((size_t)r * (size_t)n), sizeof(float));
    float *Au = nq_alloc(mem, ((size_t)m * (size_t)r), sizeof(float));
    float *Bu = nq_alloc(mem, ((size_t)r * (size_t)n), sizeof(float));
    fill_randn(A, (uint64_t)m * (uint64_t)r, &rng);
    fill_randn(B, (uint64_t)r * (uint64_t)n, &rng);
    if (cfg->outer_iters > 0) {
        svid_rank1(mem, A, m, r, cfg->inner_iters, &rng, eps, Az);
        /* B is stored r x n; SVID on that layout. */
        svid_rank1(mem, B, r, n, cfg->inner_iters, &rng, eps, Bz);
    } else {
        memcpy(Az, A, (size_t)m * (size_t)r * sizeof(float));
        memcpy(Bz, B, (size_t)r * (size_t)n * sizeof(float));
    }
    for (int i = 0, t = m * r; i < t; ++i) Au[i] = A[i] - Az[i];
    for (int i = 0, t = r * n; i < t; ++i) Bu[i] = B[i] - Bz[i];

    float *XA = nq_alloc(mem, ((size_t)n * (size_t)r), sizeof(float));
    float *XB = nq_alloc(mem, ((size_t)m * (size_t)r), sizeof(float));
    float *WT = nq_alloc(mem, ((size_t)n * (size_t)m), sizeof(float));
    transpose(Wn, m, n, WT);
    float *AzT = nq_alloc(mem, ((size_t)r * (size_t)m), sizeof(float));
    float *AuT = nq_alloc(mem, ((size_t)r * (size_t)m), sizeof(float));
    float *AlsT = nq_alloc(mem, ((size_t)r * (size_t)m), sizeof(float));
    float *PA = nq_alloc(mem, ((size_t)m * (size_t)r), sizeof(float));
    float *PB = nq_alloc(mem, ((size_t)r * (size_t)n), sizeof(float));
    const int iters = cfg->outer_iters < 0 ? 0 : cfg->outer_iters;
    for (int it = 0; it < iters; ++it) {
        const float rho = rho_at(cfg, it, iters);
        /* X_A = Bz^T / row-norms of Bz  (n x r) */
        col_normalize_transpose(Bz, r, n, eps, XA);
        transpose(Az, m, r, AzT);
        transpose(Au, m, r, AuT);
        /* A_ls^T = solve(X_A, W^T, Az^T, Au^T) */
        admm_solve_factor(mem, XA, n, r, WT, m, AzT, AuT, rho, cfg->reg, eps, AlsT);
        transpose(AlsT, r, m, A);

        /* X_B = Az / col-norms (m x r), B_ls = solve(X_B, W, Bz, Bu) with B as r x n so
         * official: X_B is (out, mid), Y is W (out, in), Z is B (mid, in)? 
         * Official B_ls = solve(X_B, W_norm, B_z, B_u) with B all (mid, in).
         * X is (out, mid)= (m, r), Y is (m, n), Z,U are (r, n)? That would be Factor (k x m) if Y is n x m...
         * Official: X_B = A_z / mid_norm (out, mid), Y = W (out, in), Z=B_z (mid, in).
         * _admm_solve_step: (X^T X + stab I) Factor = X^T Y + rho(Z-U)
         * X is (out, mid) so n_x=out, k=mid; Y is (out, in) so m=in; Factor is (mid, in). Yes B is r x n.
         */
        row_normalize_as_X(mem, Az, m, r, eps, XB);
        admm_solve_factor(mem, XB, m, r, Wn, n, Bz, Bu, rho, cfg->reg, eps, B);

        /* Z = SVID(A + Au), SVID(B + Bu) */

        for (int i = 0, t = m * r; i < t; ++i) PA[i] = A[i] + Au[i];
        for (int i = 0, t = r * n; i < t; ++i) PB[i] = B[i] + Bu[i];
        svid_rank1(mem, PA, m, r, cfg->inner_iters, &rng, eps, Az);
        svid_rank1(mem, PB, r, n, cfg->inner_iters, &rng, eps, Bz);
        for (int i = 0, t = m * r; i < t; ++i) Au[i] += A[i] - Az[i];
        for (int i = 0, t = r * n; i < t; ++i) Bu[i] += B[i] - Bz[i];
    }

    /* Undo preconditioning: A_unb[i,k] = Az[i,k] / norm_o[i]; B_unb[k,j] = Bz[k,j] / norm_i[j] */
    float *Aun = nq_alloc(mem, ((size_t)m * (size_t)r), sizeof(float));
    float *Bun = nq_alloc(mem, ((size_t)r * (size_t)n), sizeof(float));
    float *Alat = nq_alloc(mem, ((size_t)m * (size_t)r), sizeof(float));
    float *Blat = nq_alloc(mem, ((size_t)r * (size_t)n), sizeof(float));
    for (int i = 0; i < m; ++i) {
        const float inv = 1.0f / norm_o[i];
        for (int k = 0; k < r; ++k) {
            Aun[(size_t)i * (size_t)r + (size_t)k] = Az[(size_t)i * (size_t)r + (size_t)k] * inv;
            Alat[(size_t)i * (size_t)r + (size_t)k] = (A[(size_t)i * (size_t)r + (size_t)k] + Au[(size_t)i * (size_t)r + (size_t)k]) * inv;
        }
    }
    for (int k = 0; k < r; ++k) {
        for (int j = 0; j < n; ++j) {
            const float inv = 1.0f / norm_i[j];
            Bun[(size_t)k * (size_t)n + (size_t)j] = Bz[(size_t)k * (size_t)n + (size_t)j] * inv;
            Blat[(size_t)k * (size_t)n + (size_t)j] = (B[(size_t)k * (size_t)n + (size_t)j] + Bu[(size_t)k * (size_t)n + (size_t)j]) * inv;
        }
    }

    const float nA = frobenius(Aun, (uint64_t)m * (uint64_t)r);
    const float nB = frobenius(Bun, (uint64_t)r * (uint64_t)n);
    float balance = nq_sqrt((nB < eps ? eps : nB) / (nA < eps ? eps : nA));
    for (int i = 0, t = m * r; i < t; ++i) Aun[i] *= balance;
    for (int i = 0, t = r * n; i < t; ++i) Bun[i] /= balance;

    /* Column rescale of A from Az column norms (before undo? Official uses A_z.norm(dim=0) = col norms of Az). */
    if (iters > 0) {
        float *coln = nq_alloc(mem, ((size_t)r), sizeof(float));
        for (int i = 0; i < m; ++i)
            for (int k = 0; k < r; ++k)
                coln[k] += Az[(size_t)i * (size_t)r + (size_t)k] * Az[(size_t)i * (size_t)r + (size_t)k];
        for (int k = 0; k < r; ++k) {
            float s = nq_sqrt(coln[k]);
            if (s < eps) s = eps;
            coln[k] = 1.0f / s;
        }
        for (int i = 0; i < m; ++i)
            for (int k = 0; k < r; ++k)
                Aun[(size_t)i * (size_t)r + (size_t)k] *= coln[k];
    }

    /* Scales: s2[j] = mean_k |B[k,j]|, s1[i] = mean_k |A[i,k]| */
    float *scale1 = nq_alloc(mem, ((size_t)m), sizeof(float));
    float *scale2 = nq_alloc(mem, ((size_t)n), sizeof(float));
    for (int i = 0; i < m; ++i) {
        double s = 0.0;
        for (int k = 0; k < r; ++k) s += nq_fabs((double)Aun[(size_t)i * (size_t)r + (size_t)k]);
        scale1[i] = (float)(s / (double)r);
    }
    for (int j = 0; j < n; ++j) {
        double s = 0.0;
        for (int k = 0; k < r; ++k) s += nq_fabs((double)Bun[(size_t)k * (size_t)n + (size_t)j]);
        scale2[j] = (float)(s / (double)r);
    }

    int8_t *us = nq_alloc(mem, ((size_t)m * (size_t)r), sizeof(int8_t));
    int8_t *vs = nq_alloc(mem, ((size_t)n * (size_t)r), sizeof(int8_t));
    for (int i = 0; i < m; ++i)
        for (int k = 0; k < r; ++k) {
            const float v = Aun[(size_t)i * (size_t)r + (size_t)k];
            us[(size_t)i * (size_t)r + (size_t)k] = (v >= 0.0f) ? (int8_t)1 : (int8_t)-1;
        }
    for (int j = 0; j < n; ++j)
        for (int k = 0; k < r; ++k) {
            const float v = Bun[(size_t)k * (size_t)n + (size_t)j];
            vs[(size_t)j * (size_t)r + (size_t)k] = (v >= 0.0f) ? (int8_t)1 : (int8_t)-1;
        }

    /* Polish s1 and s2 with the signs frozen: a global least-squares scale, then a few
     * alternating updates. This does not use calibration data; it only fits the already
     * chosen binary factors to W. */
    double num = 0.0, den = 0.0;
    for (int i = 0; i < m; ++i) {
        for (int j = 0; j < n; ++j) {
            const double what = (double)scale1[i] * (double)nq_gdot(us, vs, r, i, j) * (double)scale2[j];
            const double ww = (double)W[(size_t)i * (size_t)n + (size_t)j];
            num += ww * what;
            den += what * what;
        }
    }
    if (den > 0.0) {
        const float c = (float)(num / den);
        for (int i = 0; i < m; ++i) scale1[i] *= c;
    }
    for (int pass = 0; pass < 8; ++pass) {
        for (int i = 0; i < m; ++i) {
            double nrm = 0.0, pr = 0.0;
            for (int j = 0; j < n; ++j) {
                const double a = (double)nq_gdot(us, vs, r, i, j) * (double)scale2[j];
                pr += (double)W[(size_t)i * (size_t)n + (size_t)j] * a;
                nrm += a * a;
            }
            if (nrm > 0.0) scale1[i] = (float)(pr / nrm);
        }
        for (int j = 0; j < n; ++j) {
            double nrm = 0.0, pr = 0.0;
            for (int i = 0; i < m; ++i) {
                const double a = (double)nq_gdot(us, vs, r, i, j) * (double)scale1[i];
                pr += (double)W[(size_t)i * (size_t)n + (size_t)j] * a;
                nrm += a * a;
            }
            if (nrm > 0.0) scale2[j] = (float)(pr / nrm);
        }
    }

    if (u_sign) memcpy(u_sign, us, (size_t)m * (size_t)r);
    if (v_sign) memcpy(v_sign, vs, (size_t)n * (size_t)r);
    if (s1) memcpy(s1, scale1, (size_t)m * sizeof(float));
    if (s2) memcpy(s2, scale2, (size_t)n * sizeof(float));

    if (stats) {
        memset(stats, 0, sizeof(*stats));
        stats->rows = rows;
        stats->cols = cols;
        stats->rank = r;
        stats->weight_count = (uint64_t)rows * (uint64_t)cols;
        stats->packed_bytes = pchie_nq_packed_bytes(rows, cols, r, 4);
        if (stats->weight_count) {
            stats->bits_per_weight = (8.0 * (double)stats->packed_bytes) / (double)stats->weight_count;
            stats->bits_per_weight_fp16 = (8.0 * (double)pchie_nq_packed_bytes(rows, cols, r, 2)) / (double)stats->weight_count;
        }
        if (u_sign && v_sign && s1 && s2) {
            pchie_nq_accumulate_error(W, u_sign, v_sign, s1, s2, rows, cols, r, stats);
        }
    }
    return PCHIE_NQ_OK;
}

#ifdef PCHIE_NANOQUANT_CUDA
/* src/cuda/pchie_nanoquant_cuda.cu (extern "C" there); pchie_nq_query_cuda and pchie_nq_cuda_available come from it too. */
pchie_nq_status pchie_nq_factorize_cuda(const float *w, int rows, int cols, const float *d_in, const float *d_out,
                                        const pchie_nq_config *cfg, int rank, int8_t *u_sign, int8_t *v_sign, float *s1,
                                        float *s2, pchie_nq_stats *stats, char *error, size_t errcap);
#else
pchie_nq_cuda_info pchie_nq_query_cuda(void) {
    pchie_nq_cuda_info info;
    memset(&info, 0, sizeof info);
    return info;
}

int pchie_nq_cuda_available(void) { return 0; }
#endif

static pchie_nq_status run_factor(nq_memory *mem, const float *w, int rows, int cols, const float *d_in, const float *d_out,
                                  const pchie_nq_config *config, int rank, int8_t *u_sign, int8_t *v_sign, float *s1,
                                  float *s2, pchie_nq_stats *stats, char *error, size_t error_capacity) {
    const int want = config->use_cuda;
#ifdef PCHIE_NANOQUANT_CUDA
    if (want != 0 && pchie_nq_cuda_available()) {
        const pchie_nq_status st = pchie_nq_factorize_cuda(w, rows, cols, d_in, d_out, config, rank, u_sign, v_sign, s1,
                                                           s2, stats, error, error_capacity);
        if (st == PCHIE_NQ_OK) return st;
        if (want == 2) return st;
        if (st != PCHIE_NQ_TOO_LARGE && st != PCHIE_NQ_NO_MEMORY) return st;
        if (error && error_capacity) error[0] = 0;
    } else if (want == 2) {
        set_error(error, error_capacity, "CUDA was required, but no device is present");
        return PCHIE_NQ_BAD_ARGUMENT;
    }
#else
    if (want == 2) {
        set_error(error, error_capacity, "CUDA was required, but this build was made without it");
        return PCHIE_NQ_BAD_ARGUMENT;
    }
#endif
    const pchie_nq_status st = factorize_core(mem, w, rows, cols, d_in, d_out, config, rank, u_sign, v_sign, s1, s2, stats,
                                              error, error_capacity);
    if (st == PCHIE_NQ_OK && stats) {
        stats->backend = 0;
        stats->device_bytes = 0;
    }
    return st;
}

static pchie_nq_status factorize_impl(nq_memory *mem, const float *w, int rows, int cols, const float *d_in, const float *d_out,
                                   const pchie_nq_config *config, int8_t *u_sign, int8_t *v_sign, float *s1,
                                   float *s2, pchie_nq_stats *stats, char *error, size_t error_capacity) {
    pchie_nq_config local;
    if (!config) {
        pchie_nq_config_init(&local);
        config = &local;
    }
    if (!w || rows <= 0 || cols <= 0) {
        zero_outputs(u_sign, v_sign, s1, s2, rows, cols, config->rank, stats);
        set_error(error, error_capacity, "a weight matrix and a positive shape are required");
        return PCHIE_NQ_BAD_ARGUMENT;
    }
    int rank = config->rank > 0 ? config->rank : pchie_nq_choose_rank(rows, cols, config->bits > 0.0f ? config->bits : 1.0f);
    if (rank <= 0) {
        zero_outputs(u_sign, v_sign, s1, s2, rows, cols, 0, stats);
        set_error(error, error_capacity, "could not choose a positive rank for this shape");
        return PCHIE_NQ_BAD_ARGUMENT;
    }
    const int cap = rows < cols ? rows : cols;
    if (rank > cap) rank = cap;

    const int do_t = config->transpose_wide && rows < cols;
    pchie_nq_status st;
    if (do_t) {
        float *WT = nq_alloc(mem, ((size_t)cols * (size_t)rows), sizeof(float));
        transpose(w, rows, cols, WT);
        /* swap d_in / d_out and U / V / s1 / s2 */
        int8_t *uT = nq_alloc(mem, ((size_t)cols * (size_t)rank), sizeof(int8_t));
    int8_t *vT = nq_alloc(mem, ((size_t)rows * (size_t)rank), sizeof(int8_t));
        float *s1T = nq_alloc(mem, ((size_t)cols), sizeof(float));
    float *s2T = nq_alloc(mem, ((size_t)rows), sizeof(float));
    
        st = run_factor(mem, WT, cols, rows, d_out, d_in, config, rank, uT, vT, s1T,
                            s2T, stats, error, error_capacity);
        if (st != PCHIE_NQ_OK) {
            zero_outputs(u_sign, v_sign, s1, s2, rows, cols, rank, stats);
            return st;
        }
        /* After transpose, u_sign was for W^T so it is cols x rank = V of W; v_sign is rows x rank = U of W. */
        if (u_sign) memcpy(u_sign, vT, (size_t)rows * (size_t)rank);
        if (v_sign) memcpy(v_sign, uT, (size_t)cols * (size_t)rank);
        if (s1) memcpy(s1, s2T, (size_t)rows * sizeof(float));
        if (s2) memcpy(s2, s1T, (size_t)cols * sizeof(float));
        if (stats) {
            stats->rows = rows;
            stats->cols = cols;
            stats->transposed = 1;
            stats->packed_bytes = pchie_nq_packed_bytes(rows, cols, rank, 4);
            if (stats->weight_count) {
                stats->bits_per_weight = (8.0 * (double)stats->packed_bytes) / (double)stats->weight_count;
                stats->bits_per_weight_fp16 = (8.0 * (double)pchie_nq_packed_bytes(rows, cols, rank, 2)) / (double)stats->weight_count;
            }
            if (u_sign && v_sign && s1 && s2) pchie_nq_accumulate_error(w, u_sign, v_sign, s1, s2, rows, cols, rank, stats);
        }
        return PCHIE_NQ_OK;
    }

    st = run_factor(mem, w, rows, cols, d_in, d_out, config, rank, u_sign, v_sign, s1, s2, stats, error, error_capacity);
    if (st != PCHIE_NQ_OK) {
        zero_outputs(u_sign, v_sign, s1, s2, rows, cols, rank, stats);
        return st;
    }
    if (stats) stats->transposed = 0;
    return PCHIE_NQ_OK;
}

/* The original vector allocation exception becomes an explicit status; all allocations are
 * per-call and freed on every exit. No global mutable allocator or synchronization. */
pchie_nq_status pchie_nq_factorize(const float *w, int rows, int cols, const float *di, const float *dout,
                                  const pchie_nq_config *cfg, int8_t *u, int8_t *v, float *s1, float *s2,
                                  pchie_nq_stats *stats, char *error, size_t cap) {
    nq_memory *mem = calloc(1, sizeof *mem);
    if (!mem) { set_error(error, cap, "out of memory"); return PCHIE_NQ_NO_MEMORY; }
    pchie_nq_status status;
    if (setjmp(mem->failure)) {
        set_error(error, cap, "out of memory");
        status = PCHIE_NQ_NO_MEMORY;
    } else status = factorize_impl(mem, w, rows, cols, di, dout, cfg, u, v, s1, s2, stats, error, cap);
    nq_release(mem, NULL);
    free(mem);
    return status;
}
