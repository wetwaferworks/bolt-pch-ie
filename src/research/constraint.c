/* Bolt PCHIE (C port) - ConstraintSolver + OwnMapPlans (7227c05). See include/pchie_c/constraint.h. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "pchie_c/constraint.h"
#include "pchie_c/harness.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define PCHIE_POPEN _popen
#define PCHIE_PCLOSE _pclose
#else
#define PCHIE_POPEN popen
#define PCHIE_PCLOSE pclose
#endif

pchie_gate_answer pchie_gate_door_solve(const pchie_trace_l1_task *task) {
    pchie_gate_answer a;
    memset(&a, 0, sizeof a);
    a.component = "";
    const char *names[] = {PCHIE_DIVIDOR_NAME, PCHIE_MULTIPLEXOR_NAME};
    for (int i = 0; i < 2; ++i) {
        pchie_trace_circuit c = pchie_trace_circuit_init();
        c.component = names[i];
        c.facing = task->facing;
        c.south = task->south;
        c.west = task->west;
        c.east = task->east;
        c.north = 0;
        if (pchie_trace_grade_circuit(&c, task->goal).pass) a.all[a.n_all++] = names[i];
    }
    a.solvable = a.n_all > 0;
    if (a.solvable) a.component = a.all[0];
    return a;
}

bool pchie_gate_door_smt2(const pchie_trace_l1_task *t, pchie_buf *out) {
    out->len = 0;
    int back = t->south;
    switch (t->facing) {
        case PCHIE_FACE_NORTH: back = t->south; break;
        case PCHIE_FACE_SOUTH: back = 0; break;
        case PCHIE_FACE_EAST: back = t->west; break;
        case PCHIE_FACE_WEST: back = t->east; break;
    }
    const bool ports_ok =
        pchie_trace_strength_ok(t->south) && pchie_trace_strength_ok(t->west) && pchie_trace_strength_ok(t->east);
    const bool mux_ok = (t->facing == PCHIE_FACE_NORTH && ports_ok);
    return pchie_buf_printf(out,
                            "(set-logic QF_LIA)\n"
                            "(declare-const comp Int)\n"
                            "(assert (or (= comp 0) (= comp 1)))\n"
                            "(define-fun south () Int %d)\n"
                            "(define-fun west () Int %d)\n"
                            "(define-fun east () Int %d)\n"
                            "(define-fun back () Int %d)\n"
                            "(define-fun mux_ok () Bool %s)\n"
                            "(define-fun div_ok () Bool (and (>= back %d) (<= back %d)))\n"
                            "(assert (=> (= comp 0) (and div_ok (= (div back 2) %d))))\n"
                            "(assert (=> (= comp 1) (and mux_ok (= (ite (> east 0) west south) %d))))\n"
                            "(check-sat)\n(get-value (comp))\n",
                            t->south, t->west, t->east, back, mux_ok ? "true" : "false", PCHIE_TRACE_STRENGTH_MIN,
                            PCHIE_TRACE_STRENGTH_MAX, t->goal, t->goal);
}

void pchie_gated_graph_init(pchie_gated_graph *g) { memset(g, 0, sizeof *g); }
void pchie_gated_graph_free(pchie_gated_graph *g) {
    if (!g) return;
    free(g->edges);
    free(g->keys);
    memset(g, 0, sizeof *g);
}
bool pchie_gated_graph_add_edge(pchie_gated_graph *g, int a, int b, int door) {
    if (g->n_edges == g->cap_edges) {
        const size_t c = g->cap_edges ? g->cap_edges * 2 : 8;
        pchie_gated_edge *p = realloc(g->edges, c * sizeof *p);
        if (!p) return false;
        g->edges = p;
        g->cap_edges = c;
    }
    g->edges[g->n_edges++] = (pchie_gated_edge){a, b, door};
    return true;
}
bool pchie_gated_graph_add_key(pchie_gated_graph *g, int node, int door) {
    if (g->n_keys == g->cap_keys) {
        const size_t c = g->cap_keys ? g->cap_keys * 2 : 4;
        pchie_key_spot *p = realloc(g->keys, c * sizeof *p);
        if (!p) return false;
        g->keys = p;
        g->cap_keys = c;
    }
    g->keys[g->n_keys++] = (pchie_key_spot){node, door};
    return true;
}
bool pchie_gated_graph_copy(pchie_gated_graph *dst, const pchie_gated_graph *src) {
    pchie_gated_graph_free(dst);
    pchie_gated_graph_init(dst);
    dst->nodes = src->nodes;
    dst->start = src->start;
    dst->goal = src->goal;
    dst->doors = src->doors;
    for (size_t i = 0; i < src->n_edges; ++i)
        if (!pchie_gated_graph_add_edge(dst, src->edges[i].a, src->edges[i].b, src->edges[i].door)) return false;
    for (size_t i = 0; i < src->n_keys; ++i)
        if (!pchie_gated_graph_add_key(dst, src->keys[i].node, src->keys[i].door)) return false;
    return true;
}

void pchie_gated_plan_init(pchie_gated_plan *p) { memset(p, 0, sizeof *p); }
void pchie_gated_plan_free(pchie_gated_plan *p) {
    if (!p) return;
    free(p->actions);
    memset(p, 0, sizeof *p);
}

typedef struct { int node; uint32_t keys, open; } gstate;
typedef struct { gstate from; pchie_plan_action act; } gcame;
static void pack_st(const gstate *s, uint64_t *hi, uint64_t *lo) {
    *hi = (uint64_t)(uint32_t)s->node;
    *lo = ((uint64_t)s->keys << 32) | s->open;
}
static bool same_st(const gstate *a, const gstate *b) {
    return a->node == b->node && a->keys == b->keys && a->open == b->open;
}
static bool touches_door(const pchie_gated_graph *g, int node, int door) {
    for (size_t i = 0; i < g->n_edges; ++i)
        if (g->edges[i].door == door && (g->edges[i].a == node || g->edges[i].b == node)) return true;
    return false;
}

pchie_gated_plan pchie_gated_graph_solve(const pchie_gated_graph *g) {
    pchie_gated_plan plan;
    pchie_gated_plan_init(&plan);
    if (g->nodes <= 0 || g->doors < 0 || g->doors > 8 || g->start < 0 || g->start >= g->nodes) return plan;
    pchie_kmap seen;
    pchie_kmap_init(&seen, sizeof(gcame));
    gstate *q = NULL;
    size_t qn = 0, qcap = 0, qh = 0;
    const gstate s0 = {g->start, 0, 0};
    uint64_t hi, lo;
    pack_st(&s0, &hi, &lo);
    {
        const ptrdiff_t i = pchie_kmap_upsert(&seen, hi, lo, NULL);
        if (i < 0) { pchie_kmap_free(&seen); return plan; }
        *(gcame *)pchie_kmap_val(&seen, (size_t)i) = (gcame){s0, {PCHIE_PLAN_MOVE, 0}};
    }
    q = malloc(16 * sizeof *q);
    if (!q) { pchie_kmap_free(&seen); return plan; }
    qcap = 16;
    q[qn++] = s0;
    bool found = false;
    gstate end = {0, 0, 0};
    while (qh < qn && !found) {
        const gstate s = q[qh++];
        if (s.node == g->goal) {
            found = true;
            end = s;
            break;
        }
        typedef struct { gstate st; pchie_plan_action act; } nxt;
        nxt *next = NULL;
        size_t nn = 0, ncap = 0;
        for (size_t k = 0; k < g->n_keys; ++k) {
            if (g->keys[k].node == s.node && !(s.keys & (1u << g->keys[k].door))) {
                if (nn == ncap) {
                    ncap = ncap ? ncap * 2 : 8;
                    nxt *p = realloc(next, ncap * sizeof *p);
                    if (!p) { free(next); free(q); pchie_kmap_free(&seen); pchie_gated_plan_init(&plan); return plan; }
                    next = p;
                }
                next[nn++] = (nxt){{s.node, s.keys | (1u << g->keys[k].door), s.open}, {PCHIE_PLAN_PICKUP, g->keys[k].door}};
            }
        }
        for (int d = 0; d < g->doors; ++d) {
            if ((s.keys & (1u << d)) && !(s.open & (1u << d)) && touches_door(g, s.node, d)) {
                if (nn == ncap) {
                    ncap = ncap ? ncap * 2 : 8;
                    nxt *p = realloc(next, ncap * sizeof *p);
                    if (!p) { free(next); free(q); pchie_kmap_free(&seen); return plan; }
                    next = p;
                }
                next[nn++] = (nxt){{s.node, s.keys, s.open | (1u << d)}, {PCHIE_PLAN_OPEN, d}};
            }
        }
        int *nbr = NULL;
        size_t nbn = 0, nbcap = 0;
        for (size_t e = 0; e < g->n_edges; ++e) {
            const pchie_gated_edge *ed = &g->edges[e];
            if (ed->door >= 0 && !(s.open & (1u << ed->door))) continue;
            int dest = -1;
            if (ed->a == s.node) dest = ed->b;
            else if (ed->b == s.node) dest = ed->a;
            if (dest < 0) continue;
            size_t at = 0;
            while (at < nbn && nbr[at] < dest) ++at;
            if (at < nbn && nbr[at] == dest) continue;
            if (nbn == nbcap) {
                nbcap = nbcap ? nbcap * 2 : 8;
                int *p = realloc(nbr, nbcap * sizeof *p);
                if (!p) { free(nbr); free(next); free(q); pchie_kmap_free(&seen); return plan; }
                nbr = p;
            }
            memmove(nbr + at + 1, nbr + at, (nbn - at) * sizeof *nbr);
            nbr[at] = dest;
            ++nbn;
        }
        for (size_t i = 0; i < nbn; ++i) {
            if (nn == ncap) {
                ncap = ncap ? ncap * 2 : 8;
                nxt *p = realloc(next, ncap * sizeof *p);
                if (!p) { free(nbr); free(next); free(q); pchie_kmap_free(&seen); return plan; }
                next = p;
            }
            next[nn++] = (nxt){{nbr[i], s.keys, s.open}, {PCHIE_PLAN_MOVE, nbr[i]}};
        }
        free(nbr);
        for (size_t i = 0; i < nn; ++i) {
            pack_st(&next[i].st, &hi, &lo);
            if (pchie_kmap_find(&seen, hi, lo) >= 0) continue;
            const ptrdiff_t ix = pchie_kmap_upsert(&seen, hi, lo, NULL);
            if (ix < 0) { free(next); free(q); pchie_kmap_free(&seen); return plan; }
            *(gcame *)pchie_kmap_val(&seen, (size_t)ix) = (gcame){s, next[i].act};
            if (qn == qcap) {
                qcap *= 2;
                gstate *p = realloc(q, qcap * sizeof *p);
                if (!p) { free(next); free(q); pchie_kmap_free(&seen); return plan; }
                q = p;
            }
            q[qn++] = next[i].st;
        }
        free(next);
    }
    if (!found) { free(q); pchie_kmap_free(&seen); return plan; }
    pchie_plan_action *rev = NULL;
    size_t rn = 0, rcap = 0;
    for (gstate s = end; !same_st(&s, &s0);) {
        pack_st(&s, &hi, &lo);
        const ptrdiff_t i = pchie_kmap_find(&seen, hi, lo);
        if (i < 0) break;
        const gcame *c = pchie_kmap_val(&seen, (size_t)i);
        if (rn == rcap) {
            rcap = rcap ? rcap * 2 : 8;
            pchie_plan_action *p = realloc(rev, rcap * sizeof *p);
            if (!p) { free(rev); free(q); pchie_kmap_free(&seen); return plan; }
            rev = p;
        }
        rev[rn++] = c->act;
        s = c->from;
    }
    plan.actions = malloc(rn * sizeof *plan.actions);
    if (!plan.actions && rn) { free(rev); free(q); pchie_kmap_free(&seen); pchie_gated_plan_init(&plan); return plan; }
    for (size_t i = 0; i < rn; ++i) plan.actions[i] = rev[rn - 1 - i];
    plan.n = rn;
    plan.reachable = true;
    free(rev);
    free(q);
    pchie_kmap_free(&seen);
    return plan;
}

static bool frame_keys(pchie_buf *f, const pchie_gated_graph *g, int t, int except_key, int except_open) {
    f->len = 0;
    bool ok = true;
    for (int d = 0; d < g->doors; ++d) {
        if (d != except_key) ok = ok && pchie_buf_printf(f, " (= k%d_%d k%d_%d)", t + 1, d, t, d);
        if (d != except_open) ok = ok && pchie_buf_printf(f, " (= o%d_%d o%d_%d)", t + 1, d, t, d);
    }
    return ok;
}

bool pchie_gated_graph_smt2(const pchie_gated_graph *g, int horizon, pchie_buf *out) {
    out->len = 0;
    bool ok = pchie_buf_append_str(out, "(set-logic QF_LIA)\n");
    const int T = horizon < 0 ? 0 : horizon;
    for (int t = 0; t <= T; ++t) {
        ok = ok && pchie_buf_printf(out, "(declare-const p%d Int)\n(assert (and (>= p%d 0) (< p%d %d)))\n", t, t, t, g->nodes);
        for (int d = 0; d < g->doors; ++d)
            ok = ok && pchie_buf_printf(out, "(declare-const k%d_%d Bool)\n(declare-const o%d_%d Bool)\n", t, d, t, d);
    }
    ok = ok && pchie_buf_printf(out, "(assert (= p0 %d))\n", g->start);
    for (int d = 0; d < g->doors; ++d) ok = ok && pchie_buf_printf(out, "(assert (and (not k0_%d) (not o0_%d)))\n", d, d);
    pchie_buf fr;
    pchie_buf_init(&fr);
    for (int t = 0; t < T; ++t) {
        ok = ok && pchie_buf_append_str(out, "(assert (or");
        ok = ok && frame_keys(&fr, g, t, -1, -1);
        ok = ok && pchie_buf_printf(out, " (and (= p%d p%d)%s)", t + 1, t, pchie_buf_cstr(&fr));
        for (size_t i = 0; i < g->n_edges; ++i) {
            const pchie_gated_edge *e = &g->edges[i];
            char gate[32];
            if (e->door >= 0) snprintf(gate, sizeof gate, " o%d_%d", t, e->door);
            else gate[0] = 0;
            ok = ok && frame_keys(&fr, g, t, -1, -1);
            for (int dir = 0; dir < 2; ++dir) {
                const int from = dir ? e->b : e->a, to = dir ? e->a : e->b;
                ok = ok && pchie_buf_printf(out, " (and (= p%d %d) (= p%d %d)%s%s)", t, from, t + 1, to, gate,
                                            pchie_buf_cstr(&fr));
            }
        }
        for (size_t i = 0; i < g->n_keys; ++i) {
            const pchie_key_spot *k = &g->keys[i];
            ok = ok && frame_keys(&fr, g, t, k->door, -1);
            ok = ok && pchie_buf_printf(out, " (and (= p%d %d) (= p%d p%d) k%d_%d%s)", t, k->node, t + 1, t, t + 1, k->door,
                                        pchie_buf_cstr(&fr));
        }
        for (int d = 0; d < g->doors; ++d) {
            pchie_buf at;
            pchie_buf_init(&at);
            for (size_t i = 0; i < g->n_edges; ++i)
                if (g->edges[i].door == d)
                    ok = ok && pchie_buf_printf(&at, " (= p%d %d) (= p%d %d)", t, g->edges[i].a, t, g->edges[i].b);
            if (!at.len) { pchie_buf_free(&at); continue; }
            ok = ok && frame_keys(&fr, g, t, -1, d);
            ok = ok && pchie_buf_printf(out, " (and (or%s) k%d_%d (= p%d p%d) o%d_%d%s)", pchie_buf_cstr(&at), t, d, t + 1, t,
                                        t + 1, d, pchie_buf_cstr(&fr));
            pchie_buf_free(&at);
        }
        ok = ok && pchie_buf_append_str(out, "))\n");
    }
    ok = ok && pchie_buf_printf(out, "(assert (= p%d %d))\n(check-sat)\n", T, g->goal);
    pchie_buf_free(&fr);
    return ok;
}

bool pchie_gated_plan_describe(const pchie_gated_plan *p, pchie_buf *out) {
    out->len = 0;
    if (!p->reachable) return pchie_buf_append_str(out, "unreachable");
    bool ok = true;
    for (size_t i = 0; i < p->n; ++i) {
        if (i) ok = ok && pchie_buf_append(out, " ", 1);
        const pchie_plan_action *a = &p->actions[i];
        const char *k = a->kind == PCHIE_PLAN_MOVE ? "go" : (a->kind == PCHIE_PLAN_PICKUP ? "key" : "open");
        ok = ok && pchie_buf_printf(out, "%s%d", k, a->value);
    }
    return ok;
}

const char *pchie_smt_verdict_name(pchie_smt_verdict v) {
    switch (v) {
        case PCHIE_SMT_SAT: return "sat";
        case PCHIE_SMT_UNSAT: return "unsat";
        case PCHIE_SMT_UNKNOWN: return "unknown";
        case PCHIE_SMT_REFUSED: return "refused";
    }
    return "refused";
}

void pchie_smt_result_init(pchie_smt_result *r) {
    memset(r, 0, sizeof *r);
    r->verdict = PCHIE_SMT_REFUSED;
    pchie_buf_init(&r->output);
}
void pchie_smt_result_free(pchie_smt_result *r) {
    if (!r) return;
    pchie_buf_free(&r->output);
    memset(r, 0, sizeof *r);
    r->verdict = PCHIE_SMT_REFUSED;
}

bool pchie_file_sha256_hex(const char *path, char out[65]) {
    out[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    pchie_buf b;
    pchie_buf_init(&b);
    char tmp[4096];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) {
        if (!pchie_buf_append(&b, tmp, n)) { fclose(f); pchie_buf_free(&b); return false; }
    }
    const bool ok = ferror(f) == 0;
    fclose(f);
    if (!ok) { pchie_buf_free(&b); return false; }
    pchie_sha256_hex(b.data ? b.data : (const uint8_t *)"", b.len, out);
    pchie_buf_free(&b);
    return true;
}

bool pchie_pinned_z3_header(const pchie_pinned_solver *pin, const char *smt2, pchie_buf *out) {
    out->len = 0;
    return pchie_buf_printf(out,
                            "(set-option :smt.random_seed 0)\n(set-option :sat.random_seed 0)\n(set-option :rlimit %llu)\n"
                            "(set-option :produce-models true)\n%s",
                            (unsigned long long)(pin->rlimit ? pin->rlimit : 20000000ull), smt2 ? smt2 : "");
}

pchie_smt_result pchie_pinned_z3_check(const pchie_pinned_solver *pin, const char *smt2, const char *scratch_file) {
    pchie_smt_result r;
    pchie_smt_result_init(&r);
    if (!pin || !pin->binary || !pin->binary[0]) {
        snprintf(r.reason, sizeof r.reason, "no solver binary");
        return r;
    }
    char have[65];
    if (!pchie_file_sha256_hex(pin->binary, have) || !have[0]) {
        snprintf(r.reason, sizeof r.reason, "solver binary not readable");
        return r;
    }
    if (!pin->sha256_hex || strcmp(have, pin->sha256_hex) != 0) {
        snprintf(r.reason, sizeof r.reason, "solver binary does not match its pin");
        return r;
    }
    for (size_t i = 0; i < pin->n_companions; ++i) {
        char h[65];
        if (!pchie_file_sha256_hex(pin->companions[i].path, h) ||
            !pin->companions[i].sha256_hex || strcmp(h, pin->companions[i].sha256_hex) != 0) {
            snprintf(r.reason, sizeof r.reason, "solver library does not match its pin: %s",
                     pin->companions[i].path ? pin->companions[i].path : "");
            return r;
        }
    }
    {
        FILE *f = fopen(scratch_file, "wb");
        if (!f) {
            snprintf(r.reason, sizeof r.reason, "cannot write the problem file");
            return r;
        }
        pchie_buf hdr;
        pchie_buf_init(&hdr);
        (void)pchie_pinned_z3_header(pin, smt2, &hdr);
        const bool w = fwrite(hdr.data ? hdr.data : (const uint8_t *)"", 1, hdr.len, f) == hdr.len;
        const bool c = fclose(f) == 0;
        pchie_buf_free(&hdr);
        if (!w || !c) {
            snprintf(r.reason, sizeof r.reason, "cannot write the problem file");
            return r;
        }
    }
    char cmd[8192];
    snprintf(cmd, sizeof cmd, "\"%s\" -smt2 \"%s\"", pin->binary, scratch_file);
    FILE *p = PCHIE_POPEN(cmd, "r");
    if (!p) {
        snprintf(r.reason, sizeof r.reason, "cannot start the solver");
        return r;
    }
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) (void)pchie_buf_append(&r.output, buf, n);
    PCHIE_PCLOSE(p);
    size_t fl = 0;
    while (fl < r.output.len && r.output.data[fl] != '\n') ++fl;
    while (fl && (r.output.data[fl - 1] == '\r' || r.output.data[fl - 1] == ' ')) --fl;
    if (fl == 3 && memcmp(r.output.data, "sat", 3) == 0) r.verdict = PCHIE_SMT_SAT;
    else if (fl == 5 && memcmp(r.output.data, "unsat", 5) == 0) r.verdict = PCHIE_SMT_UNSAT;
    else r.verdict = PCHIE_SMT_UNKNOWN;
    snprintf(r.reason, sizeof r.reason, "ran");
    return r;
}

/* ---- own sight / own graph ---- */

