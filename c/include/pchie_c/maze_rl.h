/* Bolt PCHIE (C port) - rl::MazeRl: L1 model-driven PUCT, L2 query-before-plan and sealed decision tuples in the
 * grid-maze decide loop (port of rl/MazeL1.h and rl/ResearchAdvisor.h, 7227c05). Decide only; the driver commits.
 * Opt-in: a driver takes this path only when its rl hook is set and engaged. Official runners never set one.
 * MazeTraits<G> becomes a table of callbacks over an opaque state of state_size bytes (copy/drop give the
 * value semantics G had). The leaf cache (a std::map in the C++) is a list searched by key: only lookups matter.
 * Coordinator thread only: no mutex, no atomic. Nothing here writes the official chain except the unchanged
 * MctsSearch calls the official loop already makes.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_MAZE_RL_H
#define PCHIE_C_MAZE_RL_H
#include "pchie_c/headless_maze.h"
#include "pchie_c/loop_guard.h"
#include "pchie_c/pch_stack.h"
#include "pchie_c/rl.h"

/* ---- ResearchAdvisor ---- */
typedef struct { int32_t token, share_q20; uint8_t source; } pchie_research_proposal;
typedef struct { int32_t token, score_q20; } pchie_research_cap;
typedef struct {
    bool (*engaged)(void *ctx);
    /* One decision; legal = root actions after masking. Arrays are owned by the advisor (valid until the next
     * call). Return false to fail closed (err gets a message). */
    bool (*advise)(void *ctx, uint32_t task, const pchie_research_view *view, const int32_t *legal, size_t n_legal,
                   const pchie_research_proposal **props, size_t *n_props, const pchie_research_cap **caps,
                   size_t *n_caps, char *err, size_t err_cap);
    void (*decided)(void *ctx, int32_t token, const pchie_research_view *after);
    void (*end_run)(void *ctx); /* may be NULL */
    void *ctx;
} pchie_research_advisor;

/* ---- MazeTraits ---- */
typedef struct {
    size_t state_size;
    bool (*copy)(void *ctx, void *dst, const void *src); /* dst is raw storage */
    void (*drop)(void *ctx, void *s);                    /* may be NULL */
    size_t (*legal)(void *ctx, const void *g, int32_t out[8]);
    bool (*apply)(void *ctx, void *g, int32_t a);
    bool (*goal)(void *ctx, const void *g, uint32_t task);
    double (*oracle_value)(void *ctx, const void *g, uint32_t task);
    /* *out malloc'd (freed by the caller). */
    bool (*official_edges)(void *ctx, const int32_t *acts, size_t n, const void *g, uint32_t task, const float *logits,
                           size_t n_logits, pchie_nemo_model *model, float temp, uint64_t seed, pchie_puct_edge **out,
                           size_t *n_out);
    int32_t (*official_pick)(void *ctx, const pchie_puct_search *S, const void *g, uint32_t task);
    bool (*obs_text)(void *ctx, const void *g, uint32_t task, pchie_buf *out); /* out reset */
    bool (*state_key)(void *ctx, const void *g, uint64_t *key);               /* NULL: no root taboo */
    bool (*unsafe)(void *ctx, const void *g);                                 /* NULL: no cautious check */
    bool (*research_view)(void *ctx, const void *g, pchie_research_view *v);  /* NULL: none */
    void *ctx;
} pchie_maze_traits;

typedef struct {
    uint64_t decisions, oracle_calls, model_leaf_evals, model_cache_hits, model_forwards, gate_fail_closed;
    uint64_t mem_queries, mem_hits, mem_misses, mem_rejected, tuples_sealed;
    uint32_t max_ctx_used;
    uint64_t tree_digest;
    uint64_t research_proposals, research_applied, research_rejected, research_capped;
} pchie_maze_rl_stats;

typedef struct { float lg6[6]; uint32_t vq; bool has_value; } pchie_rl_eval;
typedef struct { int32_t *rel; size_t n; pchie_rl_eval e; } pchie_rl_cache_entry;

typedef struct pchie_maze_rl {
    pchie_rl_flags flags;
    pchie_nemo_model *model;     /* required for prior/value = model */
    bool force_rl_loop;          /* test-only */
    bool poison_oracle;          /* test-only */
    pchie_plan_memory *memory;   /* L2 store */
    uint32_t domain_version;     /* 1 */
    int32_t mem_boost_q20;       /* Q20/2 */
    const char *tuple_log;       /* NULL/empty = chain only */
    const char *qbp_log;
    const char *run_label;       /* "rl" */
    uint32_t max_ctx;            /* 256 */
    void (*on_decision)(void *ctx, struct pchie_maze_rl *rl);
    void *on_decision_ctx;
    pchie_loop_guard *loop_guard;            /* set by the driver before each decide */
    const pchie_research_advisor *research;  /* NULL = unchanged */

    pchie_rl_side_chain tuple_chain, qbp_chain;
    pchie_decision_tuple *tuples; size_t n_tuples, cap_tuples;
    uint8_t (*seals)[32];
    uint8_t weights_hash[32];
    pchie_maze_rl_stats st;
    char last_err[160];

    /* private */
    pchie_g4_branch hdr, dec;
    bool have_hdr, have_dec, ids_ready;
    pchie_ids word_ids[6];
    int32_t verdict_id[3];
    pchie_ids moves_ids, verdict_ids;
    pchie_rl_cache_entry *cache; size_t n_cache, cap_cache;
} pchie_maze_rl;

void pchie_maze_rl_init(pchie_maze_rl *r);
void pchie_maze_rl_free(pchie_maze_rl *r); /* releases branches still held */
bool pchie_maze_rl_unwired_flag_on(const pchie_maze_rl *r);
bool pchie_maze_rl_engaged(const pchie_maze_rl *r);
bool pchie_maze_rl_needs_model(const pchie_maze_rl *r);
void pchie_maze_rl_begin_run(pchie_maze_rl *r);
void pchie_maze_rl_end_run(pchie_maze_rl *r);
bool pchie_maze_rl_decide(pchie_maze_rl *r, pchie_pch_stack *stack, const void *g, uint32_t task_id, const int32_t *prefix,
                          size_t n_prefix, const float *task_logits, size_t n_task_logits, pchie_nemo_model *driver_model,
                          pchie_hash_chain *chain, int budget, uint64_t step_seed, const pchie_maze_traits *tr, int32_t *act,
                          char *err, size_t err_cap);
int32_t pchie_maze_rl_pick(const pchie_puct_search *S); /* rl_pick: visits (lead > 1), then Q, then lower token */
/* Model edges over legal actions; a gate-rejected token keeps prior 0 (fail closed). Sorted by token. */
bool pchie_maze_rl_model_edges(pchie_maze_rl *r, const int32_t *acts, size_t n, const float *lg6, float temp, uint64_t seed,
                              pchie_reject_gate *gate, const int32_t *prefix, size_t n_prefix, pchie_puct_edge *out, size_t *n_out);
const char *pchie_maze_rl_header_text(void);
const char *pchie_maze_rl_action_word(int32_t a);
/* b1_obs_text: untrusted observation text (out reset). */
bool pchie_b1_obs_text(const pchie_maze *g, uint32_t task_id, pchie_buf *out);

/* HeadlessMaze::set_rl: a hook whose decide builds HeadlessMaze::rl_traits() and points the rl at hm->lg. */
pchie_maze_rl_hook pchie_maze_rl_hm_hook(pchie_maze_rl *r);
#endif
