/* Bolt PCHIE (C port) - maze grid and BFS oracle. Port of MazeGrid.h / MazeOracle.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/maze.h"
#include <stdlib.h>
#include <string.h>

uint64_t pchie_splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

uint64_t pchie_node_seed_child(uint64_t parent_seed, int32_t token, uint32_t depth) {
    return pchie_splitmix64(parent_seed ^ (uint64_t)(uint32_t)token ^ (uint64_t)depth);
}

double pchie_node_seed_uniform(uint64_t x) { return ((double)(x >> 11) + 0.5) * (1.0 / 9007199254740992.0); }

static size_t idx(const pchie_maze *m, int x, int y) { return (size_t)y * (size_t)m->w + (size_t)x; }

void pchie_maze_init(pchie_maze *m) { memset(m, 0, sizeof *m); }

void pchie_maze_free(pchie_maze *m) {
    free(m->cells);
    pchie_maze_init(m);
}

static bool alloc_cells(pchie_maze *m, uint8_t fill) {
    const size_t n = (size_t)m->w * (size_t)m->h;
    free(m->cells);
    m->cells = (uint8_t *)malloc(n ? n : 1);
    if (!m->cells) return false;
    memset(m->cells, fill, n);
    return true;
}

bool pchie_maze_copy(pchie_maze *dst, const pchie_maze *src) {
    uint8_t *keep = dst->cells;
    const size_t n = (size_t)src->w * (size_t)src->h;
    uint8_t *c = (uint8_t *)malloc(n ? n : 1);
    if (!c) return false;
    if (n) memcpy(c, src->cells, n);
    free(keep);
    *dst = *src;
    dst->cells = c;
    return true;
}

bool pchie_maze_in_bounds(const pchie_maze *m, int x, int y) { return x >= 0 && y >= 0 && x < m->w && y < m->h; }

pchie_cell pchie_maze_cell(const pchie_maze *m, int x, int y) {
    if (!pchie_maze_in_bounds(m, x, y)) return PCHIE_CELL_WALL;
    return (pchie_cell)m->cells[idx(m, x, y)];
}

bool pchie_maze_is_pit(const pchie_maze *m, int x, int y) {
    return pchie_maze_in_bounds(m, x, y) && m->cells[idx(m, x, y)] == PCHIE_CELL_PIT;
}

bool pchie_maze_in_pit(const pchie_maze *m) { return pchie_maze_is_pit(m, m->x, m->y); }

bool pchie_maze_walkable(const pchie_maze *m, int x, int y) {
    if (!pchie_maze_in_bounds(m, x, y)) return false;
    const uint8_t c = m->cells[idx(m, x, y)];
    if (c == PCHIE_CELL_WALL) return false;
    if (c == PCHIE_CELL_DOORA && !m->door_open) return false;
    return true; /* Pit is enterable (fall in); not a wall. */
}

bool pchie_maze_walkable_safe(const pchie_maze *m, int x, int y) {
    return pchie_maze_walkable(m, x, y) && !pchie_maze_is_pit(m, x, y);
}

bool pchie_maze_on_key(const pchie_maze *m) {
    return pchie_maze_in_bounds(m, m->x, m->y) && m->cells[idx(m, m->x, m->y)] == PCHIE_CELL_KEYA && !m->have_key;
}

bool pchie_maze_at_exit(const pchie_maze *m) {
    return pchie_maze_in_bounds(m, m->x, m->y) && m->cells[idx(m, m->x, m->y)] == PCHIE_CELL_EXIT;
}

bool pchie_maze_find(const pchie_maze *m, pchie_cell c, int *ox, int *oy) {
    for (int y = 0; y < m->h; ++y)
        for (int x = 0; x < m->w; ++x)
            if (m->cells[idx(m, x, y)] == (uint8_t)c) {
                *ox = x;
                *oy = y;
                return true;
            }
    *ox = *oy = -1;
    return false;
}

