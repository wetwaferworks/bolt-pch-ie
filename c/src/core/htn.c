/* Bolt PCHIE (C port) - HTN domain and planner (see pchie_c/htn.h). Original implementation: Cortana. */
#include "pchie_c/htn.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- small helpers ---- */
static bool u32_push(pchie_u32_list *l, uint32_t v) {
    if (l->n == l->cap) {
        const size_t nc = l->cap ? l->cap * 2 : 8;
        uint32_t *q = (uint32_t *)realloc(l->v, nc * sizeof *q);
        if (!q) return false;
        l->v = q;
        l->cap = nc;
    }
    l->v[l->n++] = v;
    return true;
}
static uint32_t *u32_dup(const uint32_t *v, size_t n) {
    uint32_t *o = (uint32_t *)malloc((n ? n : 1) * sizeof *o);
    if (o && n) memcpy(o, v, n * sizeof *o);
    return o;
}
static char *str_dup(const char *s) {
    const size_t n = strlen(s ? s : "");
    char *o = (char *)malloc(n + 1);
    if (o) memcpy(o, s ? s : "", n + 1);
    return o;
}
static int u32_cmp(const void *a, const void *b) {
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : (x > y);
}
/* lower_bound */
static size_t lb(const pchie_u32_list *l, uint32_t f) {
    size_t lo = 0, hi = l->n;
    while (lo < hi) { const size_t m = lo + (hi - lo) / 2; if (l->v[m] < f) lo = m + 1; else hi = m; }
    return lo;
}

/* ---- errors ---- */
static char empty_str[1] = "";
void pchie_htn_err_init(pchie_htn_err *e) { e->s = empty_str; e->n = 0; e->cap = 0; }
void pchie_htn_err_free(pchie_htn_err *e) { if (e->cap) free(e->s); pchie_htn_err_init(e); }
static void err_clear(pchie_htn_err *e) { if (e) { e->n = 0; if (e->cap) e->s[0] = 0; } }
static void err_set2(pchie_htn_err *e, const char *a, const char *b) {
    if (!e) return;
    const size_t na = strlen(a), nb = strlen(b ? b : "");
    char *q = (char *)malloc(na + nb + 1);
    if (!q) { err_clear(e); return; }
    memcpy(q, a, na);
    if (nb) memcpy(q + na, b, nb);
    q[na + nb] = 0;
    if (e->cap) free(e->s);
    e->s = q;
    e->n = na + nb;
    e->cap = na + nb + 1;
}
static void err_set(pchie_htn_err *e, const char *a) { err_set2(e, a, ""); }

