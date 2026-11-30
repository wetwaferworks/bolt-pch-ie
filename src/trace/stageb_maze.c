/* Bolt PCHIE (C port) - StageBDoorMaze driver. Port of include/pchie/StageBDoorMaze.h (7227c05).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/stageb_maze.h"
#include "pchie_c/gate.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/maze_rl.h"
#include "pchie_c/ncm.h"
#include "pchie_c/pch_stack.h"
#include "pchie_c/sha256.h"
#include "pchie_c/trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OUT_ERR(r, ...) snprintf((r)->err, sizeof(r)->err, __VA_ARGS__)

static char *dup_s(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

void pchie_sb_result_init(pchie_sb_result *r) {
    memset(r, 0, sizeof *r);
    r->stalled_door = -1;
    pchie_stream_auth_result_init(&r->auth);
}
void pchie_sb_result_free(pchie_sb_result *r) {
    if (!r) return;
    free(r->actions);
    for (size_t i = 0; i < r->n_attempts; ++i) {
        free((char *)r->attempts[i].task_id);
        free((char *)r->attempts[i].proposed);
        free((char *)r->attempts[i].reason);
    }
    free(r->attempts);
    free(r->plan_ids);
    for (size_t i = 0; i < r->n_retry; ++i) {
        free((char *)r->retry_steps[i].source);
        free((char *)r->retry_steps[i].neural_top);
        free((char *)r->retry_steps[i].proposed);
        free((char *)r->retry_steps[i].reason);
    }
    free(r->retry_steps);
    for (size_t i = 0; i < r->n_loop_log; ++i) free(r->loop_log[i]);
    free(r->loop_log);
    memset(r, 0, sizeof *r);
    r->stalled_door = -1;
}

void pchie_sb_maze_init(pchie_sb_maze *m, const pchie_sb_grid *grid) {
    memset(m, 0, sizeof *m);
    m->grid = *grid;
    m->seed = grid->seed;
    pchie_loop_guard_init(&m->lg);
    m->stream_auth = pchie_stream_auth_default();
    m->search_budget = 16;
    pchie_irs_init(&m->retry_stop);
    m->trace_budget = 80;
    pchie_tabu_init(&m->tabu);
    m->neml_record = true;
    pchie_neml_tracker_init(&m->neml_trk);
}
void pchie_sb_maze_free(pchie_sb_maze *m) {
    if (!m) return;
    pchie_loop_guard_free(&m->lg);
    pchie_irs_free(&m->retry_stop);
    pchie_tabu_free(&m->tabu);
    pchie_neml_tracker_free(&m->neml_trk);
    memset(m, 0, sizeof *m);
}

bool pchie_sb_make_domain(pchie_htn_domain *d) {
    static const uint32_t mission[] = {PCHIE_SB_GO_TO_DOOR0, PCHIE_SB_ANSWER_DOOR0, PCHIE_SB_GO_TO_DOOR1,
                                       PCHIE_SB_ANSWER_DOOR1, PCHIE_SB_GO_TO_EXIT};
    static const struct { uint32_t id; const char *name; bool prim; } tasks[] = {
        {PCHIE_SB_MISSION, "StageBMission", false}, {PCHIE_SB_GO_TO_DOOR0, "GoToDoor0", true},
        {PCHIE_SB_ANSWER_DOOR0, "AnswerDoor0", true}, {PCHIE_SB_GO_TO_DOOR1, "GoToDoor1", true},
        {PCHIE_SB_ANSWER_DOOR1, "AnswerDoor1", true}, {PCHIE_SB_GO_TO_EXIT, "GoToExit", true}};
    for (size_t i = 0; i < sizeof tasks / sizeof tasks[0]; ++i) {
        pchie_htn_task_desc t = {tasks[i].id, tasks[i].name, tasks[i].prim, NULL, 0, NULL, 0};
        (void)pchie_htn_add_task(d, &t);
    }
    pchie_htn_method_desc m = {PCHIE_SB_METHOD_MISSION, "ClearSections", PCHIE_SB_MISSION, mission, 5, NULL, 0, NULL, 0, 0};
    (void)pchie_htn_add_method(d, &m);
    return d->n_tasks == 6 && d->n_methods == 1;
}

double pchie_sb_maze_value(const pchie_sb_grid *g, uint32_t task_id) {
    const int dist = pchie_sb_dist_to_subgoal(g, task_id);
    if (dist < 0) return 0.0;
    if (dist == 0) return 1.0;
    return 1.0 / (1.0 + (double)dist);
}

static uint32_t to_q20(double v) {
    if (v < 0.0) v = 0.0;
    if (v > 1.0) v = 1.0;
    return (uint32_t)(v * (double)PCHIE_PUCT_Q20);
}
static bool hash_world(const pchie_sb_grid *g, uint8_t sha[32], uint64_t *fnv) {
    pchie_buf b;
    pchie_buf_init(&b);
    if (!pchie_sb_canonical(g, &b)) {
        pchie_buf_free(&b);
        return false;
    }
    pchie_sha256(b.data, b.len, sha);
    *fnv = pchie_mirror_fnv_bytes(b.data, b.len);
    pchie_buf_free(&b);
    return true;
}
static uint64_t lg_key(const pchie_sb_grid *g) {
    return ((uint64_t)(uint32_t)g->x << 32) | ((uint64_t)(uint32_t)g->y << 2) | (pchie_sb_door_is_open(g, 0) ? 1u : 0u) |
           (pchie_sb_door_is_open(g, 1) ? 2u : 0u);
}
static const char *task_name(uint32_t id) {
    switch (id) {
        case PCHIE_SB_GO_TO_DOOR0: return "GoToDoor0";
        case PCHIE_SB_GO_TO_DOOR1: return "GoToDoor1";
        case PCHIE_SB_GO_TO_EXIT: return "GoToExit";
        default: return "StageBMission";
    }
}
static int steps_used(const pchie_sb_maze *m, const pchie_sb_result *out) {
    return (int)out->n_actions + m->attempts + m->mirror_refusals;
}

static float action_logit(const float *lg, size_t n, pchie_nemo_model *model, pchie_action a) {
    const char *word = "N";
    switch (a) {
        case PCHIE_ACT_NORTH: word = "North"; break;
        case PCHIE_ACT_SOUTH: word = "South"; break;
        case PCHIE_ACT_EAST: word = "East"; break;
        case PCHIE_ACT_WEST: word = "West"; break;
        default: break;
    }
    if (!model) return 0.0f;
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_nemo_tokenize_no_bos(model, word, &ids);
    float out = 0.0f;
    if (ids.n) {
        const int32_t id = ids.v[0];
        if (id >= 0 && (size_t)id < n) out = lg[id];
    }
    pchie_ids_free(&ids);
    return out;
}

/* Same scoring as HeadlessMaze::edges_from_actions, over the Stage B grid. *out is malloc'd. */
static bool edges_from_actions(const pchie_action *acts, size_t n, const pchie_sb_grid *st, uint32_t task_id,
                               const float *logits, size_t n_logits, pchie_nemo_model *model, float temp, uint64_t seed,
                               pchie_puct_edge **out, size_t *n_out) {
    *out = NULL;
    *n_out = 0;
    if (n == 0) return true;
    double *mvs = (double *)calloc(n, sizeof *mvs);
    unsigned char *ok = (unsigned char *)calloc(n, 1);
    int *n_same = (int *)calloc(n, sizeof *n_same);
    float *raws = (float *)calloc(n, sizeof *raws);
    float *lg = (float *)calloc(n, sizeof *lg);
    if (!mvs || !ok || !n_same || !raws || !lg) {
        free(mvs); free(ok); free(n_same); free(raws); free(lg);
        return false;
    }
    double best_mv = -1.0e300;
    for (size_t i = 0; i < n; ++i) {
        pchie_sb_grid nxt = *st;
        if (pchie_sb_apply(&nxt, acts[i])) {
            ok[i] = 1;
            mvs[i] = pchie_sb_maze_value(&nxt, task_id);
            if (mvs[i] > best_mv) best_mv = mvs[i];
        }
    }
    double min_gap = 0.0;
    bool have_gap = false;
    for (size_t i = 0; i < n; ++i) {
        if (!ok[i]) continue;
        for (size_t j = 0; j < n; ++j) {
            if (!ok[j]) continue;
            if (mvs[j] == mvs[i]) ++n_same[i];
            const double gp = mvs[i] > mvs[j] ? mvs[i] - mvs[j] : mvs[j] - mvs[i];
            if (gp > 0.0 && (!have_gap || gp < min_gap)) {
                min_gap = gp;
                have_gap = true;
            }
        }
    }
    const float mix_cap = have_gap ? (PCHIE_HM_MIX_CAP_FRAC * 16.0f * (float)min_gap) : 0.0f;
    for (size_t i = 0; i < n; ++i) {
        if (!ok[i] || n_same[i] < 2 || !(logits && model)) continue;
        raws[i] = PCHIE_HM_LOGIT_MIX * action_logit(logits, n_logits, model, acts[i]);
    }
    for (size_t i = 0; i < n; ++i) {
        float s = -1.0e9f;
        if (ok[i]) {
            float glo = 0.0f, ghi = 0.0f;
            bool any = false;
            if (n_same[i] >= 2 && logits && model) {
                for (size_t j = 0; j < n; ++j) {
                    if (!ok[j] || mvs[j] != mvs[i]) continue;
                    if (!any || raws[j] < glo) glo = raws[j];
                    if (!any || raws[j] > ghi) ghi = raws[j];
                    any = true;
                }
            }
            const float alog = (logits && model) ? action_logit(logits, n_logits, model, acts[i]) : 0.0f;
            s = pchie_hm_mixed_prior_score(mvs[i], best_mv, alog, n_same[i], mix_cap, glo, ghi);
        }
        lg[i] = s;
    }
    if (!(temp > 0.0f)) temp = 1.0f;
    pchie_puct_edge *raw = (pchie_puct_edge *)calloc(n, sizeof *raw);
    if (!raw) {
        free(mvs); free(ok); free(n_same); free(raws); free(lg);
        return false;
    }
    const size_t nr = pchie_puct_priors_from_logits(lg, n, (int)n, temp, seed, raw);
    size_t ne = 0;
    for (size_t i = 0; i < nr; ++i) {
        if (raw[i].token < 0 || (size_t)raw[i].token >= n) continue;
        raw[ne] = raw[i];
        raw[ne].token = (int32_t)acts[(size_t)raw[i].token];
        ne++;
    }
    /* sort by token ascending */
    for (size_t i = 1; i < ne; ++i) {
        pchie_puct_edge e = raw[i];
        size_t j = i;
        while (j > 0 && raw[j - 1].token > e.token) {
            raw[j] = raw[j - 1];
            j--;
        }
        raw[j] = e;
    }
    *out = raw;
    *n_out = ne;
    free(mvs); free(ok); free(n_same); free(raws); free(lg);
    return true;
}

