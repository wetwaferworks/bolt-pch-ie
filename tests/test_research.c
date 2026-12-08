/* Bolt PCHIE (C port) - research layers: flags, experience map, Go-Explore, the constraint solver, step scorer,
 * Tree of Thoughts, Reflexion, frozen dynamics, context budget, ASCII observations, maze wiring, own graph and
 * plan wiring. Port of tests/research/pchie_research_test.cpp (same check texts, same printed lines).
 * Usage: test_research [--workers N] [--z3=PATH --z3-sha=HEX] [--z3-lib=PATH --z3-lib-sha=HEX]
 *        (--workers: go-explore 64-maze fold + ToT digest at N workers only)
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/ascii_obs.h"
#include "pchie_c/chain.h"
#include "pchie_c/constraint.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/join.h"
#include "pchie_c/maze.h"
#include "pchie_c/maze_advisor.h"
#include "pchie_c/maze_rl.h"
#include "pchie_c/mirror_sim.h"
#include "pchie_c/research.h"
#include "pchie_c/rl_flags.h"
#include "pchie_c/scaled_pit_maze.h"
#include "pchie_c/stageb.h"
#include "pchie_c/stageb_maze.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PCHIE_RESEARCH_DATA
#define PCHIE_RESEARCH_DATA "tests/data/research"
#endif

static int g_pass = 0, g_fail = 0;
/* Where the test writes its side logs and ledgers. --dir lets two runs at once (core-test
 * and model-test under make -j) use separate folders instead of racing on the same files. */
static const char *g_dir = ".";
static void check(bool ok, const char *what) {
    if (ok) ++g_pass;
    else { ++g_fail; printf("FAIL: %s\n", what); }
}
static const int kWorkerCounts[] = {1, 2, 4, 8, 12};
#define N_WORKERS (sizeof kWorkerCounts / sizeof kWorkerCounts[0])
static const char *cs(const pchie_buf *b) { return b->data ? (const char *)b->data : ""; }
static bool beq(const pchie_buf *b, const char *s) { const size_t n = strlen(s); return b->len == n && (!n || !memcmp(b->data, s, n)); }

/* ---- a maze seen only through his own senses */
typedef struct { pchie_maze g; int sx, sy; uint8_t heading; } self_view;
static void sv_init(self_view *w, uint64_t seed) {
    pchie_maze_init(&w->g);
    pchie_maze_generate(&w->g, seed, PCHIE_MAZE_DEFAULT_W, PCHIE_MAZE_DEFAULT_H);
    w->sx = w->g.x;
    w->sy = w->g.y;
    w->heading = PCHIE_NORTH;
}
static void sv_free(self_view *w) { pchie_maze_free(&w->g); }
static pchie_self_obs sv_observe(const self_view *w) {
    pchie_self_obs o = pchie_self_obs_zero();
    o.x = w->g.x - w->sx;
    o.y = w->g.y - w->sy;
    o.heading = w->heading;
    o.have_key = w->g.have_key;
    o.key_here = pchie_maze_on_key(&w->g);
    o.door_near = !w->g.door_open && pchie_maze_adjacent_to_door(&w->g);
    o.at_exit = pchie_maze_at_exit(&w->g);
    for (int m = 0; m < PCHIE_MOVES; ++m)
        if (pchie_maze_cell(&w->g, w->g.x + pchie_move_dx(m), w->g.y + pchie_move_dy(m)) == PCHIE_CELL_PIT) o.danger_mask |= (uint8_t)(1u << m);
    return o;
}
static const pchie_action kMap[PCHIE_ACTS] = {PCHIE_ACT_NORTH, PCHIE_ACT_EAST, PCHIE_ACT_SOUTH, PCHIE_ACT_WEST, PCHIE_ACT_PICKUP, PCHIE_ACT_USE};
static bool sv_act(self_view *w, int a) {
    if (a < 0 || a >= PCHIE_ACTS) return false;
    const bool ok = pchie_maze_apply(&w->g, kMap[a]);
    if (ok && a < PCHIE_MOVES) w->heading = (uint8_t)a;
    return ok;
}

typedef struct {
    bool reached_exit, fell;
    uint32_t steps;
    char digest[65];
    pchie_run_trace trace;
    pchie_transition *tr;
    size_t n_tr;
} episode;
static void episode_free(episode *e) { pchie_run_trace_free(&e->trace); free(e->tr); }
static uint64_t dyn_state(const pchie_self_obs *o, bool opened) {
    return (pchie_place_key(o->x, o->y) << 2) | ((uint64_t)o->have_key << 1) | (uint64_t)opened;
}
static int32_t reward_for(const pchie_self_obs *b, const pchie_self_obs *a) {
    if (a->at_exit) return 1 << 20;
    if (!b->have_key && a->have_key) return 1 << 18;
    return 0;
}
static episode run_go_explore(uint64_t seed, uint32_t budget, bool keep) {
    self_view w;
    sv_init(&w, seed);
    pchie_goexplore p;
    pchie_goexplore_init(&p, pchie_goexplore_cfg_default());
    episode e;
    memset(&e, 0, sizeof e);
    e.trace.step_budget = budget;
    if (keep) e.tr = malloc(budget * sizeof *e.tr);
    bool opened = false;
    for (uint32_t s = 0; s < budget; ++s) {
        const pchie_self_obs o = sv_observe(&w);
        const int a = pchie_goexplore_decide(&p, &o);
        if (a < 0) { e.reached_exit = true; break; }
        const bool opened_before = opened;
        const bool ok = sv_act(&w, a);
        pchie_goexplore_outcome(&p, a, ok);
        if (a == PCHIE_USE && ok) opened = true;
        const pchie_self_obs after = sv_observe(&w);
        if (keep) {
            pchie_step_record r = {o.x, o.y, a, ok, pchie_maze_in_pit(&w.g)};
            pchie_run_trace_push(&e.trace, r);
            e.tr[e.n_tr++] = (pchie_transition){dyn_state(&o, opened_before), (uint8_t)a, dyn_state(&after, opened), reward_for(&o, &after)};
        }
        ++e.steps;
        if (pchie_maze_in_pit(&w.g)) { e.fell = true; break; }
    }
    if (!e.reached_exit && pchie_maze_at_exit(&w.g)) e.reached_exit = true;
    e.trace.reached_exit = e.reached_exit;
    pchie_goexplore_digest(&p, e.digest);
    pchie_goexplore_free(&p);
    sv_free(&w);
    return e;
}

