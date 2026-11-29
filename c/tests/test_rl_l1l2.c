/* Bolt PCHIE (C port) - L1/L2/sealed-tuple flags-on ablations (port of tests/rl/pchie_rl_l1l2_test.cpp, 7227c05).
 * Official runners never build or run this. --unit (or no mode flag) is the no-model CTest; stdout is
 * byte-identical to build-orig/pchie_rl_l1l2_test --unit when --root matches.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/chain.h"
#include "pchie_c/gate.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/maze_rl.h"
#include "pchie_c/mirror_sim.h"
#include "pchie_c/rl.h"
#include "pchie_c/rl_flags.h"
#include "pchie_c/rl_layers.h"
#include "pchie_c/run_compare.h"
#include "pchie_c/scaled_pit_maze.h"
#include "pchie_c/sha256.h"
#include "pchie_c/stageb.h"
#include "pchie_c/stageb_maze.h"
#include "pchie_c/trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0755)
#endif

static char g_root[1024];
static int g_fail = 0;

static void check(bool ok, const char *what) {
    printf("[RLON] %-92s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void hex32(const uint8_t *p, char out[65]) { pchie_rl_to_hex(p, 32, out); }
static void sha_actions(const int32_t *a, size_t n, char out[65]) {
    pchie_buf b;
    pchie_buf_init(&b);
    for (size_t i = 0; i < n; ++i) pchie_rl_append_i32(&b, a[i]);
    uint8_t h[32];
    pchie_sha256(b.data, b.len, h);
    hex32(h, out);
    pchie_buf_free(&b);
}
static void mkdirs(const char *path) {
    char buf[1200];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; ++p) {
        if (*p == '/' || *p == '\\') {
            const char c = *p;
            *p = 0;
            MKDIR(buf);
            *p = c;
        }
    }
    MKDIR(buf);
}
static void scratch(const char *rel, char *out, size_t cap) { snprintf(out, cap, "%s/scratch/rl/%s", g_root, rel); }
static void default_root(void) {
    const char *tmp = getenv("TMPDIR");
#if defined(_WIN32)
    if (!tmp || !tmp[0]) tmp = getenv("TEMP");
#endif
    if (!tmp || !tmp[0]) tmp = "/tmp";
    snprintf(g_root, sizeof g_root, "%s/pchie-rl-l1l2", tmp);
}

typedef struct {
    char actions[65], world[65], chain[65], side[65];
    uint64_t digest;
    int path;
    bool ok, exit;
    char err[160];
} Tok;
static void tok_clear(Tok *t) { memset(t, 0, sizeof *t); }
static bool same_tok(const Tok *a, const Tok *b) {
    return strcmp(a->actions, b->actions) == 0 && strcmp(a->world, b->world) == 0 && strcmp(a->chain, b->chain) == 0 &&
           strcmp(a->side, b->side) == 0 && a->ok == b->ok;
}
static void print_tok(const char *tag, const Tok *t) {
    printf("[RLON] %s ok=%d exit=%d path=%d err=%s actions=%s world=%s chain=%s side=%s digest=%016llx\n", tag, (int)t->ok,
           (int)t->exit, t->path, t->err, t->actions, t->world, t->chain, t->side, (unsigned long long)t->digest);
}

static Tok b1_unit(uint64_t seed, pchie_maze_rl *r, pchie_maze_result *keep) {
    pchie_headless_maze m;
    pchie_hm_init(&m, seed, 16, 16);
    m.search_budget = 16;
    pchie_maze_rl_hook hook;
    if (r) {
        hook = pchie_maze_rl_hm_hook(r);
        m.rl = &hook;
    }
    pchie_hash_chain ch;
    pchie_chain_init_sha256(&ch);
    pchie_maze_result out;
    pchie_maze_result_init(&out);
    if (r) pchie_maze_rl_begin_run(r);
    const bool ok = pchie_hm_run_unit(&m, "", &ch, &out);
    if (r) pchie_maze_rl_end_run(r);
    Tok t;
    tok_clear(&t);
    sha_actions(out.actions, out.n_actions, t.actions);
    if (out.has_h_world_sha) hex32(out.h_world_sha, t.world);
    uint8_t head[32];
    const size_t hl = pchie_chain_head(&ch, head);
    pchie_rl_to_hex(head, hl ? hl : 32, t.chain);
    t.path = out.path_length;
    t.ok = ok;
    t.exit = out.reached_exit;
    snprintf(t.err, sizeof t.err, "%s", out.err);
    if (r) t.digest = r->st.tree_digest;
    if (keep) {
        *keep = out;
        pchie_maze_result_init(&out);
    }
    pchie_maze_result_free(&out);
    pchie_chain_destroy(&ch);
    pchie_hm_free(&m);
    return t;
}

static Tok stagea_unit(pchie_maze_rl *r) {
    pchie_maze g;
    pchie_maze_init(&g);
    pchie_scaled_pit_maze_make(&g, PCHIE_SCALED_PIT_SEED, PCHIE_SCALED_PIT_W, PCHIE_SCALED_PIT_H);
    pchie_mirror_log log;
    pchie_mirror_log_init(&log);
    pchie_headless_maze m;
    pchie_hm_init_grid(&m, &g);
    pchie_hm_enable_mirror_sim(&m, &log);
    pchie_maze_rl_hook hook;
    if (r) {
        hook = pchie_maze_rl_hm_hook(r);
        m.rl = &hook;
    }
    pchie_maze_result out;
    pchie_maze_result_init(&out);
    if (r) pchie_maze_rl_begin_run(r);
    const bool ok = pchie_hm_run_unit(&m, "", NULL, &out);
    if (r) pchie_maze_rl_end_run(r);
    Tok t;
    tok_clear(&t);
    sha_actions(out.actions, out.n_actions, t.actions);
    if (out.has_h_world_sha) hex32(out.h_world_sha, t.world);
    uint8_t sh[32];
    if (pchie_mirror_log_sha256(&log, sh)) hex32(sh, t.side);
    t.path = out.path_length;
    t.ok = ok;
    t.exit = out.reached_exit;
    snprintf(t.err, sizeof t.err, "%s", out.err);
    pchie_maze_result_free(&out);
    pchie_hm_free(&m);
    pchie_mirror_log_free(&log);
    pchie_maze_free(&g);
    return t;
}

static const char *propose_right(void *ctx, int door, const pchie_trace_l1_task *task) {
    (void)ctx;
    (void)task;
    return door == 0 ? PCHIE_DIVIDOR_NAME : PCHIE_MULTIPLEXOR_NAME;
}

static Tok stageb_unit(pchie_maze_rl *r) {
    pchie_sb_grid g;
    pchie_sb_grid_init(&g);
    pchie_sb_factory_make(&g, PCHIE_SB_LABELED_SEED);
    pchie_mirror_log log;
    pchie_mirror_log_init(&log);
    pchie_sb_maze m;
    pchie_sb_maze_init(&m, &g);
    pchie_sb_maze_enable_mirror(&m, &log);
    if (r) pchie_sb_maze_set_rl(&m, r);
    pchie_sb_result out;
    pchie_sb_result_init(&out);
    if (r) pchie_maze_rl_begin_run(r);
    const bool ok = pchie_sb_maze_run_unit(&m, propose_right, NULL, &out);
    if (r) pchie_maze_rl_end_run(r);
    Tok t;
    tok_clear(&t);
    sha_actions(out.actions, out.n_actions, t.actions);
    if (out.has_h_world) hex32(out.h_world_sha, t.world);
    if (out.has_mirror_log) hex32(out.mirror_log_sha, t.side);
    t.path = out.path_length;
    t.ok = ok;
    t.exit = out.reached_exit;
    snprintf(t.err, sizeof t.err, "%s", out.err);
    pchie_sb_result_free(&out);
    pchie_sb_maze_free(&m);
    pchie_mirror_log_free(&log);
    return t;
}

static pchie_memory_row make_row(const uint8_t sit[32], int32_t act, pchie_truth truth) {
    pchie_memory_row r;
    memset(&r, 0, sizeof r);
    memcpy(r.situation_hash, sit, 32);
    r.plan_fragment = (int32_t *)malloc(sizeof(int32_t));
    r.plan_fragment[0] = act;
    r.n_plan = 1;
    pchie_sha256("rlon-unit-seed-fixture", strlen("rlon-unit-seed-fixture"), r.provenance_run);
    r.truth = (uint8_t)truth;
    return r;
}

static void slurp(const char *path, char **out, size_t *n) {
    *out = NULL;
    *n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return; }
    rewind(f);
    char *b = (char *)malloc((size_t)sz + 1);
    if (!b) { fclose(f); return; }
    size_t got = fread(b, 1, (size_t)sz, f);
    fclose(f);
    b[got] = 0;
    *out = b;
    *n = got;
}
static void write_all(const char *path, const char *txt, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    if (n) fwrite(txt, 1, n, f);
    fclose(f);
}
static size_t load_situations(const char *log, uint8_t (*sits)[32], size_t cap) {
    FILE *f = fopen(log, "rb");
    if (!f) return 0;
    char line[4096];
    size_t n = 0;
    while (n < cap && fgets(line, sizeof line, f)) {
        const char *p = strstr(line, "\"situation\":\"");
        if (p && pchie_rl_from_hex32(p + 13, 64, sits[n])) ++n;
    }
    fclose(f);
    return n;
}

typedef struct {
    bool *refused;
    const uint8_t *sit;
    int32_t act;
} mid_ctx;
static void on_mid_append(void *ctx, pchie_maze_rl *rr) {
    mid_ctx *c = (mid_ctx *)ctx;
    if (rr->st.decisions == 1) {
        pchie_memory_row row = make_row(c->sit, c->act, PCHIE_TRUTH_SIM);
        *c->refused = !pchie_plan_memory_append(rr->memory, &row);
        pchie_memory_row_free(&row);
    }
}

static void unit_tests(void) {
    printf("[RLON] unit section (no model). Official tree untouched; scratch logs under %s/scratch/rl/\n", g_root);
    {
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        check(!pchie_maze_rl_engaged(&r), "default MazeRl (all flags off) is not engaged");
        check(pchie_rl_official_runner_clean(&r.flags), "default MazeRl flags pass official_runner_clean");
        const Tok off = b1_unit(1, NULL, NULL);
        const Tok idle = b1_unit(1, &r, NULL);
        print_tok("maze seed=1 official(unit)", &off);
        check(same_tok(&off, &idle), "flags off: set_rl(idle) == no set_rl (actions, H_world, chain head)");
        check(r.st.decisions == 0 && r.st.tuples_sealed == 0, "flags off: rl loop never ran, no tuple sealed");
        pchie_maze_rl need;
        pchie_maze_rl_init(&need);
        need.flags.puct_prior = PCHIE_PRIOR_MODEL;
        need.flags.puct_value = PCHIE_VALUE_MODEL;
        const Tok fc = b1_unit(1, &need, NULL);
        check(!fc.ok && strstr(fc.err, "without a model") != NULL, "L1 without a model fails closed");
        pchie_maze_rl_free(&need);
        for (int k = 0; k < 6; ++k) {
            pchie_maze_rl u;
            pchie_maze_rl_init(&u);
            if (k == 0) u.flags.fork_score = true;
            if (k == 1) u.flags.belief = true;
            if (k == 2) u.flags.vision_only = true;
            if (k == 3) u.flags.options = true;
            if (k == 4) u.flags.symbolic_peer = true;
            if (k == 5) u.flags.verifier = true;
            const Tok x = b1_unit(1, &u, NULL);
            if (x.ok || strstr(x.err, "not wired") == NULL) {
                printf("[RLON]   unwired flag %d did not fail closed\n", k);
                ++g_fail;
            }
            pchie_maze_rl_free(&u);
        }
        check(true, "L3/L4/L5/L6 flags on the maze path fail closed (no silent official-path identity)");
        pchie_maze_rl_free(&r);
    }
    {
        bool all = true;
        const uint64_t seeds[] = {1ULL, 2ULL, 3ULL, 7ULL, 42ULL, 99ULL, 1000ULL, 123456789ULL};
        for (size_t i = 0; i < 8; ++i) {
            pchie_maze_rl r;
            pchie_maze_rl_init(&r);
            r.force_rl_loop = true;
            const Tok a = b1_unit(seeds[i], NULL, NULL), b = b1_unit(seeds[i], &r, NULL);
            if (!same_tok(&a, &b)) {
                all = false;
                printf("[RLON]   fidelity mismatch seed=%llu\n", (unsigned long long)seeds[i]);
                print_tok("off", &a);
                print_tok("rl", &b);
            }
            pchie_maze_rl_free(&r);
        }
        check(all, "fidelity: rl loop with oracle prior+value == official maze (8 seeds, actions/H_world/chain)");
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.force_rl_loop = true;
        const Tok a = stageb_unit(NULL), b = stageb_unit(&r);
        print_tok("StageB official(unit right-answers)", &a);
        check(same_tok(&a, &b), "fidelity: rl loop == official Stage B unit (actions/H_world/side log)");
        pchie_maze_rl_free(&r);
        pchie_maze_rl ra;
        pchie_maze_rl_init(&ra);
        ra.force_rl_loop = true;
        const Tok c = stagea_unit(NULL), d = stagea_unit(&ra);
        print_tok("StageA official(unit)", &c);
        check(same_tok(&c, &d), "fidelity: rl loop == official Stage A unit 64x64 (actions/H_world/side log)");
        pchie_maze_rl_free(&ra);
    }
    {
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.force_rl_loop = true;
        r.poison_oracle = true;
        const Tok a = b1_unit(1, NULL, NULL), b = b1_unit(1, &r, NULL);
        print_tok("maze seed=1 rl-loop oracle POISONED", &b);
        check(r.st.oracle_calls > 0, "poison control: oracle path consults the oracle (calls > 0)");
        check(!same_tok(&a, &b), "poison control: poisoning the oracle moves the oracle-valued result");
        pchie_maze_rl_free(&r);
    }
    char memdir[1200], qbp_unit[1200], tuples_unit[1200];
    scratch("mem/", memdir, sizeof memdir);
    mkdirs(memdir);
    scratch("qbp_unit.jsonl", qbp_unit, sizeof qbp_unit);
    scratch("tuples_unit.jsonl", tuples_unit, sizeof tuples_unit);
    {
        char p[1300];
        const char *names[] = {"unit_empty.jsonl", "unit_seeded.jsonl", "unit_bad.jsonl", "unit_tamper.jsonl",
                               "unit_div.jsonl", "unit_poison.jsonl"};
        for (size_t i = 0; i < 6; ++i) {
            snprintf(p, sizeof p, "%s%s", memdir, names[i]);
            remove(p);
        }
        remove(qbp_unit);
        remove(tuples_unit);
    }
    const Tok off = b1_unit(1, NULL, NULL);
    uint8_t sits[128][32];
    int32_t acts[128];
    size_t n_sits = 0, n_acts = 0;
    {
        char empty[1300];
        snprintf(empty, sizeof empty, "%sunit_empty.jsonl", memdir);
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, empty, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.flags.qbp = true;
        r.memory = &mem;
        r.qbp_log = qbp_unit;
        r.tuple_log = tuples_unit;
        r.run_label = "unit-L2-empty";
        pchie_maze_result out;
        pchie_maze_result_init(&out);
        const Tok t = b1_unit(1, &r, &out);
        check(same_tok(&off, &t), "L2 empty store: actions, H_world and official chain head identical to flags-off");
        check(r.st.mem_queries == r.st.decisions && r.st.mem_misses == r.st.decisions && r.st.mem_hits == 0,
              "L2 empty store: one miss per decision, zero hits");
        check(r.qbp_chain.length == r.st.decisions, "L2 empty store: one hit/miss record per decision on the scratch chain");
        bool rehash = r.n_tuples == r.st.decisions && r.n_tuples > 0;
        for (size_t i = 0; rehash && i < r.n_tuples; ++i) rehash = pchie_tuple_rehashes_to(&r.tuples[i], r.seals[i]);
        check(rehash, "Tuples: every sealed DecisionTuple re-hashes to its seal");
        if (r.n_tuples) {
            pchie_decision_tuple bad = r.tuples[0];
            /* shallow: only flip decision; canonical does not own pointers we mutate */
            bad.decision ^= 1;
            check(!pchie_tuple_rehashes_to(&bad, r.seals[0]), "Tuples: a tampered tuple (decision flipped) no longer matches its seal");
            bool match = true;
            for (size_t i = 0; i < r.n_tuples && i < out.n_actions; ++i) match = match && r.tuples[i].decision == out.actions[i];
            check(match, "Tuples: tuple decisions equal the committed actions, in order");
        }
        char th[65], qh[65];
        hex32(r.tuple_chain.head, th);
        hex32(r.qbp_chain.head, qh);
        printf("[RLON] L2-empty decisions=%llu tuple_side_head=%s qbp_side_head=%s\n", (unsigned long long)r.st.decisions, th,
               qh);
        pchie_plan_memory mem2;
        pchie_plan_memory_open(&mem2, empty, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r2;
        pchie_maze_rl_init(&r2);
        r2.flags.qbp = true;
        r2.memory = &mem2;
        r2.run_label = "unit-L2-empty";
        const Tok t2 = b1_unit(1, &r2, NULL);
        char th2[65], qh2[65];
        hex32(r2.tuple_chain.head, th2);
        hex32(r2.qbp_chain.head, qh2);
        check(same_tok(&t, &t2) && strcmp(th, th2) == 0 && strcmp(qh, qh2) == 0,
              "Tuples/L2: a second identical run gives identical tokens and identical tuple/qbp side-chain heads");
        n_acts = out.n_actions < 128 ? out.n_actions : 128;
        for (size_t i = 0; i < n_acts; ++i) acts[i] = out.actions[i];
        pchie_maze_result_free(&out);
        pchie_maze_rl_free(&r2);
        pchie_plan_memory_free(&mem2);
        pchie_maze_rl_free(&r);
        pchie_plan_memory_free(&mem);
    }
    {
        char none[1300], qbp_cap[1200];
        snprintf(none, sizeof none, "%sunit_none.jsonl", memdir);
        remove(none);
        scratch("qbp_capture.jsonl", qbp_cap, sizeof qbp_cap);
        remove(qbp_cap);
        pchie_plan_memory probe;
        pchie_plan_memory_open(&probe, none, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.flags.qbp = true;
        r.memory = &probe;
        r.run_label = "unit-capture";
        r.qbp_log = qbp_cap;
        (void)b1_unit(1, &r, NULL);
        n_sits = load_situations(qbp_cap, sits, 128);
        check(n_sits == n_acts && n_sits > 0, "L2 capture: one situation hash per committed decision");
        pchie_maze_rl_free(&r);
        pchie_plan_memory_free(&probe);
    }
    if (n_sits && n_sits == n_acts) {
        {
            char seeded[1300];
            snprintf(seeded, sizeof seeded, "%sunit_seeded.jsonl", memdir);
            pchie_plan_memory w;
            pchie_plan_memory_open(&w, seeded, PCHIE_MIN_TRUTH_SIM);
            bool all = true;
            for (size_t i = 0; i < n_sits; ++i) {
                pchie_memory_row row = make_row(sits[i], acts[i], PCHIE_TRUTH_SIM);
                all = all && pchie_plan_memory_append(&w, &row);
                pchie_memory_row_free(&row);
            }
            check(all, "L2 between-run append of verified rows succeeds (no run live)");
            pchie_plan_memory_free(&w);
            pchie_plan_memory mem;
            pchie_plan_memory_open(&mem, seeded, PCHIE_MIN_TRUTH_SIM);
            check(mem.load_ok && !mem.broken_link, "L2 store reloads with a valid row chain");
            pchie_maze_rl r;
            pchie_maze_rl_init(&r);
            r.flags.qbp = true;
            r.memory = &mem;
            bool refused = false;
            mid_ctx mc = {&refused, sits[0], acts[0]};
            r.on_decision = on_mid_append;
            r.on_decision_ctx = &mc;
            const Tok t = b1_unit(1, &r, NULL);
            check(refused, "L2 append attempted mid-run is refused");
            check(r.st.mem_hits == r.st.decisions && r.st.mem_rejected == 0,
                  "L2 seeded correct store: every decision is a hit and passes gate + legality");
            check(strcmp(t.actions, off.actions) == 0 && strcmp(t.world, off.world) == 0,
                  "L2 seeded correct store: actions and H_world unchanged (hits agree with search)");
            printf("[RLON] L2-seeded chain=%s (flags-off %s) digest=%016llx hits=%llu\n", t.chain, off.chain,
                   (unsigned long long)t.digest, (unsigned long long)r.st.mem_hits);
            check(strcmp(t.chain, off.chain) != 0,
                  "L2 seeded store: hits raise root priors, so the official-format chain head moves (recorded as an L2 move)");
            pchie_maze_rl_free(&r);
            pchie_plan_memory_free(&mem);
            pchie_plan_memory hum;
            pchie_plan_memory_open(&hum, seeded, PCHIE_MIN_TRUTH_HUMAN);
            pchie_maze_rl rh;
            pchie_maze_rl_init(&rh);
            rh.flags.qbp = true;
            rh.memory = &hum;
            const Tok th = b1_unit(1, &rh, NULL);
            check(rh.st.mem_hits == 0 && same_tok(&th, &off),
                  "L2 min-truth=human: SimVerified rows are not returned; identical to flags-off");
            pchie_maze_rl_free(&rh);
            pchie_plan_memory_free(&hum);
        }
        {
            char bad[1300];
            snprintf(bad, sizeof bad, "%sunit_bad.jsonl", memdir);
            pchie_plan_memory w;
            pchie_plan_memory_open(&w, bad, PCHIE_MIN_TRUTH_SIM);
            for (size_t i = 0; i < n_sits; ++i) {
                pchie_memory_row row = make_row(sits[i], acts[i], (i % 2) ? PCHIE_TRUTH_REFUTED : PCHIE_TRUTH_UNVERIFIED);
                (void)pchie_plan_memory_append(&w, &row);
                pchie_memory_row_free(&row);
            }
            pchie_plan_memory_free(&w);
            pchie_plan_memory mem;
            pchie_plan_memory_open(&mem, bad, PCHIE_MIN_TRUTH_SIM);
            pchie_maze_rl r;
            pchie_maze_rl_init(&r);
            r.flags.qbp = true;
            r.memory = &mem;
            const Tok t = b1_unit(1, &r, NULL);
            check(r.st.mem_hits == 0 && same_tok(&t, &off),
                  "L2 unverified/refuted rows are never returned; identical to flags-off");
            pchie_maze_rl_free(&r);
            pchie_plan_memory_free(&mem);
        }
        {
            char tamper[1300];
            snprintf(tamper, sizeof tamper, "%sunit_tamper.jsonl", memdir);
            {
                pchie_plan_memory w;
                pchie_plan_memory_open(&w, tamper, PCHIE_MIN_TRUTH_SIM);
                for (size_t i = 0; i < n_sits; ++i) {
                    pchie_memory_row row = make_row(sits[i], acts[i], PCHIE_TRUTH_SIM);
                    (void)pchie_plan_memory_append(&w, &row);
                    pchie_memory_row_free(&row);
                }
                pchie_plan_memory_free(&w);
            }
            char *s = NULL;
            size_t n = 0;
            slurp(tamper, &s, &n);
            if (s) {
                char *p = strstr(s, "\"plan_fragment\":[");
                if (p && p[17]) p[17] = (p[17] == '9') ? '8' : '9';
                write_all(tamper, s, n);
                free(s);
            }
            pchie_plan_memory mem;
            pchie_plan_memory_open(&mem, tamper, PCHIE_MIN_TRUTH_SIM);
            check(mem.broken_link && !mem.load_ok, "L2 tampered row: store reports the broken link");
            pchie_maze_rl r;
            pchie_maze_rl_init(&r);
            r.flags.qbp = true;
            r.memory = &mem;
            const Tok t = b1_unit(1, &r, NULL);
            check(r.st.mem_hits == 0 && same_tok(&t, &off), "L2 tampered store: nothing returned; identical to flags-off");
            pchie_maze_rl_free(&r);
            pchie_plan_memory_free(&mem);
        }
        {
            pchie_maze g0;
            pchie_maze_init(&g0);
            pchie_maze_generate(&g0, 1, 16, 16);
            pchie_action leg[6];
            const uint32_t nleg = pchie_maze_legal_actions(&g0, leg);
            int32_t illegal = 0;
            for (int32_t a = 7; a <= 10 && !illegal; ++a) {
                bool is_legal = false;
                for (uint32_t i = 0; i < nleg; ++i) is_legal = is_legal || (int32_t)leg[i] == a;
                if (!is_legal) illegal = a;
            }
            char poison[1300];
            snprintf(poison, sizeof poison, "%sunit_poison.jsonl", memdir);
            pchie_plan_memory w;
            pchie_plan_memory_open(&w, poison, PCHIE_MIN_TRUTH_SIM);
            pchie_memory_row r0 = make_row(sits[0], illegal, PCHIE_TRUTH_SIM);
            pchie_memory_row r1 = make_row(sits[1], 1, PCHIE_TRUTH_SIM);
            (void)pchie_plan_memory_append(&w, &r0);
            (void)pchie_plan_memory_append(&w, &r1);
            pchie_memory_row_free(&r0);
            pchie_memory_row_free(&r1);
            pchie_plan_memory_free(&w);
            pchie_plan_memory mem;
            pchie_plan_memory_open(&mem, poison, PCHIE_MIN_TRUTH_SIM);
            pchie_maze_rl r;
            pchie_maze_rl_init(&r);
            r.flags.qbp = true;
            r.memory = &mem;
            const Tok t = b1_unit(1, &r, NULL);
            check(illegal != 0 && r.st.mem_rejected == 2 && r.st.mem_hits == 0 && same_tok(&t, &off),
                  "L2 poisoned fragments (wall move, gate-reject id) are rejected and planning falls back; identical to flags-off");
            pchie_maze_rl_free(&r);
            pchie_plan_memory_free(&mem);
            pchie_maze_free(&g0);
        }
        {
            pchie_maze g0;
            pchie_maze_init(&g0);
            pchie_maze_generate(&g0, 1, 16, 16);
            int32_t alt = 0;
            size_t di = 0;
            for (size_t i = 0; i < n_acts && !alt; ++i) {
                pchie_action leg[6];
                const uint32_t nleg = pchie_maze_legal_actions(&g0, leg);
                for (uint32_t k = 0; k < nleg && !alt; ++k)
                    if ((int32_t)leg[k] != acts[i] && (int32_t)leg[k] <= 10) {
                        alt = (int32_t)leg[k];
                        di = i;
                    }
                if (!alt) (void)pchie_maze_apply(&g0, (pchie_action)acts[i]);
            }
            printf("[RLON] L2-divergent decision_index=%zu official_action=%d proposed_alt=%d\n", di, acts[di], alt);
            char divp[1300];
            snprintf(divp, sizeof divp, "%sunit_div.jsonl", memdir);
            pchie_plan_memory w;
            pchie_plan_memory_open(&w, divp, PCHIE_MIN_TRUTH_SIM);
            if (alt) {
                pchie_memory_row row = make_row(sits[di], alt, PCHIE_TRUTH_SIM);
                (void)pchie_plan_memory_append(&w, &row);
                pchie_memory_row_free(&row);
            }
            pchie_plan_memory_free(&w);
            pchie_plan_memory mem;
            pchie_plan_memory_open(&mem, divp, PCHIE_MIN_TRUTH_SIM);
            pchie_maze_rl r;
            pchie_maze_rl_init(&r);
            r.flags.qbp = true;
            r.memory = &mem;
            pchie_maze_result out;
            pchie_maze_result_init(&out);
            const Tok t = b1_unit(1, &r, &out);
            printf("[RLON] L2-divergent action_at_index=%d (flags-off %d) actions_changed=%d hits=%llu ok=%d path=%d chain=%s "
                   "actions=%s\n",
                   di < out.n_actions ? out.actions[di] : -1, acts[di], (int)(strcmp(t.actions, off.actions) != 0),
                   (unsigned long long)r.st.mem_hits, (int)t.ok, t.path, t.chain, t.actions);
            check(alt != 0 && r.st.mem_hits >= 1, "L2 divergent legal fragment: hit is used as a raised root prior (proposal)");
            check(strcmp(t.chain, off.chain) != 0,
                  "L2 divergent fragment moves the chain head (prior change is hashed); attributed to the hit row");
            check(!(t.ok && !t.exit) && (t.exit || t.err[0] != 0),
                  "L2 divergent fragment: no false exit claim (honest stall or solve)");
            pchie_maze_result_free(&out);
            pchie_maze_rl_free(&r);
            pchie_plan_memory_free(&mem);
            const int32_t boosts[2] = {PCHIE_RL_Q20 / 4, PCHIE_RL_Q20 / 16};
            for (int bi = 0; bi < 2; ++bi) {
                pchie_plan_memory mem2;
                pchie_plan_memory_open(&mem2, divp, PCHIE_MIN_TRUTH_SIM);
                pchie_maze_rl r2;
                pchie_maze_rl_init(&r2);
                r2.flags.qbp = true;
                r2.memory = &mem2;
                r2.mem_boost_q20 = boosts[bi];
                const Tok t2 = b1_unit(1, &r2, NULL);
                printf("[RLON] L2-divergent boost_q20=%d hits=%llu ok=%d exit=%d actions_changed=%d err=%s chain=%s\n",
                       boosts[bi], (unsigned long long)r2.st.mem_hits, (int)t2.ok, (int)t2.exit,
                       (int)(strcmp(t2.actions, off.actions) != 0), t2.err, t2.chain);
                pchie_maze_rl_free(&r2);
                pchie_plan_memory_free(&mem2);
            }
            pchie_maze_free(&g0);
        }
    }
    {
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        pchie_reject_gate gate;
        const int32_t ids[] = {9};
        pchie_reject_gate_init(&gate, ids, 1);
        float lg6[6] = {1.0f, 1.0f, 5.0f, 1.0f, 0.0f, 0.0f};
        const int32_t acts3[] = {PCHIE_ACT_NORTH, PCHIE_ACT_EAST, PCHIE_ACT_WEST};
        pchie_puct_edge edges[8];
        size_t n_e = 0;
        (void)pchie_maze_rl_model_edges(&r, acts3, 3, lg6, 1.0f, 7, &gate, NULL, 0, edges, &n_e);
        bool east0 = false;
        for (size_t i = 0; i < n_e; ++i)
            if (edges[i].token == 9) east0 = edges[i].prior_q20 == 0;
        check(east0 && r.st.gate_fail_closed == 1,
              "L1 gate: a rejected edge keeps prior 0 (fail closed) even with the top logit");
        pchie_reject_gate_free(&gate);
        pchie_maze_rl_free(&r);
    }
}

