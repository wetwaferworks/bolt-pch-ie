/* Bolt PCHIE (C port) - MctsSearch: the thin wrapper around the PUCT search that writes coordinator-only chain
 * records (Expansion, Selection, LeafValue, GateVerdict, Backup, Commit) with little-endian u32 payloads.
 * Coordinator thread only: no mutex, no atomic. chain may be NULL. on_record (optional) sees each record kind
 * before it is appended (the C++ test's RecordingChain).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_MCTS_H
#define PCHIE_C_MCTS_H
#include "pchie_c/chain.h"
#include "pchie_c/search.h"

typedef struct {
    pchie_puct_search puct;
    uint32_t task_id;
    void (*on_record)(void *ctx, uint32_t kind);
    void *on_record_ctx;
    bool failed; /* OOM or a chain append refused */
} pchie_mcts;

bool pchie_mcts_init(pchie_mcts *s);
void pchie_mcts_free(pchie_mcts *s);
bool pchie_mcts_reset(pchie_mcts *s, uint64_t root_seed, uint32_t task_id);
void pchie_mcts_expand(pchie_mcts *s, uint32_t node, const pchie_puct_edge *edges, size_t n, pchie_hash_chain *chain);
bool pchie_mcts_select(pchie_mcts *s, pchie_puct_pick *out, pchie_hash_chain *chain);
void pchie_mcts_record_leaf(pchie_mcts *s, uint32_t leaf, uint32_t value_q20, bool gate_pass, int32_t last_reject,
                            pchie_hash_chain *chain);
void pchie_mcts_backup(pchie_mcts *s, const pchie_puct_pick *p, uint32_t value_q20, pchie_hash_chain *chain);
void pchie_mcts_mark_terminal(pchie_mcts *s, uint32_t node, uint32_t value_q20);
/* Committed token path into *out (malloc'd, *n entries; NULL when empty). False on OOM. */
bool pchie_mcts_commit(pchie_mcts *s, pchie_hash_chain *chain, int32_t **out, size_t *n);
uint64_t pchie_mcts_digest(const pchie_mcts *s);
#endif
