/* Bolt PCHIE (C port) - MazeResearchAdvisor (7227c05). See include/pchie_c/maze_advisor.h. */
#include "pchie_c/maze_advisor.h"
#include "pchie_c/harness.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int32_t kTokenOfAct[PCHIE_ACTS] = {7, 9, 8, 10, 11, 12};

int pchie_maze_advisor_act_of_token(int32_t token) {
    for (int a = 0; a < PCHIE_ACTS; ++a)
        if (kTokenOfAct[a] == token) return a;
    return -1;
}
int32_t pchie_maze_advisor_token_of_act(int act) {
    return (act >= 0 && act < PCHIE_ACTS) ? kTokenOfAct[act] : -1;
}
uint64_t pchie_maze_advisor_model_state(int32_t x, int32_t y, bool have_key, bool opened) {
    return (pchie_place_key(x, y) << 2) | ((uint64_t)have_key << 1) | (uint64_t)opened;
}

static bool adv_engaged_cb(void *ctx) { return pchie_maze_advisor_engaged(ctx); }
static bool adv_advise_cb(void *ctx, uint32_t task, const pchie_research_view *view, const int32_t *legal, size_t n_legal,
                          const pchie_research_proposal **props, size_t *n_props, const pchie_research_cap **caps,
                          size_t *n_caps, char *err, size_t err_cap);
static void adv_decided_cb(void *ctx, int32_t token, const pchie_research_view *after);
static void adv_end_run_cb(void *ctx);

void pchie_maze_advisor_init(pchie_maze_advisor *a, pchie_research_flags flags) {
    memset(a, 0, sizeof *a);
    a->f = flags;
    if (!a->f.log) a->f.log = "";
    if (!a->f.lessons) a->f.lessons = "";
    if (!a->f.dynamics) a->f.dynamics = "";
    if (!a->f.dynamics_sha) a->f.dynamics_sha = "";
    if (!a->f.smt_binary) a->f.smt_binary = "";
    if (!a->f.smt_sha) a->f.smt_sha = "";
    if (!a->f.smt_lib) a->f.smt_lib = "";
    if (!a->f.smt_lib_sha) a->f.smt_lib_sha = "";
    pchie_goexplore_init(&a->explore, pchie_goexplore_cfg_default());
    pchie_expmap_init(&a->map);
    pchie_own_sight_init(&a->sight);
    a->scorer = pchie_rule_step_weights();
    pchie_frozen_dyn_init(&a->model);
    pchie_side_log_init(&a->log, a->f.log[0] ? a->f.log : NULL);
    a->heading = PCHIE_NORTH;
    a->trace.run_id = "maze";
    a->go_explore_share_q20 = PCHIE_Q20 / 2;
    a->lookahead_share_q20 = PCHIE_Q20 / 2;
    a->tot_share_q20 = PCHIE_Q20 / 4;
    a->smt_share_q20 = PCHIE_Q20 / 2;
    a->z3_max_checks = 6;
    a->vtable.engaged = adv_engaged_cb;
    a->vtable.advise = adv_advise_cb;
    a->vtable.decided = adv_decided_cb;
    a->vtable.end_run = adv_end_run_cb;
    a->vtable.ctx = a;
}
void pchie_maze_advisor_free(pchie_maze_advisor *a) {
    if (!a) return;
    pchie_goexplore_free(&a->explore);
    pchie_expmap_free(&a->map);
    pchie_own_sight_free(&a->sight);
    pchie_frozen_dyn_free(&a->model);
    free(a->props);
    free(a->caps);
    free(a->transitions);
    pchie_run_trace_free(&a->trace);
    memset(a, 0, sizeof *a);
}
void pchie_maze_advisor_set_jobs(pchie_maze_advisor *a, const pchie_dispatcher *jobs) { a->jobs = jobs; }
bool pchie_maze_advisor_engaged(const pchie_maze_advisor *a) {
    return a->f.go_explore || a->f.lookahead || a->f.step_scorer || a->f.reflexion || a->f.tree_of_thoughts || a->f.smt;
}
const pchie_maze_advisor_stats *pchie_maze_advisor_get_stats(const pchie_maze_advisor *a) { return &a->st; }
const pchie_side_log *pchie_maze_advisor_log(const pchie_maze_advisor *a) { return &a->log; }
const char *pchie_maze_advisor_error(const pchie_maze_advisor *a) { return a->err; }
bool pchie_maze_advisor_digest(const pchie_maze_advisor *a, char out[65]) {
    char ed[65];
    if (!pchie_goexplore_digest(&a->explore, ed)) return false;
    char line[160];
    snprintf(line, sizeof line, "%s|%s", a->log.head, ed);
    pchie_sha256_hex(line, strlen(line), out);
    return true;
}
const pchie_research_advisor *pchie_maze_advisor_as(pchie_maze_advisor *a) { return &a->vtable; }