/* ---- state ---- */
bool pchie_htn_state_init(pchie_htn_state *s, const uint32_t *facts, size_t n) {
    memset(s, 0, sizeof *s);
    for (size_t i = 0; i < n; ++i)
        if (!u32_push(&s->facts, facts[i])) { pchie_htn_state_free(s); return false; }
    if (s->facts.n) qsort(s->facts.v, s->facts.n, sizeof(uint32_t), u32_cmp);
    size_t k = 0;
    for (size_t i = 0; i < s->facts.n; ++i)
        if (k == 0 || s->facts.v[k - 1] != s->facts.v[i]) s->facts.v[k++] = s->facts.v[i];
    s->facts.n = k;
    return true;
}
void pchie_htn_state_free(pchie_htn_state *s) { free(s->facts.v); memset(s, 0, sizeof *s); }
bool pchie_htn_state_copy(pchie_htn_state *dst, const pchie_htn_state *src) {
    pchie_htn_state t;
    memset(&t, 0, sizeof t);
    if (src->facts.n) {
        t.facts.v = u32_dup(src->facts.v, src->facts.n);
        if (!t.facts.v) return false;
        t.facts.n = t.facts.cap = src->facts.n;
    }
    pchie_htn_state_free(dst);
    *dst = t;
    return true;
}
bool pchie_htn_state_has(const pchie_htn_state *s, uint32_t f) {
    const size_t i = lb(&s->facts, f);
    return i < s->facts.n && s->facts.v[i] == f;
}
bool pchie_htn_state_set(pchie_htn_state *s, uint32_t f) {
    const size_t i = lb(&s->facts, f);
    if (i < s->facts.n && s->facts.v[i] == f) return true;
    if (!u32_push(&s->facts, f)) return false;
    memmove(s->facts.v + i + 1, s->facts.v + i, (s->facts.n - 1 - i) * sizeof(uint32_t));
    s->facts.v[i] = f;
    return true;
}
void pchie_htn_state_unset(pchie_htn_state *s, uint32_t f) {
    const size_t i = lb(&s->facts, f);
    if (i < s->facts.n && s->facts.v[i] == f) {
        memmove(s->facts.v + i, s->facts.v + i + 1, (s->facts.n - i - 1) * sizeof(uint32_t));
        s->facts.n--;
    }
}
bool pchie_htn_state_equal(const pchie_htn_state *a, const pchie_htn_state *b) {
    return a->facts.n == b->facts.n && (a->facts.n == 0 || memcmp(a->facts.v, b->facts.v, a->facts.n * sizeof(uint32_t)) == 0);
}
static bool effect_apply(const pchie_htn_effect *e, pchie_htn_state *s) {
    for (size_t i = 0; i < e->n_del; ++i) pchie_htn_state_unset(s, e->del[i]);
    for (size_t i = 0; i < e->n_add; ++i) if (!pchie_htn_state_set(s, e->add[i])) return false;
    return true;
}
bool pchie_htn_condition_holds(const pchie_htn_condition *c, const pchie_htn_state *s) {
    for (size_t i = 0; i < c->n_require; ++i) if (!pchie_htn_state_has(s, c->require[i])) return false;
    for (size_t i = 0; i < c->n_forbid; ++i) if (pchie_htn_state_has(s, c->forbid[i])) return false;
    return true;
}
static bool lists_equal(const uint32_t *a, size_t an, const uint32_t *b, size_t bn) {
    return an == bn && (an == 0 || memcmp(a, b, an * sizeof(uint32_t)) == 0);
}
static bool task_equal(const pchie_htn_task *a, const pchie_htn_task *b) {
    return a->id == b->id && strcmp(a->name, b->name) == 0 && a->primitive == b->primitive &&
           lists_equal(a->effect.add, a->effect.n_add, b->effect.add, b->effect.n_add) &&
           lists_equal(a->effect.del, a->effect.n_del, b->effect.del, b->effect.n_del);
}

/* ---- plans / decompositions ---- */
static bool plan_push(pchie_htn_plan *p, const pchie_htn_task *t) {
    if (p->n == p->cap) {
        const size_t nc = p->cap ? p->cap * 2 : 8;
        const pchie_htn_task **q = (const pchie_htn_task **)realloc((void *)p->v, nc * sizeof *q);
        if (!q) return false;
        p->v = q;
        p->cap = nc;
    }
    p->v[p->n++] = t;
    return true;
}
void pchie_htn_plan_free(pchie_htn_plan *p) { free((void *)p->v); memset(p, 0, sizeof *p); }
bool pchie_htn_plan_equal(const pchie_htn_plan *a, const pchie_htn_plan *b) {
    if (a->n != b->n) return false;
    for (size_t i = 0; i < a->n; ++i) if (!task_equal(a->v[i], b->v[i])) return false;
    return true;
}
void pchie_htn_decomposition_init(pchie_htn_decomposition *d) { memset(d, 0, sizeof *d); }
void pchie_htn_decomposition_free(pchie_htn_decomposition *d) {
    pchie_htn_plan_free(&d->tasks);
    free(d->methods.v);
    pchie_htn_state_free(&d->end_state);
    memset(d, 0, sizeof *d);
}

