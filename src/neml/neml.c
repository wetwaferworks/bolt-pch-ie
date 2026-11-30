/* Bolt PCHIE (C port) - NEML records, recorder, ring, priors, snapshot, queries, memory prior and grid tracker. */
#include "pchie_c/neml.h"
#include "pchie_c/sha256.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *pchie_neml_type_name(uint8_t t) {
    static const char *n[4] = {"DeadEnd", "VisualRecovery", "ForkPivot", "ExitFound"};
    return t < 4 ? n[t] : "none";
}
const char *pchie_neml_dir_name(uint8_t d) {
    static const char *n[4] = {"N", "S", "E", "W"};
    return d < 4 ? n[d] : "-";
}
const char *pchie_neml_path_name(uint8_t k) {
    return k == PCHIE_NEML_PATH_VISION ? "vision" : (k == PCHIE_NEML_PATH_STAGEB ? "stageb" : "maze");
}
static void put_str(char *dst, size_t n, const char *s) {
    memset(dst, 0, n);
    const size_t l = strlen(s);
    memcpy(dst, s, l < n - 1 ? l : n - 1);
}
static size_t get_len(const char *src, size_t n) {
    size_t k = 0;
    while (k < n && src[k]) ++k;
    return k;
}

/* ---- recorder ---- */
void pchie_neml_recorder_init(pchie_neml_recorder *r) { memset(r, 0, sizeof *r); }
void pchie_neml_recorder_free(pchie_neml_recorder *r) { free(r->all); memset(r, 0, sizeof *r); }
void pchie_neml_recorder_clear(pchie_neml_recorder *r) { r->n_all = 0; r->forks = r->dead_ends = 0; r->oom = false; }
void pchie_neml_recorder_event(pchie_neml_recorder *r, uint8_t type, int step, uint8_t conf_q8, int gx, int gy,
                               const char *tag, uint8_t dir) {
    if (r->n_all == r->cap_all) {
        const size_t c = r->cap_all ? r->cap_all * 2 : 16;
        pchie_neml_event *p = realloc(r->all, c * sizeof *p);
        if (!p) { r->oom = true; return; }
        r->all = p;
        r->cap_all = c;
    }
    pchie_neml_event e;
    memset(&e, 0, sizeof e);
    e.step_index = (uint16_t)(step < 0 ? 0 : step);
    e.event_type = type;
    e.confidence_q8 = conf_q8;
    e.grid_x = (int16_t)gx;
    e.grid_y = (int16_t)gy;
    e.dir = dir;
    put_str(e.tag, sizeof e.tag, tag);
    r->all[r->n_all++] = e;
    if (type == PCHIE_NEML_DEAD_END) ++r->dead_ends;
    if (type == PCHIE_NEML_FORK_PIVOT) ++r->forks;
}
pchie_neml_receipt pchie_neml_recorder_finish(const pchie_neml_recorder *r, uint32_t ts_utc, int total_steps,
                                              bool exit_reached, const char *note) {
    pchie_neml_receipt rc;
    memset(&rc, 0, sizeof rc);
    rc.timestamp_utc = ts_utc;
    rc.total_steps = (uint16_t)(total_steps < 0 ? 0 : total_steps);
    rc.mcts_forks_triggered = r->forks;
    rc.dead_ends_hit = r->dead_ends;
    rc.exit_reached = exit_reached ? 1 : 0;
    const pchie_neml_event *ex = NULL;
    for (size_t i = 0; i < r->n_all; ++i)
        if (r->all[i].event_type == PCHIE_NEML_EXIT_FOUND && !ex) ex = &r->all[i];
    const size_t lim = ex ? 5 : 6;
    size_t k = 0;
    for (size_t i = 0; i < r->n_all; ++i)
        if (r->all[i].event_type != PCHIE_NEML_EXIT_FOUND && k < lim) rc.key_events[k++] = r->all[i];
    if (ex) rc.key_events[k++] = *ex;
    for (size_t i = k; i < 6; ++i) { rc.key_events[i].event_type = PCHIE_NEML_NO_EVENT; rc.key_events[i].dir = PCHIE_NEML_DIR_NONE; }
    put_str(rc.note, sizeof rc.note, note);
    return rc;
}

