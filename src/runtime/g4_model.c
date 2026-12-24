/* Bolt PCHIE (C port) - Gemma 4 (E4B) model: load, KV branches and the CPU forward pass.
 * Port of Gemma4Model in src/pchie_gemma4.cpp. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Original implementation: Cortana. Architecture: Jaydee Wetwork. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/g4_kernels.h"
#include "pchie_c/gemma4.h"
#include "pchie_c/pc_math.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ---------------------------------------------------------------- mapped file */
void pchie_mapped_file_init(pchie_mapped_file *f) {
    memset(f, 0, sizeof *f);
    f->fd = -1;
}
bool pchie_mapped_file_open(pchie_mapped_file *f, const char *path, pchie_err *err) {
    pchie_mapped_file_close(f);
#if defined(_WIN32)
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        pchie_err_set(err, "cannot open %s", path);
        return false;
    }
    LARGE_INTEGER sz;
    sz.QuadPart = 0;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0) {
        CloseHandle(h);
        pchie_err_set(err, "cannot read the size of %s", path);
        return false;
    }
    HANDLE m = CreateFileMappingA(h, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!m) {
        CloseHandle(h);
        pchie_err_set(err, "CreateFileMapping failed");
        return false;
    }
    const void *p = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
    if (!p) {
        CloseHandle(m);
        CloseHandle(h);
        pchie_err_set(err, "MapViewOfFile failed");
        return false;
    }
    f->fh = h;
    f->mh = m;
    f->base = (const uint8_t *)p;
    f->size = (uint64_t)sz.QuadPart;
#else
    f->fd = open(path, O_RDONLY);
    if (f->fd < 0) {
        pchie_err_set(err, "cannot open %s", path);
        return false;
    }
    struct stat st;
    if (fstat(f->fd, &st) != 0 || st.st_size <= 0) {
        close(f->fd);
        f->fd = -1;
        pchie_err_set(err, "cannot read the size of %s", path);
        return false;
    }
    void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, f->fd, 0);
    if (p == MAP_FAILED) {
        close(f->fd);
        f->fd = -1;
        pchie_err_set(err, "mmap failed");
        return false;
    }
    f->base = (const uint8_t *)p;
    f->size = (uint64_t)st.st_size;
#endif
    return true;
}
void pchie_mapped_file_close(pchie_mapped_file *f) {
#if defined(_WIN32)
    if (f->base) UnmapViewOfFile(f->base);
    if (f->mh) CloseHandle(f->mh);
    if (f->fh) CloseHandle(f->fh);
#else
    if (f->base) munmap((void *)(uintptr_t)f->base, (size_t)f->size);
    if (f->fd >= 0) close(f->fd);
#endif
    pchie_mapped_file_init(f);
}

/* ---------------------------------------------------------------- model lifetime */
void pchie_g4_model_init(pchie_g4_model *m) {
    memset(m, 0, sizeof *m);
    pchie_mapped_file_init(&m->map);
    pchie_gguf_init(&m->gguf);
    pchie_g4_tok_init(&m->tok);
    m->cfg.eps = 1e-6f;
    m->cap_layer = -1;
}
static void free_cache(pchie_g4_model *m) {
    if (m->have_cache) {
        pchie_kv_pool_free(&m->pool_swa);
        pchie_kv_pool_free(&m->pool_glob);
    }
    m->have_cache = false;
}
void pchie_g4_model_free(pchie_g4_model *m) {
    free_cache(m);
    free(m->layers);
    free(m->cfg.is_swa);
    free(m->cfg.kv_source);
    free(m->cfg.pool_slot);
    pchie_g4_tok_free(&m->tok);
    pchie_gguf_free(&m->gguf);
    pchie_mapped_file_close(&m->map);
    pchie_g4_model_init(m);
}

/* ---------------------------------------------------------------- load */
typedef struct loader {
    pchie_g4_model *m;
    pchie_err *err;
    uint64_t data_size;
} loader;

static bool N(loader *L, const char *k, double *out) {
    char key[160];
    snprintf(key, sizeof key, "gemma4.%s", k);
    const pchie_gguf_key *f = pchie_gguf_key_find(&L->m->gguf, key);
    if (!f || !f->has_num) {
        pchie_err_set(L->err, "missing gemma4.%s", k);
        return false;
    }
    *out = f->num;
    return true;
}
/* Sizes come from an untrusted file: each must be a whole number in a sane range. */
static bool I(loader *L, const char *k, int64_t lo, int64_t hi, int *out) {
    double v;
    if (!N(L, k, &v)) return false;
    if (!(v >= (double)lo && v <= (double)hi) || v != (double)(int64_t)v) {
        pchie_err_set(L->err, "gemma4.%s out of range", k);
        return false;
    }
    *out = (int)v;
    return true;
}
static bool positive(float v) {
    return isfinite(v) && v > 0.0f;
}
static bool T(loader *L, const char *name, pchie_qtensor *q) {
    pchie_g4_model *m = L->m;
    const pchie_gguf_tensor *t = pchie_gguf_find(&m->gguf, name);
    if (!t) {
        pchie_err_set(L->err, "missing tensor %s", name);
        return false;
    }
    if (t->n_dims == 0 || t->n_dims > 2) {
        pchie_err_set(L->err, "unsupported tensor rank %s", name);
        return false;
    }
    if (!t->size_known || t->nbytes == 0) {
        pchie_err_set(L->err, "unsupported tensor type %s", name);
        return false;
    }
    if (t->offset > L->data_size || t->nbytes > L->data_size - t->offset) {
        pchie_err_set(L->err, "tensor outside the file %s", name);
        return false;
    }
    /* Weights are read through float and uint16 pointers: every tensor must start on a 4-byte boundary. */
    if ((m->gguf.data_offset + t->offset) % 4 != 0) {
        pchie_err_set(L->err, "tensor not 4-byte aligned %s", name);
        return false;
    }
    q->data = m->map.base + m->gguf.data_offset + t->offset;
    q->type = t->type;
    q->ne0 = t->dims[0];
    q->ne1 = t->n_dims > 1 ? t->dims[1] : 1;
    return true;
}
static bool F(loader *L, const char *name, uint64_t n, const float **out) {
    pchie_qtensor q = {NULL, 0, 0, 1};
    if (!T(L, name, &q)) return false;
    if (q.type != 0 || q.ne0 * q.ne1 != n) {
        pchie_err_set(L->err, "bad f32 tensor %s", name);
        return false;
    }
    *out = (const float *)q.data;
    return true;
}
/* Every weight must have exactly the shape the config implies, and a type matvec can read. */
static bool M(loader *L, const pchie_qtensor *q, uint64_t ne0, uint64_t ne1, const char *name) {
    if (q->type != 8 && q->type != 12 && q->type != 14 && q->type != 30) {
        pchie_err_set(L->err, "unsupported weight type %s", name);
        return false;
    }
    /* The BF16 dot reads 8 elements at a time (CPU and GPU), so a BF16 row must be a multiple of 8. */
    if (q->type == 30 && q->ne0 % 8 != 0) {
        pchie_err_set(L->err, "BF16 weight row is not a multiple of 8 %s", name);
        return false;
    }
    if (q->ne0 != ne0 || q->ne1 != ne1) {
        pchie_err_set(L->err, "weight shape does not match the config %s", name);
        return false;
    }
    return true;
}