/* ---- domain ---- */
void pchie_htn_domain_init(pchie_htn_domain *d) { memset(d, 0, sizeof *d); }
void pchie_htn_domain_free(pchie_htn_domain *d) {
    for (size_t i = 0; i < d->n_tasks; ++i) {
        free(d->tasks[i]->name); free(d->tasks[i]->effect.add); free(d->tasks[i]->effect.del); free(d->tasks[i]);
    }
    for (size_t i = 0; i < d->n_methods; ++i) {
        pchie_htn_method *m = d->methods[i];
        free(m->name); free(m->subtask_ids); free(m->pre.require); free(m->pre.forbid); free(m);
    }
    free(d->tasks);
    free(d->methods);
    memset(d, 0, sizeof *d);
}
const pchie_htn_task *pchie_htn_find_task(const pchie_htn_domain *d, uint32_t id) {
    for (size_t i = 0; i < d->n_tasks; ++i) if (d->tasks[i]->id == id) return d->tasks[i];
    return NULL;
}
static const pchie_htn_method *find_method(const pchie_htn_domain *d, uint32_t id) {
    for (size_t i = 0; i < d->n_methods; ++i) if (d->methods[i]->id == id) return d->methods[i];
    return NULL;
}
bool pchie_htn_has_method(const pchie_htn_domain *d, uint32_t id) { return find_method(d, id) != NULL; }
bool pchie_htn_add_task(pchie_htn_domain *d, const pchie_htn_task_desc *t) {
    if (pchie_htn_find_task(d, t->id)) return false;
    if (!t->primitive && (t->n_add || t->n_del)) return false; /* effects are primitive-only */
    if (d->n_tasks == d->cap_tasks) {
        const size_t nc = d->cap_tasks ? d->cap_tasks * 2 : 16;
        pchie_htn_task **q = (pchie_htn_task **)realloc(d->tasks, nc * sizeof *q);
        if (!q) return false;
        d->tasks = q;
        d->cap_tasks = nc;
    }
    pchie_htn_task *n = (pchie_htn_task *)calloc(1, sizeof *n);
    if (!n) return false;
    n->id = t->id;
    n->name = str_dup(t->name);
    n->primitive = t->primitive;
    n->effect.add = u32_dup(t->add, t->n_add);
    n->effect.n_add = t->n_add;
    n->effect.del = u32_dup(t->del, t->n_del);
    n->effect.n_del = t->n_del;
    if (!n->name || !n->effect.add || !n->effect.del) { free(n->name); free(n->effect.add); free(n->effect.del); free(n); return false; }
    d->tasks[d->n_tasks++] = n;
    return true;
}
bool pchie_htn_add_method(pchie_htn_domain *d, const pchie_htn_method_desc *m) {
    if (find_method(d, m->id)) return false;
    if (!pchie_htn_find_task(d, m->head_task_id)) return false;
    for (size_t a = 0; a < m->n_require; ++a)
        for (size_t b = 0; b < m->n_forbid; ++b)
            if (m->require[a] == m->forbid[b]) return false; /* contradictory: could never apply */
    for (size_t i = 0; i < m->n_subtasks; ++i) if (!pchie_htn_find_task(d, m->subtasks[i])) return false;
    if (d->n_methods == d->cap_methods) {
        const size_t nc = d->cap_methods ? d->cap_methods * 2 : 16;
        pchie_htn_method **q = (pchie_htn_method **)realloc(d->methods, nc * sizeof *q);
        if (!q) return false;
        d->methods = q;
        d->cap_methods = nc;
    }
    pchie_htn_method *n = (pchie_htn_method *)calloc(1, sizeof *n);
    if (!n) return false;
    n->id = m->id;
    n->name = str_dup(m->name);
    n->head_task_id = m->head_task_id;
    n->subtask_ids = u32_dup(m->subtasks, m->n_subtasks);
    n->n_subtasks = m->n_subtasks;
    n->pre.require = u32_dup(m->require, m->n_require);
    n->pre.n_require = m->n_require;
    n->pre.forbid = u32_dup(m->forbid, m->n_forbid);
    n->pre.n_forbid = m->n_forbid;
    n->priority = m->priority;
    if (!n->name || !n->subtask_ids || !n->pre.require || !n->pre.forbid) {
        free(n->name); free(n->subtask_ids); free(n->pre.require); free(n->pre.forbid); free(n);
        return false;
    }
    d->methods[d->n_methods++] = n;
    return true;
}
size_t pchie_htn_methods_for(const pchie_htn_domain *d, uint32_t head, const pchie_htn_method ***out) {
    size_t k = 0;
    const pchie_htn_method **v = (const pchie_htn_method **)malloc((d->n_methods ? d->n_methods : 1) * sizeof *v);
    *out = v; /* NULL only on out of memory (the allocation is never zero-sized) */
    if (!v) return 0;
    for (size_t i = 0; i < d->n_methods; ++i) if (d->methods[i]->head_task_id == head) v[k++] = d->methods[i];
    for (size_t i = 1; i < k; ++i) { /* insertion sort by id (ids are unique) */
        const pchie_htn_method *x = v[i];
        size_t j = i;
        while (j > 0 && v[j - 1]->id > x->id) { v[j] = v[j - 1]; --j; }
        v[j] = x;
    }
    return k;
}
size_t pchie_htn_ranked_methods(const pchie_htn_domain *d, uint32_t head, const pchie_htn_method ***out) {
    const size_t k = pchie_htn_methods_for(d, head, out);
    const pchie_htn_method **v = *out;
    for (size_t i = 1; i < k; ++i) { /* stable insertion sort, priority descending */
        const pchie_htn_method *x = v[i];
        size_t j = i;
        while (j > 0 && v[j - 1]->priority < x->priority) { v[j] = v[j - 1]; --j; }
        v[j] = x;
    }
    return k;
}
const pchie_htn_method *pchie_htn_select_method(const pchie_htn_domain *d, uint32_t head, const pchie_htn_state *s) {
    const pchie_htn_method **ms;
    const size_t k = pchie_htn_ranked_methods(d, head, &ms);
    const pchie_htn_method *r = NULL;
    if (!ms) return NULL;
    for (size_t i = 0; i < k && !r; ++i) if (pchie_htn_condition_holds(&ms[i]->pre, s)) r = ms[i];
    free((void *)ms);
    return r;
}

