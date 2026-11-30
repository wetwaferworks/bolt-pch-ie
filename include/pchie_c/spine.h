/* Bolt PCHIE (C port) - the search spine: tick-stamped variation tree, copy-on-write paged KV, the deterministic
 * Q4_0 x Q8_0 dot, and the N-rollout gate. Port of pchie_tree.h/.cpp, pchie_kv_cow.h/.cpp, pchie_q4_det.h/.cpp
 * (the Q4_0 parts; round/fp16/Q8_0 live in g4_kernels.h) and pchie_rollout.h/.cpp.
 * Rollouts are split in static ranges (rollout i -> worker floor(i*T/N) bounds) on the join dispatcher and
 * combined in rollout index order, so the digest is the same at any thread count. No mutex, no atomic here.
 * The C++ logic_error/runtime_error throws (a KV write that skips a block, a double release, out of blocks) set
 * kv->failed and return NULL/false instead.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_SPINE_H
#define PCHIE_C_SPINE_H
#include "pchie_c/g4_kernels.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_INVALID_ID 0xFFFFFFFFu
#define PCHIE_MAINLINE_FORK 0u
#define PCHIE_KV_BLOCK_SIZE 16u

typedef struct { uint32_t *v; size_t n, cap; } pchie_u32s;
bool pchie_u32s_push(pchie_u32s *a, uint32_t x);
bool pchie_u32s_copy(pchie_u32s *dst, const pchie_u32s *src); /* dst must be empty/initialized */
void pchie_u32s_free(pchie_u32s *a);

typedef struct {
    uint64_t handshake_tick;
    uint32_t node_id, fork_id, parent_node_id;
    uint64_t parent_tick;
    uint32_t token_id, seq_pos;
    uint64_t step_seed, model_state_hash;
    pchie_u32s kv_block_table, child_node_ids;
} pchie_token_record;

typedef struct { uint32_t fork_id, origin_node_id; uint64_t origin_tick; uint32_t head_node_id; } pchie_fork_desc;

typedef struct {
    pchie_token_record *nodes;
    size_t n_nodes, cap_nodes;
    pchie_fork_desc *forks;
    size_t n_forks, cap_forks;
    uint32_t cursor_node_id, active_fork_id;
    bool oom;
} pchie_vtree;

void pchie_vtree_init(pchie_vtree *t);
void pchie_vtree_free(pchie_vtree *t);
bool pchie_vtree_init_root(pchie_vtree *t, uint64_t initial_tick, uint32_t bos_token, uint64_t seed);
uint64_t pchie_vtree_record_hash(const pchie_token_record *rec, uint64_t logit_digest);
uint32_t pchie_vtree_step_forward(pchie_vtree *t);
uint32_t pchie_vtree_step_back(pchie_vtree *t); /* keeps the active fork */
uint32_t pchie_vtree_fork_at(pchie_vtree *t, uint64_t target_tick);
uint32_t pchie_vtree_return_to_mainline(pchie_vtree *t);
bool pchie_vtree_goto_position(pchie_vtree *t, uint64_t tick, uint32_t fork_id);
/* Takes ownership of *kv_table (it is left empty). PCHIE_INVALID_ID on OOM or no cursor. */
uint32_t pchie_vtree_append_generated(pchie_vtree *t, uint64_t tick, uint32_t token_id, uint64_t next_seed,
                                      uint64_t logit_digest, pchie_u32s *kv_table);
uint32_t pchie_vtree_append_child(pchie_vtree *t, uint32_t parent, uint32_t slot, uint64_t tick, uint32_t token_id,
                                  uint64_t seed, uint64_t logit_digest);
uint64_t pchie_vtree_digest(const pchie_vtree *t);

typedef struct {
    size_t bytes_per_token, bytes_per_block;
    uint32_t max_blocks;
    uint8_t *arena;
    uint32_t *ref_count;
    uint32_t *free_list; /* sorted DESCENDING; the last entry is the lowest free id */
    uint32_t n_free;
    bool failed;
    const char *err;
} pchie_kv_cow;

bool pchie_kv_cow_init(pchie_kv_cow *kv, uint32_t layers, uint32_t kv_heads, uint32_t head_dim, uint32_t max_blocks);
void pchie_kv_cow_free(pchie_kv_cow *kv);
bool pchie_kv_cow_clone(pchie_kv_cow *kv, const pchie_u32s *parent, pchie_u32s *out); /* out must be empty */
uint8_t *pchie_kv_cow_prepare_write(pchie_kv_cow *kv, pchie_u32s *table, uint32_t seq_pos);
bool pchie_kv_cow_release(pchie_kv_cow *kv, pchie_u32s *table);
static inline uint32_t pchie_kv_cow_free_blocks(const pchie_kv_cow *kv) { return kv->n_free; }
static inline uint32_t pchie_kv_cow_ref(const pchie_kv_cow *kv, uint32_t b) { return kv->ref_count[b]; }

/* Q4_0 (18 bytes / 32 weights) */
#pragma pack(push, 1)
typedef struct { uint16_t d_fp16; uint8_t qs[16]; } pchie_block_q4_0;
#pragma pack(pop)
_Static_assert(sizeof(pchie_block_q4_0) == 18, "Q4_0 block must be 18 bytes");
float pchie_dot_q4_0_q8_0(const pchie_block_q4_0 *w_row, const pchie_block_q8_0 *x_vec, int num_blocks);
void pchie_quantize_row_q8_0(const float *src, pchie_block_q8_0 *dst, int k_elements);

/* the stateful splitmix64 of the rollout stub (advances *state) */
uint64_t pchie_splitmix64_next(uint64_t *state);

typedef struct {
    uint64_t tree_digest, mainline_head_hash;
    uint32_t nodes, forks;
    bool kv_fully_released;
} pchie_rollout_result;

/* False only on OOM or a KV error (the C++ would throw); a failed step-back check gives the all-zero result. */
bool pchie_run_single_rollout(uint64_t seed, uint32_t mainline_len, uint32_t num_forks, uint32_t fork_len,
                              pchie_rollout_result *out);
/* out[0..n-1]; threads 1..16 (0 means 1). */
bool pchie_run_rollouts(uint32_t n, uint32_t threads, uint64_t base_seed, pchie_rollout_result *out);
uint64_t pchie_combine_rollout_digests(const pchie_rollout_result *r, size_t n);
#endif