static bool load_config(loader *L) {
    pchie_g4_config *c = &L->m->cfg;
    double v;
    int vl = 0, vls = 0;
    if (!I(L, "block_count", 1, 1024, &c->n_layer) || !I(L, "embedding_length", 32, 1 << 16, &c->d_model) ||
        !I(L, "feed_forward_length", 1, 1 << 20, &c->d_ff) || !I(L, "embedding_length_per_layer_input", 1, 1 << 16, &c->d_ple) ||
        !I(L, "attention.head_count", 1, 1024, &c->n_head) || !I(L, "attention.head_count_kv", 1, 1024, &c->n_head_kv) ||
        !I(L, "attention.key_length", 2, 4096, &c->hd_global) || !I(L, "attention.key_length_swa", 2, 4096, &c->hd_swa) ||
        !I(L, "rope.dimension_count", 2, 1024, &c->n_rot_global) || !I(L, "rope.dimension_count_swa", 2, 1024, &c->n_rot_swa) ||
        !I(L, "attention.sliding_window", 1, 1 << 24, &c->window) ||
        !I(L, "attention.shared_kv_layers", 0, c->n_layer - 1, &c->shared_kv))
        return false;
    if (c->n_head % c->n_head_kv != 0) {
        pchie_err_set(L->err, "head_count is not a multiple of head_count_kv");
        return false;
    }
    /* rope() rotates n_rot dims of each head in pairs, with a 512-entry table on the stack. */
    if (c->n_rot_global % 2 || c->n_rot_global > c->hd_global || c->n_rot_swa % 2 || c->n_rot_swa > c->hd_swa) {
        pchie_err_set(L->err, "rope dimension count does not fit the head size");
        return false;
    }
    if (!N(L, "attention.layer_norm_rms_epsilon", &v)) return false;
    c->eps = (float)v;
    if (!N(L, "rope.freq_base", &v)) return false;
    c->rope_base = (float)v;
    if (!N(L, "rope.freq_base_swa", &v)) return false;
    c->rope_base_swa = (float)v;
    if (!N(L, "final_logit_softcapping", &v)) return false;
    c->softcap = (float)v;
    if (!positive(c->eps)) {
        pchie_err_set(L->err, "gemma4.attention.layer_norm_rms_epsilon must be finite and > 0");
        return false;
    }
    if (!positive(c->softcap)) {
        pchie_err_set(L->err, "gemma4.final_logit_softcapping must be finite and > 0");
        return false;
    }
    if (!positive(c->rope_base) || !positive(c->rope_base_swa)) {
        pchie_err_set(L->err, "gemma4 rope.freq_base must be finite and > 0");
        return false;
    }
    if (!I(L, "attention.value_length", 1, 4096, &vl)) return false;
    if (vl == c->hd_global && !I(L, "attention.value_length_swa", 1, 4096, &vls)) return false;
    if (vl != c->hd_global || vls != c->hd_swa) {
        pchie_err_set(L->err, "value_length != key_length is not supported");
        return false;
    }
    return true;
}

