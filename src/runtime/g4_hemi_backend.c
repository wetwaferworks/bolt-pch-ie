/* Bolt PCHIE (C port) - the Gemma 4 hemispheres backend: Runner::init / trunk / tail_logits of
 * tools/pchie_hemispheres.cpp and Gemma4OverlayTarget of src/hemispheres/Hemisphere.cpp.
 * A runtime failure inside trunk/tail (the C++ tool would throw and terminate) prints
 * "pchie_hemispheres: <message>" and exits with status 1.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#include "pchie_c/g4_hemi.h"
#include "pchie_c/g4_kernels.h"
#include "pchie_c/gemma4.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KA PCHIE_GRID_ACTIONS

typedef struct saved_slot {
    int layer, slot;
    pchie_qtensor t;
} saved_slot;

typedef struct g4h {
    char runtime[8];
    pchie_g4_model m;
    pchie_g4_backend be;
    pchie_thread_pool *pool;
    int tail_from, chunk, threads, first_editable;
    int32_t move_ids[KA];
    pchie_g4_branch prefix;
    bool have_prefix;
    float *logits;
    saved_slot *saved;
    size_t n_saved, cap_saved;
} g4h;

typedef struct captured {
    float *x, *ple;
    pchie_g4_branch br;
    float full[KA];
} captured;

static void die(const pchie_err *e) {
    fflush(stdout);
    fprintf(stderr, "pchie_hemispheres: %s\n", e->msg);
    exit(1);
}

/* ---- Gemma4OverlayTarget */
static bool ov_shape(const void *s, const char *name, uint64_t *rows, uint64_t *cols) {
    const g4h *h = (const g4h *)s;
    int l = 0, sl = 0;
    pchie_qtensor q;
    if (!pchie_gemma4_parse_name(name, strlen(name), &l, &sl) || !pchie_g4_linear(&h->m, l, sl, &q)) return false;
    *rows = q.ne1;
    *cols = q.ne0;
    return true;
}
static bool ov_editable(const void *s, const char *name) {
    const g4h *h = (const g4h *)s;
    int l = 0, sl = 0;
    pchie_qtensor q;
    return pchie_gemma4_parse_name(name, strlen(name), &l, &sl) && l >= h->first_editable && pchie_g4_linear(&h->m, l, sl, &q);
}
static bool ov_set(void *s, const char *name, const uint16_t *data, pchie_err *err) {
    g4h *h = (g4h *)s;
    int l = 0, sl = 0;
    pchie_qtensor cur;
    if (!pchie_gemma4_parse_name(name, strlen(name), &l, &sl) || !pchie_g4_linear(&h->m, l, sl, &cur)) {
        pchie_err_set(err, "unknown tensor %s", name);
        return false;
    }
    if (l < h->first_editable) {
        pchie_err_set(err, "%s runs on the GPU in this setup; a change would not take effect", name);
        return false;
    }
    bool have = false;
    for (size_t i = 0; i < h->n_saved; ++i) have = have || (h->saved[i].layer == l && h->saved[i].slot == sl);
    if (!have) {
        if (h->n_saved == h->cap_saved) {
            const size_t nc = h->cap_saved ? 2 * h->cap_saved : 64;
            saved_slot *p = (saved_slot *)realloc(h->saved, nc * sizeof *p);
            if (!p) {
                pchie_err_set(err, "out of memory");
                return false;
            }
            h->saved = p;
            h->cap_saved = nc;
        }
        h->saved[h->n_saved].layer = l;
        h->saved[h->n_saved].slot = sl;
        h->saved[h->n_saved].t = cur;
        ++h->n_saved;
    }
    pchie_qtensor t;
    t.data = data;
    t.type = 30;
    t.ne0 = cur.ne0;
    t.ne1 = cur.ne1;
    return pchie_g4_set_linear(&h->m, l, sl, &t, err);
}
static void ov_restore(void *s) {
    g4h *h = (g4h *)s;
    for (size_t i = 0; i < h->n_saved; ++i) {
        pchie_err e = {{0}};
        pchie_g4_set_linear(&h->m, h->saved[i].layer, h->saved[i].slot, &h->saved[i].t, &e);
    }
    h->n_saved = 0;
}
static const pchie_weight_overlay_ops kOverlay = {ov_shape, ov_editable, ov_set, ov_restore};
static pchie_weight_overlay overlay(void *s) {
    pchie_weight_overlay o = {&kOverlay, s};
    return o;
}

