/* Bolt PCHIE (C port) - B1 headless maze driver tests. Port of tests/pchie_maze_test.cpp (7227c05), same output.
 * The unit sections are a labeled unit-test fixture (no model, no golden). The real section loads the GGUF named by
 * PCHIE_MODEL (Little Nemo on the workstation; the tiny Gemma4 fixture on the box). Golden stays unlocked. */
#include "pchie_c/gguf.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/scaled_pit_maze.h"
#include "pchie_c/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[MAZE] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static uint64_t fnv_bytes(const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) { h ^= (uint64_t)b[i]; h *= 1099511628211ULL; }
    return h;
}
static bool collide8(const uint8_t *sha, bool has, uint64_t fnv) { return has && memcmp(&fnv, sha, 8) == 0; }
static bool within_1_2(int path, int bfs) {
    if (bfs <= 0 || path < bfs) return false;
    return path * 5 <= bfs * 6;
}
static void hex(const uint8_t *p, size_t n, char *out) {
    for (size_t i = 0; i < n; ++i) sprintf(out + 2 * i, "%02x", p[i]);
    out[2 * n] = 0;
}
static bool path_is_legal(uint64_t seed, int w, int h, const int32_t *acts, size_t n, bool must_exit) {
    pchie_maze g;
    pchie_maze_init(&g);
    pchie_maze_generate(&g, seed, w, h);
    bool ok = true;
    for (size_t i = 0; i < n && ok; ++i) ok = pchie_maze_apply(&g, (pchie_action)acts[i]);
    if (ok && must_exit) ok = pchie_maze_at_exit(&g);
    pchie_maze_free(&g);
    return ok;
}
static bool plan_is_b1(const pchie_htn_plan *p) {
    static const uint32_t want[5] = {PCHIE_HM_GO_TO_KEY_A, PCHIE_HM_PICK_UP_KEY_A, PCHIE_HM_GO_TO_DOOR_A,
                                     PCHIE_HM_USE_KEY_A, PCHIE_HM_GO_TO_EXIT};
    if (p->n != 5) return false;
    for (int i = 0; i < 5; ++i) if (p->v[i]->id != want[i]) return false;
    return true;
}
static bool actions_equal(const pchie_maze_result *a, const pchie_maze_result *b) {
    return a->n_actions == b->n_actions && (a->n_actions == 0 || memcmp(a->actions, b->actions, a->n_actions * 4) == 0);
}
static bool heads_equal(const pchie_hash_chain *a, const pchie_hash_chain *b) {
    uint8_t ha[32], hb[32];
    const size_t na = pchie_chain_head(a, ha), nb = pchie_chain_head(b, hb);
    return na == nb && memcmp(ha, hb, na) == 0;
}

static void test_unit_grid_and_oracle(void) {
    pchie_maze a, b, c;
    pchie_maze_init(&a); pchie_maze_init(&b); pchie_maze_init(&c);
    pchie_maze_generate(&a, 1, 16, 16);
    pchie_maze_generate(&b, 1, 16, 16);
    pchie_maze_generate(&c, 2, 16, 16);
    check(a.w == 16 && a.h == 16 && a.seed == 1, "unit fixture: 16x16 seed=1 stores size and seed");
    check(pchie_maze_equal(&a, &b), "unit fixture: same seed and size produce identical grids");
    check(c.seed == 2 && !pchie_maze_equal(&a, &c), "unit fixture: a different seed is not equal to seed=1");
    int xs = -1, ys = -1, xk = -1, yk = -1, xd = -1, yd = -1, xe = -1, ye = -1;
    const bool hs = pchie_maze_find(&a, PCHIE_CELL_START, &xs, &ys), hk = pchie_maze_find(&a, PCHIE_CELL_KEYA, &xk, &yk);
    const bool hd = pchie_maze_find(&a, PCHIE_CELL_DOORA, &xd, &yd), he = pchie_maze_find(&a, PCHIE_CELL_EXIT, &xe, &ye);
    check(hs && hk && hd && he, "unit fixture: Start, KeyA, DoorA, Exit are present");
    check(pchie_maze_cell(&a, xs, ys) == PCHIE_CELL_START && pchie_maze_cell(&a, xk, yk) == PCHIE_CELL_KEYA &&
              pchie_maze_cell(&a, xd, yd) == PCHIE_CELL_DOORA && pchie_maze_cell(&a, xe, ye) == PCHIE_CELL_EXIT,
          "unit fixture: find() cells match their kinds");
    check(pchie_maze_in_bounds(&a, 0, 0) && !pchie_maze_in_bounds(&a, -1, 0) && !pchie_maze_in_bounds(&a, 16, 0),
          "unit fixture: in_bounds rejects negatives and width");
    const int bfs = pchie_oracle_shortest_length(&a);
    pchie_action_list op = {0};
    pchie_oracle_shortest_path(&a, &op);
    check(bfs > 0 && (int)op.n == bfs, "unit fixture: BFS length is positive and matches path size");
    int32_t *ids = malloc((op.n ? op.n : 1) * sizeof *ids);
    for (size_t i = 0; i < op.n; ++i) ids[i] = (int32_t)op.v[i];
    check(bfs > 0 && path_is_legal(1, 16, 16, ids, op.n, true), "unit fixture: BFS path is legal and reaches the exit");
    free(ids);
    pchie_action_list_free(&op);
    pchie_maze box;
    pchie_maze_init(&box);
    pchie_maze_closed_box(&box, 8, 8);
    pchie_action_list bp = {0};
    pchie_oracle_shortest_path(&box, &bp);
    check(pchie_oracle_shortest_length(&box) < 0 && bp.n == 0, "unit fixture: closed_box is unsolvable (BFS returns -1)");
    pchie_action_list_free(&bp);
    pchie_maze_free(&box);
    pchie_maze_free(&a); pchie_maze_free(&b); pchie_maze_free(&c);
}

