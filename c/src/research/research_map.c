/* Bolt PCHIE (C port) - sorted map, ExperienceMap and Go-Explore. See include/pchie_c/research.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/harness.h"
#include "pchie_c/research.h"

#include <stdlib.h>
#include <string.h>

/* ---- pchie_kmap */
void pchie_kmap_init(pchie_kmap *m, size_t vsize) {
    memset(m, 0, sizeof *m);
    m->vsize = vsize ? vsize : 1;
}
void pchie_kmap_free(pchie_kmap *m) {
    free(m->keys);
    free(m->vals);
    const size_t vs = m->vsize;
    memset(m, 0, sizeof *m);
    m->vsize = vs;
}
static int k2cmp(pchie_k2 a, uint64_t hi, uint64_t lo) {
    if (a.hi != hi) return a.hi < hi ? -1 : 1;
    if (a.lo != lo) return a.lo < lo ? -1 : 1;
    return 0;
}
size_t pchie_kmap_lower(const pchie_kmap *m, uint64_t hi, uint64_t lo) {
    size_t a = 0, b = m->n;
    while (a < b) {
        const size_t mid = a + (b - a) / 2;
        if (k2cmp(m->keys[mid], hi, lo) < 0) a = mid + 1;
        else b = mid;
    }
    return a;
}
ptrdiff_t pchie_kmap_find(const pchie_kmap *m, uint64_t hi, uint64_t lo) {
    const size_t i = pchie_kmap_lower(m, hi, lo);
    return (i < m->n && k2cmp(m->keys[i], hi, lo) == 0) ? (ptrdiff_t)i : -1;
}
ptrdiff_t pchie_kmap_upsert(pchie_kmap *m, uint64_t hi, uint64_t lo, bool *created) {
    const size_t i = pchie_kmap_lower(m, hi, lo);
    if (created) *created = false;
    if (i < m->n && k2cmp(m->keys[i], hi, lo) == 0) return (ptrdiff_t)i;
    if (m->n == m->cap) {
        const size_t nc = m->cap ? m->cap * 2 : 16;
        pchie_k2 *k = realloc(m->keys, nc * sizeof *k);
        if (!k) { m->oom = true; return -1; }
        m->keys = k;
        uint8_t *v = realloc(m->vals, nc * m->vsize);
        if (!v) { m->oom = true; return -1; }
        m->vals = v;
        m->cap = nc;
    }
    memmove(&m->keys[i + 1], &m->keys[i], (m->n - i) * sizeof *m->keys);
    memmove(m->vals + (i + 1) * m->vsize, m->vals + i * m->vsize, (m->n - i) * m->vsize);
    m->keys[i].hi = hi;
    m->keys[i].lo = lo;
    memset(m->vals + i * m->vsize, 0, m->vsize);
    ++m->n;
    if (created) *created = true;
    return (ptrdiff_t)i;
}

