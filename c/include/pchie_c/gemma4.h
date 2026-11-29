/* Bolt PCHIE (C port) - Gemma 4 (E4B) forward pass, tokenizer and model loader.
 * Port of include/pchie/pchie_gemma4.h and src/pchie_gemma4.cpp (Archie's gemma4 layer specification,
 * checked against the GGUF metadata). Same math, same order, same bits as the C++ CPU path.
 *
 * C++ -> C: classes become structs with functions; std::vector buffers become malloc'd arrays;
 * exceptions become a false return with the same message in pchie_err; logits are one contiguous
 * B x n_vocab float array instead of B std::vector<float>.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_GEMMA4_H
#define PCHIE_C_GEMMA4_H
#include "pchie_c/gguf.h"
#include "pchie_c/kv_pool.h"
#include "pchie_c/thread_pool.h"

/* Read-only memory map of the model file. */
typedef struct pchie_mapped_file {
    const uint8_t *base;
    uint64_t size;
    void *fh, *mh;
    int fd;
} pchie_mapped_file;
void pchie_mapped_file_init(pchie_mapped_file *f);
bool pchie_mapped_file_open(pchie_mapped_file *f, const char *path, pchie_err *err);
void pchie_mapped_file_close(pchie_mapped_file *f);

typedef struct pchie_qtensor {
    const void *data;
    uint32_t type;
    uint64_t ne0, ne1; /* ne0 = input length (contiguous), ne1 = rows */
} pchie_qtensor;

typedef struct pchie_g4_config {
    int n_layer, d_model, d_ff, d_ple, n_vocab;
    int n_head, n_head_kv, hd_global, hd_swa, n_rot_global, n_rot_swa;
    int window, shared_kv, n_layer_kv;
    float eps, rope_base, rope_base_swa, softcap;
    uint8_t *is_swa;
    int *kv_source; /* layer that owns the KV a layer reads */
    int *pool_slot; /* owned layer -> slot inside its pool (-1 if shared) */
} pchie_g4_config;

typedef struct pchie_g4_weights {
    pchie_qtensor wq, wk, wv, wo, gate, up, down, inp_gate, proj;
    const float *attn_norm, *q_norm, *k_norm, *post_attn_norm, *ffn_norm, *post_ffw_norm, *post_norm;
    float out_scale;
} pchie_g4_weights;

/* ---- tokenizer */
typedef struct pchie_strmap_slot {
    const char *p;
    size_t len;
    int32_t val;
    bool used;
} pchie_strmap_slot;
typedef struct pchie_strmap { /* the C++ unordered_map<string, int32_t> (emplace keeps the first) */
    pchie_strmap_slot *slots;
    size_t cap, n;
} pchie_strmap;

typedef struct pchie_g4_tokenizer {
    pchie_bytes *tokens; /* borrowed from the GGUF metadata */
    size_t n_tokens;
    pchie_strmap index, merge_rank;
    pchie_bytes *specials; /* longest first, borrowed */
    size_t n_specials;
    uint8_t *special_mask; /* per id, 1 = special (observation contract) */
    int32_t bos, eos;
    bool add_bos; /* GGUF tokenizer.ggml.add_bos_token (absent => false) */
} pchie_g4_tokenizer;

typedef struct pchie_ids { /* a growable int32 list (std::vector<int32_t>) */
    int32_t *v;
    size_t n, cap;
    bool oom;
} pchie_ids;
void pchie_ids_init(pchie_ids *ids);
void pchie_ids_free(pchie_ids *ids);
bool pchie_ids_push(pchie_ids *ids, int32_t v);

void pchie_g4_tok_init(pchie_g4_tokenizer *t);
void pchie_g4_tok_free(pchie_g4_tokenizer *t);
bool pchie_g4_tok_load(pchie_g4_tokenizer *t, const pchie_gguf *g, pchie_err *err);
/* parse_special=true (TRUSTED harness framing only): control tokens like <|turn> are matched literally.
 * parse_special=false (observation contract): no special is matched and any BPE piece whose id is special
 * is split to byte-fallback tokens. Appends to out; false only when memory runs out. */
