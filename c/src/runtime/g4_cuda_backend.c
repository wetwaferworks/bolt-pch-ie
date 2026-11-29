/* Bolt PCHIE (C port) - the optional CUDA backend of the Gemma 4 runtime, in C.
 * Port of CudaBackend (src/pchie_cuda.cu, host side) and pchie_cuda_limits.h. The device work goes through
 * the plain C entry points of pchie_c/g4_cuda_ops.h; in a C-only build those are the stub and opening this
 * backend fails with "this build has no CUDA backend".
 * Layers 0..G-1 run on the GPU, G..n_layer-1 on the CPU (G = what fits the VRAM budget). token_embd and
 * per_layer_token_embd stay memory-mapped on the host. Every GPU kernel mirrors a CPU routine op for op, so
 * a CUDA run is meant to give the same bits as the CPU run.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#include "pchie_c/cuda_limits.h"
#include "pchie_c/g4_cuda_ops.h"
#include "pchie_c/g4_kernels.h"
#include "pchie_c/gemma4.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct dev_t_ {
    void *p;
    uint32_t type;
    int ne0, ne1;
} dev_t_;
typedef struct dev_layer {
    dev_t_ wq, wk, wv, wo, gate, up, down, inp_gate, proj;
    float *attn_norm, *q_norm, *k_norm, *post_attn_norm, *ffn_norm, *post_ffw_norm, *post_norm;
    float out_scale;
} dev_layer;
typedef struct copy_ctx {
    float *arena;
    size_t page_floats;
    atomic_bool *bad;
} copy_ctx;

typedef struct cuda_impl {
    pchie_g4_model *m;
    int G;
    size_t vram;
    bool gpu_head;
    uint8_t *wbuf;
    size_t woff, wcap;
    dev_layer *L;
    dev_t_ ple_proj, tok_embd;
    float *ple_norm, *out_norm;
    float *arena_swa, *arena_glob;
    float *x, *u, *tmp, *q, *k, *v, *att, *g, *up, *pg, *pg2, *ple, *ctx, *scores, *cs, *logits;
    void *xq;
    int32_t *pt_swa, *pt_glob;
    int max_ctx, maxB;
    uint32_t *d_t, *d_j0;
    uint8_t *host_kv; /* GPU-owned layer whose KV a CPU layer reads */
    void **allocs;
    size_t n_allocs, cap_allocs;
    /* Set (and never cleared) when a mirrored copy-on-write page copy fails on the GPU; forward_batch then
     * refuses to run, because the GPU KV arena no longer matches the host page tables. */
    atomic_bool copy_failed;
    bool hooks_set;
    copy_ctx cc_swa, cc_glob;
    pchie_err *err; /* where CK() writes */
} cuda_impl;

