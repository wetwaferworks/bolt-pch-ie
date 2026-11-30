/* Bolt PCHIE (C port) - B1 headless maze driver. Port of include/pchie/HeadlessMaze.h (7227c05).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/headless_maze.h"
#include "pchie_c/gate.h"
#include "pchie_c/mcts.h"
#include "pchie_c/sha256.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *dst, size_t cap, const char *fmt, ...) PCHIE_PRINTF(3, 4);
static void set_err(char *dst, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dst, cap, fmt, ap);
    va_end(ap);
}
#define OUT_ERR(...) set_err(out->err, sizeof out->err, __VA_ARGS__)

/* ---- result ---- */
void pchie_maze_result_init(pchie_maze_result *r) {
    memset(r, 0, sizeof *r);
    pchie_ncm_list_init(&r->last_ncm);
    pchie_stream_auth_result_init(&r->auth);
}
void pchie_maze_result_free(pchie_maze_result *r) {
    pchie_htn_plan_free(&r->plan);
    free(r->actions);
    pchie_ncm_list_free(&r->last_ncm);
    for (size_t i = 0; i < r->n_loop_log; ++i) free(r->loop_log[i]);
    free(r->loop_log);
    memset(r, 0, sizeof *r);
}
void pchie_maze_result_reset(pchie_maze_result *r) {
    pchie_maze_result_free(r);
    pchie_maze_result_init(r);
}
static bool push_action(pchie_maze_result *r, int32_t a) {
    if (r->n_actions == r->cap_actions) {
        const size_t c = r->cap_actions ? r->cap_actions * 2 : 64;
        int32_t *p = realloc(r->actions, c * sizeof *p);
        if (!p) return false;
        r->actions = p;
        r->cap_actions = c;
    }
    r->actions[r->n_actions++] = a;
    return true;
}
static bool copy_loop_log(pchie_maze_result *out, const pchie_loop_guard *lg) {
    for (size_t i = 0; i < out->n_loop_log; ++i) free(out->loop_log[i]);
    free(out->loop_log);
    out->loop_log = NULL;
    out->n_loop_log = 0;
    out->loop_triggers = lg->triggers;
    if (!lg->n_log) return true;
    out->loop_log = calloc(lg->n_log, sizeof *out->loop_log);
    if (!out->loop_log) return false;
    for (size_t i = 0; i < lg->n_log; ++i) {
        const size_t l = strlen(lg->log[i]);
        out->loop_log[i] = malloc(l + 1);
        if (!out->loop_log[i]) return false;
        memcpy(out->loop_log[i], lg->log[i], l + 1);
        out->n_loop_log = i + 1;
    }
    return true;
}

/* ---- construction ---- */
bool pchie_hm_make_domain(pchie_htn_domain *d) {
    static const uint32_t s_mission[3] = {PCHIE_HM_GET_KEY_A, PCHIE_HM_OPEN_DOOR_A, PCHIE_HM_GO_TO_EXIT};
    static const uint32_t s_get[2] = {PCHIE_HM_GO_TO_KEY_A, PCHIE_HM_PICK_UP_KEY_A};
    static const uint32_t s_open[2] = {PCHIE_HM_GO_TO_DOOR_A, PCHIE_HM_USE_KEY_A};
    static const struct { uint32_t id; const char *name; bool prim; } tasks[8] = {
        {PCHIE_HM_MISSION, "Mission", false},       {PCHIE_HM_GET_KEY_A, "GetKeyA", false},
        {PCHIE_HM_OPEN_DOOR_A, "OpenDoorA", false}, {PCHIE_HM_GO_TO_EXIT, "GoToExit", true},
        {PCHIE_HM_GO_TO_KEY_A, "GoToKeyA", true},   {PCHIE_HM_PICK_UP_KEY_A, "PickUpKeyA", true},
        {PCHIE_HM_GO_TO_DOOR_A, "GoToDoorA", true}, {PCHIE_HM_USE_KEY_A, "UseKeyA", true}};
    for (int i = 0; i < 8; ++i) {
        pchie_htn_task_desc t = {tasks[i].id, tasks[i].name, tasks[i].prim, NULL, 0, NULL, 0};
        (void)pchie_htn_add_task(d, &t);
    }
    pchie_htn_method_desc m1 = {PCHIE_HM_METHOD_MISSION, "ClearMaze", PCHIE_HM_MISSION, s_mission, 3, NULL, 0, NULL, 0, 0};
    pchie_htn_method_desc m2 = {PCHIE_HM_METHOD_GET_KEY_A, "FetchKeyA", PCHIE_HM_GET_KEY_A, s_get, 2, NULL, 0, NULL, 0, 0};
    pchie_htn_method_desc m3 = {PCHIE_HM_METHOD_OPEN_DOOR_A, "UnlockDoorA", PCHIE_HM_OPEN_DOOR_A, s_open, 2, NULL, 0, NULL, 0, 0};
    (void)pchie_htn_add_method(d, &m1);
    (void)pchie_htn_add_method(d, &m2);
    (void)pchie_htn_add_method(d, &m3);
    return d->n_tasks == 8 && d->n_methods == 3;
}
static bool hm_common_init(pchie_headless_maze *hm) {
    hm->search_budget = 16;
    pchie_htn_domain_init(&hm->domain);
    pchie_mirror_gate_init(&hm->mirror_gate);
    pchie_loop_guard_init(&hm->lg);
    hm->stream_auth = pchie_stream_auth_default();
    hm->neml_record = true;
    pchie_neml_tracker_init(&hm->neml_trk);
    return pchie_hm_make_domain(&hm->domain);
}
bool pchie_hm_init(pchie_headless_maze *hm, uint64_t seed, int width, int height) {
    memset(hm, 0, sizeof *hm);
    pchie_maze_init(&hm->grid);
    hm->seed = seed;
    const bool ok = hm_common_init(hm);
    return pchie_maze_generate(&hm->grid, seed, width, height) && ok;
}
bool pchie_hm_init_grid(pchie_headless_maze *hm, pchie_maze *grid) {
    memset(hm, 0, sizeof *hm);
    hm->grid = *grid;
    pchie_maze_init(grid);
    hm->seed = hm->grid.seed;
    return hm_common_init(hm);
}
void pchie_hm_free(pchie_headless_maze *hm) {
    pchie_maze_free(&hm->grid);
    pchie_htn_domain_free(&hm->domain);
    pchie_loop_guard_free(&hm->lg);
    pchie_neml_tracker_free(&hm->neml_trk);
    memset(hm, 0, sizeof *hm);
}
uint64_t pchie_hm_maze_key(const pchie_headless_maze *hm) {
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_maze_canonical_bytes(&hm->grid, &b);
    const uint64_t k = pchie_neml_maze_key_of((const uint8_t *)b.data, b.len);
    pchie_buf_free(&b);
    return k;
}
bool pchie_hm_pit_adjacent(const pchie_maze *g, int x, int y) {
    return pchie_maze_is_pit(g, x, y - 1) || pchie_maze_is_pit(g, x, y + 1) || pchie_maze_is_pit(g, x + 1, y) ||
           pchie_maze_is_pit(g, x - 1, y);
}