bool pchie_htn_expand_once(const pchie_htn_domain *d, uint32_t task_id, pchie_htn_plan *out, pchie_htn_err *err) {
    err_clear(err);
    out->n = 0;
    const pchie_htn_task *t = pchie_htn_find_task(d, task_id);
    if (!t) { err_set(err, "unknown task"); return false; }
    if (t->primitive) { if (plan_push(out, t)) return true; err_set(err, "out of memory"); return false; }
    const pchie_htn_method **ms;
    const size_t k = pchie_htn_methods_for(d, task_id, &ms);
    if (!ms) { err_set(err, "out of memory"); return false; }
    if (k == 0) { free((void *)ms); err_set(err, "no method"); return false; }
    for (size_t i = 0; i < ms[0]->n_subtasks; ++i) {
        const pchie_htn_task *st = pchie_htn_find_task(d, ms[0]->subtask_ids[i]);
        if (!st) { free((void *)ms); out->n = 0; err_set(err, "unknown subtask"); return false; }
        if (!plan_push(out, st)) { free((void *)ms); out->n = 0; err_set(err, "out of memory"); return false; }
    }
    free((void *)ms);
    return true;
}

static bool decompose_into(const pchie_htn_domain *d, uint32_t task_id, pchie_htn_plan *out, pchie_u32_list *stack, pchie_htn_err *err) {
    for (size_t i = 0; i < stack->n; ++i) if (stack->v[i] == task_id) { err_set(err, "cycle"); return false; }
    const pchie_htn_task *t = pchie_htn_find_task(d, task_id);
    if (!t) { err_set(err, "unknown task"); return false; }
    if (t->primitive) { if (plan_push(out, t)) return true; err_set(err, "out of memory"); return false; }
    const pchie_htn_method **ms;
    const size_t k = pchie_htn_methods_for(d, task_id, &ms);
    if (!ms) { err_set(err, "out of memory"); return false; }
    if (k == 0) { free((void *)ms); err_set(err, "no method"); return false; }
    const pchie_htn_method *m = ms[0];
    free((void *)ms);
    if (!u32_push(stack, task_id)) { err_set(err, "out of memory"); return false; }
    for (size_t i = 0; i < m->n_subtasks; ++i)
        if (!decompose_into(d, m->subtask_ids[i], out, stack, err)) return false;
    stack->n--;
    return true;
}
bool pchie_htn_decompose(const pchie_htn_domain *d, uint32_t goal_id, pchie_htn_plan *out, pchie_htn_err *err) {
    err_clear(err);
    out->n = 0;
    pchie_u32_list stack = {0};
    const bool ok = decompose_into(d, goal_id, out, &stack, err);
    free(stack.v);
    if (!ok) out->n = 0;
    return ok;
}

