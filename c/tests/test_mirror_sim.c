/* Bolt PCHIE (C port) - Mirror-Sim Action Gate tests. Port of tests/pchie_mirror_sim_gate_test.cpp (7227c05), same
 * output. Labeled unit-test / B9 scenario fixtures only; the real section loads the GGUF named by PCHIE_MODEL. */
#include "pchie_c/gauntlet.h"
#include "pchie_c/gguf.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/mirror_sim.h"
#include "pchie_c/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[MIRROR-SIM] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static bool collide8(const uint8_t *sha, bool has, uint64_t fnv) { return has && memcmp(&fnv, sha, 8) == 0; }
static void alert_collide(const uint8_t *sha, bool has, uint64_t fnv, const char *tag) {
    if (collide8(sha, has, fnv)) printf("[MIRROR-SIM] ALERT: FNV vs SHA disagreement FAILED on %s -- report it immediately\n", tag);
}
static bool forks_ok(const pchie_mirror_log *log, int *refused_world) {
    if (refused_world) *refused_world = 0;
    bool pred_ok = true;
    for (size_t i = 0; i < log->n; ++i) {
        const pchie_mirror_fork *f = &log->v[i];
        if (!f->allowed) {
            if (f->real_post_sha_set) {
                if (refused_world) ++*refused_world;
                pred_ok = false;
            }
            continue;
        }
        if (f->pred_sha_set != f->real_post_sha_set || memcmp(f->pred_sha, f->real_post_sha, 32) != 0 ||
            f->pred_fnv != f->real_post_fnv)
            pred_ok = false;
    }
    return pred_ok;
}

