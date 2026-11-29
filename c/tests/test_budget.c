/* Bolt PCHIE (C port) - B7 budget and timeout tests. Port of tests/pchie_budget_timeout_test.cpp (7227c05), same
 * output. --unit skips the real section, which loads the GGUF named by PCHIE_MODEL (the tiny Gemma4 fixture on the
 * box). Hashes stay provisional / unlocked. */
#include "pchie_c/budget_harness.h"
#include "pchie_c/gguf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[BUDGET] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static uint64_t fnv_bytes(const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) { h ^= (uint64_t)b[i]; h *= 1099511628211ULL; }
    return h;
}
static bool collide8(const uint8_t *sha, uint64_t fnv) { return memcmp(&fnv, sha, 8) == 0; }
static void hex(const uint8_t *p, size_t n, char *out) { for (size_t i = 0; i < n; ++i) sprintf(out + 2 * i, "%02x", p[i]); out[2 * n] = 0; }
static bool legal_action(int32_t a) {
    return a == PCHIE_ACT_NORTH || a == PCHIE_ACT_SOUTH || a == PCHIE_ACT_EAST || a == PCHIE_ACT_WEST ||
           a == PCHIE_ACT_PICKUP || a == PCHIE_ACT_USE;
}

static void test_unit_node_budgets(void) {
    pchie_headless_maze ref;
    pchie_hm_init(&ref, 1, 16, 16);
    pchie_gauntlet_trace ref_ch;
    pchie_gtrace_init(&ref_ch, false);
    pchie_gtrace_reset(&ref_ch);
    pchie_maze_result rr;
    pchie_maze_result_init(&rr);
    const bool ref_ok = pchie_hm_run_unit(&ref, "", &ref_ch.chain, &rr);
    check(ref_ok && rr.ok && rr.reached_exit, "unit: reference maze seed=1 open run succeeds (within 1.2x BFS)");

    pchie_budget_harness g;
    pchie_budget_init(&g);
    g.seed = 1;
    static const int caps[4] = {1, 10, 100, 1000};
    pchie_budget_set_node_budgets(&g, caps, 4);
    g.runs = 3;
    pchie_budget_result out;
    pchie_budget_result_init(&out);
    const bool ok = pchie_budget_run_unit(&g, &out);
    check(ok && out.pass && out.n_rows == 4, "unit: 3-run gauntlet over node budgets 1,10,100,1000 passes");

    bool rows_ok = out.n_rows == 4;
    uint8_t rh[32];
    const size_t rhn = pchie_chain_head(&ref_ch.chain, rh);
    const bool open_ok = out.has_open && rhn == 32 && memcmp(out.open_head_sha, rh, 32) == 0 &&
                         out.open_chain_length == pchie_gtrace_length(&ref_ch);
    check(open_ok, "unit: unlimited/open run matches the live maze H_bolt and chain length");
    for (size_t i = 0; i < out.n_rows; ++i) {
        const pchie_budget_row *row = &out.rows[i];
        if (!(row->node_budget == caps[i] && row->runs == 3 && row->unique_hashes == 1 && row->pass && row->max_nodes > 0 &&
              row->max_nodes <= row->node_budget && row->exhaust_records >= 1 && row->off_legal == 0 && row->has_head &&
              row->first_diff.index < 0 && row->chain_length > 0))
            rows_ok = false;
        char h[65] = "";
        if (row->has_head) hex(row->head_sha, 32, h);
        printf("[BUDGET] unit nodes=%d max_nodes=%d exhaust=%d exit=%d chain_len=%zu sha=%s\n", row->node_budget,
               row->max_nodes, row->exhaust_records, (int)row->reached_exit, row->chain_length, h);
    }
    check(rows_ok, "unit: each node cap is honored, BudgetExhausted is recorded, 3/3 H_bolt, legal actions");
    if (out.has_open) {
        const uint64_t hfnv = fnv_bytes(out.open_head_sha, 32);
        check(!collide8(out.open_head_sha, hfnv), "unit: open H_bolt FNV-of-SHA != first 8 of SHA-256");
        char h[65];
        hex(out.open_head_sha, 32, h);
        printf("[BUDGET] unit open H_bolt sha256=%s chain_len=%zu (provisional, unlocked)\n", h, out.open_chain_length);
    }

    pchie_budget_harness bad;
    pchie_budget_init(&bad);
    static const int badc[3] = {1, 0, 10};
    pchie_budget_set_node_budgets(&bad, badc, 3);
    bad.runs = 3;
    pchie_budget_result bo;
    pchie_budget_result_init(&bo);
    check(!pchie_budget_run_unit(&bad, &bo) && !bo.pass && strstr(bo.err, "budget"),
          "unit: a non-positive node budget in the list fails cleanly");
    pchie_budget_result_free(&bo);
    pchie_budget_result_free(&out);
    pchie_maze_result_free(&rr);
    pchie_gtrace_free(&ref_ch);
    pchie_hm_free(&ref);
}