/* ---- scoring ---- */
double pchie_hm_maze_value(const pchie_maze *g, uint32_t task_id) {
    const int d = pchie_oracle_dist_to_subgoal(g, task_id);
    if (d < 0) return 0.0;
    if (d == 0) return 1.0;
    return 1.0 / (1.0 + (double)d);
}
bool pchie_hm_logit_mix_allowed(double mv, double best_mv) {
    const double d = mv > best_mv ? mv - best_mv : best_mv - mv;
    return d <= 0.0;
}
float pchie_hm_mixed_prior_score(double mv, double best_mv, float logit, int n_same_mv, float mix_cap, float group_raw_lo,
                                 float group_raw_hi) {
    (void)best_mv;
    float s = (float)mv * 16.0f;
    if (n_same_mv < 2) return s;
    const float raw = PCHIE_HM_LOGIT_MIX * logit;
    if (mix_cap > 0.0f) {
        if (group_raw_hi > group_raw_lo) s += mix_cap * (raw - group_raw_lo) / (group_raw_hi - group_raw_lo);
    } else {
        s += raw;
    }
    return s;
}
/* MazeGrid nxt = g; nxt.apply(a). Moves and Use never write cells, so those copies share g's cells read-only;
 * Pickup clears the key cell, so it gets its own cells. Release with drop_copy. */