static int32_t key_x(uint64_t k) { return (int32_t)((k >> 16) & 0xFFFF) - 32768; }
static int32_t key_y(uint64_t k) { return (int32_t)(k & 0xFFFF) - 32768; }

static bool u64_has(const uint64_t *v, size_t n, uint64_t k) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        const size_t m = lo + (hi - lo) / 2;
        if (v[m] < k) lo = m + 1;
        else hi = m;
    }
    return lo < n && v[lo] == k;
}
static bool u64_ins(uint64_t **v, size_t *n, size_t *cap, uint64_t k) {
    size_t lo = 0, hi = *n;
    while (lo < hi) {
        const size_t m = lo + (hi - lo) / 2;
        if ((*v)[m] < k) lo = m + 1;
        else hi = m;
    }
    if (lo < *n && (*v)[lo] == k) return true;
    if (*n == *cap) {
        const size_t c = *cap ? *cap * 2 : 8;
        uint64_t *p = realloc(*v, c * sizeof *p);
        if (!p) return false;
        *v = p;
        *cap = c;
    }
    memmove(*v + lo + 1, *v + lo, (*n - lo) * sizeof **v);
    (*v)[lo] = k;
    ++*n;
    return true;
}

void pchie_own_sight_init(pchie_own_sight *s) { memset(s, 0, sizeof *s); }
void pchie_own_sight_free(pchie_own_sight *s) {
    if (!s) return;
    free(s->pits);
    free(s->keys);
    free(s->doors);
    free(s->exits);
    memset(s, 0, sizeof *s);
}
bool pchie_own_sight_copy(pchie_own_sight *dst, const pchie_own_sight *src) {
    pchie_own_sight_free(dst);
    pchie_own_sight_init(dst);
    if (src->n_pits) {
        dst->pits = malloc(src->n_pits * sizeof *dst->pits);
        if (!dst->pits) return false;
        memcpy(dst->pits, src->pits, src->n_pits * sizeof *dst->pits);
        dst->n_pits = dst->cap_pits = src->n_pits;
    }
    if (src->n_keys) {
        dst->keys = malloc(src->n_keys * sizeof *dst->keys);
        if (!dst->keys) return false;
        memcpy(dst->keys, src->keys, src->n_keys * sizeof *dst->keys);
        dst->n_keys = dst->cap_keys = src->n_keys;
    }
    if (src->n_doors) {
        dst->doors = malloc(src->n_doors * sizeof *dst->doors);
        if (!dst->doors) return false;
        memcpy(dst->doors, src->doors, src->n_doors * sizeof *dst->doors);
        dst->n_doors = dst->cap_doors = src->n_doors;
    }
    if (src->n_exits) {
        dst->exits = malloc(src->n_exits * sizeof *dst->exits);
        if (!dst->exits) return false;
        memcpy(dst->exits, src->exits, src->n_exits * sizeof *dst->exits);
        dst->n_exits = dst->cap_exits = src->n_exits;
    }
    return true;
}
void pchie_own_sight_see(pchie_own_sight *s, int32_t x, int32_t y, uint8_t danger_mask, uint8_t key_mask,
                         uint8_t door_mask, uint8_t exit_mask, bool key_here, bool at_exit, bool have_key,
                         bool door_opened) {
    for (int m = 0; m < PCHIE_MOVES; ++m) {
        const uint64_t n = pchie_place_key(x + pchie_move_dx(m), y + pchie_move_dy(m));
        if ((danger_mask >> m) & 1) (void)u64_ins(&s->pits, &s->n_pits, &s->cap_pits, n);
        if ((key_mask >> m) & 1) (void)u64_ins(&s->keys, &s->n_keys, &s->cap_keys, n);
        if ((door_mask >> m) & 1) (void)u64_ins(&s->doors, &s->n_doors, &s->cap_doors, n);
        if ((exit_mask >> m) & 1) (void)u64_ins(&s->exits, &s->n_exits, &s->cap_exits, n);
    }
    if (key_here) (void)u64_ins(&s->keys, &s->n_keys, &s->cap_keys, pchie_place_key(x, y));
    if (at_exit) (void)u64_ins(&s->exits, &s->n_exits, &s->cap_exits, pchie_place_key(x, y));
    if (have_key) s->n_keys = 0;
    if (door_opened) s->n_doors = 0;
}
bool pchie_own_sight_canonical(const pchie_own_sight *s, pchie_buf *out) {
    out->len = 0;
    bool ok = true;
    const struct { const char *tag; const uint64_t *v; size_t n; } sets[] = {
        {"pits", s->pits, s->n_pits}, {"keys", s->keys, s->n_keys}, {"doors", s->doors, s->n_doors}, {"exits", s->exits, s->n_exits}};
    for (int i = 0; i < 4; ++i) {
        ok = ok && pchie_buf_append_str(out, sets[i].tag);
        for (size_t k = 0; k < sets[i].n; ++k)
            ok = ok && pchie_buf_printf(out, " %d,%d", (int)key_x(sets[i].v[k]), (int)key_y(sets[i].v[k]));
        ok = ok && pchie_buf_append(out, ";", 1);
    }
    return ok;
}