bool pchie_maze_adjacent_to_door(const pchie_maze *m) {
    int dx = 0, dy = 0;
    if (!pchie_maze_find(m, PCHIE_CELL_DOORA, &dx, &dy)) return false;
    const int ax = m->x > dx ? m->x - dx : dx - m->x;
    const int ay = m->y > dy ? m->y - dy : dy - m->y;
    return (ax + ay) == 1;
}

uint32_t pchie_maze_legal_actions(const pchie_maze *m, pchie_action out[6]) {
    uint32_t n = 0;
    if (pchie_maze_in_pit(m)) return 0; /* fail/stuck: no further moves, never a win */
    if (pchie_maze_walkable(m, m->x, m->y - 1)) out[n++] = PCHIE_ACT_NORTH;
    if (pchie_maze_walkable(m, m->x, m->y + 1)) out[n++] = PCHIE_ACT_SOUTH;
    if (pchie_maze_walkable(m, m->x + 1, m->y)) out[n++] = PCHIE_ACT_EAST;
    if (pchie_maze_walkable(m, m->x - 1, m->y)) out[n++] = PCHIE_ACT_WEST;
    if (pchie_maze_on_key(m)) out[n++] = PCHIE_ACT_PICKUP;
    if (m->have_key && !m->door_open && pchie_maze_adjacent_to_door(m)) out[n++] = PCHIE_ACT_USE;
    return n;
}

static bool step(pchie_maze *m, int dx, int dy) {
    const int nx = m->x + dx, ny = m->y + dy;
    if (!pchie_maze_walkable(m, nx, ny)) return false;
    m->x = nx;
    m->y = ny;
    return true;
}

/* Moves the agent; when cells_too is false a Pickup only sets have_key (the BFS: once the
 * key is held, on_key is false whatever the cell says, and no move reads the KeyA cell). */
static bool apply_ex(pchie_maze *m, pchie_action a, bool cells_too) {
    if (pchie_maze_in_pit(m)) return false; /* stuck: cannot leave or act, never a win */
    switch (a) {
    case PCHIE_ACT_NORTH: return step(m, 0, -1);
    case PCHIE_ACT_SOUTH: return step(m, 0, 1);
    case PCHIE_ACT_EAST: return step(m, 1, 0);
    case PCHIE_ACT_WEST: return step(m, -1, 0);
    case PCHIE_ACT_PICKUP:
        if (!pchie_maze_on_key(m)) return false;
        m->have_key = true;
        if (cells_too) m->cells[idx(m, m->x, m->y)] = PCHIE_CELL_FLOOR;
        return true;
    case PCHIE_ACT_USE:
        if (!(m->have_key && !m->door_open && pchie_maze_adjacent_to_door(m))) return false;
        m->door_open = true;
        return true;
    default: return false;
    }
}

bool pchie_maze_apply(pchie_maze *m, pchie_action a) { return apply_ex(m, a, true); }

bool pchie_maze_canonical_bytes(const pchie_maze *m, pchie_buf *b) {
    uint8_t h[26];
    for (int i = 0; i < 8; ++i) h[i] = (uint8_t)(m->seed >> (8 * i));
    const uint32_t v[4] = {(uint32_t)m->w, (uint32_t)m->h, (uint32_t)m->x, (uint32_t)m->y};
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < 4; ++i) h[8 + 4 * k + i] = (uint8_t)(v[k] >> (8 * i));
    h[24] = m->have_key ? 1 : 0;
    h[25] = m->door_open ? 1 : 0;
    return pchie_buf_append(b, h, sizeof h) && pchie_buf_append(b, m->cells, (size_t)m->w * (size_t)m->h);
}

bool pchie_maze_equal(const pchie_maze *a, const pchie_maze *b) {
    if (!(a->seed == b->seed && a->w == b->w && a->h == b->h && a->x == b->x && a->y == b->y &&
          a->have_key == b->have_key && a->door_open == b->door_open))
        return false;
    const size_t n = (size_t)a->w * (size_t)a->h;
    return n == 0 || memcmp(a->cells, b->cells, n) == 0;
}

