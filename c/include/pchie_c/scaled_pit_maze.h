/* Bolt PCHIE (C port) - Stage A labeled 64x64 2x2-wide branching pit maze. Port of include/pchie/ScaledPitMaze.h
 * (7227c05). Unit/labeled only, never a golden, never the official seed=1 16x16 B1 maze. Rooms are 2x2 floor
 * blocks behind 1-wide walls, carved as a recursive-backtracker perfect maze (Splitmix64 stream 0xB164A11E);
 * pits are 1x1 along one wall with a safe 1-cell lane opposite, and pits-as-walls BFS still reaches the exit.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_SCALED_PIT_MAZE_H
#define PCHIE_C_SCALED_PIT_MAZE_H
#include "pchie_c/maze.h"

#define PCHIE_SCALED_PIT_SEED 64
#define PCHIE_SCALED_PIT_W 64
#define PCHIE_SCALED_PIT_H 64
#define PCHIE_SCALED_PIT_STREAM 0xB164A11EULL
#define PCHIE_SCALED_PIT_STEP 3

/* g must be init'd (pchie_maze_init) or a maze; it is replaced. False only on OOM. */
bool pchie_scaled_pit_maze_make(pchie_maze *g, uint64_t seed, int width, int height);
int pchie_scaled_pit_count(const pchie_maze *g);
#endif