static bool try_apply(const pchie_maze *g, pchie_action a, pchie_maze *nxt, bool *owned) {
    *owned = false;
    if (a == PCHIE_ACT_PICKUP) {
        pchie_maze_init(nxt);
        if (!pchie_maze_copy(nxt, g)) return false;
        *owned = true;
    } else {
        *nxt = *g;
    }
    return pchie_maze_apply(nxt, a);
}
static void drop_copy(pchie_maze *m, bool owned) {
    if (owned) pchie_maze_free(m);
}
int32_t pchie_hm_pick_root_action(const pchie_puct_search *S, const pchie_maze *g, uint32_t task_id) {
    if (S->n_nodes == 0 || S->nodes[0].n_edges == 0) return 0;
    const pchie_puct_edge *edges = S->nodes[0].edges;
    int best = -1;
    uint32_t best_n = 0;
    int64_t best_q = 0;
    double best_v = -1.0;
    int32_t best_tok = 0;
    for (size_t i = 0; i < S->nodes[0].n_edges; ++i) {
        const pchie_puct_edge *e = &edges[i];
        uint32_t n = 0;
        int64_t q = 0;
        if (e->child != 0xFFFFFFFFu && e->child < S->n_nodes) {
            const pchie_puct_node *c = &S->nodes[e->child];
            n = c->n;
            q = c->n ? (c->w / (int64_t)c->n) : 0;
        }
        pchie_maze nxt;
        bool own;
        const double v = try_apply(g, (pchie_action)e->token, &nxt, &own) ? pchie_hm_maze_value(&nxt, task_id) : -1.0;
        drop_copy(&nxt, own);
        const uint32_t lead = n > best_n ? n - best_n : best_n - n;
        const bool visit_tie = lead <= 1u;
        const bool better = best < 0 || (!visit_tie && n > best_n) ||
                            (visit_tie && (q > best_q || (q == best_q && (v > best_v || (v == best_v && e->token < best_tok)))));
        if (better) {
            best = (int)i;
            best_n = n;
            best_q = q;
            best_v = v;
            best_tok = e->token;
        }
    }
    return best < 0 ? 0 : edges[best].token;
}
static float action_logit(const float *lg, size_t n_lg, pchie_nemo_model *model, pchie_action a) {
    const char *word = "N";
    switch (a) {
        case PCHIE_ACT_NORTH: word = "North"; break;
        case PCHIE_ACT_SOUTH: word = "South"; break;
        case PCHIE_ACT_EAST: word = "East"; break;
        case PCHIE_ACT_WEST: word = "West"; break;
        case PCHIE_ACT_PICKUP: word = "Pickup"; break;
        case PCHIE_ACT_USE: word = "Use"; break;
    }
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_nemo_tokenize_no_bos(model, word, &ids);
    float r = 0.0f;
    if (ids.n) {
        const int32_t id = ids.v[0];
        if (id >= 0 && (size_t)id < n_lg) r = lg[id];
    }
    pchie_ids_free(&ids);
    return r;
}
static int edge_tok_cmp(const void *a, const void *b) {
    const int32_t x = ((const pchie_puct_edge *)a)->token, y = ((const pchie_puct_edge *)b)->token;
    return (x > y) - (x < y);
}
static bool edges_from_actions(const pchie_action *acts, size_t n, const pchie_maze *st, uint32_t task_id,
                               const float *logits, size_t n_logits, pchie_nemo_model *model, float temp, uint64_t seed,
                               pchie_puct_edge **out, size_t *n_out) {
    *out = NULL;
    *n_out = 0;
    if (n == 0) return true;
    const bool have_lg = logits && model;
    double mvs[6] = {0};
    unsigned char ok[6] = {0};
    float alog[6] = {0};
    double best_mv = -1.0e300;
    for (size_t i = 0; i < n; ++i) {
        pchie_maze nxt;
        bool own;
        if (try_apply(st, acts[i], &nxt, &own)) {
            ok[i] = 1;
            mvs[i] = pchie_hm_maze_value(&nxt, task_id);
            if (mvs[i] > best_mv) best_mv = mvs[i];
        }
        drop_copy(&nxt, own);
        alog[i] = have_lg ? action_logit(logits, n_logits, model, acts[i]) : 0.0f;
    }
    int n_same[6] = {0};
    double min_gap = 0.0;
    bool have_gap = false;
    for (size_t i = 0; i < n; ++i) {
        if (!ok[i]) continue;
        for (size_t j = 0; j < n; ++j) {
            if (!ok[j]) continue;
            if (mvs[j] == mvs[i]) ++n_same[i];
            const double g = mvs[i] > mvs[j] ? mvs[i] - mvs[j] : mvs[j] - mvs[i];
            if (g > 0.0 && (!have_gap || g < min_gap)) {
                min_gap = g;
                have_gap = true;
            }
        }
    }
    const float mix_cap = have_gap ? (PCHIE_HM_MIX_CAP_FRAC * 16.0f * (float)min_gap) : 0.0f;
    float raws[6] = {0};
    for (size_t i = 0; i < n; ++i) {
        if (!ok[i] || n_same[i] < 2 || !have_lg) continue;
        raws[i] = PCHIE_HM_LOGIT_MIX * alog[i];
    }
    float lg[6];
    for (size_t i = 0; i < n; ++i) {
        float s = -1.0e9f;
        if (ok[i]) {
            float glo = 0.0f, ghi = 0.0f;
            bool any = false;
            if (n_same[i] >= 2 && have_lg) {
                for (size_t j = 0; j < n; ++j) {
                    if (!ok[j] || mvs[j] != mvs[i]) continue;
                    if (!any || raws[j] < glo) glo = raws[j];
                    if (!any || raws[j] > ghi) ghi = raws[j];
                    any = true;
                }
            }
            s = pchie_hm_mixed_prior_score(mvs[i], best_mv, alog[i], n_same[i], mix_cap, glo, ghi);
        }
        lg[i] = s;
    }
    if (!(temp > 0.0f)) temp = 1.0f;
    pchie_puct_edge raw[6];
    const size_t nr = pchie_puct_priors_from_logits(lg, n, (int)n, temp, seed, raw);
    pchie_puct_edge *e = malloc((nr ? nr : 1) * sizeof *e);
    if (!e) return false;
    size_t k = 0;
    for (size_t i = 0; i < nr; ++i) {
        if (raw[i].token < 0 || (size_t)raw[i].token >= n) continue;
        pchie_puct_edge ed = raw[i];
        ed.token = (int32_t)acts[raw[i].token];
        e[k++] = ed;
    }
    qsort(e, k, sizeof *e, edge_tok_cmp); /* action tokens are distinct: exact */
    *out = e;
    *n_out = k;
    return true;
}
static void mem_adjust(pchie_headless_maze *hm, pchie_puct_edge *e, size_t n, const pchie_maze *st) {
    if (!hm->mem) return;
    const pchie_neml_junction j = pchie_neml_junction_at(hm->mem, hm->mem_key, st->x, st->y);
    if (pchie_neml_apply_memory_prior(e, n, &j, pchie_neml_dir_of_action)) ++hm->mem_nudges;
}
bool pchie_hm_official_edges(pchie_headless_maze *hm, const pchie_action *acts, size_t n, const pchie_maze *st,
                             uint32_t task_id, const float *logits, size_t n_logits, pchie_nemo_model *model, float temp,
                             uint64_t seed, pchie_puct_edge **out, size_t *n_out) {
    if (!edges_from_actions(acts, n, st, task_id, logits, n_logits, model, temp, seed, out, n_out)) return false;
    mem_adjust(hm, *out, *n_out, st);
    return true;
}
pchie_research_view pchie_hm_research_view(const pchie_maze *g) {
    pchie_research_view v;
    memset(&v, 0, sizeof v);
    v.x = g->x;
    v.y = g->y;
    v.have_key = g->have_key;
    v.key_here = pchie_maze_on_key(g);
    v.door_near = !g->door_open && pchie_maze_adjacent_to_door(g);
    v.at_exit = pchie_maze_at_exit(g);
    static const pchie_action dirs[4] = {PCHIE_ACT_NORTH, PCHIE_ACT_EAST, PCHIE_ACT_SOUTH, PCHIE_ACT_WEST};
    static const int dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
    pchie_action legal[6];
    const uint32_t nl = pchie_maze_legal_actions(g, legal);
    for (int m = 0; m < 4; ++m) {
        for (uint32_t i = 0; i < nl; ++i)
            if (legal[i] == dirs[m]) v.open_mask |= (uint8_t)(1u << m);
        const pchie_cell c = pchie_maze_cell(g, g->x + dx[m], g->y + dy[m]);
        if (c == PCHIE_CELL_PIT) v.danger_mask |= (uint8_t)(1u << m);
        if (c == PCHIE_CELL_KEYA && !g->have_key) v.key_mask |= (uint8_t)(1u << m);
        if (c == PCHIE_CELL_DOORA && !g->door_open) v.door_mask |= (uint8_t)(1u << m);
        if (c == PCHIE_CELL_EXIT) v.exit_mask |= (uint8_t)(1u << m);
    }
    return v;
}
bool pchie_hm_rl_goal(const pchie_maze *g, uint32_t task_id) {
    switch (task_id) {
        case PCHIE_HM_GO_TO_KEY_A: return pchie_maze_on_key(g) || g->have_key;
        case PCHIE_HM_PICK_UP_KEY_A: return g->have_key;
        case PCHIE_HM_GO_TO_DOOR_A: return pchie_maze_adjacent_to_door(g) || g->door_open;
        case PCHIE_HM_USE_KEY_A: return g->door_open;
        default: return pchie_maze_at_exit(g);
    }
}
uint64_t pchie_hm_lg_key(const pchie_maze *g) {
    return ((uint64_t)(uint32_t)g->x << 32) | ((uint64_t)(uint32_t)g->y << 2) | (g->have_key ? 1u : 0u) |
           (g->door_open ? 2u : 0u);
}
const char *pchie_hm_task_name(uint32_t id) {
    switch (id) {
        case PCHIE_HM_GO_TO_KEY_A: return "GoToKeyA";
        case PCHIE_HM_PICK_UP_KEY_A: return "PickUpKeyA";
        case PCHIE_HM_GO_TO_DOOR_A: return "GoToDoorA";
        case PCHIE_HM_USE_KEY_A: return "UseKeyA";
        case PCHIE_HM_GO_TO_EXIT: return "GoToExit";
        default: return "Mission";
    }
}