static void test_flags(void) {
    const pchie_research_flags d = pchie_research_defaults();
    check(!pchie_research_any_on(&d), "research defaults are all off");
    check(pchie_research_runner_clean(&d), "research defaults are runner-clean");
    pchie_buf id;
    pchie_buf_init(&id);
    pchie_research_identity_line(&d, &id);
    check(beq(&id, "research.v2 go_explore=0 smt=0 smt_binary=- step_scorer=0 step_scorer_mode=record tot=0 tot_breadth=3 "
                   "tot_depth=2 reflexion=0 lookahead=0 lookahead_depth=3 dynamics=- log=- lessons=- ctx=1024"),
          "research identity line is pinned");
    check(!PCHIE_LESSON_INJECTION_ALLOWED, "lesson injection stays off");
    char smt_sha[128], dyn_sha[128];
    snprintf(smt_sha, sizeof smt_sha, "--research-smt-sha=%s", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    snprintf(dyn_sha, sizeof dyn_sha, "--research-dynamics-sha=%s", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    const char *on[] = {"--research-go-explore", "--research-smt-binary=z3", smt_sha, "--research-step-scorer=enforce",
                        "--research-tree-of-thoughts", "--research-tot-breadth=4", "--research-tot-depth=3",
                        "--research-reflexion", "--research-lessons=l.jsonl", "--research-lookahead=4",
                        "--research-dynamics=d.txt", dyn_sha, "--research-ctx=2048"};
    const size_t n_on = sizeof on / sizeof on[0];
    const pchie_research_parse_result r = pchie_research_parse_args(on, n_on);
    check(r.ok, "research flags parse");
    check(r.flags.go_explore && r.flags.smt && !strcmp(r.flags.smt_binary, "z3") && r.flags.step_scorer &&
              r.flags.step_scorer_mode == PCHIE_SCORER_ENFORCE && r.flags.tree_of_thoughts && r.flags.tot_breadth == 4 &&
              r.flags.tot_depth == 3 && r.flags.reflexion && r.flags.lookahead && r.flags.lookahead_depth == 4 && r.flags.ctx == 2048,
          "research flags carry their values");
    check(!pchie_research_runner_clean(&r.flags), "any research flag makes a run not runner-clean");
#define PARSE1(...) pchie_research_parse_args((const char *const[]){__VA_ARGS__}, sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *))
    check(!PARSE1("--research-nonsense").ok, "unknown research flag fails closed");
    check(!PARSE1("--research-ctx=4096").ok, "bad ctx fails closed");
    check(!PARSE1("--research-tot-depth=0").ok, "bad depth fails closed");
    check(!PARSE1("--research-lookahead").ok, "look-ahead without a pinned model fails closed");
    check(!PARSE1("--research-reflexion").ok, "reflexion without a ledger fails closed");
    check(!PARSE1("--research-smt-binary=z3").ok, "a Z3 binary without its pin fails closed");
    check(!PARSE1("--research-smt-binary=z3", smt_sha, "--research-smt-lib=l").ok, "a Z3 library without its pin fails closed");
    id.len = 0;
    pchie_research_identity_line(&r.flags, &id);
    check(strstr(pchie_buf_cstr(&id), "smt_binary=bbbbbbbbbbbbbbbb") != NULL, "the identity line names the pinned Z3");
    check(PARSE1("--rl-l1", "--maze", "b1").ok, "non-research arguments are left alone");
#undef PARSE1
    const pchie_rl_parse_result base = pchie_rl_parse_args(NULL, 0);
    const pchie_rl_parse_result mixed = pchie_rl_parse_args(on, n_on);
    check(base.ok && mixed.ok, "rl flags ignore research arguments");
    const pchie_rl_flags off = pchie_rl_official_defaults();
    char a[1024], b[1024], c[1024];
    pchie_rl_identity_line(&base.flags, a, sizeof a);
    pchie_rl_identity_line(&mixed.flags, b, sizeof b);
    pchie_rl_identity_line(&off, c, sizeof c);
    check(!strcmp(a, c), "rl defaults identity unchanged");
    check(!strcmp(b, c), "research arguments never move rl identity");
    printf("  rl identity: %s\n", c);
    pchie_buf_free(&id);
}

static void test_experience_map(void) {
    pchie_expmap m;
    pchie_expmap_init(&m);
    pchie_self_obs o = pchie_self_obs_zero();
    pchie_expmap_stand(&m, &o);
    pchie_expmap_tried(&m, 0, 0, PCHIE_EAST, true);
    o.x = 1;
    pchie_expmap_stand(&m, &o);
    pchie_expmap_tried(&m, 1, 0, PCHIE_EAST, false);
    pchie_expmap_tried(&m, 1, 0, PCHIE_SOUTH, true);
    o.y = 1;
    pchie_expmap_stand(&m, &o);
    bool ok = false;
    uint8_t *p = NULL;
    const size_t n = pchie_expmap_path(&m, 1, 1, 0, 0, &p, &ok);
    check(ok && n == 2 && p[0] == PCHIE_NORTH && p[1] == PCHIE_WEST, "path walks only known open edges");
    free(p);
    check(pchie_expmap_edge(&m, 1, 0, PCHIE_EAST) == PCHIE_EDGE_BLOCKED && pchie_expmap_edge(&m, 1, 1, PCHIE_NORTH) == PCHIE_EDGE_OPEN,
          "edges are recorded both ways");
    p = NULL;
    pchie_expmap_path(&m, 0, 0, 5, 5, &p, &ok);
    free(p);
    check(!ok, "no path to a place he has never been");
    int32_t fx = 0, fy = 0;
    check(pchie_expmap_nearest_frontier(&m, 1, 1, &fx, &fy) && fx == 1 && fy == 1, "nearest frontier is where he stands");
    pchie_expmap_free(&m);
}

typedef struct { char slot[64][96]; } fold_slots;
static bool fold_job(void *ctx, int i) {
    fold_slots *f = ctx;
    episode e = run_go_explore((uint64_t)(100 + i), 4000, false);
    snprintf(f->slot[i], sizeof f->slot[i], "%s:%u:%d", e.digest, (unsigned)e.steps, (int)e.reached_exit);
    episode_free(&e);
    return true;
}
static void go_fold(int workers, char sha[65]) {
    fold_slots *f = calloc(1, sizeof *f);
    pchie_join_dispatcher jd;
    pchie_join_dispatcher_init(&jd, workers);
    pchie_join_parallel_for(&jd, 64, fold_job, f);
    pchie_buf b;
    pchie_buf_init(&b);
    for (int i = 0; i < 64; ++i) pchie_buf_printf(&b, "%s\n", f->slot[i]);
    pchie_sha256_hex(cs(&b), b.len, sha);
    pchie_buf_free(&b);
    free(f);
}
static void test_go_explore(void) {
    episode a = run_go_explore(1, 4000, false), b = run_go_explore(1, 4000, false);
    check(!strcmp(a.digest, b.digest) && a.steps == b.steps, "go-explore repeats exactly");
    check(a.reached_exit, "go-explore reaches the exit on the B1 maze (seed 1)");
    check(!a.fell, "go-explore never steps into a pit it can see");
    printf("  go-explore seed 1: steps=%u exit=%d digest=%.16s\n", (unsigned)a.steps, (int)a.reached_exit, a.digest);
    episode_free(&a);
    episode_free(&b);
    char ref[65] = "";
    for (size_t k = 0; k < N_WORKERS; ++k) {
        char sha[65];
        go_fold(kWorkerCounts[k], sha);
        if (!ref[0]) memcpy(ref, sha, 65);
        char what[96];
        snprintf(what, sizeof what, "go-explore 64-maze fold identical at %d workers", kWorkerCounts[k]);
        check(!strcmp(sha, ref), what);
    }
    printf("  go-explore 64-maze fold: %.16s (1/2/4/8/12 workers)\n", ref);
}

static void test_step_scorer(void) {
    const pchie_step_weights rule = pchie_rule_step_weights();
    pchie_buf text;
    pchie_buf_init(&text);
    pchie_step_table_text(&rule, &text);
    char rsha[65];
    pchie_rule_step_sha256(rsha);
    pchie_frozen_step_scorer frozen, bad_pin, tamper;
    pchie_frozen_step_scorer_load(&frozen, cs(&text), text.len, rsha);
    check(frozen.loaded, "frozen table loads with the right pin");
    pchie_frozen_step_scorer_load(&bad_pin, cs(&text), text.len, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    pchie_step_features zero;
    memset(&zero, 0, sizeof zero);
    check(!bad_pin.loaded && pchie_frozen_step_score(&bad_pin, &zero) == 0, "frozen table fails closed on a wrong pin");
    text.data[text.len - 2] = '9';
    pchie_frozen_step_scorer_load(&tamper, cs(&text), text.len, rsha);
    check(!tamper.loaded, "an edited table fails its old pin");
    pchie_buf_free(&text);

    pchie_expmap m;
    pchie_expmap_init(&m);
    pchie_self_obs o = pchie_self_obs_zero();
    pchie_expmap_stand(&m, &o);
    pchie_expmap_tried(&m, 0, 0, PCHIE_EAST, false);
    o.danger_mask = (uint8_t)(1u << PCHIE_SOUTH);
    pchie_step_features fb = pchie_step_features_of(&m, &o, PCHIE_EAST, 0), fp = pchie_step_features_of(&m, &o, PCHIE_SOUTH, 0),
                        ff = pchie_step_features_of(&m, &o, PCHIE_WEST, -1);
    const int32_t blocked = pchie_weighted_score(&rule, &fb), pit = pchie_weighted_score(&rule, &fp), fresh = pchie_weighted_score(&rule, &ff);
    check(pit < blocked && blocked < fresh, "rule scorer: pit < bumped wall < fresh step toward the goal");
    check(pchie_frozen_step_score(&frozen, &ff) == fresh, "frozen table matches the rule scorer");
    bool never_raises = true;
    const int32_t priors[] = {0, 1, 1000, PCHIE_Q20 / 3, PCHIE_Q20}, ss[] = {-5, 0, PCHIE_Q20 / 2, PCHIE_Q20, PCHIE_Q20 * 2};
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 5; ++j)
            if (pchie_enforce_prior_q20(priors[i], ss[j]) > priors[i]) never_raises = false;
    check(never_raises, "enforce mode never raises a prior");
    printf("  step scorer: rule table sha %.16s\n", rsha);
    pchie_expmap_free(&m);
}

/* ---- Tree of Thoughts on the map after a short Go-Explore walk */
typedef struct { const pchie_expmap *map; pchie_self_obs here; pchie_step_weights rule; } tot_ctx;
static void sim(const tot_ctx *c, const pchie_thought *t, int32_t *x, int32_t *y) {
    *x = c->here.x;
    *y = c->here.y;
    for (size_t i = 0; i < t->n_moves; ++i) { *x += pchie_move_dx(t->moves[i]); *y += pchie_move_dy(t->moves[i]); }
}
static bool tot_propose(void *ctx, const pchie_thought *parent, uint32_t breadth, pchie_thoughts *out) {
    const tot_ctx *c = ctx;
    int32_t x, y;
    sim(c, parent, &x, &y);
    static const char *kWord[PCHIE_MOVES] = {"N", "E", "S", "W"};
    for (int m = 0; m < PCHIE_MOVES && out->n < breadth; ++m) {
        if (pchie_expmap_edge(c->map, x, y, m) == PCHIE_EDGE_BLOCKED) continue;
        pchie_thought t;
        memset(&t, 0, sizeof t);
        t.id = parent->id;
        t.parent = parent->parent;
        t.depth = parent->depth;
        t.score_q20 = parent->score_q20;
        t.n_moves = parent->n_moves + 1;
        t.moves = malloc(t.n_moves);
        const size_t pl = parent->text ? strlen(parent->text) : 0;
        t.text = malloc(pl + 3);
        if (!t.moves || !t.text) { pchie_thought_free(&t); return false; }
        if (parent->n_moves) memcpy(t.moves, parent->moves, parent->n_moves);
        t.moves[parent->n_moves] = (uint8_t)m;
        snprintf(t.text, pl + 3, "%s%s%s", pl ? parent->text : "", pl ? " " : "", kWord[m]);
        if (!pchie_thoughts_push(out, &t)) return false;
    }
    return true;
}
static int iabs(int v) { return v < 0 ? -v : v; }
static int32_t tot_evaluate(void *ctx, const pchie_thought *t) {
    const tot_ctx *c = ctx;
    const int32_t gx = 0, gy = 0;
    int32_t x = c->here.x, y = c->here.y;
    int64_t total = 0;
    pchie_self_obs o = c->here;
    for (size_t i = 0; i < t->n_moves; ++i) {
        const uint8_t m = t->moves[i];
        o.x = x;
        o.y = y;
        const int before = iabs(gx - x) + iabs(gy - y);
        const int after = iabs(gx - x - pchie_move_dx(m)) + iabs(gy - y - pchie_move_dy(m));
        const pchie_step_features f = pchie_step_features_of(c->map, &o, m, after < before ? -1 : (after > before ? 1 : 0));
        total += pchie_weighted_score(&c->rule, &f);
        x += pchie_move_dx(m);
        y += pchie_move_dy(m);
        o.heading = m;
    }
    const int start = iabs(gx - c->here.x) + iabs(gy - c->here.y);
    const int end = iabs(gx - x) + iabs(gy - y);
    return (int32_t)(total / (int64_t)(t->n_moves ? t->n_moves : 1) + (int64_t)(start - end) * (PCHIE_Q20 / 4));
}
typedef struct { pchie_goexplore walk; self_view w; tot_ctx c; } tot_setup;
static void tot_setup_init(tot_setup *s) {
    sv_init(&s->w, 3);
    pchie_goexplore_init(&s->walk, pchie_goexplore_cfg_default());
    for (int k = 0; k < 40; ++k) {
        const pchie_self_obs o = sv_observe(&s->w);
        const int a = pchie_goexplore_decide(&s->walk, &o);
        if (a < 0) break;
        pchie_goexplore_outcome(&s->walk, a, sv_act(&s->w, a));
    }
    s->c.map = &s->walk.map;
    s->c.here = sv_observe(&s->w);
    s->c.rule = pchie_rule_step_weights();
}
static void tot_setup_free(tot_setup *s) { pchie_goexplore_free(&s->walk); sv_free(&s->w); }
static bool tot_run_at(tot_setup *s, int workers, pchie_tot_result *r) {
    const pchie_tot_cfg cfg = {3, 3, 3};
    pchie_thought root;
    memset(&root, 0, sizeof root);
    if (workers <= 0) return pchie_tot_run(&cfg, &root, tot_propose, &s->c, tot_evaluate, &s->c, NULL, r);
    pchie_join_dispatcher jd;
    pchie_join_dispatcher_init(&jd, workers);
    const pchie_dispatcher jobs = pchie_join_dispatcher_as(&jd);
    return pchie_tot_run(&cfg, &root, tot_propose, &s->c, tot_evaluate, &s->c, &jobs, r);
}
static void test_tree_of_thoughts(void) {
    tot_setup s;
    tot_setup_init(&s);
    pchie_tot_result serial;
    tot_run_at(&s, 0, &serial);
    check(serial.levels == 3 && serial.best.n_moves > 0, "tree of thoughts runs three levels");
    int32_t bx = 0, by = 0;
    sim(&s.c, &serial.best, &bx, &by);
    check(iabs(bx) + iabs(by) < iabs(s.c.here.x) + iabs(s.c.here.y), "the best plan heads toward the goal");
    bool same = true;
    for (size_t k = 0; k < N_WORKERS; ++k) {
        pchie_tot_result r;
        tot_run_at(&s, kWorkerCounts[k], &r);
        same = same && !strcmp(r.digest, serial.digest) && r.best.id == serial.best.id;
        pchie_tot_result_free(&r);
    }
    check(same, "tree of thoughts identical at 1/2/4/8/12 workers");
    printf("  tree of thoughts: %zu thoughts, best \"%s\" q20=%d digest=%.16s\n", serial.evaluated.n, serial.best.text,
           (int)serial.best.score_q20, serial.digest);
    pchie_tot_result_free(&serial);
    tot_setup_free(&s);
}

static void test_reflexion(void) {
    pchie_run_trace t;
    memset(&t, 0, sizeof t);
    t.run_id = "unit";
    t.step_budget = 12;
#define PUSH(x, y, a, ok, fell) pchie_run_trace_push(&t, (pchie_step_record){x, y, a, ok, fell})
    PUSH(0, 0, PCHIE_EAST, false, false);
    PUSH(0, 0, PCHIE_EAST, false, false);
    PUSH(0, 0, PCHIE_EAST, false, false);
    PUSH(0, 0, PCHIE_USE, false, false);
    PUSH(0, 0, PCHIE_USE, false, false);
    PUSH(0, 0, PCHIE_SOUTH, true, false);
    PUSH(0, 1, PCHIE_NORTH, true, false);
    PUSH(0, 0, PCHIE_WEST, true, false);
    PUSH(-1, 0, PCHIE_SOUTH, true, true);
    for (int i = 0; i < 3; ++i) PUSH(-1, 1, PCHIE_NORTH, false, false);
#undef PUSH
    pchie_lessons lessons;
    pchie_reflect(&t, &lessons);
    pchie_buf joined;
    pchie_buf_init(&joined);
    for (size_t i = 0; i < lessons.n; ++i) pchie_buf_printf(&joined, "%s ", pchie_lesson_kind_name(lessons.v[i].kind));
    check(beq(&joined, "pit bump bump loop door_stall timeout "), "reflexion finds pit, bumps, loop, door stall and timeout");
    check(lessons.n > 1 && !strcmp(lessons.v[1].text, "Moving east from (0, 0) is blocked; I bumped it 3 times."),
          "lesson text is the fixed template");
    pchie_buf block;
    pchie_buf_init(&block);
    pchie_lesson_prompt_block(&lessons, 120, &block);
    check(block.len <= 120, "prompt block respects its cap");
    char path[512];
    snprintf(path, sizeof path, "%s/research_lessons_test.jsonl", g_dir);
    remove(path);
    pchie_buf err;
    pchie_buf_init(&err);
    char head[65];
    size_t lines = 0;
    check(pchie_lesson_ledger_append(path, "unit", &lessons, &err), "lessons append to the ledger");
    check(pchie_lesson_ledger_append(path, "unit2", &lessons, &err), "a second run appends");
    check(pchie_lesson_ledger_verify(path, head, &lines, &err) && lines == lessons.n * 2, "ledger side chain verifies");
    FILE *f = fopen(path, "r+b");
    if (f) { fseek(f, 40, SEEK_SET); fputc('X', f); fclose(f); }
    check(!pchie_lesson_ledger_verify(path, head, &lines, &err), "an edited ledger line breaks the chain");
    remove(path);
    episode e = run_go_explore(1, 60, true);
    pchie_lessons real;
    pchie_reflect(&e.trace, &real);
    check(real.n > 0 && real.v[real.n - 1].kind == PCHIE_LESSON_TIMEOUT, "a cut-short real run ends with a timeout lesson");
    pchie_lessons_free(&real);
    episode_free(&e);
    pchie_lessons_free(&lessons);
    pchie_buf_free(&joined);
    pchie_buf_free(&block);
    pchie_buf_free(&err);
    pchie_run_trace_free(&t);
}

static void test_frozen_dynamics(void) {
    episode learn = run_go_explore(1, 4000, true);
    pchie_dyn_trainer tr, again;
    pchie_dyn_trainer_init(&tr);
    pchie_dyn_trainer_init(&again);
    for (size_t i = 0; i < learn.n_tr; ++i) { pchie_dyn_trainer_add(&tr, &learn.tr[i]); pchie_dyn_trainer_add(&again, &learn.tr[i]); }
    const pchie_lookahead_cfg vc = pchie_lookahead_cfg_default();
    pchie_frozen_dyn model, model2;
    pchie_dyn_freeze(&tr, &vc, &model);
    pchie_dyn_freeze(&again, &vc, &model2);
    check(!strcmp(model.sha, model2.sha), "frozen model hash repeats");
    pchie_lookahead_cfg cfg = pchie_lookahead_cfg_default();
    cfg.depth = 4;
    cfg.untried_value_q20 = -(1 << 16);
    self_view w;
    sv_init(&w, 1);
    uint32_t steps = 0;
    uint64_t nodes = 0;
    bool ex = false, opened = false;
    for (; steps < 400; ++steps) {
        const pchie_self_obs o = sv_observe(&w);
        if (o.at_exit) { ex = true; break; }
        const pchie_lookahead_choice c = pchie_frozen_dyn_best_action(&model, dyn_state(&o, opened), &cfg);
        nodes += c.nodes;
        if (c.action < 0) break;
        if (sv_act(&w, c.action) && c.action == PCHIE_USE) opened = true;
    }
    pchie_maze g1;
    pchie_maze_init(&g1);
    pchie_maze_generate(&g1, 1, PCHIE_MAZE_DEFAULT_W, PCHIE_MAZE_DEFAULT_H);
    const int shortest = pchie_oracle_shortest_length(&g1);
    pchie_maze_free(&g1);
    printf("  frozen dynamics: %zu entries sha %.16s; look-ahead depth 4 reached exit=%d in %u steps "
           "(oracle shortest %d, exploration run %u), %llu nodes\n",
           pchie_frozen_dyn_size(&model), model.sha, (int)ex, (unsigned)steps, shortest, (unsigned)learn.steps, (unsigned long long)nodes);
    check(ex, "look-ahead in the frozen model reaches the exit it learned");
    check(steps < learn.steps, "look-ahead beats the exploration run that taught it");
    /* round trip through the canonical text (C port check; the C++ test does not print this) */
    pchie_buf canon;
    pchie_buf_init(&canon);
    pchie_frozen_dyn_canonical(&model, &canon);
    pchie_frozen_dyn back;
    pchie_frozen_dyn_init(&back);
    const char *err = "";
    if (!pchie_frozen_dyn_from_canonical(cs(&canon), canon.len, model.sha, &back, &err) || strcmp(back.sha, model.sha) != 0) {
        printf("FAIL: frozen dynamics canonical round trip (%s)\n", err);
        ++g_fail;
    }
    pchie_frozen_dyn_free(&back);
    pchie_buf_free(&canon);
    sv_free(&w);
    pchie_frozen_dyn_free(&model);
    pchie_frozen_dyn_free(&model2);
    pchie_dyn_trainer_free(&tr);
    pchie_dyn_trainer_free(&again);
    episode_free(&learn);
}

static void test_context_budget(void) {
    const pchie_context_plan a = pchie_context_plan_for(1024, 160, 48), b = pchie_context_plan_for(2048, 160, 48);
    check(a.fits && b.fits, "both context layouts fit their budget");
    check(!pchie_context_plan_for(4096, 160, 48).fits, "other sizes are refused");
    check(b.view_tokens > a.view_tokens, "2048 carries more view than 1024");
    pchie_buf da, db;
    pchie_buf_init(&da);
    pchie_buf_init(&db);
    pchie_context_describe(&a, &da);
    pchie_context_describe(&b, &db);
    printf("  %s\n  %s\n", pchie_buf_cstr(&da), pchie_buf_cstr(&db));
    pchie_buf_free(&da);
    pchie_buf_free(&db);
}

static bool load_fixture(pchie_ascii_capture *c) {
    FILE *f = fopen(PCHIE_RESEARCH_DATA "/nemo_ascii_fixture_80x45.json", "rb");
    if (!f) return false;
    pchie_buf t;
    pchie_buf_init(&t);
    char chunk[4096];
    size_t got;
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) pchie_buf_append(&t, chunk, got);
    fclose(f);
    while (t.len && (t.data[t.len - 1] == '\n' || t.data[t.len - 1] == '\r')) --t.len;
    mj_value j;
    const char *perr = NULL;
    pchie_buf err;
    pchie_buf_init(&err);
    const bool ok = mj_parse(cs(&t), t.len, &j, &perr, NULL) && pchie_capture_from_json(&j, c, &err);
    mj_free(&j);
    pchie_buf_free(&err);
    pchie_buf_free(&t);
    return ok;
}
static void test_ascii_observation(const char *dir) {
    pchie_ascii_capture c;
    pchie_ascii_capture_init(&c);
    check(load_fixture(&c), "ascii: fixture capture loads (vision.capture_ascii result shape)");
    pchie_ascii_view v;
    pchie_ascii_view_init(&v);
    pchie_buf err;
    pchie_buf_init(&err);
    check(pchie_verify_capture(&c, &v, &err), "ascii: fixture verifies (canonical record recomputed here)");
    check(beq(&v.sha256, "4be9bccb4718b82f2be126e1e6a464b0f289c76018e7842da8924e234bd485db"),
          "ascii: same record hash the engine's own Nemo View test prints");
    check(v.cols == 80 && v.rows == 45 && v.glyph.len == (size_t)(81 * 45 - 1), "ascii: decoded glyph rows are 80x45");
    pchie_buf enc;
    pchie_buf_init(&enc);
    pchie_rle_encode(cs(&v.glyph), v.glyph.len, &enc);
    check(enc.len == c.glyph.len && !memcmp(cs(&enc), cs(&c.glyph), enc.len), "ascii: run-length code round trips to the engine's form");
    pchie_buf bad;
    pchie_buf_init(&bad);
    check(!pchie_rle_decode("5#", 2, &bad) && !pchie_rle_decode("#3", 2, &bad) && !pchie_rle_decode("\n4", 2, &bad),
          "ascii: malformed run-length codes refused");
    pchie_ascii_capture t;
    pchie_ascii_capture_init(&t);
    pchie_ascii_view o;
    pchie_ascii_view_init(&o);
#define RESET() (pchie_ascii_capture_copy(&t, &c), err.len = 0)
#define ERR_HAS(s) (strstr(pchie_buf_cstr(&err), s) != NULL)
#define SET_GLYPH() (t.rle = false, t.glyph.len = 0, pchie_buf_append(&t.glyph, cs(&v.glyph), v.glyph.len))
    RESET();
    t.fg.data[100] = t.fg.data[100] == '0' ? '1' : '0';
    check(!pchie_verify_capture(&t, &o, &err) && ERR_HAS("hash mismatch"), "ascii: one changed colour cell fails closed");
    RESET();
    SET_GLYPH();
    t.glyph.data[90] = t.glyph.data[90] == '#' ? '|' : '#';
    check(!pchie_verify_capture(&t, &o, &err), "ascii: one changed glyph fails closed");
    RESET();
    SET_GLYPH();
    t.glyph.data[0] = '7';
    check(!pchie_verify_capture(&t, &o, &err) && ERR_HAS("digits"), "ascii: digits in the glyph rows refused");
    RESET();
    t.rows = 44;
    check(!pchie_verify_capture(&t, &o, &err) && ERR_HAS("shape"), "ascii: wrong rows refused");
    RESET();
    t.lut_sha.data[0] = t.lut_sha.data[0] == 'c' ? 'd' : 'c';
    check(!pchie_verify_capture(&t, &o, &err), "ascii: another depth table fails closed");
    RESET();
    t.format.len = 0;
    pchie_buf_append_str(&t.format, "nemo_ascii.v2");
    check(!pchie_verify_capture(&t, &o, &err), "ascii: unknown format refused");
#undef RESET
#undef ERR_HAS
#undef SET_GLYPH
    pchie_ascii_request r1[3], r2[3], r4[3];
    const size_t n1 = pchie_ascii_requests(1024, r1), n2 = pchie_ascii_requests(2048, r2);
    check(n1 == 3 && r1[0].fovea && r1[1].fovea && r1[2].fovea && r1[0].rel == 0, "ascii: 1024 asks for three foveas");
    check(n2 == 3 && !r2[0].fovea && r2[0].cols == 40 && r2[0].fit_cols == 40 && r2[0].fit_rows == 22 && r2[1].fovea && r2[1].rel == 3 &&
              r2[2].rel == 1,
          "ascii: 2048 asks for the 40-column forward view and two foveas");
    check(pchie_ascii_requests(4096, r4) == 0, "ascii: other context sizes ask for nothing");
    const uint32_t ctxs[2] = {1024u, 2048u};
    for (int k = 0; k < 2; ++k) {
        const pchie_context_plan plan = pchie_context_plan_for(ctxs[k], 160, 48);
        pchie_buf text, g;
        pchie_buf_init(&text);
        pchie_buf_init(&g);
        pchie_buf_append_str(&text, pchie_ascii_legend());
        pchie_buf_append(&text, "\n", 1);
        bool fit_ok = true;
        pchie_ascii_request rq[3];
        const size_t nq = pchie_ascii_requests(ctxs[k], rq);
        for (size_t i = 0; i < nq; ++i) {
            fit_ok = fit_ok && pchie_fit_glyph(&v, rq[i].fit_cols, rq[i].fit_rows, &g, &err);
            pchie_observation_text(rq[i].slot, cs(&g), g.len, rq[i].fit_cols, rq[i].fit_rows, &text);
        }
        char line[120];
        snprintf(line, sizeof line, "ascii: ctx %u prompt fits its plan (%zu chars, plan %d view tokens)", (unsigned)ctxs[k], text.len,
                 plan.view_tokens);
        check(fit_ok && (int)(text.len / 2) <= plan.view_tokens + 64, line);
        pchie_buf_free(&text);
        pchie_buf_free(&g);
    }
    pchie_buf g;
    pchie_buf_init(&g);
    check(!pchie_fit_glyph(&v, 81, 12, &g, &err), "ascii: a slot larger than the view is refused");
    pchie_buf_free(&g);
    char heads[2][65];
    for (int k = 0; k < 2; ++k) {
        char path[4096];
        snprintf(path, sizeof path, "%s/research_ascii_obs_%d.jsonl", dir, k);
        remove(path);
        pchie_side_log log;
        pchie_side_log_init(&log, path);
        bool ok = true;
        for (int d = 0; d < 3; ++d) {
            char tag[32];
            snprintf(tag, sizeof tag, "d000_look_%d", d);
            ok = ok && pchie_log_view(&log, tag, "fovea_forward", &v, &err);
        }
        char head[65];
        size_t n = 0;
        ok = ok && pchie_side_log_verify(path, head, &n, &err) && n == 3 && !strcmp(head, log.head);
        memcpy(heads[k], head, 65);
        check(ok, "ascii: view side chain verifies");
        remove(path);
    }
    check(!strcmp(heads[0], heads[1]), "ascii: same views, same side chain head");
    pchie_buf_free(&bad);
    pchie_buf_free(&enc);
    pchie_buf_free(&err);
    pchie_ascii_view_free(&o);
    pchie_ascii_view_free(&v);
    pchie_ascii_capture_free(&t);
    pchie_ascii_capture_free(&c);
}

static void test_constraint_solver(const char *z3, const char *z3_sha, const pchie_pinned_file *libs, size_t n_libs) {
    int agree = 0, total = 0;
    for (int s = 0; s <= 8; ++s)
        for (int wv = 0; wv <= 4; ++wv)
            for (int ev = 0; ev <= 1; ++ev)
                for (int goal = 0; goal <= 4; ++goal) {
                    pchie_trace_l1_task t = {"probe", s, wv, ev, goal, PCHIE_FACE_NORTH};
                    const pchie_gate_answer a = pchie_gate_door_solve(&t);
                    const bool div = (s / 2) == goal;
                    const bool mux = (ev > 0 ? wv : s) == goal;
                    ++total;
                    if (a.solvable == (div || mux) && (!a.solvable || !strcmp(a.component, div ? "dividor" : "multiplexor")))
                        ++agree;
                }
    check(agree == total, "gate door solver matches the grader on every probe");
    pchie_trace_l1_task d0;
    memset(&d0, 0, sizeof d0);
    check(pchie_sb_task_for_door(0, &d0), "stage B door 0 has a task");
    const pchie_gate_answer g0 = pchie_gate_door_solve(&d0);
    check(g0.solvable, "stage B door 0 is solvable");
    printf("  stage B door 0 (%s): %s\n", d0.id, g0.component);
    pchie_gated_graph g;
    pchie_gated_graph_init(&g);
    g.nodes = 4;
    g.start = 0;
    g.goal = 2;
    g.doors = 1;
    (void)pchie_gated_graph_add_edge(&g, 0, 1, -1);
    (void)pchie_gated_graph_add_edge(&g, 1, 2, 0);
    (void)pchie_gated_graph_add_edge(&g, 0, 3, -1);
    (void)pchie_gated_graph_add_key(&g, 3, 0);
    pchie_gated_plan p = pchie_gated_graph_solve(&g);
    pchie_buf desc;
    pchie_buf_init(&desc);
    (void)pchie_gated_plan_describe(&p, &desc);
    check(p.reachable && beq(&desc, "go3 key0 go0 go1 open0 go2"), "key before door, shortest plan");
    pchie_gated_graph locked;
    pchie_gated_graph_init(&locked);
    (void)pchie_gated_graph_copy(&locked, &g);
    free(locked.keys);
    locked.keys = NULL;
    locked.n_keys = locked.cap_keys = 0;
    pchie_gated_plan locked_p = pchie_gated_graph_solve(&locked);
    check(!locked_p.reachable, "no key: the goal is unreachable");
    pchie_gated_plan_free(&locked_p);
    if (!z3 || !z3[0]) {
        printf("  pinned Z3: skipped (no --z3)\n");
        pchie_buf_free(&desc);
        pchie_gated_plan_free(&p);
        pchie_gated_graph_free(&g);
        pchie_gated_graph_free(&locked);
        return;
    }
    pchie_pinned_solver pin = {z3, z3_sha, 20000000u, libs, n_libs};
    char zeros[65];
    memset(zeros, '0', 64);
    zeros[64] = 0;
    pchie_pinned_solver bad = {z3, zeros, 20000000u, libs, n_libs};
    pchie_smt_result wr = pchie_pinned_z3_check(&bad, "(check-sat)\n", "research_z3_probe.smt2");
    check(wr.verdict == PCHIE_SMT_REFUSED, "a binary that does not match its pin is refused");
    pchie_smt_result_free(&wr);
    const int L = (int)p.n;
    pchie_buf sm;
    pchie_buf_init(&sm);
    (void)pchie_gated_graph_smt2(&g, L, &sm);
    pchie_smt_result at_l = pchie_pinned_z3_check(&pin, pchie_buf_cstr(&sm), "research_z3_graph.smt2");
    sm.len = 0;
    (void)pchie_gated_graph_smt2(&g, L - 1, &sm);
    pchie_smt_result below = pchie_pinned_z3_check(&pin, pchie_buf_cstr(&sm), "research_z3_graph.smt2");
    sm.len = 0;
    (void)pchie_gated_graph_smt2(&locked, 12, &sm);
    pchie_smt_result no_key = pchie_pinned_z3_check(&pin, pchie_buf_cstr(&sm), "research_z3_graph.smt2");
    check(at_l.verdict == PCHIE_SMT_SAT, "z3: reachable at the exact optimum");
    check(below.verdict == PCHIE_SMT_UNSAT, "z3: unreachable one action below the optimum");
    check(no_key.verdict == PCHIE_SMT_UNSAT, "z3: unreachable without the key");
    int z_agree = 0, z_total = 0;
    for (int s = 0; s <= 6; s += 6)
        for (int wv = 0; wv <= 3; wv += 3)
            for (int ev = 0; ev <= 1; ++ev)
                for (int goal = 0; goal <= 3; ++goal) {
                    pchie_trace_l1_task t = {"", s, wv, ev, goal, PCHIE_FACE_NORTH};
                    sm.len = 0;
                    (void)pchie_gate_door_smt2(&t, &sm);
                    pchie_smt_result r = pchie_pinned_z3_check(&pin, pchie_buf_cstr(&sm), "research_z3_gate.smt2");
                    ++z_total;
                    if ((r.verdict == PCHIE_SMT_SAT) == pchie_gate_door_solve(&t).solvable) ++z_agree;
                    pchie_smt_result_free(&r);
                }
    check(z_agree == z_total, "z3 agrees with the built-in gate solver");
    printf("  pinned Z3: graph %s/%s/%s, gate agreement %d/%d\n", pchie_smt_verdict_name(at_l.verdict),
           pchie_smt_verdict_name(below.verdict), pchie_smt_verdict_name(no_key.verdict), z_agree, z_total);
    remove("research_z3_probe.smt2");
    remove("research_z3_graph.smt2");
    remove("research_z3_gate.smt2");
    pchie_smt_result_free(&at_l);
    pchie_smt_result_free(&below);
    pchie_smt_result_free(&no_key);
    pchie_buf_free(&sm);
    pchie_buf_free(&desc);
    pchie_gated_plan_free(&p);
    pchie_gated_graph_free(&g);
    pchie_gated_graph_free(&locked);
}

typedef struct {
    char actions[65], world[65], chain[65], side[65], research[65];
    bool ok, exit;
    char err[256];
    uint64_t applied, proposals, capped;
} maze_tok;
static void sha_of_actions(const int32_t *a, size_t n, char out[65]) {
    pchie_buf b;
    pchie_buf_init(&b);
    for (size_t i = 0; i < n; ++i) pchie_buf_printf(&b, "%d,", (int)a[i]);
    pchie_sha256_hex(b.data ? b.data : (const uint8_t *)"", b.len, out);
    pchie_buf_free(&b);
}
static void hex32(const uint8_t *p, char out[65]) {
    static const char *h = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out[i * 2] = h[p[i] >> 4];
        out[i * 2 + 1] = h[p[i] & 15];
    }
    out[64] = 0;
}
static bool same_walk(const maze_tok *a, const maze_tok *b) {
    return !strcmp(a->actions, b->actions) && !strcmp(a->world, b->world) && !strcmp(a->chain, b->chain) &&
           !strcmp(a->side, b->side) && a->ok == b->ok;
}
static maze_tok run_b1(uint64_t seed, pchie_maze_rl *r, bool stage_a, int step_budget) {
    maze_tok t;
    memset(&t, 0, sizeof t);
    pchie_headless_maze m;
    if (stage_a) {
        pchie_maze g;
        pchie_maze_init(&g);
        if (!pchie_scaled_pit_maze_make(&g, PCHIE_SCALED_PIT_SEED, PCHIE_SCALED_PIT_W, PCHIE_SCALED_PIT_H)) abort();
        if (!pchie_hm_init_grid(&m, &g)) abort();
        pchie_maze_free(&g);
    } else {
        if (!pchie_hm_init(&m, seed, PCHIE_MAZE_DEFAULT_W, PCHIE_MAZE_DEFAULT_H)) abort();
    }
    m.search_budget = 16;
    pchie_mirror_log log;
    pchie_mirror_log_init(&log);
    if (stage_a) pchie_hm_enable_mirror_sim(&m, &log);
    if (step_budget > 0) m.step_budget = step_budget;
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
    const bool ok = pchie_hm_run_unit(&m, "", stage_a ? NULL : &ch, &out);
    if (r) pchie_maze_rl_end_run(r);
    sha_of_actions(out.actions, out.n_actions, t.actions);
    hex32(out.h_world_sha, t.world);
    if (!stage_a) {
        uint8_t hd[32];
        memset(hd, 0, sizeof hd);
        (void)pchie_chain_head(&ch, hd);
        hex32(hd, t.chain);
    }
    if (stage_a) {
        uint8_t sh[32];
        memset(sh, 0, sizeof sh);
        (void)pchie_mirror_log_sha256(&log, sh);
        hex32(sh, t.side);
    }
    t.ok = ok;
    t.exit = out.reached_exit;
    snprintf(t.err, sizeof t.err, "%s", out.err);
    if (r) {
        t.applied = r->st.research_applied;
        t.proposals = r->st.research_proposals;
        t.capped = r->st.research_capped;
    }
    pchie_maze_result_free(&out);
    pchie_chain_destroy(&ch);
    pchie_mirror_log_free(&log);
    pchie_hm_free(&m);
    return t;
}
static maze_tok run_with(uint64_t seed, pchie_research_flags f, bool stage_a, char *digest, const pchie_dispatcher *jobs,
                         pchie_maze_advisor_stats *stats, const char *z3_scratch) {
    const int step_budget = stage_a ? 80 : 160;
    pchie_maze_advisor adv;
    pchie_maze_advisor_init(&adv, f);
    if (jobs) pchie_maze_advisor_set_jobs(&adv, jobs);
    if (z3_scratch && z3_scratch[0]) snprintf(adv.z3_scratch, sizeof adv.z3_scratch, "%s", z3_scratch);
    maze_tok t;
    memset(&t, 0, sizeof t);
    char err[512];
    err[0] = 0;
    if (!pchie_maze_advisor_prepare(&adv, err, sizeof err)) {
        snprintf(t.err, sizeof t.err, "%s", err);
        pchie_maze_advisor_free(&adv);
        return t;
    }
    pchie_maze_rl r;
    pchie_maze_rl_init(&r);
    r.research = pchie_maze_advisor_as(&adv);
    t = run_b1(seed, &r, stage_a, step_budget);
    (void)pchie_maze_advisor_digest(&adv, t.research);
    if (digest) memcpy(digest, t.research, 65);
    if (stats) *stats = *pchie_maze_advisor_get_stats(&adv);
    if (!t.err[0] && pchie_maze_advisor_error(&adv)[0]) snprintf(t.err, sizeof t.err, "%s", pchie_maze_advisor_error(&adv));
    pchie_maze_rl_free(&r);
    pchie_maze_advisor_free(&adv);
    return t;
}
static const char *propose_right_answer(void *ctx, int door, const pchie_trace_l1_task *task) {
    (void)ctx;
    (void)task;
    return door == 0 ? PCHIE_DIVIDOR_NAME : PCHIE_MULTIPLEXOR_NAME;
}

