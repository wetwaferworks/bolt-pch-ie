/* Bolt PCHIE (C port) - reasoning-layer contracts L1-L6 (see rl_layers.h). MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/rl_layers.h"
#include "pchie_c/sha256.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q20 PCHIE_RL_Q20

/* ---- L1 ---- */
void pchie_leaf_source_init(pchie_leaf_source *s, pchie_leaf_kind kind) {
    memset(s, 0, sizeof *s);
    s->kind = kind;
    s->null_q20 = Q20 / 2;
}
pchie_leaf_value pchie_leaf_source_value(pchie_leaf_source *s, const pchie_rl_leaf_ctx *ctx) {
    pchie_leaf_value v = {0, PCHIE_LEAF_SRC_ORACLE};
    switch (s->kind) {
        case PCHIE_LEAF_ORACLE: {
            s->called = true;
            if (ctx->bfs_distance < 0) return v;
            const double d = 1.0 / (1.0 + (double)ctx->bfs_distance);
            int32_t q = (int32_t)(d * (double)Q20 + 0.5);
            if (q < 0) q = 0;
            if (q > Q20) q = Q20;
            v.q20 = q;
            return v;
        }
        case PCHIE_LEAF_MODEL: {
            v.source_tag = PCHIE_LEAF_SRC_MODEL;
            const int64_t sum = (int64_t)s->closer + (int64_t)s->farther + (int64_t)s->stuck;
            v.q20 = sum <= 0 ? 0 : (int32_t)(((int64_t)s->closer * (int64_t)Q20) / sum);
            return v;
        }
        case PCHIE_LEAF_NULL:
            v.q20 = s->null_q20;
            v.source_tag = PCHIE_LEAF_SRC_NULL;
            return v;
        case PCHIE_LEAF_POISON:
            s->called = true;
            if (s->on_call) s->on_call(s->on_call_ctx);
            return v;
    }
    return v;
}
const char *pchie_leaf_source_name(const pchie_leaf_source *s) {
    switch (s->kind) {
        case PCHIE_LEAF_ORACLE: return "oracle";
        case PCHIE_LEAF_MODEL: return "model";
        case PCHIE_LEAF_NULL: return "null";
        default: return "poison-oracle";
    }
}
pchie_leaf_source *pchie_make_leaf_value_source(const pchie_rl_flags *f, pchie_leaf_source *oracle, pchie_leaf_source *model,
                                                pchie_leaf_source *null_src) {
    if (f->puct_value == PCHIE_VALUE_NULL && !f->puct_model) return null_src;
    if (f->puct_model || f->puct_value == PCHIE_VALUE_MODEL) return model;
    if (f->puct_value == PCHIE_VALUE_NULL) return null_src;
    return oracle;
}
pchie_prior_source pchie_prior_source_from_flags(const pchie_rl_flags *f) {
    return (f->puct_model || f->puct_prior == PCHIE_PRIOR_MODEL) ? PCHIE_PRIOR_SOURCE_MODEL_LOGITS : PCHIE_PRIOR_SOURCE_CURRENT_MIX;
}
void pchie_apply_gate_fail_closed(const int32_t *reject, size_t n_reject, pchie_prior_edge *edges, size_t n) {
    for (size_t i = 0; i < n; ++i)
        for (size_t k = 0; k < n_reject; ++k)
            if (edges[i].token == reject[k]) {
                edges[i].prior_q20 = 0;
                edges[i].fail_closed = true;
                break;
            }
}

