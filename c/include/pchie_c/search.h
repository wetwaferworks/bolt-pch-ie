/* Bolt PCHIE (C port) - deterministic PUCT search and Archie's search rulings. Port of pchie_mcts.h/.cpp,
 * SearchConfig.h, VirtualLossTracker.h, FirstPlayUrgency, NodeSeed.h, RootNoise, CommitSelector, DetLog.h,
 * LogitStats, LeafContext.h, LogProbLeafEvaluator and TurnBoundaryTerminalPolicy. Integer Q20 search math, ties
 * to the lowest token; host math only from + - * / and bit operations, so bits match the C++ on every build.
 * The C++ logic_error throws (select on an unexpanded root, backup without virtual loss) become false returns.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_SEARCH_H
#define PCHIE_C_SEARCH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_PUCT_Q20 (1u << 20)
#define PCHIE_PUCT_NONE 0xFFFFFFFFu

/* DetLog */
double pchie_det_ln(double x);
double pchie_det_sigmoid(double x);
double pchie_det_pow(double base, double y); /* base > 0 */

/* NodeSeed: pchie_splitmix64, pchie_node_seed_child, pchie_node_seed_uniform (defined in maze.c) */
#include "pchie_c/maze.h"

/* SearchConfig */
typedef struct {
    uint32_t c_puct_num, c_puct_den;         /* 3/2 */
    uint32_t c_fpu_num, c_fpu_den;           /* 11/50 */
    float prior_temp;                        /* 1.25 */
    int top_k;                               /* 40 */
    uint32_t root_noise_num, root_noise_den; /* 0/4 = off */
    double commit_temp;                      /* 0 = most visited */
} pchie_search_config;
pchie_search_config pchie_search_config_default(void);

/* VirtualLossTracker / FirstPlayUrgency */
int64_t pchie_vloss_effective_q(int64_t weight_q20, int64_t w_q20, uint32_t n, uint32_t n_virt);
uint64_t pchie_isqrt64(uint64_t x);
int64_t pchie_fpu_value(uint32_t num, uint32_t den, int64_t parent_value_q20, uint64_t visited_prior_q20);

/* PuctSearch */
typedef struct { int32_t token; uint32_t prior_q20; uint32_t child; double log_prob; } pchie_puct_edge;
typedef struct {
    uint32_t parent, edge_in, depth, tree_node;
    uint32_t n, vl;
    int64_t w;
    uint64_t seed;
    uint32_t value_q20;
    bool expanded, terminal;
    pchie_puct_edge *edges; /* sorted by token ascending; owned */
    size_t n_edges;
} pchie_puct_node;
typedef struct {
    uint32_t leaf, parent;
    int32_t token;
    uint32_t *path;
    size_t path_len, path_cap;
    bool terminal;
} pchie_puct_pick;
typedef struct {
    pchie_search_config cfg;
    int64_t vloss_weight_q20; /* PCHIE_PUCT_Q20 */
    pchie_puct_node *nodes;
    size_t n_nodes, cap_nodes;
    bool oom;
} pchie_puct_search;

pchie_puct_edge pchie_puct_edge_make(int32_t token, uint32_t prior_q20);
void pchie_puct_init(pchie_puct_search *s);
void pchie_puct_free(pchie_puct_search *s);
bool pchie_puct_reset(pchie_puct_search *s);
/* Deterministic top-K at temperature T; exact ties by splitmix64(node_seed ^ token), then token. Returns the
 * count written to out (caller-sized to at least min(K, n)). */
size_t pchie_puct_priors_from_logits(const float *lg, size_t n, int K, float temp, uint64_t node_seed, pchie_puct_edge *out);
bool pchie_puct_expand(pchie_puct_search *s, uint32_t node, const pchie_puct_edge *edges, size_t n); /* copies */
void pchie_puct_mark_terminal(pchie_puct_search *s, uint32_t node, uint32_t value_q20);
/* *logic_error is set (and false returned) when the root is not expanded. */
bool pchie_puct_select(pchie_puct_search *s, pchie_puct_pick *out, bool *logic_error);
bool pchie_puct_backup(pchie_puct_search *s, const pchie_puct_pick *p, uint32_t value_q20);
uint64_t pchie_puct_digest(const pchie_puct_search *s);
void pchie_puct_pick_init(pchie_puct_pick *p);
void pchie_puct_pick_free(pchie_puct_pick *p);

/* RootNoise / CommitSelector */
bool pchie_root_noise_apply(uint32_t num, uint32_t den, pchie_puct_edge *edges, size_t n, uint64_t root_seed);
int pchie_commit_select(double temperature, const pchie_puct_search *s, uint32_t node); /* -1: no visited child */

/* LogitStats */
typedef struct { const float *logits; size_t n; float max; double log_z, entropy; } pchie_logit_stats;
void pchie_logit_stats_init(pchie_logit_stats *st, const float *logits, size_t n);
double pchie_logit_stats_log_prob(const pchie_logit_stats *st, int32_t token);

/* LeafContext / LogProbLeafEvaluator: V = sigmoid(sum ln P / L^alpha - beta H) * G */
typedef struct {
    uint32_t depth;
    double sum_log_prob, entropy;
    bool gate_pass;
    const float *hidden_state;
    size_t hidden_size;
} pchie_leaf_context;
pchie_leaf_context pchie_leaf_context_default(void);
double pchie_leaf_eval(double alpha, double beta, const pchie_leaf_context *ctx);

/* TurnBoundaryTerminalPolicy: negatives dropped, sorted, unique. */
typedef struct { int32_t *stops; size_t n; } pchie_terminal_policy;
bool pchie_terminal_policy_init(pchie_terminal_policy *p, const int32_t *tokens, size_t n);
void pchie_terminal_policy_free(pchie_terminal_policy *p);
bool pchie_terminal_policy_is_terminal(const pchie_terminal_policy *p, int32_t token);
#endif