static void test_maze_wiring(const char *dir) {
    {
        pchie_maze_advisor idle;
        pchie_maze_advisor_init(&idle, pchie_research_defaults());
        check(!pchie_maze_advisor_engaged(&idle), "idle advisor is not engaged");
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.research = pchie_maze_advisor_as(&idle);
        check(!pchie_maze_rl_engaged(&r), "an idle advisor does not engage the reasoning-layer loop");
        bool same_all = true;
        const uint64_t seeds[] = {1, 2, 7, 42};
        for (int i = 0; i < 4; ++i) {
            const maze_tok off = run_b1(seeds[i], NULL, false, 0);
            pchie_maze_rl a;
            pchie_maze_rl_init(&a);
            a.research = pchie_maze_advisor_as(&idle);
            const maze_tok with_idle = run_b1(seeds[i], &a, false, 0);
            pchie_maze_rl loop;
            pchie_maze_rl_init(&loop);
            loop.force_rl_loop = true;
            const maze_tok loop_only = run_b1(seeds[i], &loop, false, 0);
            pchie_maze_rl loop_idle;
            pchie_maze_rl_init(&loop_idle);
            loop_idle.force_rl_loop = true;
            loop_idle.research = pchie_maze_advisor_as(&idle);
            const maze_tok loop_with_idle = run_b1(seeds[i], &loop_idle, false, 0);
            same_all = same_all && same_walk(&off, &with_idle) && same_walk(&off, &loop_only) &&
                       same_walk(&loop_only, &loop_with_idle);
            pchie_maze_rl_free(&a);
            pchie_maze_rl_free(&loop);
            pchie_maze_rl_free(&loop_idle);
        }
        check(same_all, "flags off: idle advisor == no advisor on B1 (4 seeds; actions, H_world, chain)");
        const maze_tok a_off = run_b1(0, NULL, true, 80);
        pchie_maze_rl ra;
        pchie_maze_rl_init(&ra);
        ra.research = pchie_maze_advisor_as(&idle);
        const maze_tok a_idle = run_b1(0, &ra, true, 80);
        check(same_walk(&a_off, &a_idle), "flags off: idle advisor == no advisor on Stage A, 80 steps (actions, H_world, side log)");
        const maze_tok b1 = run_b1(1, NULL, false, 0);
        printf("  flags-off B1 seed 1 actions %.16s, Stage A actions %.16s\n", b1.actions, a_off.actions);
        pchie_maze_rl_free(&ra);
        pchie_maze_rl_free(&r);
        pchie_maze_advisor_free(&idle);
    }
    char log1[512];
    snprintf(log1, sizeof log1, "%s/research_b1_go_explore.jsonl", dir);
    {
        remove(log1);
        pchie_research_flags f = pchie_research_defaults();
        f.go_explore = true;
        f.log = log1;
        const maze_tok a = run_with(1, f, false, NULL, NULL, NULL, NULL);
        remove(log1);
        const maze_tok b = run_with(1, f, false, NULL, NULL, NULL, NULL);
        check(a.ok == b.ok && same_walk(&a, &b) && !strcmp(a.research, b.research), "B1 with Go-Explore repeats exactly");
        check(a.proposals > 0 && a.applied > 0, "B1 Go-Explore proposals reach the root as prior shares");
        char head[65];
        size_t lines = 0;
        pchie_buf err;
        pchie_buf_init(&err);
        check(pchie_side_log_verify(log1, head, &lines, &err) && lines > 0, "B1 research side chain verifies");
        pchie_buf_free(&err);
        const maze_tok off = run_b1(1, NULL, false, 0);
        printf("  B1 Go-Explore: err=%s\n", a.err);
        printf("  B1 Go-Explore: ok=%d exit=%d proposals=%llu applied=%llu actions %.16s (off %.16s) side %.16s\n",
               (int)a.ok, (int)a.exit, (unsigned long long)a.proposals, (unsigned long long)a.applied, a.actions,
               off.actions, a.research);
    }
    {
        pchie_research_flags f = pchie_research_defaults();
        f.go_explore = true;
        const maze_tok a = run_with(0, f, true, NULL, NULL, NULL, NULL), b = run_with(0, f, true, NULL, NULL, NULL, NULL);
        check(same_walk(&a, &b) && !strcmp(a.research, b.research), "Stage A with Go-Explore repeats exactly");
        check(a.applied > 0, "Stage A Go-Explore proposals are applied");
        printf("  Stage A Go-Explore: ok=%d exit=%d applied=%llu err=%s actions %.16s\n", (int)a.ok, (int)a.exit,
               (unsigned long long)a.applied, a.err, a.actions);
    }
    {
        pchie_dyn_trainer trainer;
        pchie_dyn_trainer_init(&trainer);
        episode walk = run_go_explore(1, 4000, true);
        for (size_t i = 0; i < walk.n_tr; ++i) (void)pchie_dyn_trainer_add(&trainer, &walk.tr[i]);
        const size_t n = walk.n_tr;
        pchie_frozen_dyn model;
        pchie_frozen_dyn_init(&model);
        const pchie_lookahead_cfg vc = pchie_lookahead_cfg_default();
        (void)pchie_dyn_freeze(&trainer, &vc, &model);
        char path[512];
        snprintf(path, sizeof path, "%s/research_dynamics.txt", dir);
        {
            pchie_buf can;
            pchie_buf_init(&can);
            (void)pchie_frozen_dyn_canonical(&model, &can);
            FILE *out = fopen(path, "wb");
            if (out) {
                fwrite(can.data ? can.data : (const uint8_t *)"", 1, can.len, out);
                fputc('\n', out);
                fclose(out);
            }
            pchie_frozen_dyn back;
            pchie_frozen_dyn_init(&back);
            const char *why = NULL;
            pchie_buf with_nl;
            pchie_buf_init(&with_nl);
            (void)pchie_buf_append(&with_nl, can.data, can.len);
            (void)pchie_buf_append(&with_nl, "\n", 1);
            check(pchie_frozen_dyn_from_canonical(pchie_buf_cstr(&with_nl), with_nl.len, model.sha, &back, &why) &&
                      !strcmp(back.sha, model.sha),
                  "frozen dynamics round-trip through their text form");
            pchie_frozen_dyn_free(&back);
            pchie_buf_free(&with_nl);
            pchie_buf_free(&can);
        }
        pchie_research_flags f = pchie_research_defaults();
        f.lookahead = true;
        f.lookahead_depth = 4;
        f.dynamics = path;
        static char zeros[65];
        memset(zeros, '0', 64);
        zeros[64] = 0;
        f.dynamics_sha = zeros;
        const maze_tok bad = run_with(1, f, false, NULL, NULL, NULL, NULL);
        check(!bad.ok && strstr(bad.err, "pin"), "look-ahead with a wrong pin fails closed");
        f.dynamics_sha = model.sha;
        const maze_tok a = run_with(1, f, false, NULL, NULL, NULL, NULL), b = run_with(1, f, false, NULL, NULL, NULL, NULL);
        check(a.ok && a.exit && same_walk(&a, &b) && !strcmp(a.research, b.research),
              "B1 with the frozen look-ahead reaches the exit and repeats exactly");
        check(a.applied > 0, "look-ahead proposals are applied");
        printf("  look-ahead: %zu transitions -> %zu entries sha %.16s; B1 ok=%d exit=%d applied=%llu actions %.16s\n", n,
               pchie_frozen_dyn_size(&model), model.sha, (int)a.ok, (int)a.exit, (unsigned long long)a.applied, a.actions);
        pchie_frozen_dyn_free(&model);
        pchie_dyn_trainer_free(&trainer);
        episode_free(&walk);
    }
    {
        char lessons[512];
        snprintf(lessons, sizeof lessons, "%s/research_lessons.jsonl", dir);
        remove(lessons);
        pchie_research_flags f = pchie_research_defaults();
        f.go_explore = true;
        f.step_scorer = true;
        f.step_scorer_mode = PCHIE_SCORER_ENFORCE;
        f.reflexion = true;
        f.lessons = lessons;
        const maze_tok a = run_with(2, f, false, NULL, NULL, NULL, NULL);
        char head[65];
        size_t lines = 0;
        pchie_buf err;
        pchie_buf_init(&err);
        check(a.ok || a.err[0], "B1 with the step scorer and Reflexion finishes");
        check(pchie_lesson_ledger_verify(lessons, head, &lines, &err), "Reflexion ledger from a maze run verifies");
        printf("  step scorer + Reflexion: ok=%d exit=%d capped=%llu lessons=%zu\n", (int)a.ok, (int)a.exit,
               (unsigned long long)a.capped, lines);
        pchie_buf_free(&err);
        remove(lessons);
    }
    {
        pchie_research_flags f = pchie_research_defaults();
        f.go_explore = true;
        pchie_maze_advisor adv;
        pchie_maze_advisor_init(&adv, f);
        char e[256];
        e[0] = 0;
        (void)pchie_maze_advisor_prepare(&adv, e, sizeof e);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.research = pchie_maze_advisor_as(&adv);
        pchie_sb_grid g;
        pchie_sb_factory_make(&g, PCHIE_SB_LABELED_SEED);
        pchie_sb_maze m;
        pchie_sb_maze_init(&m, &g);
        pchie_sb_maze_set_rl(&m, &r);
        pchie_sb_result out;
        pchie_sb_result_init(&out);
        pchie_maze_rl_begin_run(&r);
        const bool ok = pchie_sb_maze_run_unit(&m, propose_right_answer, NULL, &out);
        pchie_maze_rl_end_run(&r);
        check(!ok && strstr(out.err, "view"), "Stage B with research on fails closed (no view yet)");
        pchie_sb_result_free(&out);
        pchie_sb_maze_free(&m);
        pchie_maze_rl_free(&r);
        pchie_maze_advisor_free(&adv);
    }
    {
        char ref[65] = "";
        bool same = true;
        for (size_t k = 0; k < N_WORKERS; ++k) {
            char fold[1600];
            fold[0] = 0;
            for (int i = 0; i < 4; ++i) {
                pchie_research_flags fl = pchie_research_defaults();
                fl.go_explore = true;
                const maze_tok t = run_with((uint64_t)(10 + i), fl, false, NULL, NULL, NULL, NULL);
                char line[400];
                snprintf(line, sizeof line, "%s%s%s%s%d\n", t.actions, t.world, t.chain, t.research, (int)t.ok);
                if (strlen(fold) + strlen(line) >= sizeof fold) abort();
                strcat(fold, line);
            }
            char sha[65];
            pchie_sha256_hex(fold, strlen(fold), sha);
            if (!ref[0]) memcpy(ref, sha, 65);
            same = same && !strcmp(sha, ref);
            (void)kWorkerCounts[k];
        }
        check(same, "B1 Go-Explore 4-seed fold identical at 1/2/4/8/12 workers");
        printf("  B1 Go-Explore 4-seed fold %.16s\n", ref);
    }
    remove(log1);
    char dynp[512];
    snprintf(dynp, sizeof dynp, "%s/research_dynamics.txt", dir);
    remove(dynp);
}