static bool log_append(pchie_maze_advisor *a, const pchie_buf *b, char *err, size_t err_cap) {
    const char *e = NULL;
    if (!pchie_side_log_append(&a->log, b->data ? (const char *)b->data : "", b->len, &e)) {
        snprintf(a->err, sizeof a->err, "%s", e ? e : "log");
        if (err && err_cap) snprintf(err, err_cap, "%s", a->err);
        return false;
    }
    return true;
}

bool pchie_maze_advisor_prepare(pchie_maze_advisor *a, char *err, size_t err_cap) {
    if (a->f.lookahead) {
        FILE *in = fopen(a->f.dynamics, "rb");
        if (!in) {
            snprintf(err, err_cap, "research: cannot read the frozen dynamics file (fail closed)");
            return false;
        }
        pchie_buf text;
        pchie_buf_init(&text);
        char tmp[4096];
        size_t n;
        while ((n = fread(tmp, 1, sizeof tmp, in)) > 0) (void)pchie_buf_append(&text, tmp, n);
        fclose(in);
        const char *why = NULL;
        if (!pchie_frozen_dyn_from_canonical(text.data ? (const char *)text.data : "", text.len, a->f.dynamics_sha,
                                             &a->model, &why)) {
            snprintf(err, err_cap, "research: %s (fail closed)", why ? why : "dynamics");
            pchie_buf_free(&text);
            return false;
        }
        pchie_buf_free(&text);
        a->model_ready = true;
    }
    if (a->f.smt_binary[0]) {
        char have[65];
        if (!pchie_file_sha256_hex(a->f.smt_binary, have) || strcmp(have, a->f.smt_sha) != 0) {
            snprintf(err, err_cap, "research: the Z3 binary does not match its pin (fail closed)");
            return false;
        }
        if (a->f.smt_lib[0] &&
            (!pchie_file_sha256_hex(a->f.smt_lib, have) || strcmp(have, a->f.smt_lib_sha) != 0)) {
            snprintf(err, err_cap, "research: the Z3 library does not match its pin (fail closed)");
            return false;
        }
        a->z3_pin.binary = a->f.smt_binary;
        a->z3_pin.sha256_hex = a->f.smt_sha;
        a->z3_pin.rlimit = 20000000;
        if (a->f.smt_lib[0]) {
            a->z3_lib.path = a->f.smt_lib;
            a->z3_lib.sha256_hex = a->f.smt_lib_sha;
            a->z3_pin.companions = &a->z3_lib;
            a->z3_pin.n_companions = 1;
        }
        a->have_z3 = true;
        if (!a->z3_scratch[0])
            snprintf(a->z3_scratch, sizeof a->z3_scratch, "%s.z3.smt2", a->f.log[0] ? a->f.log : "research");
    }
    pchie_buf o, id;
    pchie_buf_init(&o);
    pchie_buf_init(&id);
    (void)pchie_research_identity_line(&a->f, &id);
    bool ok = pchie_buf_printf(&o, "{\"format\":\"pchie.research.v1\",\"event\":\"start\",\"flags\":\"%s\",\"dynamics\":\"%s\"",
                               pchie_buf_cstr(&id), a->model_ready ? a->model.sha : "-");
    ok = ok && log_append(a, &o, err, err_cap);
    pchie_buf_free(&o);
    pchie_buf_free(&id);
    return ok;
}

static pchie_self_obs observe(const pchie_maze_advisor *a, const pchie_research_view *v) {
    pchie_self_obs o = pchie_self_obs_zero();
    o.x = v->x - a->ox;
    o.y = v->y - a->oy;
    o.heading = a->heading;
    o.have_key = v->have_key;
    o.key_here = v->key_here;
    o.door_near = v->door_near;
    o.at_exit = v->at_exit;
    o.danger_mask = v->danger_mask;
    return o;
}

