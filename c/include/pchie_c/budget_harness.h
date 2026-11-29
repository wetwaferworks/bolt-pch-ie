/* Bolt PCHIE (C port) - B7 headless node / tick / token budget harness over B1. Port of BudgetHarness.h (7227c05).
 * Serial, deterministic: no mutex, no atomic. The node budget is a per-search PUCT node cap (root included); the tick
 * budget is a deterministic stand-in for wall-clock time (one tick per MCTS iteration started); the token budget caps
 * committed maze actions. Exhaustion appends PCHIE_REC_BUDGET_EXHAUSTED and still returns a best-so-far action. The
 * budget slider UI and a real wall-clock timeout are deferred and fail cleanly.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_BUDGET_HARNESS_H
#define PCHIE_C_BUDGET_HARNESS_H
#include "pchie_c/gauntlet.h"

typedef struct {
    int node_budget, runs, unique_hashes, max_nodes, exhaust_records, off_legal;
    bool reached_exit, pass;
    uint8_t head_sha[32]; bool has_head;
    uint64_t head_fnv;
    size_t chain_length;
    pchie_gauntlet_diff first_diff;
} pchie_budget_row;

typedef struct {
    pchie_budget_row *rows; size_t n_rows;
    bool pass;
    char err[160];
    uint8_t open_head_sha[32]; bool has_open;
    size_t open_chain_length;
    int tick_limit_used, token_limit_used, tick_exhaust_records, token_exhaust_records;
} pchie_budget_result;
void pchie_budget_result_init(pchie_budget_result *r);
void pchie_budget_result_free(pchie_budget_result *r);

#define PCHIE_BUDGET_MAX_CAPS 32
typedef struct {
    uint64_t seed; int width, height;
    int node_budgets[PCHIE_BUDGET_MAX_CAPS]; size_t n_node_budgets; /* default {1, 10, 100, 1000} */
    int runs;                                                         /* default 3 */
} pchie_budget_harness;
void pchie_budget_init(pchie_budget_harness *g);
bool pchie_budget_set_node_budgets(pchie_budget_harness *g, const int *b, size_t n);
bool pchie_budget_run_unit(const pchie_budget_harness *g, pchie_budget_result *out);
bool pchie_budget_run(const pchie_budget_harness *g, pchie_nemo_model *m, pchie_budget_result *out);
bool pchie_budget_run_tick_budget_unit(const pchie_budget_harness *g, int ticks, int runs, pchie_budget_result *out);
bool pchie_budget_run_token_budget_unit(const pchie_budget_harness *g, int tokens, int runs, pchie_budget_result *out);
bool pchie_budget_run_watch_unsupported(pchie_budget_result *out);
bool pchie_budget_run_wallclock_unsupported(pchie_budget_result *out);
bool pchie_budget_run_cuda_unsupported(pchie_budget_result *out);
/* count of records of kind k in a recording chain */
int pchie_gtrace_count_kind(const pchie_gauntlet_trace *t, uint32_t k);
#endif