static int32_t pick_root_action(const pchie_puct_search *S, const pchie_sb_grid *g, uint32_t task_id) {
    if (!S->n_nodes || !S->nodes[0].n_edges) return 0;
    const pchie_puct_edge *edges = S->nodes[0].edges;
    const size_t ne = S->nodes[0].n_edges;
    int best = -1;
    uint32_t best_n = 0;
    int64_t best_q = 0;
    double best_v = -1.0;
    int32_t best_tok = 0;
    for (size_t i = 0; i < ne; ++i) {
        const pchie_puct_edge *e = &edges[i];
        uint32_t vn = 0;
        int64_t q = 0;
        if (e->child != PCHIE_PUCT_NONE && e->child < S->n_nodes) {
            const pchie_puct_node *c = &S->nodes[e->child];
            vn = c->n;
            q = c->n ? (c->w / (int64_t)c->n) : 0;
        }
        pchie_sb_grid nxt = *g;
        const double v = pchie_sb_apply(&nxt, (pchie_action)e->token) ? pchie_sb_maze_value(&nxt, task_id) : -1.0;
        const uint32_t lead = vn > best_n ? vn - best_n : best_n - vn;
        const bool visit_tie = lead <= 1u;
        const bool better = best < 0 || (!visit_tie && vn > best_n) ||
                            (visit_tie && (q > best_q || (q == best_q && (v > best_v || (v == best_v && e->token < best_tok)))));
        if (better) {
            best = (int)i;
            best_n = vn;
            best_q = q;
            best_v = v;
            best_tok = e->token;
        }
    }
    return best < 0 ? 0 : edges[(size_t)best].token;
}

