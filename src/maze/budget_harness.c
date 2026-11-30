/* Bolt PCHIE (C port) - B7 budget harness (BudgetHarness.h, 7227c05). See budget_harness.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/budget_harness.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void pchie_budget_result_init(pchie_budget_result *r) { memset(r, 0, sizeof *r); }
void pchie_budget_result_free(pchie_budget_result *r) {
    free(r->rows);
    pchie_budget_result_init(r);
}
void pchie_budget_init(pchie_budget_harness *g) {
    memset(g, 0, sizeof *g);
    g->seed = 1;
    g->width = 16;
    g->height = 16;
    static const int def[4] = {1, 10, 100, 1000};
    memcpy(g->node_budgets, def, sizeof def);
    g->n_node_budgets = 4;
    g->runs = 3;
}
bool pchie_budget_set_node_budgets(pchie_budget_harness *g, const int *b, size_t n) {
    if (n > PCHIE_BUDGET_MAX_CAPS) return false;
    if (n) memcpy(g->node_budgets, b, n * sizeof *b);
    g->n_node_budgets = n;
    return true;
}
static bool fail(pchie_budget_result *out, const char *msg) {
    pchie_budget_result_free(out);
    snprintf(out->err, sizeof out->err, "%s", msg);
    return false;
}
bool pchie_budget_run_watch_unsupported(pchie_budget_result *out) {
    return fail(out, "watch mode / budget-slider UI is not built (deferred to the in-engine pilot). Not faked.");
}
bool pchie_budget_run_wallclock_unsupported(pchie_budget_result *out) {
    return fail(out, "real wall-clock timeout is not used (it would make H_bolt non-deterministic). "
                     "The honest path is a tick budget. Not faked.");
}
bool pchie_budget_run_cuda_unsupported(pchie_budget_result *out) {
    return fail(out, "CUDA budget run is not built (PCHIE_CUDA=OFF; no GPU path). Not faked.");
}

static bool legal_action(int32_t a) {
    return a == PCHIE_ACT_NORTH || a == PCHIE_ACT_SOUTH || a == PCHIE_ACT_EAST || a == PCHIE_ACT_WEST ||
           a == PCHIE_ACT_PICKUP || a == PCHIE_ACT_USE;
}
static int off_legal_count(const int32_t *a, size_t n) {
    int k = 0;
    for (size_t i = 0; i < n; ++i)
        if (!legal_action(a[i])) ++k;
    return k;
}
int pchie_gtrace_count_kind(const pchie_gauntlet_trace *t, uint32_t k) {
    int n = 0;
    for (size_t i = 0; i < t->n; ++i)
        if (t->kinds[i] == k) ++n;
    return n;
}
static int unique_count(const uint8_t (*hs)[32], size_t n) {
    int u = 0;
    for (size_t i = 0; i < n; ++i) {
        bool seen = false;
        for (size_t j = 0; j < i && !seen; ++j) seen = memcmp(hs[j], hs[i], 32) == 0;
        if (!seen) ++u;
    }
    return u;
}

static void run_one(const pchie_budget_harness *g, pchie_nemo_model *model, int node_budget, int tick_budget,
                    int token_budget, pchie_gauntlet_trace *ch, pchie_maze_result *res) {
    pchie_gtrace_reset(ch);
    pchie_headless_maze maze;
    pchie_hm_init(&maze, g->seed, g->width, g->height);
    if (node_budget > 0) {
        maze.node_budget = node_budget;
        maze.search_budget = node_budget < 16 ? 16 : node_budget;
    }
    if (tick_budget > 0) maze.tick_budget = tick_budget;
    if (token_budget > 0) maze.token_budget = token_budget;
    /* a tight cap may not reach the exit; B7 still reads the result */
    (void)(model ? pchie_hm_run(&maze, model, "", &ch->chain, res) : pchie_hm_run_unit(&maze, "", &ch->chain, res));
    pchie_hm_free(&maze);
}