static void test_unit_tick_and_token(void) {
    pchie_budget_harness g;
    pchie_budget_init(&g);
    g.seed = 1;
    pchie_budget_result ticks, tokens, t1, k1, z, gap;
    pchie_budget_result_init(&ticks);
    pchie_budget_result_init(&tokens);
    pchie_budget_result_init(&t1);
    pchie_budget_result_init(&k1);
    pchie_budget_result_init(&z);
    pchie_budget_result_init(&gap);
    const bool tok = pchie_budget_run_tick_budget_unit(&g, 8, 3, &ticks);
    check(tok && ticks.pass && ticks.tick_limit_used > 0 && ticks.tick_limit_used <= 8 && ticks.tick_exhaust_records >= 1,
          "unit: tick budget 8 is honored (deterministic, not wall-clock) with BudgetExhausted");
    const bool tnk = pchie_budget_run_token_budget_unit(&g, 5, 3, &tokens);
    check(tnk && tokens.pass && tokens.token_limit_used > 0 && tokens.token_limit_used <= 5 && tokens.token_exhaust_records == 1,
          "unit: token budget 5 is honored (path_length <= 5) with one BudgetExhausted");
    check(tok && ticks.tick_exhaust_records == 1,
          "unit: tick budget 8 records BudgetExhausted once (no double-append after best-so-far)");
    const bool t1ok = pchie_budget_run_tick_budget_unit(&g, 1, 3, &t1);
    check(t1ok && t1.pass && t1.tick_limit_used == 1 && t1.tick_exhaust_records == 1,
          "unit: tick budget 1 uses exactly one tick and records exhaustion once");
    const bool k1ok = pchie_budget_run_token_budget_unit(&g, 1, 3, &k1);
    check(k1ok && k1.pass && k1.token_limit_used == 1 && k1.token_exhaust_records == 1,
          "unit: token budget 1 commits exactly one legal action and records exhaustion once");
    check(!pchie_budget_run_tick_budget_unit(&g, 0, 3, &z) && !z.pass && strstr(z.err, "budget"),
          "unit: a non-positive tick budget fails cleanly");
    check(!pchie_budget_run_watch_unsupported(&gap) && !gap.pass && (strstr(gap.err, "watch") || strstr(gap.err, "slider")),
          "unit: watch / budget-slider UI fails cleanly (not faked)");
    check(!pchie_budget_run_wallclock_unsupported(&gap) && !gap.pass && (strstr(gap.err, "wall") || strstr(gap.err, "clock")),
          "unit: real wall-clock timeout fails cleanly (tick budget is the honest path)");
    check(!pchie_budget_run_cuda_unsupported(&gap) && !gap.pass && strstr(gap.err, "CUDA"),
          "unit: CUDA configuration fails cleanly (not faked)");
}

static uint32_t u32le(const uint8_t *b, size_t n, size_t off) {
    if (off + 4 > n) return 0;
    return (uint32_t)b[off] | ((uint32_t)b[off + 1] << 8) | ((uint32_t)b[off + 2] << 16) | ((uint32_t)b[off + 3] << 24);
}

static void test_unit_adversarial(void) {
    pchie_headless_maze maze;
    pchie_hm_init(&maze, 1, 16, 16);
    maze.node_budget = 1;
    maze.search_budget = 16;
    pchie_gauntlet_trace ch;
    pchie_gtrace_init(&ch, true);
    pchie_maze_result res;
    pchie_maze_result_init(&res);
    (void)pchie_hm_run_unit(&maze, "", &ch.chain, &res);
    bool legal = res.n_actions > 0;
    for (size_t i = 0; i < res.n_actions; ++i)
        if (!legal_action(res.actions[i])) legal = false;
    check(strcmp(res.err, "empty commit") != 0 && res.n_actions > 0 && legal && res.max_nodes == 1 && res.budget_exhausted &&
              res.exhaust_records >= 1,
          "unit: node_budget=1 returns a legal best-so-far (no empty-commit failure)");
    int be = 0;
    bool payload_ok = ch.n == ch.n_payloads;
    for (size_t i = 0; i < ch.n; ++i) {
        if (ch.kinds[i] != PCHIE_REC_BUDGET_EXHAUSTED) continue;
        ++be;
        const uint8_t *p = i < ch.n_payloads ? ch.payloads[i] : NULL;
        const size_t pn = i < ch.n_payloads ? ch.payload_lens[i] : 0;
        if (pn != 12 || u32le(p, pn, 0) != 1u || u32le(p, pn, 4) != 1u || u32le(p, pn, 8) != 1u) payload_ok = false;
    }
    check(be == res.exhaust_records && be == (int)res.n_actions && payload_ok,
          "unit: node_budget=1 appends one BudgetExhausted(reason=nodes,limit=1,used=1) per action");
    pchie_maze_result_free(&res);
    pchie_gtrace_free(&ch);
    pchie_hm_free(&maze);

    pchie_headless_maze tm;
    pchie_hm_init(&tm, 1, 16, 16);
    tm.tick_budget = 8;
    pchie_gauntlet_trace tch;
    pchie_gtrace_init(&tch, true);
    pchie_maze_result tr;
    pchie_maze_result_init(&tr);
    (void)pchie_hm_run_unit(&tm, "", &tch.chain, &tr);
    int te = 0;
    bool tick_payload = true;
    for (size_t i = 0; i < tch.n; ++i) {
        if (tch.kinds[i] != PCHIE_REC_BUDGET_EXHAUSTED) continue;
        ++te;
        const uint8_t *p = i < tch.n_payloads ? tch.payloads[i] : NULL;
        const size_t pn = i < tch.n_payloads ? tch.payload_lens[i] : 0;
        if (pn != 12 || u32le(p, pn, 0) != 2u || u32le(p, pn, 4) != 8u || u32le(p, pn, 8) > 8u) tick_payload = false;
    }
    check(tr.ticks_used == 8 && te == 1 && tick_payload && tr.n_actions > 0,
          "unit: tick budget 8 stops after one best-so-far and one ticks payload");
    pchie_maze_result_free(&tr);
    pchie_gtrace_free(&tch);
    pchie_hm_free(&tm);
}