static bool load_tensors(loader *L) {
    pchie_g4_model *m = L->m;
    pchie_g4_config *c = &m->cfg;
    char nm[96];
    if (!T(L, "token_embd.weight", &m->tok_embd) || !T(L, "per_layer_token_embd.weight", &m->ple_embd) ||
        !T(L, "per_layer_model_proj.weight", &m->ple_proj))
        return false;
    /* embed() reads Q8_0 rows of both embedding tables by token id. */
    if (m->tok_embd.ne1 == 0 || m->tok_embd.ne1 > (1u << 24)) {
        pchie_err_set(L->err, "token_embd vocab size out of range");
        return false;
    }
    c->n_vocab = (int)m->tok_embd.ne1;
    {
        const uint64_t D = (uint64_t)c->d_model, V = (uint64_t)c->n_vocab, NLP = (uint64_t)c->n_layer * (uint64_t)c->d_ple;
        if (m->tok_embd.type != 8 || m->tok_embd.ne0 != D) {
            pchie_err_set(L->err, "token_embd must be Q8_0 with embedding_length columns");
            return false;
        }
        if (m->ple_embd.type != 8 || m->ple_embd.ne0 != NLP || m->ple_embd.ne1 != V) {
            pchie_err_set(L->err, "per_layer_token_embd shape does not match the config");
            return false;
        }
        if (!M(L, &m->ple_proj, D, NLP, "per_layer_model_proj.weight")) return false;
        if (pchie_g4_tok_vocab_size(&m->tok) > V) {
            pchie_err_set(L->err, "tokenizer has more tokens than token_embd has rows");
            return false;
        }
    }
    if (!F(L, "per_layer_proj_norm.weight", (uint64_t)c->d_ple, &m->ple_proj_norm) ||
        !F(L, "output_norm.weight", (uint64_t)c->d_model, &m->out_norm) ||
        !F(L, "rope_freqs.weight", (uint64_t)(c->n_rot_global / 2), &m->rope_freqs))
        return false;
    /* The rope table divides each angle by its frequency factor. */
    for (int i = 0; i < c->n_rot_global / 2; ++i) {
        float f;
        memcpy(&f, m->rope_freqs + i, sizeof f);
        if (!(isfinite(f) && f > 0.0f)) {
            pchie_err_set(L->err, "rope_freqs.weight entries must be finite and > 0");
            return false;
        }
    }
    m->layers = (pchie_g4_weights *)calloc((size_t)c->n_layer, sizeof(pchie_g4_weights));
    if (!m->layers) {
        pchie_err_set(L->err, "out of memory");
        return false;
    }
    for (int l = 0; l < c->n_layer; ++l) {
        pchie_g4_weights *W = &m->layers[l];
        W->wk.ne1 = W->wv.ne1 = 1;
        const uint64_t hd = (uint64_t)(c->is_swa[l] ? c->hd_swa : c->hd_global);
        const uint64_t D = (uint64_t)c->d_model;
#define NM(s) (snprintf(nm, sizeof nm, "blk.%d.%s", l, s), nm)
        if (!T(L, NM("attn_q.weight"), &W->wq) || !T(L, NM("attn_output.weight"), &W->wo)) return false;
        if (l < c->n_layer_kv && (!T(L, NM("attn_k.weight"), &W->wk) || !T(L, NM("attn_v.weight"), &W->wv))) return false;
        if (!T(L, NM("ffn_gate.weight"), &W->gate) || !T(L, NM("ffn_up.weight"), &W->up) ||
            !T(L, NM("ffn_down.weight"), &W->down) || !T(L, NM("inp_gate.weight"), &W->inp_gate) ||
            !T(L, NM("proj.weight"), &W->proj))
            return false;
        const float *os = NULL;
        if (!F(L, NM("attn_norm.weight"), D, &W->attn_norm) || !F(L, NM("attn_q_norm.weight"), hd, &W->q_norm)) return false;
        if (l < c->n_layer_kv && !F(L, NM("attn_k_norm.weight"), hd, &W->k_norm)) return false;
        if (!F(L, NM("post_attention_norm.weight"), D, &W->post_attn_norm) || !F(L, NM("ffn_norm.weight"), D, &W->ffn_norm) ||
            !F(L, NM("post_ffw_norm.weight"), D, &W->post_ffw_norm) || !F(L, NM("post_norm.weight"), D, &W->post_norm) ||
            !F(L, NM("layer_output_scale.weight"), 1, &os))
            return false;
        W->out_scale = os[0];
#undef NM
        char p[32];
        snprintf(p, sizeof p, "blk.%d.", l);
        if (W->wq.ne1 != (uint64_t)c->n_head * hd) {
            pchie_err_set(L->err, "attn_q shape %s", p);
            return false;
        }
        const uint64_t QD = (uint64_t)c->n_head * hd, KD = (uint64_t)c->n_head_kv * hd, FF = (uint64_t)c->d_ff,
                       P = (uint64_t)c->d_ple;
#define MM(t, a, b, s) (snprintf(nm, sizeof nm, "%s%s", p, s), M(L, t, a, b, nm))
        if (!MM(&W->wq, D, QD, "attn_q.weight") || !MM(&W->wo, QD, D, "attn_output.weight")) return false;
        if (l < c->n_layer_kv && (!MM(&W->wk, D, KD, "attn_k.weight") || !MM(&W->wv, D, KD, "attn_v.weight"))) return false;
        if (!MM(&W->gate, D, FF, "ffn_gate.weight") || !MM(&W->up, D, FF, "ffn_up.weight") ||
            !MM(&W->down, FF, D, "ffn_down.weight") || !MM(&W->inp_gate, D, P, "inp_gate.weight") ||
            !MM(&W->proj, P, D, "proj.weight"))
            return false;
#undef MM
    }
    return true;
}

bool pchie_g4_model_load(pchie_g4_model *m, const char *path, pchie_err *err) {
    pchie_g4_model_free(m);
    if (!pchie_gguf_open(&m->gguf, path, err)) return false;
    const pchie_gguf_key *arch = pchie_gguf_key_find(&m->gguf, "general.architecture");
    if (!arch || !arch->has_str || arch->str.len != 6 || memcmp(arch->str.p, "gemma4", 6) != 0) {
        pchie_err_set(err, "not gemma4");
        return false;
    }
    if (!pchie_mapped_file_open(&m->map, path, err)) return false;
    if (!pchie_g4_tok_load(&m->tok, &m->gguf, err)) return false;
    loader L = {m, err, 0};
    if (!load_config(&L)) return false;
    pchie_g4_config *c = &m->cfg;
    const pchie_gguf_key *pat = pchie_gguf_key_find(&m->gguf, "gemma4.attention.sliding_window_pattern");
    const size_t npat = (pat && pat->has_num_arr) ? pat->n_num_arr : 0;
    if ((int)npat != c->n_layer) {
        pchie_err_set(err, "sliding_window_pattern length");
        return false;
    }
    c->is_swa = (uint8_t *)calloc((size_t)c->n_layer, 1);
    c->kv_source = (int *)calloc((size_t)c->n_layer, sizeof(int));
    c->pool_slot = (int *)malloc((size_t)c->n_layer * sizeof(int));
    if (!c->is_swa || !c->kv_source || !c->pool_slot) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    for (int l = 0; l < c->n_layer; ++l) {
        c->is_swa[l] = pat->num_arr[l] != 0.0;
        c->pool_slot[l] = -1;
    }
    c->n_layer_kv = c->n_layer - c->shared_kv;
    int ns = 0, ng = 0;
    for (int l = 0; l < c->n_layer; ++l) {
        if (l < c->n_layer_kv) {
            c->kv_source[l] = l;
            c->pool_slot[l] = c->is_swa[l] ? ns++ : ng++;
            continue;
        }
        int src = -1;
        for (int j = c->n_layer_kv - 1; j >= 0; --j)
            if (c->is_swa[j] == c->is_swa[l]) {
                src = j;
                break;
            }
        if (src < 0) {
            pchie_err_set(err, "no KV source layer");
            return false;
        }
        c->kv_source[l] = src;
    }
    /* The mapping must be the file the directory was read from, and every tensor must lie inside it. */
    if (!m->map.base || m->map.size != m->gguf.file_size || m->gguf.data_offset > m->map.size) {
        pchie_err_set(err, "model file changed or is shorter than its GGUF directory");
        return false;
    }
    L.data_size = m->map.size - m->gguf.data_offset;
    return load_tensors(&L);
}

