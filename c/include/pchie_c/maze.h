/* Bolt PCHIE (C port) - headless flat-world maze grid and its BFS oracle.
 * Port of include/pchie/MazeGrid.h, MazeOracle.h and NodeSeed.h (Splitmix64).
 * No mutex. Seeded, deterministic. Default 16x16, 1-key; always-solvable corridor plus
 * seeded dead ends. The oracle's state is (x, y, have_key, door_open).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_MAZE_H
#define PCHIE_C_MAZE_H
#include "pchie_c/common.h"

typedef enum pchie_cell {
    PCHIE_CELL_FLOOR = 0,
    PCHIE_CELL_WALL = 1,
    PCHIE_CELL_START = 2,
    PCHIE_CELL_KEYA = 3,
    PCHIE_CELL_DOORA = 4,
    PCHIE_CELL_EXIT = 5,
    PCHIE_CELL_PIT = 6
} pchie_cell;

/* Action ids avoid the default PchGate reject set and EOS / <turn|>. */
typedef enum pchie_action {
    PCHIE_ACT_NORTH = 7,
    PCHIE_ACT_SOUTH = 8,
    PCHIE_ACT_EAST = 9,
    PCHIE_ACT_WEST = 10,
    PCHIE_ACT_PICKUP = 11,
    PCHIE_ACT_USE = 12
} pchie_action;

#define PCHIE_MAZE_DEFAULT_W 16
#define PCHIE_MAZE_DEFAULT_H 16

typedef struct pchie_maze {
    uint64_t seed;
    int w, h, x, y;
    bool have_key, door_open;
    uint8_t *cells; /* w * h pchie_cell values, row-major; owned */
} pchie_maze;

uint64_t pchie_splitmix64(uint64_t x);
uint64_t pchie_node_seed_child(uint64_t parent_seed, int32_t token, uint32_t depth);
double pchie_node_seed_uniform(uint64_t x);

/* MazeGrid(seed, width, height). False only when memory runs out. */
bool pchie_maze_generate(pchie_maze *m, uint64_t seed, int width, int height);
/* Labeled unit-test fixtures only (never goldens). */
bool pchie_maze_closed_box(pchie_maze *m, int width, int height);
bool pchie_maze_pit_safe_bypass(pchie_maze *m);
void pchie_maze_init(pchie_maze *m); /* empty 0x0 grid */
void pchie_maze_free(pchie_maze *m);
bool pchie_maze_copy(pchie_maze *dst, const pchie_maze *src); /* dst must be init'd or freed */

bool pchie_maze_in_bounds(const pchie_maze *m, int x, int y);
pchie_cell pchie_maze_cell(const pchie_maze *m, int x, int y);
bool pchie_maze_is_pit(const pchie_maze *m, int x, int y);
bool pchie_maze_in_pit(const pchie_maze *m);
bool pchie_maze_walkable(const pchie_maze *m, int x, int y);
bool pchie_maze_walkable_safe(const pchie_maze *m, int x, int y);
bool pchie_maze_on_key(const pchie_maze *m);
bool pchie_maze_at_exit(const pchie_maze *m);
bool pchie_maze_adjacent_to_door(const pchie_maze *m);
bool pchie_maze_find(const pchie_maze *m, pchie_cell c, int *ox, int *oy);
/* Writes up to 6 legal actions in the order N, S, E, W, Pickup, Use; returns the count. */
uint32_t pchie_maze_legal_actions(const pchie_maze *m, pchie_action out[6]);
bool pchie_maze_apply(pchie_maze *m, pchie_action a);
bool pchie_maze_canonical_bytes(const pchie_maze *m, pchie_buf *out);
bool pchie_maze_equal(const pchie_maze *a, const pchie_maze *b);

/* ---- MazeOracle ---- */
#define PCHIE_ORACLE_GO_TO_EXIT 4u
#define PCHIE_ORACLE_GO_TO_KEYA 5u
#define PCHIE_ORACLE_PICK_UP_KEYA 6u
#define PCHIE_ORACLE_GO_TO_DOORA 7u
#define PCHIE_ORACLE_USE_KEYA 8u

typedef struct pchie_action_list {
    pchie_action *v;
    size_t n;
} pchie_action_list;
void pchie_action_list_free(pchie_action_list *l);

int pchie_oracle_shortest_length(const pchie_maze *g);
/* path gets the actions (owned; free with pchie_action_list_free); empty when unsolvable. */
bool pchie_oracle_shortest_path(const pchie_maze *g, pchie_action_list *path);
int pchie_oracle_shortest_length_avoiding_pits(const pchie_maze *g);
bool pchie_oracle_shortest_path_avoiding_pits(const pchie_maze *g, pchie_action_list *path);
int pchie_oracle_dist_to_subgoal(const pchie_maze *g, uint32_t task_id);

#endif
