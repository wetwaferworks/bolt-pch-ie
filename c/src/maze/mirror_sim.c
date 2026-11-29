/* Bolt PCHIE (C port) - Mirror-Sim gate, pit-trap rule and side log. */
#include "pchie_c/mirror_sim.h"
#include "pchie_c/gguf.h"
#include "pchie_c/sha256.h"
#include <stdlib.h>
#include <string.h>

static const char *pit_name(const pchie_unsafe_rule *r) { (void)r; return PCHIE_PIT_TRAP_NAME; }
static bool pit_unsafe(const pchie_unsafe_rule *r, const pchie_maze *pre, pchie_action a, const pchie_maze *post) {
    (void)r; (void)a;
    return !pchie_maze_in_pit(pre) && pchie_maze_in_pit(post);
}
const pchie_unsafe_rule pchie_pit_trap_rule = {pit_name, pit_unsafe, NULL};

uint64_t pchie_mirror_fnv_bytes(const uint8_t *p, size_t n) {
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) { h ^= (uint64_t)p[i]; h *= 1099511628211ULL; }
    return h;
}
bool pchie_mirror_hash_world(const pchie_maze *g, uint8_t sha[32], bool *sha_set, uint64_t *fnv) {
    pchie_buf b;
    pchie_buf_init(&b);
    if (!pchie_maze_canonical_bytes(g, &b)) { pchie_buf_free(&b); return false; }
    if (b.len == 0) {
        *sha_set = false;
        *fnv = 0;
    } else {
        pchie_sha256(b.data, b.len, sha);
        *sha_set = true;
        *fnv = pchie_mirror_fnv_bytes(b.data, b.len);
    }
    pchie_buf_free(&b);
    return true;
}

void pchie_mirror_log_init(pchie_mirror_log *l) { memset(l, 0, sizeof *l); }
void pchie_mirror_log_free(pchie_mirror_log *l) { free(l->v); memset(l, 0, sizeof *l); }
bool pchie_mirror_log_append(pchie_mirror_log *l, const pchie_mirror_fork *f) {
    if (l->n == l->cap) {
        const size_t c = l->cap ? l->cap * 2 : 16;
        pchie_mirror_fork *p = realloc(l->v, c * sizeof *p);
        if (!p) return false;
        l->v = p;
        l->cap = c;
    }
    l->v[l->n++] = *f;
    return true;
}
int pchie_mirror_log_allowed(const pchie_mirror_log *l) {
    int n = 0;
    for (size_t i = 0; i < l->n; ++i) n += l->v[i].allowed ? 1 : 0;
    return n;
}
int pchie_mirror_log_refused(const pchie_mirror_log *l) {
    int n = 0;
    for (size_t i = 0; i < l->n; ++i) n += l->v[i].allowed ? 0 : 1;
    return n;
}
static void put_u32(pchie_buf *b, uint32_t v) {
    uint8_t t[4];
    for (int i = 0; i < 4; ++i) t[i] = (uint8_t)(v >> (8 * i));
    pchie_buf_append(b, t, 4);
}
static void put_u64(pchie_buf *b, uint64_t v) {
    uint8_t t[8];
    for (int i = 0; i < 8; ++i) t[i] = (uint8_t)(v >> (8 * i));
    pchie_buf_append(b, t, 8);
}
static void put_vec(pchie_buf *b, const uint8_t *v, bool set) {
    put_u32(b, set ? 32u : 0u);
    if (set) pchie_buf_append(b, v, 32);
}
bool pchie_mirror_log_canonical(const pchie_mirror_log *l, pchie_buf *b) {
    b->len = 0;
    put_u32(b, (uint32_t)l->n);
    for (size_t i = 0; i < l->n; ++i) {
        const pchie_mirror_fork *f = &l->v[i];
        put_vec(b, f->pre_sha, f->pre_sha_set);
        put_u64(b, f->pre_fnv);
        put_u32(b, (uint32_t)f->action);
        put_vec(b, f->pred_sha, f->pred_sha_set);
        put_u64(b, f->pred_fnv);
        const uint8_t al = f->allowed ? 1 : 0;
        pchie_buf_append(b, &al, 1);
        const size_t rl = strlen(f->rule_fired);
        put_u32(b, (uint32_t)rl);
        pchie_buf_append(b, f->rule_fired, rl);
        put_vec(b, f->real_post_sha, f->real_post_sha_set);
        put_u64(b, f->real_post_fnv);
    }
    return b->data != NULL || b->len == 0;
}
bool pchie_mirror_log_sha256(const pchie_mirror_log *l, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    const bool ok = pchie_mirror_log_canonical(l, &b);
    pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
    return ok;
}
uint64_t pchie_mirror_log_fnv(const pchie_mirror_log *l) {
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_mirror_log_canonical(l, &b);
    const uint64_t h = pchie_mirror_fnv_bytes(b.data, b.len);
    pchie_buf_free(&b);
    return h;
}

