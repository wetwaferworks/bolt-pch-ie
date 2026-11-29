/* Bolt PCHIE (C port) - the search spine. See include/pchie_c/spine.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/spine.h"

#include "pchie_c/gguf.h"
#include "pchie_c/join.h"

#include <stdlib.h>
#include <string.h>

bool pchie_u32s_push(pchie_u32s *a, uint32_t x) {
    if (a->n == a->cap) {
        const size_t nc = a->cap ? a->cap * 2 : 4;
        uint32_t *p = realloc(a->v, nc * sizeof *p);
        if (!p) return false;
        a->v = p;
        a->cap = nc;
    }
    a->v[a->n++] = x;
    return true;
}
bool pchie_u32s_copy(pchie_u32s *dst, const pchie_u32s *src) {
    dst->n = 0;
    for (size_t i = 0; i < src->n; ++i)
        if (!pchie_u32s_push(dst, src->v[i])) return false;
    return true;
}
void pchie_u32s_free(pchie_u32s *a) {
    free(a->v);
    a->v = NULL;
    a->n = a->cap = 0;
}

/* ---- variation tree */
void pchie_vtree_init(pchie_vtree *t) {
    memset(t, 0, sizeof *t);
    t->cursor_node_id = PCHIE_INVALID_ID;
    t->active_fork_id = PCHIE_MAINLINE_FORK;
}
static void vtree_clear(pchie_vtree *t) {
    for (size_t i = 0; i < t->n_nodes; ++i) {
        pchie_u32s_free(&t->nodes[i].kv_block_table);
        pchie_u32s_free(&t->nodes[i].child_node_ids);
    }
    t->n_nodes = 0;
    t->n_forks = 0;
}
void pchie_vtree_free(pchie_vtree *t) {
    vtree_clear(t);
    free(t->nodes);
    free(t->forks);
    pchie_vtree_init(t);
}
static pchie_token_record *push_node(pchie_vtree *t) {
    if (t->n_nodes == t->cap_nodes) {
        const size_t nc = t->cap_nodes ? t->cap_nodes * 2 : 16;
        pchie_token_record *p = realloc(t->nodes, nc * sizeof *p);
        if (!p) { t->oom = true; return NULL; }
        t->nodes = p;
        t->cap_nodes = nc;
    }
    pchie_token_record *r = &t->nodes[t->n_nodes++];
    memset(r, 0, sizeof *r);
    r->parent_node_id = PCHIE_INVALID_ID;
    return r;
}
static bool push_fork(pchie_vtree *t, pchie_fork_desc f) {
    if (t->n_forks == t->cap_forks) {
        const size_t nc = t->cap_forks ? t->cap_forks * 2 : 4;
        pchie_fork_desc *p = realloc(t->forks, nc * sizeof *p);
        if (!p) { t->oom = true; return false; }
        t->forks = p;
        t->cap_forks = nc;
    }
    t->forks[t->n_forks++] = f;
    return true;
}
uint64_t pchie_vtree_record_hash(const pchie_token_record *rec, uint64_t logit_digest) {
    uint64_t h = PCHIE_FNV_OFFSET;
    h = pchie_hash_mix64(h, rec->handshake_tick);
    h = pchie_hash_mix64(h, rec->fork_id);
    h = pchie_hash_mix64(h, rec->parent_node_id);
    h = pchie_hash_mix64(h, rec->token_id);
    h = pchie_hash_mix64(h, rec->seq_pos);
    h = pchie_hash_mix64(h, rec->step_seed);
    h = pchie_hash_mix64(h, logit_digest);
    for (size_t i = 0; i < rec->kv_block_table.n; ++i) h = pchie_hash_mix64(h, rec->kv_block_table.v[i]);
    return h;
}
bool pchie_vtree_init_root(pchie_vtree *t, uint64_t initial_tick, uint32_t bos_token, uint64_t seed) {
    vtree_clear(t);
    pchie_token_record *root = push_node(t);
    if (!root) return false;
    root->handshake_tick = initial_tick;
    root->token_id = bos_token;
    root->step_seed = seed;
    root->model_state_hash = pchie_vtree_record_hash(root, 0);
    if (!push_fork(t, (pchie_fork_desc){PCHIE_MAINLINE_FORK, 0, initial_tick, 0})) return false;
    t->cursor_node_id = 0;
    t->active_fork_id = PCHIE_MAINLINE_FORK;
    return true;
}
uint32_t pchie_vtree_step_forward(pchie_vtree *t) {
    if (t->cursor_node_id == PCHIE_INVALID_ID) return PCHIE_INVALID_ID;
    const pchie_u32s *ch = &t->nodes[t->cursor_node_id].child_node_ids;
    for (size_t i = 0; i < ch->n; ++i)
        if (t->nodes[ch->v[i]].fork_id == t->active_fork_id) { t->cursor_node_id = ch->v[i]; return ch->v[i]; }
    return PCHIE_INVALID_ID;
}
uint32_t pchie_vtree_step_back(pchie_vtree *t) {
    if (t->cursor_node_id == PCHIE_INVALID_ID) return PCHIE_INVALID_ID;
    const uint32_t parent = t->nodes[t->cursor_node_id].parent_node_id;
    if (parent != PCHIE_INVALID_ID) t->cursor_node_id = parent;
    return t->cursor_node_id;
}
static uint32_t find_in_lineage(const pchie_vtree *t, uint64_t tick) {
    for (uint32_t cur = t->cursor_node_id; cur != PCHIE_INVALID_ID; cur = t->nodes[cur].parent_node_id)
        if (t->nodes[cur].handshake_tick == tick) return cur;
    return PCHIE_INVALID_ID;
}
uint32_t pchie_vtree_fork_at(pchie_vtree *t, uint64_t target_tick) {
    const uint32_t anchor = find_in_lineage(t, target_tick);
    if (anchor == PCHIE_INVALID_ID) return PCHIE_INVALID_ID;
    const uint32_t id = (uint32_t)t->n_forks;
    if (!push_fork(t, (pchie_fork_desc){id, anchor, target_tick, anchor})) return PCHIE_INVALID_ID;
    t->cursor_node_id = anchor;
    t->active_fork_id = id;
    return id;
}
uint32_t pchie_vtree_return_to_mainline(pchie_vtree *t) {
    t->active_fork_id = PCHIE_MAINLINE_FORK;
    t->cursor_node_id = t->forks[PCHIE_MAINLINE_FORK].head_node_id;
    return t->cursor_node_id;
}
bool pchie_vtree_goto_position(pchie_vtree *t, uint64_t tick, uint32_t fork_id) {
    if (fork_id >= t->n_forks) return false;
    for (uint32_t cur = t->forks[fork_id].head_node_id; cur != PCHIE_INVALID_ID; cur = t->nodes[cur].parent_node_id)
        if (t->nodes[cur].handshake_tick == tick) {
            t->cursor_node_id = cur;
            t->active_fork_id = fork_id;
            return true;
        }
    return false;
}
uint32_t pchie_vtree_append_generated(pchie_vtree *t, uint64_t tick, uint32_t token_id, uint64_t next_seed,
                                      uint64_t logit_digest, pchie_u32s *kv) {
    if (t->cursor_node_id == PCHIE_INVALID_ID) return PCHIE_INVALID_ID;
    const uint32_t cur = t->cursor_node_id, new_id = (uint32_t)t->n_nodes;
    pchie_token_record *rec = push_node(t);
    if (!rec) return PCHIE_INVALID_ID;
    rec->handshake_tick = tick;
    rec->node_id = new_id;
    rec->fork_id = t->active_fork_id;
    rec->parent_node_id = t->nodes[cur].node_id;
    rec->parent_tick = t->nodes[cur].handshake_tick;
    rec->token_id = token_id;
    rec->seq_pos = t->nodes[cur].seq_pos + 1;
    rec->step_seed = next_seed;
    rec->kv_block_table = *kv;
    memset(kv, 0, sizeof *kv);
    rec->model_state_hash = pchie_vtree_record_hash(rec, logit_digest);
    if (!pchie_u32s_push(&t->nodes[cur].child_node_ids, new_id)) { t->oom = true; return PCHIE_INVALID_ID; }
    t->cursor_node_id = new_id;
    t->forks[t->active_fork_id].head_node_id = new_id;
    return new_id;
}
uint32_t pchie_vtree_append_child(pchie_vtree *t, uint32_t parent, uint32_t slot, uint64_t tick, uint32_t token_id,
                                  uint64_t seed, uint64_t logit_digest) {
    const uint32_t new_id = (uint32_t)t->n_nodes;
    pchie_token_record *rec = push_node(t);
    if (!rec) return PCHIE_INVALID_ID;
    rec->handshake_tick = tick;
    rec->node_id = new_id;
    rec->fork_id = slot;
    rec->parent_node_id = parent;
    rec->parent_tick = t->nodes[parent].handshake_tick;
    rec->token_id = token_id;
    rec->seq_pos = t->nodes[parent].seq_pos + 1;
    rec->step_seed = seed;
    rec->model_state_hash = pchie_vtree_record_hash(rec, logit_digest);
    if (!pchie_u32s_push(&t->nodes[parent].child_node_ids, new_id)) { t->oom = true; return PCHIE_INVALID_ID; }
    return new_id;
}
uint64_t pchie_vtree_digest(const pchie_vtree *t) {
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < t->n_nodes; ++i) h = pchie_hash_mix64(h, t->nodes[i].model_state_hash);
    return h;
}