static bool prime_text(pchie_nemo_model *model, const char *text, float **logits, size_t *n_logits, pchie_pch_stack *stack) {
    free(*logits);
    *logits = NULL;
    *n_logits = 0;
    if (!model) return true;
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_nemo_tokenize(model, text, &ids);
    if (ids.n == 0) {
        pchie_ids_free(&ids);
        return true;
    }
    pchie_g4_branch br = pchie_g4_new_branch();
    pchie_err e;
    memset(&e, 0, sizeof e);
    for (size_t i = 0; i < ids.n; ++i) (void)pchie_nemo_forward(model, &br, ids.v[i], &e);
    pchie_ids_free(&ids);
    if (model->n_logits) {
        *logits = (float *)malloc(model->n_logits * sizeof **logits);
        if (*logits) {
            memcpy(*logits, model->logits, model->n_logits * sizeof **logits);
            *n_logits = model->n_logits;
        }
    }
    (void)pchie_ncm_gen_propose_from_logits(&stack->ncm, *logits, *n_logits, 8);
    (void)pchie_nemo_release(model, &br, &e);
    return *n_logits != 0;
}
static bool prime_logits(pchie_nemo_model *model, uint32_t task_id, float **logits, size_t *n_logits, pchie_pch_stack *stack,
                         pchie_sb_result *out) {
    if (!model) {
        free(*logits);
        *logits = NULL;
        *n_logits = 0;
        return true;
    }
    pchie_ids probe;
    pchie_ids_init(&probe);
    pchie_nemo_tokenize(model, task_name(task_id), &probe);
    const bool empty = probe.n == 0;
    pchie_ids_free(&probe);
    if (empty) {
        free(*logits);
        *logits = NULL;
        *n_logits = 0;
        return true;
    }
    if (!prime_text(model, task_name(task_id), logits, n_logits, stack)) {
        OUT_ERR(out, "no primitive logits");
        return false;
    }
    return true;
}

typedef struct { const pchie_sb_grid *st; } lg_ctx;
static bool lg_next_key(void *ctx, int action, uint64_t *key) {
    const lg_ctx *c = ctx;
    pchie_sb_grid n = *c->st;
    if (!pchie_sb_apply(&n, (pchie_action)action)) return false;
    *key = lg_key(&n);
    return true;
}
static bool expand_state(pchie_sb_maze *m, pchie_pch_stack *stack, const pchie_sb_grid *st, uint32_t node,
                         const float *logits, size_t n_logits, pchie_nemo_model *model, char *err, size_t err_cap) {
    if (node >= stack->search.puct.n_nodes) {
        snprintf(err, err_cap, "expand node oob");
        return false;
    }
    pchie_action legal[4];
    size_t nl = pchie_sb_legal_actions(st, legal);
    int in[4], keep[4];
    for (size_t i = 0; i < nl; ++i) in[i] = (int)legal[i];
    if (node == 0) {
        lg_ctx c = {st};
        nl = pchie_loop_guard_root_filter(&m->lg, in, nl, lg_next_key, &c, keep);
        for (size_t i = 0; i < nl; ++i) legal[i] = (pchie_action)keep[i];
    }
    if (nl == 0) {
        snprintf(err, err_cap, "no legal actions");
        return false;
    }
    float temp = stack->search.puct.cfg.prior_temp;
    if (!(temp > 0.0f)) temp = 1.0f;
    const uint64_t seed = stack->search.puct.nodes[node].seed;
    pchie_puct_edge *edges = NULL;
    size_t ne = 0;
    if (!edges_from_actions(legal, nl, st, stack->search.task_id, logits, n_logits, model, temp, seed, &edges, &ne)) {
        snprintf(err, err_cap, "no expansion edges");
        return false;
    }
    if (ne == 0) {
        free(edges);
        snprintf(err, err_cap, "no expansion edges");
        return false;
    }
    pchie_mcts_expand(&stack->search, node, edges, ne, NULL);
    free(edges);
    return true;
}

static bool token_path(const pchie_puct_search *S, const pchie_puct_pick *p, const int32_t *prefix, size_t n_prefix,
                       int32_t **out, size_t *n_out) {
    size_t n = n_prefix;
    if (p->path_len > 1) n += p->path_len - 1;
    int32_t *toks = (int32_t *)malloc((n ? n : 1) * sizeof *toks);
    if (!toks) return false;
    if (n_prefix) memcpy(toks, prefix, n_prefix * sizeof *toks);
    size_t w = n_prefix;
    for (size_t i = 1; i < p->path_len; ++i) {
        const uint32_t id = p->path[i];
        if (id >= S->n_nodes) break;
        const pchie_puct_node *nd = &S->nodes[id];
        if (nd->parent >= S->n_nodes) break;
        const pchie_puct_node *par = &S->nodes[nd->parent];
        if (nd->edge_in >= par->n_edges) break;
        toks[w++] = par->edges[nd->edge_in].token;
    }
    *out = toks;
    *n_out = w;
    return true;
}

static bool push_i32(int32_t **v, size_t *n, size_t *cap, int32_t x) {
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 16;
        int32_t *p = (int32_t *)realloc(*v, nc * sizeof *p);
        if (!p) return false;
        *v = p;
        *cap = nc;
    }
    (*v)[(*n)++] = x;
    return true;
}
static bool push_attempt(pchie_sb_result *out, const pchie_sb_attempt *a) {
    if (out->n_attempts == out->cap_attempts) {
        size_t nc = out->cap_attempts ? out->cap_attempts * 2 : 8;
        pchie_sb_attempt *p = (pchie_sb_attempt *)realloc(out->attempts, nc * sizeof *p);
        if (!p) return false;
        out->attempts = p;
        out->cap_attempts = nc;
    }
    pchie_sb_attempt c = *a;
    c.task_id = dup_s(a->task_id);
    c.proposed = dup_s(a->proposed);
    c.reason = dup_s(a->reason);
    if (!c.task_id || !c.proposed || !c.reason) {
        free((char *)c.task_id);
        free((char *)c.proposed);
        free((char *)c.reason);
        return false;
    }
    out->attempts[out->n_attempts++] = c;
    return true;
}