/* ---- Runner */
static bool load(void *s, const pchie_hemi_options *o, pchie_err *err) {
    g4h *h = (g4h *)s;
    h->chunk = o->chunk;
    h->threads = o->threads;
    return pchie_g4_model_load(&h->m, o->gguf, err);
}
static int n_layer(const void *s) { return ((const g4h *)s)->m.cfg.n_layer; }
static int n_layer_kv(const void *s) { return ((const g4h *)s)->m.cfg.n_layer_kv; }
static int gpu_layers(const void *s) {
    const g4h *h = (const g4h *)s;
    return h->be.ops ? h->be.ops->gpu_layers(&h->be) : 0;
}
static uint64_t digest(const void *s) { return pchie_gguf_directory_digest(&((const g4h *)s)->m.gguf); }

static bool attach(void *s, int tail_from, pchie_err *err) {
    g4h *h = (g4h *)s;
    h->tail_from = tail_from;
    if (!pchie_g4_init_cache(&h->m, 256, (uint32_t)(h->chunk + 2), false, err)) return false;
    h->pool = pchie_thread_pool_new(h->threads);
    h->logits = (float *)malloc(sizeof(float) * (size_t)h->m.cfg.n_vocab);
    if (!h->pool || !h->logits) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    pchie_g4_backend_options bo;
    pchie_g4_backend_options_default(&bo);
    bo.gpu_layers = tail_from;
    bo.reserve_mb = 384;
    bo.gpu_head = false;
    bo.max_batch = 1;
    if (!pchie_g4_backend_open(&h->be, h->runtime, &h->m, &bo, err)) return false;
    h->first_editable = h->be.ops->gpu_layers(&h->be); /* Gemma4OverlayTarget(m, cb.gpu_layers()); the driver checks <= tail_from */
    return true;
}

static bool prefix(void *s, double *tokens, pchie_err *err) {
    g4h *h = (g4h *)s;
    for (uint32_t a = 0; a < KA; ++a) {
        const char *nm = pchie_grid_action_name(a);
        pchie_ids ids;
        pchie_ids_init(&ids);
        if (!pchie_g4_tok_encode(&h->m.tok, nm, strlen(nm), false, &ids)) {
            pchie_ids_free(&ids);
            pchie_err_set(err, "out of memory");
            return false;
        }
        if (ids.n == 0) {
            pchie_ids_free(&ids);
            pchie_err_set(err, "cannot tokenize a move name");
            return false;
        }
        h->move_ids[a] = ids.v[0];
        pchie_ids_free(&ids);
        for (uint32_t b = 0; b < a; ++b)
            if (h->move_ids[b] == h->move_ids[a]) {
                pchie_err_set(err, "two move names start with the same token");
                return false;
            }
    }
    static const char pre[] =
        "<|turn>user\nYou walk a grid maze: pick up the key, open the door with it, then reach the exit. "
        "North is up. Answer with one word: North, South, East, West, Pickup or Use.\n";
    pchie_ids ids;
    pchie_ids_init(&ids);
    if (!pchie_g4_tok_encode_with_bos(&h->m.tok, pre, sizeof pre - 1, &ids)) {
        pchie_ids_free(&ids);
        pchie_err_set(err, "out of memory");
        return false;
    }
    h->prefix = pchie_g4_new_branch();
    h->have_prefix = true;
    bool ok = true;
    for (size_t i = 0; ok && i < ids.n; ++i) ok = pchie_g4_backend_forward(&h->be, &h->prefix, ids.v[i], h->logits, h->pool, err);
    *tokens += (double)ids.n;
    pchie_ids_free(&ids);
    return ok;
}