/* ---- ring ---- */
void pchie_neml_ring_clear(pchie_neml_ring *r) {
    memset(r, 0, sizeof *r);
    memcpy(r->h.magic, "NEML0002", 8);
    r->h.capacity = PCHIE_NEML_CAP;
}
static pchie_neml_receipt from_v1(const pchie_neml_v1_receipt *o) {
    pchie_neml_receipt r;
    memset(&r, 0, sizeof r);
    r.run_id = o->run_id; r.timestamp_utc = o->timestamp_utc; r.total_steps = o->total_steps;
    r.mcts_forks_triggered = o->mcts_forks_triggered; r.dead_ends_hit = o->dead_ends_hit; r.exit_reached = o->exit_reached;
    for (int i = 0; i < 6; ++i) {
        const pchie_neml_v1_event *a = &o->key_events[i];
        pchie_neml_event *b = &r.key_events[i];
        b->step_index = a->step_index; b->event_type = a->event_type; b->confidence_q8 = a->confidence_q8;
        b->grid_x = a->grid_x; b->grid_y = a->grid_y; b->dir = PCHIE_NEML_DIR_NONE;
        char t[25];
        const size_t l = get_len(a->tag, sizeof a->tag);
        memcpy(t, a->tag, l); t[l] = 0;
        put_str(b->tag, sizeof b->tag, t);
    }
    char nb[49];
    const size_t l = get_len(o->cortana_note, sizeof o->cortana_note);
    memcpy(nb, o->cortana_note, l); nb[l] = 0;
    put_str(r.note, sizeof r.note, nb);
    return r;
}
bool pchie_neml_ring_parse(pchie_neml_ring *r, const uint8_t *b, size_t n) {
    pchie_neml_ring_clear(r);
    if (n == 0) return true;
    if (n != PCHIE_NEML_RING_BYTES) return false;
    pchie_neml_ring_header t;
    memcpy(&t, b, sizeof t);
    if (t.capacity != PCHIE_NEML_CAP) return false;
    const uint8_t *p = b + sizeof t;
    if (memcmp(t.magic, "NEML0002", 8) == 0) {
        r->h = t;
        memcpy(r->slots, p, sizeof r->slots);
        return true;
    }
    if (memcmp(t.magic, "NEML0001", 8) == 0) {
        r->h.total_written = t.total_written;
        for (uint32_t i = 0; i < PCHIE_NEML_CAP; ++i) {
            pchie_neml_v1_receipt o;
            memcpy(&o, p + i * sizeof o, sizeof o);
            r->slots[i] = from_v1(&o);
        }
        return true;
    }
    return false;
}
void pchie_neml_ring_bytes(const pchie_neml_ring *r, uint8_t out[PCHIE_NEML_RING_BYTES]) {
    memcpy(out, &r->h, sizeof r->h);
    memcpy(out + sizeof r->h, r->slots, sizeof r->slots);
}
uint64_t pchie_neml_ring_total(const pchie_neml_ring *r) { return ((uint64_t)r->h.total_hi << 32) | r->h.total_written; }
void pchie_neml_ring_set_total(pchie_neml_ring *r, uint64_t t) { r->h.total_written = (uint32_t)t; r->h.total_hi = (uint32_t)(t >> 32); }
uint32_t pchie_neml_ring_append(pchie_neml_ring *r, pchie_neml_receipt rc) {
    const uint64_t t = pchie_neml_ring_total(r);
    rc.run_id = (uint32_t)(t + 1);
    r->slots[t % PCHIE_NEML_CAP] = rc;
    r->h.total_written = (uint32_t)(t + 1);
    r->h.total_hi = (uint32_t)((t + 1) >> 32);
    return rc.run_id;
}
size_t pchie_neml_ring_ordered(const pchie_neml_ring *r, pchie_neml_receipt out[PCHIE_NEML_CAP]) {
    const uint64_t t = pchie_neml_ring_total(r), n = t < PCHIE_NEML_CAP ? t : PCHIE_NEML_CAP;
    for (uint64_t i = 0; i < n; ++i) out[i] = r->slots[(t - n + i) % PCHIE_NEML_CAP];
    return (size_t)n;
}

