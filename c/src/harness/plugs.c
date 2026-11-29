/* Bolt PCHIE (C port) - built-in game plugs: the LithoKraft maze (B1 and Stage A, headless), a LithoLattice
 * testbed stub, and a small Craftax-like crafting grid. All are seeded and integer-only, so an episode
 * replays exactly. Port of src/harness/Plugs.cpp (7227c05).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/game_plug.h"
#include "pchie_c/scaled_pit_maze.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void bclear(pchie_buf *b) {
    b->len = 0;
    if (b->data) b->data[0] = 0;
}
static void obs_reset(pchie_plug_obs *p) {
    bclear(&p->text);
    bclear(&p->glyphs);
    p->glyph_cols = p->glyph_rows = 0;
    p->has_self = false;
    p->self = pchie_self_obs_zero();
    p->open_mask = 0;
}
static const char *const kMoveNames[PCHIE_MOVES] = {"north", "east", "south", "west"};

/* ---------------- LithoKraft maze (headless B1 / Stage A) */
static const char *const maze_actions[6] = {"north", "east", "south", "west", "pickup", "use"};
static const pchie_plug_info maze_info_b1 = {"lithokraft.maze.b1", "1", "lithokraft", false, maze_actions, 6,
                                             "Find the key, open the door with it, and reach the exit. You only know what you have seen yourself."};
static const pchie_plug_info maze_info_stagea = {"lithokraft.maze.stagea", "1", "lithokraft", false, maze_actions, 6,
                                                 "Reach the exit without falling into a pit. You only know what you have seen yourself."};
typedef struct {
    pchie_game base;
    bool stagea;
    pchie_maze grid;
    int sx, sy;
    uint8_t heading;
    int start;
    char layout[65];
} maze_plug;