static void close_transition(pchie_maze_advisor *a, const pchie_self_obs *now) {
    if (!a->pending) return;
    const int act = pchie_maze_advisor_act_of_token(a->pending_token);
    const pchie_self_obs *from = &a->pending_from;
    bool ok = true;
    if (act >= 0 && act < PCHIE_MOVES) ok = (now->x != from->x || now->y != from->y);
    else if (act == PCHIE_PICKUP) ok = now->have_key && !from->have_key;
    else if (act == PCHIE_USE) ok = from->door_near && !now->door_near;
    if (act == PCHIE_USE && ok) a->opened = true;
    if (act >= 0 && act < PCHIE_MOVES && ok) a->heading = (uint8_t)act;
    if (a->f.go_explore) pchie_goexplore_outcome(&a->explore, act, ok);
    if (act >= 0 && act < PCHIE_MOVES) pchie_expmap_tried(&a->map, from->x, from->y, act, ok);
    int32_t reward = 0;
    if (now->at_exit) reward = 1 << 20;
    else if (now->have_key && !from->have_key) reward = 1 << 18;
    const pchie_transition t = {pchie_maze_advisor_model_state(from->x, from->y, from->have_key, a->pending_from_opened),
                                (uint8_t)(act < 0 ? 0 : act),
                                pchie_maze_advisor_model_state(now->x, now->y, now->have_key, a->opened), reward};
    if (a->n_tr == a->cap_tr) {
        const size_t c = a->cap_tr ? a->cap_tr * 2 : 8;
        pchie_transition *p = realloc(a->transitions, c * sizeof *p);
        if (p) {
            a->transitions = p;
            a->cap_tr = c;
        }
    }
    if (a->n_tr < a->cap_tr) a->transitions[a->n_tr++] = t;
    ++a->st.transitions;
    pchie_step_record r = {from->x, from->y, act, ok, false};
    (void)pchie_run_trace_push(&a->trace, r);
    pchie_buf o;
    pchie_buf_init(&o);
    (void)pchie_buf_printf(&o,
                           "{\"format\":\"pchie.research.v1\",\"event\":\"transition\",\"state\":%llu,\"action\":%d,"
                           "\"next\":%llu,\"reward_q20\":%d,\"ok\":%d",
                           (unsigned long long)t.state, (int)t.action, (unsigned long long)t.next, (int)t.reward_q20,
                           (int)ok);
    (void)log_append(a, &o, NULL, 0);
    pchie_buf_free(&o);
    a->pending = false;
}

static bool is_legal(const int32_t *legal, size_t n, int32_t tok) {
    for (size_t i = 0; i < n; ++i)
        if (legal[i] == tok) return true;
    return false;
}
static bool push_prop(pchie_maze_advisor *a, int32_t tok, int32_t share, uint8_t src) {
    if (a->n_props == a->cap_props) {
        const size_t c = a->cap_props ? a->cap_props * 2 : 4;
        pchie_research_proposal *p = realloc(a->props, c * sizeof *p);
        if (!p) return false;
        a->props = p;
        a->cap_props = c;
    }
    a->props[a->n_props++] = (pchie_research_proposal){tok, share, src};
    return true;
}
static bool push_cap(pchie_maze_advisor *a, int32_t tok, int32_t score) {
    if (a->n_caps == a->cap_caps) {
        const size_t c = a->cap_caps ? a->cap_caps * 2 : 4;
        pchie_research_cap *p = realloc(a->caps, c * sizeof *p);
        if (!p) return false;
        a->caps = p;
        a->cap_caps = c;
    }
    a->caps[a->n_caps++] = (pchie_research_cap){tok, score};
    return true;
}

