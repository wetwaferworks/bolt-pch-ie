/* Bolt PCHIE (C port) - rl::LoopGuard v2. */
#include "pchie_c/loop_guard.h"
#include "pchie_c/maze.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void pchie_loop_guard_init(pchie_loop_guard *g) {
    memset(g, 0, sizeof *g);
    g->enabled = true;
}
static void clear_log(pchie_loop_guard *g) {
    for (size_t i = 0; i < g->n_log; ++i) free(g->log[i]);
    g->n_log = 0;
}
void pchie_loop_guard_free(pchie_loop_guard *g) {
    clear_log(g);
    free(g->log);
    free(g->visits);
    free(g->taboo);
    memset(g, 0, sizeof *g);
}
void pchie_loop_guard_reset(pchie_loop_guard *g) {
    g->force = g->caution = g->have_prev = g->have_last = false;
    g->prev = g->last = 0;
    g->triggers = 0;
    g->n_visits = 0;
    g->n_taboo = 0;
    g->note[0] = 0;
    clear_log(g);
}
void pchie_loop_guard_set_enabled(pchie_loop_guard *g, bool on) {
    g->enabled = on;
    if (!on) pchie_loop_guard_reset(g);
}
static void log_push(pchie_loop_guard *g, const char *s) {
    if (g->n_log == g->cap_log) {
        const size_t c = g->cap_log ? g->cap_log * 2 : 8;
        char **p = realloc(g->log, c * sizeof *p);
        if (!p) { g->oom = true; return; }
        g->log = p;
        g->cap_log = c;
    }
    const size_t n = strlen(s);
    char *d = malloc(n + 1);
    if (!d) { g->oom = true; return; }
    memcpy(d, s, n + 1);
    g->log[g->n_log++] = d;
}
static int visit_inc(pchie_loop_guard *g, uint64_t key) {
    size_t lo = 0, hi = g->n_visits;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (g->visits[mid].key < key) lo = mid + 1; else hi = mid;
    }
    if (lo < g->n_visits && g->visits[lo].key == key) return ++g->visits[lo].count;
    if (g->n_visits == g->cap_visits) {
        const size_t c = g->cap_visits ? g->cap_visits * 2 : 32;
        pchie_loop_visit *p = realloc(g->visits, c * sizeof *p);
        if (!p) { g->oom = true; return 0; }
        g->visits = p;
        g->cap_visits = c;
    }
    memmove(g->visits + lo + 1, g->visits + lo, (g->n_visits - lo) * sizeof *g->visits);
    g->visits[lo].key = key;
    g->visits[lo].count = 1;
    ++g->n_visits;
    return 1;
}
static size_t taboo_lb(const pchie_loop_guard *g, uint64_t key) {
    size_t lo = 0, hi = g->n_taboo;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (g->taboo[mid] < key) lo = mid + 1; else hi = mid;
    }
    return lo;
}
bool pchie_loop_guard_taboo(const pchie_loop_guard *g, uint64_t key) {
    const size_t i = taboo_lb(g, key);
    return i < g->n_taboo && g->taboo[i] == key;
}
static void taboo_insert(pchie_loop_guard *g, uint64_t key) {
    const size_t i = taboo_lb(g, key);
    if (i < g->n_taboo && g->taboo[i] == key) return;
    if (g->n_taboo == g->cap_taboo) {
        const size_t c = g->cap_taboo ? g->cap_taboo * 2 : 8;
        uint64_t *p = realloc(g->taboo, c * sizeof *p);
        if (!p) { g->oom = true; return; }
        g->taboo = p;
        g->cap_taboo = c;
    }
    memmove(g->taboo + i + 1, g->taboo + i, (g->n_taboo - i) * sizeof *g->taboo);
    g->taboo[i] = key;
    ++g->n_taboo;
}
void pchie_loop_guard_after_commit(pchie_loop_guard *g, uint64_t key, size_t committed_steps, int x, int y,
                                   const char *task_name) {
    if (!g->enabled) return;
    char b[240];
    if (g->force) {
        g->force = false;
        g->n_taboo = 0;
        g->n_visits = 0;
        snprintf(b, sizeof b, "loop guard: reasoning check #%d committed step %zu -> cell (%d,%d)", g->triggers,
                 committed_steps, x, y);
        log_push(g, b);
    }
    const int n = visit_inc(g, key);
    g->prev = g->have_last ? g->last : key;
    g->have_prev = g->have_last;
    g->last = key;
    g->have_last = true;
    if (n >= PCHIE_LOOP_TRIGGER_ENTRY) {
        ++g->triggers;
        if (g->have_prev) taboo_insert(g, g->prev);
        g->caution = true;
        g->force = true;
        snprintf(b, sizeof b,
                 "loop guard: TRIGGER #%d at committed step %zu, cell (%d,%d) entered %d times; %zu loop cells; forcing a new decision point + reasoning check; cautious crossing ON",
                 g->triggers, committed_steps, x, y, n, g->n_taboo);
        log_push(g, b);
        snprintf(g->note, sizeof g->note,
                 "%s LOOP at (%d,%d) x%d. Do not turn back. Check the next cell and cross carefully forward.",
                 task_name ? task_name : "", x, y, n);
    }
}
uint64_t pchie_loop_guard_reseed(const pchie_loop_guard *g, uint64_t step_seed) {
    return pchie_loop_guard_forcing(g) ? pchie_splitmix64(step_seed ^ PCHIE_LOOP_SEED_SALT ^ (uint64_t)g->triggers)
                                       : step_seed;
}
size_t pchie_loop_guard_root_filter(const pchie_loop_guard *g, const int *legal, size_t n, pchie_loop_next_key nk,
                                    void *ctx, int *keep) {
    if (!pchie_loop_guard_forcing(g) || g->n_taboo == 0 || n == 0) {
        memcpy(keep, legal, n * sizeof *legal);
        return n;
    }
    size_t k = 0;
    for (size_t i = 0; i < n; ++i) {
        uint64_t key = 0;
        if (nk(ctx, legal[i], &key) && !pchie_loop_guard_taboo(g, key)) keep[k++] = legal[i];
    }
    if (k == 0) {
        memcpy(keep, legal, n * sizeof *legal);
        return n;
    }
    return k;
}