static bool decompose_state_into(const pchie_htn_domain *d, uint32_t task_id, pchie_htn_decomposition *out,
                                 pchie_u32_list *stack, pchie_htn_err *err, bool *hard, size_t max_exp) {
    for (size_t i = 0; i < stack->n; ++i) if (stack->v[i] == task_id) { err_set(err, "cycle"); return false; }
    const pchie_htn_task *t = pchie_htn_find_task(d, task_id);
    if (!t) { err_set(err, "unknown task"); *hard = true; return false; }
    if (t->primitive) {
        if (!plan_push(&out->tasks, t)) { err_set(err, "out of memory"); *hard = true; return false; }
        if (!effect_apply(&t->effect, &out->end_state)) { err_set(err, "out of memory"); *hard = true; return false; }
        return true;
    }
    const pchie_htn_method **ms;
    const size_t k = pchie_htn_ranked_methods(d, task_id, &ms);
    if (!ms) { err_set(err, "out of memory"); *hard = true; return false; }
    if (k == 0) { free((void *)ms); err_set(err, "no method"); return false; }
    bool any_applicable = false;
    pchie_htn_err last_err;
    pchie_htn_err_init(&last_err);
    if (!u32_push(stack, task_id)) { free((void *)ms); err_set(err, "out of memory"); *hard = true; return false; }
    for (size_t mi = 0; mi < k; ++mi) {
        const pchie_htn_method *m = ms[mi];
        if (!pchie_htn_condition_holds(&m->pre, &out->end_state)) continue;
        any_applicable = true;
        if (out->expansions >= max_exp) {
            err_set(err, "expansion budget");
            *hard = true;
            stack->n--;
            free((void *)ms);
            pchie_htn_err_free(&last_err);
            return false;
        }
        ++out->expansions;
        const size_t n_tasks = out->tasks.n, n_methods = out->methods.n;
        pchie_htn_state saved;
        memset(&saved, 0, sizeof saved);
        if (!pchie_htn_state_copy(&saved, &out->end_state) || !u32_push(&out->methods, m->id)) {
            pchie_htn_state_free(&saved);
            err_set(err, "out of memory");
            *hard = true;
            stack->n--;
            free((void *)ms);
            pchie_htn_err_free(&last_err);
            return false;
        }
        bool ok = true;
        for (size_t i = 0; i < m->n_subtasks; ++i)
            if (!decompose_state_into(d, m->subtask_ids[i], out, stack, err, hard, max_exp)) { ok = false; break; }
        if (ok) {
            stack->n--;
            err_clear(err);
            pchie_htn_state_free(&saved);
            free((void *)ms);
            pchie_htn_err_free(&last_err);
            return true;
        }
        if (*hard) {
            stack->n--;
            pchie_htn_state_free(&saved);
            free((void *)ms);
            pchie_htn_err_free(&last_err);
            return false;
        }
        err_set(&last_err, err ? err->s : "");
        out->tasks.n = n_tasks;
        out->methods.n = n_methods;
        pchie_htn_state_free(&out->end_state);
        out->end_state = saved;
        ++out->backtracks;
    }
    stack->n--;
    free((void *)ms);
    if (any_applicable) err_set2(err, "all applicable methods failed: ", last_err.s);
    else err_set(err, "no applicable method");
    pchie_htn_err_free(&last_err);
    return false;
}
bool pchie_htn_decompose_with_state(const pchie_htn_domain *d, uint32_t goal_id, const pchie_htn_state *start,
                                    pchie_htn_decomposition *out, pchie_htn_err *err, size_t max_exp) {
    err_clear(err);
    pchie_htn_decomposition_free(out);
    if (!pchie_htn_state_copy(&out->end_state, start)) { err_set(err, "out of memory"); return false; }
    pchie_u32_list stack = {0};
    bool hard = false;
    const bool ok = decompose_state_into(d, goal_id, out, &stack, err, &hard, max_exp);
    free(stack.v);
    if (!ok) {
        const size_t e = out->expansions, b = out->backtracks;
        pchie_htn_decomposition_free(out);
        out->expansions = e;
        out->backtracks = b;
        if (!err || pchie_htn_err_empty(err)) err_set(err, "decompose failed");
        return false;
    }
    if (out->tasks.n == 0) { err_set(err, "empty plan"); return false; }
    return true;
}