static int sb_neml_x(const void *g) { return ((const pchie_sb_grid *)g)->x; }
static int sb_neml_y(const void *g) { return ((const pchie_sb_grid *)g)->y; }
static bool sb_neml_at_exit(const void *g) { return pchie_sb_at_exit(g); }
static int sb_neml_open_moves(const void *g) {
    pchie_action a[4];
    const size_t n = pchie_sb_legal_actions(g, a);
    int k = 0;
    for (size_t i = 0; i < n; ++i)
        if (pchie_neml_dir_of_action((int32_t)a[i]) != PCHIE_NEML_DIR_NONE) ++k;
    return k;
}
static const pchie_neml_grid_ops k_sb_ops = {sb_neml_x, sb_neml_y, sb_neml_at_exit, sb_neml_open_moves};
static bool sb_neml_special(const void *g) {
    const pchie_sb_grid *c = g;
    for (int k = 0; k < PCHIE_SB_DOORS; ++k)
        if (pchie_sb_adjacent_to_door(c, k)) return true;
    return false;
}

static bool commit_nav(pchie_sb_maze *m, pchie_pch_stack *stack, pchie_sb_grid *g, int32_t act, pchie_sb_result *out) {
    const pchie_sb_grid neml_pre = *g;
    int32_t neml_top = -1;
    int neml_moves = 0;
    if (stack->search.puct.n_nodes) {
        const pchie_puct_node *rn = &stack->search.puct.nodes[0];
        neml_top = pchie_neml_top_prior_token(rn->edges, rn->n_edges);
        for (size_t i = 0; i < rn->n_edges; ++i)
            if (pchie_neml_dir_of_action(rn->edges[i].token) != PCHIE_NEML_DIR_NONE) ++neml_moves;
    }
    if (m->mirror_log) {
        pchie_mirror_fork fork;
        memset(&fork, 0, sizeof fork);
        if (!hash_world(g, fork.pre_sha, &fork.pre_fnv)) {
            OUT_ERR(out, "illegal commit");
            return false;
        }
        fork.pre_sha_set = true;
        fork.action = act;
        pchie_sb_grid copy = *g;
        if (!pchie_sb_apply(&copy, (pchie_action)act)) {
            (void)pchie_mirror_log_append(m->mirror_log, &fork);
            OUT_ERR(out, "illegal commit");
            return false;
        }
        if (!hash_world(&copy, fork.pred_sha, &fork.pred_fnv)) {
            OUT_ERR(out, "illegal commit");
            return false;
        }
        fork.pred_sha_set = true;
        fork.allowed = true;
        fork.rule_fired[0] = 0;
        int32_t *committed = NULL;
        size_t nc = 0;
        (void)pchie_mcts_commit(&stack->search, NULL, &committed, &nc);
        free(committed);
        if (!pchie_sb_apply(g, (pchie_action)act)) {
            OUT_ERR(out, "illegal commit");
            return false;
        }
        if (!hash_world(g, fork.real_post_sha, &fork.real_post_fnv)) {
            OUT_ERR(out, "illegal commit");
            return false;
        }
        fork.real_post_sha_set = true;
        (void)pchie_mirror_log_append(m->mirror_log, &fork);
    } else {
        int32_t *committed = NULL;
        size_t nc = 0;
        (void)pchie_mcts_commit(&stack->search, NULL, &committed, &nc);
        free(committed);
        if (!pchie_sb_apply(g, (pchie_action)act)) {
            OUT_ERR(out, "illegal commit");
            return false;
        }
    }
    if (!push_i32(&out->actions, &out->n_actions, &out->cap_actions, act)) return false;
    pchie_neml_tracker_step_g(&m->neml_trk, &neml_pre, act, g, neml_top, neml_moves, (int)out->n_actions - 1,
                              sb_neml_special, &k_sb_ops);
    return true;
}

/* MazeTraits<StageBDoorGrid> (see HeadlessMaze::rl_traits). Official runners never set rl. */
static bool sb_copy(void *ctx, void *dst, const void *src) {
    (void)ctx;
    *(pchie_sb_grid *)dst = *(const pchie_sb_grid *)src;
    return true;
}
static size_t sb_legal(void *ctx, const void *g, int32_t out[8]) {
    (void)ctx;
    pchie_action a[4];
    const size_t n = pchie_sb_legal_actions(g, a);
    for (size_t i = 0; i < n; ++i) out[i] = (int32_t)a[i];
    return n;
}
static bool sb_apply(void *ctx, void *g, int32_t a) { (void)ctx; return pchie_sb_apply(g, (pchie_action)a); }
static bool sb_goal(void *ctx, const void *g, uint32_t k) { (void)ctx; return pchie_sb_goal_reached(g, k); }
static double sb_oracle(void *ctx, const void *g, uint32_t k) { (void)ctx; return pchie_sb_maze_value(g, k); }
static bool sb_edges(void *ctx, const int32_t *acts, size_t n, const void *g, uint32_t task, const float *logits, size_t n_logits,
                     pchie_nemo_model *model, float temp, uint64_t seed, pchie_puct_edge **out, size_t *n_out) {
    (void)ctx;
    pchie_action *a = n ? (pchie_action *)malloc(n * sizeof *a) : NULL;
    if (n && !a) return false;
    for (size_t i = 0; i < n; ++i) a[i] = (pchie_action)acts[i];
    const bool ok = edges_from_actions(a, n, g, task, logits, n_logits, model, temp, seed, out, n_out);
    free(a);
    return ok;
}
static int32_t sb_pick(void *ctx, const pchie_puct_search *S, const void *g, uint32_t k) {
    (void)ctx;
    return pick_root_action(S, g, k);
}
static bool sb_obs(void *ctx, const void *gv, uint32_t task_id, pchie_buf *o) {
    (void)ctx;
    const pchie_sb_grid *g = gv;
    int target = -1;
    const char *tn = "Exit";
    if (task_id == PCHIE_SB_GO_TO_DOOR0) { target = 0; tn = "Door0"; }
    if (task_id == PCHIE_SB_GO_TO_DOOR1) { target = 1; tn = "Door1"; }
    int tx = -1, ty = -1;
    for (int y = 0; y < g->h && tx < 0; ++y)
        for (int x = 0; x < g->w && tx < 0; ++x)
            if (target < 0 ? pchie_sb_cell_at(g, x, y) == PCHIE_SB_EXIT : pchie_sb_door_at(g, x, y) == target) {
                tx = x;
                ty = y;
            }
    o->len = 0;
    bool ok = pchie_buf_printf(o, "At x=%d y=%d. Target %s at x=%d y=%d%s.\nView (# wall . floor D closed door E exit @ you):\n",
                               g->x, g->y, tn, tx, ty, target >= 0 ? " (stand next to it)" : "");
    for (int dy = -2; ok && dy <= 2; ++dy) {
        char row[6];
        for (int dx = -2; dx <= 2; ++dx) {
            const int x = g->x + dx, y = g->y + dy;
            char c = '#';
            if (dx == 0 && dy == 0) c = '@';
            else switch (pchie_sb_cell_at(g, x, y)) {
                case PCHIE_SB_FLOOR:
                case PCHIE_SB_START: c = '.'; break;
                case PCHIE_SB_WALL: c = '#'; break;
                case PCHIE_SB_DOOR: c = pchie_sb_door_is_open(g, pchie_sb_door_at(g, x, y)) ? '.' : 'D'; break;
                case PCHIE_SB_EXIT: c = 'E'; break;
            }
            row[dx + 2] = c;
        }
        row[5] = 0;
        ok = pchie_buf_printf(o, "%s\n", row);
    }
    return ok;
}
static bool sb_key(void *ctx, const void *g, uint64_t *key) { (void)ctx; *key = lg_key(g); return true; }
static pchie_maze_traits sb_rl_traits(void) {
    const pchie_maze_traits t = {sizeof(pchie_sb_grid), sb_copy, NULL, sb_legal, sb_apply, sb_goal, sb_oracle, sb_edges,
                                 sb_pick, sb_obs, sb_key, NULL, NULL, NULL};
    return t;
}

