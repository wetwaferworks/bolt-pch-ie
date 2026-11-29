/* Bolt PCHIE (C port) - the model behind the search: port of NemotronModel (wraps the Gemma4 runtime) and
 * ModelPath.h (PCHIE_MODEL / PCHIE_MODELS). Forward runs on a pool the caller sizes (1 = the C++
 * SerialJobDispatcher); every pool size gives the same logits. logits/hidden hold the last forward.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_NEMO_MODEL_H
#define PCHIE_C_NEMO_MODEL_H
#include "pchie_c/gemma4.h"
#include "pchie_c/thread_pool.h"

#define PCHIE_DEFAULT_GGUF_NAME "Nemotron-3.5-Bolt-E4B-Q4_K_M.gguf"

/* resolve_model_path: false with the C++ message in err. out gets the path as given (not canonicalized). */
bool pchie_resolve_model_path(char *out, size_t cap, pchie_err *err);

typedef struct {
    pchie_g4_model g;
    pchie_thread_pool *pool;
    pchie_thread_pool *ext; /* set_dispatcher: borrowed, NULL = the model's own pool */
    float *logits, *hidden, *residual, *ple;
    size_t n_logits, n_hidden;
    uint8_t weights_sha256[32];
    bool loaded;
} pchie_nemo_model;

void pchie_nemo_init(pchie_nemo_model *m);
void pchie_nemo_free(pchie_nemo_model *m);
/* threads: forward pool size (1..). */
bool pchie_nemo_load(pchie_nemo_model *m, const char *path, int threads, pchie_err *err);
bool pchie_nemo_tokenize(const pchie_nemo_model *m, const char *text, pchie_ids *out);        /* honors add_bos */
bool pchie_nemo_tokenize_no_bos(const pchie_nemo_model *m, const char *text, pchie_ids *out); /* specials parsed */
bool pchie_nemo_tokenize_untrusted(const pchie_nemo_model *m, const char *text, pchie_ids *out);
bool pchie_nemo_init_cache(pchie_nemo_model *m, uint32_t max_ctx, uint32_t branches, pchie_err *err);
bool pchie_nemo_fork(pchie_nemo_model *m, const pchie_g4_branch *b, pchie_g4_branch *out, pchie_err *err);
bool pchie_nemo_release(pchie_nemo_model *m, pchie_g4_branch *b, pchie_err *err);
bool pchie_nemo_forward(pchie_nemo_model *m, pchie_g4_branch *b, int32_t token, pchie_err *err);
/* NemotronModel::set_dispatcher: the forward runs on d (borrowed; NULL restores the model's own pool). Results do
 * not depend on the worker count (fixed per-output ranges). */
void pchie_nemo_set_dispatcher(pchie_nemo_model *m, pchie_thread_pool *d);
int pchie_nemo_dispatcher_size(const pchie_nemo_model *m);
/* JoinJobDispatcher(workers): NULL for workers <= 0 or > 16 (the C++ throws). Free with pchie_thread_pool_free. */
#define PCHIE_JOIN_MAX_WORKERS 16
pchie_thread_pool *pchie_join_dispatcher_new(int workers);
#endif