/* ---- run internals ---- */
static uint32_t to_q20(double v) {
    if (v < 0.0) v = 0.0;
    if (v > 1.0) v = 1.0;
    return (uint32_t)(v * (double)PCHIE_PUCT_Q20);
}
static uint64_t fnv_bytes(const uint8_t *p, size_t n) {
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}
static bool within_1_2(int path, int bfs) {
    if (bfs <= 0 || path < bfs) return false;
    return path * 5 <= bfs * 6;
}
static bool subgoal_done(const pchie_maze *g, uint32_t task_id) { return pchie_oracle_dist_to_subgoal(g, task_id) == 0; }

/* token_path: committed prefix + the tokens along the pick (path[1..]). */
static bool token_path(const pchie_puct_search *S, const pchie_puct_pick *p, const int32_t *prefix, size_t n_prefix,
                       int32_t **out, size_t *n_out) {
    int32_t *t = malloc((n_prefix + p->path_len + 1) * sizeof *t);
    if (!t) return false;
    if (n_prefix) memcpy(t, prefix, n_prefix * sizeof *t);
    size_t k = n_prefix;
    for (size_t i = 1; i < p->path_len; ++i) {
        const uint32_t id = p->path[i];
        if (id >= S->n_nodes) break;
        const pchie_puct_node *nd = &S->nodes[id];
        if (nd->parent >= S->n_nodes) break;
        const pchie_puct_node *par = &S->nodes[nd->parent];
        if (nd->edge_in >= par->n_edges) break;
        t[k++] = par->edges[nd->edge_in].token;
    }
    *out = t;
    *n_out = k;
    return true;
}

static bool prime_text(pchie_nemo_model *model, const char *text, float **logits, size_t *n_logits, pchie_pch_stack *stack) {
    free(*logits);
    *logits = NULL;
    *n_logits = 0;
    if (!model) return true;
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_nemo_tokenize(model, text, &ids);
    if (ids.n == 0) { pchie_ids_free(&ids); return true; }
    pchie_g4_branch br = pchie_g4_new_branch();
    pchie_err e;
    memset(&e, 0, sizeof e);
    for (size_t i = 0; i < ids.n; ++i) (void)pchie_nemo_forward(model, &br, ids.v[i], &e);
    pchie_ids_free(&ids);
    if (model->n_logits) {
        *logits = malloc(model->n_logits * sizeof **logits);
        if (*logits) {
            memcpy(*logits, model->logits, model->n_logits * sizeof **logits);
            *n_logits = model->n_logits;
        }
    }
    (void)pchie_ncm_gen_propose_from_logits(&stack->ncm, *logits, *n_logits, 8);
    (void)pchie_nemo_release(model, &br, &e);
    return *n_logits != 0;
}
static bool prime_logits(pchie_nemo_model *model, uint32_t task_id, float **logits, size_t *n_logits,
                         pchie_pch_stack *stack, pchie_maze_result *out) {
    if (!model) {
        free(*logits);
        *logits = NULL;
        *n_logits = 0;
        return true;
    }
    pchie_ids probe;
    pchie_ids_init(&probe);
    pchie_nemo_tokenize(model, pchie_hm_task_name(task_id), &probe);
    const bool empty = probe.n == 0;
    pchie_ids_free(&probe);
    if (empty) { free(*logits); *logits = NULL; *n_logits = 0; return true; } /* uniform priors */
    if (!prime_text(model, pchie_hm_task_name(task_id), logits, n_logits, stack)) {
        OUT_ERR("no primitive logits");
        return false;
    }
    return true;
}

typedef struct { const pchie_maze *st; } lg_ctx;
static bool lg_next_key(void *ctx, int action, uint64_t *key) {
    const lg_ctx *c = ctx;
    pchie_maze n;
    bool own;
    const bool ok = try_apply(c->st, (pchie_action)action, &n, &own);
    if (ok) *key = pchie_hm_lg_key(&n);
    drop_copy(&n, own);
    return ok;
}

static bool expand_state(pchie_headless_maze *hm, pchie_pch_stack *stack, const pchie_maze *st, uint32_t node,
                         const float *logits, size_t n_logits, pchie_nemo_model *model, pchie_hash_chain *chain,
                         char *err, size_t err_cap) {
    pchie_mcts *S = &stack->search;
    if (node >= S->puct.n_nodes) { set_err(err, err_cap, "expand node oob"); return false; }
    pchie_action la[6];
    size_t nl = pchie_maze_legal_actions(st, la);
    if (node == 0) {
        int in[6], keep[6];
        for (size_t i = 0; i < nl; ++i) in[i] = (int)la[i];
        lg_ctx c = {st};
        nl = pchie_loop_guard_root_filter(&hm->lg, in, nl, lg_next_key, &c, keep);
        for (size_t i = 0; i < nl; ++i) la[i] = (pchie_action)keep[i];
    }
    if ((hm->tiptoe || pchie_loop_guard_forcing(&hm->lg) || pchie_loop_guard_cautious(&hm->lg)) && nl) {
        pchie_action safe[6];
        size_t ns = 0;
        for (size_t i = 0; i < nl; ++i) {
            pchie_maze c;
            bool own;
            if (try_apply(st, la[i], &c, &own) && !pchie_maze_in_pit(&c)) safe[ns++] = la[i];
            drop_copy(&c, own);
        }
        if (ns && ns < nl) {
            ++hm->tiptoe_checks;
            memcpy(la, safe, ns * sizeof *la);
            nl = ns;
        }
    }
    if (nl == 0) { set_err(err, err_cap, "no legal actions"); return false; }
    float temp = S->puct.cfg.prior_temp;
    if (!(temp > 0.0f)) temp = 1.0f;
    const uint64_t seed = S->puct.nodes[node].seed;
    pchie_puct_edge *e = NULL;
    size_t ne = 0;
    if (!pchie_hm_official_edges(hm, la, nl, st, S->task_id, logits, n_logits, model, temp, seed, &e, &ne)) {
        set_err(err, err_cap, "out of memory");
        return false;
    }
    if (ne == 0) { free(e); set_err(err, err_cap, "no expansion edges"); return false; }
    pchie_mcts_expand(S, node, e, ne, chain);
    free(e);
    return true;
}

