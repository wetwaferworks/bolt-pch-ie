/* Bolt PCHIE (C port) - Stage B labeled 2-door logic-gate maze: the grid, factory, BFS oracle, door key, door
 * grader, logic door and the retry-step record. Ports of StageBDoorGrid.h, StageBDoorFactory.h, StageBDoorOracle.h,
 * StageBDoorKey.h, StageBDoorGrader.h, StageBLogicDoor.h and StageBRetryStep.h (7227c05). Deterministic, no mutex,
 * no official chain. The grid is a fixed-size value (28x10 max), so a copy is a plain struct assignment.
 * StageBDoorMaze (the driver) needs rl/MazeL1 and comes with the RL engine.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_STAGEB_H
#define PCHIE_C_STAGEB_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_STAGEB_ERR_BAD_DOOR "bad door"
#define PCHIE_STAGEB_ERR_NONE ""
#include "pchie_c/maze.h"
#include "pchie_c/trace.h"

typedef enum
{
	PCHIE_SB_FLOOR = 0,
	PCHIE_SB_WALL = 1,
	PCHIE_SB_START = 2,
	PCHIE_SB_DOOR = 3,
	PCHIE_SB_EXIT = 4
} pchie_sb_cell;

#define PCHIE_SB_DOORS 2
#define PCHIE_SB_LABELED_SEED 7
#define PCHIE_SB_STREAM 0x5B0D0025ULL
#define PCHIE_SB_STEP 3
#define PCHIE_SB_SECTIONS 3
#define PCHIE_SB_SECTION_ROOMS_X 3
#define PCHIE_SB_ROOMS_Y 3
#define PCHIE_SB_ROOMS_X (PCHIE_SB_SECTIONS * PCHIE_SB_SECTION_ROOMS_X)
#define PCHIE_SB_WIDTH (1 + PCHIE_SB_STEP * PCHIE_SB_ROOMS_X)  /* 28 */
#define PCHIE_SB_HEIGHT (1 + PCHIE_SB_STEP * PCHIE_SB_ROOMS_Y) /* 10 */
#define PCHIE_SB_MAX_CELLS (PCHIE_SB_WIDTH * PCHIE_SB_HEIGHT)

typedef struct
{
	uint64_t seed;
	int w, h, x, y;
	bool door_open[PCHIE_SB_DOORS];
	uint8_t cells[PCHIE_SB_MAX_CELLS]; /* pchie_sb_cell; w*h used */
	int8_t door_ids[PCHIE_SB_MAX_CELLS];
} pchie_sb_grid;

void pchie_sb_grid_init(pchie_sb_grid *g); /* the C++ default: empty 0x0 */
static inline bool pchie_sb_in_bounds(const pchie_sb_grid *g, int x, int y)
{
	return x >= 0 && y >= 0 && x < g->w && y < g->h;
}
pchie_sb_cell pchie_sb_cell_at(const pchie_sb_grid *g, int x, int y);
int pchie_sb_door_at(const pchie_sb_grid *g, int x, int y);
static inline bool pchie_sb_door_is_open(const pchie_sb_grid *g, int k)
{
	return k >= 0 && k < PCHIE_SB_DOORS && g->door_open[k];
}
bool pchie_sb_walkable_with(const pchie_sb_grid *g, int x, int y, bool doors_as_open);
static inline bool pchie_sb_walkable(const pchie_sb_grid *g, int x, int y)
{
	return pchie_sb_walkable_with(g, x, y, false);
}
bool pchie_sb_adjacent_to_door_at(const pchie_sb_grid *g, int px, int py, int k);
static inline bool pchie_sb_adjacent_to_door(const pchie_sb_grid *g, int k)
{
	return pchie_sb_adjacent_to_door_at(g, g->x, g->y, k);
}
static inline bool pchie_sb_at_exit(const pchie_sb_grid *g) { return pchie_sb_cell_at(g, g->x, g->y) == PCHIE_SB_EXIT; }
size_t pchie_sb_legal_actions(const pchie_sb_grid *g, pchie_action out[4]); /* moves only */
bool pchie_sb_apply(pchie_sb_grid *g, pchie_action a);
bool pchie_sb_canonical(const pchie_sb_grid *g, pchie_buf *out); /* resets out; "SBDG" domain tag */
bool pchie_sb_equal(const pchie_sb_grid *a, const pchie_sb_grid *b);
bool pchie_sb_open_door(pchie_sb_grid *g, int k); /* StageBLogicDoor only */

/* StageBDoorFactory */
static inline int pchie_sb_room_origin_x(int i) { return 1 + PCHIE_SB_STEP * i; }
static inline int pchie_sb_room_origin_y(int j) { return 1 + PCHIE_SB_STEP * j; }
void pchie_sb_factory_make(pchie_sb_grid *g, uint64_t seed);

/* StageBDoorOracle: HTN primitive ids */
enum
{
	PCHIE_SB_GO_TO_DOOR0 = 21,
	PCHIE_SB_ANSWER_DOOR0 = 22,
	PCHIE_SB_GO_TO_DOOR1 = 23,
	PCHIE_SB_ANSWER_DOOR1 = 24,
	PCHIE_SB_GO_TO_EXIT = 25
};
bool pchie_sb_goal_reached(const pchie_sb_grid *g, uint32_t task_id);
int pchie_sb_dist_to_subgoal(const pchie_sb_grid *g, uint32_t task_id);
/* path: out has room for PCHIE_SB_MAX_CELLS actions; returns the length (0 when done or unreachable) */
size_t pchie_sb_path_to_subgoal(const pchie_sb_grid *g, uint32_t task_id, pchie_action *out);
int pchie_sb_shortest_length_to_exit(const pchie_sb_grid *g);
int pchie_sb_shortest_length_all_open(const pchie_sb_grid *g);

/* StageBDoorKey (opaque ids; door k uses task k / answer k) */
typedef struct
{
	const char *task_id, *component;
	pchie_trace_facing facing;
	int expected_output;
} pchie_sb_answer;
static inline int pchie_sb_door_count(void) { return 2; }
bool pchie_sb_task_for_door(int door, pchie_trace_l1_task *out);
const pchie_sb_answer *pchie_sb_answer_for(const char *task_id);
bool pchie_sb_key_canonical(pchie_buf *out);
void pchie_sb_key_sha256(uint8_t out[32]);
uint64_t pchie_sb_key_fnv(void);

/* StageBDoorGrader */
pchie_trace_grade pchie_sb_grade(const pchie_trace_circuit *c, const pchie_trace_l1_task *task);

/* StageBLogicDoor */
typedef struct
{
	int door;
	const char *task_id, *proposed;
	bool gate_pass;
	pchie_trace_grade grade;
	bool opened;
	const char *reason;
} pchie_sb_attempt;
pchie_sb_attempt
pchie_sb_resolve(pchie_sb_grid *g, int door, const pchie_trace_l1_task *task, const char *component, bool gate_pass);
bool pchie_sb_attempt_model(
	pchie_nemo_model *model, pchie_sb_grid *g, int door, pchie_sb_attempt *out, const char **err);

/* StageBRetryStep */
typedef struct
{
	int door, attempt;
	const char *source, *neural_top, *proposed;
	bool opened;
	const char *reason;
	bool m7_trigger, noop;
	int trace_blocks, trace_tokens;
	uint64_t world_fnv;
} pchie_sb_retry_step;
static inline pchie_sb_retry_step pchie_sb_retry_step_init(void)
{
	pchie_sb_retry_step s = {-1, 0, "", "", "", false, "", false, false, 0, 0, 0};
	return s;
}
#endif