static const pchie_plug_info *mz_info(const pchie_game *g) { return ((const maze_plug *)g)->stagea ? &maze_info_stagea : &maze_info_b1; }
static int mz_distance(const maze_plug *m) {
    return m->stagea ? pchie_oracle_shortest_length_avoiding_pits(&m->grid) : pchie_oracle_shortest_length(&m->grid);
}
static bool mz_observe(const maze_plug *m, pchie_plug_obs *p) {
    obs_reset(p);
    const pchie_maze *g = &m->grid;
    pchie_self_obs *o = &p->self;
    o->x = g->x - m->sx;
    o->y = g->y - m->sy;
    o->heading = m->heading;
    o->have_key = g->have_key;
    o->key_here = pchie_maze_on_key(g);
    o->door_near = !g->door_open && pchie_maze_adjacent_to_door(g);
    o->at_exit = pchie_maze_at_exit(g);
    for (int mv = 0; mv < PCHIE_MOVES; ++mv) {
        const int nx = g->x + pchie_move_dx(mv), ny = g->y + pchie_move_dy(mv);
        if (pchie_maze_cell(g, nx, ny) == PCHIE_CELL_PIT) o->danger_mask |= (uint8_t)(1u << mv);
        if (pchie_maze_walkable(g, nx, ny)) p->open_mask |= (uint8_t)(1u << mv);
    }
    p->has_self = true;
    pchie_buf *t = &p->text;
    bool ok = pchie_buf_printf(t, "You are at (%d,%d) from your start, facing %s. Open:", (int)o->x, (int)o->y, kMoveNames[m->heading & 3]);
    bool any = false;
    for (int mv = 0; mv < PCHIE_MOVES; ++mv)
        if (p->open_mask & (1u << mv)) { ok = ok && pchie_buf_printf(t, " %s", kMoveNames[mv]); any = true; }
    if (!any) ok = ok && pchie_buf_append_str(t, " none");
    ok = ok && pchie_buf_append_str(t, o->have_key ? ". You hold the key." : ". You hold no key.");
    if (o->key_here) ok = ok && pchie_buf_append_str(t, " A key is at your feet.");
    if (o->door_near) ok = ok && pchie_buf_append_str(t, " A shut door is next to you.");
    for (int mv = 0; mv < PCHIE_MOVES; ++mv)
        if (o->danger_mask & (1u << mv)) ok = ok && pchie_buf_printf(t, " A pit is to the %s.", kMoveNames[mv]);
    if (o->at_exit) ok = ok && pchie_buf_append_str(t, " You are at the exit.");
    return ok;
}
static bool mz_reset(pchie_game *gg, uint64_t seed, pchie_plug_obs *out) {
    maze_plug *m = (maze_plug *)gg;
    bool ok = m->stagea ? pchie_scaled_pit_maze_make(&m->grid, seed ? seed : PCHIE_SCALED_PIT_SEED, PCHIE_SCALED_PIT_W, PCHIE_SCALED_PIT_H)
                        : pchie_maze_generate(&m->grid, seed ? seed : 1, 16, 16);
    if (!ok) return false;
    m->sx = m->grid.x;
    m->sy = m->grid.y;
    m->heading = PCHIE_NORTH;
    m->start = mz_distance(m);
    pchie_sha256_hex(m->grid.cells, (size_t)m->grid.w * (size_t)m->grid.h, m->layout);
    return mz_observe(m, out);
}
static bool mz_step(pchie_game *gg, int a, pchie_plug_step *s) {
    maze_plug *m = (maze_plug *)gg;
    static const pchie_action kMap[PCHIE_ACTS] = {PCHIE_ACT_NORTH, PCHIE_ACT_EAST, PCHIE_ACT_SOUTH, PCHIE_ACT_WEST, PCHIE_ACT_PICKUP, PCHIE_ACT_USE};
    s->reward = 0;
    s->action_ok = s->done = s->success = false;
    if (a < 0 || a >= PCHIE_ACTS) return mz_observe(m, &s->obs);
    const bool had_key = m->grid.have_key;
    s->action_ok = pchie_maze_apply(&m->grid, kMap[a]);
    if (s->action_ok && a < PCHIE_MOVES) m->heading = (uint8_t)a;
    if (!had_key && m->grid.have_key) s->reward += 1 << 18;
    if (pchie_maze_at_exit(&m->grid)) {
        s->reward += 1 << 20;
        s->done = true;
        s->success = true;
    } else if (pchie_maze_in_pit(&m->grid)) {
        s->done = true;
    }
    return mz_observe(m, &s->obs);
}
static void mz_grade(const pchie_game *gg, pchie_plug_grade *g) {
    const maze_plug *m = (const maze_plug *)gg;
    memset(g, 0, sizeof *g);
    g->success = pchie_maze_at_exit(&m->grid);
    g->target = m->start > 0 ? m->start : 0;
    const int now = mz_distance(m);
    g->progress = g->success ? g->target : ((now >= 0 && m->start >= 0) ? m->start - now : 0);
    if (g->progress < 0) g->progress = 0;
    snprintf(g->note, sizeof g->note, "layout=%.16s%s", m->layout, pchie_maze_in_pit(&m->grid) ? " fell" : "");
}
static bool mz_digest(const pchie_game *gg, char out[65]) {
    const maze_plug *m = (const maze_plug *)gg;
    const size_t n = (size_t)m->grid.w * (size_t)m->grid.h;
    uint8_t *b = malloc(n + 5);
    if (!b) return false;
    if (n) memcpy(b, m->grid.cells, n);
    b[n] = (uint8_t)m->grid.x;
    b[n + 1] = (uint8_t)m->grid.y;
    b[n + 2] = (uint8_t)m->grid.have_key;
    b[n + 3] = (uint8_t)m->grid.door_open;
    b[n + 4] = m->heading;
    pchie_sha256_hex(b, n + 5, out);
    free(b);
    return true;
}
static void mz_destroy(pchie_game *gg) {
    maze_plug *m = (maze_plug *)gg;
    pchie_maze_free(&m->grid);
    free(m);
}
static const pchie_game_ops maze_ops = {mz_info, mz_reset, mz_step, mz_grade, mz_digest, mz_destroy};
pchie_game *pchie_make_maze_plug(bool stagea) {
    maze_plug *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->base.ops = &maze_ops;
    m->stagea = stagea;
    pchie_maze_init(&m->grid);
    m->heading = PCHIE_NORTH;
    return &m->base;
}

/* ---------------- LithoLattice testbed (stub) */
static const char *const stub_actions[3] = {"forward", "back", "wait"};
static const pchie_plug_info stub_info = {"litholattice.testbed.stub", "0", "litholattice", true, stub_actions, 3,
                                          "Testbed stub: walk to the end of the corridor."};