static void append_budget_exhausted(pchie_hash_chain *chain, pchie_maze_result *out, uint32_t reason, uint32_t limit,
                                    uint32_t used) {
    out->budget_exhausted = true;
    ++out->exhaust_records;
    if (!chain) return;
    uint8_t p[12];
    const uint32_t v[3] = {reason, limit, used};
    for (int i = 0; i < 3; ++i)
        for (int b = 0; b < 4; ++b) p[i * 4 + b] = (uint8_t)(v[i] >> (8 * b));
    pchie_chain_record r = {PCHIE_REC_BUDGET_EXHAUSTED, p, sizeof p};
    (void)pchie_chain_append(chain, &r, NULL);
}
static void note_nodes(const pchie_pch_stack *stack, pchie_maze_result *out) {
    const int n = (int)stack->search.puct.n_nodes;
    if (n > out->max_nodes) out->max_nodes = n;
}
static bool neml_special(const pchie_maze *c) {
    return pchie_maze_cell(c, c->x, c->y) == PCHIE_CELL_KEYA || pchie_maze_adjacent_to_door(c) || pchie_maze_in_pit(c);
}
static void tiptoe_verify(pchie_headless_maze *hm, int pre_x, int pre_y, const pchie_maze *g) {
    if (pchie_maze_in_pit(g)) { ++hm->tiptoe_footing_fail; return; }
    if (pchie_hm_pit_adjacent(g, pre_x, pre_y)) { ++hm->tiptoe_crossings; ++hm->tiptoe_footing_ok; }
}

typedef enum { STEP_APPLIED, STEP_REFUSED, STEP_FAILED } commit_step;
static bool empty_commit_fatal(const pchie_pch_stack *stack) {
    const pchie_puct_search *P = &stack->search.puct;
    return P->n_nodes == 0 || !P->nodes[0].expanded || P->nodes[0].n_edges == 0;
}
static void after_step(pchie_headless_maze *hm, const pchie_maze *pre, int32_t act, const pchie_maze *g, int32_t top,
                       int moves, int tt_x, int tt_y, uint32_t task_id, pchie_maze_result *out) {
    pchie_neml_tracker_step(&hm->neml_trk, pre, act, g, top, moves, (int)out->n_actions - 1, neml_special);
    if (hm->tiptoe) tiptoe_verify(hm, tt_x, tt_y, g);
    pchie_loop_guard_after_commit(&hm->lg, pchie_hm_lg_key(g), out->n_actions, g->x, g->y, pchie_hm_task_name(task_id));
}
static commit_step commit_inner(pchie_headless_maze *hm, pchie_pch_stack *stack, pchie_maze *g, uint32_t task_id,
                                const int32_t *preset_act, pchie_hash_chain *chain, int cap, int *task_step,
                                pchie_maze_result *out, const pchie_maze *pre);
static commit_step commit_chosen(pchie_headless_maze *hm, pchie_pch_stack *stack, pchie_maze *g, uint32_t task_id,
                                 const int32_t *preset_act, pchie_hash_chain *chain, int cap, int *task_step,
                                 pchie_maze_result *out) {
    pchie_maze neml_pre; /* NEML: committed-step triggers (read-only) */
    pchie_maze_init(&neml_pre);
    if (!pchie_maze_copy(&neml_pre, g)) { OUT_ERR("out of memory"); return STEP_FAILED; }
    commit_step st = commit_inner(hm, stack, g, task_id, preset_act, chain, cap, task_step, out, &neml_pre);
    pchie_maze_free(&neml_pre);
    return st;
}
static commit_step commit_inner(pchie_headless_maze *hm, pchie_pch_stack *stack, pchie_maze *g, uint32_t task_id,
                                const int32_t *preset_act, pchie_hash_chain *chain, int cap, int *task_step,
                                pchie_maze_result *out, const pchie_maze *pre) {
    pchie_mcts *S = &stack->search;
    int32_t neml_top = -1;
    int neml_moves = 0;
    if (S->puct.n_nodes) {
        const pchie_puct_node *r0 = &S->puct.nodes[0];
        neml_top = pchie_neml_top_prior_token(r0->edges, r0->n_edges);
        for (size_t i = 0; i < r0->n_edges; ++i)
            if (pchie_neml_dir_of_action(r0->edges[i].token) != PCHIE_NEML_DIR_NONE) ++neml_moves;
    }
    if (hm->mirror_log) {
        if (empty_commit_fatal(stack)) { OUT_ERR("empty commit"); return STEP_FAILED; }
        const int32_t act = preset_act ? *preset_act : pchie_hm_pick_root_action(&S->puct, g, task_id);
        const int tt_x = g->x, tt_y = g->y;
        pchie_mirror_decision dec;
        pchie_mirror_gate_simulate(&hm->mirror_gate, g, (pchie_action)act, &dec);
        pchie_mirror_fork fork;
        memset(&fork, 0, sizeof fork);
        memcpy(fork.pre_sha, dec.pre_sha, 32); fork.pre_sha_set = dec.pre_sha_set;
        fork.pre_fnv = dec.pre_fnv;
        fork.action = act;
        memcpy(fork.pred_sha, dec.pred_sha, 32); fork.pred_sha_set = dec.pred_sha_set;
        fork.pred_fnv = dec.pred_fnv;
        fork.allowed = dec.allowed;
        snprintf(fork.rule_fired, sizeof fork.rule_fired, "%s", dec.rule_fired ? dec.rule_fired : "");
        if (!dec.sim_applied) {
            pchie_mirror_log_append(hm->mirror_log, &fork);
            OUT_ERR("illegal commit");
            return STEP_FAILED;
        }
        if (!dec.allowed) {
            pchie_mirror_log_append(hm->mirror_log, &fork);
            ++hm->mirror_refusals;
            if ((int)out->n_actions + hm->mirror_refusals >= cap) {
                OUT_ERR("step budget");
                out->mirror_stalled = true;
                return STEP_FAILED;
            }
            return STEP_REFUSED;
        }
        int32_t *committed = NULL;
        size_t nc = 0;
        (void)pchie_mcts_commit(S, chain, &committed, &nc);
        free(committed);
        if (!pchie_maze_apply(g, (pchie_action)act)) { OUT_ERR("illegal commit"); return STEP_FAILED; }
        pchie_mirror_hash_world(g, fork.real_post_sha, &fork.real_post_sha_set, &fork.real_post_fnv);
        pchie_mirror_log_append(hm->mirror_log, &fork);
        if (!push_action(out, act)) { OUT_ERR("out of memory"); return STEP_FAILED; }
        ++*task_step;
        after_step(hm, pre, act, g, neml_top, neml_moves, tt_x, tt_y, task_id, out);
        return STEP_APPLIED;
    }
    int32_t *committed = NULL;
    size_t nc = 0;
    (void)pchie_mcts_commit(S, chain, &committed, &nc);
    free(committed);
    if (nc == 0 && empty_commit_fatal(stack)) { OUT_ERR("empty commit"); return STEP_FAILED; }
    const int32_t act = preset_act ? *preset_act : pchie_hm_pick_root_action(&S->puct, g, task_id);
    const int tt_x = g->x, tt_y = g->y;
    if (!pchie_maze_apply(g, (pchie_action)act)) { OUT_ERR("illegal commit"); return STEP_FAILED; }
    if (!push_action(out, act)) { OUT_ERR("out of memory"); return STEP_FAILED; }
    ++*task_step;
    after_step(hm, pre, act, g, neml_top, neml_moves, tt_x, tt_y, task_id, out);
    return STEP_APPLIED;
}

