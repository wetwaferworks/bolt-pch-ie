/* Bolt PCHIE (C port) - the exact constraint peer (L6) and plans built only from what Little Nemo has seen.
 * Port of research/ConstraintSolver.h and research/OwnMapPlans.h (7227c05). Every question has a built-in exact
 * solver; the same question can be written as SMT-LIB2 and handed to a pinned Z3 binary (SHA-256 checked, seeds 0,
 * step rlimit, never wall time). The peer only reports; it never moves Nemo by itself. Positions are his own
 * (relative to where he first stood). Nothing here reads a maze grid. No mutex.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_CONSTRAINT_H
#define PCHIE_C_CONSTRAINT_H
#include "pchie_c/common.h"
#include "pchie_c/dispatch.h"
#include "pchie_c/research.h"
#include "pchie_c/trace.h"

/* ---- Stage B logic-gate doors ---- */
typedef struct {
    bool solvable;
    const char *component; /* first name that works, or "" */
    const char *all[2];
    size_t n_all;
} pchie_gate_answer;
pchie_gate_answer pchie_gate_door_solve(const pchie_trace_l1_task *task);
bool pchie_gate_door_smt2(const pchie_trace_l1_task *task, pchie_buf *out); /* resets out */

/* ---- Doors, keys and shut edges ---- */
typedef struct { int a, b, door; } pchie_gated_edge; /* door -1: always open */
typedef struct { int node, door; } pchie_key_spot;
typedef struct {
    int nodes, start, goal, doors; /* doors at most 8 */
    pchie_gated_edge *edges;
    size_t n_edges, cap_edges;
    pchie_key_spot *keys;
    size_t n_keys, cap_keys;
} pchie_gated_graph;
void pchie_gated_graph_init(pchie_gated_graph *g);
void pchie_gated_graph_free(pchie_gated_graph *g);
bool pchie_gated_graph_copy(pchie_gated_graph *dst, const pchie_gated_graph *src); /* dst init'd or freed */
bool pchie_gated_graph_add_edge(pchie_gated_graph *g, int a, int b, int door);
bool pchie_gated_graph_add_key(pchie_gated_graph *g, int node, int door);

typedef enum { PCHIE_PLAN_MOVE = 0, PCHIE_PLAN_PICKUP = 1, PCHIE_PLAN_OPEN = 2 } pchie_plan_step;
typedef struct { pchie_plan_step kind; int value; } pchie_plan_action;
typedef struct {
    bool reachable;
    pchie_plan_action *actions;
    size_t n;
} pchie_gated_plan;
void pchie_gated_plan_init(pchie_gated_plan *p);
void pchie_gated_plan_free(pchie_gated_plan *p);
/* Exact BFS over (node, keys held, doors open). Ties broken by a fixed action order. */
pchie_gated_plan pchie_gated_graph_solve(const pchie_gated_graph *g);
bool pchie_gated_graph_smt2(const pchie_gated_graph *g, int horizon, pchie_buf *out); /* resets out */
bool pchie_gated_plan_describe(const pchie_gated_plan *p, pchie_buf *out);           /* resets out */

/* ---- Pinned Z3 ---- */
typedef struct { const char *path, *sha256_hex; } pchie_pinned_file;
typedef struct {
    const char *binary, *sha256_hex;
    uint64_t rlimit;
    const pchie_pinned_file *companions;
    size_t n_companions;
} pchie_pinned_solver;
typedef enum { PCHIE_SMT_SAT = 0, PCHIE_SMT_UNSAT = 1, PCHIE_SMT_UNKNOWN = 2, PCHIE_SMT_REFUSED = 3 } pchie_smt_verdict;
typedef struct {
    pchie_smt_verdict verdict;
    pchie_buf output;
    char reason[192];
} pchie_smt_result;
void pchie_smt_result_init(pchie_smt_result *r);
void pchie_smt_result_free(pchie_smt_result *r);
bool pchie_file_sha256_hex(const char *path, char out[65]); /* false and empty out when unreadable */
bool pchie_pinned_z3_header(const pchie_pinned_solver *pin, const char *smt2, pchie_buf *out);
pchie_smt_result pchie_pinned_z3_check(const pchie_pinned_solver *pin, const char *smt2, const char *scratch_file);
const char *pchie_smt_verdict_name(pchie_smt_verdict v);

/* ---- Own sight and own-map plans ---- */
typedef struct {
    uint64_t *pits, *keys, *doors, *exits;
    size_t n_pits, n_keys, n_doors, n_exits;
    size_t cap_pits, cap_keys, cap_doors, cap_exits;
} pchie_own_sight;
void pchie_own_sight_init(pchie_own_sight *s);
void pchie_own_sight_free(pchie_own_sight *s);
bool pchie_own_sight_copy(pchie_own_sight *dst, const pchie_own_sight *src);
void pchie_own_sight_see(pchie_own_sight *s, int32_t x, int32_t y, uint8_t danger_mask, uint8_t key_mask,
                         uint8_t door_mask, uint8_t exit_mask, bool key_here, bool at_exit, bool have_key,
                         bool door_opened);
bool pchie_own_sight_canonical(const pchie_own_sight *s, pchie_buf *out); /* resets out */

typedef struct {
    pchie_gated_graph g;
    int32_t *cx, *cy;
    size_t n_coords;
    bool asked, key_held;
    char goal_kind[8]; /* "exit", "door", or "-" */
} pchie_own_graph;
void pchie_own_graph_init(pchie_own_graph *og);
void pchie_own_graph_free(pchie_own_graph *og);
bool pchie_own_graph_canonical(const pchie_own_graph *og, pchie_buf *out); /* resets out */
bool pchie_build_own_graph(pchie_own_graph *og, const pchie_expmap *map, const pchie_own_sight *sight, int32_t x,
                           int32_t y, bool have_key, bool door_opened);
/* First real action of a plan as a research action id (N..W, Pickup, Use); -1 if none. */
int pchie_first_plan_act(const pchie_own_graph *og, const pchie_gated_plan *plan, int32_t x, int32_t y);
/* Tree of Thoughts over move plans on his own map. Result is the same at every thread count. */
bool pchie_own_map_tree(const pchie_expmap *map, const pchie_own_sight *sight, const pchie_self_obs *o, bool door_opened,
                        const pchie_tot_cfg *cfg, const pchie_dispatcher *jobs, pchie_tot_result *res);
#endif