/* ---- L4 BeliefState ---- */
bool pchie_action_mask_allowed(pchie_action_mask m, pchie_heading h) {
    switch (h) {
        case PCHIE_HEAD_N: return m.n;
        case PCHIE_HEAD_E: return m.e;
        case PCHIE_HEAD_S: return m.s;
        case PCHIE_HEAD_W: return m.w;
    }
    return false;
}
char pchie_bcell_char(pchie_bcell c) {
    switch (c) {
        case PCHIE_BCELL_FLOOR: return 'F';
        case PCHIE_BCELL_WALL: return 'W';
        case PCHIE_BCELL_PIT: return 'P';
        case PCHIE_BCELL_VISITED: return 'V';
        case PCHIE_BCELL_BUMPED: return 'B';
        default: return 'U';
    }
}
pchie_bcell pchie_bcell_from_char(char ch) {
    switch (ch) {
        case 'F': return PCHIE_BCELL_FLOOR;
        case 'W': return PCHIE_BCELL_WALL;
        case 'P': return PCHIE_BCELL_PIT;
        case 'V': return PCHIE_BCELL_VISITED;
        case 'B': return PCHIE_BCELL_BUMPED;
        default: return PCHIE_BCELL_UNKNOWN;
    }
}
void pchie_belief_init(pchie_belief *b) { memset(b, 0, sizeof *b); }
void pchie_belief_free(pchie_belief *b) {
    free(b->cells);
    free(b->revs);
    pchie_belief_init(b);
}
static bool kv_dup(pchie_kv_u32 **dst, size_t *cap, const pchie_kv_u32 *src, size_t n) {
    *dst = NULL;
    *cap = 0;
    if (!n) return true;
    *dst = malloc(n * sizeof **dst);
    if (!*dst) return false;
    memcpy(*dst, src, n * sizeof **dst);
    *cap = n;
    return true;
}
bool pchie_belief_copy(pchie_belief *dst, const pchie_belief *src) {
    pchie_belief_free(dst);
    *dst = *src;
    if (!kv_dup(&dst->cells, &dst->cap_cells, src->cells, src->n_cells) ||
        !kv_dup(&dst->revs, &dst->cap_revs, src->revs, src->n_revs)) {
        free(dst->cells);
        pchie_belief_init(dst);
        return false;
    }
    return true;
}
static uint64_t bkey(int32_t x, int32_t y) { return ((uint64_t)(uint32_t)x << 32) | (uint64_t)(uint32_t)y; }
static size_t kv_lower(const pchie_kv_u32 *a, size_t n, uint64_t k) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (a[mid].key < k) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}
static uint32_t *kv_slot(pchie_belief *b, pchie_kv_u32 **a, size_t *n, size_t *cap, uint64_t k) { /* map[k] */
    const size_t i = kv_lower(*a, *n, k);
    if (i < *n && (*a)[i].key == k) return &(*a)[i].v;
    if (*n == *cap) {
        const size_t c2 = *cap ? *cap * 2 : 16;
        pchie_kv_u32 *v = realloc(*a, c2 * sizeof *v);
        if (!v) { b->oom = true; return NULL; }
        *a = v;
        *cap = c2;
    }
    memmove(*a + i + 1, *a + i, (*n - i) * sizeof **a);
    (*a)[i].key = k;
    (*a)[i].v = 0;
    ++*n;
    return &(*a)[i].v;
}
static void set_cell(pchie_belief *b, int32_t x, int32_t y, pchie_bcell c) {
    uint32_t *s = kv_slot(b, &b->cells, &b->n_cells, &b->cap_cells, bkey(x, y));
    if (s) *s = (uint32_t)c;
}
static void bump_revisit(pchie_belief *b, int32_t x, int32_t y) {
    uint32_t *s = kv_slot(b, &b->revs, &b->n_revs, &b->cap_revs, bkey(x, y));
    if (s) *s += 1;
}
pchie_bcell pchie_belief_cell(const pchie_belief *b, int32_t x, int32_t y) {
    const uint64_t k = bkey(x, y);
    const size_t i = kv_lower(b->cells, b->n_cells, k);
    return (i < b->n_cells && b->cells[i].key == k) ? (pchie_bcell)b->cells[i].v : PCHIE_BCELL_UNKNOWN;
}
uint32_t pchie_belief_revisits(const pchie_belief *b, int32_t x, int32_t y) {
    const uint64_t k = bkey(x, y);
    const size_t i = kv_lower(b->revs, b->n_revs, k);
    return (i < b->n_revs && b->revs[i].key == k) ? b->revs[i].v : 0u;
}
void pchie_belief_observe(pchie_belief *b, const pchie_symbol_grid *g, pchie_pose at) {
    b->pose = at;
    if (g->radius < 0) return;
    const int32_t dim = 2 * g->radius + 1;
    if ((int32_t)g->n_cells != dim) return;
    for (int32_t r = 0; r < dim; ++r)
        if ((int32_t)strlen(g->cells[r]) != dim) return;
    for (int32_t r = 0; r < dim; ++r)
        for (int32_t c = 0; c < dim; ++c) {
            const int32_t x = at.x + (c - g->radius), y = at.y + (r - g->radius);
            const pchie_bcell seen = pchie_bcell_from_char(g->cells[r][c]);
            if (seen == PCHIE_BCELL_UNKNOWN) continue;
            if (x == at.x && y == at.y) {
                set_cell(b, x, y, PCHIE_BCELL_VISITED);
                bump_revisit(b, x, y);
            } else {
                const pchie_bcell cur = pchie_belief_cell(b, x, y);
                if (cur == PCHIE_BCELL_BUMPED && (seen == PCHIE_BCELL_FLOOR || seen == PCHIE_BCELL_VISITED)) continue;
                set_cell(b, x, y, seen == PCHIE_BCELL_VISITED ? PCHIE_BCELL_FLOOR : seen);
            }
        }
}
void pchie_belief_move_result(pchie_belief *b, int32_t action, pchie_move_outcome outcome) {
    if (b->terminal || action < 0 || action > 3) return;
    const pchie_heading h = (pchie_heading)action;
    b->pose.heading = h;
    const int32_t nx = b->pose.x + pchie_dx_of(h), ny = b->pose.y + pchie_dy_of(h);
    if (outcome == PCHIE_MOVE_BLOCKED) { set_cell(b, nx, ny, PCHIE_BCELL_BUMPED); return; }
    if (outcome == PCHIE_MOVE_FELL) { set_cell(b, nx, ny, PCHIE_BCELL_PIT); b->terminal = true; return; }
    b->pose.x = nx;
    b->pose.y = ny;
    set_cell(b, nx, ny, PCHIE_BCELL_VISITED);
    bump_revisit(b, nx, ny);
}
static bool blocked(const pchie_belief *b, pchie_heading h) {
    const pchie_bcell c = pchie_belief_cell(b, b->pose.x + pchie_dx_of(h), b->pose.y + pchie_dy_of(h));
    return c == PCHIE_BCELL_WALL || c == PCHIE_BCELL_PIT || c == PCHIE_BCELL_BUMPED;
}
pchie_action_mask pchie_belief_mask(const pchie_belief *b) {
    pchie_action_mask m = {!blocked(b, PCHIE_HEAD_N), !blocked(b, PCHIE_HEAD_E), !blocked(b, PCHIE_HEAD_S), !blocked(b, PCHIE_HEAD_W)};
    return m;
}
void pchie_belief_predict(const pchie_belief *b, pchie_pose p, char rows[3][4]) {
    for (int32_t r = 0; r < 3; ++r) {
        for (int32_t c = 0; c < 3; ++c) rows[r][c] = pchie_bcell_char(pchie_belief_cell(b, p.x + (c - 1), p.y + (r - 1)));
        rows[r][3] = '\0';
    }
    rows[1][1] = 'V';
}
static void put_u32(pchie_sha256_ctx *s, uint32_t v) {
    const uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    pchie_sha256_update(s, x, 4);
}
static void put_kv(pchie_sha256_ctx *s, const pchie_kv_u32 *a, size_t n) {
    put_u32(s, (uint32_t)n);
    for (size_t i = 0; i < n; ++i) {
        uint8_t k[8];
        for (int j = 0; j < 8; ++j) k[j] = (uint8_t)(a[i].key >> (8 * j));
        pchie_sha256_update(s, k, 8);
        put_u32(s, a[i].v);
    }
}
void pchie_belief_digest(const pchie_belief *b, uint8_t out[32]) {
    pchie_sha256_ctx s;
    pchie_sha256_init(&s);
    put_u32(&s, (uint32_t)b->pose.x);
    put_u32(&s, (uint32_t)b->pose.y);
    const uint8_t hb[2] = {(uint8_t)b->pose.heading, (uint8_t)(b->terminal ? 1 : 0)};
    pchie_sha256_update(&s, hb, 2);
    put_kv(&s, b->cells, b->n_cells);
    put_kv(&s, b->revs, b->n_revs);
    pchie_sha256_final(&s, out);
}