static bool drive_task(pchie_headless_maze *hm, pchie_pch_stack *stack, pchie_maze *g, uint32_t task_id,
                       pchie_nemo_model *model, pchie_hash_chain *chain, int cap, pchie_maze_result *out) {
    float *logits = NULL, *lg_logits = NULL;
    size_t n_logits = 0, n_lg_logits = 0;
    int32_t *path = NULL;
    pchie_puct_node *nodes_snap = NULL;
    size_t n_nodes_snap = 0;
    pchie_puct_pick p;
    pchie_puct_pick_init(&p);
    pchie_maze scratch;
    pchie_maze_init(&scratch);
    bool ret = false;
    char err[160] = "";
    pchie_mcts *S = &stack->search;
    if (!prime_logits(model, task_id, &logits, &n_logits, stack, out)) goto done;
    if (n_logits && !pchie_ncm_list_copy(&out->last_ncm, &stack->ncm.items)) { OUT_ERR("out of memory"); goto done; }

    int task_step = 0;
    while (!subgoal_done(g, task_id)) {
        if (hm->token_budget > 0 && (int)out->n_actions >= hm->token_budget) {
            append_budget_exhausted(chain, out, PCHIE_BUDGET_TOKENS, (uint32_t)hm->token_budget, (uint32_t)out->n_actions);
            ret = true;
            goto done;
        }
        if (hm->tick_budget > 0 && hm->ticks_used >= hm->tick_budget) {
            append_budget_exhausted(chain, out, PCHIE_BUDGET_TICKS, (uint32_t)hm->tick_budget, (uint32_t)hm->ticks_used);
            ret = true;
            goto done;
        }
        if ((int)out->n_actions + (hm->mirror_log ? hm->mirror_refusals : 0) >= cap) {
            OUT_ERR("step budget");
            if (hm->mirror_log && hm->mirror_refusals > 0) out->mirror_stalled = true;
            goto done;
        }
        uint64_t step_seed = pchie_splitmix64(hm->seed ^ ((uint64_t)task_id << 32) ^ (uint64_t)out->n_actions);
        if (hm->rl && hm->rl->engaged && hm->rl->engaged(hm->rl->ctx)) {
            int32_t act = 0;
            const int rbudget = hm->search_budget > 0 ? hm->search_budget : 16;
            if (!hm->rl->decide(hm->rl->ctx, hm, stack, g, task_id, out->actions, out->n_actions, n_logits ? logits : NULL,
                                n_logits, model, chain, rbudget, step_seed, &act, err, sizeof err)) {
                OUT_ERR("%s", err);
                goto done;
            }
            note_nodes(stack, out);
            const commit_step st = commit_chosen(hm, stack, g, task_id, &act, chain, cap, &task_step, out);
            if (st == STEP_FAILED) goto done;
            if (st == STEP_REFUSED) continue;
        } else {
            free(lg_logits);
            lg_logits = NULL;
            n_lg_logits = 0;
            if (pchie_loop_guard_forcing(&hm->lg)) {
                step_seed = pchie_loop_guard_reseed(&hm->lg, step_seed);
                if (model) (void)prime_text(model, hm->lg.note, &lg_logits, &n_lg_logits, stack);
            }
            const bool use_lg = pchie_loop_guard_forcing(&hm->lg) && n_lg_logits;
            const float *step_lg = use_lg ? lg_logits : (n_logits ? logits : NULL);
            const size_t n_step_lg = use_lg ? n_lg_logits : n_logits;
            if (!pchie_mcts_reset(S, step_seed, task_id)) { OUT_ERR("out of memory"); goto done; }
            if (S->puct.n_nodes == 0) { OUT_ERR("empty tree"); goto done; }
            if (!expand_state(hm, stack, g, 0, step_lg, n_step_lg, model, chain, err, sizeof err)) { OUT_ERR("%s", err); goto done; }
            note_nodes(stack, out);
            int budget = hm->search_budget > 0 ? hm->search_budget : 16;
            budget = pchie_loop_guard_budget(&hm->lg, budget);
            for (int i = 0; i < budget; ++i) {
                if (hm->tick_budget > 0 && hm->ticks_used >= hm->tick_budget) break;
                if (hm->node_budget > 0 && (int)S->puct.n_nodes >= hm->node_budget) {
                    append_budget_exhausted(chain, out, PCHIE_BUDGET_NODES, (uint32_t)hm->node_budget, (uint32_t)S->puct.n_nodes);
                    break;
                }
                if (hm->tick_budget > 0) ++hm->ticks_used;
                bool retried = false;
                for (;;) {
                    uint8_t head_snap[32];
                    size_t head_len = 0, len_snap = 0;
                    pchie_puct_nodes_free(nodes_snap, n_nodes_snap);
                    nodes_snap = NULL;
                    n_nodes_snap = 0;
                    if (hm->freeze_check) {
                        if (!pchie_puct_nodes_copy(S->puct.nodes, S->puct.n_nodes, &nodes_snap)) { OUT_ERR("out of memory"); goto done; }
                        n_nodes_snap = S->puct.n_nodes;
                        if (chain) {
                            head_len = pchie_chain_head(chain, head_snap);
                            len_snap = pchie_chain_length(chain);
                        }
                    }
                    pchie_puct_pick_free(&p);
                    pchie_puct_pick_init(&p);
                    if (!pchie_mcts_select(S, &p, chain)) { OUT_ERR("select failed"); goto done; }
                    if (hm->freeze_check && !retried && hm->freeze_check(hm->freeze_ctx, task_id, task_step, i)) {
                        pchie_puct_nodes_free(S->puct.nodes, S->puct.n_nodes);
                        S->puct.nodes = nodes_snap;
                        S->puct.n_nodes = S->puct.cap_nodes = n_nodes_snap;
                        nodes_snap = NULL;
                        n_nodes_snap = 0;
                        if (chain) pchie_chain_restore_head(chain, head_snap, head_len, len_snap);
                        const uint64_t where[3] = {(uint64_t)task_id, (uint64_t)(int64_t)task_step, (uint64_t)(int64_t)i};
                        pchie_reroot_if_ratcheted(chain, "resume", "b1.freeze-retry", where, 3);
                        retried = true;
                        continue;
                    }
                    size_t n_path = 0;
                    free(path);
                    path = NULL;
                    if (!token_path(&S->puct, &p, out->actions, out->n_actions, &path, &n_path)) { OUT_ERR("out of memory"); goto done; }
                    pchie_maze_free(&scratch);
                    if (!pchie_maze_copy(&scratch, g)) { OUT_ERR("out of memory"); goto done; }
                    bool legal_path = true;
                    for (size_t k = out->n_actions; k < n_path; ++k)
                        if (!pchie_maze_apply(&scratch, (pchie_action)path[k])) { legal_path = false; break; }
                    const pchie_proposal_tokens prop = pchie_proposal_from(path, n_path);
                    const bool gate_pass = legal_path && pchie_pch_gate_pass(&stack->leaf.gate, prop);
                    const bool term = !legal_path || subgoal_done(&scratch, task_id) || p.terminal;
                    const double v = gate_pass ? pchie_hm_maze_value(&scratch, task_id) : 0.0;
                    (void)pchie_cpu_leaf_evaluate(&stack->leaf, prop, logits, n_logits, (uint32_t)n_path, 0.0, NULL, 0, term);
                    const uint32_t vq = to_q20(v);
                    if (term || !gate_pass) {
                        pchie_mcts_mark_terminal(S, p.leaf, vq);
                    } else {
                        if (p.leaf >= S->puct.n_nodes) { OUT_ERR("leaf oob"); goto done; }
                        char e2[160];
                        if (!expand_state(hm, stack, &scratch, p.leaf, step_lg, n_step_lg, model, chain, e2, sizeof e2))
                            pchie_mcts_mark_terminal(S, p.leaf, vq);
                    }
                    pchie_mcts_record_leaf(S, p.leaf, vq, gate_pass, pchie_reject_gate_last_token(&stack->leaf.gate), chain);
                    pchie_mcts_backup(S, &p, vq, chain);
                    if (hm->iter_done) hm->iter_done(hm->freeze_ctx, task_id, task_step, i);
                    break;
                }
                if (S->failed) { OUT_ERR("out of memory"); goto done; }
                note_nodes(stack, out);
            }
            note_nodes(stack, out);
            const commit_step st = commit_chosen(hm, stack, g, task_id, NULL, chain, cap, &task_step, out);
            if (st == STEP_FAILED) goto done;
            if (st == STEP_REFUSED) continue;
        }
        if (hm->token_budget > 0 && (int)out->n_actions >= hm->token_budget) {
            append_budget_exhausted(chain, out, PCHIE_BUDGET_TOKENS, (uint32_t)hm->token_budget, (uint32_t)out->n_actions);
            ret = true;
            goto done;
        }
        if (hm->tick_budget > 0 && hm->ticks_used >= hm->tick_budget) {
            append_budget_exhausted(chain, out, PCHIE_BUDGET_TICKS, (uint32_t)hm->tick_budget, (uint32_t)hm->ticks_used);
            ret = true;
            goto done;
        }
    }
    ret = true;
done:
    free(logits);
    free(lg_logits);
    free(path);
    pchie_puct_nodes_free(nodes_snap, n_nodes_snap);
    pchie_puct_pick_free(&p);
    pchie_maze_free(&scratch);
    return ret;
}

