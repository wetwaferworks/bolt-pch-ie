/* Bolt PCHIE (C port) - Stage B door maze pieces (see stageb.h). MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/stageb.h"
#include "pchie_c/sha256.h"
#include <string.h>

void pchie_sb_grid_init(pchie_sb_grid *g) { memset(g, 0, sizeof *g); }
static size_t idx(const pchie_sb_grid *g, int x, int y) { return (size_t)y * (size_t)g->w + (size_t)x; }
pchie_sb_cell pchie_sb_cell_at(const pchie_sb_grid *g, int x, int y) {
    if (!pchie_sb_in_bounds(g, x, y)) return PCHIE_SB_WALL;
    return (pchie_sb_cell)g->cells[idx(g, x, y)];
}
int pchie_sb_door_at(const pchie_sb_grid *g, int x, int y) {
    if (!pchie_sb_in_bounds(g, x, y)) return -1;
    return (int)g->door_ids[idx(g, x, y)];
}
bool pchie_sb_walkable_with(const pchie_sb_grid *g, int x, int y, bool doors_as_open) {
    if (!pchie_sb_in_bounds(g, x, y)) return false;
    const pchie_sb_cell c = (pchie_sb_cell)g->cells[idx(g, x, y)];
    if (c == PCHIE_SB_WALL) return false;
    if (c == PCHIE_SB_DOOR && !doors_as_open && !pchie_sb_door_is_open(g, pchie_sb_door_at(g, x, y))) return false;
    return true;
}
bool pchie_sb_adjacent_to_door_at(const pchie_sb_grid *g, int px, int py, int k) {
    if (k < 0 || k >= PCHIE_SB_DOORS) return false;
    static const int dxs[4] = {0, 0, 1, -1}, dys[4] = {-1, 1, 0, 0};
    for (int i = 0; i < 4; ++i) {
        const int nx = px + dxs[i], ny = py + dys[i];
        if (pchie_sb_cell_at(g, nx, ny) == PCHIE_SB_DOOR && pchie_sb_door_at(g, nx, ny) == k) return true;
    }
    return false;
}
size_t pchie_sb_legal_actions(const pchie_sb_grid *g, pchie_action out[4]) {
    size_t n = 0;
    if (pchie_sb_walkable(g, g->x, g->y - 1)) out[n++] = PCHIE_ACT_NORTH;
    if (pchie_sb_walkable(g, g->x, g->y + 1)) out[n++] = PCHIE_ACT_SOUTH;
    if (pchie_sb_walkable(g, g->x + 1, g->y)) out[n++] = PCHIE_ACT_EAST;
    if (pchie_sb_walkable(g, g->x - 1, g->y)) out[n++] = PCHIE_ACT_WEST;
    return n;
}
static bool step(pchie_sb_grid *g, int dx, int dy) {
    const int nx = g->x + dx, ny = g->y + dy;
    if (!pchie_sb_walkable(g, nx, ny)) return false;
    g->x = nx;
    g->y = ny;
    return true;
}
bool pchie_sb_apply(pchie_sb_grid *g, pchie_action a) {
    switch (a) {
    case PCHIE_ACT_NORTH: return step(g, 0, -1);
    case PCHIE_ACT_SOUTH: return step(g, 0, 1);
    case PCHIE_ACT_EAST: return step(g, 1, 0);
    case PCHIE_ACT_WEST: return step(g, -1, 0);
    default: return false;
    }
}
static bool put_u32(pchie_buf *b, uint32_t v) {
    const uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    return pchie_buf_append(b, x, 4);
}
static bool put_u64(pchie_buf *b, uint64_t v) { return put_u32(b, (uint32_t)v) && put_u32(b, (uint32_t)(v >> 32)); }
static bool put_str(pchie_buf *b, const char *s) {
    const uint32_t n = s ? (uint32_t)strlen(s) : 0;
    return put_u32(b, n) && (n == 0 || pchie_buf_append(b, s, n));
}
bool pchie_sb_canonical(const pchie_sb_grid *g, pchie_buf *b) {
    b->len = 0;
    const size_t n = (size_t)g->w * (size_t)g->h;
    bool ok = pchie_buf_append(b, "SBDG", 4) && put_u64(b, g->seed) && put_u32(b, (uint32_t)g->w) && put_u32(b, (uint32_t)g->h) &&
              put_u32(b, (uint32_t)g->x) && put_u32(b, (uint32_t)g->y);
    for (int k = 0; ok && k < PCHIE_SB_DOORS; ++k) {
        const uint8_t v = g->door_open[k] ? 1 : 0;
        ok = pchie_buf_append(b, &v, 1);
    }
    if (ok && n) ok = pchie_buf_append(b, g->cells, n) && pchie_buf_append(b, g->door_ids, n);
    return ok;
}
bool pchie_sb_equal(const pchie_sb_grid *a, const pchie_sb_grid *b) {
    if (a->seed != b->seed || a->w != b->w || a->h != b->h || a->x != b->x || a->y != b->y) return false;
    for (int k = 0; k < PCHIE_SB_DOORS; ++k)
        if (a->door_open[k] != b->door_open[k]) return false;
    const size_t n = (size_t)a->w * (size_t)a->h;
    return memcmp(a->cells, b->cells, n) == 0 && memcmp(a->door_ids, b->door_ids, n) == 0;
}
bool pchie_sb_open_door(pchie_sb_grid *g, int k) {
    if (k < 0 || k >= PCHIE_SB_DOORS || g->door_open[k]) return false;
    g->door_open[k] = true;
    return true;
}

static void setc(pchie_sb_grid *g, int x, int y, pchie_sb_cell c) {
    if (pchie_sb_in_bounds(g, x, y)) g->cells[idx(g, x, y)] = (uint8_t)c;
}
void pchie_sb_factory_make(pchie_sb_grid *g, uint64_t seed) {
    pchie_sb_grid_init(g);
    g->seed = seed;
    g->w = PCHIE_SB_WIDTH;
    g->h = PCHIE_SB_HEIGHT;
    memset(g->cells, PCHIE_SB_WALL, sizeof g->cells);
    memset(g->door_ids, -1, sizeof g->door_ids);
    for (int j = 0; j < PCHIE_SB_ROOMS_Y; ++j)
        for (int i = 0; i < PCHIE_SB_ROOMS_X; ++i) {
            const int x = pchie_sb_room_origin_x(i), y = pchie_sb_room_origin_y(j);
            setc(g, x, y, PCHIE_SB_FLOOR);
            setc(g, x + 1, y, PCHIE_SB_FLOOR);
            setc(g, x, y + 1, PCHIE_SB_FLOOR);
            setc(g, x + 1, y + 1, PCHIE_SB_FLOOR);
        }
    uint64_t rng = pchie_splitmix64(seed ^ PCHIE_SB_STREAM);
#define RND() (rng = pchie_splitmix64(rng))
    int door_row[PCHIE_SB_SECTIONS - 1];
    for (int s = 0; s < PCHIE_SB_SECTIONS - 1; ++s) door_row[s] = (int)(RND() % (uint64_t)PCHIE_SB_ROOMS_Y);
    static const int di[4] = {1, -1, 0, 0}, dj[4] = {0, 0, 1, -1};
    enum { NR = PCHIE_SB_SECTION_ROOMS_X * PCHIE_SB_ROOMS_Y };
    for (int s = 0; s < PCHIE_SB_SECTIONS; ++s) {
        const int i0 = s * PCHIE_SB_SECTION_ROOMS_X;
        const int entry_j = s == 0 ? 0 : door_row[s - 1];
        uint8_t vis[NR] = {0};
        int st[NR + 1], sn = 0;
#define LID(i, j) ((j) * PCHIE_SB_SECTION_ROOMS_X + ((i) - i0))
        vis[LID(i0, entry_j)] = 1;
        st[sn++] = LID(i0, entry_j);
        while (sn > 0) {
            const int id = st[sn - 1];
            const int i = i0 + id % PCHIE_SB_SECTION_ROOMS_X, j = id / PCHIE_SB_SECTION_ROOMS_X;
            int opts[4], nopt = 0;
            for (int k = 0; k < 4; ++k) {
                const int ni = i + di[k], nj = j + dj[k];
                if (ni < i0 || ni >= i0 + PCHIE_SB_SECTION_ROOMS_X || nj < 0 || nj >= PCHIE_SB_ROOMS_Y) continue;
                if (vis[LID(ni, nj)]) continue;
                opts[nopt++] = k;
            }
            if (nopt == 0) { --sn; continue; }
            const int k = opts[(int)(RND() % (uint64_t)nopt)];
            const int ni = i + di[k], nj = j + dj[k];
            if (ni != i) {
                const int xw = pchie_sb_room_origin_x(ni > i ? i : ni) + 2, y0 = pchie_sb_room_origin_y(j);
                setc(g, xw, y0, PCHIE_SB_FLOOR);
                setc(g, xw, y0 + 1, PCHIE_SB_FLOOR);
            } else {
                const int yw = pchie_sb_room_origin_y(nj > j ? j : nj) + 2, x0 = pchie_sb_room_origin_x(i);
                setc(g, x0, yw, PCHIE_SB_FLOOR);
                setc(g, x0 + 1, yw, PCHIE_SB_FLOOR);
            }
            vis[LID(ni, nj)] = 1;
            st[sn++] = LID(ni, nj);
        }
#undef LID
    }
#undef RND
    for (int s = 0; s < PCHIE_SB_SECTIONS - 1; ++s) {
        const int x = pchie_sb_room_origin_x((s + 1) * PCHIE_SB_SECTION_ROOMS_X - 1) + 2, y = pchie_sb_room_origin_y(door_row[s]);
        for (int dy = 0; dy < 2; ++dy) {
            setc(g, x, y + dy, PCHIE_SB_DOOR);
            g->door_ids[idx(g, x, y + dy)] = (int8_t)s;
        }
    }
    const int sx = pchie_sb_room_origin_x(0), sy = pchie_sb_room_origin_y(0);
    setc(g, sx, sy, PCHIE_SB_START);
    g->x = sx;
    g->y = sy;
    setc(g, pchie_sb_room_origin_x(PCHIE_SB_ROOMS_X - 1) + 1, pchie_sb_room_origin_y(PCHIE_SB_ROOMS_Y - 1) + 1, PCHIE_SB_EXIT);
}

/* ---- oracle ---- */
#define TARGET_EXIT (-1)
#define TARGET_NONE (-2)
bool pchie_sb_goal_reached(const pchie_sb_grid *g, uint32_t t) {
    switch (t) {
    case PCHIE_SB_GO_TO_DOOR0: return pchie_sb_adjacent_to_door(g, 0) || pchie_sb_door_is_open(g, 0);
    case PCHIE_SB_ANSWER_DOOR0: return pchie_sb_door_is_open(g, 0);
    case PCHIE_SB_GO_TO_DOOR1: return pchie_sb_adjacent_to_door(g, 1) || pchie_sb_door_is_open(g, 1);
    case PCHIE_SB_ANSWER_DOOR1: return pchie_sb_door_is_open(g, 1);
    case PCHIE_SB_GO_TO_EXIT: return pchie_sb_at_exit(g);
    default: return pchie_sb_at_exit(g);
    }
}
static int target_of(uint32_t t) {
    switch (t) {
    case PCHIE_SB_GO_TO_DOOR0: return 0;
    case PCHIE_SB_GO_TO_DOOR1: return 1;
    case PCHIE_SB_GO_TO_EXIT: return TARGET_EXIT;
    default: return TARGET_NONE;
    }
}
static bool hit(const pchie_sb_grid *g, int x, int y, int target) {
    if (target == TARGET_EXIT) return pchie_sb_cell_at(g, x, y) == PCHIE_SB_EXIT;
    if (target >= 0) return pchie_sb_adjacent_to_door_at(g, x, y, target);
    return false;
}
/* path may be NULL. Returns the length or -1. */
static int bfs(const pchie_sb_grid *g, int target, bool doors_as_open, pchie_action *path) {
    const int w = g->w, h = g->h;
    if (w <= 0 || h <= 0 || target == TARGET_NONE) return -1;
    if (hit(g, g->x, g->y, target)) return 0;
    const int n = w * h;
    int parent[PCHIE_SB_MAX_CELLS], q[PCHIE_SB_MAX_CELLS];
    pchie_action how[PCHIE_SB_MAX_CELLS];
    for (int i = 0; i < n; ++i) { parent[i] = -1; how[i] = PCHIE_ACT_NORTH; }
    int qn = 0;
    const int s = g->y * w + g->x;
    parent[s] = s;
    q[qn++] = s;
    static const pchie_action acts[4] = {PCHIE_ACT_NORTH, PCHIE_ACT_SOUTH, PCHIE_ACT_EAST, PCHIE_ACT_WEST};
    static const int dxs[4] = {0, 0, 1, -1}, dys[4] = {-1, 1, 0, 0};
    int found = -1;
    for (int qi = 0; qi < qn && found < 0; ++qi) {
        const int cx = q[qi] % w, cy = q[qi] / w;
        for (int k = 0; k < 4; ++k) {
            const int nx = cx + dxs[k], ny = cy + dys[k];
            if (!pchie_sb_walkable_with(g, nx, ny, doors_as_open)) continue;
            const int ni = ny * w + nx;
            if (parent[ni] >= 0) continue;
            parent[ni] = q[qi];
            how[ni] = acts[k];
            if (hit(g, nx, ny, target)) { found = ni; break; }
            q[qn++] = ni;
        }
    }
    if (found < 0) return -1;
    int len = 0;
    for (int i = found; i != s; i = parent[i]) ++len;
    if (path) {
        int k = len;
        for (int i = found; i != s; i = parent[i]) path[--k] = how[i];
    }
    return len;
}
int pchie_sb_dist_to_subgoal(const pchie_sb_grid *g, uint32_t t) {
    if (pchie_sb_goal_reached(g, t)) return 0;
    return bfs(g, target_of(t), false, NULL);
}
size_t pchie_sb_path_to_subgoal(const pchie_sb_grid *g, uint32_t t, pchie_action *out) {
    if (pchie_sb_goal_reached(g, t)) return 0;
    const int n = bfs(g, target_of(t), false, out);
    return n > 0 ? (size_t)n : 0;
}
int pchie_sb_shortest_length_to_exit(const pchie_sb_grid *g) { return bfs(g, TARGET_EXIT, false, NULL); }
int pchie_sb_shortest_length_all_open(const pchie_sb_grid *g) { return bfs(g, TARGET_EXIT, true, NULL); }