static bool adv_advise_cb(void *ctx, uint32_t task, const pchie_research_view *view, const int32_t *legal, size_t n_legal,
                          const pchie_research_proposal **props, size_t *n_props, const pchie_research_cap **caps,
                          size_t *n_caps, char *err, size_t err_cap) {
    pchie_maze_advisor *a = ctx;
    a->n_props = a->n_caps = 0;
    if (props) *props = a->props;
    if (n_props) *n_props = 0;
    if (caps) *caps = a->caps;
    if (n_caps) *n_caps = 0;
    if (a->err[0]) {
        snprintf(err, err_cap, "research: %s (fail closed)", a->err);
        return false;
    }
    if (!a->have_origin) {
        a->ox = view->x;
        a->oy = view->y;
        a->have_origin = true;
    }
    const pchie_self_obs o = observe(a, view);
    close_transition(a, &o);
    pchie_expmap_stand(&a->map, &o);
    pchie_expmap_sense(&a->map, o.x, o.y, view->open_mask);
    pchie_own_sight_see(&a->sight, o.x, o.y, view->danger_mask, view->key_mask, view->door_mask, view->exit_mask,
                        view->key_here, view->at_exit, view->have_key, a->opened);
    ++a->st.decisions;
    a->last_task = task;
    a->last_obs = o;
    if (a->f.go_explore) {
        pchie_goexplore_sense(&a->explore, &o, view->open_mask);
        const int act = pchie_goexplore_decide(&a->explore, &o);
        const int32_t tok = pchie_maze_advisor_token_of_act(act);
        if (tok >= 0 && is_legal(legal, n_legal, tok)) {
            (void)push_prop(a, tok, a->go_explore_share_q20, PCHIE_FROM_GO_EXPLORE);
            ++a->st.go_explore_proposals;
        }
    }
    if (a->f.lookahead && a->model_ready) {
        const uint64_t s = pchie_maze_advisor_model_state(o.x, o.y, o.have_key, a->opened);
        if (!pchie_frozen_dyn_knows(&a->model, s)) {
            ++a->st.lookahead_unknown_state;
        } else {
            pchie_lookahead_cfg cfg = pchie_lookahead_cfg_default();
            cfg.depth = a->f.lookahead_depth;
            cfg.untried_value_q20 = -(1 << 16);
            const pchie_lookahead_choice c = pchie_frozen_dyn_best_action(&a->model, s, &cfg);
            const int32_t tok = pchie_maze_advisor_token_of_act(c.action);
            if (tok >= 0 && is_legal(legal, n_legal, tok)) {
                (void)push_prop(a, tok, a->lookahead_share_q20, PCHIE_FROM_LOOKAHEAD);
                ++a->st.lookahead_proposals;
            }
        }
    }
    pchie_buf extra;
    pchie_buf_init(&extra);
    if (a->f.tree_of_thoughts) {
        pchie_tot_cfg cfg = {a->f.tot_breadth, a->f.tot_depth, a->f.tot_breadth};
        pchie_tot_result tr;
        memset(&tr, 0, sizeof tr);
        (void)pchie_own_map_tree(&a->map, &a->sight, &o, a->opened, &cfg, a->jobs, &tr);
        ++a->st.tot_runs;
        const int32_t tok = tr.best.n_moves ? pchie_maze_advisor_token_of_act(tr.best.moves[0]) : -1;
        const bool use = tok >= 0 && tr.best.score_q20 > 0 && is_legal(legal, n_legal, tok);
        if (use) {
            (void)push_prop(a, tok, a->tot_share_q20, PCHIE_FROM_TOT);
            ++a->st.tot_proposals;
        }
        char d16[17];
        snprintf(d16, sizeof d16, "%.16s", tr.digest);
        (void)pchie_buf_printf(&extra, ",\"tot\":{\"best\":\"%s\",\"score_q20\":%d,\"evaluated\":%zu,\"digest\":\"%s\"}",
                               tr.best.text ? tr.best.text : "", (int)tr.best.score_q20, tr.evaluated.n, d16);
        pchie_tot_result_free(&tr);
    }
    if (a->f.smt) {
        pchie_own_graph og;
        pchie_own_graph_init(&og);
        (void)pchie_build_own_graph(&og, &a->map, &a->sight, o.x, o.y, o.have_key, a->opened);
        if (og.asked) {
            ++a->st.smt_questions;
            pchie_gated_plan plan = pchie_gated_graph_solve(&og.g);
            pchie_buf can;
            pchie_buf_init(&can);
            (void)pchie_own_graph_canonical(&og, &can);
            char sig[65];
            pchie_sha256_hex(can.data ? can.data : (const uint8_t *)"", can.len, sig);
            pchie_buf_free(&can);
            char g16[17];
            snprintf(g16, sizeof g16, "%.16s", sig);
            pchie_buf desc;
            pchie_buf_init(&desc);
            if (plan.reachable) (void)pchie_gated_plan_describe(&plan, &desc);
            else pchie_buf_append_str(&desc, "-");
            (void)pchie_buf_printf(&extra, ",\"smt\":{\"goal\":\"%s\",\"nodes\":%d,\"graph\":\"%s\",\"plan\":\"%s\"",
                                   og.goal_kind, og.g.nodes, g16, pchie_buf_cstr(&desc));
            pchie_buf_free(&desc);
            if (!plan.reachable) ++a->st.smt_unreachable;
            else {
                const int32_t tok = pchie_maze_advisor_token_of_act(pchie_first_plan_act(&og, &plan, o.x, o.y));
                if (tok >= 0 && is_legal(legal, n_legal, tok)) {
                    (void)push_prop(a, tok, a->smt_share_q20, PCHIE_FROM_CONSTRAINT);
                    ++a->st.smt_proposals;
                }
            }
            if (a->have_z3 && strcmp(sig, a->last_graph) != 0 && a->st.z3_checks < a->z3_max_checks) {
                memcpy(a->last_graph, sig, 65);
                ++a->st.z3_checks;
                const int L = (int)plan.n;
                bool agree;
                char verdicts[64];
                if (plan.reachable) {
                    pchie_buf sm;
                    pchie_buf_init(&sm);
                    (void)pchie_gated_graph_smt2(&og.g, L, &sm);
                    pchie_smt_result at = pchie_pinned_z3_check(&a->z3_pin, pchie_buf_cstr(&sm), a->z3_scratch);
                    pchie_smt_result below;
                    pchie_smt_result_init(&below);
                    if (L > 0) {
                        sm.len = 0;
                        (void)pchie_gated_graph_smt2(&og.g, L - 1, &sm);
                        pchie_smt_result_free(&below);
                        below = pchie_pinned_z3_check(&a->z3_pin, pchie_buf_cstr(&sm), a->z3_scratch);
                    } else {
                        below.verdict = PCHIE_SMT_UNSAT;
                    }
                    agree = at.verdict == PCHIE_SMT_SAT && below.verdict == PCHIE_SMT_UNSAT;
                    snprintf(verdicts, sizeof verdicts, "%s/%s", pchie_smt_verdict_name(at.verdict),
                             pchie_smt_verdict_name(below.verdict));
                    pchie_smt_result_free(&at);
                    pchie_smt_result_free(&below);
                    pchie_buf_free(&sm);
                } else {
                    int H = og.g.nodes * 3 + 2;
                    if (H > 64) H = 64;
                    pchie_buf sm;
                    pchie_buf_init(&sm);
                    (void)pchie_gated_graph_smt2(&og.g, H, &sm);
                    pchie_smt_result rr = pchie_pinned_z3_check(&a->z3_pin, pchie_buf_cstr(&sm), a->z3_scratch);
                    agree = rr.verdict == PCHIE_SMT_UNSAT;
                    snprintf(verdicts, sizeof verdicts, "%s", pchie_smt_verdict_name(rr.verdict));
                    pchie_smt_result_free(&rr);
                    pchie_buf_free(&sm);
                }
                (void)remove(a->z3_scratch);
                (void)pchie_buf_printf(&extra, ",\"z3\":\"%s\"", verdicts);
                if (!agree) {
                    snprintf(err, err_cap, "research: pinned Z3 disagrees with the built-in plan (%s, fail closed)",
                             verdicts);
                    pchie_gated_plan_free(&plan);
                    pchie_own_graph_free(&og);
                    pchie_buf_free(&extra);
                    return false;
                }
                ++a->st.z3_agree;
            }
            (void)pchie_buf_append_str(&extra, "}");
            pchie_gated_plan_free(&plan);
        }
        pchie_own_graph_free(&og);
    }
    pchie_buf sc;
    pchie_buf_init(&sc);
    if (a->f.step_scorer) {
        bool first = true;
        for (size_t i = 0; i < n_legal; ++i) {
            const int act = pchie_maze_advisor_act_of_token(legal[i]);
            if (act < 0 || act >= PCHIE_MOVES) continue;
            const pchie_step_features f = pchie_step_features_of(&a->map, &o, act, 0);
            const int32_t score = pchie_weighted_score(&a->scorer, &f);
            ++a->st.scored_moves;
            (void)pchie_buf_printf(&sc, "%s[%d,%d]", first ? "" : ",", (int)legal[i], (int)score);
            first = false;
            if (a->f.step_scorer_mode == PCHIE_SCORER_ENFORCE) (void)push_cap(a, legal[i], score);
        }
    }
    pchie_buf lg;
    pchie_buf_init(&lg);
    (void)pchie_buf_printf(&lg,
                           "{\"format\":\"pchie.research.v1\",\"event\":\"advise\",\"decision\":%llu,\"task\":%u,\"x\":%d,"
                           "\"y\":%d,\"key\":%d,\"open\":%d,\"proposals\":[",
                           (unsigned long long)a->st.decisions, (unsigned)task, (int)o.x, (int)o.y, (int)o.have_key,
                           (int)view->open_mask);
    for (size_t i = 0; i < a->n_props; ++i)
        (void)pchie_buf_printf(&lg, "%s[%d,%d,%d]", i ? "," : "", (int)a->props[i].token, (int)a->props[i].share_q20,
                               (int)a->props[i].source);
    (void)pchie_buf_printf(&lg, "],\"scores\":[%s]%s", pchie_buf_cstr(&sc), pchie_buf_cstr(&extra));
    const bool ok = log_append(a, &lg, err, err_cap);
    pchie_buf_free(&lg);
    pchie_buf_free(&sc);
    pchie_buf_free(&extra);
    if (props) *props = a->props;
    if (n_props) *n_props = a->n_props;
    if (caps) *caps = a->caps;
    if (n_caps) *n_caps = a->n_caps;
    return ok;
}