/* ---- ExperienceMap */
void pchie_expmap_init(pchie_expmap *m) { pchie_kmap_init(&m->places, sizeof(pchie_place)); }
void pchie_expmap_free(pchie_expmap *m) { pchie_kmap_free(&m->places); }
bool pchie_expmap_ok(const pchie_expmap *m) { return !m->places.oom; }
static pchie_place *at(pchie_expmap *m, int32_t x, int32_t y) {
    const ptrdiff_t i = pchie_kmap_upsert(&m->places, pchie_place_key(x, y), 0, NULL);
    if (i < 0) return NULL;
    pchie_place *p = pchie_kmap_val(&m->places, (size_t)i);
    p->x = x;
    p->y = y;
    return p;
}
void pchie_expmap_stand(pchie_expmap *m, const pchie_self_obs *o) {
    pchie_place *p = at(m, o->x, o->y);
    if (!p) return;
    ++p->visits;
    p->saw_key = p->saw_key || o->key_here;
    p->saw_door = p->saw_door || o->door_near;
    p->saw_exit = p->saw_exit || o->at_exit;
}
void pchie_expmap_sense(pchie_expmap *m, int32_t x, int32_t y, uint8_t open_mask) {
    for (int k = 0; k < PCHIE_MOVES; ++k) {
        const bool open = (open_mask >> k) & 1;
        pchie_place *p = at(m, x, y);
        if (!p) return;
        p->edge[k] = open ? PCHIE_EDGE_OPEN : PCHIE_EDGE_BLOCKED;
        if (open && !at(m, x + pchie_move_dx(k), y + pchie_move_dy(k))) return;
    }
    for (int k = 0; k < PCHIE_MOVES; ++k) {
        const pchie_place *q = pchie_expmap_find(m, x + pchie_move_dx(k), y + pchie_move_dy(k));
        if (q && ((open_mask >> k) & 1)) {
            pchie_place *w = at(m, q->x, q->y);
            if (w) w->edge[pchie_reverse_move(k)] = PCHIE_EDGE_OPEN;
        }
    }
}
void pchie_expmap_tried(pchie_expmap *m, int32_t x, int32_t y, int move, bool moved) {
    if (move < 0 || move >= PCHIE_MOVES) return;
    pchie_place *p = at(m, x, y);
    if (!p) return;
    ++p->tries[move];
    p->edge[move] = moved ? PCHIE_EDGE_OPEN : PCHIE_EDGE_BLOCKED;
    if (moved) {
        pchie_place *q = at(m, x + pchie_move_dx(move), y + pchie_move_dy(move));
        if (q) q->edge[pchie_reverse_move(move)] = PCHIE_EDGE_OPEN;
    }
}
void pchie_expmap_forget_blocks(pchie_expmap *m, int32_t x, int32_t y) {
    const ptrdiff_t i = pchie_kmap_find(&m->places, pchie_place_key(x, y), 0);
    if (i < 0) return;
    pchie_place *p = pchie_kmap_val(&m->places, (size_t)i);
    for (int k = 0; k < PCHIE_MOVES; ++k)
        if (p->edge[k] == PCHIE_EDGE_BLOCKED) p->edge[k] = PCHIE_EDGE_UNKNOWN;
}
void pchie_expmap_forget_door_blocks(pchie_expmap *m) {
    for (size_t i = 0; i < m->places.n; ++i) {
        pchie_place *p = pchie_kmap_val(&m->places, i);
        if (p->saw_door)
            for (int k = 0; k < PCHIE_MOVES; ++k)
                if (p->edge[k] == PCHIE_EDGE_BLOCKED) p->edge[k] = PCHIE_EDGE_UNKNOWN;
    }
}
const pchie_place *pchie_expmap_find(const pchie_expmap *m, int32_t x, int32_t y) {
    const ptrdiff_t i = pchie_kmap_find(&m->places, pchie_place_key(x, y), 0);
    return i < 0 ? NULL : (const pchie_place *)pchie_kmap_val(&m->places, (size_t)i);
}
pchie_edge pchie_expmap_edge(const pchie_expmap *m, int32_t x, int32_t y, int move) {
    const pchie_place *p = pchie_expmap_find(m, x, y);
    return (p && move >= 0 && move < PCHIE_MOVES) ? (pchie_edge)p->edge[move] : PCHIE_EDGE_UNKNOWN;
}
static ptrdiff_t place_index(const pchie_expmap *m, int32_t x, int32_t y) {
    return pchie_kmap_find(&m->places, pchie_place_key(x, y), 0);
}
size_t pchie_expmap_path(const pchie_expmap *m, int32_t fx, int32_t fy, int32_t tx, int32_t ty, uint8_t **out, bool *ok) {
    *ok = false;
    *out = NULL;
    if (pchie_place_key(fx, fy) == pchie_place_key(tx, ty)) { *ok = true; return 0; }
    const ptrdiff_t s = place_index(m, fx, fy), g = place_index(m, tx, ty);
    if (s < 0 || g < 0) return 0;
    const size_t n = m->places.n;
    int32_t *from = malloc(n * sizeof *from);
    uint8_t *mv = malloc(n);
    int32_t *q = malloc(n * sizeof *q);
    if (!from || !mv || !q) { free(from); free(mv); free(q); return 0; }
    for (size_t i = 0; i < n; ++i) from[i] = -1;
    size_t qh = 0, qt = 0;
    from[s] = (int32_t)s;
    q[qt++] = (int32_t)s;
    while (qh < qt) {
        const int32_t k = q[qh++];
        if (k == g) break;
        const pchie_place *p = pchie_kmap_val(&m->places, (size_t)k);
        for (int d = 0; d < PCHIE_MOVES; ++d) {
            if (p->edge[d] != PCHIE_EDGE_OPEN) continue;
            const ptrdiff_t nb = place_index(m, p->x + pchie_move_dx(d), p->y + pchie_move_dy(d));
            if (nb < 0 || from[nb] >= 0) continue;
            from[nb] = k;
            mv[nb] = (uint8_t)d;
            q[qt++] = (int32_t)nb;
        }
    }
    size_t len = 0;
    if (from[g] >= 0) {
        for (int32_t k = (int32_t)g; k != (int32_t)s; k = from[k]) ++len;
        uint8_t *path = malloc(len ? len : 1);
        if (path) {
            size_t i = len;
            for (int32_t k = (int32_t)g; k != (int32_t)s; k = from[k]) path[--i] = mv[k];
            *out = path;
            *ok = true;
        } else len = 0;
    }
    free(from);
    free(mv);
    free(q);
    return len;
}
bool pchie_expmap_nearest_frontier(const pchie_expmap *m, int32_t fx, int32_t fy, int32_t *tx, int32_t *ty) {
    const ptrdiff_t s = place_index(m, fx, fy);
    if (s < 0) return false;
    const size_t n = m->places.n;
    uint8_t *seen = calloc(n, 1);
    int32_t *q = malloc(n * sizeof *q);
    bool found = false;
    if (seen && q) {
        size_t qh = 0, qt = 0;
        q[qt++] = (int32_t)s;
        seen[s] = 1;
        while (qh < qt && !found) {
            const pchie_place *p = pchie_kmap_val(&m->places, (size_t)q[qh++]);
            for (int d = 0; d < PCHIE_MOVES; ++d)
                if (p->edge[d] == PCHIE_EDGE_UNKNOWN) { *tx = p->x; *ty = p->y; found = true; break; }
            if (found) break;
            for (int d = 0; d < PCHIE_MOVES; ++d) {
                if (p->edge[d] != PCHIE_EDGE_OPEN) continue;
                const ptrdiff_t nb = place_index(m, p->x + pchie_move_dx(d), p->y + pchie_move_dy(d));
                if (nb < 0 || seen[nb]) continue;
                seen[nb] = 1;
                q[qt++] = (int32_t)nb;
            }
        }
    }
    free(seen);
    free(q);
    return found;
}
bool pchie_expmap_canonical(const pchie_expmap *m, pchie_buf *o) {
    bool ok = pchie_buf_printf(o, "experience_map.v1|%zu", m->places.n);
    for (size_t i = 0; ok && i < m->places.n; ++i) {
        const pchie_place *p = pchie_kmap_val(&m->places, i);
        ok = pchie_buf_printf(o, "|%d,%d,%u,%d%d%d%d,%d%d%d", (int)p->x, (int)p->y, (unsigned)p->visits, p->edge[0], p->edge[1],
                              p->edge[2], p->edge[3], (int)p->saw_key, (int)p->saw_door, (int)p->saw_exit);
    }
    return ok;
}