static bool drive_nav(pchie_sb_maze *m, pchie_pch_stack *stack, pchie_sb_grid *g, uint32_t task_id, pchie_nemo_model *model,
                      int cap, pchie_sb_result *out) {
    float *logits = NULL, *lg_logits = NULL;
    size_t n_logits = 0, n_lg = 0;
    bool ret = false;
    char err[160] = "";
    if (!prime_logits(model, task_id, &logits, &n_logits, stack, out)) goto done;
    pchie_puct_pick p;
    pchie_puct_pick_init(&p);
    while (!pchie_sb_goal_reached(g, task_id)) {
        if (steps_used(m, out) >= cap) {
            OUT_ERR(out, "step budget");
            goto done;
        }
        uint64_t step_seed = pchie_splitmix64(m->seed ^ ((uint64_t)task_id << 32) ^ (uint64_t)out->n_actions);
        if (m->rl && pchie_maze_rl_engaged(m->rl)) {
            int32_t act = 0;
            const int rbudget = m->search_budget > 0 ? m->search_budget : 16;
            m->rl->loop_guard = &m->lg;
            const pchie_maze_traits tr = sb_rl_traits();
            if (!pchie_maze_rl_decide(m->rl, stack, g, task_id, out->actions, out->n_actions,
                                      n_logits ? logits : NULL, n_logits, model, NULL, rbudget, step_seed, &tr, &act,
                                      err, sizeof err)) {
                OUT_ERR(out, "%s", err);
                goto done;
            }
            if (!commit_nav(m, stack, g, act, out)) goto done;
            pchie_loop_guard_after_commit(&m->lg, lg_key(g), out->n_actions, g->x, g->y, task_name(task_id));
            continue;
        }
        if (pchie_loop_guard_forcing(&m->lg)) {
            step_seed = pchie_loop_guard_reseed(&m->lg, step_seed);
            (void)prime_text(model, m->lg.note, &lg_logits, &n_lg, stack);
        }
        const float *step_lg = NULL;
        size_t step_n = 0;
        if (pchie_loop_guard_forcing(&m->lg) && n_lg) {
            step_lg = lg_logits;
            step_n = n_lg;
        } else if (n_logits) {
            step_lg = logits;
            step_n = n_logits;
        }
        if (!pchie_mcts_reset(&stack->search, step_seed, task_id)) {
            OUT_ERR(out, "empty tree");
            goto done;
        }
        if (stack->search.puct.n_nodes == 0) {
            OUT_ERR(out, "empty tree");
            goto done;
        }
        if (!expand_state(m, stack, g, 0, step_lg, step_n, model, err, sizeof err)) {
            OUT_ERR(out, "%s", err);
            goto done;
        }
        const int budget = pchie_loop_guard_budget(&m->lg, m->search_budget > 0 ? m->search_budget : 16);
        for (int i = 0; i < budget; ++i) {
            pchie_puct_pick_free(&p);
            pchie_puct_pick_init(&p);
            if (!pchie_mcts_select(&stack->search, &p, NULL)) {
                OUT_ERR(out, "select failed");
                goto done;
            }
            int32_t *path = NULL;
            size_t np = 0;
            if (!token_path(&stack->search.puct, &p, out->actions, out->n_actions, &path, &np)) {
                OUT_ERR(out, "out of memory");
                goto done;
            }
            pchie_sb_grid scratch = *g;
            bool legal_path = true;
            for (size_t k = out->n_actions; k < np; ++k) {
                if (!pchie_sb_apply(&scratch, (pchie_action)path[k])) {
                    legal_path = false;
                    break;
                }
            }
            const bool gate_pass = legal_path && pchie_pch_gate_pass(&stack->leaf.gate, pchie_proposal_from(path, np));
            const bool term = !legal_path || pchie_sb_goal_reached(&scratch, task_id) || p.terminal;
            const double v = gate_pass ? pchie_sb_maze_value(&scratch, task_id) : 0.0;
            (void)pchie_cpu_leaf_evaluate(&stack->leaf, pchie_proposal_from(path, np), logits, n_logits, (uint32_t)np, 0.0,
                                          NULL, 0, term);
            const uint32_t vq = to_q20(v);
            free(path);
            if (term || !gate_pass) {
                pchie_mcts_mark_terminal(&stack->search, p.leaf, vq);
            } else {
                if (p.leaf >= stack->search.puct.n_nodes) {
                    OUT_ERR(out, "leaf oob");
                    goto done;
                }
                if (!expand_state(m, stack, &scratch, p.leaf, logits, n_logits, model, err, sizeof err))
                    pchie_mcts_mark_terminal(&stack->search, p.leaf, vq);
            }
            pchie_mcts_record_leaf(&stack->search, p.leaf, vq, gate_pass, pchie_reject_gate_last_token(&stack->leaf.gate),
                                   NULL);
            pchie_mcts_backup(&stack->search, &p, vq, NULL);
        }
        const pchie_puct_search *nodes = &stack->search.puct;
        if (!nodes->n_nodes || !nodes->nodes[0].expanded || !nodes->nodes[0].n_edges) {
            OUT_ERR(out, "empty commit");
            goto done;
        }
        const int32_t act = pick_root_action(&stack->search.puct, g, task_id);
        if (!commit_nav(m, stack, g, act, out)) goto done;
        pchie_loop_guard_after_commit(&m->lg, lg_key(g), out->n_actions, g->x, g->y, task_name(task_id));
    }
    ret = true;
done:
    free(logits);
    free(lg_logits);
    pchie_puct_pick_free(&p);
    return ret;
}