static void adv_decided_cb(void *ctx, int32_t token, const pchie_research_view *after) {
    pchie_maze_advisor *a = ctx;
    a->pending = true;
    a->pending_token = token;
    a->pending_from = a->last_obs;
    a->pending_from_opened = a->opened;
    a->pending_after = *after;
    pchie_buf o;
    pchie_buf_init(&o);
    (void)pchie_buf_printf(&o, "{\"format\":\"pchie.research.v1\",\"event\":\"decided\",\"decision\":%llu,\"token\":%d",
                           (unsigned long long)a->st.decisions, (int)token);
    (void)log_append(a, &o, NULL, 0);
    pchie_buf_free(&o);
}

static void adv_end_run_cb(void *ctx) {
    pchie_maze_advisor *a = ctx;
    if (a->pending) {
        const pchie_self_obs now = observe(a, &a->pending_after);
        close_transition(a, &now);
    }
    a->trace.reached_exit = a->n_tr && a->transitions[a->n_tr - 1].reward_q20 >= (1 << 20);
    if (a->f.reflexion) {
        pchie_lessons lessons;
        memset(&lessons, 0, sizeof lessons);
        (void)pchie_reflect(&a->trace, &lessons);
        a->st.lessons = lessons.n;
        char run_id[96];
        snprintf(run_id, sizeof run_id, "%s:%.16s", a->trace.run_id ? a->trace.run_id : "maze", a->log.head);
        pchie_buf e;
        pchie_buf_init(&e);
        if (!pchie_lesson_ledger_append(a->f.lessons, run_id, &lessons, &e) && e.len)
            snprintf(a->err, sizeof a->err, "%s", pchie_buf_cstr(&e));
        pchie_buf_free(&e);
        pchie_lessons_free(&lessons);
    }
    char ed[65] = "";
    (void)pchie_goexplore_digest(&a->explore, ed);
    pchie_buf o;
    pchie_buf_init(&o);
    (void)pchie_buf_printf(&o,
                           "{\"format\":\"pchie.research.v1\",\"event\":\"end\",\"decisions\":%llu,\"transitions\":%llu,"
                           "\"lessons\":%llu,\"go_explore\":\"%s\"",
                           (unsigned long long)a->st.decisions, (unsigned long long)a->st.transitions,
                           (unsigned long long)a->st.lessons, ed);
    (void)log_append(a, &o, NULL, 0);
    pchie_buf_free(&o);
}