/* ---- priors ---- */
pchie_neml_priors pchie_neml_priors_of(const pchie_neml_receipt *runs, size_t n) {
    pchie_neml_priors p;
    memset(&p, 0, sizeof p);
    p.recovery_avg = -1.0;
    int cnt[4] = {0, 0, 0, 0};
    double rs = 0;
    for (size_t k = 0; k < n; ++k) {
        const pchie_neml_receipt *r = &runs[k];
        p.pauses += r->mcts_forks_triggered;
        const int c = (int)r->total_steps - (int)r->mcts_forks_triggered;
        p.commits += c > 0 ? c : 0;
        for (int i = 0; i < 6; ++i) {
            const pchie_neml_event *e = &r->key_events[i];
            if (e->event_type > 3) continue;
            ++cnt[e->event_type];
            if (e->event_type != PCHIE_NEML_DEAD_END) continue;
            int nxt = r->total_steps;
            for (int j = i + 1; j < 6; ++j)
                if (r->key_events[j].event_type <= 3 && r->key_events[j].event_type != PCHIE_NEML_DEAD_END) {
                    nxt = r->key_events[j].step_index;
                    break;
                }
            const int d = nxt - (int)e->step_index;
            rs += d > 0 ? d : 0;
            ++p.recovery_n;
        }
    }
    if (p.recovery_n) p.recovery_avg = rs / p.recovery_n;
    int best = -1;
    for (int t = 0; t < 4; ++t)
        if (cnt[t] > 0 && (best < 0 || cnt[t] > cnt[best])) best = t;
    if (best < 0) snprintf(p.dominant, sizeof p.dominant, "none yet (no key events recorded)");
    else snprintf(p.dominant, sizeof p.dominant, "%s (%d of %d key events)", pchie_neml_type_name((uint8_t)best), cnt[best],
                  cnt[0] + cnt[1] + cnt[2] + cnt[3]);
    return p;
}
bool pchie_neml_priors_text(const pchie_neml_priors *p, pchie_buf *o) {
    bool ok = pchie_buf_append_str(o, "# nemo_priors.txt (deterministic from nemo_episodic.bin)\n") &&
              pchie_buf_printf(o, "exploration_bias: forward_commits=%d lookahead_pauses=%d ratio=%.2f\n", p->commits,
                               p->pauses, p->pauses ? (double)p->commits / p->pauses : 0.0);
    if (p->recovery_n) ok = ok && pchie_buf_printf(o, "recovery_cadence: %.2f steps over %d dead ends\n", p->recovery_avg, p->recovery_n);
    else ok = ok && pchie_buf_append_str(o, "recovery_cadence: n/a (no dead-end key events recorded)\n");
    return ok && pchie_buf_printf(o, "dominant_heuristic: %s\n", p->dominant);
}