bool pchie_g4_tok_encode(const pchie_g4_tokenizer *t, const char *text, size_t len, bool parse_special, pchie_ids *out);
/* BOS policy: encode() then, iff add_bos, exactly one bos at the front (never doubled; any later bos dropped). */
bool pchie_g4_tok_encode_with_bos(const pchie_g4_tokenizer *t, const char *text, size_t len, pchie_ids *out);
bool pchie_g4_tok_is_special(const pchie_g4_tokenizer *t, int32_t id);
size_t pchie_g4_tok_special_count(const pchie_g4_tokenizer *t);
size_t pchie_g4_tok_vocab_size(const pchie_g4_tokenizer *t);
/* raw vocab string ("" if out of range) */
pchie_bytes pchie_g4_tok_token_text(const pchie_g4_tokenizer *t, int32_t id);
/* Decoded bytes of one id into out (appended). */
bool pchie_g4_tok_decode(const pchie_g4_tokenizer *t, int32_t id, pchie_buf *out);
int32_t pchie_g4_tok_id_of(const pchie_g4_tokenizer *t, const char *tok, size_t len);

/* ---- model */
typedef struct pchie_g4_branch { /* one node's sequence state */
    pchie_kv_table swa, glob;
    uint32_t n_past;
} pchie_g4_branch;

typedef enum pchie_g4_linear_slot {
    PCHIE_G4_SLOT_Q = 0, PCHIE_G4_SLOT_K, PCHIE_G4_SLOT_V, PCHIE_G4_SLOT_O, PCHIE_G4_SLOT_GATE, PCHIE_G4_SLOT_UP,
    PCHIE_G4_SLOT_DOWN, PCHIE_G4_SLOT_INP_GATE, PCHIE_G4_SLOT_PROJ
} pchie_g4_linear_slot;

typedef struct pchie_g4_model {
    pchie_mapped_file map;
    pchie_gguf gguf;
    pchie_g4_config cfg;
    pchie_g4_tokenizer tok;
    pchie_g4_weights *layers;
    pchie_qtensor tok_embd, ple_embd, ple_proj;
    const float *ple_proj_norm, *out_norm, *rope_freqs;
    pchie_kv_pool pool_swa, pool_glob;
    bool have_cache, keep_swa;
    int cap_layer;
    float *cap_x, *cap_ple;
} pchie_g4_model;

void pchie_g4_model_init(pchie_g4_model *m);
void pchie_g4_model_free(pchie_g4_model *m);
bool pchie_g4_model_load(pchie_g4_model *m, const char *path, pchie_err *err);
/* Make the KV pools (max_ctx tokens per branch, branches concurrent branches). keep_swa_history keeps
 * sliding-window pages past the window (results unchanged) so a branch can be re-forked earlier. */
bool pchie_g4_init_cache(pchie_g4_model *m, uint32_t max_ctx, uint32_t branches, bool keep_swa_history, pchie_err *err);
pchie_g4_branch pchie_g4_new_branch(void);
bool pchie_g4_fork(pchie_g4_model *m, const pchie_g4_branch *b, pchie_g4_branch *out, pchie_err *err);
bool pchie_g4_release(pchie_g4_model *m, pchie_g4_branch *b, pchie_err *err); /* also frees the tables */
/* New branch sharing b's KV pages (CoW) for positions < n_tokens; continues at n_tokens. */
bool pchie_g4_fork_at(pchie_g4_model *m, const pchie_g4_branch *b, uint32_t n_tokens, pchie_g4_branch *out, pchie_err *err);
/* Run one token at position b->n_past; logits gets n_vocab soft-capped floats. */
bool pchie_g4_forward(pchie_g4_model *m, pchie_g4_branch *b, int32_t token, float *logits, pchie_thread_pool *pool, pchie_err *err);
/* B branches at once: logits is B x n_vocab. Same bits per branch as B = 1. */
bool pchie_g4_forward_batch(pchie_g4_model *m, pchie_g4_branch *const *bs, const int32_t *toks, int B, float *logits,
                            pchie_thread_pool *pool, pchie_err *err);