void pchie_mirror_gate_init(pchie_mirror_gate *g) { memset(g, 0, sizeof *g); }
bool pchie_mirror_gate_add_rule(pchie_mirror_gate *g, const pchie_unsafe_rule *r) {
    if (!r) return true;
    if (g->n_rules >= PCHIE_MIRROR_MAX_RULES) return false;
    g->rules[g->n_rules++] = r;
    return true;
}
void pchie_mirror_gate_use_default_pit_trap(pchie_mirror_gate *g) {
    g->n_rules = 0;
    g->rules[g->n_rules++] = &pchie_pit_trap_rule;
}
bool pchie_mirror_gate_simulate(const pchie_mirror_gate *g, const pchie_maze *pre, pchie_action a, pchie_mirror_decision *d) {
    memset(d, 0, sizeof *d);
    d->rule_fired = "";
    if (!pchie_mirror_hash_world(pre, d->pre_sha, &d->pre_sha_set, &d->pre_fnv)) return false;
    pchie_maze copy;
    pchie_maze_init(&copy);
    if (!pchie_maze_copy(&copy, pre)) { pchie_maze_free(&copy); return false; }
    if (!pchie_maze_apply(&copy, a)) {
        pchie_maze_free(&copy);
        return true; /* sim_applied = allowed = false */
    }
    d->sim_applied = true;
    if (!pchie_mirror_hash_world(&copy, d->pred_sha, &d->pred_sha_set, &d->pred_fnv)) { pchie_maze_free(&copy); return false; }
    for (size_t i = 0; i < g->n_rules; ++i) {
        const pchie_unsafe_rule *r = g->rules[i];
        if (r && r->is_unsafe(r, pre, a, &copy)) {
            d->allowed = false;
            d->rule_fired = r->name(r);
            pchie_maze_free(&copy);
            return true;
        }
    }
    d->allowed = true;
    pchie_maze_free(&copy);
    return true;
}

/* ---- MirrorSimPreview ---- */
bool pchie_mirror_preview_request(const char **err) {
    *err = PCHIE_MIRROR_PREVIEW_ERR;
    return false;
}

/* ---- PitBesidePath ---- */
int pchie_pit_beside_path_count(const pchie_maze *g) {
    int n = 0;
    for (int y = 0; y < g->h; ++y)
        for (int x = 0; x < g->w; ++x)
            if (pchie_maze_cell(g, x, y) == PCHIE_CELL_PIT) ++n;
    return n;
}
static bool reserved_cell(pchie_cell c) {
    return c == PCHIE_CELL_WALL || c == PCHIE_CELL_START || c == PCHIE_CELL_KEYA || c == PCHIE_CELL_DOORA ||
           c == PCHIE_CELL_EXIT || c == PCHIE_CELL_PIT;
}
bool pchie_pit_beside_path_make(pchie_maze *g) {
    if (!pchie_maze_generate(g, 1, 16, 16)) return false;
    pchie_action_list path = {0};
    if (!pchie_oracle_shortest_path(g, &path)) return false;
    const int w = g->w, h = g->h;
    uint8_t *onpath = calloc((size_t)w * (size_t)h, 1);
    pchie_maze walk;
    pchie_maze_init(&walk);
    if (!onpath || !pchie_maze_copy(&walk, g)) { free(onpath); pchie_action_list_free(&path); pchie_maze_free(&walk); return false; }
#define MARK(X, Y) do { if ((X) >= 0 && (Y) >= 0 && (X) < w && (Y) < h) onpath[(size_t)(Y) * (size_t)w + (size_t)(X)] = 1; } while (0)
#define IS_PATH(X, Y) ((X) < 0 || (Y) < 0 || (X) >= w || (Y) >= h || onpath[(size_t)(Y) * (size_t)w + (size_t)(X)] != 0)
    MARK(g->x, g->y);
    for (size_t i = 0; i < path.n; ++i) {
        if (!pchie_maze_apply(&walk, path.v[i])) break;
        MARK(walk.x, walk.y);
    }
    static const int dxs[4] = {0, 0, 1, -1}, dys[4] = {-1, 1, 0, 0};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (!IS_PATH(x, y)) continue;
            for (int k = 0; k < 4; ++k) {
                const int nx = x + dxs[k], ny = y + dys[k];
                if (!pchie_maze_in_bounds(g, nx, ny) || IS_PATH(nx, ny)) continue;
                if (reserved_cell(pchie_maze_cell(g, nx, ny))) continue;
                if (pchie_maze_walkable(g, nx, ny)) g->cells[(size_t)ny * (size_t)w + (size_t)nx] = PCHIE_CELL_PIT;
            }
        }
#undef MARK
#undef IS_PATH
    free(onpath);
    pchie_action_list_free(&path);
    pchie_maze_free(&walk);
    return true;
}