static char *attempt_key(const pchie_sb_attempt *a) {
    char buf[256];
    snprintf(buf, sizeof buf, "%d|%s|%s|%c|%s", a->door, a->task_id ? a->task_id : "", a->proposed ? a->proposed : "",
             a->gate_pass ? '1' : '0', a->reason ? a->reason : "");
    return dup_s(buf);
}

static bool drive_door(pchie_sb_maze *m, pchie_sb_grid *g, int door, pchie_nemo_model *model,
                       pchie_sb_unit_proposer proposer, void *ctx, int cap, pchie_sb_result *out) {
    pchie_irs_reset(&m->retry_stop);
    while (!pchie_sb_door_is_open(g, door)) {
        if (steps_used(m, out) >= cap) {
            OUT_ERR(out, "step budget");
            out->stalled_door = door;
            return false;
        }
        pchie_sb_attempt a;
        memset(&a, 0, sizeof a);
        if (model) {
            const char *err = NULL;
            if (!pchie_sb_attempt_model(model, g, door, &a, &err)) {
                OUT_ERR(out, "%s", err && err[0] ? err : "door attempt failed");
                return false;
            }
        } else {
            pchie_trace_l1_task t;
            memset(&t, 0, sizeof t);
            if (!pchie_sb_task_for_door(door, &t)) {
                OUT_ERR(out, "bad door");
                return false;
            }
            const char *comp = proposer ? proposer(ctx, door, &t) : NULL;
            a = pchie_sb_resolve(g, door, &t, comp, true);
        }
        m->attempts++;
        out->attempts_per_door[door]++;
        if (!push_attempt(out, &a)) {
            OUT_ERR(out, "out of memory");
            return false;
        }
        if (!a.opened) {
            char *key = attempt_key(&a);
            const bool stop = key && pchie_irs_observe(&m->retry_stop, key);
            free(key);
            if (stop) {
                OUT_ERR(out, "identical retries (identical-retry stop)");
                out->stalled_door = door;
                out->early_stopped = true;
                return false;
            }
        }
    }
    return true;
}

static bool push_retry_step(pchie_sb_result *out, const pchie_sb_retry_step *st) {
    if (out->n_retry == out->cap_retry) {
        size_t nc = out->cap_retry ? out->cap_retry * 2 : 8;
        pchie_sb_retry_step *p = (pchie_sb_retry_step *)realloc(out->retry_steps, nc * sizeof *p);
        if (!p) return false;
        out->retry_steps = p;
        out->cap_retry = nc;
    }
    pchie_sb_retry_step c = *st;
    c.source = dup_s(st->source);
    c.neural_top = dup_s(st->neural_top);
    c.proposed = dup_s(st->proposed);
    c.reason = dup_s(st->reason);
    if (!c.source || !c.neural_top || !c.proposed || !c.reason) {
        free((char *)c.source);
        free((char *)c.neural_top);
        free((char *)c.proposed);
        free((char *)c.reason);
        return false;
    }
    out->retry_steps[out->n_retry++] = c;
    return true;
}