/* ---------------------------------------------------------------- KV branches */
bool pchie_g4_init_cache(pchie_g4_model *m, uint32_t max_ctx, uint32_t branches, bool keep_swa_history, pchie_err *err) {
    free_cache(m);
    m->keep_swa = keep_swa_history;
    const pchie_g4_config *c = &m->cfg;
    int ns = 0, ng = 0;
    for (int l = 0; l < c->n_layer_kv; ++l) *(c->is_swa[l] ? &ns : &ng) += 1;
    const uint32_t T16 = PCHIE_KV_PAGE_TOKENS;
    const uint32_t swa_pages = m->keep_swa ? (max_ctx + T16 - 1) / T16 : ((uint32_t)c->window + T16 - 1) / T16 + 1;
    const uint32_t glob_pages = (max_ctx + T16 - 1) / T16;
    if (!pchie_kv_pool_init(&m->pool_swa, (uint32_t)ns, (uint32_t)c->n_head_kv, (uint32_t)c->hd_swa, (swa_pages + 1) * branches + 1)) {
        pchie_err_set(err, "%s", m->pool_swa.err);
        return false;
    }
    if (!pchie_kv_pool_init(&m->pool_glob, (uint32_t)ng, (uint32_t)c->n_head_kv, (uint32_t)c->hd_global,
                            (glob_pages + 1) * branches + 1)) {
        pchie_kv_pool_free(&m->pool_swa);
        pchie_err_set(err, "%s", m->pool_glob.err);
        return false;
    }
    m->have_cache = true;
    return true;
}
pchie_g4_branch pchie_g4_new_branch(void) {
    pchie_g4_branch b;
    pchie_kv_table_init(&b.swa);
    pchie_kv_table_init(&b.glob);
    b.n_past = 0;
    return b;
}
/* The checked two-pool owner for G4 branches (the same discipline as the stack helper's fork in
 * pch_stack.c): stage both tables in a fresh branch, publish only on success, and unwind exactly
 * what was acquired when the second pool fails. out must not alias b. */
bool pchie_g4_fork(pchie_g4_model *m, const pchie_g4_branch *b, pchie_g4_branch *out, pchie_err *err) {
    pchie_g4_branch n = pchie_g4_new_branch();
    if (!pchie_kv_fork(&m->pool_swa, &b->swa, &n.swa)) {
        pchie_err_set(err, "%s", m->pool_swa.err);
        return false;
    }
    if (!pchie_kv_fork(&m->pool_glob, &b->glob, &n.glob)) {
        pchie_err_set(err, "%s", m->pool_glob.err);
        /* The C++ fork leaked the swa references here; release them instead. The release cannot
         * fail from allocation exhaustion: the fork's audit already sized this pool's audit
         * scratch for this table (C1, T1-A03), so the release's audit allocates nothing, and its
         * checks pass on a table a successful fork just produced. That claim is proven by the
         * allocation fault-injection suite (tests/test_kv_fault_injection.c), not assumed. If a
         * release ever did fail, the arrays are kept (their entries are the only record of the
         * references) rather than freed, and the failure still propagates. */
        if (pchie_kv_release(&m->pool_swa, &n.swa)) {
            pchie_kv_table_free(&n.swa);
            pchie_kv_table_free(&n.glob);
        }
        return false;
    }
    n.n_past = b->n_past;
    *out = n;
    return true;
}
bool pchie_g4_release(pchie_g4_model *m, pchie_g4_branch *b, pchie_err *err) {
    /* Preflight both tables before releasing either: a corrupt table fails the whole release with
     * nothing dropped, instead of leaving the branch half released. */
    if (!pchie_kv_table_validate(&m->pool_swa, &b->swa)) {
        pchie_err_set(err, "%s", m->pool_swa.err);
        return false;
    }
    if (!pchie_kv_table_validate(&m->pool_glob, &b->glob)) {
        pchie_err_set(err, "%s", m->pool_glob.err);
        return false;
    }
    if (!pchie_kv_release(&m->pool_swa, &b->swa)) {
        pchie_err_set(err, "%s", m->pool_swa.err);
        return false;
    }
    if (!pchie_kv_release(&m->pool_glob, &b->glob)) {
        pchie_err_set(err, "%s", m->pool_glob.err);
        return false;
    }
    b->n_past = 0;
    pchie_kv_table_free(&b->swa);
    pchie_kv_table_free(&b->glob);
    return true;
}
/* Every page covering positions [0, n_tokens) must still be present: a fork_at child is a full
 * branch at an earlier node, and pages trimmed out of the parent cannot be rebuilt here. */