bool pchie_maze_closed_box(pchie_maze *m, int width, int height) {
    pchie_maze_free(m);
    m->w = width < 0 ? 0 : width;
    m->h = height < 0 ? 0 : height;
    return alloc_cells(m, PCHIE_CELL_WALL);
}

bool pchie_maze_pit_safe_bypass(pchie_maze *m) {
    pchie_maze_free(m);
    m->w = 7;
    m->h = 6;
    if (!alloc_cells(m, PCHIE_CELL_WALL)) return false;
    static const struct { int x, y; uint8_t c; } set[] = {
        {1, 1, PCHIE_CELL_START}, {3, 1, PCHIE_CELL_FLOOR}, {5, 1, PCHIE_CELL_EXIT}, {1, 2, PCHIE_CELL_FLOOR},
        {2, 2, PCHIE_CELL_PIT},   {3, 2, PCHIE_CELL_FLOOR}, {4, 2, PCHIE_CELL_FLOOR}, {5, 2, PCHIE_CELL_FLOOR},
        {1, 3, PCHIE_CELL_FLOOR}, {5, 3, PCHIE_CELL_FLOOR}, {1, 4, PCHIE_CELL_FLOOR}, {2, 4, PCHIE_CELL_FLOOR},
        {3, 4, PCHIE_CELL_FLOOR}, {4, 4, PCHIE_CELL_FLOOR}, {5, 4, PCHIE_CELL_FLOOR}};
    for (size_t i = 0; i < sizeof set / sizeof set[0]; ++i) m->cells[idx(m, set[i].x, set[i].y)] = set[i].c;
    m->x = 1;
    m->y = 1;
    return true;
}

static void set_floor_interior(pchie_maze *m, int x, int y) {
    if (x <= 0 || y <= 0 || x >= m->w - 1 || y >= m->h - 1) return;
    m->cells[idx(m, x, y)] = PCHIE_CELL_FLOOR;
}

static void carve_run(pchie_maze *m, int sx, int sy, int tx, int ty, bool horiz) {
    int x = sx, y = sy;
    if (horiz) {
        while (x != tx) { x += (tx > x) ? 1 : -1; set_floor_interior(m, x, y); }
        while (y != ty) { y += (ty > y) ? 1 : -1; set_floor_interior(m, x, y); }
    } else {
        while (y != ty) { y += (ty > y) ? 1 : -1; set_floor_interior(m, x, y); }
        while (x != tx) { x += (tx > x) ? 1 : -1; set_floor_interior(m, x, y); }
    }
}

static void carve(pchie_maze *m, int x0, int y0, int x1, int y1, uint64_t *rng) {
    const bool horiz_first = (pchie_splitmix64(*rng) & 1ull) != 0;
    *rng = pchie_splitmix64(*rng);
    carve_run(m, x0, y0, x1, y1, horiz_first);
}

static bool reachable_door_closed(const pchie_maze *m, pchie_cell target) {
    if (m->w <= 0 || m->h <= 0) return false;
    int kx = -1, ky = -1;
    if (!pchie_maze_find(m, target, &kx, &ky)) return false;
    const int n = m->w * m->h;
    uint8_t *seen = (uint8_t *)calloc((size_t)n, 1);
    int *st = (int *)malloc(sizeof(int) * (size_t)n); /* every cell is pushed at most once */
    bool found = false;
    if (!seen || !st) { free(seen); free(st); return false; }
    size_t sp = 0;
#define PUSH(px, py)                                                                         \
    do {                                                                                     \
        const int qx = (px), qy = (py);                                                      \
        if (pchie_maze_in_bounds(m, qx, qy)) {                                               \
            const uint8_t c = m->cells[idx(m, qx, qy)];                                      \
            if (c != PCHIE_CELL_WALL && c != PCHIE_CELL_DOORA) {                             \
                const int i_ = qy * m->w + qx;                                               \
                if (!seen[i_]) { seen[i_] = 1; st[sp++] = i_; }                              \
            }                                                                                \
        }                                                                                    \
    } while (0)
    PUSH(m->x, m->y);
    while (sp > 0) {
        const int i = st[--sp];
        const int x = i % m->w, y = i / m->w;
        if (x == kx && y == ky) { found = true; break; }
        PUSH(x, y - 1);
        PUSH(x, y + 1);
        PUSH(x + 1, y);
        PUSH(x - 1, y);
    }
#undef PUSH
    free(seen);
    free(st);
    return found;
}