static uint32_t live_pages(pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}
static void test_real_little_nemo(void) {
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    const char *te = getenv("PCHIE_THREADS"); /* model pool size (default 1); output is the same at every size */
    const int threads = te && atoi(te) > 0 ? atoi(te) : 1;
    if (!pchie_nemo_load(&m, path, threads, &err)) {
        check(false, "real-weight budget: NemotronModel::load(Little Nemo) succeeds");
        printf("[BUDGET] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    pchie_nemo_init_cache(&m, 32, 8, &err);
    const uint32_t live0 = live_pages(&m);
    pchie_budget_harness g;
    pchie_budget_init(&g);
    g.seed = 1;
    static const int caps[2] = {10, 100};
    pchie_budget_set_node_budgets(&g, caps, 2);
    g.runs = 2;
    pchie_budget_result out;
    pchie_budget_result_init(&out);
    const bool ok = pchie_budget_run(&g, &m, &out);
    check(ok && out.pass && out.n_rows == 2, "real Little Nemo: 2-run gauntlet over node budgets 10,100 passes");
    bool rows_ok = out.n_rows == 2;
    for (size_t i = 0; i < out.n_rows; ++i) {
        const pchie_budget_row *row = &out.rows[i];
        if (!(row->runs == 2 && row->unique_hashes == 1 && row->pass && row->max_nodes > 0 &&
              row->max_nodes <= row->node_budget && row->exhaust_records >= 1 && row->off_legal == 0 &&
              row->first_diff.index < 0 && row->has_head))
            rows_ok = false;
        char h[65] = "";
        if (row->has_head) hex(row->head_sha, 32, h);
        printf("[BUDGET] real nodes=%d max_nodes=%d exhaust=%d sha=%s\n", row->node_budget, row->max_nodes,
               row->exhaust_records, h);
    }
    check(rows_ok, "real Little Nemo: each cap is honored, BudgetExhausted recorded, 2/2 H_bolt, legal actions");
    if (out.n_rows && out.rows[0].has_head) {
        const uint64_t hfnv = fnv_bytes(out.rows[0].head_sha, 32);
        check(!collide8(out.rows[0].head_sha, hfnv), "real Little Nemo: H_bolt FNV-of-SHA != first 8 of SHA-256");
        uint64_t first8 = 0;
        memcpy(&first8, out.rows[0].head_sha, 8);
        const bool agree = out.rows[0].head_fnv == first8;
        check(!agree, "real Little Nemo: FNV-1a64 chain head != first 8 bytes of SHA-256 H_bolt");
        if (agree) printf("[BUDGET] ALERT: FNV chain head agrees with first 8 of SHA-256 H_bolt -- report it immediately\n");
    }
    const uint32_t live_end = live_pages(&m);
    check(live_end == live0, "real Little Nemo: no KV page leak after budget runs");
    printf("[BUDGET] live_pages start=%u end=%u\n", live0, live_end);
    pchie_budget_result_free(&out);
    pchie_nemo_free(&m);
}

int main(int argc, char **argv) {
    const bool unit_only = argc > 1 && strcmp(argv[1], "--unit") == 0;
    printf("[BUDGET] budget and timeout tests (headless maze; watch/wall-clock/CUDA deferred)\n");
    test_unit_node_budgets();
    test_unit_tick_and_token();
    test_unit_adversarial();
    if (!unit_only) test_real_little_nemo();
    printf("[BUDGET] budget %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
