/* Bolt PCHIE (C port) - the runtime backend switch: "c" (the CPU forward pass) or "cuda".
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/g4_cuda_ops.h"
#include "pchie_c/gemma4.h"
#include <string.h>

bool pchie_g4_cuda_open(pchie_g4_backend *b, pchie_g4_model *m, const pchie_g4_backend_options *o, pchie_err *err);

static bool c_forward(pchie_g4_backend *b, pchie_g4_branch *const *bs, const int32_t *toks, int B, float *logits,
                      pchie_thread_pool *pool, pchie_err *err) {
    return pchie_g4_forward_batch(b->m, bs, toks, B, logits, pool, err);
}
static int c_gpu_layers(const pchie_g4_backend *b) {
    (void)b;
    return 0;
}
static size_t c_device_bytes(const pchie_g4_backend *b) {
    (void)b;
    return 0;
}
static void c_destroy(pchie_g4_backend *b) {
    (void)b;
}
static const pchie_g4_backend_ops k_c_ops = {"c", c_forward, c_gpu_layers, c_device_bytes, c_destroy};

void pchie_g4_backend_options_default(pchie_g4_backend_options *o) {
    o->gpu_layers = -1;
    o->reserve_mb = 512;
    o->gpu_head = false;
    o->max_batch = 1;
}
bool pchie_g4_cuda_built(void) {
    return pchie_cu_built() != 0;
}
bool pchie_g4_backend_open(pchie_g4_backend *b, const char *name, pchie_g4_model *m, const pchie_g4_backend_options *o,
                           pchie_err *err) {
    memset(b, 0, sizeof *b);
    b->m = m;
    if (strcmp(name, "c") == 0) {
        b->ops = &k_c_ops;
        return true;
    }
    if (strcmp(name, "cuda") == 0) return pchie_g4_cuda_open(b, m, o, err);
    pchie_err_set(err, "unknown backend '%s' (c or cuda)", name);
    return false;
}
void pchie_g4_backend_close(pchie_g4_backend *b) {
    if (b->ops) b->ops->destroy(b);
    memset(b, 0, sizeof *b);
}
bool pchie_g4_backend_forward(pchie_g4_backend *b, pchie_g4_branch *br, int32_t token, float *logits, pchie_thread_pool *pool,
                              pchie_err *err) {
    pchie_g4_branch *bs[1] = {br};
    return b->ops->forward_batch(b, bs, &token, 1, logits, pool, err);
}