static bool table_history_complete(const pchie_kv_table *t, uint32_t n_tokens) {
    const size_t need = ((size_t)n_tokens + PCHIE_KV_PAGE_TOKENS - 1) / PCHIE_KV_PAGE_TOKENS;
    if (t->n < need) return false;
    for (size_t i = 0; i < need; ++i)
        if (t->pages[i] < 0) return false;
    return true;
}
bool pchie_g4_fork_at(pchie_g4_model *m, const pchie_g4_branch *b, uint32_t n_tokens, pchie_g4_branch *out, pchie_err *err) {
    /* Bounds and history are preflighted before any reference is taken. */
    if (n_tokens > b->n_past) {
        pchie_err_set(err, "fork_at: position %u is beyond the branch's %u tokens", n_tokens, b->n_past);
        return false;
    }
    if (!table_history_complete(&b->swa, n_tokens) || !table_history_complete(&b->glob, n_tokens)) {
        pchie_err_set(err, "fork_at: history below position %u was trimmed and cannot be rebuilt", n_tokens);
        return false;
    }
    pchie_g4_branch n;
    if (!pchie_g4_fork(m, b, &n, err)) return false;
    n.n_past = n_tokens;
    if (!pchie_kv_truncate(&m->pool_swa, &n.swa, n_tokens)) {
        pchie_err_set(err, "%s", m->pool_swa.err);
        /* Fix run 2026-12-22 (review L8): the cleanup release takes no error
         * pointer here, so a release failure cannot mask the primary error. */
        pchie_g4_release(m, &n, NULL);
        return false;
    }
    if (!pchie_kv_truncate(&m->pool_glob, &n.glob, n_tokens)) {
        pchie_err_set(err, "%s", m->pool_glob.err);
        pchie_g4_release(m, &n, NULL);
        return false;
    }
    *out = n;
    return true;
}

/* ---------------------------------------------------------------- math helpers */
void pchie_g4_rmsnorm(const pchie_g4_model *m, const float *x, const float *w, float *y, int n) {
    float ss = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float p = x[i] * x[i];
        ss = ss + p;
    }
    const float mean = ss / (float)n;
    const float inv = 1.0f / pc_sqrtf(mean + m->cfg.eps);
    for (int i = 0; i < n; ++i) y[i] = w ? (x[i] * inv) * w[i] : x[i] * inv;
}
/* NeoX rotation over n_rot dims: pairs (i, i + n_rot/2), theta_i = pos * base^(-2i/n_rot) / ff[i]. */
void pchie_g4_rope_table(int n_rot, float base, const float *ff, uint32_t pos, float *c, float *s) {
    for (int i = 0; i < n_rot / 2; ++i) {
        double th = (double)pos * pc_pow((double)base, -2.0 * (double)i / (double)n_rot);
        if (ff) th /= (double)ff[i];
        c[i] = (float)pc_cos(th);
        s[i] = (float)pc_sin(th);
    }
}
static void rope(float *v, int heads, int hd, int n_rot, float base, const float *ff, uint32_t pos) {
    const int half = n_rot / 2;
    float c[512], s[512];
    pchie_g4_rope_table(n_rot, base, ff, pos, c, s);
    for (int h = 0; h < heads; ++h)
        for (int i = 0; i < half; ++i) {
            float *x = v + (size_t)h * (size_t)hd;
            const float x0 = x[i], x1 = x[i + half];
            const float a = x0 * c[i], b = x1 * s[i], d = x0 * s[i], e = x1 * c[i];
            x[i] = a - b;
            x[i + half] = d + e;
        }
}

/* ---------------------------------------------------------------- matvec */
#define MV_CH 16
typedef struct mv_job {
    const void *W;
    const void *xq;
    const float *x;
    float *y;
    int rows, n, nb, B;
    uint32_t type;
} mv_job;
static bool mv_rows(void *ctx, int c) {
    const mv_job *j = (const mv_job *)ctx;
    const int r1 = (c + 1) * MV_CH < j->rows ? (c + 1) * MV_CH : j->rows;
    for (int r = c * MV_CH; r < r1; ++r)
        for (int b = 0; b < j->B; ++b) {
            float v;
            switch (j->type) {
            case 12:
                v = pchie_dot_q4_k((const pchie_block_q4_k *)j->W + (size_t)r * j->nb,
                                   (const pchie_block_q8_k *)j->xq + (size_t)b * j->nb, j->nb);
                break;
            case 14:
                v = pchie_dot_q6_k((const pchie_block_q6_k *)j->W + (size_t)r * j->nb,
                                   (const pchie_block_q8_k *)j->xq + (size_t)b * j->nb, j->nb);
                break;
            case 8:
                v = pchie_dot_q8_0((const pchie_block_q8_0w *)j->W + (size_t)r * j->nb,
                                   (const pchie_block_q8_0 *)j->xq + (size_t)b * j->nb, j->nb);
                break;
            default:
                v = pchie_dot_bf16((const uint16_t *)j->W + (size_t)r * j->n, j->x + (size_t)b * j->n, j->n);
                break;
            }
            j->y[(size_t)b * j->rows + r] = v;
        }
    return true;
}
/* One weight matrix against B activation rows (x stride n, y stride rows). B = 1 is the C++ matvec(). */
bool pchie_g4_matvec_batch(const pchie_qtensor *w, const float *x, int B, float *y, pchie_thread_pool *pool, pchie_err *err) {
    const int n = (int)w->ne0, rows = (int)w->ne1;
    const int chunks = (rows + MV_CH - 1) / MV_CH;
    mv_job j = {w->data, NULL, x, y, rows, n, 0, B, w->type};
    void *q = NULL;
    if (w->type == 12 || w->type == 14) {
        j.nb = n / PCHIE_QK_K;
        q = malloc(sizeof(pchie_block_q8_k) * (size_t)(j.nb ? j.nb : 1) * (size_t)B);
        if (!q) goto oom;
        for (int b = 0; b < B; ++b)
            for (int k = 0; k < j.nb; ++k)
                pchie_quant_q8_k_block(x + (size_t)b * n + (size_t)k * PCHIE_QK_K, (pchie_block_q8_k *)q + (size_t)b * j.nb + k);
    } else if (w->type == 8) {
        j.nb = n / 32;
        q = malloc(sizeof(pchie_block_q8_0) * (size_t)(j.nb ? j.nb : 1) * (size_t)B);
        if (!q) goto oom;
        for (int b = 0; b < B; ++b)
            for (int k = 0; k < j.nb; ++k)
                pchie_quant_q8_0_block(x + (size_t)b * n + (size_t)k * 32, (pchie_block_q8_0 *)q + (size_t)b * j.nb + k);
    } else if (w->type != 30) {
        pchie_err_set(err, "%s: unsupported type %s", B == 1 ? "matvec" : "matvec_batch", pchie_ggml_type_name(w->type));
        return false;
    }
    j.xq = q;
    pchie_parallel_for(pool, chunks, mv_rows, &j);
    free(q);
    return true;
oom:
    pchie_err_set(err, "out of memory in matvec");
    return false;
}