/* ---- CrutchAudit ---- */
bool pchie_crutch_note_world_read(pchie_crutch_audit *a, const char *api) {
    if (!a->on) return true;
    a->violated = true;
    snprintf(a->msg, sizeof a->msg, "CRUTCH_VIOLATION: %s", api ? api : "world-read");
    return false;
}

/* ---- L5 Options ---- */
bool pchie_option_add(pchie_option_registry *r, const pchie_option_spec *s) {
    if (!pchie_option_id_reserved(s->id)) { r->err = "option id outside reserved range"; return false; }
    if (!s->name || !s->can_start || !s->next_primitive || !s->should_stop) { r->err = "option spec incomplete"; return false; }
    if (s->max_steps == 0 || s->max_steps > 16) { r->err = "option max_steps out of range"; return false; }
    for (size_t i = 0; i < r->n; ++i)
        if (r->specs[i].id == s->id) { r->err = "duplicate option id"; return false; }
    if (r->n == sizeof r->specs / sizeof r->specs[0]) { r->err = "option registry full"; return false; } /* C port bound */
    r->specs[r->n++] = *s;
    r->err = "";
    return true;
}
pchie_option_result pchie_run_option(const pchie_option_spec *spec, const pchie_belief *b, const int32_t *reject, size_t n_reject) {
    pchie_option_result r;
    memset(&r, 0, sizeof r);
    r.start = b->pose;
    if (!spec->can_start || !spec->can_start(b)) { r.stop = PCHIE_OPT_BELIEF; return r; }
    int32_t acc[16];
    size_t n = 0;
    for (uint32_t step = 0; step < spec->max_steps; ++step) {
        if (spec->should_stop && spec->should_stop(b, step) && step > 0) { r.stop = PCHIE_OPT_BELIEF; break; }
        const int32_t prim = spec->next_primitive ? spec->next_primitive(b, step) : -1;
        if (prim < 0) { r.stop = PCHIE_OPT_NO_PRIMITIVE; break; }
        bool rejected = false;
        for (size_t k = 0; k < n_reject; ++k)
            if (reject[k] == prim) rejected = true;
        if (rejected) {
            r.stop = PCHIE_OPT_GATE_REJECT;
            r.ok = false;
            r.end = r.start;
            r.steps = 0;
            r.n_committed = 0;
            return r;
        }
        if (n < 16) acc[n++] = prim;
        r.steps = (uint32_t)n;
        if (step + 1 == spec->max_steps) r.stop = PCHIE_OPT_CAP;
    }
    memcpy(r.committed, acc, n * sizeof *acc);
    r.n_committed = n;
    r.end = b->pose;
    r.ok = r.stop != PCHIE_OPT_GATE_REJECT;
    return r;
}
static pchie_bcell ahead(const pchie_belief *b) {
    return pchie_belief_cell(b, b->pose.x + pchie_dx_of(b->pose.heading), b->pose.y + pchie_dy_of(b->pose.heading));
}
static int open_dirs(const pchie_belief *b, pchie_heading *out, size_t cap) {
    const pchie_action_mask m = pchie_belief_mask(b);
    int n = 0;
    for (int h = 0; h < 4; ++h) {
        if (!pchie_action_mask_allowed(m, (pchie_heading)h)) continue;
        if (out && (size_t)n < cap) out[n] = (pchie_heading)h;
        ++n;
    }
    return n;
}
bool pchie_option_corridor_ahead(const pchie_belief *b) {
    const pchie_heading left = (pchie_heading)(((int)b->pose.heading + 3) % 4), right = (pchie_heading)(((int)b->pose.heading + 1) % 4);
    const pchie_bcell L = pchie_belief_cell(b, b->pose.x + pchie_dx_of(left), b->pose.y + pchie_dy_of(left));
    const pchie_bcell R = pchie_belief_cell(b, b->pose.x + pchie_dx_of(right), b->pose.y + pchie_dy_of(right));
    const bool side_wall = (L == PCHIE_BCELL_WALL || L == PCHIE_BCELL_BUMPED) && (R == PCHIE_BCELL_WALL || R == PCHIE_BCELL_BUMPED);
    const pchie_bcell A = ahead(b);
    return side_wall && A != PCHIE_BCELL_WALL && A != PCHIE_BCELL_BUMPED && A != PCHIE_BCELL_PIT;
}
static bool can_follow(const pchie_belief *b) { return pchie_option_corridor_ahead(b); }
static int32_t next_follow(const pchie_belief *b, uint32_t s) { (void)s; return pchie_option_corridor_ahead(b) ? (int32_t)b->pose.heading : -1; }
static bool stop_follow(const pchie_belief *b, uint32_t s) { (void)s; return !pchie_option_corridor_ahead(b); }
static bool can_turn(const pchie_belief *b) { pchie_heading t[4]; return open_dirs(b, t, 4) >= 1; }
static int32_t next_turn(const pchie_belief *b, uint32_t s) {
    (void)s;
    pchie_heading t[4];
    const int n = open_dirs(b, t, 4);
    if (n <= 0) return -1;
    for (int i = 0; i < n; ++i)
        if (t[i] != b->pose.heading) return (int32_t)t[i];
    return (int32_t)t[0];
}
static bool stop_step1(const pchie_belief *b, uint32_t s) { (void)b; return s >= 1; }
static bool can_backout(const pchie_belief *b) { pchie_heading t[4]; return open_dirs(b, t, 4) <= 1; }
static int32_t next_backout(const pchie_belief *b, uint32_t s) {
    (void)s;
    const pchie_heading around = (pchie_heading)(((int)b->pose.heading + 2) % 4);
    if (pchie_action_mask_allowed(pchie_belief_mask(b), around)) return (int32_t)around;
    pchie_heading t[4];
    const int n = open_dirs(b, t, 4);
    return n > 0 ? (int32_t)t[0] : -1;
}
static int32_t probe_dir(const pchie_belief *b) {
    const pchie_action_mask m = pchie_belief_mask(b);
    for (int h = 0; h < 4; ++h)
        if (pchie_action_mask_allowed(m, (pchie_heading)h) &&
            pchie_belief_cell(b, b->pose.x + pchie_dx_of((pchie_heading)h), b->pose.y + pchie_dy_of((pchie_heading)h)) == PCHIE_BCELL_UNKNOWN)
            return h;
    return -1;
}
static bool can_probe(const pchie_belief *b) { return probe_dir(b) >= 0; }
static int32_t next_probe(const pchie_belief *b, uint32_t s) { (void)s; return probe_dir(b); }
pchie_option_spec pchie_spec_follow_corridor(void) {
    pchie_option_spec s = {PCHIE_OPT_FOLLOW_CORRIDOR, "FollowCorridor", can_follow, next_follow, stop_follow, 8};
    return s;
}
pchie_option_spec pchie_spec_turn(void) {
    pchie_option_spec s = {PCHIE_OPT_TURN_AND_REOBSERVE, "TurnAndReobserve", can_turn, next_turn, stop_step1, 1};
    return s;
}
pchie_option_spec pchie_spec_backout(void) {
    pchie_option_spec s = {PCHIE_OPT_BACK_OUT, "BackOutOfDeadEnd", can_backout, next_backout, stop_step1, 2};
    return s;
}
pchie_option_spec pchie_spec_probe(void) {
    pchie_option_spec s = {PCHIE_OPT_PROBE_UNKNOWN, "ProbeUnknown", can_probe, next_probe, stop_step1, 1};
    return s;
}

