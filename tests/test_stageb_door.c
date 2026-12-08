/* Bolt PCHIE (C port) - Stage B labeled 2-door logic-gate maze tests. Port of tests/pchie_stageb_door_test.cpp
 * (7227c05). Sections official_invariance, factory, door_tasks_and_grader, door_invariant and the unit driver
 * match the C++ output line for line (wall_clock_s is compared after masking). The real Little Nemo section runs
 * when a model path resolves and --unit is not set.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _POSIX_C_SOURCE 200809L /* clock_gettime and CLOCK_MONOTONIC under -std=c11 */
#include "pchie_c/headless_maze.h"
#include "pchie_c/kv_pool.h"
#include "pchie_c/sha256.h"
#include "pchie_c/stageb.h"
#include "pchie_c/stageb_maze.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

static int g_fail = 0;
static int g_workers = 1;
static bool g_loop_guard = true;
static pchie_stream_auth_flags g_stream_auth; /* set in main from parse_stream_auth_flags */

static int default_workers(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned hw = (unsigned)si.dwNumberOfProcessors;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    unsigned hw = n > 0 ? (unsigned)n : 0;
#endif
    if (hw == 0) return 1;
    if (hw > (unsigned)PCHIE_JOIN_MAX_WORKERS) return PCHIE_JOIN_MAX_WORKERS;
    return (int)hw;
}

static uint32_t live_pages(const pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}

