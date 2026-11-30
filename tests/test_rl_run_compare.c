/* Bolt PCHIE (C port) - Planner comparison and Query-before-plan run comparers, and the L2 store path guard.
 * Port of tests/rl/pchie_rl_run_compare_test.cpp, same output line for line. Fast checks (no model). Fixtures are
 * the real [RLON] lines from the 2026-11-12 runs (provisional), plus edited copies for the planner-comparison cases.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/run_compare.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int passes = 0, fails = 0;
static void check(bool ok, const char *what) {
    printf("[CMP] %-96s %s\n", what, ok ? "PASS" : "FAIL");
    if (ok) ++passes;
    else ++fails;
}

static char *dup_s(const char *s) {
    size_t n = s ? strlen(s) : 0;
    char *p = (char *)malloc(n + 1);
    if (!p) abort();
    memcpy(p, s ? s : "", n + 1);
    return p;
}
/* Replace the first occurrence of a with b; returns a new buffer (caller frees). */
static char *rep(const char *s, const char *a, const char *b) {
    const char *p = strstr(s, a);
    if (!p) return dup_s(s);
    size_t pre = (size_t)(p - s), al = strlen(a), bl = strlen(b), sl = strlen(s);
    char *o = (char *)malloc(sl - al + bl + 1);
    if (!o) abort();
    memcpy(o, s, pre);
    memcpy(o + pre, b, bl);
    memcpy(o + pre + bl, p + al, sl - pre - al + 1);
    return o;
}
/* Replace every occurrence of from with to. */
static char *relabel(const char *s, const char *from, const char *to) {
    char *cur = dup_s(s);
    size_t fl = strlen(from), tl = strlen(to);
    for (;;) {
        char *p = strstr(cur, from);
        if (!p) return cur;
        size_t pre = (size_t)(p - cur), sl = strlen(cur);
        char *n = (char *)malloc(sl - fl + tl + 1);
        if (!n) abort();
        memcpy(n, cur, pre);
        memcpy(n + pre, to, tl);
        memcpy(n + pre + tl, p + fl, sl - pre - fl + 1);
        free(cur);
        cur = n;
    }
}

static const char *kFlags0 =
    "fork_score=0 fork_horizon=2 fork_budget=0 belief=0 vision_only=0 options=0 options_set= symbolic_peer=0 "
    "symbolic_weight_q20=0 verifier=0 verifier_mode=record";

static char *start_line(const char *label, int engaged, const char *f, int steps, int budget) {
    pchie_buf b;
    pchie_buf_init(&b);
    if (!pchie_buf_printf(&b, "[RLON] start maze=b1 label=%s engaged=%d flags={%s %s} poison=0 steps=%d budget=%d ctx=256\n",
                          label, engaged, f, kFlags0, steps, budget))
        abort();
    char *o = dup_s(pchie_buf_cstr(&b));
    pchie_buf_free(&b);
    return o;
}
static char *cat3(const char *a, const char *b, const char *c) {
    size_t na = strlen(a), nb = strlen(b), nc = strlen(c);
    char *o = (char *)malloc(na + nb + nc + 1);
    if (!o) abort();
    memcpy(o, a, na);
    memcpy(o + na, b, nb);
    memcpy(o + na + nb, c, nc + 1);
    return o;
}

static const char kL1EmptyBody[] =
    "[RLON] workers=2 (multithreaded build)\n";