typedef struct { pchie_game base; int len, at; } testbed_stub;
static const pchie_plug_info *tb_info(const pchie_game *g) { (void)g; return &stub_info; }
static bool tb_observe(const testbed_stub *t, pchie_plug_obs *p) {
    obs_reset(p);
    if (!pchie_buf_printf(&p->text, "Corridor cell %d of %d.", t->at + 1, t->len)) return false;
    for (int i = 0; i < t->len; ++i) {
        const char c = i == t->at ? '@' : (i == t->len - 1 ? 'E' : '.');
        if (!pchie_buf_append(&p->glyphs, &c, 1)) return false;
    }
    p->glyph_cols = t->len;
    p->glyph_rows = 1;
    return true;
}
static bool tb_reset(pchie_game *g, uint64_t seed, pchie_plug_obs *out) {
    testbed_stub *t = (testbed_stub *)g;
    t->len = 6 + (int)(seed % 5);
    t->at = 0;
    return tb_observe(t, out);
}
static bool tb_step(pchie_game *g, int a, pchie_plug_step *s) {
    testbed_stub *t = (testbed_stub *)g;
    s->reward = 0;
    s->action_ok = s->done = s->success = false;
    if (a == 0 && t->at < t->len - 1) { ++t->at; s->action_ok = true; }
    else if (a == 1 && t->at > 0) { --t->at; s->action_ok = true; }
    else if (a == 2) s->action_ok = true;
    if (t->at == t->len - 1) { s->done = true; s->success = true; s->reward = 1 << 20; }
    return tb_observe(t, &s->obs);
}
static void tb_grade(const pchie_game *g, pchie_plug_grade *o) {
    const testbed_stub *t = (const testbed_stub *)g;
    memset(o, 0, sizeof *o);
    o->success = t->at == t->len - 1;
    o->progress = t->at;
    o->target = t->len - 1;
    snprintf(o->note, sizeof o->note, "stub");
}
static bool tb_digest(const pchie_game *g, char out[65]) {
    const testbed_stub *t = (const testbed_stub *)g;
    char s[64];
    const int n = snprintf(s, sizeof s, "testbed.stub|%d|%d", t->len, t->at);
    pchie_sha256_hex(s, (size_t)n, out);
    return true;
}
static void tb_destroy(pchie_game *g) { free(g); }
static const pchie_game_ops stub_ops = {tb_info, tb_reset, tb_step, tb_grade, tb_digest, tb_destroy};
pchie_game *pchie_make_testbed_stub(void) {
    testbed_stub *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->base.ops = &stub_ops;
    t->len = 6;
    return &t->base;
}

/* ---------------- Craftax-like crafting grid: 9x9, '.' grass, 'T' tree, 'S' stone, '~' water, 'B' table */
enum { CW = 9, CH = 9, CVIEW = 5, CACH = 4 };
static const char *const craft_actions[8] = {"noop", "north", "east", "south", "west", "do", "place_table", "make_wood_pickaxe"};
static const pchie_plug_info craft_info = {"craftax_like.grid", "1", "craftax_like", false, craft_actions, 8,
                                           "Collect wood, place a crafting table, make a wooden pickaxe, then mine stone."};
