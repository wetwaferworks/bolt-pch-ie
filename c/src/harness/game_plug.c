/* Bolt PCHIE (C port) - the plug socket: episodes, the Go-Explore and cycle agents, the agent solver, the
 * game_progress scorer and game tasks. Port of src/harness/GamePlug.cpp (7227c05). No threads here.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/game_plug.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *cs(const pchie_buf *b) { return b->data ? (const char *)b->data : ""; }

void pchie_plug_obs_init(pchie_plug_obs *o) {
    memset(o, 0, sizeof *o);
    pchie_buf_init(&o->text);
    pchie_buf_init(&o->glyphs);
    o->self = pchie_self_obs_zero();
}
void pchie_plug_obs_free(pchie_plug_obs *o) {
    pchie_buf_free(&o->text);
    pchie_buf_free(&o->glyphs);
    pchie_plug_obs_init(o);
}
bool pchie_plug_obs_copy(pchie_plug_obs *dst, const pchie_plug_obs *src) {
    if (dst == src) return true;
    dst->text.len = 0;
    dst->glyphs.len = 0;
    if (!pchie_buf_append(&dst->text, cs(&src->text), src->text.len) || !pchie_buf_append(&dst->glyphs, cs(&src->glyphs), src->glyphs.len))
        return false;
    dst->glyph_cols = src->glyph_cols;
    dst->glyph_rows = src->glyph_rows;
    dst->has_self = src->has_self;
    dst->self = src->self;
    dst->open_mask = src->open_mask;
    return true;
}
void pchie_game_destroy(pchie_game *g) {
    if (g) g->ops->destroy(g);
}
void pchie_agent_destroy(pchie_agent *a) {
    if (a) a->ops->destroy(a);
}

const char *const pchie_plug_names[PCHIE_N_PLUGS] = {"lithokraft.maze.b1", "lithokraft.maze.stagea", "litholattice.testbed.stub",
                                                     "craftax_like.grid"};

pchie_game *pchie_make_plug(const char *name, pchie_buf *err) {
    if (!strcmp(name, "lithokraft.maze.b1")) return pchie_make_maze_plug(false);
    if (!strcmp(name, "lithokraft.maze.stagea")) return pchie_make_maze_plug(true);
    if (!strcmp(name, "litholattice.testbed.stub")) return pchie_make_testbed_stub();
    if (!strcmp(name, "craftax_like.grid")) return pchie_make_craftax_like();
    if (err) {
        err->len = 0;
        pchie_buf_printf(err, "unknown plug: %s", name);
    }
    return NULL;
}

void pchie_episode_result_init(pchie_episode_result *r) {
    memset(r, 0, sizeof *r);
    pchie_buf_init(&r->err);
}
void pchie_episode_result_free(pchie_episode_result *r) {
    pchie_buf_free(&r->err);
    pchie_episode_result_init(r);
}

bool pchie_run_episode(pchie_game *game, pchie_agent *agent, uint64_t seed, uint32_t budget, pchie_transcript *tr, pchie_episode_result *r) {
    pchie_episode_result_free(r);
    const pchie_plug_info *info = game->ops->info(game);
    pchie_plug_obs obs;
    pchie_plug_step st;
    pchie_plug_obs_init(&obs);
    pchie_plug_obs_init(&st.obs);
    pchie_buf acts, t;
    pchie_buf_init(&acts);
    pchie_buf_init(&t);
    bool ok = agent->ops->reset(agent, info) && game->ops->reset(game, seed, &obs);
    if (ok && tr) {
        ok = pchie_buf_printf(&t, "%s seed=%llu agent=%s\n%s", info->name, (unsigned long long)seed, agent->ops->name(agent), info->instructions) &&
             pchie_transcript_add(tr, PCHIE_EV_INPUT, 0, cs(&t), t.len);
    }
    for (uint32_t s = 0; ok && s < budget; ++s) {
        if (tr) {
            t.len = 0;
            ok = pchie_buf_append(&t, cs(&obs.text), obs.text.len) &&
                 (obs.glyphs.len == 0 || (pchie_buf_append(&t, "\n", 1) && pchie_buf_append(&t, cs(&obs.glyphs), obs.glyphs.len))) &&
                 pchie_transcript_add(tr, PCHIE_EV_OBSERVATION, s, cs(&t), t.len);
            if (!ok) break;
        }
        const char *why = NULL;
        const int a = agent->ops->act(agent, &obs, &why);
        if (a < 0 || (size_t)a >= info->n_actions) {
            ok = pchie_buf_append_str(&r->err, "agent chose an action outside the list");
            if (ok && tr) ok = pchie_transcript_add(tr, PCHIE_EV_ERROR, s, cs(&r->err), r->err.len);
            break;
        }
        st.reward = 0;
        st.action_ok = st.done = st.success = false;
        if (!game->ops->step(game, a, &st)) { ok = false; break; }
        if (agent->ops->outcome) agent->ops->outcome(agent, a, &st);
        const uint8_t ab = (uint8_t)a;
        if (!pchie_buf_append(&acts, &ab, 1)) { ok = false; break; }
        ++r->steps;
        r->reward += st.reward;
        if (!st.action_ok) ++r->failed_actions;
        if (tr) {
            t.len = 0;
            ok = pchie_buf_append_str(&t, info->actions[a]) && (st.action_ok || pchie_buf_append_str(&t, " (nothing happened)")) &&
                 ((!why || !*why) || (pchie_buf_append_str(&t, " | ") && pchie_buf_append_str(&t, why))) &&
                 pchie_transcript_add(tr, PCHIE_EV_ACTION, s + 1, cs(&t), t.len);
            if (!ok) break;
        }
        if (!pchie_plug_obs_copy(&obs, &st.obs)) { ok = false; break; }
        if (st.done) {
            r->done = true;
            r->success = st.success;
            break;
        }
    }
    if (ok) {
        game->ops->grade(game, &r->grade);
        pchie_sha256_hex(acts.data ? acts.data : (const uint8_t *)"", acts.len, r->actions_sha256);
        ok = game->ops->state_digest(game, r->final_state);
    }
    if (ok && tr) {
        t.len = 0;
        ok = pchie_buf_printf(&t, "graded success=%d progress=%d/%d reward=%lld actions_sha256=%s state=%s%s%s", (int)r->grade.success,
                              (int)r->grade.progress, (int)r->grade.target, (long long)r->reward, r->actions_sha256, r->final_state,
                              r->grade.note[0] ? " " : "", r->grade.note) &&
             pchie_transcript_add(tr, PCHIE_EV_NOTE, r->steps, cs(&t), t.len);
    }
    pchie_plug_obs_free(&obs);
    pchie_plug_obs_free(&st.obs);
    pchie_buf_free(&acts);
    pchie_buf_free(&t);
    return ok;
}

static int action_index(const pchie_plug_info *info, const char *n) {
    for (size_t i = 0; i < info->n_actions; ++i)
        if (!strcmp(info->actions[i], n)) return (int)i;
    return -1;
}

/* ---- Go-Explore agent */
typedef struct {
    pchie_agent base;
    pchie_goexplore p;
    int map[PCHIE_ACTS];
    int noop, last;
    bool sense_open;
} go_agent;
static const char *go_name(const pchie_agent *a) { return ((const go_agent *)a)->sense_open ? "go_explore" : "go_explore(no_sense)"; }
static bool go_reset(pchie_agent *a, const pchie_plug_info *info) {
    go_agent *g = (go_agent *)a;
    pchie_goexplore_free(&g->p);
    pchie_goexplore_init(&g->p, pchie_goexplore_cfg_default());
    static const char *const names[PCHIE_ACTS] = {"north", "east", "south", "west", "pickup", "use"};
    for (int i = 0; i < PCHIE_ACTS; ++i) g->map[i] = action_index(info, names[i]);
    g->noop = action_index(info, "noop");
    return pchie_goexplore_ok(&g->p);
}
static int go_act(pchie_agent *a, const pchie_plug_obs *obs, const char **why) {
    go_agent *g = (go_agent *)a;
    if (!obs->has_self) { *why = "no senses on this plug"; return g->noop >= 0 ? g->noop : 0; }
    if (g->sense_open) pchie_goexplore_sense(&g->p, &obs->self, obs->open_mask);
    const int d = pchie_goexplore_decide(&g->p, &obs->self);
    g->last = d;
    if (d < 0 || d >= PCHIE_ACTS || g->map[d] < 0) { *why = "at the exit"; return g->noop >= 0 ? g->noop : 0; }
    *why = g->p.phase == PCHIE_GO_RETURN ? "return" : "explore";
    return g->map[d];
}
static void go_outcome(pchie_agent *a, int action, const pchie_plug_step *step) {
    go_agent *g = (go_agent *)a;
    int ra = -1;
    for (int i = 0; i < PCHIE_ACTS; ++i)
        if (g->map[i] == action) ra = i;
    if (ra >= 0) pchie_goexplore_outcome(&g->p, ra, step->action_ok);
}
static void go_destroy(pchie_agent *a) {
    go_agent *g = (go_agent *)a;
    pchie_goexplore_free(&g->p);
    free(g);
}
static const pchie_agent_ops go_ops = {go_name, go_reset, go_act, go_outcome, go_destroy};
pchie_agent *pchie_go_explore_agent(bool sense_open) {
    go_agent *g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->base.ops = &go_ops;
    pchie_goexplore_init(&g->p, pchie_goexplore_cfg_default());
    for (int i = 0; i < PCHIE_ACTS; ++i) g->map[i] = -1;
    g->noop = g->last = -1;
    g->sense_open = sense_open;
    return &g->base;
}
pchie_agent *pchie_go_explore_agent_make(void *ctx) { return pchie_go_explore_agent(ctx ? *(const bool *)ctx : true); }

