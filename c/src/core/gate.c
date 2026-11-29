/* Bolt PCHIE (C port) - reject-set gates (see pchie_c/gate.h). Original implementation: Cortana. */
#include "pchie_c/gate.h"
#include "pchie_c/gguf.h"
#include <stdlib.h>

const int32_t pchie_default_strict_standin_reject_ids[PCHIE_DEFAULT_REJECT_COUNT] = {0, 2, 3, 4, 46, 48, 50, 100, 105, 818, 63411, 63937};

static int i32_cmp(const void *a, const void *b) {
    const int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return x < y ? -1 : (x > y);
}
bool pchie_reject_gate_init(pchie_reject_gate *g, const int32_t *ids, size_t n) {
    g->n_reject = 0;
    g->reject_ids = NULL;
    if (n > SIZE_MAX / sizeof(int32_t)) return false;
    g->reject_ids = (int32_t *)malloc((n ? n : 1) * sizeof(int32_t));
    atomic_init(&g->reject_count, 0);
    atomic_init(&g->last_reject_token, -1);
    if (!g->reject_ids) return false;
    for (size_t i = 0; i < n; ++i) if (ids[i] >= 0) g->reject_ids[g->n_reject++] = ids[i];
    qsort(g->reject_ids, g->n_reject, sizeof(int32_t), i32_cmp);
    size_t k = 0;
    for (size_t i = 0; i < g->n_reject; ++i)
        if (k == 0 || g->reject_ids[k - 1] != g->reject_ids[i]) g->reject_ids[k++] = g->reject_ids[i];
    g->n_reject = k;
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < k; ++i) h = pchie_hash_mix64(h, (uint64_t)(uint32_t)g->reject_ids[i]);
    g->reject_set_hash = h ? h : 1ull;
    return true;
}
bool pchie_reject_gate_init_default(pchie_reject_gate *g) {
    return pchie_reject_gate_init(g, pchie_default_strict_standin_reject_ids, PCHIE_DEFAULT_REJECT_COUNT);
}
void pchie_reject_gate_free(pchie_reject_gate *g) { free(g->reject_ids); g->reject_ids = NULL; g->n_reject = 0; }
bool pchie_reject_gate_has(const pchie_reject_gate *g, int32_t t) {
    return g->n_reject && bsearch(&t, g->reject_ids, g->n_reject, sizeof(int32_t), i32_cmp) != NULL;
}
bool pchie_reject_gate_pass(pchie_reject_gate *g, const int32_t *path, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (pchie_reject_gate_has(g, path[i])) {
            atomic_fetch_add_explicit(&g->reject_count, 1, memory_order_relaxed);
            atomic_store_explicit(&g->last_reject_token, path[i], memory_order_relaxed);
            return false;
        }
    }
    return true;
}
uint64_t pchie_reject_gate_count(const pchie_reject_gate *g) {
    return atomic_load_explicit((atomic_uint_least64_t *)&g->reject_count, memory_order_relaxed);
}
int32_t pchie_reject_gate_last_token(const pchie_reject_gate *g) {
    return atomic_load_explicit((atomic_int_least32_t *)&g->last_reject_token, memory_order_relaxed);
}
bool pchie_reject_gate_is_bypass(const pchie_reject_gate *g) { return g->n_reject == 0; }