typedef struct {
    pchie_game base;
    char cells[CW * CH];
    int px, py, face, wood, stone;
    bool pickaxe;
    uint8_t ach;
    char oob;
} craftax;
static const pchie_plug_info *cr_info(const pchie_game *g) { (void)g; return &craft_info; }
static char *cr_at(craftax *c, int x, int y) {
    if (x < 0 || y < 0 || x >= CW || y >= CH) { c->oob = '~'; return &c->oob; }
    return &c->cells[y * CW + x];
}
static char cr_get(const craftax *c, int x, int y) { return (x < 0 || y < 0 || x >= CW || y >= CH) ? '~' : c->cells[y * CW + x]; }
static bool cr_near_table(const craftax *c) {
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            if (cr_get(c, c->px + x, c->py + y) == 'B') return true;
    return false;
}
static bool cr_observe(const craftax *c, pchie_plug_obs *p) {
    static const char *const face[4] = {"north", "east", "south", "west"};
    obs_reset(p);
    int n = 0;
    for (int b = 0; b < CACH; ++b) n += (c->ach >> b) & 1;
    if (!pchie_buf_printf(&p->text, "Wood %d, stone %d, pickaxe %s. Facing %s. Achievements %d/%d.", c->wood, c->stone, c->pickaxe ? "yes" : "no",
                          face[c->face], n, CACH))
        return false;
    for (int y = -CVIEW / 2; y <= CVIEW / 2; ++y) {
        for (int x = -CVIEW / 2; x <= CVIEW / 2; ++x) {
            const char ch = (x == 0 && y == 0) ? '@' : cr_get(c, c->px + x, c->py + y);
            if (!pchie_buf_append(&p->glyphs, &ch, 1)) return false;
        }
        if (y < CVIEW / 2 && !pchie_buf_append(&p->glyphs, "\n", 1)) return false;
    }
    p->glyph_cols = CVIEW;
    p->glyph_rows = CVIEW;
    return true;
}
static bool cr_reset(pchie_game *g, uint64_t seed, pchie_plug_obs *out) {
    craftax *c = (craftax *)g;
    uint64_t rng = pchie_splitmix64(seed ^ 0xC4AF7A11ULL);
    for (int y = 0; y < CH; ++y)
        for (int x = 0; x < CW; ++x) {
            char ch = '.';
            if (x == 0 || y == 0 || x == CW - 1 || y == CH - 1) {
                ch = '~';
            } else {
                rng = pchie_splitmix64(rng);
                const uint64_t r = rng % 100;
                if (r < 15) ch = 'T';
                else if (r < 25) ch = 'S';
                else if (r < 30) ch = '~';
            }
            c->cells[y * CW + x] = ch;
        }
    c->px = CW / 2;
    c->py = CH / 2;
    *cr_at(c, c->px, c->py) = '.';
    bool tree = false, stone = false;
    for (int i = 0; i < CW * CH; ++i) { tree = tree || c->cells[i] == 'T'; stone = stone || c->cells[i] == 'S'; }
    if (!tree) *cr_at(c, 2, 2) = 'T';
    if (!stone) *cr_at(c, 6, 6) = 'S';
    c->face = 1;
    c->wood = c->stone = 0;
    c->pickaxe = false;
    c->ach = 0;
    return cr_observe(c, out);
}
static bool cr_step(pchie_game *g, int a, pchie_plug_step *s) {
    craftax *c = (craftax *)g;
    static const int dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
    s->reward = 0;
    s->action_ok = s->done = s->success = false;
    const uint8_t before = c->ach;
    if (a >= 1 && a <= 4) {
        c->face = a - 1;
        const int nx = c->px + dx[c->face], ny = c->py + dy[c->face];
        if (*cr_at(c, nx, ny) == '.') { c->px = nx; c->py = ny; s->action_ok = true; }
    } else if (a == 5) {
        char *f = cr_at(c, c->px + dx[c->face], c->py + dy[c->face]);
        if (*f == 'T') { ++c->wood; c->ach |= 1; s->action_ok = true; }
        else if (*f == 'S' && c->pickaxe) { ++c->stone; *f = '.'; c->ach |= 8; s->action_ok = true; }
    } else if (a == 6) {
        char *f = cr_at(c, c->px + dx[c->face], c->py + dy[c->face]);
        if (c->wood >= 2 && *f == '.') { *f = 'B'; c->wood -= 2; c->ach |= 2; s->action_ok = true; }
    } else if (a == 7) {
        if (c->wood >= 1 && !c->pickaxe && cr_near_table(c)) { --c->wood; c->pickaxe = true; c->ach |= 4; s->action_ok = true; }
    } else if (a == 0) {
        s->action_ok = true;
    }
    for (int b = 0; b < CACH; ++b)
        if ((c->ach & (1u << b)) && !(before & (1u << b))) s->reward += 1 << 16;
    if (c->ach & 8) { s->done = true; s->success = true; }
    return cr_observe(c, &s->obs);
}
static void cr_grade(const pchie_game *g, pchie_plug_grade *o) {
    const craftax *c = (const craftax *)g;
    memset(o, 0, sizeof *o);
    o->success = (c->ach & 8) != 0;
    for (int b = 0; b < CACH; ++b) o->progress += (c->ach >> b) & 1;
    o->target = CACH;
}
static bool cr_digest(const pchie_game *g, char out[65]) {
    const craftax *c = (const craftax *)g;
    char s[CW * CH + 96];
    memcpy(s, c->cells, CW * CH);
    const int n = snprintf(s + CW * CH, sizeof s - CW * CH, "|%d,%d|%d|%d|%d|%d|%d", c->px, c->py, c->face, c->wood, c->stone, (int)c->pickaxe,
                           (int)c->ach);
    pchie_sha256_hex(s, (size_t)(CW * CH + n), out);
    return true;
}
static void cr_destroy(pchie_game *g) { free(g); }
static const pchie_game_ops craft_ops = {cr_info, cr_reset, cr_step, cr_grade, cr_digest, cr_destroy};
pchie_game *pchie_make_craftax_like(void) {
    craftax *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->base.ops = &craft_ops;
    memset(c->cells, '.', sizeof c->cells);
    c->face = 1;
    c->oob = '~';
    return &c->base;
}