/* ---- copy-on-write paged KV */
static void kv_fail(pchie_kv_cow *kv, const char *e) {
    if (!kv->failed) kv->err = e;
    kv->failed = true;
}
bool pchie_kv_cow_init(pchie_kv_cow *kv, uint32_t layers, uint32_t kv_heads, uint32_t head_dim, uint32_t max_blocks) {
    memset(kv, 0, sizeof *kv);
    kv->bytes_per_token = (size_t)layers * 2u * kv_heads * head_dim * sizeof(uint16_t);
    kv->bytes_per_block = kv->bytes_per_token * PCHIE_KV_BLOCK_SIZE;
    kv->max_blocks = max_blocks;
    kv->arena = calloc(max_blocks ? (size_t)max_blocks * kv->bytes_per_block : 1, 1);
    kv->ref_count = calloc(max_blocks ? max_blocks : 1, sizeof(uint32_t));
    kv->free_list = malloc((max_blocks ? max_blocks : 1) * sizeof(uint32_t));
    if (!kv->arena || !kv->ref_count || !kv->free_list) { pchie_kv_cow_free(kv); return false; }
    for (uint32_t i = 0; i < max_blocks; ++i) kv->free_list[i] = max_blocks - 1 - i;
    kv->n_free = max_blocks;
    return true;
}
void pchie_kv_cow_free(pchie_kv_cow *kv) {
    free(kv->arena);
    free(kv->ref_count);
    free(kv->free_list);
    memset(kv, 0, sizeof *kv);
}
bool pchie_kv_cow_clone(pchie_kv_cow *kv, const pchie_u32s *parent, pchie_u32s *out) {
    for (size_t i = 0; i < parent->n; ++i) kv->ref_count[parent->v[i]]++;
    if (!pchie_u32s_copy(out, parent)) { kv_fail(kv, "out of memory"); return false; }
    return true;
}
static bool kv_alloc(pchie_kv_cow *kv, uint32_t *id) {
    if (kv->n_free == 0) { kv_fail(kv, "PagedKVCache out of physical blocks"); return false; }
    *id = kv->free_list[--kv->n_free];
    kv->ref_count[*id] = 1;
    return true;
}
uint8_t *pchie_kv_cow_prepare_write(pchie_kv_cow *kv, pchie_u32s *table, uint32_t seq_pos) {
    const uint32_t lb = seq_pos / PCHIE_KV_BLOCK_SIZE, off = seq_pos % PCHIE_KV_BLOCK_SIZE;
    if (lb > table->n) { kv_fail(kv, "KV write skips a logical block"); return NULL; }
    if (lb == table->n) {
        uint32_t id;
        if (!kv_alloc(kv, &id)) return NULL;
        if (!pchie_u32s_push(table, id)) { kv_fail(kv, "out of memory"); return NULL; }
    } else {
        const uint32_t pb = table->v[lb];
        if (kv->ref_count[pb] > 1) {
            uint32_t cow;
            if (!kv_alloc(kv, &cow)) return NULL;
            memcpy(kv->arena + (size_t)cow * kv->bytes_per_block, kv->arena + (size_t)pb * kv->bytes_per_block,
                   off * kv->bytes_per_token);
            kv->ref_count[pb]--;
            table->v[lb] = cow;
        }
    }
    return kv->arena + (size_t)table->v[lb] * kv->bytes_per_block + off * kv->bytes_per_token;
}
bool pchie_kv_cow_release(pchie_kv_cow *kv, pchie_u32s *table) {
    for (size_t i = 0; i < table->n; ++i) {
        const uint32_t b = table->v[i];
        if (kv->ref_count[b] == 0) { kv_fail(kv, "KV double release"); return false; }
        if (--kv->ref_count[b] == 0) {
            /* insert keeping DESCENDING order, before the first element not greater than b (lower_bound, greater) */
            uint32_t lo = 0, hi = kv->n_free;
            while (lo < hi) {
                const uint32_t mid = lo + (hi - lo) / 2;
                if (kv->free_list[mid] > b) lo = mid + 1; else hi = mid;
            }
            memmove(kv->free_list + lo + 1, kv->free_list + lo, (kv->n_free - lo) * sizeof(uint32_t));
            kv->free_list[lo] = b;
            kv->n_free++;
        }
    }
    table->n = 0;
    return true;
}