/* ---- planner ---- */
void pchie_htn_planner_init(pchie_htn_planner *p) { p->goal_id = 0; p->goal_set = false; }
void pchie_htn_planner_set_goal(pchie_htn_planner *p, uint32_t goal) { p->goal_id = goal; p->goal_set = true; }
/* Fails closed: false (and nothing appended) if the payload cannot be built or the chain refuses the record. */
static bool append_plan(const pchie_htn_plan *t, pchie_hash_chain *chain) {
    if (!chain) return true;
    if (t->n > (SIZE_MAX - 1) / 4) return false;
    uint8_t *payload = (uint8_t *)malloc(t->n * 4 + 1);
    if (!payload) return false;
    for (size_t i = 0; i < t->n; ++i) {
        const uint32_t id = t->v[i]->id;
        payload[4 * i] = (uint8_t)id; payload[4 * i + 1] = (uint8_t)(id >> 8);
        payload[4 * i + 2] = (uint8_t)(id >> 16); payload[4 * i + 3] = (uint8_t)(id >> 24);
    }
    pchie_chain_record r = {PCHIE_REC_CUSTOM, payload, t->n * 4};
    const bool ok = pchie_chain_append(chain, &r, NULL);
    free(payload);
    return ok;
}
bool pchie_htn_plan_goal(const pchie_htn_planner *p, const pchie_htn_domain *d, const char *world_text,
                         pchie_hash_chain *chain, pchie_htn_plan *out, pchie_htn_err *err) {
    (void)world_text;
    err_clear(err);
    out->n = 0;
    if (!p->goal_set) { err_set(err, "goal not set"); return false; }
    pchie_htn_decompose(d, p->goal_id, out, err);
    if (out->n == 0) {
        if (!err || pchie_htn_err_empty(err)) err_set(err, "empty plan");
        return false;
    }
    if (!append_plan(out, chain)) { out->n = 0; err_set(err, "chain append failed"); return false; }
    return true;
}
bool pchie_htn_plan_with_state(const pchie_htn_planner *p, const pchie_htn_domain *d, const pchie_htn_state *start,
                               const char *world_text, pchie_hash_chain *chain, pchie_htn_plan *out,
                               pchie_htn_err *err, pchie_htn_decomposition *detail) {
    (void)world_text;
    err_clear(err);
    out->n = 0;
    if (detail) pchie_htn_decomposition_free(detail);
    if (!p->goal_set) { err_set(err, "goal not set"); return false; }
    pchie_htn_decomposition dd;
    pchie_htn_decomposition_init(&dd);
    if (!pchie_htn_decompose_with_state(d, p->goal_id, start, &dd, err, PCHIE_HTN_DEFAULT_MAX_EXPANSIONS)) {
        if (!err || pchie_htn_err_empty(err)) err_set(err, "empty plan");
        if (detail) *detail = dd; else pchie_htn_decomposition_free(&dd);
        return false;
    }
    bool ok = true;
    for (size_t i = 0; i < dd.tasks.n && ok; ++i) ok = plan_push(out, dd.tasks.v[i]);
    if (!ok) err_set(err, "out of memory");
    else if (!append_plan(&dd.tasks, chain)) { ok = false; err_set(err, "chain append failed"); }
    if (!ok) { out->n = 0; if (detail) *detail = dd; else pchie_htn_decomposition_free(&dd); return false; }
    if (detail) *detail = dd; else pchie_htn_decomposition_free(&dd);
    return true;
}