/* ---- cycle agent */
typedef struct {
    pchie_agent base;
    const char *const *names;
    size_t n, k;
    int *idx;
} cycle_agent;
static const char *cy_name(const pchie_agent *a) { (void)a; return "cycle"; }
static bool cy_reset(pchie_agent *a, const pchie_plug_info *info) {
    cycle_agent *c = (cycle_agent *)a;
    for (size_t i = 0; i < c->n; ++i) c->idx[i] = action_index(info, c->names[i]);
    c->k = 0;
    return true;
}
static int cy_act(pchie_agent *a, const pchie_plug_obs *obs, const char **why) {
    (void)obs;
    (void)why;
    cycle_agent *c = (cycle_agent *)a;
    if (c->n == 0) return -1;
    const int r = c->idx[c->k % c->n];
    ++c->k;
    return r;
}
static void cy_destroy(pchie_agent *a) {
    cycle_agent *c = (cycle_agent *)a;
    free(c->idx);
    free(c);
}
static const pchie_agent_ops cy_ops = {cy_name, cy_reset, cy_act, NULL, cy_destroy};
pchie_agent *pchie_cycle_agent(const char *const *names, size_t n) {
    cycle_agent *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->idx = calloc(n ? n : 1, sizeof *c->idx);
    if (!c->idx) { free(c); return NULL; }
    c->base.ops = &cy_ops;
    c->names = names;
    c->n = n;
    return &c->base;
}