static const char kL1EmptyRest[] =
    "[RLON] result maze=b1 label=b1_L1_qbp_empty_s25b8 ok=0 exit=0 path=0 err=step budget bfs_start=50 bfs_remaining_posthoc=49 have_key=0 door_open=0 in_pit=0 unique_cells=2 mirror_refused=0\n"
    "[RLON] tokens label=b1_L1_qbp_empty_s25b8 actions_sha256=199f76a0a06c224c8ab9204539b0218dd12618013763f34ed1328b32b0a7fb9f h_world_sha256= chain_head=2d4695244c08023b1704c6a966d5a7b2d06667a6652f3df0a52848fa75770ff3 side_log_sha256= tree_digest=950e4288aa4da13d\n"
    "[RLON] stats label=b1_L1_qbp_empty_s25b8 decisions=25 oracle_calls=0 model_forwards=3020 leaf_evals=200 cache_hits=0 gate_fail_closed=0 mem_q=25 mem_hit=0 mem_miss=25 mem_rej=0 tuples=25 tuple_side_head=735f68dc09c50aa779f249d8be067f4aeb07f696aac7aef17dde9a2252424615 qbp_side_head=536ed7f23d44e4afb3cecf9707b1a972942631c21abcd662f3a26f87eb08632e max_ctx_used=182 wall_s=1542.5\n"
    "[RLON] g5 label=b1_L1_qbp_empty_s25b8 tuples_rehash=PASS live_pages_end=0\n";
static const char kL1SeededRest[] =
    "[RLON] result maze=b1 label=b1_L1_qbp_seeded_s25b8 ok=0 exit=0 path=0 err=step budget bfs_start=50 bfs_remaining_posthoc=49 have_key=0 door_open=0 in_pit=0 unique_cells=2 mirror_refused=0\n"
    "[RLON] tokens label=b1_L1_qbp_seeded_s25b8 actions_sha256=199f76a0a06c224c8ab9204539b0218dd12618013763f34ed1328b32b0a7fb9f h_world_sha256= chain_head=edb81f7faa4f0559e512e828ecf034e6a89a9b8959ab6e5c4c59f691e65f6fcb side_log_sha256= tree_digest=0353b5bff294b474\n"
    "[RLON] stats label=b1_L1_qbp_seeded_s25b8 decisions=25 oracle_calls=0 model_forwards=2888 leaf_evals=200 cache_hits=0 gate_fail_closed=0 mem_q=25 mem_hit=25 mem_miss=0 mem_rej=0 tuples=25 tuple_side_head=542606ebf81eb44510d74d139aef69038abae190ccf7d6d01e60be37f9dac779 qbp_side_head=8212e308d7244709056fa3bfd0f8bab2ad830b255de8edf7a881332d4fcd4514 max_ctx_used=179 wall_s=1481.4\n"
    "[RLON] g5 label=b1_L1_qbp_seeded_s25b8 tuples_rehash=PASS live_pages_end=0\n";
static const char kNullSeededRest[] =
    "[RLON] result maze=b1 label=b1_null_qbp_seeded_s25b8 ok=0 exit=0 path=0 err=step budget bfs_start=50 bfs_remaining_posthoc=49 have_key=0 door_open=0 in_pit=0 unique_cells=2 mirror_refused=0\n"
    "[RLON] tokens label=b1_null_qbp_seeded_s25b8 actions_sha256=199f76a0a06c224c8ab9204539b0218dd12618013763f34ed1328b32b0a7fb9f h_world_sha256= chain_head=608f7ff4b3194d0d2ccf011aaf982bf31f0453de4f99ff0f0d4277b2c14e2d51 side_log_sha256= tree_digest=021fe0ad7757f92c\n"
    "[RLON] stats label=b1_null_qbp_seeded_s25b8 decisions=25 oracle_calls=0 model_forwards=2288 leaf_evals=200 cache_hits=0 gate_fail_closed=0 mem_q=25 mem_hit=25 mem_miss=0 mem_rej=0 tuples=25 tuple_side_head=8c5fae9f38ea87eba007b2430a2161f487e8606516aefabe01be5685a9912f50 qbp_side_head=8988c695e016a6dfe9d74a2b43b8ed392f0cb716152172aeba4155c952096566 max_ctx_used=176 wall_s=1157.5\n"
    "[RLON] g5 label=b1_null_qbp_seeded_s25b8 tuples_rehash=PASS live_pages_end=0\n";