static void check(bool ok, const char *what) {
    printf("[STAGE-B] %-79s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static bool collide8(const uint8_t *sha, uint64_t fnv) { return memcmp(&fnv, sha, 8) == 0; }
static void alert_collide(const uint8_t *sha, uint64_t fnv, const char *tag) {
    if (collide8(sha, fnv)) printf("[STAGE-B] ALERT: FNV vs SHA disagreement FAILED on %s -- report it immediately\n", tag);
}
static void hex(const uint8_t *p, size_t n, char *out) { for (size_t i = 0; i < n; ++i) sprintf(out + 2 * i, "%02x", p[i]); out[2 * n] = 0; }

static const char *kB1WorldSha = "457668e71e112ab1fee54d08220ad5dc445245f53a1a91390c95d8c324be8ec5";
static const uint64_t kB1WorldFnv = 0xD968C7EE5D48C403ull;
static const char *kTraceDraftKeySha = "32a5a92832e94043ef9252ebf581374e52ebf164520afaa616d1347fdeda520f";
static const uint64_t kTraceDraftKeyFnv = 0x4DA259404F3809EAull;

static void test_official_invariance(void) {
    pchie_maze def;
    pchie_maze_init(&def);
    pchie_maze_generate(&def, 1, 16, 16);
    check(pchie_oracle_shortest_length(&def) == 50, "official seed=1 16x16 maze BFS is still 50");
    pchie_maze_free(&def);
    pchie_headless_maze maze;
    pchie_hm_init(&maze, 1, 16, 16);
    pchie_maze_result out;
    pchie_maze_result_init(&out);
    const bool ok = pchie_hm_run_unit(&maze, "", NULL, &out);
    check(ok && out.reached_exit && out.path_length == 50, "official maze unit driver still reaches the exit in 50");
    char wh[65] = "";
    if (out.has_h_world_sha) hex(out.h_world_sha, 32, wh);
    check(strcmp(wh, kB1WorldSha) == 0 && out.h_world_fnv == kB1WorldFnv,
          "official maze H_world sha256/fnv unchanged (457668e7... / 0xD968C7EE5D48C403)");
    pchie_maze_result_free(&out);
    pchie_hm_free(&maze);
    uint8_t ks[32];
    char kh[65];
    pchie_trace_l1_key_sha256(ks);
    hex(ks, 32, kh);
    check(strcmp(kh, kTraceDraftKeySha) == 0 && pchie_trace_l1_key_fnv() == kTraceDraftKeyFnv,
          "Trace L1 draft key sha256/fnv unchanged (Stage B ids not added to it)");
    size_t nt = 0;
    const pchie_trace_l1_task *tasks = pchie_trace_l1_tasks(&nt);
    char p[256];
    pchie_trace_l1_prompt_for(&tasks[0], p, sizeof p);
    check(nt == 10 && strcmp(p, "L1 task L1-D0. Place one component facing north. south=0 west=64 east=1. Goal output at north=0.") == 0,
          "recorded Trace L1 prompt format and ids unchanged");
}

static bool in_2x2_nonwall_block(const pchie_sb_grid *g, int x, int y) {
    static const int ox[4] = {0, -1, 0, -1}, oy[4] = {0, 0, -1, -1};
    for (int k = 0; k < 4; ++k) {
        const int x0 = x + ox[k], y0 = y + oy[k];
        bool ok = true;
        for (int dy = 0; dy < 2 && ok; ++dy)
            for (int dx = 0; dx < 2 && ok; ++dx)
                if (!pchie_sb_in_bounds(g, x0 + dx, y0 + dy) || pchie_sb_cell_at(g, x0 + dx, y0 + dy) == PCHIE_SB_WALL) ok = false;
        if (ok) return true;
    }
    return false;
}
static bool sb_open(const pchie_sb_grid *g, int x, int y) {
    return pchie_sb_in_bounds(g, x, y) && pchie_sb_cell_at(g, x, y) != PCHIE_SB_WALL && pchie_sb_cell_at(g, x, y) != PCHIE_SB_DOOR;
}
static void section_topology(const pchie_sb_grid *g, int section, int *rooms, int *dead_ends, int *branches) {
    *rooms = *dead_ends = *branches = 0;
    for (int j = 0; j < PCHIE_SB_ROOMS_Y; ++j)
        for (int ii = 0; ii < PCHIE_SB_SECTION_ROOMS_X; ++ii) {
            const int i = section * PCHIE_SB_SECTION_ROOMS_X + ii;
            const int x = pchie_sb_room_origin_x(i), y = pchie_sb_room_origin_y(j);
            if (!sb_open(g, x, y)) continue;
            ++*rooms;
            int d = 0;
            if (sb_open(g, x + 2, y) || sb_open(g, x + 2, y + 1)) ++d;
            if (sb_open(g, x - 1, y) || sb_open(g, x - 1, y + 1)) ++d;
            if (sb_open(g, x, y + 2) || sb_open(g, x + 1, y + 2)) ++d;
            if (sb_open(g, x, y - 1) || sb_open(g, x + 1, y - 1)) ++d;
            if (d == 1) ++*dead_ends;
            if (d >= 3) ++*branches;
        }
}

static void test_factory(void) {
    pchie_sb_grid a, b, other;
    pchie_sb_factory_make(&a, PCHIE_SB_LABELED_SEED);
    pchie_sb_factory_make(&b, PCHIE_SB_LABELED_SEED);
    pchie_buf ca, cb;
    pchie_buf_init(&ca);
    pchie_buf_init(&cb);
    pchie_sb_canonical(&a, &ca);
    pchie_sb_canonical(&b, &cb);
    check(pchie_sb_equal(&a, &b) && ca.len == cb.len && memcmp(ca.data, cb.data, ca.len) == 0,
          "Stage B factory is deterministic for the labeled seed");
    pchie_buf_free(&ca);
    pchie_buf_free(&cb);
    check(a.seed == PCHIE_SB_LABELED_SEED && PCHIE_SB_LABELED_SEED == 7 && a.w == 28 && a.h == 10,
          "labeled seed=7, 28x10 (3 sections x 3x3 rooms of 2x2)");
    pchie_sb_factory_make(&other, 8);
    check(!pchie_sb_equal(&other, &a), "a different seed gives a different labeled layout");
    bool all2x2 = true;
    int bad_cells = 0, doors[2] = {0, 0}, starts = 0, exits = 0;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) {
            const pchie_sb_cell c = pchie_sb_cell_at(&a, x, y);
            if (c == PCHIE_SB_WALL) continue;
            if (!in_2x2_nonwall_block(&a, x, y)) all2x2 = false;
            if (c == PCHIE_SB_DOOR) {
                const int k = pchie_sb_door_at(&a, x, y);
                if (k == 0 || k == 1) ++doors[k];
                else ++bad_cells;
            } else if (c == PCHIE_SB_START) {
                ++starts;
            } else if (c == PCHIE_SB_EXIT) {
                ++exits;
            } else if (c != PCHIE_SB_FLOOR) {
                ++bad_cells;
            }
            if (c != PCHIE_SB_DOOR && pchie_sb_door_at(&a, x, y) != -1) ++bad_cells;
        }
    check(all2x2, "every non-wall cell sits in a 2x2 block (two-cell-wide corridors)");
    check(doors[0] == 2 && doors[1] == 2 && bad_cells == 0, "exactly two doors, each a 2-cell throat, ids 0 and 1");
    check(starts == 1 && exits == 1, "one start, one exit");
    check(a.x == 1 && a.y == 1 && pchie_sb_cell_at(&a, 1, 1) == PCHIE_SB_START, "agent starts on the start cell in room (0,0)");
    check(!pchie_sb_door_is_open(&a, 0) && !pchie_sb_door_is_open(&a, 1), "both doors start closed");
    int total_rooms = 0, total_dead = 0;
    bool each_branchy = true;
    for (int s = 0; s < PCHIE_SB_SECTIONS; ++s) {
        int rooms = 0, dead = 0, br = 0;
        section_topology(&a, s, &rooms, &dead, &br);
        total_rooms += rooms;
        total_dead += dead;
        if (rooms != 9 || dead < 1) each_branchy = false;
    }
    check(total_rooms == 27 && each_branchy, "3 sections of 9 rooms, each section has at least one dead end (not a corridor)");
    const int all_open = pchie_sb_shortest_length_all_open(&a);
    check(all_open > 0, "all-doors-open BFS reaches the exit");
    check(pchie_sb_shortest_length_to_exit(&a) < 0, "with both doors closed the exit is unreachable");
    check(pchie_sb_dist_to_subgoal(&a, PCHIE_SB_GO_TO_DOOR0) > 0, "door 0 is reachable (adjacent cell) from the start with doors closed");
    check(pchie_sb_dist_to_subgoal(&a, PCHIE_SB_GO_TO_DOOR1) < 0, "door 1 is not reachable until door 0 opens (sectional)");
    printf("[STAGE-B] labeled seed=%llu size=%dx%d rooms=%d dead_ends=%d all_open_bfs=%d (unit-only, never a golden)\n",
           (unsigned long long)a.seed, a.w, a.h, total_rooms, total_dead, all_open);
    for (int y = 0; y < a.h; ++y) {
        char row[PCHIE_SB_WIDTH + 1];
        for (int x = 0; x < a.w; ++x) {
            switch (pchie_sb_cell_at(&a, x, y)) {
            case PCHIE_SB_WALL: row[x] = '#'; break;
            case PCHIE_SB_FLOOR: row[x] = '.'; break;
            case PCHIE_SB_START: row[x] = 'S'; break;
            case PCHIE_SB_EXIT: row[x] = 'E'; break;
            case PCHIE_SB_DOOR: row[x] = (char)('0' + pchie_sb_door_at(&a, x, y)); break;
            }
        }
        row[a.w] = 0;
        printf("[STAGE-B]   %s\n", row);
    }
}

static void test_door_tasks_and_grader(void) {
    check(pchie_sb_door_count() == 2, "Stage B key has two door tasks");
    pchie_trace_l1_task t0, t1;
    check(pchie_sb_task_for_door(0, &t0) && pchie_sb_task_for_door(1, &t1), "each door has a task");
    const pchie_sb_answer *k0 = pchie_sb_answer_for(t0.id), *k1 = pchie_sb_answer_for(t1.id);
    check(k0 && k1 && strcmp(k0->component, PCHIE_DIVIDOR_NAME) == 0 && strcmp(k1->component, PCHIE_MULTIPLEXOR_NAME) == 0,
          "door 0 = Dividor (clearer first), door 1 = Multiplexor");
    check(t0.south == 12 && t0.west == 0 && t0.east == 0 && t0.goal == 6 && t1.south == 9 && t1.west == 20 && t1.east == 3 &&
              t1.goal == 20 && t0.facing == PCHIE_FACE_NORTH && t1.facing == PCHIE_FACE_NORTH,
          "door tasks are the recorded ones (SB-3F9A 12/0/0->6, SB-7E2B 9/20/3->20)");
    bool opaque = true;
    const pchie_trace_l1_task *both[2] = {&t0, &t1};
    for (int i = 0; i < 2; ++i) {
        const char *id = both[i]->id;
        char p[256];
        pchie_trace_l1_prompt_for(both[i], p, sizeof p);
        if (strchr(id, 'D') || strchr(id, 'M') || strchr(id, 'd') || strchr(id, 'm')) opaque = false;
        if (strstr(p, "dividor") || strstr(p, "multiplexor") || strstr(p, "Dividor") || strstr(p, "Multiplexor")) opaque = false;
        if (pchie_trace_l1_answer_for(id) != NULL) opaque = false;
    }
    check(opaque, "opaque ids: no D/M hint, prompt never names the answer, not in the Trace L1 key");
    bool dist = true;
    for (int i = 0; i < 2; ++i) {
        const pchie_trace_l1_task *t = both[i];
        const pchie_sb_answer *k = pchie_sb_answer_for(t->id);
        pchie_trace_circuit right = pchie_trace_circuit_init();
        right.component = k->component;
        right.facing = t->facing;
        right.south = t->south;
        right.west = t->west;
        right.east = t->east;
        pchie_trace_circuit wrong = right;
        wrong.component = strcmp(k->component, PCHIE_DIVIDOR_NAME) == 0 ? PCHIE_MULTIPLEXOR_NAME : PCHIE_DIVIDOR_NAME;
        const pchie_trace_grade gr = pchie_sb_grade(&right, t), gw = pchie_sb_grade(&wrong, t);
        const pchie_trace_grade sim_w = pchie_trace_grade_circuit(&wrong, t->goal);
        if (!gr.pass || gr.observed != t->goal || gw.pass || sim_w.pass) dist = false;
    }
    check(dist, "tasks are distinguishing: key component PASSES, other component FAILS");
    pchie_trace_circuit oob = pchie_trace_circuit_init();
    oob.component = PCHIE_DIVIDOR_NAME;
    oob.facing = PCHIE_FACE_NORTH;
    oob.south = 65;
    pchie_trace_l1_task bad = t0;
    bad.south = 65;
    check(!pchie_sb_grade(&oob, &bad).pass, "out-of-range strength is rejected, not clamped");
    pchie_trace_l1_task unknown = t0;
    unknown.id = "L1-D5";
    pchie_trace_circuit c5 = pchie_trace_circuit_init();
    c5.component = PCHIE_DIVIDOR_NAME;
    c5.south = 5;
    check(!pchie_sb_grade(&c5, &unknown).pass, "a Trace L1 task id is unknown to the Stage B key");
    pchie_buf kb;
    pchie_buf_init(&kb);
    pchie_sb_key_canonical(&kb);
    uint8_t ksha[32];
    pchie_sb_key_sha256(ksha);
    const uint64_t kf = pchie_sb_key_fnv();
    alert_collide(ksha, kf, "Stage B door key");
    check(kb.len > 0 && !collide8(ksha, kf), "Stage B door key has canonical bytes; FNV != first 8 of SHA-256");
    char kh[65];
    hex(ksha, 32, kh);
    printf("[STAGE-B] door key sha256=%s fnv=0x%016llX (labeled, unit-only, never a golden)\n", kh, (unsigned long long)kf);
    pchie_buf_free(&kb);
}

static bool walk_to(pchie_sb_grid *g, uint32_t task) {
    pchie_action p[PCHIE_SB_MAX_CELLS];
    for (int guard = 0; guard < 1000; ++guard) {
        if (pchie_sb_goal_reached(g, task)) return true;
        const size_t n = pchie_sb_path_to_subgoal(g, task, p);
        if (n == 0) return false;
        if (!pchie_sb_apply(g, p[0])) return false;
    }
    return false;
}

static void test_door_invariant(void) {
    pchie_sb_grid g;
    pchie_sb_factory_make(&g, PCHIE_SB_LABELED_SEED);
    pchie_trace_l1_task t0, t1;
    (void)pchie_sb_task_for_door(0, &t0);
    (void)pchie_sb_task_for_door(1, &t1);
    pchie_sb_attempt a = pchie_sb_resolve(&g, 0, &t0, PCHIE_DIVIDOR_NAME, true);
    check(!a.opened && !pchie_sb_door_is_open(&g, 0), "correct answer while not adjacent does not open the door");
    check(walk_to(&g, PCHIE_SB_GO_TO_DOOR0) && pchie_sb_adjacent_to_door(&g, 0), "oracle walk reaches the cell next to door 0");
    const pchie_sb_grid before = g;
    a = pchie_sb_resolve(&g, 0, &t0, PCHIE_MULTIPLEXOR_NAME, true);
    check(!a.opened && !pchie_sb_door_is_open(&g, 0) && pchie_sb_equal(&g, &before),
          "wrong component does not open door 0 and leaves the world unchanged");
    a = pchie_sb_resolve(&g, 0, &t0, PCHIE_DIVIDOR_NAME, false);
    check(!a.opened && !pchie_sb_door_is_open(&g, 0) && pchie_sb_equal(&g, &before), "gate-rejected (correct-named) proposal does not open door 0");
    a = pchie_sb_resolve(&g, 0, &t0, NULL, true);
    check(!a.opened && !pchie_sb_door_is_open(&g, 0), "missing proposal does not open door 0");
    a = pchie_sb_resolve(&g, 0, &t1, PCHIE_MULTIPLEXOR_NAME, true);
    check(!a.opened && !pchie_sb_door_is_open(&g, 0), "door 1's task cannot open door 0");
    a = pchie_sb_resolve(&g, 1, &t1, PCHIE_MULTIPLEXOR_NAME, true);
    check(!a.opened && !pchie_sb_door_is_open(&g, 1), "door 1 cannot be answered from door 0's side");
    a = pchie_sb_resolve(&g, 0, &t0, PCHIE_DIVIDOR_NAME, true);
    check(a.opened && pchie_sb_door_is_open(&g, 0) && !pchie_sb_door_is_open(&g, 1), "correct gate-passed answer opens door 0 ONLY (door 1 still closed)");
    check(!pchie_sb_at_exit(&g) && pchie_sb_shortest_length_to_exit(&g) < 0, "opening door 0 is not a win; exit still unreachable");
    a = pchie_sb_resolve(&g, 0, &t0, PCHIE_DIVIDOR_NAME, true);
    check(!a.opened, "an already-open door is not re-opened (no double count)");
    check(walk_to(&g, PCHIE_SB_GO_TO_DOOR1) && pchie_sb_adjacent_to_door(&g, 1), "after door 0 opens, door 1 becomes reachable");
    a = pchie_sb_resolve(&g, 1, &t1, PCHIE_DIVIDOR_NAME, true);
    check(!a.opened && !pchie_sb_door_is_open(&g, 1), "wrong component (dividor) does not open door 1");
    a = pchie_sb_resolve(&g, 1, &t1, PCHIE_MULTIPLEXOR_NAME, true);
    check(a.opened && pchie_sb_door_is_open(&g, 1), "correct answer opens door 1");
    check(!pchie_sb_at_exit(&g), "both doors open is still not a win until the exit is reached");
    check(walk_to(&g, PCHIE_SB_GO_TO_EXIT) && pchie_sb_at_exit(&g), "exit is reachable after both doors");
}

static const char *propose_right(void *ctx, int door, const pchie_trace_l1_task *task) {
    (void)ctx;
    (void)task;
    return door == 0 ? PCHIE_DIVIDOR_NAME : PCHIE_MULTIPLEXOR_NAME;
}
static const char *propose_always_dividor(void *ctx, int door, const pchie_trace_l1_task *task) {
    (void)ctx;
    (void)door;
    (void)task;
    return PCHIE_DIVIDOR_NAME;
}
static const char *propose_always_multiplexor(void *ctx, int door, const pchie_trace_l1_task *task) {
    (void)ctx;
    (void)door;
    (void)task;
    return PCHIE_MULTIPLEXOR_NAME;
}
static double wall_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
static void report(const char *tag, bool ok, const pchie_sb_result *r, double secs) {
    printf("[STAGE-B] %s ok=%d win=%d exit=%d door0=%d door1=%d attempts=%d/%d stalled_door=%d path=%d steps=%d cap=%d bfs=%d err=%s wall_clock_s=%.3f\n",
           tag, (int)ok, (int)r->win, (int)r->reached_exit, (int)r->door_open[0], (int)r->door_open[1],
           r->attempts_per_door[0], r->attempts_per_door[1], r->stalled_door, r->path_length, r->steps_used, r->cap,
           r->bfs_length, r->err, secs);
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
        if (!f->pred_sha_set || !f->real_post_sha_set || memcmp(f->pred_sha, f->real_post_sha, 32) != 0 ||
            f->pred_fnv != f->real_post_fnv)
            pred_ok = false;
    }
    return pred_ok;
}
static bool actions_equal(const pchie_sb_result *a, const pchie_sb_result *b) {
    if (a->n_actions != b->n_actions) return false;
    return a->n_actions == 0 || memcmp(a->actions, b->actions, a->n_actions * sizeof(int32_t)) == 0;
}
static bool mirror_bytes_equal(const pchie_mirror_log *a, const pchie_mirror_log *b) {
    pchie_buf ba, bb;
    pchie_buf_init(&ba);
    pchie_buf_init(&bb);
    const bool ok = pchie_mirror_log_canonical(a, &ba) && pchie_mirror_log_canonical(b, &bb) && ba.len == bb.len &&
                    memcmp(ba.data, bb.data, ba.len) == 0;
    pchie_buf_free(&ba);
    pchie_buf_free(&bb);
    return ok;
}