static bool run_nodes(const pchie_budget_harness *g, pchie_nemo_model *model, pchie_budget_result *out) {
    pchie_budget_result_free(out);
    if (g->runs <= 0) return fail(out, "runs must be positive");
    for (size_t i = 0; i < g->n_node_budgets; ++i)
        if (g->node_budgets[i] <= 0) return fail(out, "node budget must be positive");

    pchie_gauntlet_trace open_ch;
    pchie_gtrace_init(&open_ch, true);
    pchie_maze_result open_res;
    pchie_maze_result_init(&open_res);
    pchie_headless_maze open;
    pchie_hm_init(&open, g->seed, g->width, g->height);
    const bool ook = model ? pchie_hm_run(&open, model, "", &open_ch.chain, &open_res)
                           : pchie_hm_run_unit(&open, "", &open_ch.chain, &open_res);
    pchie_hm_free(&open);
    if (!ook || !open_res.ok) {
        char e[160];
        snprintf(e, sizeof e, "%s", open_res.err[0] ? open_res.err : "open maze failed");
        pchie_maze_result_free(&open_res);
        pchie_gtrace_free(&open_ch);
        return fail(out, e);
    }
    pchie_chain_head(&open_ch.chain, out->open_head_sha);
    out->has_open = true;
    out->open_chain_length = pchie_gtrace_length(&open_ch);
    pchie_maze_result_free(&open_res);
    pchie_gtrace_free(&open_ch);

    out->rows = calloc(g->n_node_budgets ? g->n_node_budgets : 1, sizeof *out->rows);
    uint8_t (*hashes)[32] = malloc((size_t)g->runs * sizeof *hashes);
    if (!out->rows || !hashes) { free(hashes); return fail(out, "out of memory"); }
    bool all_ok = true;
    for (size_t bi = 0; bi < g->n_node_budgets; ++bi) {
        const int cap = g->node_budgets[bi];
        pchie_budget_row *row = &out->rows[out->n_rows];
        memset(row, 0, sizeof *row);
        row->node_budget = cap;
        row->runs = g->runs;
        row->first_diff.index = -1;
        pchie_gauntlet_trace first_ch;
        pchie_gtrace_init(&first_ch, true);
        for (int r = 0; r < g->runs; ++r) {
            pchie_gauntlet_trace ch;
            pchie_gtrace_init(&ch, true);
            pchie_maze_result res;
            pchie_maze_result_init(&res);
            run_one(g, model, cap, 0, 0, &ch, &res);
            pchie_chain_head(&ch.chain, hashes[r]);
            const int exhaust = pchie_gtrace_count_kind(&ch, PCHIE_REC_BUDGET_EXHAUSTED);
            const int off = off_legal_count(res.actions, res.n_actions);
            if (res.max_nodes > row->max_nodes) row->max_nodes = res.max_nodes;
            bool keep = false;
            if (r == 0) {
                memcpy(row->head_sha, hashes[r], 32);
                row->has_head = true;
                row->head_fnv = pchie_gtrace_fnv_head_u64(&ch);
                row->chain_length = pchie_gtrace_length(&ch);
                row->exhaust_records = exhaust;
                row->reached_exit = res.reached_exit;
                keep = true; /* first_ch = ch (moved: the observer context is rebound below) */
            } else if (row->first_diff.index < 0) {
                row->first_diff = pchie_gauntlet_first_diff(&first_ch, &ch);
            }
            row->off_legal += off;
            if (res.max_nodes > cap) all_ok = false;
            pchie_maze_result_free(&res);
            if (keep) {
                pchie_gtrace_free(&first_ch);
                first_ch = ch;
                first_ch.chain.observer_ctx = &first_ch;
            } else {
                pchie_gtrace_free(&ch);
            }
        }
        pchie_gtrace_free(&first_ch);
        row->unique_hashes = unique_count((const uint8_t (*)[32])hashes, (size_t)g->runs);
        row->pass = row->unique_hashes == 1 && row->max_nodes > 0 && row->max_nodes <= cap && row->exhaust_records >= 1 &&
                    row->off_legal == 0 && row->first_diff.index < 0 && row->has_head;
        if (!row->pass) all_ok = false;
        ++out->n_rows;
    }
    free(hashes);
    out->pass = all_ok && out->n_rows == g->n_node_budgets;
    if (!out->pass && !out->err[0]) snprintf(out->err, sizeof out->err, "node budget mismatch");
    return out->pass;
}
bool pchie_budget_run_unit(const pchie_budget_harness *g, pchie_budget_result *out) { return run_nodes(g, NULL, out); }
bool pchie_budget_run(const pchie_budget_harness *g, pchie_nemo_model *m, pchie_budget_result *out) {
    return run_nodes(g, m, out);
}

static bool run_tick_or_token(const pchie_budget_harness *g, pchie_nemo_model *model, int ticks, int tokens, int runs,
                              pchie_budget_result *out) {
    pchie_budget_result_free(out);
    if (runs <= 0) return fail(out, "runs must be positive");
    if (ticks <= 0 && tokens <= 0) return fail(out, "budget must be positive");
    uint8_t (*hashes)[32] = malloc((size_t)runs * sizeof *hashes);
    if (!hashes) return fail(out, "out of memory");
    int max_used = 0, exhaust = 0, off = 0;
    bool cap_ok = true;
    for (int r = 0; r < runs; ++r) {
        pchie_gauntlet_trace ch;
        pchie_gtrace_init(&ch, true);
        pchie_maze_result res;
        pchie_maze_result_init(&res);
        run_one(g, model, 0, ticks, tokens, &ch, &res);
        pchie_chain_head(&ch.chain, hashes[r]);
        const int ex = pchie_gtrace_count_kind(&ch, PCHIE_REC_BUDGET_EXHAUSTED);
        if (r == 0) exhaust = ex;
        off += off_legal_count(res.actions, res.n_actions);
        if (ticks > 0) {
            if (res.ticks_used > max_used) max_used = res.ticks_used;
            if (res.ticks_used > ticks) cap_ok = false;
        }
        if (tokens > 0) {
            if (res.path_length > max_used) max_used = res.path_length;
            if ((int)res.n_actions > tokens) cap_ok = false;
        }
        pchie_maze_result_free(&res);
        pchie_gtrace_free(&ch);
    }
    if (ticks > 0) {
        out->tick_limit_used = max_used;
        out->tick_exhaust_records = exhaust;
    }
    if (tokens > 0) {
        out->token_limit_used = max_used;
        out->token_exhaust_records = exhaust;
    }
    out->pass = cap_ok && unique_count((const uint8_t (*)[32])hashes, (size_t)runs) == 1 && exhaust >= 1 && off == 0;
    free(hashes);
    if (!out->pass && !out->err[0]) snprintf(out->err, sizeof out->err, "tick/token budget mismatch");
    return out->pass;
}
bool pchie_budget_run_tick_budget_unit(const pchie_budget_harness *g, int ticks, int runs, pchie_budget_result *out) {
    return run_tick_or_token(g, NULL, ticks, 0, runs, out);
}
bool pchie_budget_run_token_budget_unit(const pchie_budget_harness *g, int tokens, int runs, pchie_budget_result *out) {
    return run_tick_or_token(g, NULL, 0, tokens, runs, out);
}