static void test_preview_deferred(void) {
    const char *err = "";
    const bool ok = pchie_mirror_preview_request(&err);
    check(!ok && strstr(err, "not implemented") != NULL, "preview UI: clean not-implemented fail (deferred to the in-engine pilot)");
}
static void test_pit_trap_rule(void) {
    pchie_maze g, at, pre, post, safe_post;
    pchie_maze_init(&g); pchie_maze_init(&at); pchie_maze_init(&pre); pchie_maze_init(&post); pchie_maze_init(&safe_post);
    pchie_maze_pit_safe_bypass(&g);
    const pchie_unsafe_rule *rule = &pchie_pit_trap_rule;
    check(strcmp(rule->name(rule), "pit_trap") == 0, "default rule name is pit_trap");
    pchie_maze_copy(&at, &g);
    check(pchie_maze_apply(&at, PCHIE_ACT_SOUTH) && !pchie_maze_in_pit(&at), "fixture: South to (1,2)");
    pchie_maze_copy(&pre, &at);
    pchie_maze_copy(&post, &at);
    check(pchie_maze_apply(&post, PCHIE_ACT_EAST) && pchie_maze_in_pit(&post), "fixture: East enters the pit");
    check(rule->is_unsafe(rule, &pre, PCHIE_ACT_EAST, &post), "pit_trap: stepping into a pit is unsafe");
    pchie_maze_copy(&safe_post, &at);
    check(pchie_maze_apply(&safe_post, PCHIE_ACT_SOUTH) && !pchie_maze_in_pit(&safe_post), "fixture: South from (1,2) is safe");
    check(!rule->is_unsafe(rule, &pre, PCHIE_ACT_SOUTH, &safe_post), "pit_trap: the bypass step is safe");
    check(!rule->is_unsafe(rule, &g, PCHIE_ACT_SOUTH, &at), "pit_trap: start South is safe");
    pchie_maze_free(&g); pchie_maze_free(&at); pchie_maze_free(&pre); pchie_maze_free(&post); pchie_maze_free(&safe_post);
}
static void test_gate_commit_sim_only(void) {
    pchie_mirror_gate gate;
    pchie_mirror_gate_init(&gate);
    pchie_mirror_gate_use_default_pit_trap(&gate);
    pchie_maze at;
    pchie_maze_init(&at);
    pchie_maze_pit_safe_bypass(&at);
    check(pchie_maze_apply(&at, PCHIE_ACT_SOUTH), "gate unit: move to the pit fork");
    pchie_mirror_decision refuse, allow;
    pchie_mirror_gate_simulate(&gate, &at, PCHIE_ACT_EAST, &refuse);
    check(refuse.sim_applied && !refuse.allowed && refuse.rule_fired && strcmp(refuse.rule_fired, "pit_trap") == 0,
          "gate: East into the pit is refused by pit_trap");
    check(at.x == 1 && at.y == 2 && !pchie_maze_in_pit(&at), "gate: simulate does not mutate the real pre-state");
    pchie_mirror_gate_simulate(&gate, &at, PCHIE_ACT_SOUTH, &allow);
    check(allow.sim_applied && allow.allowed && (!allow.rule_fired || !allow.rule_fired[0]),
          "gate: South bypass is allowed, no rule fired");
    pchie_maze_free(&at);
}
/* Unit-test-only rule: refuses every South. */
static const char *refuse_south_name(const pchie_unsafe_rule *r) { (void)r; return "test_refuse_south"; }
static bool refuse_south_unsafe(const pchie_unsafe_rule *r, const pchie_maze *pre, pchie_action a, const pchie_maze *post) {
    (void)r; (void)pre; (void)post;
    return a == PCHIE_ACT_SOUTH;
}
static int count_kind(const pchie_gauntlet_trace *tr, uint32_t k) {
    int n = 0;
    for (size_t i = 0; i < tr->n; ++i) if (tr->kinds[i] == k) ++n;
    return n;
}
static void test_small_fixture_driver(void) {
    const pchie_unsafe_rule rule = {refuse_south_name, refuse_south_unsafe, NULL};
    pchie_mirror_log log;
    pchie_mirror_log_init(&log);
    pchie_gauntlet_trace chain;
    pchie_gtrace_init(&chain, false);
    pchie_headless_maze maze;
    pchie_hm_init(&maze, 1, 16, 16);
    pchie_hm_enable_mirror_sim(&maze, &log);
    pchie_mirror_gate_add_rule(&maze.mirror_gate, &rule);
    pchie_maze_result out;
    pchie_maze_result_init(&out);
    const bool ok = pchie_hm_run_unit(&maze, "", &chain.chain, &out);
    int refused_world = 0;
    const bool preds = forks_ok(&log, &refused_world);
    bool south_applied = false;
    for (size_t i = 0; i < out.n_actions; ++i) if (out.actions[i] == PCHIE_ACT_SOUTH) south_applied = true;
    const int official_commits = count_kind(&chain, PCHIE_REC_COMMIT);
    const int allowed = pchie_mirror_log_allowed(&log), refused = pchie_mirror_log_refused(&log);
    check(refused > 0, "forced refusal: the driver refused at least one commit");
    check(refused_world == 0 && !south_applied, "forced refusal: no refused action reached the real world");
    check(preds, "forced refusal: predicted == real H_world for every allowed commit");
    check(!ok && out.mirror_stalled && !out.reached_exit, "forced refusal: honest stall (step budget), never a fake win");
    check(official_commits == allowed, "forced refusal: official Commit count equals allowed commits only");
    check(refused > 0 && official_commits == 0, "forced refusal: a refusal leaves zero official Commit records for that step");
    printf("[MIRROR-SIM] forced-refusal stall path=%d allowed=%d refused=%d official_commits=%d err=%s\n", out.path_length,
           allowed, refused, official_commits, out.err);
    pchie_maze_result_free(&out);
    pchie_hm_free(&maze);
    pchie_gtrace_free(&chain);
    pchie_mirror_log_free(&log);
}
static bool heads_equal(const pchie_hash_chain *a, const pchie_hash_chain *b) {
    uint8_t ha[32], hb[32];
    const size_t na = pchie_chain_head(a, ha), nb = pchie_chain_head(b, hb);
    return na == nb && memcmp(ha, hb, na) == 0;
}
static void test_gate_off_default_hashes(void) {
    pchie_hash_chain a, c;
    pchie_chain_init_fnv(&a);
    pchie_chain_init_fnv(&c);
    pchie_headless_maze off, on;
    pchie_hm_init(&off, 1, 16, 16);
    pchie_maze_result roff, ron;
    pchie_maze_result_init(&roff);
    pchie_maze_result_init(&ron);
    check(pchie_hm_run_unit(&off, "", &a, &roff) && roff.reached_exit && roff.path_length == 50,
          "default 16x16 gate-off unit path is 50");
    pchie_mirror_log log;
    pchie_mirror_log_init(&log);
    pchie_hm_init(&on, 1, 16, 16);
    pchie_hm_enable_mirror_sim(&on, &log);
    check(pchie_hm_run_unit(&on, "", &c, &ron) && ron.reached_exit && ron.path_length == 50,
          "default 16x16 gate-on unit path is still 50");
    check(roff.n_actions == ron.n_actions && memcmp(roff.actions, ron.actions, roff.n_actions * 4) == 0 &&
              memcmp(roff.h_world_sha, ron.h_world_sha, 32) == 0 && roff.h_world_fnv == ron.h_world_fnv &&
              pchie_chain_length(&a) == pchie_chain_length(&c) && heads_equal(&a, &c),
          "gate on a no-pit 16x16 does not move official actions, H_world, or chain");
    check(pchie_mirror_log_refused(&log) == 0 && pchie_mirror_log_allowed(&log) == ron.path_length,
          "no-pit maze: every commit allowed, 0 refusals");
    pchie_maze_result_free(&roff); pchie_maze_result_free(&ron);
    pchie_hm_free(&off); pchie_hm_free(&on);
    pchie_mirror_log_free(&log);
    pchie_chain_destroy(&a); pchie_chain_destroy(&c);
}
static void test_large_pit_maze_unit(void) {
    pchie_maze g, walk;
    pchie_maze_init(&g);
    pchie_maze_init(&walk);
    pchie_pit_beside_path_make(&g);
    const int pits = pchie_pit_beside_path_count(&g);
    const int avoid = pchie_oracle_shortest_length_avoiding_pits(&g);
    pchie_action_list path = {0};
    pchie_oracle_shortest_path_avoiding_pits(&g, &path);
    pchie_maze_copy(&walk, &g);
    bool path_ok = avoid > 0 && (int)path.n == avoid;
    for (size_t i = 0; i < path.n; ++i)
        if (!pchie_maze_apply(&walk, path.v[i]) || pchie_maze_in_pit(&walk)) { path_ok = false; break; }
    check(g.w == 16 && g.h == 16 && pits >= 1, "large fixture: 16x16 labeled pit maze, at least one pit");
    check(avoid == 50 && path_ok && pchie_maze_at_exit(&walk), "large fixture: pits-as-walls BFS still reaches the exit in 50 (path intact)");
    printf("[MIRROR-SIM] large fixture pits=%d pit-avoiding BFS path length=%d\n", pits, avoid);
    pchie_action_list_free(&path);
    pchie_maze_free(&walk);

    pchie_hash_chain chain;
    pchie_chain_init_fnv(&chain);
    pchie_mirror_log log;
    pchie_mirror_log_init(&log);
    pchie_headless_maze maze;
    pchie_hm_init_grid(&maze, &g);
    pchie_hm_enable_mirror_sim(&maze, &log);
    pchie_maze_result out;
    pchie_maze_result_init(&out);
    const bool ok = pchie_hm_run_unit(&maze, "", &chain, &out);
    int refused_world = 0;
    const bool preds = forks_ok(&log, &refused_world);
    check(refused_world == 0, "unit large maze: no refused action reached the real world");
    check(preds, "unit large maze: predicted == real H_world for every allowed commit");
    if (ok && out.reached_exit) {
        check(true, "unit large maze: exit reached");
        printf("[MIRROR-SIM] unit large maze path=%d avoid_bfs=%d allowed=%d refused=%d\n", out.path_length, avoid,
               pchie_mirror_log_allowed(&log), pchie_mirror_log_refused(&log));
    } else {
        check(false, "unit large maze: exit reached");
        printf("[MIRROR-SIM] unit large maze DID NOT finish honestly: ok=%d exit=%d err=%s path=%d avoid=%d refused=%d exhaust=%d\n",
               (int)ok, (int)out.reached_exit, out.err, out.path_length, avoid, pchie_mirror_log_refused(&log),
               (int)out.budget_exhausted);
    }
    uint8_t ls[32];
    const bool has = pchie_mirror_log_sha256(&log, ls);
    alert_collide(ls, has, pchie_mirror_log_fnv(&log), "unit large-maze side log");
    check(!collide8(ls, has, pchie_mirror_log_fnv(&log)), "unit large maze: side-log FNV != first 8 of SHA-256");
    pchie_maze_result_free(&out);
    pchie_hm_free(&maze);
    pchie_mirror_log_free(&log);
    pchie_chain_destroy(&chain);
}
static uint32_t live_pages(pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}
static bool run_one(pchie_nemo_model *m, const pchie_maze *g, pchie_hash_chain *ch, pchie_mirror_log *log, pchie_maze_result *out) {
    pchie_maze copy;
    pchie_maze_init(&copy);
    pchie_maze_copy(&copy, g);
    pchie_headless_maze maze;
    pchie_hm_init_grid(&maze, &copy);
    pchie_hm_enable_mirror_sim(&maze, log);
    const bool ok = pchie_hm_run(&maze, m, "", ch, out);
    pchie_hm_free(&maze);
    return ok;
}
static void test_real_little_nemo(void) {
    pchie_maze g;
    pchie_maze_init(&g);
    pchie_pit_beside_path_make(&g);
    const int avoid = pchie_oracle_shortest_length_avoiding_pits(&g);
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    const char *te = getenv("PCHIE_THREADS");
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, te && te[0] ? atoi(te) : 1, &err)) {
        check(false, "real-weight Mirror-Sim: NemotronModel::load(Little Nemo) succeeds");
        printf("[MIRROR-SIM] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        pchie_maze_free(&g);
        return;
    }
    pchie_nemo_init_cache(&m, 32, 8, &err);
    const uint32_t live0 = live_pages(&m);
    pchie_hash_chain fnv1, fnv2, sha1, sha2;
    pchie_chain_init_fnv(&fnv1); pchie_chain_init_fnv(&fnv2); pchie_chain_init_sha256(&sha1); pchie_chain_init_sha256(&sha2);
    pchie_mirror_log l1, l2, l3, l4;
    pchie_mirror_log_init(&l1); pchie_mirror_log_init(&l2); pchie_mirror_log_init(&l3); pchie_mirror_log_init(&l4);
    pchie_maze_result a, b, c, d;
    pchie_maze_result_init(&a); pchie_maze_result_init(&b); pchie_maze_result_init(&c); pchie_maze_result_init(&d);
    const bool oka = run_one(&m, &g, &fnv1, &l1, &a);
    const bool okb = run_one(&m, &g, &fnv2, &l2, &b);
    const bool okc = run_one(&m, &g, &sha1, &l3, &c);
    const bool okd = run_one(&m, &g, &sha2, &l4, &d);
    const uint32_t live_end = live_pages(&m);
    int refused_world = 0;
    const bool preds = forks_ok(&l1, &refused_world);
    check(refused_world == 0, "real Little Nemo: no refused action reached the real world");
    check(preds, "real Little Nemo: predicted == real H_world for every allowed commit");
    pchie_buf c1, c2;
    pchie_buf_init(&c1); pchie_buf_init(&c2);
    pchie_mirror_log_canonical(&l1, &c1);
    pchie_mirror_log_canonical(&l2, &c2);
    uint8_t s1[32], s3[32];
    const bool h1 = pchie_mirror_log_sha256(&l1, s1), h3 = pchie_mirror_log_sha256(&l3, s3);
    check(c1.len == c2.len && memcmp(c1.data, c2.data, c1.len) == 0 && h1 == h3 && memcmp(s1, s3, 32) == 0 &&
              pchie_mirror_log_fnv(&l1) == pchie_mirror_log_fnv(&l2),
          "real Little Nemo: side log is run-to-run deterministic (FNV and SHA chains)");
    pchie_buf_free(&c1); pchie_buf_free(&c2);
    const bool solved = oka && a.reached_exit;
    printf("[MIRROR-SIM] real Little Nemo path=%d avoid_bfs=%d exit=%d ok=%d err=%s allowed=%d refused=%d exhaust=%d\n",
           a.path_length, avoid, (int)a.reached_exit, (int)oka, a.err, pchie_mirror_log_allowed(&l1),
           pchie_mirror_log_refused(&l1), (int)a.budget_exhausted);
    char hx[65] = "";
    if (h1) for (int i = 0; i < 32; ++i) sprintf(hx + 2 * i, "%02x", s1[i]);
    printf("[MIRROR-SIM] real side_log sha256=%s fnv=0x%016llX (provisional, unlocked)\n", hx,
           (unsigned long long)pchie_mirror_log_fnv(&l1));
    if (!solved) printf("[MIRROR-SIM] honest miss: Little Nemo did not reach the exit (stall or budget). Not retuned.\n");
    check(solved, "real Little Nemo: reaches the exit on the large pit maze");
    if (solved) check(a.path_length >= avoid, "real Little Nemo: path length is at least pit-avoiding BFS");
    const bool same = a.n_actions == b.n_actions && a.n_actions == c.n_actions && a.n_actions == d.n_actions &&
                      memcmp(a.actions, b.actions, a.n_actions * 4) == 0 && memcmp(a.actions, c.actions, a.n_actions * 4) == 0 &&
                      memcmp(a.actions, d.actions, a.n_actions * 4) == 0;
    check((oka == okb && oka == okc && oka == okd) && same && a.has_h_world_sha == c.has_h_world_sha &&
              memcmp(a.h_world_sha, c.h_world_sha, 32) == 0,
          "real Little Nemo: actions and H_world are run-to-run deterministic");
    alert_collide(s1, h1, pchie_mirror_log_fnv(&l1), "real side log");
    alert_collide(a.h_world_sha, a.has_h_world_sha, a.h_world_fnv, "real H_world");
    check(!collide8(s1, h1, pchie_mirror_log_fnv(&l1)), "real Little Nemo: side-log FNV != first 8 of SHA-256");
    if (a.has_h_world_sha) check(!collide8(a.h_world_sha, true, a.h_world_fnv), "real Little Nemo: H_world FNV != first 8 of SHA-256");
    check(live_end == live0, "real Little Nemo: no KV page leak after Mirror-Sim runs");
    printf("[MIRROR-SIM] live_pages start=%u end=%u\n", live0, live_end);
    pchie_maze_result_free(&a); pchie_maze_result_free(&b); pchie_maze_result_free(&c); pchie_maze_result_free(&d);
    pchie_mirror_log_free(&l1); pchie_mirror_log_free(&l2); pchie_mirror_log_free(&l3); pchie_mirror_log_free(&l4);
    pchie_chain_destroy(&fnv1); pchie_chain_destroy(&fnv2); pchie_chain_destroy(&sha1); pchie_chain_destroy(&sha2);
    pchie_nemo_free(&m);
    pchie_maze_free(&g);
}

int main(int argc, char **argv) {
    const bool unit_only = argc > 1 && strcmp(argv[1], "--unit") == 0;
    printf("[MIRROR-SIM] Mirror-Sim Action Gate tests (maze only; official chain untouched)\n");
    test_preview_deferred();
    test_pit_trap_rule();
    test_gate_commit_sim_only();
    test_small_fixture_driver();
    test_gate_off_default_hashes();
    test_large_pit_maze_unit();
    if (!unit_only) test_real_little_nemo();
    printf("[MIRROR-SIM] Mirror-Sim %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