/* ---- L6 SymbolicPlanner ---- */
static bool is_opposite(int32_t a, int32_t b) {
    if (a < 0 || a > 3 || b < 0 || b > 3) return false;
    return ((a + 2) % 4) == b;
}
pchie_verifier_result pchie_thin_verifier_check(const pchie_rl_proposal *prop, const pchie_belief *b) {
    pchie_verifier_result r = {PCHIE_VERDICT_COHERENT, PCHIE_REASON_LEGAL_UNDER_BELIEF, Q20};
    if (prop->n_steps >= 2 && is_opposite(prop->steps[0], prop->steps[1])) {
        r.v = PCHIE_VERDICT_INCOHERENT;
        r.reason_bits = PCHIE_REASON_IMMEDIATE_LOOP;
        r.score_q20 = 0;
        return r;
    }
    pchie_pose p = b->pose;
    for (size_t i = 0; i < prop->n_steps; ++i) {
        const int32_t a = prop->steps[i];
        if (a < 0 || a > 3) continue;
        const pchie_heading h = (pchie_heading)a;
        const int32_t nx = p.x + pchie_dx_of(h), ny = p.y + pchie_dy_of(h);
        const pchie_bcell c = pchie_belief_cell(b, nx, ny);
        if (c == PCHIE_BCELL_WALL || c == PCHIE_BCELL_BUMPED) {
            r.v = PCHIE_VERDICT_INCOHERENT; r.reason_bits = PCHIE_REASON_INTO_KNOWN_WALL; r.score_q20 = 0;
            return r;
        }
        if (c == PCHIE_BCELL_PIT) {
            r.v = PCHIE_VERDICT_INCOHERENT; r.reason_bits = PCHIE_REASON_INTO_KNOWN_PIT; r.score_q20 = 0;
            return r;
        }
        if (c == PCHIE_BCELL_UNKNOWN) r.reason_bits |= PCHIE_REASON_EXPLORES_UNKNOWN;
        p.x = nx;
        p.y = ny;
        p.heading = h;
    }
    return r;
}
int32_t pchie_apply_verdict(int32_t prior_q20, pchie_verifier_result vr, pchie_verifier_mode mode) {
    if (prior_q20 < 0) prior_q20 = 0;
    if (mode == PCHIE_VERIFIER_RECORD) return prior_q20;
    if (vr.v == PCHIE_VERDICT_INCOHERENT) return 0;
    if (vr.v == PCHIE_VERDICT_UNCERTAIN || vr.v == PCHIE_VERDICT_ESCALATE) {
        const int32_t down = vr.score_q20 < prior_q20 ? vr.score_q20 : prior_q20;
        return down < 0 ? 0 : down;
    }
    return prior_q20;
}
pchie_rl_proposal pchie_stub_symbolic_propose(const pchie_belief *b) {
    pchie_rl_proposal p;
    memset(&p, 0, sizeof p);
    p.src = PCHIE_PSRC_SYMBOLIC;
    p.rationale_label = "STUB_AWAITING_JD_REVIEW";
    const pchie_action_mask m = pchie_belief_mask(b);
    for (int h = 0; h < 4; ++h)
        if (pchie_action_mask_allowed(m, (pchie_heading)h)) {
            p.steps[0] = h;
            p.n_steps = 1;
            p.prior_q20 = Q20 / 4;
            return p;
        }
    return p;
}

