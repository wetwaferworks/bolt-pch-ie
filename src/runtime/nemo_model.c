/* Bolt PCHIE (C port) - NemotronModel and ModelPath. See include/pchie_c/nemo_model.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/nemo_model.h"

#include "pchie_c/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

bool pchie_resolve_model_path(char *out, size_t cap, pchie_err *err) {
    const char *file = getenv("PCHIE_MODEL"), *dir = getenv("PCHIE_MODELS");
    int n;
    if (file && file[0]) n = snprintf(out, cap, "%s", file);
    else if (dir && dir[0]) {
        const size_t L = strlen(dir);
        const bool sep = dir[L - 1] == '/' || dir[L - 1] == '\\';
#ifdef _WIN32
        n = snprintf(out, cap, "%s%s%s", dir, sep ? "" : "\\", PCHIE_DEFAULT_GGUF_NAME);
#else
        n = snprintf(out, cap, "%s%s%s", dir, sep ? "" : "/", PCHIE_DEFAULT_GGUF_NAME);
#endif
    } else {
        pchie_err_set(err, "Set PCHIE_MODEL to your GGUF weights, or set PCHIE_MODELS to the directory that holds "
                           "Nemotron-3.5-Bolt-E4B-Q4_K_M.gguf.");
        if (cap) out[0] = 0;
        return false;
    }
    struct stat st;
    if (n < 0 || (size_t)n >= cap || stat(out, &st) != 0 || !S_ISREG(st.st_mode)) {
        pchie_err_set(err, "Model file not found: %s. Set PCHIE_MODEL or PCHIE_MODELS to a valid path.", out);
        if (cap) out[0] = 0;
        return false;
    }
    return true;
}

void pchie_nemo_init(pchie_nemo_model *m) {
    memset(m, 0, sizeof *m);
    pchie_g4_model_init(&m->g);
}
void pchie_nemo_free(pchie_nemo_model *m) {
    pchie_g4_model_free(&m->g);
    if (m->pool) pchie_thread_pool_free(m->pool);
    free(m->logits);
    free(m->hidden);
    free(m->residual);
    free(m->ple);
    memset(m, 0, sizeof *m);
}

static bool sha256_file(const char *path, uint8_t out[32], pchie_err *err) {
    FILE *f = fopen(path, "rb");
    if (!f) { pchie_err_set(err, "cannot open %s", path); return false; }
    pchie_sha256_ctx s;
    pchie_sha256_init(&s);
    static unsigned char buf[1 << 16];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) pchie_sha256_update(&s, buf, n);
    const bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) { pchie_err_set(err, "read error %s", path); return false; }
    pchie_sha256_final(&s, out);
    return true;
}

bool pchie_nemo_load(pchie_nemo_model *m, const char *path, int threads, pchie_err *err) {
    if (!pchie_g4_model_load(&m->g, path, err)) return false;
    if (!sha256_file(path, m->weights_sha256, err)) {
        if (!err->msg[0]) pchie_err_set(err, "weights SHA-256 failed");
        return false;
    }
    const pchie_g4_config *c = &m->g.cfg;
    m->n_logits = (size_t)c->n_vocab;
    m->n_hidden = (size_t)c->d_model;
    m->pool = pchie_thread_pool_new(threads < 1 ? 1 : threads);
    m->hidden = calloc(m->n_hidden, sizeof(float));
    m->residual = calloc(m->n_hidden, sizeof(float));
    m->ple = calloc((size_t)c->n_layer * (size_t)c->d_ple + 1, sizeof(float));
    m->logits = calloc(m->n_logits, sizeof(float));
    if (!m->pool || !m->hidden || !m->residual || !m->ple || !m->logits) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    m->n_logits = 0; /* the C++ logits() is empty until the first forward */
    m->loaded = true;
    return true;
}
bool pchie_nemo_tokenize(const pchie_nemo_model *m, const char *text, pchie_ids *out) {
    return pchie_g4_tok_encode_with_bos(&m->g.tok, text, strlen(text), out);
}
bool pchie_nemo_tokenize_no_bos(const pchie_nemo_model *m, const char *text, pchie_ids *out) {
    return pchie_g4_tok_encode(&m->g.tok, text, strlen(text), true, out);
}
bool pchie_nemo_tokenize_untrusted(const pchie_nemo_model *m, const char *text, pchie_ids *out) {
    return pchie_g4_tok_encode(&m->g.tok, text, strlen(text), false, out);
}
bool pchie_nemo_init_cache(pchie_nemo_model *m, uint32_t max_ctx, uint32_t branches, pchie_err *err) {
    return pchie_g4_init_cache(&m->g, max_ctx, branches, false, err);
}
bool pchie_nemo_fork(pchie_nemo_model *m, const pchie_g4_branch *b, pchie_g4_branch *out, pchie_err *err) {
    return pchie_g4_fork(&m->g, b, out, err);
}
bool pchie_nemo_release(pchie_nemo_model *m, pchie_g4_branch *b, pchie_err *err) {
    return pchie_g4_release(&m->g, b, err);
}
bool pchie_nemo_forward(pchie_nemo_model *m, pchie_g4_branch *b, int32_t token, pchie_err *err) {
    const pchie_g4_config *c = &m->g.cfg;
    const int D = c->d_model, NP = c->n_layer * c->d_ple;
    pchie_thread_pool *pool = m->ext ? m->ext : m->pool; /* set_dispatcher routes the forward's workers */
    memset(m->residual, 0, sizeof(float) * (size_t)D);
    memset(m->ple, 0, sizeof(float) * (size_t)NP);
    if (!pchie_g4_begin_token(&m->g, b, err) || !pchie_g4_embed(&m->g, token, m->residual, m->ple, err) ||
        !pchie_g4_ple_finish_batch(&m->g, m->residual, m->ple, 1, pool, err))
        return false;
    for (int l = 0; l < c->n_layer; ++l)
        if (!pchie_g4_layer(&m->g, l, b, m->residual, m->ple, pool, err)) return false;
    b->n_past++;
    pchie_g4_rmsnorm(&m->g, m->residual, m->g.out_norm, m->hidden, D);
    if (!pchie_g4_head_batch(&m->g, m->residual, 1, m->logits, pool, err)) return false;
    m->n_logits = (size_t)c->n_vocab;
    return true;
}

void pchie_nemo_set_dispatcher(pchie_nemo_model *m, pchie_thread_pool *d) { m->ext = d; }
int pchie_nemo_dispatcher_size(const pchie_nemo_model *m) {
    return m->ext ? pchie_thread_pool_size(m->ext) : (m->pool ? pchie_thread_pool_size(m->pool) : 1);
}
pchie_thread_pool *pchie_join_dispatcher_new(int workers) {
    if (workers <= 0 || workers > PCHIE_JOIN_MAX_WORKERS) return NULL; /* the C++ constructor throws invalid_argument */
    return pchie_thread_pool_new(workers);
}