/* --- pieces of forward, shared with the CUDA backend (same math, same order) */
bool pchie_g4_begin_token(pchie_g4_model *m, pchie_g4_branch *b, pchie_err *err); /* slide the window */
bool pchie_g4_embed(const pchie_g4_model *m, int32_t token, float *x, float *ple_raw, pchie_err *err);
bool pchie_g4_ple_finish_batch(pchie_g4_model *m, const float *x, float *ple, int B, pchie_thread_pool *pool, pchie_err *err);
bool pchie_g4_layer_batch(pchie_g4_model *m, int l, pchie_g4_branch *const *bs, int B, float *x, const float *ple,
                          pchie_thread_pool *pool, pchie_err *err);
bool pchie_g4_layer(pchie_g4_model *m, int l, pchie_g4_branch *b, float *x, const float *ple, pchie_thread_pool *pool,
                    pchie_err *err);
bool pchie_g4_head_batch(pchie_g4_model *m, const float *x, int B, float *logits, pchie_thread_pool *pool, pchie_err *err);
bool pchie_g4_matvec_batch(const pchie_qtensor *w, const float *x, int B, float *y, pchie_thread_pool *pool, pchie_err *err);
void pchie_g4_rope_table(int n_rot, float base, const float *ff, uint32_t pos, float *c, float *s);
void pchie_g4_rmsnorm(const pchie_g4_model *m, const float *x, const float *w, float *y, int n);

/* --- for the hemispheres: weight slots and a residual capture */
bool pchie_g4_set_linear(pchie_g4_model *m, int l, int slot, const pchie_qtensor *t, pchie_err *err);
bool pchie_g4_linear(const pchie_g4_model *m, int l, int slot, pchie_qtensor *out);
/* Copy the residual (d_model floats) and the per-layer inputs (n_layer * d_ple) as they enter layer l on
 * single-branch steps. l < 0 or a NULL pointer turns it off. */
void pchie_g4_set_capture(pchie_g4_model *m, int l, float *x, float *ple);

/* ---- runtime backends: the C CPU path, or the optional CUDA path (prefix of layers on the GPU) */
typedef struct pchie_g4_backend pchie_g4_backend;
typedef struct pchie_g4_backend_ops {
    const char *name;
    bool (*forward_batch)(pchie_g4_backend *b, pchie_g4_branch *const *bs, const int32_t *toks, int B, float *logits,
                          pchie_thread_pool *pool, pchie_err *err);
    int (*gpu_layers)(const pchie_g4_backend *b);
    size_t (*device_bytes)(const pchie_g4_backend *b);
    void (*destroy)(pchie_g4_backend *b);
} pchie_g4_backend_ops;
struct pchie_g4_backend {
    const pchie_g4_backend_ops *ops;
    pchie_g4_model *m;
    void *impl;
};
typedef struct pchie_g4_backend_options {
    int gpu_layers;     /* -1 = as many as fit (CUDA) */
    size_t reserve_mb;  /* VRAM left free (CUDA) */
    bool gpu_head;      /* LM head on the GPU (CUDA) */
    int max_batch;      /* largest B (CUDA scratch) */
} pchie_g4_backend_options;
void pchie_g4_backend_options_default(pchie_g4_backend_options *o);
/* name "c" or "cuda". "cuda" fails with a clear message in a build made without CUDA=1, or with no device. */
bool pchie_g4_backend_open(pchie_g4_backend *b, const char *name, pchie_g4_model *m, const pchie_g4_backend_options *o,
                           pchie_err *err);
void pchie_g4_backend_close(pchie_g4_backend *b);
bool pchie_g4_backend_forward(pchie_g4_backend *b, pchie_g4_branch *br, int32_t token, float *logits,
                              pchie_thread_pool *pool, pchie_err *err);
/* True when this build carries the CUDA backend. */
bool pchie_g4_cuda_built(void);

#endif