static const char kOracleRest[] =
    "[RLON] result maze=b1 label=b1_oracle_s60b16 ok=1 exit=1 path=50 err= bfs_start=50 bfs_remaining_posthoc=0 have_key=1 door_open=1 in_pit=0 unique_cells=49 mirror_refused=0\n"
    "[RLON] tokens label=b1_oracle_s60b16 actions_sha256=0c21184625c3c03b8cfb4259213604f731098618cbbb578e0473eaa44333aa4e h_world_sha256=457668e71e112ab1fee54d08220ad5dc445245f53a1a91390c95d8c324be8ec5 chain_head=05f42ccc5b7ae53d06e99c3c3eb42585ee4016873fa86fb345c2553fbe8b9ae0 side_log_sha256= tree_digest=0000000000000000\n"
    "[RLON] stats label=b1_oracle_s60b16 decisions=0 oracle_calls=0 model_forwards=0 leaf_evals=0 cache_hits=0 gate_fail_closed=0 mem_q=0 mem_hit=0 mem_miss=0 mem_rej=0 tuples=0 tuple_side_head=0000000000000000000000000000000000000000000000000000000000000000 qbp_side_head=0000000000000000000000000000000000000000000000000000000000000000 max_ctx_used=0 wall_s=13.1\n"
    "[RLON] g5 label=b1_oracle_s60b16 tuples_rehash=PASS live_pages_end=0\n";

static char *make_l1_empty(void) {
    char *st = start_line("b1_L1_qbp_empty_s25b8", 1, "puct_model=1 puct_prior=model puct_value=model qbp=1 qbp_write=0 qbp_min_truth=sim", 25, 8);
    char *mid = cat3(kL1EmptyBody, st, kL1EmptyRest);
    free(st);
    return mid;
}
static char *make_l1_seeded(void) {
    char *st = start_line("b1_L1_qbp_seeded_s25b8", 1, "puct_model=1 puct_prior=model puct_value=model qbp=1 qbp_write=0 qbp_min_truth=sim", 25, 8);
    char *mid = cat3(kL1EmptyBody, st, kL1SeededRest);
    free(st);
    return mid;
}
static char *make_null_seeded(void) {
    char *st = start_line("b1_null_qbp_seeded_s25b8", 1, "puct_model=0 puct_prior=model puct_value=null qbp=1 qbp_write=0 qbp_min_truth=sim", 25, 8);
    char *mid = cat3(kL1EmptyBody, st, kNullSeededRest);
    free(st);
    return mid;
}
static char *make_oracle(void) {
    char *st = start_line("b1_oracle_s60b16", 0, "puct_model=0 puct_prior=current puct_value=oracle qbp=0 qbp_write=0 qbp_min_truth=sim", 60, 16);
    char *mid = cat3(st, kOracleRest, "");
    free(st);
    return mid;
}
static char *make_l1_partial(void) {
    return start_line("b1_L1_s60b16", 1, "puct_model=1 puct_prior=model puct_value=model qbp=0 qbp_write=0 qbp_min_truth=sim", 60, 16);
}
/* Edited copies of the L1 empty-store run turned into s60b16 runs without L2 (qbp=0). */
static char *as13(const char *s, const char *label) {
    char *a = relabel(s, "b1_L1_qbp_empty_s25b8", label);
    char *b = rep(a, "steps=25 budget=8", "steps=60 budget=16");
    free(a);
    char *c = rep(b, "qbp=1 qbp_write=0", "qbp=0 qbp_write=0");
    free(b);
    char *d = rep(c, "mem_q=25 mem_hit=0 mem_miss=25", "mem_q=0 mem_hit=0 mem_miss=0");
    free(c);
    char *e = rep(d, "qbp_side_head=536ed7f23d44e4afb3cecf9707b1a972942631c21abcd662f3a26f87eb08632e",
                  "qbp_side_head=0000000000000000000000000000000000000000000000000000000000000000");
    free(d);
    return e;
}
static char *as_null(const char *s) {
    return rep(s, "puct_model=1 puct_prior=model puct_value=model", "puct_model=0 puct_prior=model puct_value=null");
}