void pchie_own_graph_init(pchie_own_graph *og) {
    memset(og, 0, sizeof *og);
    pchie_gated_graph_init(&og->g);
    snprintf(og->goal_kind, sizeof og->goal_kind, "-");
}
void pchie_own_graph_free(pchie_own_graph *og) {
    if (!og) return;
    pchie_gated_graph_free(&og->g);
    free(og->cx);
    free(og->cy);
    memset(og, 0, sizeof *og);
}
bool pchie_own_graph_canonical(const pchie_own_graph *og, pchie_buf *out) {
    out->len = 0;
    bool ok = pchie_buf_printf(out, "own_graph.v1|%s|%d|%d|%d|%d|%d", og->goal_kind, og->g.nodes, og->g.start, og->g.goal,
                               og->g.doors, (int)og->key_held);
    for (size_t i = 0; i < og->n_coords; ++i)
        ok = ok && pchie_buf_printf(out, "|n%zu=%d,%d", i, (int)og->cx[i], (int)og->cy[i]);
    for (size_t i = 0; i < og->g.n_edges; ++i)
        ok = ok && pchie_buf_printf(out, "|e%d-%d:%d", og->g.edges[i].a, og->g.edges[i].b, og->g.edges[i].door);
    for (size_t i = 0; i < og->g.n_keys; ++i)
        ok = ok && pchie_buf_printf(out, "|k%d:%d", og->g.keys[i].node, og->g.keys[i].door);
    return ok;
}