/* ---- Go-Explore archive */
static void archive_observe(pchie_go_archive *a, const pchie_self_obs *o, uint32_t step) {
    bool created = false;
    const ptrdiff_t i = pchie_kmap_upsert(&a->cells, pchie_cell_key(o, a->use_heading), 0, &created);
    if (i < 0) return;
    pchie_archive_cell *c = pchie_kmap_val(&a->cells, (size_t)i);
    if (created) {
        c->x = o->x;
        c->y = o->y;
        c->have_key = o->have_key;
        c->first_step = step;
    }
    ++c->visits;
}
static bool archive_select(const pchie_go_archive *a, const pchie_expmap *map, bool have_key, uint64_t *out_key) {
    for (int pass = 0; pass < 2; ++pass) {
        bool found = false;
        uint64_t best_w = 0, best_k = 0;
        uint32_t best_first = 0;
        for (size_t i = 0; i < a->cells.n; ++i) {
            const pchie_archive_cell *c = pchie_kmap_val(&a->cells, i);
            const uint64_t key = a->cells.keys[i].hi;
            if (pass == 0 && c->have_key != have_key) continue;
            uint64_t w = ((uint64_t)1 << 20) / (1 + (uint64_t)c->chosen) + ((uint64_t)1 << 19) / (1 + (uint64_t)c->visits);
            const pchie_place *p = pchie_expmap_find(map, c->x, c->y);
            if (p)
                for (int d = 0; d < PCHIE_MOVES; ++d)
                    if (p->edge[d] == PCHIE_EDGE_UNKNOWN) { w += (uint64_t)1 << 20; break; }
            const bool better = !found || w > best_w ||
                                (w == best_w && (c->first_step < best_first || (c->first_step == best_first && key < best_k)));
            if (better) { found = true; best_w = w; best_k = key; best_first = c->first_step; }
        }
        if (found) { *out_key = best_k; return true; }
    }
    return false;
}
bool pchie_go_archive_canonical(const pchie_go_archive *a, pchie_buf *o) {
    bool ok = pchie_buf_printf(o, "go_explore_archive.v1|%d|%zu", (int)a->use_heading, a->cells.n);
    for (size_t i = 0; ok && i < a->cells.n; ++i) {
        const pchie_archive_cell *c = pchie_kmap_val(&a->cells, i);
        ok = pchie_buf_printf(o, "|%llu,%u,%u,%u", (unsigned long long)a->cells.keys[i].hi, (unsigned)c->visits,
                              (unsigned)c->chosen, (unsigned)c->first_step);
    }
    return ok;
}