/* ---- Q4_0 x Q8_0 */
float pchie_dot_q4_0_q8_0(const pchie_block_q4_0 *w_row, const pchie_block_q8_0 *x_vec, int num_blocks) {
    float total = 0.0f;
    for (int b = 0; b < num_blocks; ++b) {
        const pchie_block_q4_0 *wb = &w_row[b];
        const pchie_block_q8_0 *xb = &x_vec[b];
        int32_t isum = 0;
        for (int i = 0; i < 16; ++i) {
            const int32_t w0 = (int32_t)(wb->qs[i] & 0x0Fu) - 8;
            const int32_t w1 = (int32_t)(wb->qs[i] >> 4) - 8;
            isum += w0 * xb->qs[i];
            isum += w1 * xb->qs[i + 16];
        }
        const float scale = pchie_fp16_to_f32(wb->d_fp16) * xb->d_fp32;
        const float term = scale * (float)isum;
        total = total + term;
    }
    return total;
}
void pchie_quantize_row_q8_0(const float *src, pchie_block_q8_0 *dst, int k) {
    for (int b = 0; b < k / 32; ++b) pchie_quant_q8_0_block(src + b * 32, &dst[b]);
}

/* ---- rollouts */
uint64_t pchie_splitmix64_next(uint64_t *s) {
    uint64_t z = (*s += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static bool gen_step(pchie_vtree *t, pchie_kv_cow *kv, uint64_t tick, uint64_t salt) {
    const pchie_token_record *p = &t->nodes[t->cursor_node_id];
    pchie_u32s table = {0};
    if (!pchie_kv_cow_clone(kv, &p->kv_block_table, &table)) return false;
    const uint32_t pos = p->seq_pos + 1;
    uint64_t rng = p->step_seed ^ salt;
    uint8_t *slot = pchie_kv_cow_prepare_write(kv, &table, pos);
    if (!slot) { pchie_u32s_free(&table); return false; }
    const uint32_t tok = (uint32_t)(pchie_splitmix64_next(&rng) % 32000u);
    const uint64_t digest = pchie_splitmix64_next(&rng);
    for (size_t i = 0; i < kv->bytes_per_token; ++i) slot[i] = (uint8_t)(digest >> ((i & 7) * 8));
    const bool ok = pchie_vtree_append_generated(t, tick, tok, rng, digest, &table) != PCHIE_INVALID_ID;
    pchie_u32s_free(&table);
    return ok;
}

bool pchie_run_single_rollout(uint64_t seed, uint32_t mainline_len, uint32_t num_forks, uint32_t fork_len,
                              pchie_rollout_result *out) {
    const uint64_t TICK0 = 1000, K = 8;
    memset(out, 0, sizeof *out);
    pchie_vtree t;
    pchie_vtree_init(&t);
    pchie_kv_cow kv;
    if (!pchie_kv_cow_init(&kv, 2, 2, 16, 4096)) return false;
    bool ok = pchie_vtree_init_root(&t, TICK0, 1, seed) && pchie_kv_cow_prepare_write(&kv, &t.nodes[0].kv_block_table, 0);
    for (uint32_t s = 1; ok && s <= mainline_len; ++s) ok = gen_step(&t, &kv, TICK0 + s * K, 0);
    const uint64_t anchor_tick = TICK0 + (mainline_len / 2) * K;
    bool stepped = true;
    for (uint32_t f = 0; ok && stepped && f < num_forks; ++f) {
        pchie_vtree_return_to_mainline(&t);
        const uint32_t fid = pchie_vtree_fork_at(&t, anchor_tick);
        for (uint32_t s = 1; ok && s <= fork_len; ++s) ok = gen_step(&t, &kv, anchor_tick + s * K, (uint64_t)fid << 32);
        const uint32_t head = t.cursor_node_id;
        for (int i = 0; i < 3; ++i) pchie_vtree_step_back(&t);
        for (int i = 0; i < 3; ++i) pchie_vtree_step_forward(&t);
        if (t.cursor_node_id != head) stepped = false; /* the C++ returns {0,0,0,0,false} without releasing */
    }
    if (ok && stepped) {
        pchie_vtree_return_to_mainline(&t);
        out->tree_digest = pchie_vtree_digest(&t);
        out->mainline_head_hash = t.nodes[t.cursor_node_id].model_state_hash;
        out->nodes = (uint32_t)t.n_nodes;
        out->forks = (uint32_t)t.n_forks;
        for (size_t i = t.n_nodes; ok && i-- > 0;) ok = pchie_kv_cow_release(&kv, &t.nodes[i].kv_block_table);
        out->kv_fully_released = pchie_kv_cow_free_blocks(&kv) == 4096;
    }
    ok = ok && !t.oom && !kv.failed;
    pchie_vtree_free(&t);
    pchie_kv_cow_free(&kv);
    return ok;
}

typedef struct {
    uint64_t base_seed;
    pchie_rollout_result *out;
} rollout_job;
static bool rollout_item(void *ctx, int i) {
    const rollout_job *j = ctx;
    uint64_t s = j->base_seed ^ ((uint64_t)(uint32_t)i * 0x9e3779b97f4a7c15ULL);
    return pchie_run_single_rollout(pchie_splitmix64_next(&s), 64, 3, 24, &j->out[i]);
}
bool pchie_run_rollouts(uint32_t n, uint32_t threads, uint64_t base_seed, pchie_rollout_result *out) {
    if (threads == 0) threads = 1;
    if (threads > PCHIE_JOIN_MAX_WORKERS || n > (uint32_t)INT32_MAX) return false;
    rollout_job job = {base_seed, out};
    pchie_join_dispatcher d;
    if (!pchie_join_dispatcher_init(&d, (int)threads)) return false;
    return pchie_join_parallel_for(&d, (int)n, rollout_item, &job);
}
uint64_t pchie_combine_rollout_digests(const pchie_rollout_result *r, size_t n) {
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) {
        h = pchie_hash_mix64(h, r[i].tree_digest);
        h = pchie_hash_mix64(h, r[i].mainline_head_hash);
    }
    return h;
}