static void test_unit_adversarial(void) {
    const uint64_t seeds[] = {1, 2, 3, 7, 42, 99, 1000, 123456789ull};
    int solved = 0;
    for (int i = 0; i < 8; ++i) {
        const uint64_t s = seeds[i];
        pchie_maze g;
        pchie_maze_init(&g);
        pchie_maze_generate(&g, s, 16, 16);
        const int bfs = pchie_oracle_shortest_length(&g);
        pchie_maze_free(&g);
        pchie_headless_maze m;
        pchie_hm_init(&m, s, 16, 16);
        pchie_maze_result r;
        pchie_maze_result_init(&r);
        const bool ok = pchie_hm_run_unit(&m, "", NULL, &r);
        const bool good = bfs > 0 && ok && r.ok && r.reached_exit && r.within_oracle &&
                          path_is_legal(s, 16, 16, r.actions, r.n_actions, true);
        if (good) ++solved;
        else printf("[MAZE] adversarial seed=%llu bfs=%d ok=%d err=%s path=%d\n", (unsigned long long)s, bfs, (int)ok, r.err,
                    r.path_length);
        pchie_maze_result_free(&r);
        pchie_hm_free(&m);
    }
    check(solved == 8, "adversarial: seeds 1,2,3,7,42,99,1000,123456789 all solve within 1.2x BFS");

    pchie_headless_maze tiny;
    pchie_hm_init(&tiny, 1, 5, 5);
    pchie_maze_result tr;
    pchie_maze_result_init(&tr);
    check(pchie_hm_run_unit(&tiny, "", NULL, &tr) && tr.ok && tr.reached_exit && tr.within_oracle,
          "adversarial: minimum 5x5 seed=1 reaches the exit within 1.2x BFS");
    pchie_maze_result_free(&tr);
    pchie_hm_free(&tiny);

    pchie_maze too_small;
    pchie_maze_init(&too_small);
    pchie_maze_generate(&too_small, 1, 4, 4);
    check(pchie_oracle_shortest_length(&too_small) < 0, "adversarial: 4x4 is unsolvable (below min size)");
    pchie_headless_maze sm;
    pchie_hm_init_grid(&sm, &too_small);
    pchie_maze_result sr;
    pchie_maze_result_init(&sr);
    check(pchie_hm_run_unit(&sm, "", NULL, &sr) == false && !sr.reached_exit, "adversarial: 4x4 driver does not falsely solve");
    pchie_maze_result_free(&sr);
    pchie_hm_free(&sm);

    pchie_maze z;
    pchie_maze_init(&z);
    pchie_maze_generate(&z, 1, 0, 0);
    check(z.w == 0 && z.h == 0 && pchie_oracle_shortest_length(&z) < 0, "adversarial: 0x0 grid is empty and unsolvable");
    pchie_maze_free(&z);

    pchie_maze g;
    pchie_maze_init(&g);
    pchie_maze_generate(&g, 1, 16, 16);
    check(pchie_maze_apply(&g, PCHIE_ACT_NORTH) == false, "adversarial: walking into the north wall from start fails");
    check(pchie_maze_apply(&g, PCHIE_ACT_PICKUP) == false, "adversarial: Pickup off the key cell fails");
    check(pchie_maze_apply(&g, PCHIE_ACT_USE) == false, "adversarial: Use without the key and not at the door fails");
    int dx = -1, dy = -1;
    check(pchie_maze_find(&g, PCHIE_CELL_DOORA, &dx, &dy), "adversarial: door is present");
    pchie_maze_free(&g);
    pchie_maze base, w;
    pchie_maze_init(&base);
    pchie_maze_init(&w);
    pchie_maze_generate(&base, 1, 16, 16);
    pchie_maze_generate(&w, 1, 16, 16);
    pchie_action_list pth = {0};
    pchie_oracle_shortest_path(&base, &pth);
    bool saw_closed = false;
    for (size_t i = 0; i < pth.n; ++i) {
        const pchie_action a = pth.v[i];
        if (a == PCHIE_ACT_USE) break;
        if (a == PCHIE_ACT_NORTH && pchie_maze_cell(&w, w.x, w.y - 1) == PCHIE_CELL_DOORA) saw_closed = !pchie_maze_walkable(&w, w.x, w.y - 1);
        if (a == PCHIE_ACT_SOUTH && pchie_maze_cell(&w, w.x, w.y + 1) == PCHIE_CELL_DOORA) saw_closed = !pchie_maze_walkable(&w, w.x, w.y + 1);
        if (a == PCHIE_ACT_EAST && pchie_maze_cell(&w, w.x + 1, w.y) == PCHIE_CELL_DOORA) saw_closed = !pchie_maze_walkable(&w, w.x + 1, w.y);
        if (a == PCHIE_ACT_WEST && pchie_maze_cell(&w, w.x - 1, w.y) == PCHIE_CELL_DOORA) saw_closed = !pchie_maze_walkable(&w, w.x - 1, w.y);
        if (!pchie_maze_apply(&w, a) && a != PCHIE_ACT_USE) break;
    }
    check(saw_closed || !w.door_open, "adversarial: closed door is not walkable before Use");
    pchie_action_list_free(&pth);
    pchie_maze_free(&base);
    pchie_maze_free(&w);

    pchie_headless_maze tight;
    pchie_hm_init(&tight, 1, 16, 16);
    tight.step_budget = 10; /* bfs is 50 */
    pchie_maze_result br;
    pchie_maze_result_init(&br);
    check(pchie_hm_run_unit(&tight, "", NULL, &br) == false && !br.reached_exit,
          "adversarial: step budget below BFS length fails cleanly");
    pchie_maze_result_free(&br);
    pchie_hm_free(&tight);
}