/* ---- HashMoveRecord ---- */
bool pchie_hash_move_jsonl(const pchie_hash_move *r, pchie_buf *o) {
    o->len = 0;
    const char *k[10] = {"run_id", "log", "token", "variable", "old_value", "new_value", "baseline", "change_id", "cause", "attribution"};
    const char *v[10] = {r->run_id, r->log, r->token, r->variable, r->old_value, r->new_value, r->baseline, r->change_id, r->cause, r->attribution};
    bool ok = pchie_buf_append_str(o, "{");
    for (int i = 0; ok && i < 10; ++i)
        ok = pchie_buf_printf(o, "\"%s\":\"", k[i]) && pchie_rl_json_escape(o, v[i] ? v[i] : "") && pchie_buf_append_str(o, "\",");
    return ok && pchie_buf_printf(o, "\"official_token\":%s}", r->official_token ? "true" : "false");
}
bool pchie_append_hash_move(const char *path, const pchie_hash_move *r, char *err, size_t cap) {
    if (cap) err[0] = '\0';
    if (!path || !(strstr(path, "/scratch/rl/") || strstr(path, "\\scratch\\rl\\"))) {
        snprintf(err, cap, "hash-move log must live under scratch/rl/ (official chain refused)");
        return false;
    }
    FILE *f = fopen(path, "ab");
    if (!f) {
        snprintf(err, cap, "cannot open hash-move log: %s", path);
        return false;
    }
    pchie_buf o;
    pchie_buf_init(&o);
    bool ok = pchie_hash_move_jsonl(r, &o) && pchie_buf_append_str(&o, "\n") && fwrite(o.data, 1, o.len, f) == o.len;
    ok = (fclose(f) == 0) && ok;
    pchie_buf_free(&o);
    if (!ok) snprintf(err, cap, "write failed");
    return ok;
}
size_t pchie_hash_move_count(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = 0, len = 0;
    int c;
    while ((c = fgetc(f)) != EOF) {
        if (c == '\n') { if (len) ++n; len = 0; }
        else ++len;
    }
    if (len) ++n;
    fclose(f);
    return n;
}