/* ---- snapshot / queries ---- */
void pchie_neml_snapshot_from_bytes(pchie_neml_snapshot *s, const uint8_t *b, size_t n) {
    memset(s, 0, sizeof *s);
    s->why = "";
    pchie_neml_ring r;
    s->ok = pchie_neml_ring_parse(&r, b, n);
    if (s->ok) {
        if (n) memcpy(s->bytes, b, n);
        s->n_bytes = n;
        s->n_runs = pchie_neml_ring_ordered(&r, s->runs);
        s->lifetime = pchie_neml_ring_total(&r);
    } else {
        s->why = "unreadable ledger bytes";
    }
    pchie_sha256(s->bytes, s->n_bytes, s->sha256);
}
uint64_t pchie_neml_maze_key_of(const uint8_t *canonical, size_t n) {
    uint8_t h[32];
    pchie_sha256(canonical, n, h);
    uint64_t k = 0;
    for (int i = 7; i >= 0; --i) k = (k << 8) | h[i];
    return k;
}
pchie_neml_junction pchie_neml_junction_at(const pchie_neml_snapshot *s, uint64_t maze_key, int x, int y) {
    pchie_neml_junction j;
    memset(&j, 0, sizeof j);
    for (size_t k = 0; k < s->n_runs; ++k) {
        const pchie_neml_receipt *r = &s->runs[k];
        if (maze_key && r->maze_key != maze_key) continue;
        for (int i = 0; i < 6; ++i) {
            const pchie_neml_event *e = &r->key_events[i];
            if (e->event_type > 3) continue;
            if (e->grid_x != x || e->grid_y != y) continue;
            if (e->dir > 3) continue;
            if (e->event_type == PCHIE_NEML_DEAD_END) ++j.dead_ends[e->dir];
            if (e->event_type == PCHIE_NEML_FORK_PIVOT) { ++j.pivots[e->dir]; if (r->exit_reached) ++j.exits[e->dir]; }
        }
    }
    return j;
}
bool pchie_neml_apply_memory_prior(pchie_puct_edge *edges, size_t n, const pchie_neml_junction *j,
                                   uint8_t (*dir_of)(int32_t tok)) {
    uint64_t before = 0;
    for (size_t i = 0; i < n; ++i) before += edges[i].prior_q20;
    bool changed = false;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t d = dir_of(edges[i].token);
        if (d > 3 || j->dead_ends[d] <= 0) continue;
        edges[i].prior_q20 = (uint32_t)((uint64_t)edges[i].prior_q20 / (uint64_t)(1 + j->dead_ends[d]));
        changed = true;
    }
    if (!changed) return false;
    uint64_t after = 0;
    for (size_t i = 0; i < n; ++i) after += edges[i].prior_q20;
    if (after == 0 || before == 0) return true;
    uint64_t sum = 0;
    size_t lo = 0;
    for (size_t i = 0; i < n; ++i) {
        edges[i].prior_q20 = (uint32_t)((uint64_t)edges[i].prior_q20 * before / after);
        sum += edges[i].prior_q20;
        if (edges[i].token < edges[lo].token) lo = i;
    }
    if (sum < before) edges[lo].prior_q20 += (uint32_t)(before - sum);
    return true;
}
uint8_t pchie_neml_dir_of_action(int32_t tok) {
    switch (tok) {
        case PCHIE_ACT_NORTH: return PCHIE_NEML_DIR_N;
        case PCHIE_ACT_SOUTH: return PCHIE_NEML_DIR_S;
        case PCHIE_ACT_EAST: return PCHIE_NEML_DIR_E;
        case PCHIE_ACT_WEST: return PCHIE_NEML_DIR_W;
        default: return PCHIE_NEML_DIR_NONE;
    }
}
int32_t pchie_neml_top_prior_token(const pchie_puct_edge *edges, size_t n) {
    int32_t best = -1;
    uint32_t bp = 0;
    for (size_t i = 0; i < n; ++i)
        if (best < 0 || edges[i].prior_q20 > bp || (edges[i].prior_q20 == bp && edges[i].token < best)) {
            best = edges[i].token;
            bp = edges[i].prior_q20;
        }
    return best;
}