static void u64_ins_test(uint64_t **v, size_t *n, size_t *cap, uint64_t x) {
    size_t lo = 0, hi = *n;
    while (lo < hi) {
        const size_t m = lo + (hi - lo) / 2;
        if ((*v)[m] < x) lo = m + 1;
        else hi = m;
    }
    if (lo < *n && (*v)[lo] == x) return;
    if (*n == *cap) {
        const size_t nc = *cap ? *cap * 2 : 8;
        uint64_t *p = realloc(*v, nc * sizeof *p);
        if (!p) return;
        *v = p;
        *cap = nc;
    }
    memmove(*v + lo + 1, *v + lo, (*n - lo) * sizeof **v);
    (*v)[lo] = x;
    ++*n;
}

static void test_own_graph(void) {
    pchie_expmap map;
    pchie_expmap_init(&map);
    pchie_own_sight sight;
    pchie_own_sight_init(&sight);
    for (int x = 0; x <= 4; ++x) {
        pchie_self_obs o = pchie_self_obs_zero();
        o.x = x;
        pchie_expmap_stand(&map, &o);
        uint8_t open = 0;
        if (x > 0) open |= (uint8_t)(1u << PCHIE_WEST);
        if (x < 4) open |= (uint8_t)(1u << PCHIE_EAST);
        if (x == 2) open |= (uint8_t)(1u << PCHIE_SOUTH);
        pchie_expmap_sense(&map, x, 0, open);
        pchie_own_sight_see(&sight, x, 0, 0, x == 2 ? (uint8_t)(1u << PCHIE_SOUTH) : 0,
                            x == 4 ? (uint8_t)(1u << PCHIE_EAST) : 0, 0, false, false, false, false);
    }
    pchie_own_graph og;
    pchie_own_graph_init(&og);
    (void)pchie_build_own_graph(&og, &map, &sight, 0, 0, false, false);
    pchie_gated_plan p = pchie_gated_graph_solve(&og.g);
    pchie_buf desc;
    pchie_buf_init(&desc);
    (void)pchie_gated_plan_describe(&p, &desc);
    check(og.asked && !strcmp(og.goal_kind, "door") && og.g.doors == 1 && og.g.n_keys == 1,
          "own graph: a door and a key he saw");
    check(p.reachable && strstr(pchie_buf_cstr(&desc), "key0") && strstr(pchie_buf_cstr(&desc), "open0"),
          "own graph: the plan fetches the key, then opens the door");
    check(pchie_first_plan_act(&og, &p, 0, 0) == PCHIE_EAST, "own graph: first action walks toward the key");
    pchie_own_graph held;
    pchie_own_graph_init(&held);
    (void)pchie_build_own_graph(&held, &map, &sight, 4, 0, true, false);
    pchie_gated_plan hp = pchie_gated_graph_solve(&held.g);
    check(pchie_first_plan_act(&held, &hp, 4, 0) == PCHIE_USE, "own graph: next to the door with the key, open it");
    pchie_own_sight no_key;
    pchie_own_sight_init(&no_key);
    (void)pchie_own_sight_copy(&no_key, &sight);
    no_key.n_keys = 0;
    pchie_own_graph nk;
    pchie_own_graph_init(&nk);
    (void)pchie_build_own_graph(&nk, &map, &no_key, 0, 0, false, false);
    pchie_gated_plan nkp = pchie_gated_graph_solve(&nk.g);
    check(!nkp.reachable, "own graph: no key seen, the door cannot be planned through");
    pchie_own_graph opened;
    pchie_own_graph_init(&opened);
    (void)pchie_build_own_graph(&opened, &map, &sight, 0, 0, true, true);
    check(!opened.asked, "own graph: door open and no exit seen, nothing to ask");
    pchie_own_sight pit;
    pchie_own_sight_init(&pit);
    (void)pchie_own_sight_copy(&pit, &sight);
    u64_ins_test(&pit.pits, &pit.n_pits, &pit.cap_pits, pchie_place_key(2, 0));
    pchie_own_graph pg;
    pchie_own_graph_init(&pg);
    (void)pchie_build_own_graph(&pg, &map, &pit, 0, 0, false, false);
    pchie_gated_plan pp = pchie_gated_graph_solve(&pg.g);
    check(!pp.reachable, "own graph: never plans through a pit he saw");
    pchie_self_obs here = pchie_self_obs_zero();
    char ref[65] = "";
    bool same = true;
    for (size_t k = 0; k < N_WORKERS; ++k) {
        pchie_join_dispatcher jobs;
        pchie_join_dispatcher_init(&jobs, kWorkerCounts[k]);
        pchie_dispatcher d = pchie_join_dispatcher_as(&jobs);
        pchie_tot_cfg cfg = {3, 3, 3}; /* C++ TotConfig: beam defaults to 3 */
        pchie_tot_result r;
        memset(&r, 0, sizeof r);
        (void)pchie_own_map_tree(&map, &sight, &here, false, &cfg, &d, &r);
        if (!ref[0]) memcpy(ref, r.digest, 65);
        same = same && !strcmp(r.digest, ref) && r.best.n_moves && r.best.moves[0] == PCHIE_EAST;
        pchie_tot_result_free(&r);
    }
    check(same, "own-map Tree of Thoughts heads east toward the key, identical at 1/2/4/8/12 workers");
    pchie_gated_plan_free(&p);
    pchie_gated_plan_free(&hp);
    pchie_gated_plan_free(&nkp);
    pchie_gated_plan_free(&pp);
    pchie_buf_free(&desc);
    pchie_own_graph_free(&og);
    pchie_own_graph_free(&held);
    pchie_own_graph_free(&nk);
    pchie_own_graph_free(&opened);
    pchie_own_graph_free(&pg);
    pchie_own_sight_free(&sight);
    pchie_own_sight_free(&no_key);
    pchie_own_sight_free(&pit);
    pchie_expmap_free(&map);
}

