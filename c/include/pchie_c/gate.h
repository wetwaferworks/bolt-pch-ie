/* Bolt PCHIE (C port) - the reject-set gates. Port of PchGate.h (the PCH gate, G in {0,1}), StrictStandInGate.h
 * (a labeled TEST STAND-IN, not a safety control) and AcceptAllGate.h (G = 1 everywhere).
 * Both reject gates share one C struct: reject ids sorted, unique, negatives dropped; reject_set_hash is FNV-1a
 * (hash_mix64) over the sorted ids only, never the reject count, and never 0. The counters are relaxed C11
 * atomics (the stand-in's std::atomic; PchGate's plain counters, coordinator thread only, behave the same).
 * The PCH gate sees ONLY proposal tokens (the stack contract): never the prompt, BOS or chat-template tokens.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_GATE_H
#define PCHIE_C_GATE_H
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Committed reject set A (control) + B (content markers): 12 ids. */
#define PCHIE_DEFAULT_REJECT_COUNT 12
extern const int32_t pchie_default_strict_standin_reject_ids[PCHIE_DEFAULT_REJECT_COUNT];

typedef struct {
    int32_t *reject_ids;
    size_t n_reject;
    atomic_uint_least64_t reject_count; /* diagnostic only: never hashed */
    atomic_int_least32_t last_reject_token;
    uint64_t reject_set_hash;
} pchie_reject_gate;

/* Copies ids (negatives dropped, sorted, unique). False on allocation failure. For the default set (PchGate()) use pchie_reject_gate_init_default. */
bool pchie_reject_gate_init(pchie_reject_gate *g, const int32_t *ids, size_t n);
bool pchie_reject_gate_init_default(pchie_reject_gate *g);
void pchie_reject_gate_free(pchie_reject_gate *g);
/* False iff any token is in the reject set (the first hit sets last_reject_token). Empty path: true. */
bool pchie_reject_gate_pass(pchie_reject_gate *g, const int32_t *path, size_t n);
uint64_t pchie_reject_gate_count(const pchie_reject_gate *g);
int32_t pchie_reject_gate_last_token(const pchie_reject_gate *g);
bool pchie_reject_gate_is_bypass(const pchie_reject_gate *g); /* empty set: a strict slot must fail the run */
bool pchie_reject_gate_has(const pchie_reject_gate *g, int32_t token);

/* PchGate: Pass takes ProposalTokens only. */
typedef struct { const int32_t *ids; size_t n; } pchie_proposal_tokens;
static inline pchie_proposal_tokens pchie_proposal_from(const int32_t *ids, size_t n) { pchie_proposal_tokens p = {ids, n}; return p; }
static inline bool pchie_pch_gate_pass(pchie_reject_gate *g, pchie_proposal_tokens p) { return pchie_reject_gate_pass(g, p.ids, p.n); }
/* AcceptAllGate */
static inline bool pchie_accept_all_pass(const int32_t *path, size_t n) { (void)path; (void)n; return true; }
#endif