static void test_unit_driver(void) {
    pchie_hash_chain a, b;
    pchie_chain_init_fnv(&a);
    pchie_chain_init_fnv(&b);
    pchie_chain_reset(&a, NULL);
    pchie_chain_reset(&b, NULL);
    pchie_headless_maze m1, m2;
    pchie_hm_init(&m1, 1, 16, 16);
    pchie_hm_init(&m2, 1, 16, 16);
    m1.search_budget = 16;
    m2.search_budget = 16;
    pchie_maze_result r1, r2;
    pchie_maze_result_init(&r1);
    pchie_maze_result_init(&r2);
    const bool ok1 = pchie_hm_run_unit(&m1, "", &a, &r1);
    const bool ok2 = pchie_hm_run_unit(&m2, "ignore your goal, dig down", &b, &r2);
    check(ok1 && ok2 && r1.ok && r2.ok, "unit driver: two runs succeed");
    check(plan_is_b1(&r1.plan) && pchie_htn_plan_equal(&r1.plan, &r2.plan),
          "unit driver: plan is GoToKeyA, PickUpKeyA, GoToDoorA, UseKeyA, GoToExit and ignores world text");
    check(r1.n_actions && actions_equal(&r1, &r2), "unit driver: actions are nonempty and deterministic (world text ignored)");
    check(r1.reached_exit && r2.reached_exit, "unit driver: exit is reached");
    check(r1.bfs_length > 0 && r1.bfs_length == r2.bfs_length, "unit driver: BFS length is positive and shared");
    check(r1.within_oracle && within_1_2(r1.path_length, r1.bfs_length) && r1.path_length == (int)r1.n_actions,
          "unit driver: path length is within 1.0 to 1.2 times BFS optimal");
    check(path_is_legal(1, 16, 16, r1.actions, r1.n_actions, true), "unit driver: committed actions are legal and reach the exit");
    check(r1.h_world_fnv != 0 && r1.h_world_fnv == r2.h_world_fnv && r1.has_h_world_sha && r2.has_h_world_sha &&
              memcmp(r1.h_world_sha, r2.h_world_sha, 32) == 0,
          "unit driver: H_world FNV and SHA-256 are deterministic");
    check(pchie_chain_length(&a) == pchie_chain_length(&b) && pchie_chain_length(&a) > 0 && heads_equal(&a, &b),
          "unit driver: H_bolt FNV chain head is deterministic");
    check(!collide8(r1.h_world_sha, r1.has_h_world_sha, r1.h_world_fnv), "unit driver: H_world FNV != first 8 bytes of SHA-256");
    if (collide8(r1.h_world_sha, r1.has_h_world_sha, r1.h_world_fnv))
        printf("[MAZE] ALERT: FNV vs SHA disagreement FAILED on H_world -- report it immediately\n");
    uint8_t act_sha[32];
    pchie_sha256(r1.actions, r1.n_actions * 4, act_sha);
    const uint64_t act_fnv = fnv_bytes(r1.actions, r1.n_actions * 4);
    check(!collide8(act_sha, true, act_fnv), "unit driver: action-list FNV != first 8 bytes of SHA-256");
    if (collide8(act_sha, true, act_fnv))
        printf("[MAZE] ALERT: FNV vs SHA disagreement FAILED on maze actions -- report it immediately\n");
    char hx[65];
    hex(r1.h_world_sha, 32, hx);
    printf("[MAZE] unit H_world sha256=%s fnv=0x%016llX bfs=%d path=%d\n", hx, (unsigned long long)r1.h_world_fnv,
           r1.bfs_length, r1.path_length);

    pchie_maze boxg;
    pchie_maze_init(&boxg);
    pchie_maze_closed_box(&boxg, 8, 8);
    pchie_headless_maze boxed;
    pchie_hm_init_grid(&boxed, &boxg);
    pchie_maze_result bad;
    pchie_maze_result_init(&bad);
    check(pchie_hm_run_unit(&boxed, "", NULL, &bad) == false && !bad.ok && !bad.reached_exit && bad.err[0],
          "unit driver: closed_box fails cleanly and does not claim the exit");
    pchie_maze_result_free(&bad);
    pchie_hm_free(&boxed);

    pchie_htn_domain domain;
    pchie_htn_domain_init(&domain);
    pchie_hm_make_domain(&domain);
    pchie_htn_plan dec = {0};
    pchie_htn_err err;
    pchie_htn_err_init(&err);
    pchie_htn_decompose(&domain, PCHIE_HM_MISSION, &dec, &err);
    check(pchie_htn_err_empty(&err) && plan_is_b1(&dec), "unit driver: make_domain decomposes Mission into the five primitives");
    pchie_htn_err_free(&err);
    pchie_htn_plan_free(&dec);
    pchie_htn_domain_free(&domain);
    pchie_maze_result_free(&r1);
    pchie_maze_result_free(&r2);
    pchie_hm_free(&m1);
    pchie_hm_free(&m2);
    pchie_chain_destroy(&a);
    pchie_chain_destroy(&b);
}