static void layout_fallback(pchie_maze *m) {
    memset(m->cells, PCHIE_CELL_WALL, (size_t)m->w * (size_t)m->h);
    const int sx = 1, sy = 1, kx = m->w - 3, ky = 1, dx = m->w - 3, dy = m->h - 3, ex = 1, ey = m->h - 2;
    uint64_t rng = pchie_splitmix64(m->seed ^ 0xB1FBULL);
    set_floor_interior(m, sx, sy);
    set_floor_interior(m, kx, ky);
    set_floor_interior(m, dx, dy);
    set_floor_interior(m, ex, ey);
    carve(m, sx, sy, kx, ky, &rng);
    carve(m, kx, ky, dx, dy, &rng);
    carve(m, dx, dy, ex, ey, &rng);
    m->cells[idx(m, sx, sy)] = PCHIE_CELL_START;
    m->cells[idx(m, kx, ky)] = PCHIE_CELL_KEYA;
    m->cells[idx(m, dx, dy)] = PCHIE_CELL_DOORA;
    m->cells[idx(m, ex, ey)] = PCHIE_CELL_EXIT;
    m->x = sx;
    m->y = sy;
    m->have_key = false;
    m->door_open = false;
}

static int rint_(uint64_t *rng, int lo, int hi) {
    if (hi <= lo) return lo;
    *rng = pchie_splitmix64(*rng);
    return lo + (int)(*rng % (uint64_t)(hi - lo + 1));
}

static bool occupied(int x, int y, int n, const int *xs, const int *ys) {
    for (int i = 0; i < n; ++i)
        if (xs[i] == x && ys[i] == y) return true;
    return false;
}