/* ---- agent solver */
typedef struct {
    pchie_solver base;
    const char *plug;
    pchie_agent_factory f;
} agent_solver;
static bool as_name(const pchie_solver *s, pchie_buf *out) { return pchie_buf_printf(out, "play(%s)", ((const agent_solver *)s)->plug); }
static bool as_solve(pchie_solver *s, pchie_task_state *st, const pchie_generate *gen, pchie_buf *err) {
    (void)gen;
    agent_solver *x = (agent_solver *)s;
    pchie_game *g = pchie_make_plug(x->plug, err);
    if (!g) return false;
    pchie_agent *a = x->f.make ? x->f.make(x->f.ctx) : NULL;
    if (!a) {
        pchie_game_destroy(g);
        err->len = 0;
        pchie_buf_append_str(err, "no agent");
        return false;
    }
    pchie_episode_result r;
    pchie_episode_result_init(&r);
    bool ok = pchie_run_episode(g, a, st->sample->seed, st->step_budget, &st->transcript, &r);
    if (!ok) {
        err->len = 0;
        pchie_buf_append_str(err, "out of memory");
    } else if (r.err.len) {
        err->len = 0;
        pchie_buf_append(err, cs(&r.err), r.err.len);
        ok = false;
    } else {
        char num[32];
        st->steps = r.steps;
        st->completed = true;
        st->success = r.grade.success;
        st->progress = r.grade.progress;
        st->progress_target = r.grade.target;
        st->output.len = 0;
        ok = pchie_buf_append_str(&st->output, r.actions_sha256);
        snprintf(num, sizeof num, "%lld", (long long)r.reward);
        ok = ok && pchie_task_state_add_fact(st, "reward", num);
        snprintf(num, sizeof num, "%u", r.failed_actions);
        ok = ok && pchie_task_state_add_fact(st, "failed_actions", num) && pchie_task_state_add_fact(st, "final_state", r.final_state);
        if (!ok) pchie_buf_append_str(err, "out of memory");
    }
    pchie_episode_result_free(&r);
    pchie_agent_destroy(a);
    pchie_game_destroy(g);
    return ok;
}
static void as_destroy(pchie_solver *s) { free(s); }
static const pchie_solver_ops as_ops = {as_name, as_solve, as_destroy};

