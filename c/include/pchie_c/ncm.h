/* Bolt PCHIE (C port) - NCM concepts: NcmConcept, NcmCandidateGenerator, NcmMethodBinder, NcmSpanTrie.
 * Coordinator-thread only: no locks, no atomics. Integer prior math after the one priors_from_logits call. */
#ifndef PCHIE_C_NCM_H
#define PCHIE_C_NCM_H
#include "pchie_c/htn.h"
#include "pchie_c/search.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_NCM_MAX_SPAN 16u
#define PCHIE_NCM_CONCEPT_TASK_BASE 0x40000000u
#define PCHIE_NCM_METHOD_BASE 0x60000000u
#define PCHIE_NCM_MAX_CONCEPT_ID 0x1FFFFFFFu

typedef struct {
    uint32_t id;
    char *name; /* never NULL once made ("" for unnamed) */
    int32_t *tokens;
    size_t n_tokens;
    double score;
} pchie_ncm_concept;

/* Copies name and tokens. False on allocation failure (c is left empty). */
bool pchie_ncm_concept_make(pchie_ncm_concept *c, uint32_t id, const char *name, const int32_t *tokens, size_t n,
                            double score);
bool pchie_ncm_concept_copy(pchie_ncm_concept *dst, const pchie_ncm_concept *src);
void pchie_ncm_concept_free(pchie_ncm_concept *c);
bool pchie_ncm_concept_equal(const pchie_ncm_concept *a, const pchie_ncm_concept *b);

typedef struct { pchie_ncm_concept *v; size_t n, cap; } pchie_ncm_list;
void pchie_ncm_list_init(pchie_ncm_list *l);
void pchie_ncm_list_clear(pchie_ncm_list *l);
void pchie_ncm_list_free(pchie_ncm_list *l);
bool pchie_ncm_list_push(pchie_ncm_list *l, const pchie_ncm_concept *c); /* deep copy */
bool pchie_ncm_list_append(pchie_ncm_list *dst, const pchie_ncm_concept *v, size_t n);
bool pchie_ncm_list_copy(pchie_ncm_list *dst, const pchie_ncm_list *src);
bool pchie_ncm_list_equal(const pchie_ncm_list *a, const pchie_ncm_list *b);

/* NcmCandidateGenerator: order is score descending, then id ascending (stable). NaN rejected. */
typedef struct { pchie_ncm_list items; } pchie_ncm_gen;
void pchie_ncm_gen_init(pchie_ncm_gen *g);
void pchie_ncm_gen_free(pchie_ncm_gen *g);
void pchie_ncm_gen_clear(pchie_ncm_gen *g);
bool pchie_ncm_accept(const pchie_ncm_concept *c);
bool pchie_ncm_gen_add(pchie_ncm_gen *g, const pchie_ncm_concept *c); /* false: rejected (or OOM) */
/* Replaces the candidates: one 1-token concept per non-NaN logit, id = index. max_candidates <= 0 keeps all.
 * True even when empty; false only on allocation failure. */
bool pchie_ncm_gen_propose_from_logits(pchie_ncm_gen *g, const float *logits, size_t n, int max_candidates);
static inline uint32_t pchie_ncm_gen_max_span(const pchie_ncm_gen *g) { (void)g; return PCHIE_NCM_MAX_SPAN; }

/* NcmMethodBinder */
typedef struct { pchie_ncm_list concepts; } pchie_ncm_binder; /* bind order */
static inline bool pchie_ncm_is_concept_task(uint32_t t) {
    return t >= PCHIE_NCM_CONCEPT_TASK_BASE && t <= PCHIE_NCM_CONCEPT_TASK_BASE + PCHIE_NCM_MAX_CONCEPT_ID;
}
static inline uint32_t pchie_ncm_concept_task_id(uint32_t cid) { return PCHIE_NCM_CONCEPT_TASK_BASE + cid; }
static inline uint32_t pchie_ncm_method_id(uint32_t cid) { return PCHIE_NCM_METHOD_BASE + cid; }
void pchie_ncm_binder_init(pchie_ncm_binder *b);
void pchie_ncm_binder_free(pchie_ncm_binder *b);
/* pre may be NULL (empty condition). *err gets the C++ message ("" on success). */
bool pchie_ncm_bind(pchie_ncm_binder *b, pchie_htn_domain *d, const pchie_ncm_concept *c, uint32_t head_task_id,
                    const pchie_htn_condition *pre, int32_t priority, const char **err);
const pchie_ncm_concept *pchie_ncm_concept_for_task(const pchie_ncm_binder *b, uint32_t task_id);
bool pchie_htn_condition_contradictory(const pchie_htn_condition *c);

/* NcmSpanTrie */
typedef struct {
    int32_t **spans;
    size_t *span_n;
    uint32_t *mass; /* Q20 mass per concept, input order */
    size_t n;
    size_t stop_dropped;
} pchie_ncm_trie;
void pchie_ncm_trie_init(pchie_ncm_trie *t);
void pchie_ncm_trie_free(pchie_ncm_trie *t);
bool pchie_ncm_trie_build(pchie_ncm_trie *t, const pchie_ncm_concept *cs, size_t n, float temp, uint64_t seed);
bool pchie_ncm_trie_continues(const pchie_ncm_trie *t, const int32_t *prefix, size_t n);
bool pchie_ncm_trie_ends(const pchie_ncm_trie *t, const int32_t *prefix, size_t n);
/* Edges below prefix, token ascending; *out malloc'd (NULL when *n_out is 0). False on OOM. */
bool pchie_ncm_trie_edges_at(const pchie_ncm_trie *t, const int32_t *prefix, size_t n, pchie_puct_edge **out,
                             size_t *n_out);
#endif