static bool drive_door_retry(pchie_sb_maze *m, pchie_sb_grid *g, int door, pchie_nemo_model *model,
                             pchie_sb_unit_proposer proposer, void *ctx, int cap, pchie_sb_result *out) {
    pchie_trace_l1_task t;
    memset(&t, 0, sizeof t);
    if (!pchie_sb_task_for_door(door, &t)) {
        OUT_ERR(out, "bad door");
        return false;
    }
    pchie_retry_harness h;
    pchie_rh_init(&h);
    pchie_failure_trace trace;
    pchie_ftrace_init(&trace);
    int n_failed = 0;
    const char *err = NULL;
    if (model && !pchie_rh_prime(&h, model, &t, &err)) {
        pchie_rh_free(&h, model);
        pchie_ftrace_free(&trace);
        OUT_ERR(out, "%s", err && err[0] ? err : "door prime failed");
        return false;
    }
    bool ok = true;
    while (!pchie_sb_door_is_open(g, door)) {
        if (steps_used(m, out) >= cap) {
            OUT_ERR(out, "step budget");
            out->stalled_door = door;
            ok = false;
            break;
        }
        uint8_t wsha[32];
        uint64_t w = 0;
        hash_world(g, wsha, &w);
        typedef struct {
            const char *name;
            int32_t *path;
            size_t n_path;
        } cand;
        cand cands[8];
        size_t n_cands = 0;
        pchie_sb_retry_step st = pchie_sb_retry_step_init();
        st.door = door;
        st.world_fnv = w;
        pchie_retry_candidate ranked[2];
        memset(ranked, 0, sizeof ranked);
        size_t n_ranked = 0;
        pchie_ids ids;
        pchie_ids_init(&ids);
        if (model) {
            (void)pchie_ftrace_ids(&trace, (size_t)m->trace_budget, &ids);
            st.trace_tokens = (int)ids.n;
            if (!pchie_rh_rank(&h, model, ids.v, ids.n, ranked, &n_ranked, &err)) {
                OUT_ERR(out, "%s", err && err[0] ? err : "rank failed");
                pchie_ids_free(&ids);
                ok = false;
                break;
            }
            for (size_t i = 0; i < n_ranked && n_cands < 8; ++i) {
                cands[n_cands].name = ranked[i].name;
                cands[n_cands].path = ranked[i].path.v;
                cands[n_cands].n_path = ranked[i].path.n;
                n_cands++;
            }
            st.trace_blocks = (int)pchie_ftrace_blocks_fitting(&trace, (size_t)m->trace_budget);
        } else if (m->ranker) {
            const char *names[4] = {NULL, NULL, NULL, NULL};
            int n = m->ranker(ctx, door, &t, n_failed, names, 4);
            if (n > 4) n = 4;
            for (int i = 0; i < n && n_cands < 8; ++i)
                if (names[i] && names[i][0]) {
                    cands[n_cands].name = names[i];
                    cands[n_cands].path = NULL;
                    cands[n_cands].n_path = 0;
                    n_cands++;
                }
            st.trace_blocks = n_failed;
        } else if (proposer) {
            const char *p = proposer(ctx, door, &t);
            if (p && p[0]) {
                cands[0].name = p;
                cands[0].path = NULL;
                cands[0].n_path = 0;
                n_cands = 1;
            }
            st.trace_blocks = n_failed;
        }
        const char *pick = NULL;
        const int32_t *path = NULL;
        size_t n_path = 0;
        if (n_cands == 0) {
            st.noop = true;
            out->noop_recoveries++;
        } else {
            st.neural_top = cands[0].name;
        }
        for (size_t i = 0; i < n_cands; ++i) {
            if (pchie_tabu_contains(&m->tabu, w, door, cands[i].name)) {
                out->tabu_masks++;
                if (i == 0) st.m7_trigger = true;
                continue;
            }
            pick = cands[i].name;
            path = cands[i].path;
            n_path = cands[i].n_path;
            st.source = i == 0 ? (n_failed ? "injected" : "neural") : "tabu_next";
            break;
        }
        if (!pick) {
            static const char *catalog[2] = {PCHIE_DIVIDOR_NAME, PCHIE_MULTIPLEXOR_NAME};
            for (int i = 0; i < 2; ++i)
                if (!pchie_tabu_contains(&m->tabu, w, door, catalog[i])) {
                    pick = catalog[i];
                    break;
                }
            if (pick) {
                out->symbolic_fallbacks++;
                st.source = "symbolic";
                if (model) {
                    /* tokenize_no_bos into a temporary; path used only for the gate */
                }
            }
        }
        pchie_ids sym;
        pchie_ids_init(&sym);
        if (!pick) {
            out->exhausted_rounds++;
            pchie_tabu_clear_for(&m->tabu, w, door);
            st.source = "exhausted";
            (void)push_retry_step(out, &st);
            pchie_ids_free(&ids);
            for (size_t i = 0; i < n_ranked; ++i) pchie_ids_free(&ranked[i].path);
            pchie_ids_free(&sym);
            continue;
        }
        if (model && !path && st.source && strcmp(st.source, "symbolic") == 0) {
            pchie_nemo_tokenize_no_bos(model, pick, &sym);
            path = sym.v;
            n_path = sym.n;
        }
        bool gate_pass = true;
        if (model) {
            pchie_reject_gate gate;
            pchie_reject_gate_init_default(&gate);
            gate_pass = pchie_pch_gate_pass(&gate, pchie_proposal_from(path, n_path));
            pchie_reject_gate_free(&gate);
        }
        const pchie_sb_attempt a = pchie_sb_resolve(g, door, &t, pick, gate_pass);
        m->attempts++;
        out->attempts_per_door[door]++;
        if (!push_attempt(out, &a)) {
            OUT_ERR(out, "out of memory");
            ok = false;
            pchie_ids_free(&ids);
            pchie_ids_free(&sym);
            for (size_t i = 0; i < n_ranked; ++i) pchie_ids_free(&ranked[i].path);
            break;
        }
        st.attempt = out->attempts_per_door[door];
        st.proposed = a.proposed;
        st.opened = a.opened;
        st.reason = a.reason;
        (void)push_retry_step(out, &st);
        if (!a.opened) {
            uint8_t sha2[32];
            uint64_t w2 = 0;
            hash_world(g, sha2, &w2);
            (void)pchie_tabu_add(&m->tabu, w2, door, pick);
            if (model)
                (void)pchie_ftrace_add_failure(&trace, model, st.attempt, a.proposed, a.reason, a.grade.observed, w2 != w);
            out->injections++;
            n_failed++;
        }
        pchie_ids_free(&ids);
        pchie_ids_free(&sym);
        for (size_t i = 0; i < n_ranked; ++i) pchie_ids_free(&ranked[i].path);
        n_ranked = 0;
    }
    pchie_rh_free(&h, model);
    pchie_ftrace_free(&trace);
    return ok;
}

static bool fill(pchie_sb_maze *m, const pchie_sb_grid *g, pchie_sb_result *out) {
    out->loop_triggers = m->lg.triggers;
    for (size_t i = 0; i < m->lg.n_log; ++i) {
        if (out->n_loop_log == out->cap_loop_log) {
            size_t nc = out->cap_loop_log ? out->cap_loop_log * 2 : 4;
            char **p = (char **)realloc(out->loop_log, nc * sizeof *p);
            if (!p) return false;
            out->loop_log = p;
            out->cap_loop_log = nc;
        }
        out->loop_log[out->n_loop_log] = dup_s(m->lg.log[i]);
        if (!out->loop_log[out->n_loop_log]) return false;
        out->n_loop_log++;
    }
    out->path_length = (int)out->n_actions;
    out->reached_exit = pchie_sb_at_exit(g);
    out->win = out->reached_exit;
    for (int k = 0; k < PCHIE_SB_DOORS; ++k) out->door_open[k] = pchie_sb_door_is_open(g, k);
    out->steps_used = steps_used(m, out);
    if (hash_world(g, out->h_world_sha, &out->h_world_fnv)) out->has_h_world = true;
    if (m->mirror_log) {
        out->mirror_allowed = pchie_mirror_log_allowed(m->mirror_log);
        out->mirror_refused = pchie_mirror_log_refused(m->mirror_log);
        if (pchie_mirror_log_sha256(m->mirror_log, out->mirror_log_sha)) out->has_mirror_log = true;
        out->mirror_log_fnv = pchie_mirror_log_fnv(m->mirror_log);
    }
    return true;
}