/* ---------------------------------------------------------------- forward */
bool pchie_g4_begin_token(pchie_g4_model *m, pchie_g4_branch *br, pchie_err *err) {
    const uint32_t t = br->n_past;
    if (!m->keep_swa && t >= (uint32_t)m->cfg.window &&
        !pchie_kv_trim_before(&m->pool_swa, &br->swa, t - (uint32_t)m->cfg.window + 1)) {
        pchie_err_set(err, "%s", m->pool_swa.err);
        return false;
    }
    return true;
}
bool pchie_g4_embed(const pchie_g4_model *m, int32_t token, float *x, float *ple_raw, pchie_err *err) {
    const int D = m->cfg.d_model, P = m->cfg.d_ple, NL = m->cfg.n_layer;
    if (token < 0 || token >= m->cfg.n_vocab) {
        pchie_err_set(err, "embed: token id outside the vocabulary");
        return false;
    }
    pchie_dequant_q8_0_row((const pchie_block_q8_0w *)m->tok_embd.data + (size_t)token * (size_t)(D / 32), x, D);
    const float emb_scale = pc_sqrtf((float)D);
    for (int i = 0; i < D; ++i) x[i] = x[i] * emb_scale;
    pchie_dequant_q8_0_row((const pchie_block_q8_0w *)m->ple_embd.data + (size_t)token * (size_t)(NL * P / 32), ple_raw, NL * P);
    return true;
}
bool pchie_g4_ple_finish_batch(pchie_g4_model *m, const float *x, float *ple, int B, pchie_thread_pool *pool, pchie_err *err) {
    const int D = m->cfg.d_model, P = m->cfg.d_ple, NL = m->cfg.n_layer;
    float *ctx = (float *)malloc(sizeof(float) * (size_t)NL * P * B);
    if (!ctx) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    if (!pchie_g4_matvec_batch(&m->ple_proj, x, B, ctx, pool, err)) {
        free(ctx);
        return false;
    }
    const float ple_scale = pc_sqrtf((float)P);
    const float proj_scale = 1.0f / pc_sqrtf((float)D), comb = pc_sqrtf(0.5f);
    for (int s = 0; s < NL * B; ++s) {
        float *c = ctx + (size_t)s * P;
        for (int i = 0; i < P; ++i) c[i] = c[i] * proj_scale;
        pchie_g4_rmsnorm(m, c, m->ple_proj_norm, c, P);
        float *p = ple + (size_t)s * P;
        for (int i = 0; i < P; ++i) {
            const float a = p[i] * ple_scale;
            p[i] = (a + c[i]) * comb;
        }
    }
    free(ctx);
    return true;
}

typedef struct att_job {
    const pchie_g4_model *m;
    pchie_g4_branch *const *bs;
    const pchie_kv_pool *kvp;
    bool swa;
    int HQ, hd, group;
    uint32_t slot;
    size_t QS;
    const float *q;
    float *att;
    float *scores; /* B*HQ rows of stride smax */
    size_t smax;
    const char **err_at; /* per-item slot (bh); after the join, the lowest index wins */
} att_job;
static bool att_head(void *ctx, int bh) {
    att_job *J = (att_job *)ctx;
    const int b = bh / J->HQ, h = bh % J->HQ, kh = h / J->group, hd = J->hd;
    const uint32_t t = J->bs[b]->n_past;
    const pchie_kv_table *tab = J->swa ? &J->bs[b]->swa : &J->bs[b]->glob;
    const uint32_t W = (uint32_t)J->m->cfg.window;
    const uint32_t j0 = (J->swa && t + 1 > W) ? t + 1 - W : 0;
    const float *qh = &J->q[J->QS * b + (size_t)h * hd];
    float *sc = J->scores + (size_t)bh * J->smax;
    const size_t ns = (size_t)(t - j0 + 1);
    const char *e = NULL;
    float mx = -INFINITY;
    for (uint32_t j = j0; j <= t; ++j) {
        const float *kp = pchie_kv_k_read(J->kvp, tab, J->slot, j, &e);
        if (!kp) goto fail;
        const float *kj = kp + (size_t)kh * hd;
        float s = 0.0f;
        for (int i = 0; i < hd; ++i) {
            const float p = qh[i] * kj[i];
            s = s + p;
        }
        sc[j - j0] = s;
        mx = (mx < s) ? s : mx; /* std::max(mx, s) */
    }
    float den = 0.0f;
    for (size_t i = 0; i < ns; ++i) {
        sc[i] = pchie_exp_det(sc[i] - mx);
        den = den + sc[i];
    }
    float *o = &J->att[J->QS * b + (size_t)h * hd];
    for (int i = 0; i < hd; ++i) o[i] = 0.0f;
    for (uint32_t j = j0; j <= t; ++j) {
        const float *vp = pchie_kv_v_read(J->kvp, tab, J->slot, j, &e);
        if (!vp) goto fail;
        const float *vj = vp + (size_t)kh * hd;
        const float p = sc[j - j0] / den;
        for (int i = 0; i < hd; ++i) {
            const float mm = p * vj[i];
            o[i] = o[i] + mm;
        }
    }
    return true;
fail:
    J->err_at[bh] = e;
    return false;
}

