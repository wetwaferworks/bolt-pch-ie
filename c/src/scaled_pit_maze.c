/* Bolt PCHIE (C port) - Stage A labeled 64x64 2x2-wide branching pit maze. See include/pchie_c/scaled_pit_maze.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/scaled_pit_maze.h"

#include <stdlib.h>
#include <string.h>

int pchie_scaled_pit_count(const pchie_maze *g) {
    int n = 0;
    for (int y = 0; y < g->h; ++y)
        for (int x = 0; x < g->w; ++x)
            if (pchie_maze_cell(g, x, y) == PCHIE_CELL_PIT) ++n;
    return n;
}

static int rox(int i) { return 1 + PCHIE_SCALED_PIT_STEP * i; }
static int roy(int j) { return 1 + PCHIE_SCALED_PIT_STEP * j; }

typedef struct {
    pchie_maze *g;
    int rx, ry;
    uint8_t *east, *south;
    uint64_t rng;
    int dai, daj, dbi, dbj;
} spm;

static void setc(spm *s, int x, int y, pchie_cell c) {
    if (pchie_maze_in_bounds(s->g, x, y)) s->g->cells[(size_t)y * (size_t)s->g->w + (size_t)x] = (uint8_t)c;
}
static int rid(const spm *s, int i, int j) { return j * s->rx + i; }
static uint64_t rnd(spm *s) {
    s->rng = pchie_splitmix64(s->rng);
    return s->rng;
}
static void carve_east(spm *s, int i, int j) {
    s->east[rid(s, i, j)] = 1;
    const int xw = rox(i) + 2, y0 = roy(j);
    setc(s, xw, y0, PCHIE_CELL_FLOOR);
    setc(s, xw, y0 + 1, PCHIE_CELL_FLOOR);
}
static void carve_south(spm *s, int i, int j) {
    s->south[rid(s, i, j)] = 1;
    const int yw = roy(j) + 2, x0 = rox(i);
    setc(s, x0, yw, PCHIE_CELL_FLOOR);
    setc(s, x0 + 1, yw, PCHIE_CELL_FLOOR);
}
static bool connected(const spm *s, int i, int j, int ni, int nj) {
    if (ni == i + 1 && nj == j) return s->east[rid(s, i, j)] != 0;
    if (ni == i - 1 && nj == j) return s->east[rid(s, ni, j)] != 0;
    if (nj == j + 1 && ni == i) return s->south[rid(s, i, j)] != 0;
    if (nj == j - 1 && ni == i) return s->south[rid(s, i, nj)] != 0;
    return false;
}
static bool blocked(const spm *s, int i, int j, int ni, int nj) {
    return (i == s->dai && j == s->daj && ni == s->dbi && nj == s->dbj) || (i == s->dbi && j == s->dbj && ni == s->dai && nj == s->daj);
}
static const int di[4] = {1, -1, 0, 0};
static const int dj[4] = {0, 0, 1, -1};
static int degree(const spm *s, int i, int j) {
    int d = 0;
    for (int k = 0; k < 4; ++k) {
        const int ni = i + di[k], nj = j + dj[k];
        if (ni < 0 || nj < 0 || ni >= s->rx || nj >= s->ry) continue;
        if (connected(s, i, j, ni, nj) && !blocked(s, i, j, ni, nj)) ++d;
    }
    return d;
}
static bool reserved(pchie_cell c) {
    return c == PCHIE_CELL_WALL || c == PCHIE_CELL_START || c == PCHIE_CELL_KEYA || c == PCHIE_CELL_DOORA || c == PCHIE_CELL_EXIT ||
           c == PCHIE_CELL_PIT;
}

bool pchie_scaled_pit_maze_make(pchie_maze *g, uint64_t seed, int width, int height) {
    pchie_maze_free(g);
    g->seed = seed;
    g->w = width < 0 ? 0 : width;
    g->h = height < 0 ? 0 : height;
    g->have_key = g->door_open = false;
    g->x = g->y = 0;
    const size_t nc = (size_t)g->w * (size_t)g->h;
    g->cells = malloc(nc ? nc : 1);
    if (!g->cells) return false;
    memset(g->cells, PCHIE_CELL_WALL, nc);
    spm s;
    memset(&s, 0, sizeof s);
    s.g = g;
    s.rx = g->w > 0 ? (g->w - 1) / PCHIE_SCALED_PIT_STEP : 0;
    s.ry = g->h > 0 ? (g->h - 1) / PCHIE_SCALED_PIT_STEP : 0;
    if (s.rx < 2 || s.ry < 2) return true;
    const size_t nr = (size_t)s.rx * (size_t)s.ry;
    bool ok = false;
    uint8_t *vis = NULL, *reach = NULL, *taken = NULL;
    int *st = NULL, *prev = NULL, *q = NULL, *path = NULL, *cand = NULL, *lane = NULL;
    s.east = calloc(nr, 1);
    s.south = calloc(nr, 1);
    vis = calloc(nr, 1);
    reach = calloc(nr, 1);
    st = malloc(nr * sizeof *st);
    prev = malloc(nr * sizeof *prev);
    q = malloc(nr * sizeof *q);
    path = malloc(nr * sizeof *path);
    cand = malloc((nc ? nc : 1) * sizeof *cand);
    lane = malloc((nc ? nc : 1) * sizeof *lane);
    taken = calloc(nc ? nc : 1, 1);
    if (!s.east || !s.south || !vis || !reach || !st || !prev || !q || !path || !cand || !lane || !taken) goto done;
    for (int j = 0; j < s.ry; ++j)
        for (int i = 0; i < s.rx; ++i) {
            const int x = rox(i), y = roy(j);
            setc(&s, x, y, PCHIE_CELL_FLOOR);
            setc(&s, x + 1, y, PCHIE_CELL_FLOOR);
            setc(&s, x, y + 1, PCHIE_CELL_FLOOR);
            setc(&s, x + 1, y + 1, PCHIE_CELL_FLOOR);
        }
    s.rng = pchie_splitmix64(seed ^ PCHIE_SCALED_PIT_STREAM);
    size_t sp = 0;
    vis[0] = 1;
    st[sp++] = 0;
    while (sp) {
        const int id = st[sp - 1];
        const int i = id % s.rx, j = id / s.rx;
        int opts[4], nopt = 0;
        for (int k = 0; k < 4; ++k) {
            const int ni = i + di[k], nj = j + dj[k];
            if (ni < 0 || nj < 0 || ni >= s.rx || nj >= s.ry) continue;
            if (vis[rid(&s, ni, nj)]) continue;
            opts[nopt++] = k;
        }
        if (nopt == 0) { --sp; continue; }
        const int k = opts[(int)(rnd(&s) % (uint64_t)nopt)];
        const int ni = i + di[k], nj = j + dj[k];
        if (ni == i + 1) carve_east(&s, i, j);
        else if (ni == i - 1) carve_east(&s, ni, j);
        else if (nj == j + 1) carve_south(&s, i, j);
        else carve_south(&s, i, nj);
        vis[rid(&s, ni, nj)] = 1;
        st[sp++] = rid(&s, ni, nj);
    }
    const int sx = rox(0), sy = roy(0);
    setc(&s, sx, sy, PCHIE_CELL_START);
    g->x = sx;
    g->y = sy;
    const int exi = s.rx - 1, eyi = s.ry - 1;
    setc(&s, rox(exi) + 1, roy(eyi) + 1, PCHIE_CELL_EXIT);
    for (size_t i = 0; i < nr; ++i) prev[i] = -1;
    size_t qn = 0, qi = 0;
    q[qn++] = rid(&s, 0, 0);
    prev[rid(&s, 0, 0)] = rid(&s, 0, 0);
    while (qi < qn) {
        const int id = q[qi++];
        const int i = id % s.rx, j = id / s.rx;
        for (int k = 0; k < 4; ++k) {
            const int ni = i + di[k], nj = j + dj[k];
            if (ni < 0 || nj < 0 || ni >= s.rx || nj >= s.ry) continue;
            if (!connected(&s, i, j, ni, nj)) continue;
            const int nid = rid(&s, ni, nj);
            if (prev[nid] >= 0) continue;
            prev[nid] = id;
            q[qn++] = nid;
        }
    }
    ok = true;
    const int exit_id = rid(&s, exi, eyi);
    if (prev[exit_id] < 0) goto done;
    size_t pn = 0;
    for (int id = exit_id;;) {
        path[pn++] = id;
        if (id == rid(&s, 0, 0)) break;
        id = prev[id];
        if (id < 0) { pn = 0; break; }
    }
    if (pn < 2) goto done;
    for (size_t a = 0, b = pn - 1; a < b; ++a, --b) { const int t = path[a]; path[a] = path[b]; path[b] = t; }
    const int door_at = ((int)pn >= 4) ? (int)pn / 2 : 1;
    const int da = path[door_at - 1], db = path[door_at];
    s.dai = da % s.rx; s.daj = da / s.rx;
    s.dbi = db % s.rx; s.dbj = db / s.rx;
    int dx0, dy0, dx1, dy1;
    if (s.dbi == s.dai + 1 && s.dbj == s.daj) { dx0 = rox(s.dai) + 2; dy0 = roy(s.daj); dx1 = dx0; dy1 = dy0 + 1; }
    else if (s.dbi == s.dai - 1 && s.dbj == s.daj) { dx0 = rox(s.dbi) + 2; dy0 = roy(s.daj); dx1 = dx0; dy1 = dy0 + 1; }
    else if (s.dbj == s.daj + 1 && s.dbi == s.dai) { dx0 = rox(s.dai); dy0 = roy(s.daj) + 2; dx1 = dx0 + 1; dy1 = dy0; }
    else { dx0 = rox(s.dai); dy0 = roy(s.dbj) + 2; dx1 = dx0 + 1; dy1 = dy0; }
    setc(&s, dx0, dy0, PCHIE_CELL_DOORA);
    setc(&s, dx1, dy1, PCHIE_CELL_DOORA);
    qn = qi = 0;
    q[qn++] = rid(&s, 0, 0);
    reach[0] = 1;
    while (qi < qn) {
        const int id = q[qi++];
        const int i = id % s.rx, j = id / s.rx;
        for (int k = 0; k < 4; ++k) {
            const int ni = i + di[k], nj = j + dj[k];
            if (ni < 0 || nj < 0 || ni >= s.rx || nj >= s.ry) continue;
            if (!connected(&s, i, j, ni, nj) || blocked(&s, i, j, ni, nj)) continue;
            const int nid = rid(&s, ni, nj);
            if (reach[nid]) continue;
            reach[nid] = 1;
            q[qn++] = nid;
        }
    }
    int key_i = 0, key_j = 0, best_score = -1;
    bool found = false;
    for (int j = 0; j < s.ry; ++j)
        for (int i = 0; i < s.rx; ++i) {
            if (!reach[rid(&s, i, j)]) continue;
            if (i == 0 && j == 0) continue;
            const int score = ((degree(&s, i, j) == 1) ? 10000 : 0) + i + j;
            if (!found || score > best_score) { found = true; best_score = score; key_i = i; key_j = j; }
        }
    if (!found) {
        setc(&s, sx + 1, sy + 1, PCHIE_CELL_KEYA);
    } else {
        int kx = rox(key_i), ky = roy(key_j);
        if (kx == sx && ky == sy) { kx = sx + 1; ky = sy + 1; }
        setc(&s, kx, ky, PCHIE_CELL_KEYA);
    }
    static const int dxs[4] = {0, 0, 1, -1};
    static const int dys[4] = {-1, 1, 0, 0};
    size_t ncand = 0;
    for (int y = 0; y < g->h; ++y)
        for (int x = 0; x < g->w; ++x) {
            if (pchie_maze_cell(g, x, y) != PCHIE_CELL_FLOOR) continue;
            for (int k = 0; k < 4; ++k) {
                const int wx = x + dxs[k], wy = y + dys[k], lx = x - dxs[k], ly = y - dys[k];
                if (!pchie_maze_in_bounds(g, wx, wy) || pchie_maze_cell(g, wx, wy) != PCHIE_CELL_WALL) continue;
                if (!pchie_maze_in_bounds(g, lx, ly) || reserved(pchie_maze_cell(g, lx, ly))) continue;
                cand[ncand] = y * g->w + x;
                lane[ncand] = ly * g->w + lx;
                ++ncand;
                break;
            }
        }
    if (ncand == 0) goto done;
    if (pchie_oracle_shortest_length_avoiding_pits(g) < 0) goto done;
    const int pit_n = 1 + (int)(rnd(&s) % (uint64_t)ncand);
    for (int i = (int)ncand - 1; i > 0; --i) {
        const int j = (int)(rnd(&s) % (uint64_t)(i + 1));
        int t = cand[i]; cand[i] = cand[j]; cand[j] = t;
        t = lane[i]; lane[i] = lane[j]; lane[j] = t;
    }
    int placed = 0;
    for (size_t i = 0; i < ncand && placed < pit_n; ++i) {
        const int p = cand[i], l = lane[i];
        if (taken[p] || taken[l]) continue;
        const int x = p % g->w, y = p / g->w;
        if (pchie_maze_cell(g, x, y) != PCHIE_CELL_FLOOR) continue;
        g->cells[p] = PCHIE_CELL_PIT;
        if (pchie_oracle_shortest_length_avoiding_pits(g) < 0) { g->cells[p] = PCHIE_CELL_FLOOR; continue; }
        taken[p] = 1;
        taken[l] = 1;
        ++placed;
    }
done:
    free(s.east); free(s.south); free(vis); free(reach); free(st); free(prev); free(q); free(path); free(cand); free(lane); free(taken);
    return ok;
}
