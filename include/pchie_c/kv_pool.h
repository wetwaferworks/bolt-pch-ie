/* Bolt PCHIE (C port) - split copy-on-write paged KV pools for Gemma 4. Port of pchie_kv_pools.h/.cpp.
 *
 * A page holds 16 tokens of K and V (fp32) for every layer in its pool, so one page table per branch per
 * pool is enough. Forking shares pages (ref count + 1); the first write into a shared page copies it (CoW).
 * The C++ exceptions become false/NULL returns with the same message in pool->err; a failed call leaves
 * the pool exactly as the C++ throw left it.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_KV_POOL_H
#define PCHIE_C_KV_POOL_H
#include "pchie_c/common.h"

#define PCHIE_KV_PAGE_TOKENS 16u

typedef struct pchie_kv_table { /* one branch's view of the pool */
    int32_t *pages;             /* logical page -> physical page (-1 = released) */
    size_t n, cap;
} pchie_kv_table;

/* Called after a CoW copy (src page -> dst page) so a mirror arena (GPU) can copy too. Returning false
 * undoes the copy and fails the write (the C++ hook threw). */
typedef bool (*pchie_kv_copy_hook)(void *ctx, int32_t src, int32_t dst);

typedef struct pchie_kv_pool {
    uint32_t layers, heads, dim, max_pages;
    size_t page_floats;
    float *arena;
    uint32_t *refs;
    int32_t *free_list; /* descending; the last entry is the lowest id */
    uint32_t n_free;
    uint64_t cow_copies, overwrite_violations;
    pchie_kv_copy_hook on_copy;
    void *on_copy_ctx;
    const char *err; /* static text of the last failure */
} pchie_kv_pool;

bool pchie_kv_pool_init(pchie_kv_pool *p, uint32_t layers, uint32_t kv_heads, uint32_t head_dim, uint32_t max_pages);
void pchie_kv_pool_free(pchie_kv_pool *p);

void pchie_kv_table_init(pchie_kv_table *t);
void pchie_kv_table_free(pchie_kv_table *t); /* frees the array only (no page references) */
/* A plain copy of the table, no references taken (the C++ read-only Branch copy). */
bool pchie_kv_table_copy(pchie_kv_table *dst, const pchie_kv_table *src);

bool pchie_kv_fork(pchie_kv_pool *p, const pchie_kv_table *parent, pchie_kv_table *out); /* share every live page */
bool pchie_kv_release(pchie_kv_pool *p, pchie_kv_table *t);
/* Pointers for writing token pos of layer (CoW on first write to a shared page). NULL on failure. */
float *pchie_kv_k_write(pchie_kv_pool *p, pchie_kv_table *t, uint32_t layer, uint32_t pos);
float *pchie_kv_v_write(pchie_kv_pool *p, pchie_kv_table *t, uint32_t layer, uint32_t pos);
/* NULL (and *err set to a static message) when outside the layer or page table. Thread-safe reads. */
const float *pchie_kv_k_read(const pchie_kv_pool *p, const pchie_kv_table *t, uint32_t layer, uint32_t pos, const char **err);
const float *pchie_kv_v_read(const pchie_kv_pool *p, const pchie_kv_table *t, uint32_t layer, uint32_t pos, const char **err);
/* Drop pages that hold only positions < first_needed (sliding window ring cap). */
bool pchie_kv_trim_before(pchie_kv_pool *p, pchie_kv_table *t, uint32_t first_needed);
/* Keep only the pages holding positions < n_tokens (step back / fork at an earlier node). */
bool pchie_kv_truncate(pchie_kv_pool *p, pchie_kv_table *t, uint32_t n_tokens);

uint32_t pchie_kv_live_pages(const pchie_kv_pool *p);
uint64_t pchie_kv_page_checksum(const pchie_kv_pool *p, int32_t page); /* FNV over the page's float bits */
uint32_t pchie_kv_table_live(const pchie_kv_table *t);
/* Float offset of (layer, token slot inside its page, K or V) within one page. */
size_t pchie_kv_elem_offset(const pchie_kv_pool *p, uint32_t layer, uint32_t pos, bool v);
int32_t pchie_kv_page_of(const pchie_kv_table *t, uint32_t pos);

#endif