/* ---- key ---- */
static const pchie_trace_l1_task k_sb_tasks[2] = {
    {"SB-3F9A", 12, 0, 0, 6, PCHIE_FACE_NORTH},
    {"SB-7E2B", 9, 20, 3, 20, PCHIE_FACE_NORTH},
};
static const pchie_sb_answer k_sb_answers[2] = {
    {"SB-3F9A", PCHIE_DIVIDOR_NAME, PCHIE_FACE_NORTH, 6},
    {"SB-7E2B", PCHIE_MULTIPLEXOR_NAME, PCHIE_FACE_NORTH, 20},
};
bool pchie_sb_task_for_door(int door, pchie_trace_l1_task *out) {
    if (door < 0 || door >= pchie_sb_door_count()) return false;
    *out = k_sb_tasks[door];
    return true;
}
const pchie_sb_answer *pchie_sb_answer_for(const char *id) {
    if (!id) return NULL;
    for (int i = 0; i < 2; ++i)
        if (strcmp(k_sb_answers[i].task_id, id) == 0) return &k_sb_answers[i];
    return NULL;
}
bool pchie_sb_key_canonical(pchie_buf *b) {
    b->len = 0;
    bool ok = put_u32(b, (uint32_t)pchie_sb_door_count());
    for (int k = 0; ok && k < pchie_sb_door_count(); ++k) {
        const pchie_trace_l1_task *t = &k_sb_tasks[k];
        const pchie_sb_answer *a = &k_sb_answers[k];
        ok = put_str(b, t->id) && put_u32(b, (uint32_t)t->south) && put_u32(b, (uint32_t)t->west) && put_u32(b, (uint32_t)t->east) &&
             put_u32(b, (uint32_t)t->goal) && put_u32(b, (uint32_t)t->facing) && put_str(b, a->component) &&
             put_u32(b, (uint32_t)a->expected_output);
    }
    return ok;
}
void pchie_sb_key_sha256(uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_sb_key_canonical(&b);
    pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
}
uint64_t pchie_sb_key_fnv(void) {
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_sb_key_canonical(&b);
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < b.len; ++i) { h ^= (uint64_t)b.data[i]; h *= 1099511628211ULL; }
    pchie_buf_free(&b);
    return h;
}

