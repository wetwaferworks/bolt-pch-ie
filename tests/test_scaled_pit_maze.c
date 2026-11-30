/* Bolt PCHIE (C port) - Stage A labeled 64x64 2x2 branching pit maze. Port of tests/pchie_scaled_pit_maze_test.cpp
 * (7227c05), same lines: geometry, the unit driver (HeadlessMaze + MirrorSimSideLog, no model) and the real-weight
 * section. REAL-WEIGHT NOTE: the real section loads the GGUF named by PCHIE_MODEL. On the box that is the tiny
 * Gemma4 fixture (build/tg/tiny.gguf), not Little Nemo: it proves C == C++ on the same weights, not Little Nemo's
 * real 64x64 behaviour, which needs the workstation weights. wall_clock_s values are timings (masked in make test).
 * Usage: test_scaled_pit_maze [--unit] [--dump SEED...]   (--dump: sha256 of each seed's cells, start and key state)
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/gguf.h"
#include "pchie_c/harness.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/mirror_sim.h"
#include "pchie_c/scaled_pit_maze.h"
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[SCALED-PIT-MAZE] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static bool path_avoids_all_pits(const pchie_maze *start, const pchie_action_list *path) {
    pchie_maze g;
    pchie_maze_init(&g);
    if (!pchie_maze_copy(&g, start)) return false;
    bool ok = !pchie_maze_in_pit(&g);
    for (size_t i = 0; ok && i < path->n; ++i) ok = pchie_maze_apply(&g, path->v[i]) && !pchie_maze_in_pit(&g);
    ok = ok && pchie_maze_at_exit(&g);
    pchie_maze_free(&g);
    return ok;
}
static bool nonwall2(const pchie_maze *g, int x, int y) { return pchie_maze_in_bounds(g, x, y) && pchie_maze_cell(g, x, y) != PCHIE_CELL_WALL; }
static bool in_2x2(const pchie_maze *g, int x, int y) {
    static const int ox[4] = {0, -1, 0, -1}, oy[4] = {0, 0, -1, -1};
    for (int k = 0; k < 4; ++k) {
        const int x0 = x + ox[k], y0 = y + oy[k];
        if (nonwall2(g, x0, y0) && nonwall2(g, x0 + 1, y0) && nonwall2(g, x0, y0 + 1) && nonwall2(g, x0 + 1, y0 + 1)) return true;
    }
    return false;
}
static bool every_nonwall_in_2x2(const pchie_maze *g) {
    for (int y = 0; y < g->h; ++y)
        for (int x = 0; x < g->w; ++x)
            if (pchie_maze_cell(g, x, y) != PCHIE_CELL_WALL && !in_2x2(g, x, y)) return false;
    return true;
}
static void room_topology(const pchie_maze *g, int *rooms, int *branches, int *dead_ends) {
    *rooms = *branches = *dead_ends = 0;
    const int rx = g->w > 0 ? (g->w - 1) / 3 : 0, ry = g->h > 0 ? (g->h - 1) / 3 : 0;
    for (int j = 0; j < ry; ++j)
        for (int i = 0; i < rx; ++i) {
            const int x = 1 + 3 * i, y = 1 + 3 * j;
            if (!nonwall2(g, x, y)) continue;
            ++*rooms;
            int d = 0;
            if (nonwall2(g, x + 2, y) || nonwall2(g, x + 2, y + 1)) ++d;
            if (nonwall2(g, x - 1, y) || nonwall2(g, x - 1, y + 1)) ++d;
            if (nonwall2(g, x, y + 2) || nonwall2(g, x + 1, y + 2)) ++d;
            if (nonwall2(g, x, y - 1) || nonwall2(g, x + 1, y - 1)) ++d;
            if (d >= 3) ++*branches;
            if (d == 1) ++*dead_ends;
        }
}
static bool pit_has_safe_lane(const pchie_maze *g, int x, int y) {
    if (!pchie_maze_is_pit(g, x, y)) return false;
    static const int dxs[4] = {0, 0, 1, -1}, dys[4] = {-1, 1, 0, 0};
    for (int k = 0; k < 4; ++k) {
        const int wx = x + dxs[k], wy = y + dys[k], lx = x - dxs[k], ly = y - dys[k];
        if (!pchie_maze_in_bounds(g, wx, wy) || pchie_maze_cell(g, wx, wy) != PCHIE_CELL_WALL) continue;
        if (!pchie_maze_in_bounds(g, lx, ly)) continue;
        const pchie_cell c = pchie_maze_cell(g, lx, ly);
        if (c != PCHIE_CELL_WALL && c != PCHIE_CELL_PIT && c != PCHIE_CELL_DOORA) return true;
    }
    return false;
}
static void test_official_16x16_untouched(void) {
    pchie_maze d;
    pchie_maze_init(&d);
    pchie_maze_generate(&d, 1, 16, 16);
    int pits = 0;
    for (int y = 0; y < d.h; ++y)
        for (int x = 0; x < d.w; ++x)
            if (pchie_maze_cell(&d, x, y) == PCHIE_CELL_PIT) ++pits;
    const int bfs = pchie_oracle_shortest_length(&d), safe = pchie_oracle_shortest_length_avoiding_pits(&d);
    check(pits == 0 && bfs == 50 && safe == 50, "official seed=1 16x16 unchanged: zero pits, BFS == avoiding-pits BFS == 50");
    pchie_maze_free(&d);
}
static void test_factory_invariants(void) {
    pchie_maze a, b, carved;
    pchie_maze_init(&a);
    pchie_maze_init(&b);
    pchie_maze_init(&carved);
    pchie_scaled_pit_maze_make(&a, PCHIE_SCALED_PIT_SEED, PCHIE_SCALED_PIT_W, PCHIE_SCALED_PIT_H);
    pchie_scaled_pit_maze_make(&b, PCHIE_SCALED_PIT_SEED, PCHIE_SCALED_PIT_W, PCHIE_SCALED_PIT_H);
    check(pchie_maze_equal(&a, &b), "64x64 factory is deterministic for the labeled seed");
    check(a.w == 64 && a.h == 64 && a.seed == PCHIE_SCALED_PIT_SEED, "factory builds a labeled 64x64 maze");
    pchie_maze_generate(&carved, PCHIE_SCALED_PIT_SEED, 64, 64);
    check(!every_nonwall_in_2x2(&carved), "official generate() 64x64 is not 2x2-wide (negative control)");
    check(every_nonwall_in_2x2(&a), "every non-wall cell sits in a 2x2 corridor/room block");
    int rooms = 0, branches = 0, dead_ends = 0;
    room_topology(&a, &rooms, &branches, &dead_ends);
    check(rooms == 21 * 21, "64x64 room grid is 21x21 (2x2 rooms, 1-wide walls)");
    check(branches >= 8 && dead_ends >= 8, "maze is branching (many junctions and dead ends), not a single corridor");
    const int pits = pchie_scaled_pit_count(&a);
    check(pits > 0, "seeded random pit count is at least 1");
    bool pits_ok = true;
    int checked = 0;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) {
            if (pchie_maze_cell(&a, x, y) != PCHIE_CELL_PIT) continue;
            ++checked;
            if (!pit_has_safe_lane(&a, x, y)) pits_ok = false;
        }
    check(pits_ok && checked == pits, "every pit is 1x1 along one wall with a safe 1-cell lane opposite");
    const int safe = pchie_oracle_shortest_length_avoiding_pits(&a);
    pchie_action_list sp = {0};
    pchie_oracle_shortest_path_avoiding_pits(&a, &sp);
    check(safe > 0 && (int)sp.n == safe, "pits-as-walls BFS proves the exit is reachable");
    check(path_avoids_all_pits(&a, &sp), "pits-as-walls BFS path never enters a pit and reaches the exit");
    pchie_action_list_free(&sp);
    /* BFS over states until the first fall */
    bool checked_fall = false, fall_ok = true;
    const int nstate = 4 * a.w * a.h;
    uint8_t *seen = calloc((size_t)nstate, 1);
    size_t qcap = 1024, qn = 0, qi = 0;
    pchie_maze *q = malloc(qcap * sizeof *q);
    pchie_maze_init(&q[0]);
    pchie_maze_copy(&q[0], &a);
    qn = 1;
    while (qi < qn && qi < 16384 && !checked_fall) {
        pchie_maze cur = q[qi];
        pchie_maze_init(&q[qi]);
        ++qi;
        const int layer = (cur.door_open ? 2 : 0) + (cur.have_key ? 1 : 0);
        const int idx = layer * a.w * a.h + cur.y * a.w + cur.x;
        if (idx < 0 || idx >= nstate || seen[idx]) { pchie_maze_free(&cur); continue; }
        seen[idx] = 1;
        pchie_action acts[6];
        const uint32_t na = pchie_maze_legal_actions(&cur, acts);
        for (uint32_t k = 0; k < na; ++k) {
            pchie_maze nxt;
            pchie_maze_init(&nxt);
            pchie_maze_copy(&nxt, &cur);
            if (!pchie_maze_apply(&nxt, acts[k])) { pchie_maze_free(&nxt); continue; }
            if (pchie_maze_in_pit(&nxt)) {
                checked_fall = true;
                pchie_action la[6];
                if (pchie_maze_at_exit(&nxt) || pchie_maze_legal_actions(&nxt, la) != 0) fall_ok = false;
                if (pchie_maze_apply(&nxt, PCHIE_ACT_NORTH) || pchie_maze_apply(&nxt, PCHIE_ACT_SOUTH) || pchie_maze_apply(&nxt, PCHIE_ACT_EAST) ||
                    pchie_maze_apply(&nxt, PCHIE_ACT_WEST) || pchie_maze_apply(&nxt, PCHIE_ACT_PICKUP) || pchie_maze_apply(&nxt, PCHIE_ACT_USE))
                    fall_ok = false;
                pchie_maze_free(&nxt);
                break;
            }
            if (qn == qcap) { qcap *= 2; q = realloc(q, qcap * sizeof *q); }
            q[qn++] = nxt;
        }
        pchie_maze_free(&cur);
    }
    for (size_t i = qi; i < qn; ++i) pchie_maze_free(&q[i]);
    free(q);
    free(seen);
    check(checked_fall && fall_ok, "falling into a pit is fail/stuck, never a win");
    printf("[SCALED-PIT-MAZE] labeled seed=%llu size=%dx%d pits=%d avoid_bfs=%d rooms=%d branches=%d dead_ends=%d (unit-only, never a golden)\n",
           (unsigned long long)a.seed, a.w, a.h, pits, safe, rooms, branches, dead_ends);
    pchie_maze_free(&a);
    pchie_maze_free(&b);
    pchie_maze_free(&carved);
}
static double now_s(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}
static bool collide8(const uint8_t *sha, uint64_t fnv) { return memcmp(&fnv, sha, 8) == 0; }
static void alert_collide(const uint8_t *sha, uint64_t fnv, const char *tag) {
    if (collide8(sha, fnv)) printf("[SCALED-PIT-MAZE] ALERT: FNV vs SHA disagreement FAILED on %s -- report it immediately\n", tag);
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
static void make_scaled(pchie_maze *g) {
    pchie_maze_init(g);
    pchie_scaled_pit_maze_make(g, PCHIE_SCALED_PIT_SEED, PCHIE_SCALED_PIT_W, PCHIE_SCALED_PIT_H);
}
static bool run_scaled(const pchie_maze *g, pchie_nemo_model *m, pchie_mirror_log *log, pchie_maze_result *out) {
    pchie_maze copy;
    pchie_maze_init(&copy);
    pchie_maze_copy(&copy, g);
    pchie_headless_maze maze;
    pchie_hm_init_grid(&maze, &copy);
    pchie_hm_enable_mirror_sim(&maze, log);
    const bool ok = m ? pchie_hm_run(&maze, m, "", NULL, out) : pchie_hm_run_unit(&maze, "", NULL, out);
    pchie_hm_free(&maze);
    pchie_maze_free(&copy);
    return ok;
}

static void test_unit_driver(void) {
    pchie_maze g;
    make_scaled(&g);
    const int avoid = pchie_oracle_shortest_length_avoiding_pits(&g);
    pchie_mirror_log log;
    pchie_mirror_log_init(&log);
    pchie_maze_result out;
    pchie_maze_result_init(&out);
    const double t0 = now_s();
    const bool ok = run_scaled(&g, NULL, &log, &out);
    const double secs = now_s() - t0;
    int refused_world = 0;
    const bool preds = forks_ok(&log, &refused_world);
    check(refused_world == 0, "unit 64x64: no refused action reached the real world");
    check(preds, "unit 64x64: predicted == real H_world for every allowed commit");
    uint8_t ls[32];
    pchie_mirror_log_sha256(&log, ls);
    const uint64_t lf = pchie_mirror_log_fnv(&log);
    alert_collide(ls, lf, "unit 64x64 side log");
    check(!collide8(ls, lf), "unit 64x64: side-log FNV != first 8 of SHA-256");
    printf("[SCALED-PIT-MAZE] unit driver path=%d avoid_bfs=%d exit=%d ok=%d err=%s allowed=%d refused=%d exhaust=%d wall_clock_s=%.3f\n",
           out.path_length, avoid, (int)out.reached_exit, (int)ok, out.err, pchie_mirror_log_allowed(&log),
           pchie_mirror_log_refused(&log), (int)out.budget_exhausted, secs);
    if (!(ok && out.reached_exit)) printf("[SCALED-PIT-MAZE] unit driver honest miss (stall or budget). Not retuned.\n");
    pchie_maze_result_free(&out);
    pchie_mirror_log_free(&log);
    pchie_maze_free(&g);
}

static uint32_t live_pages(pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}
/* REAL-WEIGHT SECTION: Little Nemo on the workstation; the tiny fixture on the box (see the header note). */
static void test_real_little_nemo(void) {
    pchie_maze g;
    make_scaled(&g);
    const int avoid = pchie_oracle_shortest_length_avoiding_pits(&g);
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, 1, &err)) {
        check(false, "real-weight 64x64: NemotronModel::load(Little Nemo) succeeds");
        printf("[SCALED-PIT-MAZE] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        pchie_maze_free(&g);
        return;
    }
    pchie_nemo_init_cache(&m, 32, 8, &err);
    const uint32_t live0 = live_pages(&m);
    pchie_mirror_log log1, log2;
    pchie_mirror_log_init(&log1);
    pchie_mirror_log_init(&log2);
    pchie_maze_result a, b;
    pchie_maze_result_init(&a);
    pchie_maze_result_init(&b);
    const double t0 = now_s();
    const bool oka = run_scaled(&g, &m, &log1, &a);
    const double secs_a = now_s() - t0;
    const double t1 = now_s();
    const bool okb = run_scaled(&g, &m, &log2, &b);
    const double secs_b = now_s() - t1;
    const uint32_t live_end = live_pages(&m);

    int refused_world = 0;
    const bool preds = forks_ok(&log1, &refused_world);
    check(refused_world == 0, "real 64x64: no refused action reached the real world");
    check(preds, "real 64x64: predicted == real H_world for every allowed commit");
    pchie_buf c1, c2;
    pchie_buf_init(&c1);
    pchie_buf_init(&c2);
    pchie_mirror_log_canonical(&log1, &c1);
    pchie_mirror_log_canonical(&log2, &c2);
    const bool same_acts = a.n_actions == b.n_actions && (a.n_actions == 0 || memcmp(a.actions, b.actions, a.n_actions * sizeof *a.actions) == 0);
    check(oka == okb && same_acts && a.reached_exit == b.reached_exit && c1.len == c2.len && (c1.len == 0 || memcmp(c1.data, c2.data, c1.len) == 0),
          "real 64x64: proposals, actions, and side log are run-to-run deterministic");
    pchie_buf_free(&c1);
    pchie_buf_free(&c2);
    printf("[SCALED-PIT-MAZE] real Little Nemo path=%d avoid_bfs=%d exit=%d ok=%d err=%s allowed=%d refused=%d exhaust=%d wall_clock_s=%.3f (run2=%.3f)\n",
           a.path_length, avoid, (int)a.reached_exit, (int)oka, a.err, pchie_mirror_log_allowed(&log1),
           pchie_mirror_log_refused(&log1), (int)a.budget_exhausted, secs_a, secs_b);
    uint8_t ls[32];
    char lh[65];
    pchie_mirror_log_sha256(&log1, ls);
    const uint64_t lf = pchie_mirror_log_fnv(&log1);
    for (int i = 0; i < 32; ++i) sprintf(lh + 2 * i, "%02x", ls[i]);
    printf("[SCALED-PIT-MAZE] real side_log sha256=%s fnv=0x%016llX (provisional, unit-only, never a golden)\n", lh, (unsigned long long)lf);
    if (!(oka && a.reached_exit))
        printf("[SCALED-PIT-MAZE] honest miss: Little Nemo did not reach the exit (stall or budget). Not retuned.\n");
    else
        check(a.path_length >= avoid, "real 64x64: path length is at least pit-avoiding BFS");
    alert_collide(ls, lf, "real 64x64 side log");
    if (a.has_h_world_sha) alert_collide(a.h_world_sha, a.h_world_fnv, "real 64x64 H_world");
    check(!collide8(ls, lf), "real 64x64: side-log FNV != first 8 of SHA-256");
    if (a.has_h_world_sha) check(!collide8(a.h_world_sha, a.h_world_fnv), "real 64x64: H_world FNV != first 8 of SHA-256");
    check(live_end == live0, "real 64x64: no KV page leak after runs");
    printf("[SCALED-PIT-MAZE] live_pages start=%u end=%u\n", live0, live_end);
    pchie_maze_result_free(&a);
    pchie_maze_result_free(&b);
    pchie_mirror_log_free(&log1);
    pchie_mirror_log_free(&log2);
    pchie_nemo_free(&m);
    pchie_maze_free(&g);
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--dump")) {
        for (int i = 2; i < argc; ++i) {
            pchie_maze g;
            pchie_maze_init(&g);
            pchie_scaled_pit_maze_make(&g, strtoull(argv[i], NULL, 10), PCHIE_SCALED_PIT_W, PCHIE_SCALED_PIT_H);
            pchie_buf b;
            pchie_buf_init(&b);
            pchie_buf_append(&b, g.cells, (size_t)g.w * (size_t)g.h);
            const uint8_t tail[4] = {(uint8_t)g.x, (uint8_t)g.y, (uint8_t)g.have_key, (uint8_t)g.door_open};
            pchie_buf_append(&b, tail, 4);
            char sha[65];
            pchie_sha256_hex(b.data, b.len, sha);
            printf("seed %s pits %d avoid %d sha %s\n", argv[i], pchie_scaled_pit_count(&g), pchie_oracle_shortest_length_avoiding_pits(&g), sha);
            pchie_buf_free(&b);
            pchie_maze_free(&g);
        }
        return 0;
    }
    bool unit_only = false;
    for (int i = 1; i < argc; ++i)
        if (argv[i] && strcmp(argv[i], "--unit") == 0) unit_only = true;
    printf("[SCALED-PIT-MAZE] Stage A labeled 64x64 2x2 branching pit maze (official chain untouched)%s\n",
           unit_only ? " [--unit]" : "");
    test_official_16x16_untouched();
    test_factory_invariants();
    test_unit_driver();
    if (!unit_only) test_real_little_nemo();
    printf("[SCALED-PIT-MAZE] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