bool pchie_build_own_graph(pchie_own_graph *og, const pchie_expmap *map, const pchie_own_sight *sight, int32_t x,
                           int32_t y, bool have_key, bool door_opened) {
    pchie_own_graph_free(og);
    pchie_own_graph_init(og);
    pchie_kmap id;
    pchie_kmap_init(&id, 1); /* (place_key, 0) present */
    for (size_t i = 0; i < map->places.n; ++i) {
        const uint64_t pk = map->places.keys[i].hi;
        if (!u64_has(sight->pits, sight->n_pits, pk)) (void)pchie_kmap_upsert(&id, pk, 0, NULL);
    }
    const bool gated = !door_opened && sight->n_doors > 0;
    if (gated)
        for (size_t i = 0; i < sight->n_doors; ++i) (void)pchie_kmap_upsert(&id, sight->doors[i], 0, NULL);
    for (size_t i = 0; i < sight->n_keys; ++i) (void)pchie_kmap_upsert(&id, sight->keys[i], 0, NULL);
    for (size_t i = 0; i < sight->n_exits; ++i) (void)pchie_kmap_upsert(&id, sight->exits[i], 0, NULL);
    const uint64_t here = pchie_place_key(x, y);
    (void)pchie_kmap_upsert(&id, here, 0, NULL);
    const int n = (int)id.n;
    og->cx = calloc((size_t)n, sizeof *og->cx);
    og->cy = calloc((size_t)n, sizeof *og->cy);
    if (n && (!og->cx || !og->cy)) { pchie_kmap_free(&id); pchie_own_graph_free(og); return false; }
    og->n_coords = (size_t)n;
    for (int i = 0; i < n; ++i) {
        og->cx[i] = key_x(id.keys[i].hi);
        og->cy[i] = key_y(id.keys[i].hi);
    }
    og->g.nodes = n;
    {
        const ptrdiff_t i = pchie_kmap_find(&id, here, 0);
        og->g.start = i >= 0 ? (int)i : 0;
    }
    typedef struct { int a, b; } pair;
    pair *seen_e = NULL;
    size_t ne = 0, ce = 0;
    #define ADD_EDGE(A, B, D) do { \
        int aa = (A), bb = (B), dd = (D); \
        int lo = aa < bb ? aa : bb, hi = aa < bb ? bb : aa; \
        size_t at = 0; \
        while (at < ne && (seen_e[at].a < lo || (seen_e[at].a == lo && seen_e[at].b < hi))) ++at; \
        if (at < ne && seen_e[at].a == lo && seen_e[at].b == hi) break; \
        if (ne == ce) { ce = ce ? ce * 2 : 8; pair *p = realloc(seen_e, ce * sizeof *p); if (!p) { ok = false; break; } seen_e = p; } \
        memmove(seen_e + at + 1, seen_e + at, (ne - at) * sizeof *seen_e); \
        seen_e[at] = (pair){lo, hi}; ++ne; \
        if (!pchie_gated_graph_add_edge(&og->g, lo, hi, dd)) ok = false; \
    } while (0)
    bool ok = true;
    for (size_t i = 0; i < map->places.n && ok; ++i) {
        const uint64_t pk = map->places.keys[i].hi;
        if (u64_has(sight->pits, sight->n_pits, pk)) continue;
        const pchie_place *p = pchie_kmap_val(&map->places, i);
        const ptrdiff_t ia = pchie_kmap_find(&id, pk, 0);
        if (ia < 0) continue;
        for (int m = 0; m < PCHIE_MOVES && ok; ++m) {
            if (p->edge[m] != PCHIE_EDGE_OPEN) continue;
            const uint64_t q = pchie_place_key(p->x + pchie_move_dx(m), p->y + pchie_move_dy(m));
            if (u64_has(sight->pits, sight->n_pits, q)) continue;
            const ptrdiff_t iq = pchie_kmap_find(&id, q, 0);
            if (iq < 0) continue;
            ADD_EDGE((int)ia, (int)iq, -1);
        }
    }
    if (gated && ok) {
        og->g.doors = 1;
        for (size_t i = 0; i < sight->n_doors && ok; ++i) {
            const uint64_t d = sight->doors[i];
            const ptrdiff_t idd = pchie_kmap_find(&id, d, 0);
            if (idd < 0) continue;
            for (int m = 0; m < PCHIE_MOVES && ok; ++m) {
                const uint64_t q = pchie_place_key(key_x(d) + pchie_move_dx(m), key_y(d) + pchie_move_dy(m));
                if (pchie_kmap_find(&id, q, 0) < 0 || u64_has(sight->doors, sight->n_doors, q)) continue;
                if (!pchie_expmap_find(map, key_x(q), key_y(q))) continue;
                const ptrdiff_t iq = pchie_kmap_find(&id, q, 0);
                ADD_EDGE((int)iq, (int)idd, 0);
            }
        }
        if (have_key) {
            if (!pchie_gated_graph_add_key(&og->g, og->g.start, 0)) ok = false;
            og->key_held = true;
        } else {
            for (size_t i = 0; i < sight->n_keys && ok; ++i) {
                const ptrdiff_t ik = pchie_kmap_find(&id, sight->keys[i], 0);
                if (ik >= 0 && !pchie_gated_graph_add_key(&og->g, (int)ik, 0)) ok = false;
            }
        }
    }
    if (ok && sight->n_exits) {
        const ptrdiff_t ig = pchie_kmap_find(&id, sight->exits[0], 0);
        og->g.goal = ig >= 0 ? (int)ig : 0;
        snprintf(og->goal_kind, sizeof og->goal_kind, "exit");
        og->asked = true;
    } else if (ok && gated) {
        const ptrdiff_t ig = pchie_kmap_find(&id, sight->doors[0], 0);
        og->g.goal = ig >= 0 ? (int)ig : 0;
        snprintf(og->goal_kind, sizeof og->goal_kind, "door");
        og->asked = true;
    } else {
        snprintf(og->goal_kind, sizeof og->goal_kind, "-");
    }
    free(seen_e);
    pchie_kmap_free(&id);
    if (!ok) { pchie_own_graph_free(og); return false; }
    return true;