static void *trunk(void *s, const pchie_maze *g, double *tokens) {
    g4h *h = (g4h *)s;
    pchie_err err = {{0}};
    captured *c = (captured *)calloc(1, sizeof *c);
    pchie_buf text;
    pchie_buf_init(&text);
    pchie_ids ids;
    pchie_ids_init(&ids);
    const int D = h->m.cfg.d_model, NP = h->m.cfg.n_layer * h->m.cfg.d_ple;
    if (!c || !(c->x = (float *)calloc((size_t)D, sizeof(float))) || !(c->ple = (float *)calloc((size_t)NP, sizeof(float))) ||
        !pchie_grid_describe(g, &text) || !pchie_buf_append_str(&text, "<turn|>\n<|turn>model\n") ||
        !pchie_g4_tok_encode(&h->m.tok, (const char *)text.data, text.len, true, &ids)) {
        pchie_err_set(&err, "out of memory");
        die(&err);
    }
    if (!pchie_g4_fork(&h->m, &h->prefix, &c->br, &err)) die(&err);
    for (size_t k = 0; k < ids.n; ++k) {
        if (k + 1 == ids.n) pchie_g4_set_capture(&h->m, h->tail_from, c->x, c->ple);
        if (!pchie_g4_backend_forward(&h->be, &c->br, ids.v[k], h->logits, h->pool, &err)) die(&err);
    }
    pchie_g4_set_capture(&h->m, -1, NULL, NULL);
    *tokens += (double)ids.n;
    for (uint32_t a = 0; a < KA; ++a) c->full[a] = h->logits[h->move_ids[a]];
    pchie_ids_free(&ids);
    pchie_buf_free(&text);
    return c;
}

static void tail_logits(void *s, const void *cv, float out[KA]) {
    g4h *h = (g4h *)s;
    const captured *c = (const captured *)cv;
    pchie_err err = {{0}};
    const int D = h->m.cfg.d_model;
    float *x = (float *)malloc(sizeof(float) * (size_t)D), *u = (float *)malloc(sizeof(float) * (size_t)D);
    if (!x || !u) {
        pchie_err_set(&err, "out of memory");
        die(&err);
    }
    memcpy(x, c->x, sizeof(float) * (size_t)D);
    pchie_g4_branch b = c->br; /* read-only view: the shared-KV layers only read */
    b.n_past = c->br.n_past - 1;
    for (int l = h->tail_from; l < h->m.cfg.n_layer; ++l)
        if (!pchie_g4_layer(&h->m, l, &b, x, c->ple, h->pool, &err)) die(&err);
    pchie_g4_rmsnorm(&h->m, x, h->m.out_norm, u, D);
    const size_t row_bytes = (size_t)(D / 32) * 34; /* Q8_0: a 2-byte scale and 32 int8 per block */
    const float cap = h->m.cfg.softcap, icap = 1.0f / h->m.cfg.softcap;
    for (uint32_t a = 0; a < KA; ++a) {
        pchie_qtensor row;
        row.data = (const uint8_t *)h->m.tok_embd.data + (size_t)h->move_ids[a] * row_bytes;
        row.type = 8;
        row.ne0 = (uint64_t)D;
        row.ne1 = 1;
        float y = 0.0f;
        if (!pchie_g4_matvec_batch(&row, u, 1, &y, h->pool, &err)) die(&err);
        out[a] = cap * pchie_tanh_det(y * icap);
    }
    free(x);
    free(u);
}

static const float *full_logits(const void *c) { return ((const captured *)c)->full; }
static void release(void *s, void *cv) {
    g4h *h = (g4h *)s;
    captured *c = (captured *)cv;
    if (!c) return;
    pchie_err e = {{0}};
    pchie_g4_release(&h->m, &c->br, &e);
    free(c->x);
    free(c->ple);
    free(c);
}
static void destroy(void *s) {
    g4h *h = (g4h *)s;
    if (!h) return;
    pchie_err e = {{0}};
    if (h->have_prefix && h->m.have_cache) pchie_g4_release(&h->m, &h->prefix, &e);
    pchie_g4_backend_close(&h->be);
    pchie_thread_pool_free(h->pool);
    free(h->logits);
    free(h->saved);
    pchie_g4_model_free(&h->m);
    free(h);
}
static const pchie_hemi_backend_ops kOps = {load,    n_layer, n_layer_kv,  attach,      prefix,  gpu_layers, digest,
                                            overlay, trunk,   tail_logits, full_logits, release, destroy};

bool pchie_g4_hemi_backend(pchie_hemi_backend *b, const char *runtime, pchie_err *err) {
    memset(b, 0, sizeof *b);
    if (strcmp(runtime, "c") != 0 && strcmp(runtime, "cuda") != 0) {
        pchie_err_set(err, "unknown backend %s (c or cuda)", runtime);
        return false;
    }
    g4h *h = (g4h *)calloc(1, sizeof *h);
    if (!h) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    snprintf(h->runtime, sizeof h->runtime, "%s", runtime);
    pchie_g4_model_init(&h->m);
    b->ops = &kOps;
    b->self = h;
    b->tool_name = "pchie_hemispheres";
    return true;
}