static bool run_inner(pchie_sb_maze *m, pchie_nemo_model *model, pchie_sb_unit_proposer proposer, void *ctx,
                      pchie_sb_result *out) {
    pchie_sb_result_free(out);
    pchie_sb_result_init(out);
    pchie_loop_guard_reset(&m->lg);
    pchie_stream_auth session;
    pchie_stream_auth_init(&session, m->stream_auth);
    if (m->stream_auth.tesla) pchie_stream_auth_start_tesla(&session, m->seed, 4096);
    m->attempts = 0;
    m->mirror_refusals = 0;
    pchie_tabu_clear(&m->tabu);
    bool ok = false;
    pchie_pch_stack stack;
    memset(&stack, 0, sizeof stack);
    pchie_htn_domain domain;
    pchie_htn_domain_init(&domain);
    pchie_htn_err err;
    pchie_htn_err_init(&err);
    pchie_htn_plan plan;
    memset(&plan, 0, sizeof plan);
    if (m->search_budget <= 0) {
        OUT_ERR(out, "search budget");
        goto done;
    }
    if (!pchie_pch_stack_init(&stack, NULL)) {
        OUT_ERR(out, "out of memory");
        goto done;
    }
    pchie_pch_set_goal(&stack, PCHIE_SB_MISSION);
    stack.root_seed = m->seed;
    if (!pchie_sb_make_domain(&domain)) {
        OUT_ERR(out, "empty plan");
        goto done;
    }
    pchie_htn_plan_goal(&stack.planner, &domain, "", NULL, &plan, &err);
    if (plan.n == 0) {
        OUT_ERR(out, "%s", pchie_htn_err_empty(&err) ? "empty plan" : err.s);
        goto done;
    }
    out->plan_ids = (uint32_t *)malloc(plan.n * sizeof *out->plan_ids);
    if (!out->plan_ids) {
        OUT_ERR(out, "out of memory");
        goto done;
    }
    out->n_plan = plan.n;
    for (size_t i = 0; i < plan.n; ++i) out->plan_ids[i] = plan.v[i]->id;
    pchie_sb_grid g = m->grid;
    const int moves = pchie_sb_shortest_length_all_open(&g);
    if (moves < 0) {
        OUT_ERR(out, "unsolvable");
        goto done;
    }
    out->bfs_length = moves + PCHIE_SB_DOORS;
    const int cap = m->step_budget > 0 ? m->step_budget : (out->bfs_length * 4 < 32 ? 32 : out->bfs_length * 4);
    out->cap = cap;
    for (size_t i = 0; i < plan.n; ++i) {
        const uint32_t id = plan.v[i]->id;
        bool step_ok = true;
        if (id == PCHIE_SB_ANSWER_DOOR0)
            step_ok = m->retry_on ? drive_door_retry(m, &g, 0, model, proposer, ctx, cap, out)
                                  : drive_door(m, &g, 0, model, proposer, ctx, cap, out);
        else if (id == PCHIE_SB_ANSWER_DOOR1)
            step_ok = m->retry_on ? drive_door_retry(m, &g, 1, model, proposer, ctx, cap, out)
                                  : drive_door(m, &g, 1, model, proposer, ctx, cap, out);
        else
            step_ok = drive_nav(m, &stack, &g, id, model, cap, out);
        if (!step_ok) {
            (void)fill(m, &g, out);
            goto publish;
        }
    }
    (void)fill(m, &g, out);
    if (!out->reached_exit) {
        OUT_ERR(out, "exit not reached");
        out->win = false;
        goto publish;
    }
    out->ok = true;
    ok = true;
publish:
    if (m->stream_auth.tesla) pchie_stream_auth_on_action_seals(&session, out->actions, out->n_actions);
    pchie_stream_auth_publish(&session, &out->auth);
done:
    pchie_htn_plan_free(&plan);
    pchie_htn_err_free(&err);
    pchie_htn_domain_free(&domain);
    pchie_pch_stack_free(&stack);
    pchie_stream_auth_free(&session);
    return ok;
}

static bool run_common(pchie_sb_maze *m, pchie_nemo_model *model, pchie_sb_unit_proposer proposer, void *ctx,
                       pchie_sb_result *out) {
    pchie_neml_tracker_begin_g(&m->neml_trk, &m->grid, &k_sb_ops);
    const bool ok = run_inner(m, model, proposer, ctx, out);
    out->neml_events = m->neml_trk.rec.n_all;
    out->neml_forks = m->neml_trk.rec.forks;
    out->neml_dead_ends = m->neml_trk.rec.dead_ends;
    const pchie_neml_config *cfg = m->neml_cfg ? m->neml_cfg : pchie_neml_process_config();
    if (m->neml_record && cfg->record && (model || m->neml_record_unit)) {
        pchie_buf cb;
        pchie_buf_init(&cb);
        pchie_sb_canonical(&m->grid, &cb);
        uint8_t h[32];
        pchie_sha256(cb.data, cb.len, h);
        pchie_buf_free(&cb);
        pchie_neml_receipt_info info;
        pchie_neml_receipt_info_init(&info);
        for (int i = 7; i >= 0; --i) info.maze_key = (info.maze_key << 8) | h[(size_t)i];
        info.maze_seed = (uint32_t)m->seed;
        info.maze_w = m->grid.w;
        info.maze_h = m->grid.h;
        info.path_kind = PCHIE_NEML_PATH_STAGEB;
        info.flags = model ? PCHIE_NEML_FLAG_MODEL : 0;
        char note[192];
        if (out->ok) snprintf(note, sizeof note, "stage b ok");
        else snprintf(note, sizeof note, "stage b %s", out->err);
        out->neml_receipt_id = pchie_neml_write_receipt(cfg, &m->neml_trk.rec, (int)out->n_actions,
                                                        out->reached_exit || m->neml_trk.exit_seen, note, &info,
                                                        out->neml_err, sizeof out->neml_err);
    }
    return ok;
}

bool pchie_sb_maze_run_unit(pchie_sb_maze *m, pchie_sb_unit_proposer proposer, void *ctx, pchie_sb_result *out) {
    m->ranker = NULL;
    return run_common(m, NULL, proposer, ctx, out);
}
bool pchie_sb_maze_run_unit_ranked(pchie_sb_maze *m, pchie_sb_unit_ranker ranker, void *ctx, pchie_sb_result *out) {
    m->ranker = ranker;
    const bool ok = run_common(m, NULL, NULL, ctx, out);
    m->ranker = NULL;
    return ok;
}
bool pchie_sb_maze_run(pchie_sb_maze *m, pchie_nemo_model *model, pchie_sb_result *out) {
    m->ranker = NULL;
    return run_common(m, model, NULL, NULL, out);
}