static void test_unit_driver(void) {
    pchie_sb_grid g;
    pchie_sb_factory_make(&g, PCHIE_SB_LABELED_SEED);
    const int bfs = pchie_sb_shortest_length_all_open(&g) + PCHIE_SB_DOORS;
    const int cap = (bfs * 4 < 32) ? 32 : bfs * 4;
    {
        pchie_mirror_log log, log2;
        pchie_mirror_log_init(&log);
        pchie_mirror_log_init(&log2);
        pchie_sb_maze maze, maze2;
        pchie_sb_maze_init(&maze, &g);
        pchie_sb_maze_init(&maze2, &g);
        pchie_sb_maze_enable_mirror(&maze, &log);
        pchie_sb_maze_enable_mirror(&maze2, &log2);
        pchie_sb_result r, r2;
        pchie_sb_result_init(&r);
        pchie_sb_result_init(&r2);
        const double t0 = wall_now();
        const bool ok = pchie_sb_maze_run_unit(&maze, propose_right, NULL, &r);
        const double s = wall_now() - t0;
        const bool ok2 = pchie_sb_maze_run_unit(&maze2, propose_right, NULL, &r2);
        report("unit right-answers", ok, &r, s);
        check(r.bfs_length == bfs && r.cap == cap, "driver uses the existing default cap max(32, 4*bfs)");
        check(ok && r.win && r.reached_exit && r.door_open[0] && r.door_open[1],
              "unit, correct answers: both doors open and the exit is reached (win)");
        check(r.attempts_per_door[0] == 1 && r.attempts_per_door[1] == 1, "unit, correct answers: one attempt per door");
        int refused_world = 0;
        check(forks_ok(&log, &refused_world) && refused_world == 0 && pchie_mirror_log_refused(&log) == 0 &&
                  pchie_mirror_log_allowed(&log) == r.path_length,
              "unit: Mirror-Sim predicted == real for every commit, 0 refusals");
        check(ok2 == ok && actions_equal(&r, &r2) && mirror_bytes_equal(&log, &log2), "unit driver is run-to-run deterministic");
        pchie_sb_result_free(&r);
        pchie_sb_result_free(&r2);
        pchie_sb_maze_free(&maze);
        pchie_sb_maze_free(&maze2);
        pchie_mirror_log_free(&log);
        pchie_mirror_log_free(&log2);
    }
    {
        pchie_mirror_log log;
        pchie_mirror_log_init(&log);
        pchie_sb_maze maze;
        pchie_sb_maze_init(&maze, &g);
        pchie_sb_maze_enable_mirror(&maze, &log);
        pchie_sb_result r;
        pchie_sb_result_init(&r);
        const double t0 = wall_now();
        const bool ok = pchie_sb_maze_run_unit(&maze, propose_always_dividor, NULL, &r);
        const double s = wall_now() - t0;
        report("unit always-dividor", ok, &r, s);
        check(!ok && !r.win && !r.reached_exit && r.door_open[0] && !r.door_open[1],
              "unit, wrong door-1 answer: door 0 opens, door 1 stays closed, no win");
        check(r.stalled_door == 1 && strcmp(r.err, "step budget") == 0 && r.steps_used == r.cap &&
                  r.attempts_per_door[1] > 1,
              "unit, wrong door-1 answer: retries until the step budget, honest stall at door 1");
        int refused_world = 0;
        check(forks_ok(&log, &refused_world) && refused_world == 0, "unit stall: predicted == real");
        pchie_sb_result_free(&r);
        pchie_sb_maze_free(&maze);
        pchie_mirror_log_free(&log);
    }
    {
        pchie_sb_maze maze;
        pchie_sb_maze_init(&maze, &g);
        pchie_sb_result r;
        pchie_sb_result_init(&r);
        const bool ok = pchie_sb_maze_run_unit(&maze, propose_always_multiplexor, NULL, &r);
        report("unit always-multiplexor", ok, &r, 0.0);
        check(!ok && !r.win && !r.door_open[0] && !r.door_open[1] && r.stalled_door == 0 && strcmp(r.err, "step budget") == 0,
              "unit, wrong door-0 answer: door 0 stays closed, door 1 never reached, no win");
        pchie_sb_result_free(&r);
        pchie_sb_maze_free(&maze);
    }
}