/* ---- Go-Explore policy */
void pchie_goexplore_init(pchie_goexplore *p, pchie_goexplore_cfg cfg) {
    memset(p, 0, sizeof *p);
    p->cfg = cfg;
    pchie_expmap_init(&p->map);
    p->archive.use_heading = cfg.use_heading;
    pchie_kmap_init(&p->archive.cells, sizeof(pchie_archive_cell));
    pchie_kmap_init(&p->used_at, 1);
    p->phase = PCHIE_GO_EXPLORE;
    p->budget = cfg.explore_steps;
    p->last = pchie_self_obs_zero();
    p->last_choice = -2;
}
void pchie_goexplore_free(pchie_goexplore *p) {
    pchie_expmap_free(&p->map);
    pchie_kmap_free(&p->archive.cells);
    pchie_kmap_free(&p->used_at);
    free(p->path);
    memset(p, 0, sizeof *p);
}
bool pchie_goexplore_ok(const pchie_goexplore *p) {
    return pchie_expmap_ok(&p->map) && !p->archive.cells.oom && !p->used_at.oom && p->path_cap != (size_t)-1;
}
static void path_clear(pchie_goexplore *p) { p->path_head = p->path_len = 0; }
static void path_assign(pchie_goexplore *p, const uint8_t *src, size_t n) {
    path_clear(p);
    if (n > p->path_cap) {
        uint8_t *q = realloc(p->path, n);
        if (!q) { p->path_cap = (size_t)-1; return; }
        p->path = q;
        p->path_cap = n;
    }
    if (n) memcpy(p->path, src, n);
    p->path_len = n;
}
static bool usable(const pchie_goexplore *p, const pchie_self_obs *o, int m) {
    if (o->danger_mask & (1u << m)) return false;
    return pchie_expmap_edge(&p->map, o->x, o->y, m) != PCHIE_EDGE_BLOCKED;
}
static int explore_move(const pchie_goexplore *p, const pchie_self_obs *o) {
    if (pchie_expmap_edge(&p->map, o->x, o->y, o->heading) == PCHIE_EDGE_UNKNOWN && usable(p, o, o->heading)) return o->heading;
    for (int m = 0; m < PCHIE_MOVES; ++m)
        if (pchie_expmap_edge(&p->map, o->x, o->y, m) == PCHIE_EDGE_UNKNOWN && usable(p, o, m)) return m;
    int best = -1;
    uint64_t best_cost = 0;
    for (int m = 0; m < PCHIE_MOVES; ++m) {
        if (pchie_expmap_edge(&p->map, o->x, o->y, m) != PCHIE_EDGE_OPEN || !usable(p, o, m)) continue;
        const pchie_place *q = pchie_expmap_find(&p->map, o->x + pchie_move_dx(m), o->y + pchie_move_dy(m));
        uint64_t cost = (q ? (uint64_t)q->visits : 0) * 4;
        if (p->step > 0 && m == pchie_reverse_move(o->heading)) cost += 2;
        if (best < 0 || cost < best_cost) { best = m; best_cost = cost; }
    }
    return best;
}
static void plan_return(pchie_goexplore *p, const pchie_self_obs *o) {
    path_clear(p);
    uint64_t target = 0;
    bool ok = false;
    if (archive_select(&p->archive, &p->map, o->have_key, &target)) {
        const ptrdiff_t i = pchie_kmap_find(&p->archive.cells, target, 0);
        pchie_archive_cell *c = pchie_kmap_val(&p->archive.cells, (size_t)i);
        ++c->chosen;
        uint8_t *path = NULL;
        const size_t n = pchie_expmap_path(&p->map, o->x, o->y, c->x, c->y, &path, &ok);
        if (ok) path_assign(p, path, n);
        free(path);
    }
    if (!ok) {
        int32_t tx = 0, ty = 0;
        if (pchie_expmap_nearest_frontier(&p->map, o->x, o->y, &tx, &ty)) {
            uint8_t *path = NULL;
            const size_t n = pchie_expmap_path(&p->map, o->x, o->y, tx, ty, &path, &ok);
            if (ok) path_assign(p, path, n);
            free(path);
        }
    }
    ++p->returns;
    p->phase = p->path_len == 0 ? PCHIE_GO_EXPLORE : PCHIE_GO_RETURN;
    p->budget = p->cfg.explore_steps;
}
static int choose(pchie_goexplore *p, const pchie_self_obs *o) {
    p->last = *o;
    pchie_expmap_stand(&p->map, o);
    archive_observe(&p->archive, o, p->step);
    ++p->step;
    if (o->at_exit) return -1;
    if (o->key_here && !o->have_key) return PCHIE_PICKUP;
    if (o->door_near && o->have_key && pchie_kmap_find(&p->used_at, pchie_place_key(o->x, o->y), 0) < 0) return PCHIE_USE;
    for (int guard = 0; guard < 3; ++guard) {
        if (p->phase == PCHIE_GO_RETURN) {
            if (p->path_len) {
                const int m = p->path[p->path_head];
                if (usable(p, o, m)) {
                    ++p->path_head;
                    --p->path_len;
                    return m;
                }
                ++p->failed_returns;
            }
            p->phase = PCHIE_GO_EXPLORE;
            p->budget = p->cfg.explore_steps;
        }
        if (p->budget > 0) {
            const int m = explore_move(p, o);
            if (m >= 0) { --p->budget; return m; }
        }
        plan_return(p, o);
    }
    return explore_move(p, o);
}
int pchie_goexplore_decide(pchie_goexplore *p, const pchie_self_obs *o) {
    p->last_choice = choose(p, o);
    return p->last_choice;
}
void pchie_goexplore_outcome(pchie_goexplore *p, int action, bool succeeded) {
    if (action != p->last_choice && p->phase == PCHIE_GO_RETURN) {
        path_clear(p);
        p->phase = PCHIE_GO_EXPLORE;
    }
    p->last_choice = -2;
    if (action >= 0 && action < PCHIE_MOVES) {
        pchie_expmap_tried(&p->map, p->last.x, p->last.y, action, succeeded);
        if (!succeeded && p->phase == PCHIE_GO_RETURN) {
            ++p->failed_returns;
            path_clear(p);
            p->phase = PCHIE_GO_EXPLORE;
        }
    } else if (action == PCHIE_USE) {
        pchie_kmap_upsert(&p->used_at, pchie_place_key(p->last.x, p->last.y), 0, NULL);
        if (succeeded) pchie_expmap_forget_door_blocks(&p->map);
    }
}
bool pchie_goexplore_digest(const pchie_goexplore *p, char out[65]) {
    pchie_buf b;
    pchie_buf_init(&b);
    const bool ok = pchie_go_archive_canonical(&p->archive, &b) && pchie_buf_append(&b, "\n", 1) &&
                    pchie_expmap_canonical(&p->map, &b);
    pchie_sha256_hex(b.data ? (const void *)b.data : "", b.len, out);
    pchie_buf_free(&b);
    return ok && pchie_goexplore_ok(p);
}