/* CK(x): a failed CUDA call fails the operation with the C++ message "CUDA: <error> at <call>". */
#define CK(I, x)                                                                                                         \
    do {                                                                                                                 \
        const int e_ = (x);                                                                                              \
        if (e_ != 0) {                                                                                                   \
            pchie_err_set((I)->err, "CUDA: %s at %s", pchie_cu_error_string(e_), #x);                                  \
            return false;                                                                                                \
        }                                                                                                                \
    } while (0)

static size_t qbytes(const pchie_qtensor *t, bool *ok) {
    const size_t n = (size_t)t->ne0 * (size_t)t->ne1;
    switch (t->type) {
    case 0: return n * 4;
    case 30: return n * 2;
    case 8: return n / 32 * 34;
    case 12: return n / 256 * 144;
    case 14: return n / 256 * 210;
    default: *ok = false; return 0;
    }
}

/* ---- pchie_cuda_limits.h */
uint64_t pchie_cuda_matvec_blocks(uint32_t type, uint64_t ne0) {
    switch (type) {
    case 8: return ne0 / 32;
    case 12: return ne0 / 256;
    case 14: return ne0 / 256;
    default: return 0;
    }
}
const char *pchie_cuda_matvec_shape_why(uint32_t type, uint64_t ne0, uint64_t ne1) {
    if (ne0 == 0 || ne1 == 0 || ne0 > (1u << 30) || ne1 > (1u << 30)) return "weight shape out of range";
    switch (type) {
    case 8:
    case 12:
    case 14: {
        const uint64_t blk = type == 8 ? 32 : 256;
        if (ne0 % blk != 0) return "row is not a whole number of blocks";
        if (pchie_cuda_matvec_blocks(type, ne0) > (uint64_t)PCHIE_CU_MV_MAX_BLOCKS)
            return "row has more blocks than the CUDA matvec holds in shared memory";
        return NULL;
    }
    case 30:
        if (ne0 % 8 != 0) return "BF16 row is not a multiple of 8 (the matvec reads 8 at a time)";
        return NULL;
    default: return "weight type the CUDA matvec does not run";
    }
}
pchie_cuda_scratch_dims pchie_cuda_scratch_dims_of(const pchie_g4_config *C) {
    pchie_cuda_scratch_dims d;
    d.head_dim = (size_t)(C->hd_global > C->hd_swa ? C->hd_global : C->hd_swa);
    d.q_floats = (size_t)C->n_head * d.head_dim;
    d.kv_floats = (size_t)C->n_head_kv * d.head_dim;
    size_t a = (size_t)C->d_ff;
    if ((size_t)C->d_model > a) a = (size_t)C->d_model;
    if ((size_t)C->d_ple > a) a = (size_t)C->d_ple;
    if (d.q_floats > a) a = d.q_floats;
    d.act_width = a;
    d.xq_bytes = sizeof(pchie_block_q8_0) * ((a + 31) / 32) + sizeof(pchie_block_q8_k) * ((a + PCHIE_QK_K - 1) / PCHIE_QK_K);
    return d;
}

static bool dalloc(cuda_impl *I, size_t bytes, void **out) {
    if (I->n_allocs == I->cap_allocs) {
        const size_t nc = I->cap_allocs ? I->cap_allocs * 2 : 64;
        void **q = (void **)realloc(I->allocs, nc * sizeof(void *));
        if (!q) {
            pchie_err_set(I->err, "out of memory");
            return false;
        }
        I->allocs = q;
        I->cap_allocs = nc;
    }
    void *p = NULL;
    CK(I, pchie_cu_malloc(&p, bytes));
    I->allocs[I->n_allocs++] = p;
    I->vram += bytes;
    *out = p;
    return true;
}
#define DALLOC(I, ptr, n, T) dalloc((I), (size_t)(n) * sizeof(T), (void **)&(ptr))

static bool up_tensor(cuda_impl *I, const pchie_qtensor *t, dev_t_ *d) {
    bool ok = true;
    const size_t n = qbytes(t, &ok);
    if (!ok) {
        pchie_err_set(I->err, "qbytes: type");
        return false;
    }
    d->type = t->type;
    d->ne0 = (int)t->ne0;
    d->ne1 = (int)t->ne1;
    d->p = I->wbuf + I->woff;
    CK(I, pchie_cu_h2d(d->p, t->data, n));
    I->woff += (n + 255) / 256 * 256;
    return true;
}
static bool up_f32(cuda_impl *I, const float *p, int n, float **out) {
    if (!p) {
        *out = NULL;
        return true;
    }
    float *d = (float *)(void *)(I->wbuf + I->woff);
    CK(I, pchie_cu_h2d(d, p, (size_t)n * 4));
    I->woff += ((size_t)n * 4 + 255) / 256 * 256;
    *out = d;
    return true;
}
static void matvec(cuda_impl *I, const dev_t_ *w, const float *xin, float *y, int B) {
    pchie_cu_matvec(w->type, w->p, xin, y, w->ne1, w->ne0, B, I->xq);
}
static void norm(cuda_impl *I, const float *xin, const float *w, float *y, int n, int segs) {
    pchie_cu_rmsnorm(xin, w, y, n, segs, I->m->cfg.eps);
}

static bool copy_hook(void *ctx, int32_t s, int32_t d) {
    copy_ctx *c = (copy_ctx *)ctx;
    if (pchie_cu_d2d(c->arena + (size_t)d * c->page_floats, c->arena + (size_t)s * c->page_floats, c->page_floats * 4) != 0)
        atomic_store(c->bad, true);
    return true; /* as the C++ hook: a failed GPU copy is recorded, the host copy stands */
}

static void cuda_free_impl(cuda_impl *I) {
    if (!I) return;
    /* The KV pools belong to the model and outlive this backend: unhook the mirror copies first, so a later
     * copy-on-write on the CPU path never copies on freed device memory. */
    if (I->hooks_set && I->m) {
        I->m->pool_swa.on_copy = NULL;
        I->m->pool_glob.on_copy = NULL;
    }
    for (size_t i = 0; i < I->n_allocs; ++i) pchie_cu_free(I->allocs[i]);
    free(I->allocs);
    free(I->L);
    free(I->host_kv);
    free(I);
}

static bool init_impl(cuda_impl *I, pchie_g4_model *model, int gpu_layers, size_t reserve_mb, bool gpu_lm_head, int max_batch) {
    I->m = model;
    I->gpu_head = gpu_lm_head;
    I->maxB = max_batch < 1 ? 1 : max_batch;
    const size_t MB = (size_t)I->maxB;
    const pchie_g4_config *C = &model->cfg;
    char name[256];
    size_t free_b = 0, total_b = 0;
    int sm = 0;
    if (pchie_cu_query(name, sizeof name, &free_b, &total_b, &sm, I->err->msg, sizeof I->err->msg) != 0) return false;
    if (!model->have_cache) {
        pchie_err_set(I->err, "init_cache must run before the CUDA backend");
        return false;
    }
    pchie_kv_pool *ps = &model->pool_swa, *pgl = &model->pool_glob;
    I->max_ctx = (int)(pgl->max_pages * PCHIE_KV_PAGE_TOKENS);
    bool ok = true;
    /* fixed costs: KV arenas, scratch, PLE projection (+ LM head) */
    size_t fixed = ((size_t)ps->max_pages * ps->page_floats + (size_t)pgl->max_pages * pgl->page_floats) * 4;
    fixed += MB * (size_t)C->n_head * (size_t)I->max_ctx * 4 + MB * 8u * 1024 * 1024 + 64u * 1024 * 1024;
    fixed += qbytes(&model->ple_proj, &ok);
    if (gpu_lm_head) fixed += (size_t)C->n_vocab * (size_t)C->d_model / 32 * 34 + (size_t)C->n_vocab * 4;
    size_t *lb = (size_t *)calloc((size_t)C->n_layer, sizeof(size_t));
    if (!lb) {
        pchie_err_set(I->err, "out of memory");
        return false;
    }
    for (int l = 0; l < C->n_layer; ++l) {
        const pchie_g4_weights *W = &model->layers[l];
        size_t b = qbytes(&W->wq, &ok) + qbytes(&W->wo, &ok) + qbytes(&W->gate, &ok) + qbytes(&W->up, &ok) +
                   qbytes(&W->down, &ok) + qbytes(&W->inp_gate, &ok) + qbytes(&W->proj, &ok) + 64 * 1024;
        if (l < C->n_layer_kv) b += qbytes(&W->wk, &ok) + qbytes(&W->wv, &ok);
        lb[l] = b;
    }
    if (!ok) {
        free(lb);
        pchie_err_set(I->err, "qbytes: type");
        return false;
    }
    if (gpu_layers < 0) {
        const size_t rs = reserve_mb * 1024 * 1024;
        const size_t budget = free_b > rs + fixed ? free_b - rs - fixed : 0;
        size_t acc = 0;
        gpu_layers = 0;
        while (gpu_layers < C->n_layer && acc + lb[gpu_layers] <= budget) acc += lb[gpu_layers++];
    }
    I->G = gpu_layers < C->n_layer ? gpu_layers : C->n_layer;
    if (I->G == 0) {
        free(lb);
        pchie_err_set(I->err, "no layers fit in VRAM");
        return false;
    }
    /* Every weight the GPU will run must fit the matvec kernels' fixed shared-memory partial sums. */
    {
        const char *why;
#define SHAPE(t, fmt, ...)                                                                                               \
    if ((why = pchie_cuda_matvec_shape_why((t)->type, (t)->ne0, (t)->ne1)) != NULL) {                                       \
        char nm_[64];                                                                                                    \
        snprintf(nm_, sizeof nm_, fmt, __VA_ARGS__);                                                                     \
        pchie_err_set(I->err, "CUDA backend refuses %s: %s", nm_, why);                                                  \
        free(lb);                                                                                                        \
        return false;                                                                                                    \
    }
        SHAPE(&model->ple_proj, "%s", "per_layer_model_proj");
        if (gpu_lm_head) SHAPE(&model->tok_embd, "%s", "token_embd");
        for (int l = 0; l < I->G; ++l) {
            const pchie_g4_weights *W = &model->layers[l];
            SHAPE(&W->wq, "layer %d attn_q", l);
            SHAPE(&W->wo, "layer %d attn_output", l);
            SHAPE(&W->gate, "layer %d ffn_gate", l);
            SHAPE(&W->up, "layer %d ffn_up", l);
            SHAPE(&W->down, "layer %d ffn_down", l);
            SHAPE(&W->inp_gate, "layer %d inp_gate", l);
            SHAPE(&W->proj, "layer %d proj", l);
            if (l < C->n_layer_kv) {
                SHAPE(&W->wk, "layer %d attn_k", l);
                SHAPE(&W->wv, "layer %d attn_v", l);
            }
        }
#undef SHAPE
    }
    size_t wtot = qbytes(&model->ple_proj, &ok) + 4 * 1024 * 1024;
    for (int l = 0; l < I->G; ++l) wtot += lb[l];
    if (gpu_lm_head) wtot += (size_t)C->n_vocab * (size_t)C->d_model / 32 * 34 + 4096;
    free(lb);
    if (!DALLOC(I, I->wbuf, wtot, uint8_t)) return false;
    I->wcap = wtot;
    if (!up_tensor(I, &model->ple_proj, &I->ple_proj) || !up_f32(I, model->ple_proj_norm, C->d_ple, &I->ple_norm) ||
        !up_f32(I, model->out_norm, C->d_model, &I->out_norm))
        return false;
    I->L = (dev_layer *)calloc((size_t)I->G, sizeof(dev_layer));
    if (!I->L) {
        pchie_err_set(I->err, "out of memory");
        return false;
    }
    for (int l = 0; l < I->G; ++l) {
        const pchie_g4_weights *W = &model->layers[l];
        dev_layer *D = &I->L[l];
        const int hd = C->is_swa[l] ? C->hd_swa : C->hd_global;
        if (!up_tensor(I, &W->wq, &D->wq) || !up_tensor(I, &W->wo, &D->wo) || !up_tensor(I, &W->gate, &D->gate) ||
            !up_tensor(I, &W->up, &D->up) || !up_tensor(I, &W->down, &D->down) || !up_tensor(I, &W->inp_gate, &D->inp_gate) ||
            !up_tensor(I, &W->proj, &D->proj))
            return false;
        if (l < C->n_layer_kv && (!up_tensor(I, &W->wk, &D->wk) || !up_tensor(I, &W->wv, &D->wv))) return false;
        if (!up_f32(I, W->attn_norm, C->d_model, &D->attn_norm) || !up_f32(I, W->q_norm, hd, &D->q_norm) ||
            !up_f32(I, W->k_norm, hd, &D->k_norm) || !up_f32(I, W->post_attn_norm, C->d_model, &D->post_attn_norm) ||
            !up_f32(I, W->ffn_norm, C->d_model, &D->ffn_norm) || !up_f32(I, W->post_ffw_norm, C->d_model, &D->post_ffw_norm) ||
            !up_f32(I, W->post_norm, C->d_model, &D->post_norm))
            return false;
        D->out_scale = W->out_scale;
    }
    if (!DALLOC(I, I->arena_swa, (size_t)ps->max_pages * ps->page_floats, float) ||
        !DALLOC(I, I->arena_glob, (size_t)pgl->max_pages * pgl->page_floats, float))
        return false;
    I->cc_swa.arena = I->arena_swa;
    I->cc_swa.page_floats = ps->page_floats;
    I->cc_swa.bad = &I->copy_failed;
    I->cc_glob.arena = I->arena_glob;
    I->cc_glob.page_floats = pgl->page_floats;
    I->cc_glob.bad = &I->copy_failed;
    ps->on_copy = copy_hook;
    ps->on_copy_ctx = &I->cc_swa;
    pgl->on_copy = copy_hook;
    pgl->on_copy_ctx = &I->cc_glob;
    I->hooks_set = true;
    /* Scratch is sized from the widest head and the widest matvec input any layer uses. */
    const pchie_cuda_scratch_dims SD = pchie_cuda_scratch_dims_of(C);
    const size_t D = (size_t)C->d_model;
    if (!DALLOC(I, I->x, MB * D, float) || !DALLOC(I, I->u, MB * D, float) || !DALLOC(I, I->tmp, MB * D, float) ||
        !DALLOC(I, I->pg2, MB * D, float) || !DALLOC(I, I->q, MB * SD.q_floats, float) ||
        !DALLOC(I, I->att, MB * SD.q_floats, float) || !DALLOC(I, I->k, MB * SD.kv_floats, float) ||
        !DALLOC(I, I->v, MB * SD.kv_floats, float) || !DALLOC(I, I->g, MB * (size_t)C->d_ff, float) ||
        !DALLOC(I, I->up, MB * (size_t)C->d_ff, float) || !DALLOC(I, I->pg, MB * (size_t)C->d_ple, float) ||
        !DALLOC(I, I->ple, MB * (size_t)C->n_layer * (size_t)C->d_ple, float) ||
        !DALLOC(I, I->ctx, MB * (size_t)C->n_layer * (size_t)C->d_ple, float) ||
        !DALLOC(I, I->scores, MB * (size_t)C->n_head * (size_t)I->max_ctx, float) || !DALLOC(I, I->cs, MB * 2048, float) ||
        !DALLOC(I, I->xq, MB * SD.xq_bytes + 1024, uint8_t) || !DALLOC(I, I->pt_swa, MB * ps->max_pages, int32_t) ||
        !DALLOC(I, I->pt_glob, MB * pgl->max_pages, int32_t) || !DALLOC(I, I->d_t, MB, uint32_t) ||
        !DALLOC(I, I->d_j0, MB * 2, uint32_t))
        return false;
    if (gpu_lm_head) {
        if (!up_tensor(I, &model->tok_embd, &I->tok_embd) || !DALLOC(I, I->logits, MB * (size_t)C->n_vocab, float)) return false;
    }
    I->host_kv = (uint8_t *)calloc((size_t)C->n_layer, 1);
    if (!I->host_kv) {
        pchie_err_set(I->err, "out of memory");
        return false;
    }
    for (int l = I->G; l < C->n_layer; ++l) {
        const int s = C->kv_source[l];
        if (s < I->G) I->host_kv[s] = 1;
    }
    CK(I, pchie_cu_sync());
    return true;
}

static bool forward_impl(cuda_impl *I, pchie_g4_branch *const *bs, const int32_t *toks, int B, float *logits,
                         pchie_thread_pool *pool, float *x, float *ple, int32_t *pts, int32_t *ptg, uint32_t *ts, uint32_t *j0s,
                         float *cs) {
    pchie_g4_model *M = I->m;
    const pchie_g4_config *C = &M->cfg;
    pchie_err *err = I->err;
    const int D = C->d_model, P = C->d_ple, NL = C->n_layer, HQ = C->n_head, HKV = C->n_head_kv, NP = NL * P;
    for (int b = 0; b < B; ++b)
        if (!pchie_g4_begin_token(M, bs[b], err) || !pchie_g4_embed(M, toks[b], &x[(size_t)b * D], &ple[(size_t)b * NP], err))
            return false;
    CK(I, pchie_cu_h2d(I->x, x, (size_t)D * B * 4));
    CK(I, pchie_cu_h2d(I->ple, ple, (size_t)NP * B * 4));
    /* PLE (mirrors Gemma4Model::ple_finish_batch) */
    matvec(I, &I->ple_proj, I->x, I->ctx, B);
    pchie_cu_scale(I->ctx, 1.0f / sqrtf((float)D), B * NP);
    norm(I, I->ctx, I->ple_norm, I->ctx, P, NL * B);
    pchie_cu_ple_combine(I->ple, I->ctx, sqrtf((float)P), sqrtf(0.5f), B * NP);
    /* KV pages for each branch's position (host bookkeeping, CoW mirrored by on_copy) */
    pchie_kv_pool *ps = &M->pool_swa, *pgl = &M->pool_glob;
    const int sps = (int)ps->max_pages, spg = (int)pgl->max_pages;
    for (size_t i = 0; i < (size_t)sps * B; ++i) pts[i] = -1;
    for (size_t i = 0; i < (size_t)spg * B; ++i) ptg[i] = -1;
    for (int b = 0; b < B; ++b) {
        pchie_g4_branch *br = bs[b];
        const uint32_t t = br->n_past;
        if (!pchie_kv_k_write(ps, &br->swa, 0, t)) {
            pchie_err_set(err, "%s", ps->err);
            return false;
        }
        if (!pchie_kv_k_write(pgl, &br->glob, 0, t)) {
            pchie_err_set(err, "%s", pgl->err);
            return false;
        }
        /* std::copy of the whole table: a table longer than the pool's page count would overrun the
         * C++ vector too; it cannot happen (logical pages <= ceil(max_ctx / 16) < max_pages). */
        memcpy(pts + (size_t)b * sps, br->swa.pages, br->swa.n * sizeof(int32_t));
        memcpy(ptg + (size_t)b * spg, br->glob.pages, br->glob.n * sizeof(int32_t));
        ts[b] = t;
        j0s[b] = (t + 1 > (uint32_t)C->window) ? t + 1 - (uint32_t)C->window : 0; /* sliding */
        j0s[B + b] = 0;                                                             /* global */
        pchie_g4_rope_table(C->n_rot_swa, C->rope_base_swa, NULL, t, &cs[(size_t)b * 2048], &cs[(size_t)b * 2048 + 512]);
        pchie_g4_rope_table(C->n_rot_global, C->rope_base, M->rope_freqs, t, &cs[(size_t)b * 2048 + 1024],
                            &cs[(size_t)b * 2048 + 1536]);
    }
    if (atomic_load(&I->copy_failed)) {
        pchie_err_set(err, "CudaBackend: a GPU copy-on-write page copy failed; the GPU KV cache is no longer valid");
        return false;
    }
    CK(I, pchie_cu_h2d(I->pt_swa, pts, (size_t)sps * B * 4));
    CK(I, pchie_cu_h2d(I->pt_glob, ptg, (size_t)spg * B * 4));
    CK(I, pchie_cu_h2d(I->d_t, ts, (size_t)B * 4));
    CK(I, pchie_cu_h2d(I->d_j0, j0s, (size_t)2 * B * 4));
    CK(I, pchie_cu_h2d(I->cs, cs, (size_t)2048 * B * 4));

    for (int l = 0; l < I->G; ++l) {
        const dev_layer *W = &I->L[l];
        const bool swa = C->is_swa[l] != 0;
        const int hd = swa ? C->hd_swa : C->hd_global, half = (swa ? C->n_rot_swa : C->n_rot_global) / 2;
        const float *c = I->cs + (swa ? 0 : 1024);
        pchie_kv_pool *kvp = swa ? ps : pgl;
        float *arena = swa ? I->arena_swa : I->arena_glob;
        const int32_t *pt = swa ? I->pt_swa : I->pt_glob;
        const int pstride = swa ? sps : spg;
        const int src = C->kv_source[l];
        const uint32_t slot = (uint32_t)C->pool_slot[src];
        const size_t KS = (size_t)HKV * hd;

        norm(I, I->x, W->attn_norm, I->u, D, B);
        matvec(I, &W->wq, I->u, I->q, B);
        norm(I, I->q, W->q_norm, I->q, hd, HQ * B);
        pchie_cu_rope(I->q, c, HQ, hd, half, B);
        if (l < C->n_layer_kv) {
            matvec(I, &W->wk, I->u, I->k, B);
            matvec(I, &W->wv, I->u, I->v, B);
            norm(I, I->k, W->k_norm, I->k, hd, HKV * B);
            norm(I, I->v, NULL, I->v, hd, HKV * B);
            pchie_cu_rope(I->k, c, HKV, hd, half, B);
            for (int b = 0; b < B; ++b) {
                pchie_kv_table *tab = swa ? &bs[b]->swa : &bs[b]->glob;
                const uint32_t t = bs[b]->n_past;
                const size_t pbase = (size_t)pchie_kv_page_of(tab, t) * kvp->page_floats;
                pchie_cu_kv_store(arena, pbase + pchie_kv_elem_offset(kvp, slot, t, false),
                                  pbase + pchie_kv_elem_offset(kvp, slot, t, true), I->k + KS * b, I->v + KS * b, (int)KS);
                if (I->host_kv[l]) {
                    float *kw = pchie_kv_k_write(kvp, tab, slot, t);
                    float *vw = kw ? pchie_kv_v_write(kvp, tab, slot, t) : NULL;
                    if (!kw || !vw) {
                        pchie_err_set(err, "%s", kvp->err);
                        return false;
                    }
                    CK(I, pchie_cu_d2h(kw, I->k + KS * b, KS * 4));
                    CK(I, pchie_cu_d2h(vw, I->v + KS * b, KS * 4));
                }
            }
        }
        pchie_cu_attention(I->q, arena, pt, pstride, kvp->page_floats, (int)slot, HKV, hd, HQ / HKV, HQ, B,
                           I->d_j0 + (swa ? 0 : B), I->d_t, I->scores, I->max_ctx, I->att);
        matvec(I, &W->wo, I->att, I->tmp, B);
        norm(I, I->tmp, W->post_attn_norm, I->tmp, D, B);
        pchie_cu_add(I->x, I->tmp, B * D);
        norm(I, I->x, W->ffn_norm, I->u, D, B);
        matvec(I, &W->gate, I->u, I->g, B);
        matvec(I, &W->up, I->u, I->up, B);
        pchie_cu_geglu(I->g, I->up, B * C->d_ff);
        matvec(I, &W->down, I->g, I->tmp, B);
        norm(I, I->tmp, W->post_ffw_norm, I->tmp, D, B);
        pchie_cu_add(I->x, I->tmp, B * D);
        matvec(I, &W->inp_gate, I->x, I->pg, B);
        pchie_cu_gelu_mul(I->pg, I->ple, l, NL, P, B);
        matvec(I, &W->proj, I->pg, I->pg2, B);
        norm(I, I->pg2, W->post_norm, I->pg2, D, B);
        pchie_cu_add_scale(I->x, I->pg2, W->out_scale, B * D);
    }
    CK(I, pchie_cu_last_error());
    if (atomic_load(&I->copy_failed)) {
        pchie_err_set(err, "CudaBackend: a GPU copy-on-write page copy failed; the GPU KV cache is no longer valid");
        return false;
    }
    if (I->G < NL) {
        CK(I, pchie_cu_d2h(x, I->x, (size_t)D * B * 4));
        CK(I, pchie_cu_d2h(ple, I->ple, (size_t)NP * B * 4));
        for (int l = I->G; l < NL; ++l)
            if (!pchie_g4_layer_batch(M, l, bs, B, x, ple, pool, err)) return false;
        for (int b = 0; b < B; ++b) bs[b]->n_past++;
        return pchie_g4_head_batch(M, x, B, logits, pool, err);
    }
    for (int b = 0; b < B; ++b) bs[b]->n_past++;
    if (I->gpu_head) { /* mirrors Gemma4Model::head_batch */
        norm(I, I->x, I->out_norm, I->u, D, B);
        matvec(I, &I->tok_embd, I->u, I->logits, B);
        const float cap = C->softcap, icap = 1.0f / C->softcap;
        CK(I, pchie_cu_d2h(logits, I->logits, (size_t)C->n_vocab * B * 4));
        for (size_t i = 0; i < (size_t)C->n_vocab * B; ++i) logits[i] = cap * pchie_tanh_det(logits[i] * icap);
        return true;
    }
    CK(I, pchie_cu_d2h(x, I->x, (size_t)D * B * 4));
    return pchie_g4_head_batch(M, x, B, logits, pool, err);
}

static bool cuda_forward(pchie_g4_backend *b, pchie_g4_branch *const *bs, const int32_t *toks, int B, float *logits,
                         pchie_thread_pool *pool, pchie_err *err) {
    cuda_impl *I = (cuda_impl *)b->impl;
    I->err = err;
    if (B > I->maxB) {
        pchie_err_set(err, "CudaBackend: batch larger than max_batch");
        return false;
    }
    if (atomic_load(&I->copy_failed)) {
        pchie_err_set(err, "CudaBackend: a GPU copy-on-write page copy failed; the GPU KV cache is no longer valid");
        return false;
    }
    const pchie_g4_config *C = &I->m->cfg;
    const size_t D = (size_t)C->d_model, NP = (size_t)C->n_layer * (size_t)C->d_ple;
    const size_t sps = I->m->pool_swa.max_pages, spg = I->m->pool_glob.max_pages;
    const size_t fl = D * B + NP * B + (size_t)2048 * B;
    float *fbuf = (float *)calloc(fl, sizeof(float));
    int32_t *ibuf = (int32_t *)malloc(((sps + spg) * (size_t)B) * sizeof(int32_t) + 1);
    uint32_t *ubuf = (uint32_t *)malloc((size_t)3 * B * sizeof(uint32_t));
    bool ok = false;
    if (!fbuf || !ibuf || !ubuf) pchie_err_set(err, "out of memory");
    else
        ok = forward_impl(I, bs, toks, B, logits, pool, fbuf, fbuf + D * B, ibuf, ibuf + sps * B, ubuf, ubuf + B,
                          fbuf + D * B + NP * B);
    free(fbuf);
    free(ibuf);
    free(ubuf);
    return ok;
}
static int cuda_gpu_layers(const pchie_g4_backend *b) {
    return ((const cuda_impl *)b->impl)->G;
}
static size_t cuda_device_bytes(const pchie_g4_backend *b) {
    return ((const cuda_impl *)b->impl)->vram;
}
static void cuda_destroy(pchie_g4_backend *b) {
    cuda_free_impl((cuda_impl *)b->impl);
    b->impl = NULL;
}
static const pchie_g4_backend_ops k_cuda_ops = {"cuda", cuda_forward, cuda_gpu_layers, cuda_device_bytes, cuda_destroy};

bool pchie_g4_cuda_open(pchie_g4_backend *b, pchie_g4_model *m, const pchie_g4_backend_options *o, pchie_err *err) {
    cuda_impl *I = (cuda_impl *)calloc(1, sizeof(cuda_impl));
    if (!I) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    atomic_init(&I->copy_failed, false);
    I->err = err;
    if (!init_impl(I, m, o->gpu_layers, o->reserve_mb, o->gpu_head, o->max_batch)) {
        cuda_free_impl(I);
        return false;
    }
    b->ops = &k_cuda_ops;
    b->m = m;
    b->impl = I;
    return true;
}