static pchie_solver *game_solver_make(void *ctx) {
    const pchie_game_task *t = ctx;
    agent_solver *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->base.ops = &as_ops;
    s->plug = t->plug;
    s->f = t->agent;
    return &s->base;
}

/* ---- game_progress scorer */
static const char *gp_name(const pchie_scorer *s) { (void)s; return "game_progress"; }
static bool gp_score(const pchie_scorer *s, const pchie_task_state *st, pchie_score *out) {
    (void)s;
    out->value_q16 = 0;
    if (!pchie_buf_append_str(&out->answer, st->success ? "success" : "unfinished")) return false;
    if (st->success) {
        out->value_q16 = PCHIE_FULL_SCORE;
    } else if (st->progress_target > 0 && st->progress > 0) {
        const int32_t p = st->progress < st->progress_target ? st->progress : st->progress_target;
        out->value_q16 = (int32_t)(((int64_t)p * (PCHIE_FULL_SCORE / 2)) / st->progress_target);
    }
    return pchie_buf_printf(&out->explanation, "progress %d/%d", (int)st->progress, (int)st->progress_target);
}
const pchie_scorer pchie_scorer_game_progress = {gp_name, gp_score, NULL};

static char *dupstr(const char *s) {
    const size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

void pchie_game_task_free(pchie_game_task *t) {
    if (t->ids)
        for (size_t i = 0; i < t->n; ++i) free(t->ids[i]);
    free(t->ids);
    free(t->samples);
    free(t->name);
    free(t->plug);
    memset(t, 0, sizeof *t);
}

bool pchie_game_task_init(pchie_game_task *t, const char *plug, const uint64_t *seeds, size_t n, uint32_t step_budget, pchie_agent_factory agent) {
    memset(t, 0, sizeof *t);
    t->plug = dupstr(plug);
    t->name = malloc(strlen(plug) + 6);
    t->samples = calloc(n ? n : 1, sizeof *t->samples);
    t->ids = calloc(n ? n : 1, sizeof *t->ids);
    if (!t->plug || !t->name || !t->samples || !t->ids) { pchie_game_task_free(t); return false; }
    t->n = n;
    snprintf(t->name, strlen(plug) + 6, "play:%s", plug);
    for (size_t i = 0; i < n; ++i) {
        const size_t cap = strlen(plug) + 24;
        t->ids[i] = malloc(cap);
        if (!t->ids[i]) { pchie_game_task_free(t); return false; }
        snprintf(t->ids[i], cap, "%s#%llu", plug, (unsigned long long)seeds[i]);
        t->samples[i].id = t->ids[i];
        t->samples[i].input = "";
        t->samples[i].target = "";
        t->samples[i].seed = seeds[i];
    }
    t->agent = agent;
    t->task.name = t->name;
    t->task.version = "1";
    t->task.samples = t->samples;
    t->task.n_samples = n;
    t->task.solver.make = game_solver_make;
    t->task.solver.ctx = t;
    t->task.scorer = &pchie_scorer_game_progress;
    t->task.step_budget = step_budget;
    return true;
}