static bool run_real_one(pchie_nemo_model *model, const pchie_sb_grid *g, pchie_mirror_log *log, pchie_sb_result *out) {
    pchie_sb_maze maze;
    pchie_sb_maze_init(&maze, g);
    pchie_sb_maze_enable_loop_guard(&maze, g_loop_guard);
    pchie_sb_maze_set_stream_auth(&maze, g_stream_auth);
    pchie_sb_maze_enable_mirror(&maze, log);
    const bool ok = pchie_sb_maze_run(&maze, model, out);
    pchie_sb_maze_free(&maze);
    return ok;
}

/* Real-model section. Skipped (no FAIL) when PCHIE_MODEL / PCHIE_MODELS does not resolve, so core-test stays
 * green without a model. C++ fails in that case. The golden was regenerated from build-orig with
 * build/tg/tiny.gguf (sha256 16fddefeb818067e131f62da81b56fc4be09f7be0ad32b523973cb457017c1a1). */
static void test_real_little_nemo(void) {
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) return;
    pchie_sb_grid g;
    pchie_sb_factory_make(&g, PCHIE_SB_LABELED_SEED);
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, 1, &err)) {
        check(false, "real-weight Stage B: NemotronModel::load(Little Nemo) succeeds");
        printf("[STAGE-B] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    if (!pchie_nemo_init_cache(&m, 128, 8, &err)) {
        check(false, "real-weight Stage B: init_cache fails");
        printf("[STAGE-B] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    pchie_thread_pool *disp = NULL;
    if (g_workers > 1) {
        disp = pchie_join_dispatcher_new(g_workers);
        if (!disp) {
            check(false, "real-weight Stage B: JoinJobDispatcher");
            pchie_nemo_free(&m);
            return;
        }
        pchie_nemo_set_dispatcher(&m, disp);
    }
    printf("[STAGE-B] workers=%d (join dispatcher; results do not depend on the thread count) loop_guard=%s tesla=%s attest=%s\n",
           g_workers, g_loop_guard ? "on" : "off", g_stream_auth.tesla ? "on" : "off",
           g_stream_auth.attest ? "on" : "off");
    const uint32_t live0 = live_pages(&m);

    pchie_mirror_log log1, log2;
    pchie_mirror_log_init(&log1);
    pchie_mirror_log_init(&log2);
    pchie_sb_result a, b;
    pchie_sb_result_init(&a);
    pchie_sb_result_init(&b);
    const double t0 = wall_now();
    const bool oka = run_real_one(&m, &g, &log1, &a);
    const double secs_a = wall_now() - t0;
    const double t1 = wall_now();
    const bool okb = run_real_one(&m, &g, &log2, &b);
    const double secs_b = wall_now() - t1;
    const uint32_t live_end = live_pages(&m);

    report("real Little Nemo run1", oka, &a, secs_a);
    report("real Little Nemo run2", okb, &b, secs_b);
    printf("[STAGE-B] loop guard: run1 triggers=%d run2 triggers=%d\n", a.loop_triggers, b.loop_triggers);
    for (size_t i = 0; i < a.n_loop_log; ++i) printf("[STAGE-B]   %s\n", a.loop_log[i]);
    for (size_t i = 0; i < a.n_attempts; ++i) {
        const pchie_sb_attempt *at = &a.attempts[i];
        if (i < 3 || i + 2 >= a.n_attempts)
            printf("[STAGE-B]   attempt %zu door=%d task=%s proposed=%s gate=%d grade=%s observed=%d goal=%d opened=%d reason=%s\n",
                   i, at->door, at->task_id, at->proposed, (int)at->gate_pass, at->grade.pass ? "PASS" : "FAIL",
                   at->grade.observed, at->grade.expected, (int)at->opened, at->reason);
    }
    bool same_attempts = a.n_attempts == b.n_attempts;
    for (size_t i = 0; same_attempts && i < a.n_attempts; ++i) {
        if (strcmp(a.attempts[i].proposed ? a.attempts[i].proposed : "",
                   b.attempts[i].proposed ? b.attempts[i].proposed : "") != 0 ||
            a.attempts[i].opened != b.attempts[i].opened)
            same_attempts = false;
    }
    int refused_world = 0;
    const bool preds = forks_ok(&log1, &refused_world);
    check(refused_world == 0 && preds, "real: predicted == real for every commit, nothing refused reached the world");
    check(oka == okb && actions_equal(&a, &b) && same_attempts && mirror_bytes_equal(&log1, &log2),
          "real: proposals, door attempts, actions, side log run-to-run deterministic");
    check(a.win == a.reached_exit && (!a.win || (a.door_open[0] && a.door_open[1])),
          "real: win only at the exit, and only after both doors opened");
    uint8_t ls[32];
    char hx[65] = "";
    const bool has_log = pchie_mirror_log_sha256(&log1, ls);
    if (has_log) hex(ls, 32, hx);
    printf("[STAGE-B] real side_log sha256=%s fnv=0x%016llX (provisional, unit-only, never a golden)\n", hx,
           (unsigned long long)pchie_mirror_log_fnv(&log1));
    if (has_log) alert_collide(ls, pchie_mirror_log_fnv(&log1), "real Stage B side log");
    check(has_log && !collide8(ls, pchie_mirror_log_fnv(&log1)), "real: side-log FNV != first 8 of SHA-256");
    if (a.has_h_world) {
        alert_collide(a.h_world_sha, a.h_world_fnv, "real Stage B H_world");
        char hxw[65];
        hex(a.h_world_sha, 32, hxw);
        printf("[STAGE-B] real H_world sha256=%s fnv=0x%016llX (unit-only)\n", hxw, (unsigned long long)a.h_world_fnv);
    }
    if (!(oka && a.win))
        printf("[STAGE-B] honest result: Little Nemo did not reach the exit (stall_door=%d, err=%s). Not retuned.\n",
               a.stalled_door, a.err);
    check(live_end == live0, "real: no KV page leak after runs");
    printf("[STAGE-B] live_pages start=%u end=%u\n", live0, live_end);

    pchie_sb_result_free(&a);
    pchie_sb_result_free(&b);
    pchie_mirror_log_free(&log1);
    pchie_mirror_log_free(&log2);
    pchie_nemo_set_dispatcher(&m, NULL);
    if (disp) pchie_thread_pool_free(disp);
    pchie_nemo_free(&m);
}

int main(int argc, char **argv) {
    bool unit_only = false;
    g_workers = default_workers();
    g_loop_guard = true;
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        if (strcmp(argv[i], "--unit") == 0) unit_only = true;
        else if (strcmp(argv[i], "--workers") == 0 && i + 1 < argc) {
            const int w = atoi(argv[++i]);
            if (w >= 1 && w <= PCHIE_JOIN_MAX_WORKERS) g_workers = w;
        } else if (strcmp(argv[i], "--loop-guard") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "on") != 0 && strcmp(v, "off") != 0) {
                printf("[STAGE-B] --loop-guard takes on or off\n");
                return 3;
            }
            g_loop_guard = strcmp(v, "on") == 0;
        }
    }
    const pchie_stream_auth_parse sa = pchie_parse_stream_auth_flags(argc, argv);
    if (!sa.ok) {
        printf("[STAGE-B] %s\n", sa.err);
        return 3;
    }
    g_stream_auth = sa.flags;
    printf("[STAGE-B] Stage B labeled 2-door logic-gate maze (official chain untouched)%s\n", unit_only ? " [--unit]" : "");
    test_official_invariance();
    test_factory();
    test_door_tasks_and_grader();
    test_door_invariant();
    test_unit_driver();
    if (!unit_only) test_real_little_nemo();
    printf("[STAGE-B] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