bool pchie_maze_generate(pchie_maze *m, uint64_t seed, int width, int height) {
    pchie_maze_free(m);
    m->seed = seed;
    m->w = width;
    m->h = height;
    if (m->w < 5 || m->h < 5) {
        if (m->w < 0) m->w = 0;
        if (m->h < 0) m->h = 0;
        return alloc_cells(m, PCHIE_CELL_WALL);
    }
    if (!alloc_cells(m, PCHIE_CELL_WALL)) return false;
    uint64_t rng = pchie_splitmix64(seed ^ 0xB100000000000001ULL);
    const int w = m->w, h = m->h;
    int sx = 1, sy = 1, kx = w - 3, ky = 1, dx = w - 3, dy = h - 3, ex = 1, ey = h - 2;
    /* Seeded interior placements; fall back to the corridor corners if they collide. */
    for (int t = 0; t < 64; ++t) {
        const int x = rint_(&rng, 1, w - 2);
        const int y = rint_(&rng, 1, h - 2);
        const int xs[1] = {sx}, ys[1] = {sy};
        if (!occupied(x, y, 1, xs, ys)) { kx = x; ky = y; break; }
    }
    for (int t = 0; t < 64; ++t) {
        const int x = rint_(&rng, 1, w - 2);
        const int y = rint_(&rng, 1, h - 2);
        const int xs[2] = {sx, kx}, ys[2] = {sy, ky};
        if (!occupied(x, y, 2, xs, ys)) { dx = x; dy = y; break; }
    }
    for (int t = 0; t < 64; ++t) {
        const int x = rint_(&rng, 1, w - 2);
        const int y = rint_(&rng, 1, h - 2);
        const int xs[3] = {sx, kx, dx}, ys[3] = {sy, ky, dy};
        if (!occupied(x, y, 3, xs, ys)) { ex = x; ey = y; break; }
    }
    /* Final collision fallback (always distinct for w,h >= 5). */
    if ((kx == sx && ky == sy) || (dx == sx && dy == sy) || (dx == kx && dy == ky) || (ex == sx && ey == sy) ||
        (ex == kx && ey == ky) || (ex == dx && ey == dy)) {
        sx = 1; sy = 1;
        kx = w - 3; ky = 1;
        dx = w - 3; dy = h - 3;
        ex = 1; ey = h - 2;
    }
    set_floor_interior(m, sx, sy);
    set_floor_interior(m, kx, ky);
    set_floor_interior(m, dx, dy);
    set_floor_interior(m, ex, ey);
    carve(m, sx, sy, kx, ky, &rng);
    carve(m, kx, ky, dx, dy, &rng);
    carve(m, dx, dy, ex, ey, &rng);

    const int extras = w + h;
    for (int i = 0; i < extras; ++i) {
        const int x = rint_(&rng, 1, w - 2);
        const int y = rint_(&rng, 1, h - 2);
        if (pchie_maze_cell(m, x, y) == PCHIE_CELL_WALL) continue;
        const int dir = rint_(&rng, 0, 3);
        static const int dxs[4] = {0, 0, 1, -1};
        static const int dys[4] = {-1, 1, 0, 0};
        int cx = x, cy = y;
        const int steps = rint_(&rng, 1, 3);
        for (int s = 0; s < steps; ++s) {
            cx += dxs[dir];
            cy += dys[dir];
            set_floor_interior(m, cx, cy);
        }
    }
    m->cells[idx(m, sx, sy)] = PCHIE_CELL_START;
    m->cells[idx(m, kx, ky)] = PCHIE_CELL_KEYA;
    m->cells[idx(m, dx, dy)] = PCHIE_CELL_DOORA;
    m->cells[idx(m, ex, ey)] = PCHIE_CELL_EXIT;
    m->x = sx;
    m->y = sy;
    /* The key must be reachable and the exit must need the door (1-key B1 tier). */
    if (!reachable_door_closed(m, PCHIE_CELL_KEYA) || reachable_door_closed(m, PCHIE_CELL_EXIT)) layout_fallback(m);
    return true;
}

/* ---------------------------------------------------------------- the oracle */

void pchie_action_list_free(pchie_action_list *l) {
    free(l->v);
    l->v = NULL;
    l->n = 0;
}

static int pack(const pchie_maze *g, int x, int y, bool key, bool door) {
    const int layer = (door ? 2 : 0) + (key ? 1 : 0);
    return layer * (g->w * g->h) + y * g->w + x;
}

static bool goal_reached(const pchie_maze *g, uint32_t task_id) {
    switch (task_id) {
    case PCHIE_ORACLE_GO_TO_KEYA: return pchie_maze_on_key(g) || g->have_key;
    case PCHIE_ORACLE_PICK_UP_KEYA: return g->have_key;
    case PCHIE_ORACLE_GO_TO_DOORA: return pchie_maze_adjacent_to_door(g) || g->door_open;
    case PCHIE_ORACLE_USE_KEYA: return g->door_open;
    case PCHIE_ORACLE_GO_TO_EXIT: return pchie_maze_at_exit(g);
    default: return pchie_maze_at_exit(g);
    }
}

/* Breadth-first search in the same order as MazeOracle::search (FIFO, moves in
 * legal_actions order, first visit wins). The queue holds packed states rather than grid
 * copies: a grid is fully known from the start grid and (x, y, have_key, door_open), because
 * the only cell a move changes is a picked-up key, which no later move can see. Returns the
 * path length or -1; path (optional) gets the moves. */