/* ---- DecisionTupleVerify ---- */
/* tv_grab: value span after "key": (quoted string, [list] contents, or bare up to , or }). */
static bool tv_grab(const char *line, const char *key, const char **s, size_t *n) {
    char k[48];
    snprintf(k, sizeof k, "\"%s\":", key);
    const char *p = strstr(line, k);
    *s = "";
    *n = 0;
    if (!p) return false;
    p += strlen(k);
    if (*p == '"') {
        const char *e = strchr(p + 1, '"');
        if (!e) return false;
        *s = p + 1; *n = (size_t)(e - p - 1);
        return true;
    }
    if (*p == '[') {
        const char *e = strchr(p, ']');
        if (!e) return false;
        *s = p + 1; *n = (size_t)(e - p - 1);
        return true;
    }
    const char *e = strpbrk(p, ",}");
    if (!e) return false;
    *s = p; *n = (size_t)(e - p);
    return true;
}
static bool tv_int(const char *s, size_t n, int64_t *v) {
    if (n == 0) return false;
    char *t = malloc(n + 1);
    if (!t) return false;
    memcpy(t, s, n);
    t[n] = '\0';
    char *end = NULL;
    *v = strtoll(t, &end, 10);
    const bool ok = end && *end == '\0';
    free(t);
    return ok;
}
static bool tv_list(const char *s, size_t n, int32_t **out, size_t *cnt) {
    *out = NULL;
    *cnt = 0;
    if (n == 0) return true;
    size_t cap = 1;
    for (size_t i = 0; i < n; ++i) cap += s[i] == ',';
    *out = malloc(cap * sizeof **out);
    if (!*out) return false;
    size_t a = 0;
    for (size_t i = 0; i <= n; ++i)
        if (i == n || s[i] == ',') {
            if (i == n && i == a) break; /* getline: a trailing empty piece is not read */
            int64_t v = 0;
            if (!tv_int(s + a, i - a, &v)) return false;
            (*out)[(*cnt)++] = (int32_t)v;
            a = i + 1;
        }
    return true;
}
static bool parse_tuple_line(const char *line, pchie_decision_tuple *t, uint8_t seal[32]) {
    const char *s;
    size_t n;
    int64_t v = 0;
    tv_grab(line, "state_hash", &s, &n);
    if (!pchie_rl_from_hex32(s, n, t->state_hash)) return false;
    if (!strstr(line, "\"options\":[")) return false;
    tv_grab(line, "options", &s, &n);
    if (!tv_list(s, n, &t->options, &t->n_options)) return false;
    if (!strstr(line, "\"distribution_q20\":[")) return false;
    tv_grab(line, "distribution_q20", &s, &n);
    if (!tv_list(s, n, &t->distribution_q20, &t->n_distribution)) return false;
    tv_grab(line, "decision_token", &s, &n);
    if (!tv_int(s, n, &v)) return false;
    t->decision = (int32_t)v;
    tv_grab(line, "confidence_q20", &s, &n);
    if (!tv_int(s, n, &v)) return false;
    t->confidence_q20 = (int32_t)v;
    tv_grab(line, "weights_hash", &s, &n);
    if (!pchie_rl_from_hex32(s, n, t->weights_hash)) return false;
    tv_grab(line, "blank_control", &s, &n);
    if (!tv_int(s, n, &v)) return false;
    t->blank_control_decision = (int32_t)v;
    tv_grab(line, "verifier", &s, &n);
    if (!tv_int(s, n, &v) || v < 0 || v > 255) return false;
    t->verifier_verdict = (uint8_t)v;
    tv_grab(line, "seal", &s, &n);
    return pchie_rl_from_hex32(s, n, seal);
}
pchie_tuple_verify_result pchie_verify_tuple_log(const char *path, const char *expected_head_hex) {
    pchie_tuple_verify_result r;
    memset(&r, 0, sizeof r);
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(r.first_error, sizeof r.first_error, "cannot open %s", path);
        return r;
    }
    pchie_rl_side_chain chain;
    pchie_rl_chain_reset(&chain);
    pchie_buf line;
    pchie_buf_init(&line);
    int c = 0;
    while (c != EOF) {
        line.len = 0;
        bool got = false;
        while ((c = fgetc(f)) != EOF && c != '\n') {
            const uint8_t ch = (uint8_t)c;
            pchie_buf_append(&line, &ch, 1);
            got = true;
        }
        if (!got && c == EOF) break; /* getline: no line after the last newline */
        if (line.len && line.data[line.len - 1] == '\r') --line.len;
        ++r.lines;
        pchie_rl_chain_append(&chain, line.data, line.len);
        pchie_decision_tuple t;
        pchie_decision_tuple_init(&t);
        uint8_t seal[32];
        if (!parse_tuple_line(pchie_buf_cstr(&line), &t, seal)) {
            ++r.parse_fail;
            if (!r.first_error[0]) snprintf(r.first_error, sizeof r.first_error, "parse fail at line %zu", r.lines);
        } else if (pchie_tuple_rehashes_to(&t, seal)) {
            ++r.seal_pass;
        } else {
            ++r.seal_fail;
            if (!r.first_error[0]) snprintf(r.first_error, sizeof r.first_error, "seal mismatch at line %zu", r.lines);
        }
        pchie_decision_tuple_free(&t);
    }
    pchie_buf_free(&line);
    fclose(f);
    pchie_rl_to_hex(chain.head, 32, r.head_hex);
    r.head_match = !expected_head_hex || !*expected_head_hex || strcmp(expected_head_hex, r.head_hex) == 0;
    if (!r.head_match && !r.first_error[0]) snprintf(r.first_error, sizeof r.first_error, "side-chain head mismatch");
    r.ok = r.lines > 0 && r.parse_fail == 0 && r.seal_fail == 0 && r.head_match;
    return r;
}