static void fill_world_result(pchie_headless_maze *hm, const pchie_maze *g, pchie_hash_chain *chain, pchie_maze_result *out) {
    out->tiptoe_checks = hm->tiptoe_checks;
    out->tiptoe_crossings = hm->tiptoe_crossings;
    out->tiptoe_footing_ok = hm->tiptoe_footing_ok;
    out->tiptoe_footing_fail = hm->tiptoe_footing_fail;
    if (!copy_loop_log(out, &hm->lg)) hm->oom = true;
    out->path_length = (int)out->n_actions;
    out->reached_exit = pchie_maze_at_exit(g);
    out->within_oracle = out->reached_exit && within_1_2(out->path_length, out->bfs_length);
    pchie_buf b;
    pchie_buf_init(&b);
    if (pchie_maze_canonical_bytes(g, &b) && b.len) {
        pchie_sha256(b.data, b.len, out->h_world_sha);
        out->has_h_world_sha = true;
        out->h_world_fnv = fnv_bytes((const uint8_t *)b.data, b.len);
    }
    pchie_buf_free(&b);
    if (chain) out->chain_length = pchie_chain_length(chain);
    out->ticks_used = hm->ticks_used;
    if (hm->mirror_log) {
        out->mirror_allowed = pchie_mirror_log_allowed(hm->mirror_log);
        out->mirror_refused = pchie_mirror_log_refused(hm->mirror_log);
        out->has_mirror_log_sha = pchie_mirror_log_sha256(hm->mirror_log, out->mirror_log_sha);
        out->mirror_log_fnv = pchie_mirror_log_fnv(hm->mirror_log);
    }
}