static void test_plan_wiring(const char *dir, const char *z3, const char *z3_sha, const pchie_pinned_file *libs,
                             size_t n_libs) {
    char log[512];
    snprintf(log, sizeof log, "%s/research_b1_plans.jsonl", dir);
    {
        pchie_research_flags f = pchie_research_defaults();
        f.tree_of_thoughts = true;
        f.log = log;
        remove(log);
        pchie_maze_advisor_stats st;
        memset(&st, 0, sizeof st);
        const maze_tok a = run_with(1, f, false, NULL, NULL, &st, NULL);
        char head[65];
        size_t lines = 0;
        pchie_buf err;
        pchie_buf_init(&err);
        check(pchie_side_log_verify(log, head, &lines, &err) && lines > 0, "B1 Tree of Thoughts side chain verifies");
        pchie_buf_free(&err);
        remove(log);
        const maze_tok b = run_with(1, f, false, NULL, NULL, NULL, NULL);
        check(same_walk(&a, &b) && !strcmp(a.research, b.research), "B1 with Tree of Thoughts repeats exactly");
        check(st.tot_runs > 0 && st.tot_proposals > 0 && a.applied > 0,
              "Tree of Thoughts plan moves reach the root as prior shares");
        printf("  B1 Tree of Thoughts: ok=%d exit=%d runs=%llu proposals=%llu applied=%llu err=%s\n", (int)a.ok, (int)a.exit,
               (unsigned long long)st.tot_runs, (unsigned long long)st.tot_proposals, (unsigned long long)a.applied, a.err);
    }
    {
        pchie_research_flags f = pchie_research_defaults();
        f.go_explore = true;
        f.smt = true;
        f.log = log;
        remove(log);
        pchie_maze_advisor_stats st;
        memset(&st, 0, sizeof st);
        const maze_tok a = run_with(1, f, false, NULL, NULL, &st, NULL);
        char head[65];
        size_t lines = 0;
        pchie_buf err;
        pchie_buf_init(&err);
        check(pchie_side_log_verify(log, head, &lines, &err) && lines > 0, "B1 constraint peer side chain verifies");
        pchie_buf_free(&err);
        remove(log);
        const maze_tok b = run_with(1, f, false, NULL, NULL, NULL, NULL);
        check(same_walk(&a, &b) && !strcmp(a.research, b.research), "B1 with the constraint peer repeats exactly");
        check(st.smt_questions > 0 && st.smt_proposals > 0, "door/key plans from his own map reach the root");
        printf("  B1 constraint peer: ok=%d exit=%d questions=%llu unreachable=%llu proposals=%llu applied=%llu err=%s\n",
               (int)a.ok, (int)a.exit, (unsigned long long)st.smt_questions, (unsigned long long)st.smt_unreachable,
               (unsigned long long)st.smt_proposals, (unsigned long long)a.applied, a.err);
    }
    {
        pchie_research_flags f = pchie_research_defaults();
        f.tree_of_thoughts = true;
        f.smt = true;
        pchie_maze_advisor_stats st;
        memset(&st, 0, sizeof st);
        const maze_tok a = run_with(0, f, true, NULL, NULL, &st, NULL), b = run_with(0, f, true, NULL, NULL, NULL, NULL);
        check(same_walk(&a, &b) && !strcmp(a.research, b.research),
              "Stage A with Tree of Thoughts and the constraint peer repeats exactly");
        printf("  Stage A plans: ok=%d exit=%d tot=%llu smt_questions=%llu applied=%llu err=%s\n", (int)a.ok, (int)a.exit,
               (unsigned long long)st.tot_proposals, (unsigned long long)st.smt_questions, (unsigned long long)a.applied,
               a.err);
    }
    {
        char ref[65] = "";
        bool same = true;
        for (size_t k = 0; k < N_WORKERS; ++k) {
            pchie_join_dispatcher jobs;
            (void)pchie_join_dispatcher_init(&jobs, kWorkerCounts[k]);
            pchie_dispatcher d = pchie_join_dispatcher_as(&jobs);
            char fold[1600];
            fold[0] = 0;
            for (int i = 0; i < 4; ++i) {
                pchie_research_flags f = pchie_research_defaults();
                f.go_explore = true;
                f.tree_of_thoughts = true;
                f.smt = true;
                const maze_tok t = run_with((uint64_t)(20 + i), f, false, NULL, &d, NULL, NULL);
                char line[400];
                snprintf(line, sizeof line, "%s%s%s%s%d\n", t.actions, t.world, t.chain, t.research, (int)t.ok);
                if (strlen(fold) + strlen(line) >= sizeof fold) abort();
                strcat(fold, line);
            }
            char sha[65];
            pchie_sha256_hex(fold, strlen(fold), sha);
            if (!ref[0]) memcpy(ref, sha, 65);
            same = same && !strcmp(sha, ref);
        }
        check(same, "B1 Go-Explore + Tree of Thoughts + constraint peer: 4-seed fold identical at 1/2/4/8/12 workers");
        printf("  B1 planners 4-seed fold %.16s\n", ref);
    }
    if (z3 && z3[0] && z3_sha && z3_sha[0]) {
        pchie_research_flags f = pchie_research_defaults();
        f.go_explore = true;
        f.smt = true;
        f.smt_binary = z3;
        static char zeros[65];
        memset(zeros, '0', 64);
        zeros[64] = 0;
        f.smt_sha = zeros;
        const maze_tok bad = run_with(1, f, false, NULL, NULL, NULL, NULL);
        check(!bad.ok && strstr(bad.err, "pin"), "maze run with a wrong Z3 pin fails closed");
        f.smt_sha = z3_sha;
        if (n_libs) {
            f.smt_lib = libs[0].path;
            f.smt_lib_sha = libs[0].sha256_hex;
        }
        pchie_maze_advisor_stats st;
        memset(&st, 0, sizeof st);
        char scratch[512];
        snprintf(scratch, sizeof scratch, "%s/research_maze_z3.smt2", dir);
        const maze_tok a = run_with(1, f, false, NULL, NULL, &st, scratch);
        check(!strstr(a.err, "Z3") && st.z3_checks > 0 && st.z3_agree == st.z3_checks,
              "pinned Z3 agrees with every door/key plan it checked");
        printf("  B1 with pinned Z3: z3_checks=%llu agree=%llu err=%s\n", (unsigned long long)st.z3_checks,
               (unsigned long long)st.z3_agree, a.err);
    } else {
        printf("  (pinned Z3 maze check skipped: pass --z3=PATH --z3-sha=HEX)\n");
    }
    remove(log);
}


