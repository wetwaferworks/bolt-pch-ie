/* Bolt PCHIE - NanoQuant block and model reconstruction. See pchie_nanoquant_recon.h.
 * C11 port of Cortana's src/pchie_nanoquant_recon.cpp. Same files, bytes, numbers and messages.
 * std::vector members become owned (pointer, length) arrays; an allocation failure ends the
 * process (as an uncaught std::bad_alloc did) with a message. No locks and no shared state. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#ifdef _WIN32
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#endif
#include "pchie_c/pc_math.h"
#include "pchie/pchie_nanoquant_recon.h"
#ifdef _OPENMP
#include <omp.h>
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <io.h>
#include <fcntl.h>
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#pragma float_control(precise, on)
#pragma fp_contract(off)
#endif

/* ---------- errors, paths, SHA-256 ---------- */

static void set_error(char *error, size_t cap, const char *msg) {
    if (!error || cap == 0) return;
    snprintf(error, cap, "%s", msg ? msg : "");
}


/* ---------- owned arrays (std::vector) ---------- */

static void *nq_xrealloc(void *p, size_t n, size_t size) {
    if (size && n > SIZE_MAX / size) { fprintf(stderr, "pchie_nanoquant: out of memory\n"); abort(); }
    const size_t bytes_wanted = n * size;
    void *q = realloc(p, bytes_wanted ? bytes_wanted : 1);
    if (!q) { fprintf(stderr, "pchie_nanoquant: out of memory\n"); abort(); }
    return q;
}
typedef struct fvec { float *p; size_t n; } fvec;
typedef struct ivec8 { int8_t *p; size_t n; } ivec8;
typedef struct bytes { uint8_t *p; size_t n, cap; } bytes;
static void fv_free(fvec *v) { free(v->p); v->p = NULL; v->n = 0; }
static void fv_assign(fvec *v, size_t n, float x) { v->p = (float *)nq_xrealloc(v->p, n, sizeof(float)); v->n = n; for (size_t i = 0; i < n; ++i) v->p[i] = x; }
static void fv_assign_range(fvec *v, const float *a, size_t n) { v->p = (float *)nq_xrealloc(v->p, n, sizeof(float)); v->n = n; if (n) memcpy(v->p, a, n * sizeof(float)); }
static void fv_copy(fvec *v, const fvec *s) { if (v != s) fv_assign_range(v, s->p, s->n); }
static void fv_resize(fvec *v, size_t n) { v->p = (float *)nq_xrealloc(v->p, n, sizeof(float)); for (size_t i = v->n; i < n; ++i) v->p[i] = 0.0f; v->n = n; }
static void fv_clear(fvec *v) { v->n = 0; }
static void fv_swap(fvec *a, fvec *b) { const fvec t = *a; *a = *b; *b = t; }
static void fv_zero(fvec *v) { for (size_t i = 0; i < v->n; ++i) v->p[i] = 0.0f; }
static void iv_free(ivec8 *v) { free(v->p); v->p = NULL; v->n = 0; }
static void iv_assign(ivec8 *v, size_t n, int8_t x) { v->p = (int8_t *)nq_xrealloc(v->p, n, 1); v->n = n; memset(v->p, x, n); }
static void iv_resize(ivec8 *v, size_t n) { v->p = (int8_t *)nq_xrealloc(v->p, n, 1); if (n > v->n) memset(v->p + v->n, 0, n - v->n); v->n = n; }
static void iv_clear(ivec8 *v) { v->n = 0; }
static void by_free(bytes *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }
static void by_clear(bytes *b) { b->n = 0; }
static void by_append(bytes *b, const void *src, size_t n) {
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap : 256;
        while (c < b->n + n) c *= 2;
        b->p = (uint8_t *)nq_xrealloc(b->p, c, 1);
        b->cap = c;
    }
    if (n) memcpy(b->p + b->n, src, n);
    b->n += n;
}
static void by_push(bytes *b, uint8_t x) { by_append(b, &x, 1); }
/* std::string a + b, owned by the caller. */
static char *str_cat(const char *a, const char *b) {
    const size_t na = strlen(a), nb = strlen(b);
    char *s = (char *)nq_xrealloc(NULL, na + nb + 1, 1);
    memcpy(s, a, na);
    memcpy(s + na, b, nb + 1);
    return s;
}

static int mkdir_one(const char *path) {
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0755);
#endif
}

static int mkdir_p(const char *path) {
    if (!path || !path[0]) return -1;
    char *s = str_cat(path, "");
    const size_t n = strlen(s);
    for (size_t i = 1; i < n; ++i) {
        if (s[i] == '/' || s[i] == '\\') {
            const char c = s[i];
            s[i] = 0;
            mkdir_one(s);
            s[i] = c;
        }
    }
    mkdir_one(s);
    free(s);
    return 0;
}

static int fsync_file(FILE *f) {
    if (!f) return 0;
    if (fflush(f) != 0) return 0;
#ifdef _WIN32
    const int fd = _fileno(f);
    if (fd < 0) return 0;
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    return FlushFileBuffers(h) ? 1 : 0;
#else
    return fsync(fileno(f)) == 0;
#endif
}