/* ---- L6 LabelSchema ---- */
static void strv_free(pchie_strv *v) {
    for (size_t i = 0; i < v->n; ++i) free(v->v[i]);
    free(v->v);
    v->v = NULL;
    v->n = 0;
}
void pchie_label_free(pchie_label *e) {
    char **s[] = {&e->example_id, &e->status, &e->schema_version, &e->world, &e->subgoal, &e->proposal_source,
                  &e->coherence_label, &e->preferred_method, &e->labeler, &e->reviewed_by, &e->notes, &e->label_hash};
    for (size_t i = 0; i < sizeof s / sizeof s[0]; ++i) free(*s[i]);
    strv_free(&e->cells);
    strv_free(&e->history_tail);
    strv_free(&e->proposed_plan);
    strv_free(&e->reason_codes);
    memset(e, 0, sizeof *e);
}
static bool jq(pchie_buf *o, const char *s) {
    return pchie_buf_append_str(o, "\"") && pchie_rl_json_escape(o, s ? s : "") && pchie_buf_append_str(o, "\"");
}
static bool jarr(pchie_buf *o, const pchie_strv *v) {
    bool ok = pchie_buf_append_str(o, "[");
    for (size_t i = 0; ok && i < v->n; ++i) ok = (!i || pchie_buf_append_str(o, ",")) && jq(o, v->v[i]);
    return ok && pchie_buf_append_str(o, "]");
}
static char heading_char(pchie_heading h) { return h == PCHIE_HEAD_E ? 'E' : h == PCHIE_HEAD_S ? 'S' : h == PCHIE_HEAD_W ? 'W' : 'N'; }
bool pchie_label_canonical_json(const pchie_label *e, pchie_buf *o) {
    o->len = 0;
    const char hs[2] = {heading_char(e->pose.heading), 0};
    bool ok = pchie_buf_append_str(o, "{\"example_id\":") && jq(o, e->example_id) && pchie_buf_append_str(o, ",\"status\":") &&
              jq(o, e->status) && pchie_buf_append_str(o, ",\"schema_version\":") && jq(o, e->schema_version) &&
              pchie_buf_append_str(o, ",\"world\":") && jq(o, e->world) &&
              pchie_buf_printf(o, ",\"observation\":{\"radius\":%d,\"cells\":", e->radius) && jarr(o, &e->cells) &&
              pchie_buf_printf(o, ",\"pose\":{\"x\":%d,\"y\":%d,\"heading\":", e->pose.x, e->pose.y) && jq(o, hs) &&
              pchie_buf_append_str(o, "}},\"subgoal\":") && jq(o, e->subgoal) && pchie_buf_append_str(o, ",\"history_tail\":") &&
              jarr(o, &e->history_tail) && pchie_buf_append_str(o, ",\"proposed_plan\":") && jarr(o, &e->proposed_plan) &&
              pchie_buf_append_str(o, ",\"proposal_source\":") && jq(o, e->proposal_source) &&
              pchie_buf_append_str(o, ",\"coherence_label\":") && jq(o, e->coherence_label) &&
              pchie_buf_append_str(o, ",\"reason_codes\":") && jarr(o, &e->reason_codes) && pchie_buf_append_str(o, ",");
    if (e->preferred_method_is_null) ok = ok && pchie_buf_append_str(o, "\"preferred_method\":null,");
    else ok = ok && pchie_buf_append_str(o, "\"preferred_method\":") && jq(o, e->preferred_method) && pchie_buf_append_str(o, ",");
    ok = ok && pchie_buf_append_str(o, "\"labeler\":") && jq(o, e->labeler) && pchie_buf_append_str(o, ",");
    if (e->reviewed_by_is_null) ok = ok && pchie_buf_append_str(o, "\"reviewed_by\":null,");
    else ok = ok && pchie_buf_append_str(o, "\"reviewed_by\":") && jq(o, e->reviewed_by) && pchie_buf_append_str(o, ",");
    return ok && pchie_buf_append_str(o, "\"notes\":") && jq(o, e->notes) && pchie_buf_append_str(o, "}");
}
bool pchie_label_hash_hex(const pchie_label *e, char out[65]) {
    pchie_buf b;
    pchie_buf_init(&b);
    const bool ok = pchie_label_canonical_json(e, &b);
    if (ok) {
        uint8_t h[32];
        pchie_sha256(b.data, b.len, h);
        pchie_rl_to_hex(h, 32, out);
    }
    pchie_buf_free(&b);
    return ok;
}
static char *span_dup(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (d) { memcpy(d, s, n); d[n] = '\0'; }
    return d;
}
/* The extractors mirror LabelSchema.cpp's: first match of "key": in the whitespace-stripped text. */
static const char *after_key(const char *t, const char *key) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(t, pat);
    return p ? p + strlen(pat) : NULL;
}
static bool extract_string(const char *t, const char *key, char **out, bool *is_null) {
    const char *p = after_key(t, key);
    if (!p) return false;
    if (is_null) *is_null = false;
    if (strncmp(p, "null", 4) == 0) {
        free(*out);
        *out = span_dup("", 0);
        if (is_null) *is_null = true;
        return *out != NULL;
    }
    if (*p != '"') return false;
    ++p;
    pchie_buf v;
    pchie_buf_init(&v);
    while (*p) {
        char c = *p++;
        if (c == '\\') {
            if (!*p) break;
            const char e = *p++;
            const char r = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;
            pchie_buf_append(&v, &r, 1);
        } else if (c == '"') {
            free(*out);
            *out = span_dup(v.data ? (const char *)v.data : "", v.len);
            pchie_buf_free(&v);
            return *out != NULL;
        } else {
            pchie_buf_append(&v, &c, 1);
        }
    }
    pchie_buf_free(&v);
    return false;
}
static bool extract_int(const char *t, const char *key, int32_t *out) {
    const char *p = after_key(t, key);
    if (!p) return false;
    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    if (!isdigit((unsigned char)*p)) return false;
    int32_t v = 0;
    while (isdigit((unsigned char)*p)) { v = (int32_t)((uint32_t)v * 10u + (uint32_t)(*p - '0')); ++p; }
    *out = neg ? -v : v;
    return true;
}
static bool strv_push(pchie_strv *v, const char *s, size_t n) {
    char **a = realloc(v->v, (v->n + 1) * sizeof *a);
    if (!a) return false;
    v->v = a;
    if (!(v->v[v->n] = span_dup(s, n))) return false;
    ++v->n;
    return true;
}
static bool extract_string_array(const char *t, const char *key, pchie_strv *out) {
    const char *p = after_key(t, key);
    if (!p || *p != '[') return false;
    ++p;
    strv_free(out);
    while (*p && *p != ']') {
        if (*p == ',') { ++p; continue; }
        if (*p != '"') return false;
        ++p;
        pchie_buf v;
        pchie_buf_init(&v);
        bool closed = false;
        while (*p) {
            const char c = *p++;
            if (c == '\\') {
                if (!*p) { pchie_buf_free(&v); return false; }
                pchie_buf_append(&v, p++, 1);
            } else if (c == '"') {
                closed = true;
                break;
            } else {
                pchie_buf_append(&v, &c, 1);
            }
        }
        if (closed && !strv_push(out, v.data ? (const char *)v.data : "", v.len)) { pchie_buf_free(&v); return false; }
        pchie_buf_free(&v);
    }
    return *p == ']';
}
static char *slice_object(const char *t, const char *key) {
    const char *p = after_key(t, key);
    if (!p || *p != '{') return NULL;
    int depth = 0;
    for (const char *b = p; *p; ++p) {
        if (*p == '{') ++depth;
        else if (*p == '}' && --depth == 0) return span_dup(b, (size_t)(p - b + 1));
    }
    return NULL;
}
bool pchie_parse_label_json(const char *text, size_t n, pchie_label *out, const char **err) {
    *err = "";
    pchie_label_free(out);
    out->schema_version = span_dup(PCHIE_LABEL_SCHEMA_VERSION, strlen(PCHIE_LABEL_SCHEMA_VERSION));
    out->radius = 1;
    out->reviewed_by_is_null = true;
    char *t = malloc(n + 1);
    if (!t) { *err = "out of memory"; return false; }
    size_t k = 0;
    bool in_str = false, esc = false;
    for (size_t i = 0; i < n; ++i) {
        const char c = text[i];
        if (in_str) {
            t[k++] = c;
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') in_str = false;
        } else if (c == '"') {
            in_str = true;
            t[k++] = c;
        } else if (!isspace((unsigned char)c)) {
            t[k++] = c;
        }
    }
    t[k] = '\0'; /* a NUL inside the file ends the text here; the C++ keeps scanning past it (never in a valid label) */
    bool ok = false;
    char *obs = NULL, *pose = NULL, *hs = NULL;
    bool pn = false, rn = false;
    if (!extract_string(t, "example_id", &out->example_id, NULL) || !extract_string(t, "status", &out->status, NULL) ||
        !extract_string(t, "schema_version", &out->schema_version, NULL) || !extract_string(t, "world", &out->world, NULL) ||
        !extract_string(t, "subgoal", &out->subgoal, NULL) || !extract_string(t, "proposal_source", &out->proposal_source, NULL) ||
        !extract_string(t, "coherence_label", &out->coherence_label, NULL) || !extract_string(t, "labeler", &out->labeler, NULL) ||
        !extract_string(t, "notes", &out->notes, NULL)) { *err = "missing required string field"; goto done; }
    if (!extract_string(t, "preferred_method", &out->preferred_method, &pn)) { *err = "preferred_method"; goto done; }
    out->preferred_method_is_null = pn;
    if (!extract_string(t, "reviewed_by", &out->reviewed_by, &rn)) { *err = "reviewed_by"; goto done; }
    out->reviewed_by_is_null = rn;
    if (!extract_string_array(t, "history_tail", &out->history_tail) || !extract_string_array(t, "proposed_plan", &out->proposed_plan) ||
        !extract_string_array(t, "reason_codes", &out->reason_codes)) { *err = "missing array field"; goto done; }
    obs = slice_object(t, "observation");
    if (!obs) { *err = "observation"; goto done; }
    if (!extract_int(obs, "radius", &out->radius) || !extract_string_array(obs, "cells", &out->cells)) { *err = "observation.cells/radius"; goto done; }
    pose = slice_object(obs, "pose");
    if (!pose || !extract_int(pose, "x", &out->pose.x) || !extract_int(pose, "y", &out->pose.y)) { *err = "observation.pose"; goto done; }
    if (!extract_string(pose, "heading", &hs, NULL) || !hs[0] || hs[1] || !strchr("NESW", hs[0])) { *err = "observation.pose.heading"; goto done; }
    out->pose.heading = hs[0] == 'N' ? PCHIE_HEAD_N : hs[0] == 'E' ? PCHIE_HEAD_E : hs[0] == 'S' ? PCHIE_HEAD_S : PCHIE_HEAD_W;
    extract_string(t, "label_hash", &out->label_hash, NULL); /* optional at parse */
    ok = true;
done:
    free(hs);
    free(pose);
    free(obs);
    free(t);
    return ok;
}
static void load_path(const char *path, pchie_label_load *r) {
    memset(r, 0, sizeof *r);
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(r->err, sizeof r->err, "cannot open %s", path); return; }
    pchie_buf b;
    pchie_buf_init(&b);
    char chunk[4096];
    size_t got;
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) pchie_buf_append(&b, chunk, got);
    fclose(f);
    const char *e = "";
    const bool parsed = pchie_parse_label_json(b.data ? (const char *)b.data : "", b.len, &r->example, &e);
    pchie_buf_free(&b);
    if (!parsed) { snprintf(r->err, sizeof r->err, "%s", e); return; }
    if (strcmp(r->example.schema_version, PCHIE_LABEL_SCHEMA_VERSION) != 0) { snprintf(r->err, sizeof r->err, "schema_version mismatch"); return; }
    char expect[65];
    if (!pchie_label_hash_hex(&r->example, expect)) { snprintf(r->err, sizeof r->err, "out of memory"); return; }
    if (r->example.label_hash && r->example.label_hash[0] && strcmp(r->example.label_hash, expect) != 0) {
        snprintf(r->err, sizeof r->err, "label_hash mismatch for %s", r->example.example_id);
        return;
    }
    free(r->example.label_hash);
    r->example.label_hash = span_dup(expect, 64);
    r->ok = true;
}
void pchie_load_label_file(const char *path, pchie_label_load *r) { load_path(path, r); }
void pchie_load_label_for_run(const char *path, pchie_label_load *r) {
    load_path(path, r);
    if (!r->ok) return;
    const char *s = r->example.status;
    if (strcmp(s, PCHIE_LABEL_STUB) == 0 || strcmp(s, PCHIE_LABEL_UNREVIEWED) == 0 || strcmp(s, PCHIE_LABEL_REJECTED) == 0) {
        r->ok = false;
        snprintf(r->err, sizeof r->err, "label %s status=%s is not for any run (stubs await review)", r->example.example_id, s);
    }
}