int main(void) {
    char *kL1Empty = make_l1_empty();
    char *kL1Seeded = make_l1_seeded();
    char *kNullSeeded = make_null_seeded();
    char *kOracle = make_oracle();
    char *kL1Partial = make_l1_partial();

    pchie_rlon_run e, seeded, nul_s, partial;
    pchie_rlon_run_init(&e);
    pchie_rlon_run_init(&seeded);
    pchie_rlon_run_init(&nul_s);
    pchie_rlon_run_init(&partial);
    pchie_parse_rlon_log(kL1Empty, &e);
    check(pchie_rlon_complete(&e) && strcmp(pchie_rlon_label(&e), "b1_L1_qbp_empty_s25b8") == 0 &&
              strcmp(pchie_rlon_get(&e.flags, "qbp"), "1") == 0 && strcmp(pchie_rlon_get(&e.start, "budget"), "8") == 0,
          "parser: start line, flags block and settings");
    check(strcmp(pchie_rlon_get(&e.result, "err"), "step budget") == 0 && pchie_rlon_num(&e.result, "bfs_start", -1) == 50 &&
              pchie_rlon_progress(&e) == 1,
          "parser: a value with a space (err=step budget) does not swallow the next key");
    check(pchie_rlon_num(&e.stats, "model_forwards", -1) == 3020 && strcmp(pchie_rlon_get(&e.g5, "tuples_rehash"), "PASS") == 0,
          "parser: stats and g5 lines");
    pchie_parse_rlon_log(kL1Partial, &partial);
    check(!pchie_rlon_complete(&partial), "parser: a cancelled run (start line only) is incomplete");

    pchie_parse_rlon_log(kL1Seeded, &seeded);
    pchie_parse_rlon_log(kNullSeeded, &nul_s);
    pchie_compare_verdict v15;
    pchie_compare_verdict_init(&v15);
    pchie_judge_l2_qbp(&seeded, &e, &nul_s, &v15);
    for (size_t i = 0; i < v15.n_lines; ++i) printf("    %s\n", v15.lines[i]);
    check(v15.valid && v15.verdict && strcmp(v15.verdict, "L2_ENGAGED_WALK_UNCHANGED") == 0 && v15.exit_code == 0,
          "1.5 real 2026-11-12 logs: L2 engaged on the side chain, hits did not change the walk");
    bool has_pct = false;
    for (size_t i = 0; i < v15.n_lines; ++i)
        if (strstr(v15.lines[i], "(-4.4%)")) has_pct = true;
    check(has_pct, "1.5 report: seeded store cut model forwards by 4.4% against the empty store");

    pchie_compare_verdict bad;
    pchie_compare_verdict_init(&bad);
    pchie_judge_l2_qbp(&e, &e, &nul_s, &bad);
    check(!bad.valid, "1.5: an empty store passed off as the seeded run is INVALID (no hits)");
    pchie_compare_verdict_free(&bad);

    char *w1 = rep(kL1Seeded, "qbp_write=0", "qbp_write=1");
    pchie_rlon_run r1;
    pchie_rlon_run_init(&r1);
    pchie_parse_rlon_log(w1, &r1);
    pchie_compare_verdict_init(&bad);
    pchie_judge_l2_qbp(&r1, &e, &nul_s, &bad);
    check(!bad.valid, "1.5: mid-run store writes (qbp_write=1) are INVALID");
    pchie_compare_verdict_free(&bad);
    pchie_rlon_run_free(&r1);
    free(w1);

    char *w2 = rep(kL1Seeded, "qbp_side_head=8212e308d7244709056fa3bfd0f8bab2ad830b255de8edf7a881332d4fcd4514",
                   "qbp_side_head=0000000000000000000000000000000000000000000000000000000000000000");
    pchie_rlon_run r2;
    pchie_rlon_run_init(&r2);
    pchie_parse_rlon_log(w2, &r2);
    pchie_compare_verdict_init(&bad);
    pchie_judge_l2_qbp(&r2, &e, &nul_s, &bad);
    check(!bad.valid, "query-before-plan: no L2 record on the scratch side chain is INVALID");
    pchie_compare_verdict_free(&bad);
    pchie_rlon_run_free(&r2);
    free(w2);

    char *w3a = rep(kL1Seeded, "actions_sha256=199f", "actions_sha256=aaaa");
    char *w3 = rep(w3a, "bfs_remaining_posthoc=49", "bfs_remaining_posthoc=40");
    free(w3a);
    pchie_rlon_run r3;
    pchie_rlon_run_init(&r3);
    pchie_parse_rlon_log(w3, &r3);
    pchie_compare_verdict v15c;
    pchie_compare_verdict_init(&v15c);
    pchie_judge_l2_qbp(&r3, &e, &nul_s, &v15c);
    check(v15c.valid && v15c.verdict && strcmp(v15c.verdict, "L2_ENGAGED_WALK_CHANGED") == 0,
          "1.5: a seeded walk that differs is reported as changed");
    pchie_compare_verdict_free(&v15c);
    pchie_rlon_run_free(&r3);
    free(w3);

    pchie_rlon_run orc;
    pchie_rlon_run_init(&orc);
    pchie_parse_rlon_log(kOracle, &orc);
    char *l1s = as13(kL1Empty, "b1_L1_s60b16");
    char *tmpn = as13(kL1Empty, "b1_null_s60b16");
    char *nuls = as_null(tmpn);
    free(tmpn);
    pchie_rlon_run l1, nul;
    pchie_rlon_run_init(&l1);
    pchie_rlon_run_init(&nul);
    pchie_parse_rlon_log(l1s, &l1);
    pchie_parse_rlon_log(nuls, &nul);
    pchie_compare_verdict same;
    pchie_compare_verdict_init(&same);
    pchie_judge_l1_separation(&l1, &nul, &orc, &same);
    for (size_t i = 0; i < same.n_lines; ++i) printf("    %s\n", same.lines[i]);
    check(same.valid && same.verdict && strcmp(same.verdict, "NO_SEPARATION_SAME_WALK") == 0 && same.stop_and_report &&
              same.exit_code == 10,
          "1.3: L1 and null commit the same walk -> no separation, STOP AND REPORT (exit 10)");

    char *bet_a = rep(l1s, "actions_sha256=199f", "actions_sha256=bbbb");
    char *better = rep(bet_a, "bfs_remaining_posthoc=49", "bfs_remaining_posthoc=30");
    free(bet_a);
    pchie_rlon_run rb;
    pchie_rlon_run_init(&rb);
    pchie_parse_rlon_log(better, &rb);
    pchie_compare_verdict sep;
    pchie_compare_verdict_init(&sep);
    pchie_judge_l1_separation(&rb, &nul, &orc, &sep);
    check(sep.valid && sep.verdict && strcmp(sep.verdict, "SEPARATED") == 0 && !sep.stop_and_report && sep.exit_code == 0,
          "1.3: L1 gets further than null -> SEPARATED (exit 0)");
    pchie_compare_verdict_free(&sep);

    char *worse = rep(l1s, "actions_sha256=199f", "actions_sha256=cccc");
    pchie_rlon_run rw;
    pchie_rlon_run_init(&rw);
    pchie_parse_rlon_log(worse, &rw);
    pchie_compare_verdict nb;
    pchie_compare_verdict_init(&nb);
    pchie_judge_l1_separation(&rw, &nul, &orc, &nb);
    check(nb.valid && nb.verdict && strcmp(nb.verdict, "NO_SEPARATION_NOT_BETTER") == 0 && nb.stop_and_report,
          "1.3: a different walk with no extra progress is not separation -> STOP AND REPORT");
    pchie_compare_verdict_free(&nb);
    pchie_rlon_run_free(&rw);
    free(worse);

    pchie_compare_verdict_init(&bad);
    pchie_judge_l1_separation(&partial, &nul, &orc, &bad);
    check(!bad.valid, "1.3: a cancelled L1 run is INVALID, never read as a result");
    pchie_compare_verdict_free(&bad);

    char *oc = rep(better, "oracle_calls=0", "oracle_calls=7");
    pchie_rlon_run ro;
    pchie_rlon_run_init(&ro);
    pchie_parse_rlon_log(oc, &ro);
    pchie_compare_verdict_init(&bad);
    pchie_judge_l1_separation(&ro, &nul, &orc, &bad);
    check(!bad.valid, "1.3: L1 that called the oracle is INVALID");
    pchie_compare_verdict_free(&bad);
    pchie_rlon_run_free(&ro);
    free(oc);

    char *mb = rep(better, "budget=16", "budget=8");
    pchie_rlon_run rm;
    pchie_rlon_run_init(&rm);
    pchie_parse_rlon_log(mb, &rm);
    pchie_compare_verdict_init(&bad);
    pchie_judge_l1_separation(&rm, &nul, &orc, &bad);
    check(!bad.valid, "1.3: mismatched budget between L1 and null is INVALID");
    pchie_compare_verdict_free(&bad);
    pchie_rlon_run_free(&rm);
    free(mb);

    pchie_compare_verdict_init(&bad);
    pchie_judge_l1_separation(&rb, &rb, &orc, &bad);
    check(!bad.valid, "1.3: the null slot must hold a null-value run");
    pchie_compare_verdict_free(&bad);

    char *rh = rep(better, "tuples_rehash=PASS", "tuples_rehash=FAIL");
    pchie_rlon_run rr;
    pchie_rlon_run_init(&rr);
    pchie_parse_rlon_log(rh, &rr);
    pchie_compare_verdict_init(&bad);
    pchie_judge_l1_separation(&rr, &nul, &orc, &bad);
    check(!bad.valid, "1.3: a run whose sealed tuples do not re-hash is INVALID");
    pchie_compare_verdict_free(&bad);
    pchie_rlon_run_free(&rr);
    free(rh);

    char why[256];
    check(pchie_mem_path_under_scratch("X:/pchie-runs/rl", "X:/pchie-runs/rl/scratch/rl/mem/b1_seed_official.jsonl", why, sizeof why),
          "store guard: a store under <root>/scratch/rl/mem/ is allowed");
    check(pchie_mem_path_under_scratch("X:\\pchie-runs\\rl", "x:/pchie-runs/rl/scratch/rl/mem/x.jsonl", why, sizeof why),
          "store guard: slashes and drive-letter case are normalized");
    check(!pchie_mem_path_under_scratch("X:/pchie-runs/rl", "X:/pchie-runs/rl/scratch/rl/mem/../../official.jsonl", why, sizeof why),
          "store guard: .. is refused");
    check(!pchie_mem_path_under_scratch("X:/pchie-runs/rl", "Y:/other/records/plan_memory.jsonl", why, sizeof why),
          "store guard: a store outside the scratch tree is refused");
    check(!pchie_mem_path_under_scratch("X:/pchie-runs/rl", "X:/pchie-runs/rl/scratch/rl/mem/", why, sizeof why),
          "store guard: the folder itself is not a store");

    printf("RUN-COMPARE: %d passed, %d failed\n", passes, fails);

    pchie_compare_verdict_free(&v15);
    pchie_compare_verdict_free(&same);
    pchie_rlon_run_free(&e);
    pchie_rlon_run_free(&seeded);
    pchie_rlon_run_free(&nul_s);
    pchie_rlon_run_free(&partial);
    pchie_rlon_run_free(&orc);
    pchie_rlon_run_free(&l1);
    pchie_rlon_run_free(&nul);
    pchie_rlon_run_free(&rb);
    free(kL1Empty);
    free(kL1Seeded);
    free(kNullSeeded);
    free(kOracle);
    free(kL1Partial);
    free(l1s);
    free(nuls);
    free(better);
    return fails ? 1 : 0;
}