pchie_trace_grade pchie_sb_grade(const pchie_trace_circuit *c, const pchie_trace_l1_task *task) {
    const pchie_sb_answer *key = pchie_sb_answer_for(task->id);
    if (!key) {
        pchie_trace_grade out = pchie_trace_grade_init();
        out.expected = task->goal;
        out.reason = "unknown task";
        return out;
    }
    if (!c->component || strcmp(c->component, key->component) != 0 || c->facing != key->facing) {
        pchie_trace_grade out = pchie_trace_grade_init();
        out.expected = task->goal;
        out.reason = "wrong component";
        if (c->component) out.observed = pchie_trace_grade_circuit(c, task->goal).observed;
        return out;
    }
    pchie_trace_grade gr = pchie_trace_grade_circuit(c, task->goal);
    if (gr.pass && gr.observed != key->expected_output) {
        gr.pass = false;
        gr.reason = "key mismatch";
    }
    return gr;
}

pchie_sb_attempt pchie_sb_resolve(pchie_sb_grid *g, int door, const pchie_trace_l1_task *task, const char *component, bool gate_pass) {
    pchie_sb_attempt a;
    memset(&a, 0, sizeof a);
    a.grade = pchie_trace_grade_init();
    a.reason = "";
    a.door = door;
    a.task_id = task->id ? task->id : "";
    a.proposed = component ? component : "";
    a.gate_pass = gate_pass;
    a.grade.expected = task->goal;
    pchie_trace_l1_task want;
    if (!pchie_sb_task_for_door(door, &want)) { a.reason = "bad door"; return a; }
    if (!task->id || strcmp(task->id, want.id) != 0) { a.reason = "wrong task"; return a; }
    if (pchie_sb_door_is_open(g, door)) { a.reason = "already open"; return a; }
    if (!pchie_sb_adjacent_to_door(g, door)) { a.reason = "not adjacent"; return a; }
    if (!component) { a.reason = "no proposal"; return a; }
    if (!gate_pass) { a.grade.reason = "gate reject"; a.reason = "gate reject"; return a; }
    pchie_trace_circuit c = pchie_trace_circuit_init();
    c.component = component;
    c.facing = want.facing;
    c.south = want.south;
    c.west = want.west;
    c.east = want.east;
    c.north = 0;
    a.grade = pchie_sb_grade(&c, &want);
    if (!a.grade.pass) { a.reason = a.grade.reason; return a; }
    a.opened = pchie_sb_open_door(g, door);
    a.reason = a.opened ? "opened" : "open failed";
    return a;
}
bool pchie_sb_attempt_model(pchie_nemo_model *model, pchie_sb_grid *g, int door, pchie_sb_attempt *out, const char **err) {
    memset(out, 0, sizeof *out);
    out->door = -1;
    out->task_id = out->proposed = out->reason = "";
    out->grade = pchie_trace_grade_init();
    *err = "";
    pchie_trace_l1_task t;
    if (!pchie_sb_task_for_door(door, &t)) { *err = "bad door"; return false; }
    pchie_trace_l1_result r;
    if (!pchie_trace_l1_run(model, &t, &r, err)) return false;
    *out = pchie_sb_resolve(g, door, &t, r.circuit.component, r.gate_pass);
    return true;
}
