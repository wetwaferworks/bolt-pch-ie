/* Bolt PCHIE (C port) - the grid-maze world for the hemispheres, with its answer key.
 * Port of include/pchie/hemispheres/GridMazeWorld.h.
 *
 * States are maze positions; the six moves are North, South, East, West, Pickup and Use. The
 * answer key is the oracle's breadth-first search (it counts the key and the door): a move is
 * cleared when it shortens the way to the exit, or reaches it.
 *
 * Episodes are guided: whatever a hemisphere proposes is graded, then the key's own move is
 * played. Every model is therefore graded on the same states, so scores are comparable and
 * the set of states can be worked out once. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_HEMI_WORLD_H
#define PCHIE_C_HEMI_WORLD_H
#include "pchie_c/hemi_set.h"
#include "pchie_c/maze.h"

#define PCHIE_GRID_ACTIONS 6u
#define PCHIE_GRID_FEATURES 8u

pchie_action pchie_grid_action(uint32_t i);
const char *pchie_grid_action_name(uint32_t i);
uint32_t pchie_grid_legal_mask(const pchie_maze *g);
/* Where the agent should head next: the key until it is held, then the door until it is
 * open, then the exit. */
bool pchie_grid_target(const pchie_maze *g, int *tx, int *ty);
void pchie_grid_features(const pchie_maze *g, int8_t out[PCHIE_GRID_FEATURES]);
/* A short text the model reads (north is up, y grows southward). Appended to out. */
bool pchie_grid_describe(const pchie_maze *g, pchie_buf *out);
/* The answer key. */
pchie_hemi_grade pchie_grid_grade(const pchie_maze *g, uint32_t move);

typedef struct pchie_maze_list {
    pchie_maze *v;
    size_t n;
} pchie_maze_list;
void pchie_maze_list_free(pchie_maze_list *l);
/* The states of a guided episode: every position on the key's shortest path, start included,
 * exit excluded. Empty if the maze has no way out. False only when memory runs out. */
bool pchie_grid_guided_states(const pchie_maze *start, pchie_maze_list *out);

#endif