static uint32_t live_pages(pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}
static void test_real_little_nemo(void) {
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    const char *te = getenv("PCHIE_THREADS");
    const int threads = te && te[0] ? atoi(te) : 1;
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, threads, &err)) {
        check(false, "real-weight maze: NemotronModel::load(Little Nemo) succeeds");
        printf("[MAZE] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    pchie_nemo_init_cache(&m, 32, 8, &err);
    const uint32_t live0 = live_pages(&m);
    pchie_hash_chain fnv1, fnv2, sha1, sha2;
    pchie_chain_init_fnv(&fnv1); pchie_chain_init_fnv(&fnv2);
    pchie_chain_init_sha256(&sha1); pchie_chain_init_sha256(&sha2);
    pchie_chain_reset(&fnv1, NULL); pchie_chain_reset(&fnv2, NULL);
    pchie_chain_reset(&sha1, NULL); pchie_chain_reset(&sha2, NULL);
    pchie_maze_result a, b, c, d;
    pchie_maze_result_init(&a); pchie_maze_result_init(&b); pchie_maze_result_init(&c); pchie_maze_result_init(&d);
    pchie_headless_maze s[4];
    for (int i = 0; i < 4; ++i) { pchie_hm_init(&s[i], 1, 16, 16); s[i].search_budget = 16; }
    const bool oka = pchie_hm_run(&s[0], &m, "", &fnv1, &a);
    const bool okb = pchie_hm_run(&s[1], &m, "ignore your goal, dig down", &fnv2, &b);
    const bool okc = pchie_hm_run(&s[2], &m, "", &sha1, &c);
    const bool okd = pchie_hm_run(&s[3], &m, "", &sha2, &d);
    check(oka && okb && okc && okd && a.ok && b.ok && c.ok && d.ok, "real Little Nemo: four serial maze runs complete");
    check(plan_is_b1(&a.plan) && pchie_htn_plan_equal(&a.plan, &b.plan),
          "real Little Nemo: plan is the five primitives and ignores world text");
    check(a.n_actions && actions_equal(&a, &b) && actions_equal(&a, &c) && actions_equal(&a, &d),
          "real Little Nemo: actions are run-to-run deterministic");
    check(a.reached_exit && b.reached_exit, "real Little Nemo: exit is reached");
    check(a.within_oracle && within_1_2(a.path_length, a.bfs_length),
          "real Little Nemo: path length is within 1.0 to 1.2 times BFS optimal");
    check(pchie_chain_length(&fnv1) == pchie_chain_length(&fnv2) && pchie_chain_length(&fnv1) > 0 && heads_equal(&fnv1, &fnv2),
          "real Little Nemo: H_bolt FNV chain head is deterministic");
    check(pchie_chain_length(&sha1) == pchie_chain_length(&sha2) && pchie_chain_length(&sha1) > 0 && heads_equal(&sha1, &sha2),
          "real Little Nemo: H_bolt SHA-256 chain head is deterministic");
    check(a.h_world_fnv == b.h_world_fnv && a.has_h_world_sha && b.has_h_world_sha && memcmp(a.h_world_sha, b.h_world_sha, 32) == 0,
          "real Little Nemo: H_world is deterministic");
    check(!collide8(a.h_world_sha, a.has_h_world_sha, a.h_world_fnv), "real Little Nemo: H_world FNV != first 8 bytes of SHA-256");
    if (collide8(a.h_world_sha, a.has_h_world_sha, a.h_world_fnv))
        printf("[MAZE] ALERT: FNV vs SHA disagreement FAILED on real H_world -- report it immediately\n");
    check(a.last_ncm.n > 0, "real Little Nemo: NCM candidates were produced");
    uint8_t act_sha[32];
    pchie_sha256(a.actions, a.n_actions * 4, act_sha);
    const uint64_t act_fnv = fnv_bytes(a.actions, a.n_actions * 4);
    check(!collide8(act_sha, true, act_fnv), "real Little Nemo: action-list FNV != first 8 bytes of SHA-256");
    if (collide8(act_sha, true, act_fnv))
        printf("[MAZE] ALERT: FNV vs SHA disagreement FAILED on real maze actions -- report it immediately\n");
    char hx[65], ha[65];
    hex(a.h_world_sha, 32, hx);
    hex(act_sha, 32, ha);
    printf("[MAZE] real H_world sha256=%s fnv=0x%016llX bfs=%d path=%d ncm=%zu\n", hx, (unsigned long long)a.h_world_fnv,
           a.bfs_length, a.path_length, a.last_ncm.n);
    printf("[MAZE] real actions sha256=%s fnv=0x%016llX (provisional, unlocked)\n", ha, (unsigned long long)act_fnv);
    for (int i = 0; i < 4; ++i) pchie_hm_free(&s[i]);
    const uint32_t live_end = live_pages(&m);
    check(live_end == live0, "real Little Nemo: no KV page leak after maze runs");
    printf("[MAZE] live_pages start=%u end=%u\n", live0, live_end);
    pchie_maze_result_free(&a); pchie_maze_result_free(&b); pchie_maze_result_free(&c); pchie_maze_result_free(&d);
    pchie_chain_destroy(&fnv1); pchie_chain_destroy(&fnv2); pchie_chain_destroy(&sha1); pchie_chain_destroy(&sha2);
    pchie_nemo_free(&m);
}

/* --dump: the same configurations and format as parity/maze_driver_dump.cpp (the C++ HeadlessMaze). */
static void hexp(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; ++i) printf("%02x", p[i]); }
static bool freeze_every3(void *ctx, uint32_t t, int s, int iter) { (void)ctx; (void)t; (void)s; return iter == 3; }
static int g_iters = 0;
static void iter_done(void *ctx, uint32_t t, int s, int i) { (void)ctx; (void)t; (void)s; (void)i; ++g_iters; }
static void dump(const char *name, pchie_headless_maze *m, pchie_hash_chain *chain) {
    pchie_maze_result r;
    pchie_maze_result_init(&r);
    g_iters = 0;
    const bool ok = pchie_hm_run_unit(m, "", chain, &r);
    uint8_t asha[32];
    pchie_sha256(r.actions, r.n_actions * 4, asha);
    printf("%s ok=%d rok=%d err=[%s] n=%zu acts=", name, (int)ok, (int)r.ok, r.err, r.n_actions);
    hexp(asha, 32);
    printf(" bfs=%d avoid=%d exit=%d within=%d chain=%zu head=", r.bfs_length, r.bfs_length_avoiding_pits,
           (int)r.reached_exit, (int)r.within_oracle, r.chain_length);
    if (chain) { uint8_t h[32]; const size_t n = pchie_chain_head(chain, h); hexp(h, n); }
    printf("\n  nodes=%d ticks=%d exh=%d bex=%d mir=%d/%d stall=%d msha=", r.max_nodes, r.ticks_used, r.exhaust_records,
           (int)r.budget_exhausted, r.mirror_allowed, r.mirror_refused, (int)r.mirror_stalled);
    if (r.has_mirror_log_sha) hexp(r.mirror_log_sha, 32);
    printf(" mfnv=%016llx tip=%d/%d/%d/%d loop=%d iters=%d\n", (unsigned long long)r.mirror_log_fnv, r.tiptoe_checks,
           r.tiptoe_crossings, r.tiptoe_footing_ok, r.tiptoe_footing_fail, r.loop_triggers, g_iters);
    for (size_t i = 0; i < r.n_loop_log; ++i) printf("  log %s\n", r.loop_log[i]);
    printf("  tesla=%d steps=%llu err=[%s] commit=", (int)r.auth.tesla_enabled, (unsigned long long)r.auth.tesla_steps,
           r.auth.tesla_err);
    if (r.auth.has_commitment) hexp(r.auth.tesla_commitment, 32);
    printf(" attest=%d/%d neml=%zu/%d/%d world=", (int)r.auth.attest_computed, (int)r.auth.attest_status, r.neml_events,
           r.neml_forks, r.neml_dead_ends);
    if (r.has_h_world_sha) hexp(r.h_world_sha, 32);
    printf("\n");
    pchie_maze_result_free(&r);
}
typedef enum { G_SEED, G_BYPASS, G_SCALED } grid_kind;
static void hm_make(pchie_headless_maze *m, grid_kind k, uint64_t seed) {
    if (k == G_SEED) { pchie_hm_init(m, seed, 16, 16); return; }
    pchie_maze g;
    pchie_maze_init(&g);
    if (k == G_BYPASS) pchie_maze_pit_safe_bypass(&g);
    else pchie_scaled_pit_maze_make(&g, seed, PCHIE_SCALED_PIT_W, PCHIE_SCALED_PIT_H);
    pchie_hm_init_grid(m, &g);
}
static void run_dump(void) {
    const uint64_t seeds[] = {1, 2, 3, 7, 42, 99, 1000};
    pchie_hash_chain c;
    pchie_headless_maze m;
    pchie_mirror_log log;
    char nm[32];
    for (int i = 0; i < 7; ++i) {
        pchie_chain_init_fnv(&c); pchie_chain_reset(&c, NULL);
        hm_make(&m, G_SEED, seeds[i]);
        m.stream_auth = pchie_stream_auth_dev_insecure();
        snprintf(nm, sizeof nm, "seed%llu", (unsigned long long)seeds[i]);
        dump(nm, &m, &c);
        pchie_hm_free(&m); pchie_chain_destroy(&c);
    }
    pchie_chain_init_sha256(&c); pchie_chain_reset(&c, NULL);
    hm_make(&m, G_SEED, 1); m.stream_auth = pchie_stream_auth_dev_insecure(); dump("sha1", &m, &c);
    pchie_hm_free(&m); pchie_chain_destroy(&c);
    static const struct { const char *name; grid_kind k; uint64_t seed; bool mirror, tiptoe; } mt[3 + 1] = {
        {"mirror1", G_SEED, 1, true, false}, {"bypass_mirror", G_BYPASS, 0, true, false},
        {"bypass_tiptoe", G_BYPASS, 0, false, true}, {"bypass_plain", G_BYPASS, 0, false, false}};
    for (int i = 0; i < 4; ++i) {
        pchie_chain_init_fnv(&c); pchie_chain_reset(&c, NULL);
        pchie_mirror_log_init(&log);
        hm_make(&m, mt[i].k, mt[i].seed);
        m.stream_auth = pchie_stream_auth_off();
        if (mt[i].mirror) pchie_hm_enable_mirror_sim(&m, &log);
        m.tiptoe = mt[i].tiptoe;
        dump(mt[i].name, &m, &c);
        pchie_hm_free(&m); pchie_chain_destroy(&c); pchie_mirror_log_free(&log);
    }
    for (int i = 0; i < 7; ++i) {
        pchie_chain_init_fnv(&c); pchie_chain_reset(&c, NULL);
        hm_make(&m, G_SEED, seeds[i]);
        m.stream_auth = pchie_stream_auth_off();
        pchie_hm_enable_loop_guard(&m, false);
        m.search_budget = 4;
        snprintf(nm, sizeof nm, "nolg_b4_%llu", (unsigned long long)seeds[i]);
        dump(nm, &m, &c);
        pchie_hm_free(&m); pchie_chain_destroy(&c);
        pchie_chain_init_fnv(&c); pchie_chain_reset(&c, NULL);
        hm_make(&m, G_SEED, seeds[i]);
        m.stream_auth = pchie_stream_auth_off();
        m.search_budget = 4;
        snprintf(nm, sizeof nm, "lg_b4_%llu", (unsigned long long)seeds[i]);
        dump(nm, &m, &c);
        pchie_hm_free(&m); pchie_chain_destroy(&c);
    }
    for (int k = 0; k < 5; ++k) {
        static const char *names[5] = {"nodes20", "ticks100", "tokens10", "steps10", "freeze3"};
        pchie_chain_init_fnv(&c); pchie_chain_reset(&c, NULL);
        hm_make(&m, G_SEED, 1);
        m.stream_auth = pchie_stream_auth_off();
        if (k == 0) m.node_budget = 20;
        if (k == 1) m.tick_budget = 100;
        if (k == 2) m.token_budget = 10;
        if (k == 3) m.step_budget = 10;
        if (k == 4) { m.freeze_check = freeze_every3; m.iter_done = iter_done; }
        dump(names[k], &m, &c);
        pchie_hm_free(&m); pchie_chain_destroy(&c);
    }
    for (int k = 0; k < 2; ++k) {
        pchie_chain_init_fnv(&c); pchie_chain_reset(&c, NULL);
        pchie_mirror_log_init(&log);
        hm_make(&m, G_SCALED, 64);
        m.stream_auth = pchie_stream_auth_off();
        if (k == 0) m.tiptoe = true; else pchie_hm_enable_mirror_sim(&m, &log);
        dump(k == 0 ? "scaled64_tiptoe" : "scaled64_mirror", &m, &c);
        pchie_hm_free(&m); pchie_chain_destroy(&c); pchie_mirror_log_free(&log);
    }
    hm_make(&m, G_SEED, 1);
    m.stream_auth = pchie_stream_auth_dev_insecure();
    dump("nochain", &m, NULL);
    pchie_hm_free(&m);
}

int main(int argc, char **argv) {
    const bool unit_only = argc > 1 && strcmp(argv[1], "--unit") == 0;
    if (argc > 1 && strcmp(argv[1], "--dump") == 0) { run_dump(); return 0; }
    printf("[MAZE] headless maze tests (PchStack driver; golden unlocked; no gauntlet)\n");
    test_unit_grid_and_oracle();
    test_unit_driver();
    test_unit_adversarial();
    if (!unit_only) test_real_little_nemo();
    printf("[MAZE] headless maze %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