bool pchie_g4_layer_batch(pchie_g4_model *m, int l, pchie_g4_branch *const *bs, int B, float *X, const float *PLE,
                          pchie_thread_pool *pool, pchie_err *err) {
    const pchie_g4_config *C = &m->cfg;
    const int D = C->d_model, P = C->d_ple, NL = C->n_layer, HQ = C->n_head, HKV = C->n_head_kv, FF = C->d_ff;
    const pchie_g4_weights *L = &m->layers[l];
    const bool swa = C->is_swa[l] != 0;
    const int hd = swa ? C->hd_swa : C->hd_global;
    const int n_rot = swa ? C->n_rot_swa : C->n_rot_global;
    const float base = swa ? C->rope_base_swa : C->rope_base;
    const float *ff = swa ? NULL : m->rope_freqs;
    pchie_kv_pool *kvp = swa ? &m->pool_swa : &m->pool_glob;
    const int src = C->kv_source[l];
    const uint32_t slot = (uint32_t)C->pool_slot[src];
    const size_t QS = (size_t)HQ * hd, KS = (size_t)HKV * hd, BD = (size_t)B * D;
    uint32_t tmax = 0;
    for (int b = 0; b < B; ++b) tmax = bs[b]->n_past > tmax ? bs[b]->n_past : tmax;
    const size_t smax = (size_t)tmax + 1;
    const size_t total = BD * 3 + (size_t)B * P + QS * B * 2 + KS * B * 2 + (size_t)B * FF * 2 + (size_t)B * HQ * smax;
    float *mem = (float *)malloc(sizeof(float) * total);
    if (!mem) {
        pchie_err_set(err, "out of memory in layer %d", l);
        return false;
    }
    float *u = mem, *tmp = u + BD, *pg2 = tmp + BD, *pg = pg2 + BD, *q = pg + (size_t)B * P, *att = q + QS * B,
          *k = att + QS * B, *v = k + KS * B, *g = v + KS * B, *up = g + (size_t)B * FF, *scores = up + (size_t)B * FF;
    memset(mem, 0, sizeof(float) * total); /* the C++ std::vector buffers start at zero */
    bool ok = false;
    if (B == 1 && l == m->cap_layer && m->cap_x && m->cap_ple) {
        memcpy(m->cap_x, X, sizeof(float) * (size_t)D);
        memcpy(m->cap_ple, PLE, sizeof(float) * (size_t)NL * (size_t)P);
    }
    /* --- attention */
    for (int b = 0; b < B; ++b) pchie_g4_rmsnorm(m, X + (size_t)b * D, L->attn_norm, &u[(size_t)b * D], D);
    if (!pchie_g4_matvec_batch(&L->wq, u, B, q, pool, err)) goto done;
    for (int b = 0; b < B; ++b) {
        float *qb = &q[QS * b];
        for (int h = 0; h < HQ; ++h) pchie_g4_rmsnorm(m, qb + (size_t)h * hd, L->q_norm, qb + (size_t)h * hd, hd);
        rope(qb, HQ, hd, n_rot, base, ff, bs[b]->n_past);
    }
    if (l < C->n_layer_kv) {
        if (!pchie_g4_matvec_batch(&L->wk, u, B, k, pool, err) || !pchie_g4_matvec_batch(&L->wv, u, B, v, pool, err)) goto done;
        for (int b = 0; b < B; ++b) {
            float *kb = &k[KS * b], *vb = &v[KS * b];
            const uint32_t t = bs[b]->n_past;
            pchie_kv_table *tab = swa ? &bs[b]->swa : &bs[b]->glob;
            for (int h = 0; h < HKV; ++h) {
                pchie_g4_rmsnorm(m, kb + (size_t)h * hd, L->k_norm, kb + (size_t)h * hd, hd);
                pchie_g4_rmsnorm(m, vb + (size_t)h * hd, NULL, vb + (size_t)h * hd, hd);
            }
            rope(kb, HKV, hd, n_rot, base, ff, t);
            float *kw = pchie_kv_k_write(kvp, tab, slot, t);
            if (!kw) {
                pchie_err_set(err, "%s", kvp->err);
                goto done;
            }
            memcpy(kw, kb, sizeof(float) * KS);
            float *vw = pchie_kv_v_write(kvp, tab, slot, t);
            if (!vw) {
                pchie_err_set(err, "%s", kvp->err);
                goto done;
            }
            memcpy(vw, vb, sizeof(float) * KS);
        }
    }
    {
        const int nh = B * HQ;
        const char **err_at = (const char **)calloc((size_t)nh, sizeof *err_at);
        if (!err_at) {
            pchie_err_set(err, "out of memory in layer %d", l);
            goto done;
        }
        att_job J = {m, bs, kvp, swa, HQ, hd, HQ / HKV, slot, QS, q, att, scores, smax, err_at};
        if (!pchie_parallel_for(pool, nh, att_head, &J)) {
            const char *je = NULL;
            for (int i = 0; i < nh; ++i)
                if (J.err_at[i]) {
                    je = J.err_at[i];
                    break;
                }
            pchie_err_set(err, "%s", je ? je : "attention failed");
            free(err_at);
            goto done;
        }
        free(err_at);
    }
    if (!pchie_g4_matvec_batch(&L->wo, att, B, tmp, pool, err)) goto done;
    for (int b = 0; b < B; ++b) {
        float *x = X + (size_t)b * D, *tb = &tmp[(size_t)b * D];
        pchie_g4_rmsnorm(m, tb, L->post_attn_norm, tb, D);
        for (int i = 0; i < D; ++i) x[i] = x[i] + tb[i];
        pchie_g4_rmsnorm(m, x, L->ffn_norm, &u[(size_t)b * D], D);
    }
    /* --- GeGLU FFN */
    if (!pchie_g4_matvec_batch(&L->gate, u, B, g, pool, err) || !pchie_g4_matvec_batch(&L->up, u, B, up, pool, err)) goto done;
    for (size_t i = 0; i < (size_t)B * FF; ++i) g[i] = pchie_gelu_tanh_det(g[i]) * up[i];
    if (!pchie_g4_matvec_batch(&L->down, g, B, tmp, pool, err)) goto done;
    for (int b = 0; b < B; ++b) {
        float *x = X + (size_t)b * D, *tb = &tmp[(size_t)b * D];
        pchie_g4_rmsnorm(m, tb, L->post_ffw_norm, tb, D);
        for (int i = 0; i < D; ++i) x[i] = x[i] + tb[i];
    }
    /* --- PLE gate */
    if (!pchie_g4_matvec_batch(&L->inp_gate, X, B, pg, pool, err)) goto done;
    for (int b = 0; b < B; ++b) {
        const float *pl = PLE + ((size_t)b * NL + (size_t)l) * P;
        float *pb = &pg[(size_t)b * P];
        for (int i = 0; i < P; ++i) pb[i] = pchie_gelu_tanh_det(pb[i]) * pl[i];
    }
    if (!pchie_g4_matvec_batch(&L->proj, pg, B, pg2, pool, err)) goto done;
    for (int b = 0; b < B; ++b) {
        float *x = X + (size_t)b * D, *p2 = &pg2[(size_t)b * D];
        pchie_g4_rmsnorm(m, p2, L->post_norm, p2, D);
        for (int i = 0; i < D; ++i) x[i] = (x[i] + p2[i]) * L->out_scale;
    }
    ok = true;
done:
    free(mem);
    return ok;
}
bool pchie_g4_layer(pchie_g4_model *m, int l, pchie_g4_branch *br, float *x, const float *ple, pchie_thread_pool *pool,
                    pchie_err *err) {
    pchie_g4_branch *bs[1] = {br};
    return pchie_g4_layer_batch(m, l, bs, 1, x, ple, pool, err);
}