static bool run_body(pchie_headless_maze *hm, pchie_nemo_model *model, const char *world_text, pchie_hash_chain *chain,
                     pchie_maze_result *out) {
    if (hm->mem && chain) {
        uint8_t p[12 + 32];
        memcpy(p, "neml.snap.v1", 12);
        memcpy(p + 12, hm->mem->sha256, 32);
        pchie_chain_record r = {PCHIE_REC_CUSTOM, p, sizeof p};
        (void)pchie_chain_append(chain, &r, NULL);
    }
    if (hm->search_budget <= 0) { OUT_ERR("search budget"); return false; }
    pchie_pch_stack stack;
    if (!pchie_pch_stack_init(&stack, NULL)) { pchie_pch_stack_free(&stack); OUT_ERR("out of memory"); return false; }
    pchie_pch_set_goal(&stack, PCHIE_HM_MISSION);
    stack.root_seed = hm->seed;
    pchie_htn_err err;
    pchie_htn_err_init(&err);
    pchie_htn_plan_goal(&stack.planner, &hm->domain, world_text, chain, &out->plan, &err);
    bool ok = false;
    pchie_maze g;
    pchie_maze_init(&g);
    if (out->plan.n == 0) {
        OUT_ERR("%s", pchie_htn_err_empty(&err) ? "empty plan" : err.s);
        goto end;
    }
    if (!pchie_maze_copy(&g, &hm->grid)) { OUT_ERR("out of memory"); goto end; }
    out->bfs_length = pchie_oracle_shortest_length(&g);
    out->bfs_length_avoiding_pits = pchie_oracle_shortest_length_avoiding_pits(&g);
    if (out->bfs_length < 0) { OUT_ERR("unsolvable"); goto end; }
    const int cap = hm->step_budget > 0 ? hm->step_budget : (out->bfs_length * 4 < 32 ? 32 : out->bfs_length * 4);
    for (size_t t = 0; t < out->plan.n; ++t) {
        if (!drive_task(hm, &stack, &g, out->plan.v[t]->id, model, chain, cap, out)) {
            if (hm->mirror_log) fill_world_result(hm, &g, chain, out);
            if (!copy_loop_log(out, &hm->lg)) hm->oom = true;
            goto end;
        }
        if (out->budget_exhausted && ((hm->token_budget > 0 && (int)out->n_actions >= hm->token_budget) ||
                                      (hm->tick_budget > 0 && hm->ticks_used >= hm->tick_budget)))
            break;
    }
    fill_world_result(hm, &g, chain, out);
    if (!out->reached_exit) { OUT_ERR("exit not reached"); goto end; }
    if (!out->within_oracle) { OUT_ERR("path longer than 1.2 BFS"); goto end; }
    out->ok = true;
    ok = true;
end:
    pchie_maze_free(&g);
    pchie_htn_err_free(&err);
    pchie_pch_stack_free(&stack);
    return ok;
}

static bool run_inner(pchie_headless_maze *hm, pchie_nemo_model *model, const char *world_text, pchie_hash_chain *chain,
                      pchie_maze_result *out) {
    pchie_maze_result_reset(out);
    hm->ticks_used = 0;
    hm->mirror_refusals = 0;
    hm->tiptoe_checks = hm->tiptoe_crossings = hm->tiptoe_footing_ok = hm->tiptoe_footing_fail = 0;
    pchie_loop_guard_reset(&hm->lg);
    pchie_stream_auth session;
    pchie_stream_auth_init(&session, hm->stream_auth);
    pchie_tesla_wrap wrap;
    memset(&wrap, 0, sizeof wrap);
    if (hm->stream_auth.tesla) pchie_stream_auth_start_tesla(&session, hm->seed, 4096);
    const bool wrapped = hm->stream_auth.tesla && chain;
    if (wrapped) pchie_tesla_wrap_bind(&wrap, chain, &session);
    const bool ok = run_body(hm, model, world_text, chain, out);
    pchie_stream_auth_publish(&session, &out->auth); /* AuthPublish, then the wrapper unbinds, then the session ends */
    if (wrapped) pchie_tesla_wrap_unbind(&wrap);
    pchie_stream_auth_free(&session);
    return ok;
}

static void neml_write(pchie_headless_maze *hm, bool model_run, pchie_maze_result *out) {
    const pchie_neml_config *c = hm->neml_cfg ? hm->neml_cfg : pchie_neml_process_config();
    if (!hm->neml_record || !c->record || !(model_run || hm->neml_record_unit)) return;
    pchie_neml_receipt_info info;
    pchie_neml_receipt_info_init(&info);
    info.maze_key = pchie_hm_maze_key(hm);
    info.maze_seed = (uint32_t)hm->seed;
    info.maze_w = hm->grid.w;
    info.maze_h = hm->grid.h;
    info.path_kind = PCHIE_NEML_PATH_MAZE;
    info.flags = (uint8_t)((model_run ? PCHIE_NEML_FLAG_MODEL : 0) | (hm->mem ? PCHIE_NEML_FLAG_MEMORY_PRIOR : 0));
    char note[256];
    if (out->ok) snprintf(note, sizeof note, "maze ok");
    else snprintf(note, sizeof note, "maze %s", out->err);
    out->neml_receipt_id = pchie_neml_write_receipt(c, &hm->neml_trk.rec, (int)out->n_actions,
                                                    out->reached_exit || hm->neml_trk.exit_seen, note, &info,
                                                    out->neml_err, sizeof out->neml_err);
}

static bool run_common(pchie_headless_maze *hm, pchie_nemo_model *model, const char *world_text, pchie_hash_chain *chain,
                       pchie_maze_result *out) {
    pchie_neml_tracker_begin(&hm->neml_trk, &hm->grid);
    hm->mem_nudges = 0;
    hm->mem_key = hm->mem ? pchie_hm_maze_key(hm) : 0;
    const bool ok = run_inner(hm, model, world_text, chain, out);
    if (hm->mem) {
        memcpy(out->neml_snapshot_sha, hm->mem->sha256, 32);
        out->has_neml_snapshot_sha = true;
    }
    out->neml_memory_nudges = hm->mem_nudges;
    out->neml_events = hm->neml_trk.rec.n_all;
    out->neml_forks = hm->neml_trk.rec.forks;
    out->neml_dead_ends = hm->neml_trk.rec.dead_ends;
    neml_write(hm, model != NULL, out);
    return ok;
}
bool pchie_hm_run_unit(pchie_headless_maze *hm, const char *world_text, pchie_hash_chain *chain, pchie_maze_result *out) {
    return run_common(hm, NULL, world_text, chain, out);
}
bool pchie_hm_run(pchie_headless_maze *hm, pchie_nemo_model *model, const char *world_text, pchie_hash_chain *chain,
                  pchie_maze_result *out) {
    return run_common(hm, model, world_text, chain, out);
}