static void closeout_tests(void) {
    printf("[RL-UNIT] unit section (no model)\n");
    char memdir[1200];
    scratch("mem/", memdir, sizeof memdir);
    mkdirs(memdir);
    const Tok off = b1_unit(1, NULL, NULL);
    uint8_t sits[128][32];
    int32_t acts[128];
    size_t n_sits = 0, n_acts = 0;
    {
        char probe_p[1300], qbp[1200];
        snprintf(probe_p, sizeof probe_p, "%sco_probe_empty.jsonl", memdir);
        remove(probe_p);
        scratch("qbp_co_capture.jsonl", qbp, sizeof qbp);
        remove(qbp);
        pchie_plan_memory probe;
        pchie_plan_memory_open(&probe, probe_p, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.flags.qbp = true;
        r.memory = &probe;
        r.run_label = "co-capture";
        r.qbp_log = qbp;
        pchie_maze_result out;
        pchie_maze_result_init(&out);
        (void)b1_unit(1, &r, &out);
        n_acts = out.n_actions < 128 ? out.n_actions : 128;
        for (size_t i = 0; i < n_acts; ++i) acts[i] = out.actions[i];
        n_sits = load_situations(qbp, sits, 128);
        pchie_maze_result_free(&out);
        pchie_maze_rl_free(&r);
        pchie_plan_memory_free(&probe);
    }
    check(n_sits > 0 && n_sits == n_acts, "L2 capture: one situation per committed decision");
    if (n_sits == 0 || n_sits != n_acts) return;
    char seeded[1300];
    snprintf(seeded, sizeof seeded, "%sco_seeded.jsonl", memdir);
    remove(seeded);
    {
        pchie_plan_memory w;
        pchie_plan_memory_open(&w, seeded, PCHIE_MIN_TRUTH_SIM);
        for (size_t i = 0; i < n_sits; ++i) {
            pchie_memory_row row = make_row(sits[i], acts[i], PCHIE_TRUTH_SIM);
            (void)pchie_plan_memory_append(&w, &row);
            pchie_memory_row_free(&row);
        }
        pchie_plan_memory_free(&w);
    }
    {
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, seeded, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.force_rl_loop = true;
        r.memory = &mem;
        const Tok t = b1_unit(1, &r, NULL);
        char qh[65];
        hex32(r.qbp_chain.head, qh);
        static const char kZeroHead[] = "0000000000000000000000000000000000000000000000000000000000000000";
        check(r.st.mem_queries == 0 && r.qbp_chain.length == 0 && strcmp(qh, kZeroHead) == 0 && same_tok(&t, &off),
              "L2 off (store present): zero queries, qbp_side_head all zero, identical to flags-off");
        pchie_maze_rl_free(&r);
        pchie_plan_memory_free(&mem);
    }
    {
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.flags.qbp = true;
        const Tok t = b1_unit(1, &r, NULL);
        check(!t.ok && strstr(t.err, "without a plan-memory store") != NULL && r.st.decisions == 0,
              "L2 on without a store fails closed (no silent no-L2 'flags-on' run)");
        pchie_maze_rl_free(&r);
    }
    {
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, seeded, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.flags.qbp = true;
        r.memory = &mem;
        (void)b1_unit(1, &r, NULL);
        char qh[65];
        hex32(r.qbp_chain.head, qh);
        printf("[RL-UNIT] L2-seeded decisions=%llu hits=%llu qbp_side_head=%s\n", (unsigned long long)r.st.decisions,
               (unsigned long long)r.st.mem_hits, qh);
        static const char kZeroHead[] = "0000000000000000000000000000000000000000000000000000000000000000";
        check(strcmp(qh, kZeroHead) != 0 && r.qbp_chain.length == r.st.decisions && r.st.mem_hits == r.st.decisions,
              "L2 engaged: qbp_side_head non-zero, one record per decision, all hits");
        pchie_maze_rl_free(&r);
        pchie_plan_memory_free(&mem);
    }
    {
        const size_t k = n_sits / 2 < 10 ? n_sits / 2 : 10;
        char part[1300];
        snprintf(part, sizeof part, "%sco_partial.jsonl", memdir);
        remove(part);
        {
            pchie_plan_memory w;
            pchie_plan_memory_open(&w, part, PCHIE_MIN_TRUTH_SIM);
            for (size_t i = 0; i < k; ++i) {
                pchie_memory_row row = make_row(sits[i], acts[i], PCHIE_TRUTH_SIM);
                (void)pchie_plan_memory_append(&w, &row);
                pchie_memory_row_free(&row);
            }
            pchie_plan_memory_free(&w);
        }
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, part, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.flags.qbp = true;
        r.memory = &mem;
        const Tok t = b1_unit(1, &r, NULL);
        printf("[RL-UNIT] L2-partial k=%zu decisions=%llu hits=%llu misses=%llu rejected=%llu\n", k,
               (unsigned long long)r.st.decisions, (unsigned long long)r.st.mem_hits, (unsigned long long)r.st.mem_misses,
               (unsigned long long)r.st.mem_rejected);
        check(r.st.mem_hits >= k && r.st.mem_misses > 0 && r.st.mem_hits + r.st.mem_misses + r.st.mem_rejected == r.st.decisions,
              "L2 partial store: seen situations hit, unseen ones miss and plan by search");
        check(strcmp(t.actions, off.actions) == 0 && strcmp(t.world, off.world) == 0,
              "L2 partial store: hits agree with search; actions and H_world unchanged");
        pchie_maze_rl_free(&r);
        pchie_plan_memory_free(&mem);
    }
    {
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, seeded, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.flags.qbp = true;
        r.memory = &mem;
        memset(r.weights_hash, 0x11, 32);
        const Tok t = b1_unit(1, &r, NULL);
        check(r.st.mem_hits == 0 && r.st.mem_misses == r.st.decisions && strcmp(t.actions, off.actions) == 0,
              "L2 rows from other weights never hit (situation key binds weights_hash)");
        pchie_maze_rl_free(&r);
        pchie_plan_memory_free(&mem);
    }
    {
        char tl[1200], tmp[1200];
        scratch("tuples_co_g5.jsonl", tl, sizeof tl);
        remove(tl);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.force_rl_loop = true;
        r.tuple_log = tl;
        r.run_label = "co-g5";
        pchie_maze_result out;
        pchie_maze_result_init(&out);
        const Tok t = b1_unit(1, &r, &out);
        check(same_tok(&t, &off),
              "Tuple sealing on (oracle sources): official-format chain head, actions, H_world identical to flags-off");
        char expect[65];
        hex32(r.tuple_chain.head, expect);
        pchie_tuple_verify_result v = pchie_verify_tuple_log(tl, expect);
        printf("[RL-UNIT] tuple verify lines=%zu seal_pass=%zu seal_fail=%zu parse_fail=%zu head=%s expect=%s ok=%d\n", v.lines,
               v.seal_pass, v.seal_fail, v.parse_fail, v.head_hex, expect, (int)v.ok);
        check(v.ok && v.seal_pass == r.st.decisions && v.lines == r.st.decisions,
              "Tuple verifier: every tuple line re-seals and the side-chain head re-hashes");
        char *orig = NULL;
        size_t norig = 0;
        slurp(tl, &orig, &norig);
        scratch("tuples_co_g5_tamper.jsonl", tmp, sizeof tmp);
        /* first line length */
        size_t nl = 0;
        while (nl < norig && orig && orig[nl] != '\n') ++nl;
        size_t flips = 0, caught = 0, by_seal = 0, by_parse = 0, by_head = 0;
        if (orig && nl < norig) {
            char *x = (char *)malloc(norig + 1);
            for (size_t i = 0; i < nl; ++i) {
                memcpy(x, orig, norig + 1);
                x[i] = (char)((unsigned char)x[i] ^ 1u);
                if (x[i] == '\n' || orig[i] == '\n') continue;
                ++flips;
                write_all(tmp, x, norig);
                pchie_tuple_verify_result vv = pchie_verify_tuple_log(tmp, expect);
                if (!vv.ok) {
                    ++caught;
                    if (vv.parse_fail) ++by_parse;
                    else if (vv.seal_fail) ++by_seal;
                    else if (!vv.head_match) ++by_head;
                }
            }
            free(x);
        }
        printf("[RL-UNIT] tuple tamper line0_bytes=%zu caught=%zu (seal=%zu parse=%zu head_only=%zu)\n", flips, caught, by_seal,
               by_parse, by_head);
        check(flips > 0 && caught == flips, "Tuple tamper: every single-byte flip of a tuple line -> verify FAIL");
        if (orig) {
            char *x = (char *)malloc(norig + 1);
            memcpy(x, orig, norig + 1);
            char *p = strstr(x, "\"decision_token\":");
            if (p) p[17] = (char)((unsigned char)p[17] ^ 1u);
            write_all(tmp, x, norig);
            pchie_tuple_verify_result vv = pchie_verify_tuple_log(tmp, expect);
            check(p != NULL && !vv.ok && vv.seal_fail >= 1, "Tuple tamper: flipped decision_token -> seal mismatch (FAIL)");
            free(x);
        }
        if (orig && norig) {
            /* drop last line: pop last char, then keep through last remaining newline */
            char *x = (char *)malloc(norig + 1);
            memcpy(x, orig, norig);
            size_t xn = norig;
            if (xn) --xn;
            x[xn] = 0;
            size_t last = 0;
            for (size_t i = 0; i < xn; ++i)
                if (x[i] == '\n') last = i + 1;
            write_all(tmp, x, last);
            pchie_tuple_verify_result vv = pchie_verify_tuple_log(tmp, expect);
            check(!vv.ok && vv.seal_fail == 0 && !vv.head_match,
                  "Tuple tamper: truncated log (last tuple dropped) -> head mismatch (FAIL)");
            size_t nl2 = nl + 1;
            while (nl2 < norig && orig[nl2] != '\n') ++nl2;
            if (nl2 < norig && orig[nl2] == '\n') {
                /* y = line1 + line0 + rest */
                size_t l1 = nl2 - nl; /* includes the second newline */
                char *y = (char *)malloc(norig + 1);
                memcpy(y, orig + nl + 1, l1);
                memcpy(y + l1, orig, nl + 1);
                memcpy(y + l1 + nl + 1, orig + nl2 + 1, norig - (nl2 + 1));
                size_t yn = l1 + nl + 1 + (norig - (nl2 + 1));
                y[yn] = 0;
                write_all(tmp, y, yn);
                pchie_tuple_verify_result vy = pchie_verify_tuple_log(tmp, expect);
                check(!vy.ok && vy.seal_fail == 0 && !vy.head_match,
                      "Tuple tamper: two tuples reordered -> head mismatch (FAIL)");
                free(y);
            }
            free(x);
        }
        if (orig) {
            write_all(tmp, orig, norig);
            check(pchie_verify_tuple_log(tmp, expect).ok, "Tuple control: untampered copy verifies PASS");
        }
        remove(tmp);
        if (r.n_tuples) {
            pchie_buf c;
            pchie_buf_init(&c);
            pchie_decision_tuple_canonical(&r.tuples[0], &c);
            size_t moved = 0;
            uint8_t h[32];
            for (size_t i = 0; i < c.len; ++i) {
                unsigned char save = (unsigned char)c.data[i];
                c.data[i] = (char)(save ^ 1u);
                pchie_sha256(c.data, c.len, h);
                if (memcmp(h, r.seals[0], 32) != 0) ++moved;
                c.data[i] = (char)save;
            }
            printf("[RL-UNIT] tuple canonical_bytes=%zu flips_that_move_seal=%zu\n", c.len, moved);
            check(moved == c.len, "Tuple canonical form: every byte is covered by the seal");
            pchie_buf_free(&c);
        }
        free(orig);
        pchie_maze_result_free(&out);
        pchie_maze_rl_free(&r);
    }
}

static int compare_cli(const char *which, int argc, char **argv, int at) {
    if (argc < at + 4) {
        printf("[RLON] usage: %s A.log B.log C.log\n", which);
        return 2;
    }
    pchie_rlon_run runs[3];
    for (int k = 0; k < 3; ++k) {
        char *txt = NULL;
        size_t n = 0;
        slurp(argv[at + 1 + k], &txt, &n);
        if (!txt) {
            printf("[RLON] cannot read %s\n", argv[at + 1 + k]);
            return 2;
        }
        pchie_parse_rlon_log(txt, &runs[k]);
        free(txt);
    }
    pchie_compare_verdict v;
    pchie_compare_verdict_init(&v);
    if (strcmp(which, "--compare-l1") == 0) pchie_judge_l1_separation(&runs[0], &runs[1], &runs[2], &v);
    else pchie_judge_l2_qbp(&runs[0], &runs[1], &runs[2], &v);
    for (size_t i = 0; i < v.n_lines; ++i) printf("%s\n", v.lines[i]);
    const int rc = v.exit_code;
    /* leak verdict lines / runs at process exit is fine for a CLI; free if helpers exist */
    return rc;
}

static int verify_tuples_cli(int argc, char **argv) {
    const char *path = NULL, *expect = NULL;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--verify-tuples") == 0 && i + 1 < argc) path = argv[++i];
        else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) ++i;
        else if (strcmp(argv[i], "--expect") == 0 && i + 1 < argc) expect = argv[++i];
    }
    pchie_tuple_verify_result v = pchie_verify_tuple_log(path ? path : "", expect);
    printf("[RL-UNIT] verify-tuples path=%s lines=%zu seal_pass=%zu seal_fail=%zu parse_fail=%zu head=%s expect=%s "
           "head_match=%d %s %s\n",
           path ? path : "", v.lines, v.seal_pass, v.seal_fail, v.parse_fail, v.head_hex, expect ? expect : "",
           (int)v.head_match, v.ok ? "PASS" : "FAIL", v.first_error);
    return v.ok ? 0 : 1;
}

int main(int argc, char **argv) {
    default_root();
    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--compare-l1") == 0 || strcmp(argv[i], "--compare-l2") == 0))
            return compare_cli(argv[i], argc, argv, i);
    }
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) snprintf(g_root, sizeof g_root, "%s", argv[++i]);
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--bench") == 0) {
            printf("[RLON] load err this port does not run --bench on the box (needs Little Nemo)\n");
            return 2;
        }
        if (strcmp(argv[i], "--seed-mem") == 0) {
            printf("[RL-UNIT] load err this port does not run --seed-mem on the box (needs Little Nemo)\n");
            return 2;
        }
        if (strcmp(argv[i], "--verify-tuples") == 0) return verify_tuples_cli(argc, argv);
        if (strcmp(argv[i], "--maze") == 0) {
            printf("[RLON] load err this port does not run --maze on the box without a model\n");
            return 2;
        }
    }
    unit_tests();
    closeout_tests();
    printf("[RLON] unit %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