static pchie_qtensor *slot_of(pchie_g4_weights *L, int s) {
    switch (s) {
    case PCHIE_G4_SLOT_Q: return &L->wq;
    case PCHIE_G4_SLOT_K: return &L->wk;
    case PCHIE_G4_SLOT_V: return &L->wv;
    case PCHIE_G4_SLOT_O: return &L->wo;
    case PCHIE_G4_SLOT_GATE: return &L->gate;
    case PCHIE_G4_SLOT_UP: return &L->up;
    case PCHIE_G4_SLOT_DOWN: return &L->down;
    case PCHIE_G4_SLOT_INP_GATE: return &L->inp_gate;
    case PCHIE_G4_SLOT_PROJ: return &L->proj;
    default: return NULL;
    }
}
bool pchie_g4_linear(const pchie_g4_model *m, int l, int s, pchie_qtensor *out) {
    if (l < 0 || l >= m->cfg.n_layer) return false;
    const pchie_qtensor *q = slot_of(&m->layers[l], s);
    if (q == NULL || q->data == NULL) return false; /* e.g. K and V of a layer that shares its KV */
    *out = *q;
    return true;
}
bool pchie_g4_set_linear(pchie_g4_model *m, int l, int s, const pchie_qtensor *t, pchie_err *err) {
    if (l < 0 || l >= m->cfg.n_layer) {
        pchie_err_set(err, "layer out of range");
        return false;
    }
    pchie_qtensor *q = slot_of(&m->layers[l], s);
    if (q == NULL || q->data == NULL) {
        pchie_err_set(err, "this layer has no such weight");
        return false;
    }
    if (t->data == NULL) {
        pchie_err_set(err, "no data");
        return false;
    }
    if (t->type != 8 && t->type != 12 && t->type != 14 && t->type != 30) {
        pchie_err_set(err, "unsupported weight type");
        return false;
    }
    if (t->type == 30 && t->ne0 % 8 != 0) {
        pchie_err_set(err, "BF16 weight row is not a multiple of 8");
        return false;
    }
    if (t->ne0 != q->ne0 || t->ne1 != q->ne1) {
        pchie_err_set(err, "shape differs from the loaded weight");
        return false;
    }
    if ((uintptr_t)t->data % 4 != 0) {
        pchie_err_set(err, "weight data not 4-byte aligned");
        return false;
    }
    *q = *t;
    return true;
}
void pchie_g4_set_capture(pchie_g4_model *m, int l, float *x, float *ple) {
    m->cap_layer = l;
    m->cap_x = x;
    m->cap_ple = ple;
}

bool pchie_g4_head_batch(pchie_g4_model *m, const float *X, int B, float *logits, pchie_thread_pool *pool, pchie_err *err) {
    const int D = m->cfg.d_model, V = m->cfg.n_vocab;
    float *u = (float *)malloc(sizeof(float) * ((size_t)D * B + (size_t)V * B));
    if (!u) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    float *y = u + (size_t)D * B;
    for (int b = 0; b < B; ++b) pchie_g4_rmsnorm(m, X + (size_t)b * D, m->out_norm, &u[(size_t)b * D], D);
    if (!pchie_g4_matvec_batch(&m->tok_embd, u, B, y, pool, err)) {
        free(u);
        return false;
    }
    const float cap = m->cfg.softcap, icap = 1.0f / m->cfg.softcap;
    for (size_t i = 0; i < (size_t)V * B; ++i) logits[i] = cap * pchie_tanh_det(y[i] * icap);
    free(u);
    return true;
}

bool pchie_g4_forward_batch(pchie_g4_model *m, pchie_g4_branch *const *bs, const int32_t *toks, int B, float *logits,
                            pchie_thread_pool *pool, pchie_err *err) {
    const int D = m->cfg.d_model, NP = m->cfg.n_layer * m->cfg.d_ple;
    float *x = (float *)calloc((size_t)D * B + (size_t)NP * B, sizeof(float));
    if (!x) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    float *ple = x + (size_t)D * B;
    bool ok = false;
    for (int b = 0; b < B; ++b)
        if (!pchie_g4_begin_token(m, bs[b], err) || !pchie_g4_embed(m, toks[b], &x[(size_t)b * D], &ple[(size_t)b * NP], err))
            goto done;
    if (!pchie_g4_ple_finish_batch(m, x, ple, B, pool, err)) goto done;
    for (int l = 0; l < m->cfg.n_layer; ++l)
        if (!pchie_g4_layer_batch(m, l, bs, B, x, ple, pool, err)) goto done;
    for (int b = 0; b < B; ++b) bs[b]->n_past++;
    ok = pchie_g4_head_batch(m, x, B, logits, pool, err);
done:
    free(x);
    return ok;
}
bool pchie_g4_forward(pchie_g4_model *m, pchie_g4_branch *br, int32_t token, float *logits, pchie_thread_pool *pool,
                      pchie_err *err) {
    pchie_g4_branch *bs[1] = {br};
    return pchie_g4_forward_batch(m, bs, &token, 1, logits, pool, err);
}