static int search(const pchie_maze *start, bool to_exit, uint32_t task_id, pchie_action_list *path, bool avoid_pits) {
    if (path) pchie_action_list_free(path);
    if (start->w <= 0 || start->h <= 0) return -1;
    if (avoid_pits && pchie_maze_in_pit(start)) return -1;
    if (to_exit) {
        if (pchie_maze_at_exit(start)) return 0;
    } else if (goal_reached(start, task_id)) {
        return 0;
    }
    const int w = start->w, h = start->h;
    if (w > 256 || h > 256) return -1;
    const int nstate = 4 * w * h;
    int *dist = (int *)malloc(sizeof(int) * (size_t)nstate);
    int *parent = (int *)malloc(sizeof(int) * (size_t)nstate);
    uint8_t *how = (uint8_t *)malloc((size_t)nstate);
    int *q = (int *)malloc(sizeof(int) * (size_t)nstate); /* each state is queued at most once */
    int result = -1;
    if (!dist || !parent || !how || !q) goto done;
    for (int i = 0; i < nstate; ++i) { dist[i] = -1; parent[i] = -1; how[i] = (uint8_t)PCHIE_ACT_NORTH; }
    const int sidx = pack(start, start->x, start->y, start->have_key, start->door_open);
    if (sidx < 0 || sidx >= nstate) goto done;
    dist[sidx] = 0;
    size_t qh = 0, qt = 0;
    q[qt++] = sidx;
    int found = -1;
    pchie_maze cur = *start; /* shares the start's cells, read-only (apply_ex(..., false)) */
    while (qh < qt) {
        const int cidx = q[qh++];
        const int layer = cidx / (w * h), rem = cidx % (w * h);
        cur.x = rem % w;
        cur.y = rem / w;
        cur.have_key = (layer & 1) != 0;
        cur.door_open = (layer & 2) != 0;
        pchie_action acts[6];
        const uint32_t na = pchie_maze_legal_actions(&cur, acts);
        bool hit_any = false;
        for (uint32_t k = 0; k < na; ++k) {
            pchie_maze nxt = cur;
            if (!apply_ex(&nxt, acts[k], false)) continue;
            if (avoid_pits && pchie_maze_in_pit(&nxt)) continue;
            const int nidx = pack(&nxt, nxt.x, nxt.y, nxt.have_key, nxt.door_open);
            if (nidx < 0 || nidx >= nstate) continue;
            if (dist[nidx] >= 0) continue;
            dist[nidx] = dist[cidx] + 1;
            parent[nidx] = cidx;
            how[nidx] = (uint8_t)acts[k];
            const bool hit = to_exit ? pchie_maze_at_exit(&nxt) : goal_reached(&nxt, task_id);
            if (hit) { found = nidx; hit_any = true; break; }
            q[qt++] = nidx;
        }
        if (hit_any) break;
    }
    if (found < 0) goto done;
    size_t len = 0;
    for (int i = found; i != sidx; i = parent[i]) {
        if (i < 0 || parent[i] < 0) goto done;
        ++len;
    }
    if (path) {
        path->v = (pchie_action *)malloc(sizeof(pchie_action) * (len ? len : 1));
        if (!path->v) goto done;
        path->n = len;
        size_t k = len;
        for (int i = found; i != sidx; i = parent[i]) path->v[--k] = (pchie_action)how[i];
    }
    result = (int)len;
done:
    free(dist);
    free(parent);
    free(how);
    free(q);
    return result;
}

int pchie_oracle_shortest_length(const pchie_maze *g) { return search(g, true, 0, NULL, false); }
bool pchie_oracle_shortest_path(const pchie_maze *g, pchie_action_list *path) {
    path->v = NULL;
    path->n = 0;
    return search(g, true, 0, path, false) >= 0;
}
int pchie_oracle_shortest_length_avoiding_pits(const pchie_maze *g) { return search(g, true, 0, NULL, true); }
bool pchie_oracle_shortest_path_avoiding_pits(const pchie_maze *g, pchie_action_list *path) {
    path->v = NULL;
    path->n = 0;
    return search(g, true, 0, path, true) >= 0;
}
int pchie_oracle_dist_to_subgoal(const pchie_maze *g, uint32_t task_id) {
    if (goal_reached(g, task_id)) return 0;
    return search(g, false, task_id, NULL, false);
}
