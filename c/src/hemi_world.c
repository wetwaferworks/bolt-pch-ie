/* Bolt PCHIE (C port) - the grid-maze world and its answer key. Port of GridMazeWorld.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/hemi_world.h"
#include <stdlib.h>
#include <string.h>

pchie_action pchie_grid_action(uint32_t i) { return (pchie_action)((int32_t)PCHIE_ACT_NORTH + (int32_t)i); }

const char *pchie_grid_action_name(uint32_t i) {
    static const char *names[PCHIE_GRID_ACTIONS] = {"North", "South", "East", "West", "Pickup", "Use"};
    return i < PCHIE_GRID_ACTIONS ? names[i] : "?";
}

uint32_t pchie_grid_legal_mask(const pchie_maze *g) {
    pchie_action acts[6];
    const uint32_t n = pchie_maze_legal_actions(g, acts);
    uint32_t m = 0;
    for (uint32_t k = 0; k < n; ++k) {
        const int32_t i = (int32_t)acts[k] - (int32_t)PCHIE_ACT_NORTH;
        if (i >= 0 && i < (int32_t)PCHIE_GRID_ACTIONS) m |= 1u << (uint32_t)i;
    }
    return m;
}

bool pchie_grid_target(const pchie_maze *g, int *tx, int *ty) {
    if (!g->have_key && pchie_maze_find(g, PCHIE_CELL_KEYA, tx, ty)) return true;
    if (!g->door_open && pchie_maze_find(g, PCHIE_CELL_DOORA, tx, ty)) return true;
    return pchie_maze_find(g, PCHIE_CELL_EXIT, tx, ty);
}

void pchie_grid_features(const pchie_maze *g, int8_t out[PCHIE_GRID_FEATURES]) {
    int tx = g->x, ty = g->y;
    pchie_grid_target(g, &tx, &ty);
    const int dx = tx - g->x, dy = ty - g->y;
    out[0] = (int8_t)(dx > 0 ? 64 : dx < 0 ? -64 : 0);
    out[1] = (int8_t)(dy > 0 ? 64 : dy < 0 ? -64 : 0);
    out[2] = (int8_t)(g->have_key ? 64 : 0);
    out[3] = (int8_t)(g->door_open ? 64 : 0);
    out[4] = (int8_t)(pchie_maze_walkable(g, g->x, g->y - 1) ? 0 : 64);
    out[5] = (int8_t)(pchie_maze_walkable(g, g->x, g->y + 1) ? 0 : 64);
    out[6] = (int8_t)(pchie_maze_walkable(g, g->x + 1, g->y) ? 0 : 64);
    out[7] = (int8_t)(pchie_maze_walkable(g, g->x - 1, g->y) ? 0 : 64);
}

bool pchie_grid_describe(const pchie_maze *g, pchie_buf *s) {
    int tx = g->x, ty = g->y;
    const bool any = pchie_grid_target(g, &tx, &ty);
    const char *what = !g->have_key ? "the key" : !g->door_open ? "the door" : "the exit";
    bool ok = pchie_buf_printf(s, "Goal: %s", what);
    if (any) {
        const int dx = tx - g->x, dy = ty - g->y;
        ok = ok && pchie_buf_printf(s, ", %d%s and %d%s", dx < 0 ? -dx : dx, dx < 0 ? " west" : " east", dy < 0 ? -dy : dy,
                                    dy < 0 ? " north" : " south");
    }
    ok = ok && pchie_buf_append_str(s, ". Open: ");
    bool first = true;
    static const int nx[4] = {0, 0, 1, -1}, ny[4] = {-1, 1, 0, 0};
    for (uint32_t i = 0; i < 4; ++i)
        if (pchie_maze_walkable(g, g->x + nx[i], g->y + ny[i])) {
            ok = ok && pchie_buf_append_str(s, first ? "" : ", ") && pchie_buf_append_str(s, pchie_grid_action_name(i));
            first = false;
        }
    if (first) ok = ok && pchie_buf_append_str(s, "none");
    ok = ok && pchie_buf_append_str(s, pchie_maze_on_key(g) ? ". You stand on the key." : ".");
    if (pchie_maze_adjacent_to_door(g) && !g->door_open)
        ok = ok && pchie_buf_append_str(s, g->have_key ? " The door is next to you." : " The door is next to you, locked.");
    return ok;
}

pchie_hemi_grade pchie_grid_grade(const pchie_maze *g, uint32_t move) {
    if (move >= PCHIE_GRID_ACTIONS) return PCHIE_GRADE_NOT_YET;
    pchie_maze after;
    pchie_maze_init(&after);
    pchie_hemi_grade r = PCHIE_GRADE_NOT_YET;
    if (!pchie_maze_copy(&after, g)) return PCHIE_GRADE_NOT_YET; /* out of memory: never cleared */
    if (!pchie_maze_apply(&after, pchie_grid_action(move))) goto done;
    if (pchie_maze_at_exit(&after)) { r = PCHIE_GRADE_CLEARED; goto done; }
    {
        const int before_len = pchie_oracle_shortest_length(g), after_len = pchie_oracle_shortest_length(&after);
        r = (after_len >= 0 && before_len >= 0 && after_len < before_len) ? PCHIE_GRADE_CLEARED : PCHIE_GRADE_NOT_YET;
    }
done:
    pchie_maze_free(&after);
    return r;
}

void pchie_maze_list_free(pchie_maze_list *l) {
    for (size_t i = 0; i < l->n; ++i) pchie_maze_free(&l->v[i]);
    free(l->v);
    l->v = NULL;
    l->n = 0;
}

bool pchie_grid_guided_states(const pchie_maze *start, pchie_maze_list *out) {
    out->v = NULL;
    out->n = 0;
    pchie_action_list path;
    if (!pchie_oracle_shortest_path(start, &path)) return true; /* no way out (or no memory): empty */
    pchie_maze g;
    pchie_maze_init(&g);
    bool ok = pchie_maze_copy(&g, start);
    if (ok && path.n) {
        out->v = (pchie_maze *)calloc(path.n, sizeof *out->v);
        ok = out->v != NULL;
    }
    for (size_t k = 0; ok && k < path.n; ++k) {
        pchie_maze_init(&out->v[out->n]);
        if (!pchie_maze_copy(&out->v[out->n], &g)) { ok = false; break; }
        ++out->n;
        if (!pchie_maze_apply(&g, path.v[k])) { pchie_maze_list_free(out); break; }
    }
    if (ok && out->n && !pchie_maze_at_exit(&g)) pchie_maze_list_free(out);
    pchie_maze_free(&g);
    pchie_action_list_free(&path);
    if (!ok) pchie_maze_list_free(out);
    return ok;
}