int main(int argc, char **argv) {
    const char *z3 = "", *z3_sha = "";
    pchie_pinned_file libs[8];
    size_t n_libs = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--workers") && i + 1 < argc) {
            const int w = atoi(argv[i + 1]);
            char sha[65];
            go_fold(w, sha);
            tot_setup s;
            tot_setup_init(&s);
            pchie_tot_result r;
            tot_run_at(&s, w, &r);
            printf("go-explore 64-maze fold %s\ntree of thoughts digest %s best %u\n", sha, r.digest, (unsigned)r.best.id);
            pchie_tot_result_free(&r);
            tot_setup_free(&s);
            return 0;
        } else if (!strcmp(argv[i], "--dir") && i + 1 < argc) g_dir = argv[++i];
        else if (!strncmp(argv[i], "--z3=", 5)) z3 = argv[i] + 5;
        else if (!strncmp(argv[i], "--z3-sha=", 9)) z3_sha = argv[i] + 9;
        else if (!strncmp(argv[i], "--z3-lib=", 9) && n_libs < 8) {
            libs[n_libs].path = argv[i] + 9;
            libs[n_libs].sha256_hex = "";
            ++n_libs;
        } else if (!strncmp(argv[i], "--z3-lib-sha=", 13) && n_libs)
            libs[n_libs - 1].sha256_hex = argv[i] + 13;
    }
    test_flags();
    test_experience_map();
    test_go_explore();
    test_constraint_solver(z3, z3_sha, libs, n_libs);
    test_step_scorer();
    test_tree_of_thoughts();
    test_reflexion();
    test_frozen_dynamics();
    test_context_budget();
    test_ascii_observation(g_dir);
    test_maze_wiring(g_dir);
    test_own_graph();
    test_plan_wiring(g_dir, z3, z3_sha, libs, n_libs);
    printf("research: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