/* ---- grid tracker ---- */
int pchie_neml_open_moves(const pchie_maze *g) {
    pchie_action acts[6];
    const uint32_t n = pchie_maze_legal_actions(g, acts);
    int k = 0;
    for (uint32_t i = 0; i < n; ++i) if (pchie_neml_dir_of_action((int32_t)acts[i]) != PCHIE_NEML_DIR_NONE) ++k;
    return k;
}
void pchie_neml_tracker_init(pchie_neml_tracker *t) {
    memset(t, 0, sizeof *t);
    pchie_neml_recorder_init(&t->rec);
    t->bd = PCHIE_NEML_DIR_NONE;
}
void pchie_neml_tracker_free(pchie_neml_tracker *t) {
    pchie_neml_recorder_free(&t->rec);
    free(t->visited);
    memset(t, 0, sizeof *t);
}
static int cell_cmp(int ax, int ay, int bx, int by) { return ax != bx ? (ax < bx ? -1 : 1) : (ay < by ? -1 : ay > by); }
static bool visit_insert(pchie_neml_tracker *t, int x, int y) { /* true: newly inserted */
    size_t lo = 0, hi = t->n_visited;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (cell_cmp(t->visited[mid].x, t->visited[mid].y, x, y) < 0) lo = mid + 1; else hi = mid;
    }
    if (lo < t->n_visited && t->visited[lo].x == x && t->visited[lo].y == y) return false;
    if (t->n_visited == t->cap_visited) {
        const size_t c = t->cap_visited ? t->cap_visited * 2 : 64;
        pchie_neml_cell *p = realloc(t->visited, c * sizeof *p);
        if (!p) { t->rec.oom = true; return false; }
        t->visited = p;
        t->cap_visited = c;
    }
    memmove(t->visited + lo + 1, t->visited + lo, (t->n_visited - lo) * sizeof *t->visited);
    t->visited[lo].x = x;
    t->visited[lo].y = y;
    ++t->n_visited;
    return true;
}
void pchie_neml_tracker_begin_g(pchie_neml_tracker *t, const void *g, const pchie_neml_grid_ops *ops) {
    pchie_neml_recorder_clear(&t->rec);
    t->n_visited = 0;
    visit_insert(t, ops->x(g), ops->y(g));
    t->have_branch = t->recovering = t->exit_seen = false;
}
void pchie_neml_tracker_step_g(pchie_neml_tracker *t, const void *pre, int32_t act, const void *post, int32_t top_tok,
                               int root_moves, int step_index, bool (*special)(const void *),
                               const pchie_neml_grid_ops *ops) {
    const uint8_t d = pchie_neml_dir_of_action(act);
    if (d != PCHIE_NEML_DIR_NONE) {
        const int om = ops->open_moves(pre);
        if (om >= 3 || (!t->have_branch && om >= 2)) {
            t->have_branch = true;
            t->bx = ops->x(pre);
            t->by = ops->y(pre);
            t->bd = d;
        }
        if (root_moves >= 2 && top_tok >= 0 && pchie_neml_dir_of_action(top_tok) != PCHIE_NEML_DIR_NONE && top_tok != act)
            pchie_neml_recorder_event(&t->rec, PCHIE_NEML_FORK_PIVOT, step_index, 128, ops->x(pre), ops->y(pre),
                                      "pivot_from_top_prior", d);
        const bool fresh = visit_insert(t, ops->x(post), ops->y(post));
        if (fresh && ops->open_moves(post) <= 1 && !ops->at_exit(post) && !(special && special(post))) {
            if (t->have_branch)
                pchie_neml_recorder_event(&t->rec, PCHIE_NEML_DEAD_END, step_index, 255, t->bx, t->by, "dead_end_branch",
                                          t->bd);
            else
                pchie_neml_recorder_event(&t->rec, PCHIE_NEML_DEAD_END, step_index, 255, ops->x(post), ops->y(post),
                                          "dead_end", PCHIE_NEML_DIR_NONE);
            t->recovering = true;
        } else if (fresh && t->recovering) {
            pchie_neml_recorder_event(&t->rec, PCHIE_NEML_VISUAL_RECOVERY, step_index, 255, ops->x(post), ops->y(post),
                                      "recovered_new_cell", PCHIE_NEML_DIR_NONE);
            t->recovering = false;
        }
    }
    if (ops->at_exit(post) && !t->exit_seen) {
        pchie_neml_recorder_event(&t->rec, PCHIE_NEML_EXIT_FOUND, step_index, 255, ops->x(post), ops->y(post), "exit",
                                  PCHIE_NEML_DIR_NONE);
        t->exit_seen = true;
    }
}
static int maze_x(const void *g) { return ((const pchie_maze *)g)->x; }
static int maze_y(const void *g) { return ((const pchie_maze *)g)->y; }
static bool maze_at_exit(const void *g) { return pchie_maze_at_exit(g); }
static int maze_open_moves(const void *g) { return pchie_neml_open_moves(g); }
static const pchie_neml_grid_ops k_maze_ops = {maze_x, maze_y, maze_at_exit, maze_open_moves};
void pchie_neml_tracker_begin(pchie_neml_tracker *t, const pchie_maze *g) { pchie_neml_tracker_begin_g(t, g, &k_maze_ops); }
void pchie_neml_tracker_step(pchie_neml_tracker *t, const pchie_maze *pre, int32_t act, const pchie_maze *post,
                             int32_t top_tok, int root_moves, int step_index, bool (*special)(const pchie_maze *)) {
    pchie_neml_tracker_step_g(t, pre, act, post, top_tok, root_moves, step_index, (bool (*)(const void *))special,
                              &k_maze_ops);
}