#undef ADD_EDGE
}

int pchie_first_plan_act(const pchie_own_graph *og, const pchie_gated_plan *plan, int32_t x, int32_t y) {
    for (size_t i = 0; i < plan->n; ++i) {
        const pchie_plan_action *a = &plan->actions[i];
        if (a->kind == PCHIE_PLAN_PICKUP) {
            if (og->key_held) continue;
            return PCHIE_PICKUP;
        }
        if (a->kind == PCHIE_PLAN_OPEN) return PCHIE_USE;
        if (a->value < 0 || (size_t)a->value >= og->n_coords) return -1;
        const int32_t dx = og->cx[a->value] - x, dy = og->cy[a->value] - y;
        for (int m = 0; m < PCHIE_MOVES; ++m)
            if (pchie_move_dx(m) == dx && pchie_move_dy(m) == dy) return m;
        return -1;
    }
    return -1;
}

typedef struct {
    const pchie_expmap *map;
    const pchie_own_sight *sight;
    pchie_self_obs o;
    bool door_opened;
} own_tot_ctx;

static bool tot_fresh(const own_tot_ctx *c, int32_t x, int32_t y) {
    const pchie_place *p = pchie_expmap_find(c->map, x, y);
    return !p || p->visits == 0;
}
static void tot_end(const own_tot_ctx *c, const pchie_thought *t, int32_t *x, int32_t *y) {
    *x = c->o.x;
    *y = c->o.y;
    for (size_t i = 0; i < t->n_moves; ++i) {
        *x += pchie_move_dx(t->moves[i]);
        *y += pchie_move_dy(t->moves[i]);
    }
}
static bool next_to_any(const uint64_t *v, size_t n, int32_t x, int32_t y) {
    for (int m = 0; m < PCHIE_MOVES; ++m)
        if (u64_has(v, n, pchie_place_key(x + pchie_move_dx(m), y + pchie_move_dy(m)))) return true;
    return false;
}
static bool own_propose(void *ctx, const pchie_thought *parent, uint32_t breadth, pchie_thoughts *out) {
    const own_tot_ctx *c = ctx;
    static const char *kWord[PCHIE_MOVES] = {"N", "E", "S", "W"};
    int32_t x, y;
    tot_end(c, parent, &x, &y);
    if (parent->n_moves && tot_fresh(c, x, y)) return true;
    const int back = parent->n_moves ? pchie_reverse_move(parent->moves[parent->n_moves - 1]) : -1;
    for (int pass = 0; pass < 2 && out->n == 0; ++pass) {
        for (int m = 0; m < PCHIE_MOVES && out->n < breadth; ++m) {
            if (pchie_expmap_edge(c->map, x, y, m) != PCHIE_EDGE_OPEN) continue;
            if (u64_has(c->sight->pits, c->sight->n_pits, pchie_place_key(x + pchie_move_dx(m), y + pchie_move_dy(m))))
                continue;
            if (pass == 0 && m == back) continue;
            pchie_thought t;
            memset(&t, 0, sizeof t);
            t.id = parent->id;
            t.parent = parent->parent;
            t.depth = parent->depth;
            t.score_q20 = parent->score_q20;
            t.n_moves = parent->n_moves + 1;
            t.moves = malloc(t.n_moves);
            const size_t pl = parent->text ? strlen(parent->text) : 0;
            t.text = malloc(pl + 2);
            if (!t.moves || !t.text) { pchie_thought_free(&t); return false; }
            if (parent->n_moves) memcpy(t.moves, parent->moves, parent->n_moves);
            t.moves[parent->n_moves] = (uint8_t)m;
            snprintf(t.text, pl + 2, "%s%s", pl ? parent->text : "", kWord[m]);
            if (!pchie_thoughts_push(out, &t)) return false;
        }
    }
    return true;
}
static int32_t own_evaluate(void *ctx, const pchie_thought *t) {
    const own_tot_ctx *c = ctx;
    const int32_t kQ = 1 << 20;
    int32_t x = c->o.x, y = c->o.y;
    int64_t s = 0;
    uint64_t *been = NULL;
    size_t bn = 0, bc = 0;
    (void)u64_ins(&been, &bn, &bc, pchie_place_key(x, y));
    for (size_t i = 0; i < t->n_moves; ++i) {
        const uint8_t m = t->moves[i];
        x += pchie_move_dx(m);
        y += pchie_move_dy(m);
        const uint64_t k = pchie_place_key(x, y);
        if (u64_has(c->sight->pits, c->sight->n_pits, k)) { free(been); return -2 * kQ; }
        const size_t before = bn;
        (void)u64_ins(&been, &bn, &bc, k);
        if (bn == before) s -= kQ / 8;
        if (tot_fresh(c, x, y)) s += kQ / 2;
        else {
            const pchie_place *p = pchie_expmap_find(c->map, x, y);
            const uint32_t v = p && p->visits > 8 ? 8 : (p ? p->visits : 0);
            s -= (int64_t)v * (kQ / 32);
        }
        if (u64_has(c->sight->exits, c->sight->n_exits, k)) s += 2 * kQ;
        if (!c->o.have_key && u64_has(c->sight->keys, c->sight->n_keys, k)) s += kQ;
        if (c->o.have_key && !c->door_opened && next_to_any(c->sight->doors, c->sight->n_doors, x, y)) s += kQ;
    }
    s -= (int64_t)t->n_moves * (kQ / 64);
    free(been);
    return (int32_t)s;
}

bool pchie_own_map_tree(const pchie_expmap *map, const pchie_own_sight *sight, const pchie_self_obs *o, bool door_opened,
                        const pchie_tot_cfg *cfg, const pchie_dispatcher *jobs, pchie_tot_result *res) {
    own_tot_ctx c = {.map = map, .sight = sight, .o = *o, .door_opened = door_opened};
    pchie_thought root;
    memset(&root, 0, sizeof root);
    root.text = calloc(1, 1);
    if (!root.text) return false;
    const bool ok = pchie_tot_run(cfg, &root, own_propose, &c, own_evaluate, &c, jobs, res);
    pchie_thought_free(&root);
    return ok;
}