static int atomic_replace(const char *partial, const char *dest) {
#ifdef _WIN32
    if (MoveFileExA(partial, dest, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 1;
    /* Some file systems refuse WRITE_THROUGH; try without it. */
    if (MoveFileExA(partial, dest, MOVEFILE_REPLACE_EXISTING)) return 1;
    return 0;
#else
    return rename(partial, dest) == 0;
#endif
}

/* FIPS 180-4 SHA-256, compact, used only to stamp checkpoints. */
typedef struct Sha256 {
    uint32_t h[8];
    uint64_t nbits;
    uint8_t buf[64];
    size_t off;
} Sha256;

static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_init(Sha256 *s) {
    static const uint32_t iv[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    memcpy(s->h, iv, sizeof iv);
    s->nbits = 0;
    s->off = 0;
}

static void sha256_block(Sha256 *s, const uint8_t b[64]) {
    static const uint32_t K[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = ((uint32_t)b[4 * i] << 24) | ((uint32_t)b[4 * i + 1] << 16) | ((uint32_t)b[4 * i + 2] << 8) |
               (uint32_t)b[4 * i + 3];
    for (int i = 16; i < 64; ++i) {
        const uint32_t x = w[i - 15], y = w[i - 2];
        const uint32_t s0 = rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3);
        const uint32_t s1 = rotr(y, 17) ^ rotr(y, 19) ^ (y >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], hh = s->h[7];
    uint32_t b2 = s->h[1];
    for (int i = 0; i < 64; ++i) {
        const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t t1 = hh + S1 + ch + K[i] + w[i];
        const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const uint32_t maj = (a & b2) ^ (a & c) ^ (b2 & c);
        const uint32_t t2 = S0 + maj;
        hh = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b2;
        b2 = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += b2;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += hh;
}

static void sha256_update(Sha256 *s, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    s->nbits += (uint64_t)n * 8ull;
    while (n) {
        const size_t c = n < 64 - s->off ? n : 64 - s->off;
        memcpy(s->buf + s->off, p, c);
        s->off += c;
        p += c;
        n -= c;
        if (s->off == 64) {
            sha256_block(s, s->buf);
            s->off = 0;
        }
    }
}

static void sha256_final(Sha256 *s, uint8_t out[32]) {
    s->buf[s->off++] = 0x80;
    if (s->off > 56) {
        while (s->off < 64) s->buf[s->off++] = 0;
        sha256_block(s, s->buf);
        s->off = 0;
    }
    while (s->off < 56) s->buf[s->off++] = 0;
    for (int i = 0; i < 8; ++i) s->buf[63 - i] = (uint8_t)(s->nbits >> (8 * i));
    sha256_block(s, s->buf);
    for (int i = 0; i < 8; ++i) {
        out[4 * i] = (uint8_t)(s->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)s->h[i];
    }
}

static void sha256_bytes(const void *data, size_t n, uint8_t out[32]) {
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, data, n);
    sha256_final(&s, out);
}

static void hex32(const uint8_t h[32], char out[65]) {
    static const char *d = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out[2 * i] = d[h[i] >> 4];
        out[2 * i + 1] = d[h[i] & 15];
    }
    out[64] = 0;
}

static int nib(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex32(const char *s, uint8_t out[32]) {
    if (!s) return 0;
    for (int i = 0; i < 32; ++i) {
        const int a = nib(s[2 * i]), b = nib(s[2 * i + 1]);
        if (a < 0 || b < 0) return 0;
        out[i] = (uint8_t)((a << 4) | b);
    }
    return 1;
}

/* ---------- RNG, Adam, math ---------- */

typedef struct Rng {
    uint64_t state;
} Rng;

static uint64_t splitmix64(uint64_t *state) {
    uint64_t z = (*state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static void rng_seed(Rng *r, uint64_t seed) { r->state = seed ? seed : 0xA5F1C3D2E4B60789ULL; }

static double rng_u01(Rng *r) { return (splitmix64(&r->state) >> 11) * (1.0 / 9007199254740992.0); }

static float rng_normal(Rng *r) {
    double u, v, s;
    do {
        u = 2.0 * rng_u01(r) - 1.0;
        v = 2.0 * rng_u01(r) - 1.0;
        s = u * u + v * v;
    } while (s >= 1.0 || s == 0.0);
    return (float)(u * sqrt(-2.0 * pc_log(s) / s));
}

static void rng_perm(Rng *r, int n, int *idx) {
    for (int i = 0; i < n; ++i) idx[i] = i;
    for (int i = n - 1; i > 0; --i) {
        const int j = (int)(splitmix64(&r->state) % (uint64_t)(i + 1));
        const int t = idx[i];
        idx[i] = idx[j];
        idx[j] = t;
    }
}

typedef struct Adam {
    fvec m, v;
    int t;
    float b1, b2, eps;
} Adam;

static void adam_init(Adam *a, size_t n) {
    fv_assign(&a->m, n, 0.0f);
    fv_assign(&a->v, n, 0.0f);
    a->t = 0;
    a->b1 = 0.9f;
    a->b2 = 0.999f;
    a->eps = 1e-8f;
}

static void adam_free(Adam *a) { fv_free(&a->m); fv_free(&a->v); }

static void adam_step(Adam *a, float *p, const float *g, size_t n, float lr) {
    ++a->t;
    const double bc1 = 1.0 - pc_pow((double)a->b1, (double)a->t);
    const double bc2 = 1.0 - pc_pow((double)a->b2, (double)a->t);
    for (size_t i = 0; i < n; ++i) {
        a->m.p[i] = a->b1 * a->m.p[i] + (1.0f - a->b1) * g[i];
        a->v.p[i] = a->b2 * a->v.p[i] + (1.0f - a->b2) * g[i] * g[i];
        const double mhat = (double)a->m.p[i] / bc1;
        const double vhat = (double)a->v.p[i] / bc2;
        p[i] = (float)((double)p[i] - (double)lr * mhat / (sqrt(vhat) + (double)a->eps));
    }
}

static float cosine_lr(float lr, float lr_min, int step, int total) {
    if (total <= 1) return lr_min;
    const int s = step < total ? step : (total - 1);
    const double x = (double)s / (double)(total - 1);
    return (float)(lr_min + 0.5 * ((double)lr - (double)lr_min) * (1.0 + pc_cos(3.14159265358979323846 * x)));
}

static float gelu(float x) {
    const float k = 0.7978845608028654f; /* sqrt(2/pi) */
    const float u = k * (x + 0.044715f * x * x * x);
    return 0.5f * x * (1.0f + pc_tanhf(u));
}

static float gelu_dx(float x) {
    const float k = 0.7978845608028654f;
    const float u = k * (x + 0.044715f * x * x * x);
    const float th = pc_tanhf(u);
    const float du = k * (1.0f + 3.0f * 0.044715f * x * x);
    return 0.5f * (1.0f + th) + 0.5f * x * (1.0f - th * th) * du;
}

/* Y[T,out] = X[T,in] * W[out,in]^T */
static void gemm_xtwt(const float *X, const float *W, float *Y, int T, int out, int in) {
    for (int t = 0; t < T; ++t) {
        const float *x = X + (size_t)t * (size_t)in;
        float *y = Y + (size_t)t * (size_t)out;
        for (int i = 0; i < out; ++i) {
            const float *w = W + (size_t)i * (size_t)in;
            double s = 0.0;
            for (int j = 0; j < in; ++j) s += (double)x[j] * (double)w[j];
            y[i] = (float)s;
        }
    }
}

static void gemm_dW(const float *X, const float *dY, float *dW, int T, int out, int in, int acc) {
    if (!acc) memset(dW, 0, (size_t)out * (size_t)in * sizeof(float));
    for (int t = 0; t < T; ++t) {
        const float *x = X + (size_t)t * (size_t)in;
        const float *dy = dY + (size_t)t * (size_t)out;
        for (int i = 0; i < out; ++i) {
            float *dw = dW + (size_t)i * (size_t)in;
            const float e = dy[i];
            for (int j = 0; j < in; ++j) dw[j] += e * x[j];
        }
    }
}

static void gemm_dX(const float *W, const float *dY, float *dX, int T, int out, int in, int acc) {
    if (!acc) memset(dX, 0, (size_t)T * (size_t)in * sizeof(float));
    for (int t = 0; t < T; ++t) {
        const float *dy = dY + (size_t)t * (size_t)out;
        float *dx = dX + (size_t)t * (size_t)in;
        for (int i = 0; i < out; ++i) {
            const float *w = W + (size_t)i * (size_t)in;
            const float e = dy[i];
            for (int j = 0; j < in; ++j) dx[j] += e * w[j];
        }
    }
}

/* ---------- model ---------- */
/* ---------- model ---------- */

typedef struct Linear {
    int rows, cols, rank, factored, finalized;
    fvec W, s1, s2, Ulat, Vlat, din, dout;
    ivec8 U, V;
} Linear;

typedef struct Block {
    Linear up, down; /* up: mid x hidden, down: hidden x mid */
} Block;

typedef struct Recon {
    int n_blocks, hidden, mid, vocab, samples, seq;
    uint64_t seed;
    Block *blocks;
    size_t n_blocks_alloc; /* blocks.size() */
    fvec teacher_up, teacher_down, head; /* packed teacher copies */
    fvec calib, student_act, teacher_act;
    pchie_nq_recon_config cfg;
} Recon;

static void linear_free(Linear *L) {
    fv_free(&L->W); fv_free(&L->s1); fv_free(&L->s2); fv_free(&L->Ulat); fv_free(&L->Vlat); fv_free(&L->din);
    fv_free(&L->dout); iv_free(&L->U); iv_free(&L->V);
}

/* m->blocks.resize(n): new blocks are value-initialized, old ones past n are destroyed. */
static void blocks_resize(Recon *m, size_t n) {
    for (size_t i = n; i < m->n_blocks_alloc; ++i) { linear_free(&m->blocks[i].up); linear_free(&m->blocks[i].down); }
    m->blocks = (Block *)nq_xrealloc(m->blocks, n, sizeof(Block));
    if (n > m->n_blocks_alloc) memset(m->blocks + m->n_blocks_alloc, 0, (n - m->n_blocks_alloc) * sizeof(Block));
    m->n_blocks_alloc = n;
}

static void recon_free(Recon *m) {
    blocks_resize(m, 0);
    free(m->blocks);
    m->blocks = NULL;
    fv_free(&m->teacher_up); fv_free(&m->teacher_down); fv_free(&m->head);
    fv_free(&m->calib); fv_free(&m->student_act); fv_free(&m->teacher_act);
}

static size_t up_n(const Recon *m) { return (size_t)m->mid * (size_t)m->hidden; }
static size_t down_n(const Recon *m) { return (size_t)m->hidden * (size_t)m->mid; }
static size_t act_n(const Recon *m) { return (size_t)m->samples * (size_t)m->seq * (size_t)m->hidden; }
static size_t head_n(const Recon *m) { return (size_t)m->vocab * (size_t)m->hidden; }

static void linear_init_dense(Linear *L, int rows, int cols) {
    L->rows = rows;
    L->cols = cols;
    L->rank = 0;
    L->factored = 0;
    L->finalized = 0;
    fv_assign(&L->W, (size_t)rows * (size_t)cols, 0.0f);
    fv_assign(&L->din, (size_t)cols, 1.0f);
    fv_assign(&L->dout, (size_t)rows, 1.0f);
    fv_clear(&L->s1);
    fv_clear(&L->s2);
    fv_clear(&L->Ulat);
    fv_clear(&L->Vlat);
    iv_clear(&L->U);
    iv_clear(&L->V);
}

static void shrink_diag(fvec *d, float a) {
    if (a <= 0.0f || a >= 1.0f || d->n == 0) return;
    double m = 0.0;
    for (size_t i = 0; i < d->n; ++i) m += (double)d->p[i];
    m /= (double)d->n;
    for (size_t i = 0; i < d->n; ++i) d->p[i] = (float)((1.0 - (double)a) * (double)d->p[i] + (double)a * m);
}

static void make_tiny(Recon *m, int blocks, int hidden, int mid, int vocab, const pchie_nq_recon_config *cfg) {
    m->n_blocks = blocks;
    m->hidden = hidden;
    m->mid = mid;
    m->vocab = vocab;
    m->samples = cfg->samples;
    m->seq = cfg->seq;
    m->seed = cfg->seed;
    m->cfg = *cfg;
    blocks_resize(m, (size_t)blocks);
    Rng rng;
    rng_seed(&rng, cfg->seed ^ 0xC0FFEEULL);
    const float scale = 1.0f / sqrtf((float)hidden);
    fv_assign(&m->teacher_up, (size_t)blocks * up_n(m), 0.0f);
    fv_assign(&m->teacher_down, (size_t)blocks * down_n(m), 0.0f);
    fv_assign(&m->head, head_n(m), 0.0f);
    for (int b = 0; b < blocks; ++b) {
        linear_init_dense(&m->blocks[b].up, mid, hidden);
        linear_init_dense(&m->blocks[b].down, hidden, mid);
        for (size_t i = 0, n = up_n(m); i < n; ++i) {
            const float v = rng_normal(&rng) * scale;
            m->blocks[b].up.W.p[i] = v;
            m->teacher_up.p[(size_t)b * n + i] = v;
        }
        for (size_t i = 0, n = down_n(m); i < n; ++i) {
            const float v = rng_normal(&rng) * scale;
            m->blocks[b].down.W.p[i] = v;
            m->teacher_down.p[(size_t)b * n + i] = v;
        }
    }
    for (size_t i = 0, n = head_n(m); i < n; ++i) m->head.p[i] = rng_normal(&rng) * scale;
    fv_assign(&m->calib, act_n(m), 0.0f);
    for (size_t i = 0; i < m->calib.n; ++i) m->calib.p[i] = rng_normal(&rng) * 0.5f;
    fv_copy(&m->student_act, &m->calib);
    fv_copy(&m->teacher_act, &m->calib);
}

/* Correct factored forward using signed latents (STE). */
static void factored_W(const Linear *L, fvec *W) {
    if (!L->factored) {
        fv_copy(W, &L->W);
        return;
    }
    const int r = L->rank;
    fv_assign(W, (size_t)L->rows * (size_t)L->cols, 0.0f);
    for (int i = 0; i < L->rows; ++i) {
        for (int j = 0; j < L->cols; ++j) {
            double acc = 0.0;
            if (L->finalized) {
                const int8_t *u = L->U.p + (size_t)i * (size_t)r;
                const int8_t *v = L->V.p + (size_t)j * (size_t)r;
                for (int k = 0; k < r; ++k) acc += (double)u[k] * (double)v[k];
            } else {
                const float *u = L->Ulat.p + (size_t)i * (size_t)r;
                const float *v = L->Vlat.p + (size_t)j * (size_t)r;
                for (int k = 0; k < r; ++k) {
                    const double su = u[k] >= 0.0f ? 1.0 : -1.0;
                    const double sv = v[k] >= 0.0f ? 1.0 : -1.0;
                    acc += su * sv;
                }
            }
            W->p[(size_t)i * (size_t)L->cols + (size_t)j] = (float)((double)L->s1.p[i] * acc * (double)L->s2.p[j]);
        }
    }
}

typedef struct BlockCache {
    fvec x, z, h, y, W1, W2, dW1, dW2, dz, dh, dy, dx;
} BlockCache;

static void cache_free(BlockCache *c) {
    fv_free(&c->x); fv_free(&c->z); fv_free(&c->h); fv_free(&c->y); fv_free(&c->W1); fv_free(&c->W2);
    fv_free(&c->dW1); fv_free(&c->dW2); fv_free(&c->dz); fv_free(&c->dh); fv_free(&c->dy); fv_free(&c->dx);
}

static void block_forward(const Block *B, const float *X, int T, int hidden, int mid, BlockCache *c, int need_bwd) {
    fv_clear(&c->W1);
    fv_clear(&c->W2);
    factored_W(&B->up, &c->W1);
    factored_W(&B->down, &c->W2);
    if (need_bwd) {
        fv_assign_range(&c->x, X, (size_t)T * (size_t)hidden);
        fv_assign(&c->z, (size_t)T * (size_t)mid, 0.0f);
        fv_assign(&c->h, (size_t)T * (size_t)mid, 0.0f);
    } else {
        fv_resize(&c->z, (size_t)T * (size_t)mid);
        fv_resize(&c->h, (size_t)T * (size_t)mid);
    }
    fv_resize(&c->y, (size_t)T * (size_t)hidden);
    gemm_xtwt(X, c->W1.p, c->z.p, T, mid, hidden);
    for (int i = 0, n = T * mid; i < n; ++i) c->h.p[i] = gelu(c->z.p[i]);
    gemm_xtwt(c->h.p, c->W2.p, c->y.p, T, hidden, mid);
    for (int t = 0; t < T; ++t)
        for (int i = 0; i < hidden; ++i)
            c->y.p[(size_t)t * (size_t)hidden + (size_t)i] += X[(size_t)t * (size_t)hidden + (size_t)i];
}

/* dY is incoming gradient on the residual output. The C++ version also ran a per-linear lambda
 * whose result was discarded ((void)gs1; no state changed); it has no observable effect and is
 * not repeated here. */
static void block_backward(Block *B, BlockCache *c, const float *dY, int T, int hidden, int mid, int train_dense,
                           int train_fact) {
    (void)B;
    (void)train_dense;
    (void)train_fact;
    fv_assign_range(&c->dy, dY, (size_t)T * (size_t)hidden);
    fv_assign(&c->dW2, (size_t)hidden * (size_t)mid, 0.0f);
    fv_assign(&c->dW1, (size_t)mid * (size_t)hidden, 0.0f);
    fv_assign(&c->dh, (size_t)T * (size_t)mid, 0.0f);
    fv_assign(&c->dz, (size_t)T * (size_t)mid, 0.0f);
    fv_assign(&c->dx, (size_t)T * (size_t)hidden, 0.0f);
    gemm_dW(c->h.p, c->dy.p, c->dW2.p, T, hidden, mid, 0);
    gemm_dX(c->W2.p, c->dy.p, c->dh.p, T, hidden, mid, 0);
    for (int i = 0, n = T * mid; i < n; ++i) c->dz.p[i] = c->dh.p[i] * gelu_dx(c->z.p[i]);
    gemm_dW(c->x.p, c->dz.p, c->dW1.p, T, mid, hidden, 0);
    gemm_dX(c->W1.p, c->dz.p, c->dx.p, T, mid, hidden, 0);
    /* residual */
    for (int i = 0, n = T * hidden; i < n; ++i) c->dx.p[i] += c->dy.p[i];
}

static double su_at(const Linear *L, int r, int i, int k) {
    if (L->finalized && L->U.n) return L->U.p[(size_t)i * (size_t)r + (size_t)k] >= 0 ? 1.0 : -1.0;
    if (L->Ulat.n) return L->Ulat.p[(size_t)i * (size_t)r + (size_t)k] >= 0.0f ? 1.0 : -1.0;
    return 1.0;
}
static double sv_at(const Linear *L, int r, int j, int k) {
    if (L->finalized && L->V.n) return L->V.p[(size_t)j * (size_t)r + (size_t)k] >= 0 ? 1.0 : -1.0;
    if (L->Vlat.n) return L->Vlat.p[(size_t)j * (size_t)r + (size_t)k] >= 0.0f ? 1.0 : -1.0;
    return 1.0;
}

static void ste_grads(const Linear *L, const float *dW, fvec *gU, fvec *gV, fvec *gs1, fvec *gs2) {
    const int r = L->rank, out = L->rows, in = L->cols;
    fv_assign(gU, (size_t)out * (size_t)r, 0.0f);
    fv_assign(gV, (size_t)in * (size_t)r, 0.0f);
    fv_assign(gs1, (size_t)out, 0.0f);
    fv_assign(gs2, (size_t)in, 0.0f);
    for (int i = 0; i < out; ++i) {
        for (int j = 0; j < in; ++j) {
            double acc = 0.0;
            for (int k = 0; k < r; ++k) acc += su_at(L, r, i, k) * sv_at(L, r, j, k);
            const double gw = (double)dW[(size_t)i * (size_t)in + (size_t)j];
            gs1->p[i] += (float)(gw * acc * (double)L->s2.p[j]);
            gs2->p[j] += (float)(gw * (double)L->s1.p[i] * acc);
            const double c = gw * (double)L->s1.p[i] * (double)L->s2.p[j];
            for (int k = 0; k < r; ++k) {
                const double su = su_at(L, r, i, k);
                const double sv = sv_at(L, r, j, k);
                gU->p[(size_t)i * (size_t)r + (size_t)k] += (float)(c * sv); /* STE on U */
                gV->p[(size_t)j * (size_t)r + (size_t)k] += (float)(c * su); /* STE on V */
            }
        }
    }
}


/* ---------- pause / busy ---------- */

uint32_t pchie_nq_last_input_age_ms(void) {
#ifdef _WIN32
    LASTINPUTINFO info;
    info.cbSize = sizeof info;
    if (!GetLastInputInfo(&info)) return 0x7fffffffu;
    return (uint32_t)(GetTickCount() - info.dwTime);
#else
    return 0x7fffffffu;
#endif
}

#ifdef _WIN32
static int name_matches_conflict(const char *exe) {
    if (!exe) return 0;
    char buf[MAX_PATH];
    size_t n = 0;
    for (; exe[n] && n + 1 < sizeof buf; ++n) {
        char c = exe[n];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        buf[n] = c;
    }
    buf[n] = 0;
    const char *keys[] = {"pchie_nanoquant.exe", "playmutexfree", "play-g1", "play_g1", "playg1",
                          "playa9", "playb9", "playc9", "playd9", "playe9", "play-a9", "play-b9", "play-c9", "play-d9",
                          "play-e9", NULL};
    for (int i = 0; keys[i]; ++i) {
        if (strstr(buf, keys[i])) return 1;
    }
    return 0;
}
#endif

#ifdef _WIN32
static int nvidia_other_compute(char *why, size_t cap) {
    /* Best-effort: nvidia-smi is enough and does not need an administrator. */
    const char *cmd = "cmd.exe /C nvidia-smi --query-compute-apps=pid,process_name --format=csv,noheader 2>NUL";
    FILE *f = _popen(cmd, "r");
    if (!f) return 0;
    char line[1024];
    int busy = 0;
    const DWORD self = GetCurrentProcessId();
    while (fgets(line, sizeof line, f)) {
        unsigned long pid = 0;
        char name[512] = {0};
        if (sscanf(line, "%lu, %511[^\r\n]", &pid, name) < 1) continue;
        if (pid == 0 || pid == self) continue;
        busy = 1;
        if (why && cap) snprintf(why, cap, "GPU already in use by pid %lu (%s)", pid, name);
        break;
    }
    _pclose(f);
    return busy;
}
#endif

int pchie_nq_gpu_is_busy(char *why, size_t cap) {
#ifdef _WIN32
    const DWORD self = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32 pe;
        pe.dwSize = sizeof pe;
        if (Process32First(snap, &pe)) {
            do {
                if (pe.th32ProcessID == self) continue;
                char exe[MAX_PATH];
#ifdef UNICODE
                WideCharToMultiByte(CP_ACP, 0, pe.szExeFile, -1, exe, MAX_PATH, NULL, NULL);
#else
                snprintf(exe, sizeof exe, "%s", pe.szExeFile);
#endif
                if (name_matches_conflict(exe)) {
                    if (why && cap)
                        snprintf(why, cap, "another job or a Play build is running (%s, pid %lu)", exe,
                                      (unsigned long)pe.th32ProcessID);
                    CloseHandle(snap);
                    return 1;
                }
            } while (Process32Next(snap, &pe));
        }
        CloseHandle(snap);
    }
    return nvidia_other_compute(why, cap);
#else
    if (why && cap) snprintf(why, cap, "busy-query is only implemented on Windows");
    return 0;
#endif
}

static int should_pause(const pchie_nq_recon_config *cfg, char *error, size_t cap, const char *why_pause) {
    if (cfg->pause_if_input_ms > 0) {
        const uint32_t age = pchie_nq_last_input_age_ms();
        if (age < (uint32_t)cfg->pause_if_input_ms) {
            if (error && cap)
                snprintf(error, cap, "paused: the user used the machine %u ms ago (%s)", (unsigned)age,
                               why_pause ? why_pause : "check");
            return 1;
        }
    }
    if (cfg->respect_gpu_busy) {
        char why[256];
        if (pchie_nq_gpu_is_busy(why, sizeof why)) {
            if (error && cap)
                snprintf(error, cap, "paused: %s (%s)", why, why_pause ? why_pause : "check");
            return 1;
        }
    }
    return 0;
}

/* ---------- I/O: journal and checkpoints ---------- */
/* join_path(a, b), owned by the caller */
static char *join_path(const char *a, const char *b) {
    const size_t n = strlen(a);
    if (n && a[n - 1] != '/' && a[n - 1] != '\\') {
        char *t = str_cat(a, "/");
        char *s = str_cat(t, b);
        free(t);
        return s;
    }
    return str_cat(a, b);
}

typedef struct Journal {
    int n_blocks, hidden, mid, vocab, samples, seq, completed, kd_done;
    uint64_t seed;
    char teacher_sha[65], calib_sha[65], kd_sha[65];
    char (*block_sha)[65]; /* std::vector<std::string>; "" for a never-set entry */
    size_t n_block_sha;
} Journal;

static void journal_free(Journal *j) { free(j->block_sha); j->block_sha = NULL; j->n_block_sha = 0; }
static void journal_resize(Journal *j, size_t n) {
    j->block_sha = (char (*)[65])nq_xrealloc(j->block_sha, n, 65);
    if (n > j->n_block_sha) memset(j->block_sha + j->n_block_sha, 0, (n - j->n_block_sha) * 65);
    j->n_block_sha = n;
}

static int write_bytes_atomic(const char *path, const bytes *body, uint8_t sha[32], char *error, size_t cap) {
    sha256_bytes(body->p ? body->p : (const uint8_t *)"", body->n, sha);
    char *part = str_cat(path, ".partial");
    FILE *f = fopen(part, "wb");
    if (!f) {
        free(part);
        set_error(error, cap, "could not open a temporary checkpoint");
        return 0;
    }
    int ok = fwrite(body->p, 1, body->n, f) == body->n;
    ok = ok && fwrite(sha, 1, 32, f) == 32;
    ok = ok && fsync_file(f);
    fclose(f);
    if (!ok || !atomic_replace(part, path)) {
        remove(part);
        free(part);
        set_error(error, cap, "could not finish an atomic checkpoint write");
        return 0;
    }
    free(part);
    return 1;
}

static int read_file(const char *path, bytes *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) {
        fclose(f);
        return 0;
    }
    by_clear(out);
    if (n) {
        out->p = (uint8_t *)nq_xrealloc(out->p, (size_t)n, 1);
        out->cap = (size_t)n;
    }
    out->n = (size_t)n;
    const int ok = fread(out->p, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    return ok;
}

static int read_checkpoint(const char *path, bytes *payload, uint8_t sha[32], char *error, size_t cap) {
    bytes all = {0};
    if (!read_file(path, &all) || all.n < 32) {
        by_free(&all);
        set_error(error, cap, "could not read a checkpoint");
        return 0;
    }
    memcpy(sha, all.p + all.n - 32, 32);
    by_clear(payload);
    by_append(payload, all.p, all.n - 32);
    by_free(&all);
    uint8_t got[32];
    sha256_bytes(payload->p ? payload->p : (const uint8_t *)"", payload->n, got);
    if (memcmp(got, sha, 32) != 0) {
        set_error(error, cap, "a checkpoint's SHA-256 did not match its payload");
        return 0;
    }
    return 1;
}

static void put_u32(bytes *o, uint32_t v) {
    by_push(o, (uint8_t)v);
    by_push(o, (uint8_t)(v >> 8));
    by_push(o, (uint8_t)(v >> 16));
    by_push(o, (uint8_t)(v >> 24));
}
static void put_f32s(bytes *o, const float *p, size_t n) { by_append(o, p, n * sizeof(float)); }
static void put_i8s(bytes *o, const int8_t *p, size_t n) { by_append(o, p, n); }

static int get_u32(const bytes *b, size_t *off, uint32_t *v) {
    if (*off + 4 > b->n) return 0;
    *v = (uint32_t)b->p[*off] | ((uint32_t)b->p[*off + 1] << 8) | ((uint32_t)b->p[*off + 2] << 16) |
         ((uint32_t)b->p[*off + 3] << 24);
    *off += 4;
    return 1;
}
static int get_f32s(const bytes *b, size_t *off, float *p, size_t n) {
    const size_t nb = n * sizeof(float);
    if (*off + nb > b->n) return 0;
    if (nb) memcpy(p, b->p + *off, nb);
    *off += nb;
    return 1;
}
static int get_i8s(const bytes *b, size_t *off, int8_t *p, size_t n) {
    if (*off + n > b->n) return 0;
    if (n) memcpy(p, b->p + *off, n);
    *off += n;
    return 1;
}

static void pack_linear(bytes *o, const Linear *L) {
    put_u32(o, (uint32_t)L->rows);
    put_u32(o, (uint32_t)L->cols);
    put_u32(o, (uint32_t)L->rank);
    put_u32(o, (uint32_t)L->factored);
    put_u32(o, (uint32_t)L->finalized);
    if (!L->factored) {
        put_f32s(o, L->W.p, (size_t)L->rows * (size_t)L->cols);
    } else {
        put_f32s(o, L->s1.p, (size_t)L->rows);
        put_f32s(o, L->s2.p, (size_t)L->cols);
        if (L->finalized) {
            put_i8s(o, L->U.p, (size_t)L->rows * (size_t)L->rank);
            put_i8s(o, L->V.p, (size_t)L->cols * (size_t)L->rank);
        } else {
            put_f32s(o, L->Ulat.p, (size_t)L->rows * (size_t)L->rank);
            put_f32s(o, L->Vlat.p, (size_t)L->cols * (size_t)L->rank);
        }
    }
}

static int unpack_linear(const bytes *b, size_t *off, Linear *L) {
    uint32_t rows, cols, rank, fact, fin;
    if (!get_u32(b, off, &rows) || !get_u32(b, off, &cols) || !get_u32(b, off, &rank) || !get_u32(b, off, &fact) ||
        !get_u32(b, off, &fin))
        return 0;
    linear_init_dense(L, (int)rows, (int)cols);
    L->rank = (int)rank;
    L->factored = (int)fact;
    L->finalized = (int)fin;
    if (!L->factored) return get_f32s(b, off, L->W.p, (size_t)rows * (size_t)cols);
    fv_assign(&L->s1, rows, 0.0f);
    fv_assign(&L->s2, cols, 0.0f);
    if (!get_f32s(b, off, L->s1.p, rows) || !get_f32s(b, off, L->s2.p, cols)) return 0;
    if (L->finalized) {
        iv_assign(&L->U, (size_t)rows * (size_t)rank, 0);
        iv_assign(&L->V, (size_t)cols * (size_t)rank, 0);
        if (!get_i8s(b, off, L->U.p, (size_t)rows * (size_t)rank) || !get_i8s(b, off, L->V.p, (size_t)cols * (size_t)rank))
            return 0;
        fv_resize(&L->Ulat, (size_t)rows * (size_t)rank);
        fv_resize(&L->Vlat, (size_t)cols * (size_t)rank);
        for (size_t i = 0, n = L->Ulat.n; i < n; ++i) L->Ulat.p[i] = (float)L->U.p[i];
        for (size_t i = 0, n = L->Vlat.n; i < n; ++i) L->Vlat.p[i] = (float)L->V.p[i];
        return 1;
    }
    fv_assign(&L->Ulat, (size_t)rows * (size_t)rank, 0.0f);
    fv_assign(&L->Vlat, (size_t)cols * (size_t)rank, 0.0f);
    return get_f32s(b, off, L->Ulat.p, (size_t)rows * (size_t)rank) &&
           get_f32s(b, off, L->Vlat.p, (size_t)cols * (size_t)rank);
}

static void by_str(bytes *b, const char *s) { by_append(b, s, strlen(s)); }

static int save_journal(const char *out_dir, const Journal *j, char *error, size_t cap) {
    bytes body = {0};
    by_str(&body, "NQJ1\n");
    char line[256];
    snprintf(line, sizeof line, "blocks %d\nhidden %d\nmid %d\nvocab %d\nsamples %d\nseq %d\nseed %llu\n", j->n_blocks,
             j->hidden, j->mid, j->vocab, j->samples, j->seq, (unsigned long long)j->seed);
    by_str(&body, line);
    by_str(&body, "teacher_sha ");
    by_str(&body, j->teacher_sha);
    by_str(&body, "\ncalib_sha ");
    by_str(&body, j->calib_sha);
    by_str(&body, "\ncompleted ");
    snprintf(line, sizeof line, "%d\nkd %d\n", j->completed, j->kd_done);
    by_str(&body, line);
    if (j->kd_done && j->kd_sha[0]) {
        by_str(&body, "kd_sha ");
        by_str(&body, j->kd_sha);
        by_str(&body, "\n");
    }
    for (int i = 0; i < j->completed && i < (int)j->n_block_sha; ++i) {
        snprintf(line, sizeof line, "block %d sha ", i);
        by_str(&body, line);
        by_str(&body, j->block_sha[i]);
        by_str(&body, "\n");
    }
    char *path = join_path(out_dir, "journal.nqj");
    uint8_t sha[32];
    const int ok = write_bytes_atomic(path, &body, sha, error, cap);
    free(path);
    by_free(&body);
    return ok;
}

static int starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

static int load_journal(const char *out_dir, Journal *j, char *error, size_t cap) {
    bytes raw = {0};
    uint8_t sha[32];
    char *path = join_path(out_dir, "journal.nqj");
    if (!read_checkpoint(path, &raw, sha, error, cap)) {
        free(path);
        by_free(&raw);
        set_error(error, cap, "could not read the progress journal");
        return 0;
    }
    free(path);
    by_push(&raw, 0);
    const char *p = (const char *)raw.p;
    if (strncmp(p, "NQJ1", 4) != 0) {
        by_free(&raw);
        set_error(error, cap, "the progress journal is not in the NQJ1 format");
        return 0;
    }
    journal_free(j);
    memset(j, 0, sizeof *j);
    unsigned long long seed = 0;
    for (const char *line = p; *line;) {
        const char *nl = strchr(line, '\n');
        const size_t len = nl ? (size_t)(nl - line) : strlen(line);
        char *s = (char *)nq_xrealloc(NULL, len + 1, 1);
        memcpy(s, line, len);
        s[len] = 0;
        if (starts(s, "blocks ")) j->n_blocks = atoi(s + 7);
        else if (starts(s, "hidden ")) j->hidden = atoi(s + 7);
        else if (starts(s, "mid ")) j->mid = atoi(s + 4);
        else if (starts(s, "vocab ")) j->vocab = atoi(s + 6);
        else if (starts(s, "samples ")) j->samples = atoi(s + 8);
        else if (starts(s, "seq ")) j->seq = atoi(s + 4);
        else if (starts(s, "seed ")) {
            seed = strtoull(s + 5, NULL, 10);
            j->seed = (uint64_t)seed;
        } else if (starts(s, "teacher_sha ")) {
            snprintf(j->teacher_sha, sizeof j->teacher_sha, "%s", s + 12);
        } else if (starts(s, "calib_sha ")) {
            snprintf(j->calib_sha, sizeof j->calib_sha, "%s", s + 10);
        } else if (starts(s, "completed ")) j->completed = atoi(s + 10);
        else if (starts(s, "kd_sha ")) {
            snprintf(j->kd_sha, sizeof j->kd_sha, "%s", s + 7);
        } else if (starts(s, "kd ")) j->kd_done = atoi(s + 3);
        else if (starts(s, "block ")) {
            int idx = 0;
            char blockhex[65] = {0};
            if (sscanf(s, "block %d sha %64s", &idx, blockhex) == 2 && idx >= 0) { /* C++: a negative index was undefined behavior */
                if ((int)j->n_block_sha <= idx) journal_resize(j, (size_t)idx + 1);
                memcpy(j->block_sha[idx], blockhex, 65);
            }
        }
        free(s);
        if (!nl) break;
        line = nl + 1;
    }
    by_free(&raw);
    return 1;
}

static void pack_teacher(const Recon *m, bytes *o) {
    by_clear(o);
    by_append(o, "NQT1", 4);
    put_u32(o, (uint32_t)m->n_blocks);
    put_u32(o, (uint32_t)m->hidden);
    put_u32(o, (uint32_t)m->mid);
    put_u32(o, (uint32_t)m->vocab);
    put_f32s(o, m->teacher_up.p, m->teacher_up.n);
    put_f32s(o, m->teacher_down.p, m->teacher_down.n);
    put_f32s(o, m->head.p, m->head.n);
}

static int unpack_teacher(Recon *m, const bytes *b, char *error, size_t cap) {
    if (b->n < 4 || memcmp(b->p, "NQT1", 4) != 0) {
        set_error(error, cap, "the teacher snapshot is not in the NQT1 format");
        return 0;
    }
    size_t off = 4;
    uint32_t nb, h, mid, v;
    if (!get_u32(b, &off, &nb) || !get_u32(b, &off, &h) || !get_u32(b, &off, &mid) || !get_u32(b, &off, &v)) return 0;
    m->n_blocks = (int)nb;
    m->hidden = (int)h;
    m->mid = (int)mid;
    m->vocab = (int)v;
    fv_assign(&m->teacher_up, (size_t)nb * (size_t)mid * (size_t)h, 0.0f);
    fv_assign(&m->teacher_down, (size_t)nb * (size_t)h * (size_t)mid, 0.0f);
    fv_assign(&m->head, (size_t)v * (size_t)h, 0.0f);
    if (!get_f32s(b, &off, m->teacher_up.p, m->teacher_up.n) || !get_f32s(b, &off, m->teacher_down.p, m->teacher_down.n) ||
        !get_f32s(b, &off, m->head.p, m->head.n)) {
        set_error(error, cap, "the teacher snapshot was truncated");
        return 0;
    }
    return 1;
}

static void pack_block_ckpt(const Recon *m, int bi, bytes *o) {
    by_clear(o);
    by_append(o, "NQB1", 4);
    put_u32(o, 1);
    put_u32(o, (uint32_t)bi);
    put_u32(o, (uint32_t)m->n_blocks);
    put_u32(o, (uint32_t)m->hidden);
    put_u32(o, (uint32_t)m->mid);
    put_u32(o, (uint32_t)m->samples);
    put_u32(o, (uint32_t)m->seq);
    for (int i = 0; i <= bi; ++i) {
        pack_linear(o, &m->blocks[i].up);
        pack_linear(o, &m->blocks[i].down);
    }
    put_f32s(o, m->student_act.p, act_n(m));
    put_f32s(o, m->teacher_act.p, act_n(m));
}

static int unpack_block_ckpt(Recon *m, const bytes *b, int expected, char *error, size_t cap) {
    if (b->n < 4 || memcmp(b->p, "NQB1", 4) != 0) {
        set_error(error, cap, "a block checkpoint is not in the NQB1 format");
        return 0;
    }
    size_t off = 4;
    uint32_t ver, bi, nb, h, mid, samples, seq;
    if (!get_u32(b, &off, &ver) || !get_u32(b, &off, &bi) || !get_u32(b, &off, &nb) || !get_u32(b, &off, &h) ||
        !get_u32(b, &off, &mid) || !get_u32(b, &off, &samples) || !get_u32(b, &off, &seq))
        return 0;
    if ((int)bi != expected) {
        set_error(error, cap, "a block checkpoint's index did not match the journal");
        return 0;
    }
    m->samples = (int)samples;
    m->seq = (int)seq;
    if ((int)m->n_blocks_alloc < (int)nb) blocks_resize(m, nb);
    m->n_blocks = (int)nb;
    m->hidden = (int)h;
    m->mid = (int)mid;
    for (int i = 0; i <= expected; ++i) {
        if (!unpack_linear(b, &off, &m->blocks[i].up) || !unpack_linear(b, &off, &m->blocks[i].down)) {
            set_error(error, cap, "a block checkpoint was truncated");
            return 0;
        }
    }
    fv_assign(&m->student_act, act_n(m), 0.0f);
    fv_assign(&m->teacher_act, act_n(m), 0.0f);
    if (!get_f32s(b, &off, m->student_act.p, act_n(m)) || !get_f32s(b, &off, m->teacher_act.p, act_n(m))) {
        set_error(error, cap, "a block checkpoint was missing activation caches");
        return 0;
    }
    return 1;
}

static void pack_kd_final(const Recon *m, bytes *o) {
    by_clear(o);
    by_append(o, "NQK1", 4);
    put_u32(o, (uint32_t)m->n_blocks);
    for (int i = 0; i < m->n_blocks; ++i) {
        pack_linear(o, &m->blocks[i].up);
        pack_linear(o, &m->blocks[i].down);
    }
}

static int unpack_kd_final(Recon *m, const bytes *b, char *error, size_t cap) {
    if (b->n < 4 || memcmp(b->p, "NQK1", 4) != 0) {
        set_error(error, cap, "the distillation checkpoint is not in the NQK1 format");
        return 0;
    }
    size_t off = 4;
    uint32_t nb = 0;
    if (!get_u32(b, &off, &nb) || (int)nb != m->n_blocks) {
        set_error(error, cap, "the distillation checkpoint's block count did not match");
        return 0;
    }
    if ((int)m->n_blocks_alloc < m->n_blocks) blocks_resize(m, (size_t)m->n_blocks);
    for (int i = 0; i < m->n_blocks; ++i) {
        if (!unpack_linear(b, &off, &m->blocks[i].up) || !unpack_linear(b, &off, &m->blocks[i].down)) {
            set_error(error, cap, "the distillation checkpoint was truncated");
            return 0;
        }
    }
    return 1;
}

static int commit_kd_final(const char *out_dir, Recon *m, Journal *j, char *error, size_t cap) {
    bytes body = {0};
    pack_kd_final(m, &body);
    uint8_t sha[32];
    char *p = join_path(out_dir, "kd-final.nqk");
    const int ok = write_bytes_atomic(p, &body, sha, error, cap);
    free(p);
    by_free(&body);
    if (!ok) return 0;
    hex32(sha, j->kd_sha);
    j->kd_done = 1;
    return save_journal(out_dir, j, error, cap);
}

static int load_kd_final(const char *out_dir, Recon *m, const Journal *j, char *error, size_t cap) {
    if (!j->kd_done) return 1;
    bytes payload = {0};
    uint8_t sha[32], expect[32];
    if (!j->kd_sha[0] || !parse_hex32(j->kd_sha, expect)) {
        set_error(error, cap, "the journal is missing the distillation SHA-256");
        return 0;
    }
    char *p = join_path(out_dir, "kd-final.nqk");
    const int got = read_checkpoint(p, &payload, sha, error, cap);
    free(p);
    if (!got) { by_free(&payload); return 0; }
    if (memcmp(sha, expect, 32) != 0) {
        by_free(&payload);
        set_error(error, cap, "the distillation checkpoint's SHA-256 did not match the journal");
        return 0;
    }
    const int ok = unpack_kd_final(m, &payload, error, cap);
    by_free(&payload);
    return ok;
}

/* ---------- factorize a dense linear into STE latents then harden ---------- */

static int factorize_linear(Linear *L, const pchie_nq_recon_config *cfg, char *error, size_t cap) {
    pchie_nq_config fc;
    pchie_nq_config_init(&fc);
    fc.bits = cfg->bits;
    fc.outer_iters = cfg->admm_outer_iters;
    fc.inner_iters = cfg->admm_inner_iters;
    fc.reg = cfg->admm_reg;
    fc.seed = cfg->seed;
    fc.use_cuda = cfg->use_cuda;
    const int rank = pchie_nq_choose_rank(L->rows, L->cols, cfg->bits);
    if (rank <= 0) {
        set_error(error, cap, "could not choose a rank for a layer");
        return 0;
    }
    L->rank = rank;
    iv_assign(&L->U, (size_t)L->rows * (size_t)rank, 0);
    iv_assign(&L->V, (size_t)L->cols * (size_t)rank, 0);
    fv_assign(&L->s1, (size_t)L->rows, 0.0f);
    fv_assign(&L->s2, (size_t)L->cols, 0.0f);
    pchie_nq_stats st;
    char err[PCHIE_NQ_ERROR_CAPACITY];
    const pchie_nq_status s = pchie_nq_factorize(L->W.p, L->rows, L->cols, L->din.p, L->dout.p, &fc, L->U.p, L->V.p,
                                                 L->s1.p, L->s2.p, &st, err, sizeof err);
    if (s != PCHIE_NQ_OK) {
        if (error && cap) snprintf(error, cap, "factorize failed: %s", err);
        return 0;
    }
    fv_assign(&L->Ulat, (size_t)L->rows * (size_t)rank, 0.0f);
    fv_assign(&L->Vlat, (size_t)L->cols * (size_t)rank, 0.0f);
    for (size_t i = 0, n = L->Ulat.n; i < n; ++i) L->Ulat.p[i] = (float)L->U.p[i];
    for (size_t i = 0, n = L->Vlat.n; i < n; ++i) L->Vlat.p[i] = (float)L->V.p[i];
    L->factored = 1;
    L->finalized = 0;
    return 1;
}

static void finalize_linear(Linear *L) {
    if (!L->factored || L->finalized) return;
    const int r = L->rank;
    iv_resize(&L->U, (size_t)L->rows * (size_t)r);
    iv_resize(&L->V, (size_t)L->cols * (size_t)r);
    for (int i = 0; i < L->rows; ++i)
        for (int k = 0; k < r; ++k)
            L->U.p[(size_t)i * (size_t)r + (size_t)k] = (L->Ulat.p[(size_t)i * (size_t)r + (size_t)k] >= 0.0f) ? (int8_t)1 : (int8_t)-1;
    for (int j = 0; j < L->cols; ++j)
        for (int k = 0; k < r; ++k)
            L->V.p[(size_t)j * (size_t)r + (size_t)k] = (L->Vlat.p[(size_t)j * (size_t)r + (size_t)k] >= 0.0f) ? (int8_t)1 : (int8_t)-1;
    L->finalized = 1;
    fv_resize(&L->Ulat, (size_t)L->rows * (size_t)r);
    fv_resize(&L->Vlat, (size_t)L->cols * (size_t)r);
    for (size_t i = 0, n = L->Ulat.n; i < n; ++i) L->Ulat.p[i] = (float)L->U.p[i];
    for (size_t i = 0, n = L->Vlat.n; i < n; ++i) L->Vlat.p[i] = (float)L->V.p[i];
}

/* Weighted MSE over the residual output, importance[hidden]. */
static double sample_loss_and_dy(const float *y, const float *tgt, const float *imp, int T, int hidden, float *dY) {
    double loss = 0.0;
    for (int t = 0; t < T; ++t) {
        for (int i = 0; i < hidden; ++i) {
            const double e = (double)y[(size_t)t * (size_t)hidden + (size_t)i] - (double)tgt[(size_t)t * (size_t)hidden + (size_t)i];
            const double w = (double)imp[i];
            loss += e * e * w;
            dY[(size_t)t * (size_t)hidden + (size_t)i] = (float)(2.0 * e * w);
        }
    }
    return loss;
}

static int slice_act(const float *all, int samples, int seq, int hidden, int idx, fvec *one) {
    if (idx < 0 || idx >= samples) return 0;
    fv_assign_range(one, all + (size_t)idx * (size_t)seq * (size_t)hidden, (size_t)seq * (size_t)hidden);
    return 1;
}

static void restore_teacher_block(Recon *m, int bi) {
    const size_t un = up_n(m), dn = down_n(m);
    linear_init_dense(&m->blocks[bi].up, m->mid, m->hidden);
    linear_init_dense(&m->blocks[bi].down, m->hidden, m->mid);
    memcpy(m->blocks[bi].up.W.p, m->teacher_up.p + (size_t)bi * un, un * sizeof(float));
    memcpy(m->blocks[bi].down.W.p, m->teacher_down.p + (size_t)bi * dn, dn * sizeof(float));
    shrink_diag(&m->blocks[bi].up.din, m->cfg.shrinkage);
    shrink_diag(&m->blocks[bi].up.dout, m->cfg.shrinkage);
    shrink_diag(&m->blocks[bi].down.din, m->cfg.shrinkage);
    shrink_diag(&m->blocks[bi].down.dout, m->cfg.shrinkage);
}

static int *perm_alloc(int n) { return (int *)nq_xrealloc(NULL, n > 0 ? (size_t)n : 1, sizeof(int)); }

static int tune_nonfact(Recon *m, int bi, const float *inputs, const float *targets, char *error, size_t cap) {
    if (!m->cfg.tune_nonfact) return 1;
    Block *B = &m->blocks[bi];
    /* Only still-dense linears are trained, as in the published schedule. */
    Linear *train[2];
    int ntr = 0;
    if (!B->up.factored) train[ntr++] = &B->up;
    if (!B->down.factored) train[ntr++] = &B->down;
    if (ntr == 0) return 1;
    size_t nparam = 0;
    for (int i = 0; i < ntr; ++i) nparam += (size_t)train[i]->rows * (size_t)train[i]->cols;
    fvec packed = {0}, grad = {0};
    fv_assign(&packed, nparam, 0.0f);
    fv_assign(&grad, nparam, 0.0f);
    size_t off = 0;
    for (int i = 0; i < ntr; ++i) {
        const size_t n = (size_t)train[i]->rows * (size_t)train[i]->cols;
        memcpy(packed.p + off, train[i]->W.p, n * sizeof(float));
        off += n;
    }
    Adam adam = {0};
    adam_init(&adam, nparam);
    Rng rng;
    rng_seed(&rng, m->cfg.seed);
    const int steps = (int)ceil((double)m->samples / (double)(m->cfg.nonfact_batch > 0 ? m->cfg.nonfact_batch : 1)) *
                      m->cfg.nonfact_epochs;
    int step = 0, batch = m->cfg.nonfact_batch > 0 ? m->cfg.nonfact_batch : 1;
    const int T = m->seq, H = m->hidden, M = m->mid;
    const float *imp = B->down.dout.p;
    BlockCache cache = {0};
    int *perm = perm_alloc(m->samples);
    fvec x = {0}, tgt = {0}, dY = {0};
    fv_assign(&dY, (size_t)T * (size_t)H, 0.0f);
    int rc = 1;
    for (int ep = 0; ep < m->cfg.nonfact_epochs && rc == 1; ++ep) {
        rng_perm(&rng, m->samples, perm);
        fv_zero(&grad);
        int in_batch = 0;
        for (int s = 0; s < m->samples; ++s) {
            if (should_pause(&m->cfg, error, cap, "non-factored tune")) { rc = -1; break; }
            slice_act(inputs, m->samples, T, H, perm[s], &x);
            slice_act(targets, m->samples, T, H, perm[s], &tgt);
            block_forward(B, x.p, T, H, M, &cache, 1);
            sample_loss_and_dy(cache.y.p, tgt.p, imp, T, H, dY.p);
            block_backward(B, &cache, dY.p, T, H, M, 1, 0);
            /* pack grads */
            size_t go = 0;
            for (int i = 0; i < ntr; ++i) {
                const float *src = (train[i] == &B->up) ? cache.dW1.p : cache.dW2.p;
                const size_t n = (size_t)train[i]->rows * (size_t)train[i]->cols;
                for (size_t k = 0; k < n; ++k) grad.p[go + k] += src[k] / (float)batch;
                go += n;
            }
            ++in_batch;
            if (in_batch == batch || s + 1 == m->samples) {
                const float lr = cosine_lr(m->cfg.nonfact_lr, m->cfg.nonfact_lr * 1e-4f, step, steps);
                adam_step(&adam, packed.p, grad.p, nparam, lr);
                off = 0;
                for (int i = 0; i < ntr; ++i) {
                    const size_t n = (size_t)train[i]->rows * (size_t)train[i]->cols;
                    memcpy(train[i]->W.p, packed.p + off, n * sizeof(float));
                    off += n;
                }
                fv_zero(&grad);
                in_batch = 0;
                ++step;
            }
        }
    }
    fv_free(&packed); fv_free(&grad); adam_free(&adam); cache_free(&cache); free(perm);
    fv_free(&x); fv_free(&tgt); fv_free(&dY);
    return rc;
}

typedef struct Pg {
    Linear *L;
    int is_up;
    size_t u0, v0, s10, s20, nu, nv, ns1, ns2;
} Pg;

static int tune_fact(Recon *m, int bi, const float *inputs, const float *targets, char *error, size_t cap) {
    if (!m->cfg.tune_fact) return 1;
    Block *B = &m->blocks[bi];
    Linear *tr[2];
    int ntr = 0;
    if (B->up.factored && !B->up.finalized) tr[ntr++] = &B->up;
    if (B->down.factored && !B->down.finalized) tr[ntr++] = &B->down;
    if (ntr == 0) return 1;
    /* Parameter vector: all Ulat, Vlat, s1, s2 for trained factors. Two LRs: binary vs scale. */
    Pg pg[2];
    int npg = 0;
    size_t nbin = 0, nsc = 0;
    for (int i = 0; i < ntr; ++i) {
        Pg p;
        p.L = tr[i];
        p.is_up = (tr[i] == &B->up);
        p.nu = (size_t)p.L->rows * (size_t)p.L->rank;
        p.nv = (size_t)p.L->cols * (size_t)p.L->rank;
        p.ns1 = (size_t)p.L->rows;
        p.ns2 = (size_t)p.L->cols;
        p.u0 = nbin;
        nbin += p.nu;
        p.v0 = nbin;
        nbin += p.nv;
        p.s10 = nsc;
        nsc += p.ns1;
        p.s20 = nsc;
        nsc += p.ns2;
        pg[npg++] = p;
    }
    fvec pbin = {0}, gbin = {0}, psc = {0}, gsc = {0};
    fv_assign(&pbin, nbin, 0.0f);
    fv_assign(&gbin, nbin, 0.0f);
    fv_assign(&psc, nsc, 0.0f);
    fv_assign(&gsc, nsc, 0.0f);
    for (int q = 0; q < npg; ++q) {
        const Pg *p = &pg[q];
        memcpy(pbin.p + p->u0, p->L->Ulat.p, p->nu * sizeof(float));
        memcpy(pbin.p + p->v0, p->L->Vlat.p, p->nv * sizeof(float));
        memcpy(psc.p + p->s10, p->L->s1.p, p->ns1 * sizeof(float));
        memcpy(psc.p + p->s20, p->L->s2.p, p->ns2 * sizeof(float));
    }
    Adam abin = {0}, asc = {0};
    adam_init(&abin, nbin);
    adam_init(&asc, nsc);
    Rng rng;
    rng_seed(&rng, m->cfg.seed);
    const int batch = m->cfg.fact_batch > 0 ? m->cfg.fact_batch : 1;
    const int steps = (int)ceil((double)m->samples / (double)batch) * m->cfg.fact_epochs;
    int step = 0;
    const int T = m->seq, H = m->hidden, M = m->mid;
    const float *imp = B->down.dout.p;
    BlockCache cache = {0};
    int *perm = perm_alloc(m->samples);
    fvec x = {0}, tgt = {0}, dY = {0}, gU = {0}, gV = {0}, gs1 = {0}, gs2 = {0};
    fv_assign(&dY, (size_t)T * (size_t)H, 0.0f);
    int rc = 1;
    for (int ep = 0; ep < m->cfg.fact_epochs && rc == 1; ++ep) {
        rng_perm(&rng, m->samples, perm);
        fv_zero(&gbin);
        fv_zero(&gsc);
        int in_batch = 0;
        for (int s = 0; s < m->samples; ++s) {
            if (should_pause(&m->cfg, error, cap, "factor tune")) { rc = -1; break; }
            slice_act(inputs, m->samples, T, H, perm[s], &x);
            slice_act(targets, m->samples, T, H, perm[s], &tgt);
            block_forward(B, x.p, T, H, M, &cache, 1);
            sample_loss_and_dy(cache.y.p, tgt.p, imp, T, H, dY.p);
            block_backward(B, &cache, dY.p, T, H, M, 0, 1);
            for (int q = 0; q < npg; ++q) {
                const Pg *p = &pg[q];
                const float *dW = p->is_up ? cache.dW1.p : cache.dW2.p;
                ste_grads(p->L, dW, &gU, &gV, &gs1, &gs2);
                for (size_t k = 0; k < p->nu; ++k) gbin.p[p->u0 + k] += gU.p[k] / (float)batch;
                for (size_t k = 0; k < p->nv; ++k) gbin.p[p->v0 + k] += gV.p[k] / (float)batch;
                for (size_t k = 0; k < p->ns1; ++k) gsc.p[p->s10 + k] += gs1.p[k] / (float)batch;
                for (size_t k = 0; k < p->ns2; ++k) gsc.p[p->s20 + k] += gs2.p[k] / (float)batch;
            }
            ++in_batch;
            if (in_batch == batch || s + 1 == m->samples) {
                const float lrb = cosine_lr(m->cfg.fact_binary_lr, m->cfg.fact_scale_lr * 1e-4f, step, steps);
                const float lrs = cosine_lr(m->cfg.fact_scale_lr, m->cfg.fact_scale_lr * 1e-4f, step, steps);
                adam_step(&abin, pbin.p, gbin.p, nbin, lrb);
                adam_step(&asc, psc.p, gsc.p, nsc, lrs);
                for (int q = 0; q < npg; ++q) {
                    const Pg *p = &pg[q];
                    memcpy(p->L->Ulat.p, pbin.p + p->u0, p->nu * sizeof(float));
                    memcpy(p->L->Vlat.p, pbin.p + p->v0, p->nv * sizeof(float));
                    memcpy(p->L->s1.p, psc.p + p->s10, p->ns1 * sizeof(float));
                    memcpy(p->L->s2.p, psc.p + p->s20, p->ns2 * sizeof(float));
                }
                fv_zero(&gbin);
                fv_zero(&gsc);
                in_batch = 0;
                ++step;
            }
        }
    }
    fv_free(&pbin); fv_free(&gbin); fv_free(&psc); fv_free(&gsc); adam_free(&abin); adam_free(&asc);
    cache_free(&cache); free(perm);
    fv_free(&x); fv_free(&tgt); fv_free(&dY); fv_free(&gU); fv_free(&gV); fv_free(&gs1); fv_free(&gs2);
    return rc;
}

static void teacher_block_forward(const Recon *m, int bi, const float *X, int T, fvec *Y) {
    Block tb;
    memset(&tb, 0, sizeof tb);
    linear_init_dense(&tb.up, m->mid, m->hidden);
    linear_init_dense(&tb.down, m->hidden, m->mid);
    memcpy(tb.up.W.p, m->teacher_up.p + (size_t)bi * up_n(m), up_n(m) * sizeof(float));
    memcpy(tb.down.W.p, m->teacher_down.p + (size_t)bi * down_n(m), down_n(m) * sizeof(float));
    BlockCache c = {0};
    block_forward(&tb, X, T, m->hidden, m->mid, &c, 0);
    fv_copy(Y, &c.y);
    cache_free(&c);
    linear_free(&tb.up);
    linear_free(&tb.down);
}

static void student_block_forward(const Block *B, const float *X, int T, int hidden, int mid, fvec *Y) {
    BlockCache c = {0};
    block_forward(B, X, T, hidden, mid, &c, 0);
    fv_copy(Y, &c.y);
    cache_free(&c);
}

/* Scale-only KD on the tiny language head. Teacher logits are cached. */
static int tune_model_kd(Recon *m, char *error, size_t cap, double *out_loss) {
    if (!m->cfg.tune_model || m->vocab <= 0) {
        if (out_loss) *out_loss = 0.0;
        return 1;
    }
    Linear **fl = (Linear **)nq_xrealloc(NULL, (size_t)(m->n_blocks > 0 ? m->n_blocks : 1) * 2, sizeof(Linear *));
    size_t nfl = 0, nsc = 0;
    for (int b = 0; b < m->n_blocks; ++b) {
        Linear *two[2] = {&m->blocks[b].up, &m->blocks[b].down};
        for (int w = 0; w < 2; ++w) {
            Linear *L = two[w];
            if (!L->factored) continue;
            fl[nfl++] = L;
            nsc += (size_t)L->rows + (size_t)L->cols;
        }
    }
    if (nsc == 0) {
        free(fl);
        if (out_loss) *out_loss = 0.0;
        return 1;
    }
    fvec psc = {0}, gsc = {0};
    fv_assign(&psc, nsc, 0.0f);
    fv_assign(&gsc, nsc, 0.0f);
    size_t off = 0;
    for (size_t q = 0; q < nfl; ++q) {
        Linear *L = fl[q];
        memcpy(psc.p + off, L->s1.p, (size_t)L->rows * sizeof(float));
        off += (size_t)L->rows;
        memcpy(psc.p + off, L->s2.p, (size_t)L->cols * sizeof(float));
        off += (size_t)L->cols;
    }
    Adam adam = {0};
    adam_init(&adam, nsc);
    const int T = m->seq, H = m->hidden, V = m->vocab, N = m->samples, Mid = m->mid;
    fvec tlog = {0}, x = {0}, y = {0}, slog = {0}, dlogits = {0}, dact = {0}, gU = {0}, gV = {0}, gs1 = {0}, gs2 = {0};
    fv_assign(&tlog, (size_t)N * (size_t)T * (size_t)V, 0.0f);
    for (int s = 0; s < N; ++s) {
        fv_assign_range(&x, m->calib.p + (size_t)s * T * H, (size_t)T * H);
        for (int b = 0; b < m->n_blocks; ++b) {
            fv_clear(&y);
            teacher_block_forward(m, b, x.p, T, &y);
            fv_swap(&x, &y);
        }
        gemm_xtwt(x.p, m->head.p, tlog.p + (size_t)s * T * V, T, V, H);
    }
    Rng rng;
    rng_seed(&rng, m->cfg.seed);
    const int steps = N * m->cfg.model_epochs;
    int step = 0;
    double last = 0.0;
    int *perm = perm_alloc(N);
    BlockCache *caches = (BlockCache *)nq_xrealloc(NULL, (size_t)(m->n_blocks > 0 ? m->n_blocks : 1), sizeof(BlockCache));
    int rc = 1;
    for (int ep = 0; ep < m->cfg.model_epochs && rc == 1; ++ep) {
        rng_perm(&rng, N, perm);
        double eloss = 0.0;
        for (int si = 0; si < N; ++si) {
            if (should_pause(&m->cfg, error, cap, "scale-only distillation")) { rc = -1; break; }
            const int s = perm[si];
            fv_assign_range(&x, m->calib.p + (size_t)s * T * H, (size_t)T * H);
            memset(caches, 0, (size_t)(m->n_blocks > 0 ? m->n_blocks : 1) * sizeof(BlockCache));
            for (int b = 0; b < m->n_blocks; ++b) {
                block_forward(&m->blocks[b], x.p, T, H, Mid, &caches[b], 1);
                fv_copy(&x, &caches[b].y);
            }
            fv_assign(&slog, (size_t)T * (size_t)V, 0.0f);
            gemm_xtwt(x.p, m->head.p, slog.p, T, V, H);
            const float *tl = tlog.p + (size_t)s * T * V;
            double loss = 0.0;
            fv_assign(&dlogits, (size_t)T * (size_t)V, 0.0f);
            for (int t = 0; t < T; ++t) {
                double maxp = tl[t * V], maxq = slog.p[t * V];
                for (int v = 1; v < V; ++v) {
                    if (tl[t * V + v] > maxp) maxp = tl[t * V + v];
                    if (slog.p[t * V + v] > maxq) maxq = slog.p[t * V + v];
                }
                double zp = 0.0, zq = 0.0;
                for (int v = 0; v < V; ++v) {
                    zp += pc_exp((double)tl[t * V + v] - maxp);
                    zq += pc_exp((double)slog.p[t * V + v] - maxq);
                }
                for (int v = 0; v < V; ++v) {
                    const double p = pc_exp((double)tl[t * V + v] - maxp) / zp;
                    const double q = pc_exp((double)slog.p[t * V + v] - maxq) / zq;
                    loss += -p * pc_log(q + 1e-12);
                    dlogits.p[t * V + v] = (float)(q - p);
                }
            }
            loss /= (double)T;
            eloss += loss;
            fv_assign(&dact, (size_t)T * (size_t)H, 0.0f);
            gemm_dX(m->head.p, dlogits.p, dact.p, T, V, H, 0);
            fv_zero(&gsc);
            for (int b = m->n_blocks - 1; b >= 0; --b) {
                block_backward(&m->blocks[b], &caches[b], dact.p, T, H, Mid, 0, 1);
                size_t cursor = 0;
                for (int bb = 0; bb < m->n_blocks; ++bb) {
                    for (int which = 0; which < 2; ++which) {
                        Linear *L = which == 0 ? &m->blocks[bb].up : &m->blocks[bb].down;
                        if (!L->factored) continue;
                        if (bb == b) {
                            const float *dW = which == 0 ? caches[b].dW1.p : caches[b].dW2.p;
                            ste_grads(L, dW, &gU, &gV, &gs1, &gs2);
                            for (size_t k = 0; k < gs1.n; ++k) gsc.p[cursor + k] += gs1.p[k];
                            cursor += gs1.n;
                            for (size_t k = 0; k < gs2.n; ++k) gsc.p[cursor + k] += gs2.p[k];
                            cursor += gs2.n;
                        } else {
                            cursor += (size_t)L->rows + (size_t)L->cols;
                        }
                    }
                }
                fv_copy(&dact, &caches[b].dx);
            }
            for (int b = 0; b < m->n_blocks; ++b) cache_free(&caches[b]);
            const float lr = cosine_lr(m->cfg.model_kd_lr, m->cfg.model_kd_lr * 1e-4f, step, steps > 0 ? steps : 1);
            adam_step(&adam, psc.p, gsc.p, nsc, lr);
            /* push_scales */
            size_t o = 0;
            for (size_t q = 0; q < nfl; ++q) {
                Linear *L = fl[q];
                memcpy(L->s1.p, psc.p + o, (size_t)L->rows * sizeof(float));
                o += (size_t)L->rows;
                memcpy(L->s2.p, psc.p + o, (size_t)L->cols * sizeof(float));
                o += (size_t)L->cols;
            }
            ++step;
        }
        if (rc == 1) last = eloss / (double)N;
    }
    free(fl); free(perm); free(caches); adam_free(&adam);
    fv_free(&psc); fv_free(&gsc); fv_free(&tlog); fv_free(&x); fv_free(&y); fv_free(&slog); fv_free(&dlogits);
    fv_free(&dact); fv_free(&gU); fv_free(&gV); fv_free(&gs1); fv_free(&gs2);
    if (rc != 1) return rc;
    if (out_loss) *out_loss = last;
    return 1;
}

static int init_workspace(const char *out_dir, char *error, size_t cap) {
    if (!out_dir || !out_dir[0]) {
        set_error(error, cap, "an output directory is required");
        return 0;
    }
    mkdir_p(out_dir);
    char *b = join_path(out_dir, "blocks");
    mkdir_p(b);
    free(b);
    return 1;
}

static int write_atomic_at(const char *out_dir, const char *leaf, const bytes *body, uint8_t sha[32], char *error, size_t cap) {
    char *p = join_path(out_dir, leaf);
    const int ok = write_bytes_atomic(p, body, sha, error, cap);
    free(p);
    return ok;
}

static int read_checkpoint_at(const char *out_dir, const char *leaf, bytes *payload, uint8_t sha[32], char *error, size_t cap) {
    char *p = join_path(out_dir, leaf);
    const int ok = read_checkpoint(p, payload, sha, error, cap);
    free(p);
    return ok;
}

static int write_initial_snapshots(const char *out_dir, Recon *m, Journal *j, char *error, size_t cap) {
    bytes tbody = {0}, cbody = {0};
    pack_teacher(m, &tbody);
    uint8_t tsha[32], csha[32];
    if (!write_atomic_at(out_dir, "teacher.nqt", &tbody, tsha, error, cap)) { by_free(&tbody); return 0; }
    by_free(&tbody);
    by_append(&cbody, m->calib.p, act_n(m) * sizeof(float));
    if (!write_atomic_at(out_dir, "calib.bin", &cbody, csha, error, cap)) { by_free(&cbody); return 0; }
    by_free(&cbody);
    hex32(tsha, j->teacher_sha);
    hex32(csha, j->calib_sha);
    j->n_blocks = m->n_blocks;
    j->hidden = m->hidden;
    j->mid = m->mid;
    j->vocab = m->vocab;
    j->samples = m->samples;
    j->seq = m->seq;
    j->seed = m->seed;
    j->completed = 0;
    j->kd_done = 0;
    journal_free(j);
    return save_journal(out_dir, j, error, cap);
}

static int load_snapshots(const char *out_dir, Recon *m, const Journal *j, char *error, size_t cap) {
    bytes tpay = {0}, cpay = {0};
    uint8_t tsha[32], csha[32], expect[32];
    int ok = 0;
    if (!read_checkpoint_at(out_dir, "teacher.nqt", &tpay, tsha, error, cap)) goto done;
    if (!parse_hex32(j->teacher_sha, expect) || memcmp(tsha, expect, 32) != 0) {
        set_error(error, cap, "the teacher snapshot's SHA-256 did not match the journal");
        goto done;
    }
    if (!unpack_teacher(m, &tpay, error, cap)) goto done;
    if (!read_checkpoint_at(out_dir, "calib.bin", &cpay, csha, error, cap)) goto done;
    if (!parse_hex32(j->calib_sha, expect) || memcmp(csha, expect, 32) != 0) {
        set_error(error, cap, "the calibration file's SHA-256 did not match the journal");
        goto done;
    }
    if (cpay.n != act_n(m) * sizeof(float)) {
        set_error(error, cap, "the calibration file has the wrong size");
        goto done;
    }
    fv_resize(&m->calib, act_n(m));
    if (cpay.n) memcpy(m->calib.p, cpay.p, cpay.n);
    ok = 1;
done:
    by_free(&tpay);
    by_free(&cpay);
    return ok;
}

static int load_completed_blocks(const char *out_dir, Recon *m, const Journal *j, char *error, size_t cap) {
    if (j->completed <= 0) {
        fv_copy(&m->student_act, &m->calib);
        fv_copy(&m->teacher_act, &m->calib);
        for (int b = 0; b < m->n_blocks; ++b) restore_teacher_block(m, b);
        return 1;
    }
    for (int i = 0; i < j->completed; ++i) {
        char name[64];
        snprintf(name, sizeof name, "blocks/block-%03d.nqb", i);
        bytes payload = {0};
        uint8_t sha[32], expect[32];
        if (i >= (int)j->n_block_sha || !parse_hex32(j->block_sha[i], expect)) {
            set_error(error, cap, "the journal is missing a block SHA-256");
            return 0;
        }
        if (!read_checkpoint_at(out_dir, name, &payload, sha, error, cap)) { by_free(&payload); return 0; }
        if (memcmp(sha, expect, 32) != 0) {
            by_free(&payload);
            set_error(error, cap, "a block checkpoint's SHA-256 did not match the journal");
            return 0;
        }
        const int ok = unpack_block_ckpt(m, &payload, i, error, cap);
        by_free(&payload);
        if (!ok) return 0;
    }
    for (int b = j->completed; b < m->n_blocks; ++b) restore_teacher_block(m, b);
    return 1;
}

static int commit_block(const char *out_dir, Recon *m, Journal *j, int bi, char *error, size_t cap) {
    bytes body = {0};
    pack_block_ckpt(m, bi, &body);
    uint8_t sha[32];
    char name[64], hex[65];
    snprintf(name, sizeof name, "blocks/block-%03d.nqb", bi);
    const int ok = write_atomic_at(out_dir, name, &body, sha, error, cap);
    by_free(&body);
    if (!ok) return 0;
    hex32(sha, hex);
    if ((int)j->n_block_sha <= bi) journal_resize(j, (size_t)bi + 1);
    memcpy(j->block_sha[bi], hex, 65);
    j->completed = bi + 1;
    return save_journal(out_dir, j, error, cap);
}

static pchie_nq_recon_status run_recon(const char *out_dir, Recon *m, Journal *j, const pchie_nq_recon_config *cfg,
                                       pchie_nq_recon_stats *stats, char *error, size_t cap) {
#ifdef _OPENMP
    /* One thread keeps a resume bit-identical to a full run. */
    omp_set_num_threads(1);
#endif
    if (stats) memset(stats, 0, sizeof(*stats));
    if (stats) {
        stats->blocks = m->n_blocks;
        stats->blocks_already = j->completed;
        stats->used_cuda = 0;
    }
    if (cfg->respect_gpu_busy && pchie_nq_gpu_is_busy(error, cap)) return PCHIE_NQ_RECON_BUSY;
    if (should_pause(cfg, error, cap, "start")) return PCHIE_NQ_RECON_PAUSED;

    const int T = m->seq, H = m->hidden;
    int newly = 0;
    fvec targets = {0}, student_out = {0}, x = {0}, y = {0};
    pchie_nq_recon_status result = PCHIE_NQ_RECON_OK;
    for (int bi = j->completed; bi < m->n_blocks; ++bi) {
        if (should_pause(cfg, error, cap, "before a block")) { result = PCHIE_NQ_RECON_PAUSED; goto out; }
        restore_teacher_block(m, bi);
        /* Teacher targets from the running FP activations. */
        fv_assign(&targets, act_n(m), 0.0f);
        fv_assign(&student_out, act_n(m), 0.0f);
        for (int s = 0; s < m->samples; ++s) {
            fv_clear(&x);
            fv_clear(&y);
            slice_act(m->teacher_act.p, m->samples, T, H, s, &x);
            teacher_block_forward(m, bi, x.p, T, &y);
            memcpy(targets.p + (size_t)s * T * H, y.p, (size_t)T * H * sizeof(float));
        }
        Linear *order[2] = {&m->blocks[bi].up, &m->blocks[bi].down};
        for (int li = 0; li < 2; ++li) {
            const int tn = tune_nonfact(m, bi, m->student_act.p, targets.p, error, cap);
            if (tn < 0) { result = PCHIE_NQ_RECON_PAUSED; goto out; }
            if (!tn) { result = PCHIE_NQ_RECON_BAD_ARGUMENT; goto out; }
            if (!factorize_linear(order[li], cfg, error, cap)) { result = PCHIE_NQ_RECON_BAD_ARGUMENT; goto out; }
            const int tf = tune_fact(m, bi, m->student_act.p, targets.p, error, cap);
            if (tf < 0) { result = PCHIE_NQ_RECON_PAUSED; goto out; }
            if (!tf) { result = PCHIE_NQ_RECON_BAD_ARGUMENT; goto out; }
            finalize_linear(order[li]);
        }
        /* Student activations for the next block. */
        for (int s = 0; s < m->samples; ++s) {
            fv_clear(&x);
            fv_clear(&y);
            slice_act(m->student_act.p, m->samples, T, H, s, &x);
            student_block_forward(&m->blocks[bi], x.p, T, H, m->mid, &y);
            memcpy(student_out.p + (size_t)s * T * H, y.p, (size_t)T * H * sizeof(float));
        }
        fv_swap(&m->teacher_act, &targets);
        fv_swap(&m->student_act, &student_out);
        if (!commit_block(out_dir, m, j, bi, error, cap)) { result = PCHIE_NQ_RECON_IO; goto out; }
        ++newly;
        if (stats) {
            stats->blocks_done_this_run = newly;
            stats->last_block_loss = 0.0;
        }
        if (cfg->stop_after_blocks > 0 && newly >= cfg->stop_after_blocks) {
            if (error && cap) snprintf(error, cap, "paused after %d block(s) as requested", newly);
            if (stats) stats->paused = 1;
            result = PCHIE_NQ_RECON_PAUSED;
            goto out;
        }
    }
    if (!j->kd_done && cfg->tune_model) {
        if (should_pause(cfg, error, cap, "before distillation")) { result = PCHIE_NQ_RECON_PAUSED; goto out; }
        double kd = 0.0;
        const int tk = tune_model_kd(m, error, cap, &kd);
        if (tk < 0) { result = PCHIE_NQ_RECON_PAUSED; goto out; }
        if (!tk) { result = PCHIE_NQ_RECON_BAD_ARGUMENT; goto out; }
        /* A dedicated kd-final.nqk is committed before the journal is marked
         * done, so a kill mid-write never leaves a half-applied distillation. */
        if (!commit_kd_final(out_dir, m, j, error, cap)) { result = PCHIE_NQ_RECON_IO; goto out; }
        if (stats) stats->model_kd_loss = kd;
    }
    if (stats) stats->paused = 0;
out:
    fv_free(&targets); fv_free(&student_out); fv_free(&x); fv_free(&y);
    return result;
}

void pchie_nq_recon_config_init(pchie_nq_recon_config *config) {
    if (!config) return;
    memset(config, 0, sizeof(*config));
    config->bits = 1.0f;
    config->admm_outer_iters = 400;
    config->admm_inner_iters = 5;
    config->admm_reg = 0.03f;
    config->seed = 0;
    config->samples = 128;
    config->seq = 2048;
    config->nonfact_epochs = 8;
    config->fact_epochs = 8;
    config->model_epochs = 8;
    config->nonfact_batch = 4;
    config->fact_batch = 1;
    config->nonfact_lr = 1e-4f;
    config->fact_binary_lr = 1e-5f;
    config->fact_scale_lr = 1e-5f;
    config->model_kd_lr = 1e-5f;
    config->shrinkage = 0.4f;
    config->use_cuda = 0;
    config->tune_nonfact = 1;
    config->tune_fact = 1;
    config->tune_model = 1;
    config->stop_after_blocks = 0;
    config->pause_if_input_ms = 0;
    config->respect_gpu_busy = 0;
}

pchie_nq_recon_status pchie_nq_recon_tiny(const char *out_dir, int blocks, int hidden, int mid, int vocab,
                                          const pchie_nq_recon_config *config, pchie_nq_recon_stats *stats,
                                          char *error, size_t error_capacity) {
    pchie_nq_recon_config local;
    if (!config) {
        pchie_nq_recon_config_init(&local);
        config = &local;
    }
    if (blocks <= 0 || hidden <= 0 || mid <= 0 || vocab <= 0 || config->samples <= 0 || config->seq <= 0) {
        set_error(error, error_capacity, "a positive block count, shape, sample count and sequence length are required");
        return PCHIE_NQ_RECON_BAD_ARGUMENT;
    }
    if (!init_workspace(out_dir, error, error_capacity)) return PCHIE_NQ_RECON_IO;
    /* Resume if a journal is already present. */
    char *jp = join_path(out_dir, "journal.nqj");
    FILE *jf = fopen(jp, "rb");
    free(jp);
    if (jf) {
        fclose(jf);
        return pchie_nq_recon_resume(out_dir, config, stats, error, error_capacity);
    }
    Recon m;
    memset(&m, 0, sizeof m);
    make_tiny(&m, blocks, hidden, mid, vocab, config);
    Journal j;
    memset(&j, 0, sizeof j);
    pchie_nq_recon_status st;
    if (!write_initial_snapshots(out_dir, &m, &j, error, error_capacity)) st = PCHIE_NQ_RECON_IO;
    else st = run_recon(out_dir, &m, &j, config, stats, error, error_capacity);
    recon_free(&m);
    journal_free(&j);
    return st;
}

pchie_nq_recon_status pchie_nq_recon_resume(const char *out_dir, const pchie_nq_recon_config *config,
                                            pchie_nq_recon_stats *stats, char *error, size_t error_capacity) {
    pchie_nq_recon_config local;
    if (!config) {
        pchie_nq_recon_config_init(&local);
        config = &local;
    }
    Journal j;
    memset(&j, 0, sizeof j);
    if (!load_journal(out_dir, &j, error, error_capacity)) return PCHIE_NQ_RECON_IO;
    Recon m;
    memset(&m, 0, sizeof m);
    m.cfg = *config;
    m.seed = j.seed;
    m.samples = j.samples;
    m.seq = j.seq;
    m.n_blocks = j.n_blocks;
    m.hidden = j.hidden;
    m.mid = j.mid;
    m.vocab = j.vocab;
    pchie_nq_recon_status st;
    if (!load_snapshots(out_dir, &m, &j, error, error_capacity)) st = PCHIE_NQ_RECON_MISMATCH;
    else {
        blocks_resize(&m, (size_t)m.n_blocks);
        if (!load_completed_blocks(out_dir, &m, &j, error, error_capacity)) st = PCHIE_NQ_RECON_MISMATCH;
        else if (j.kd_done) {
            if (!load_kd_final(out_dir, &m, &j, error, error_capacity)) st = PCHIE_NQ_RECON_MISMATCH;
            else {
                if (stats) {
                    memset(stats, 0, sizeof(*stats));
                    stats->blocks = m.n_blocks;
                    stats->blocks_already = j.completed;
                }
                st = PCHIE_NQ_RECON_OK;
            }
        } else st = run_recon(out_dir, &m, &j, config, stats, error, error_capacity);
    }
    recon_free(&m);
    journal_free(&j);
    return st;
}
