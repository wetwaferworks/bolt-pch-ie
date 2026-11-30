/* Bolt PCHIE (C port) - the research layers as one advisor for the grid-maze decide loop.
 * Port of research/MazeAdvisor.h (7227c05). It sees only rl::ResearchView. Positions are kept relative to where
 * he first stood. Every decision, its proposals and the transition it caused go on the research side chain
 * (--research-log). Official runners never set an advisor. Coordinator thread only: no mutex.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_MAZE_ADVISOR_H
#define PCHIE_C_MAZE_ADVISOR_H
#include "pchie_c/constraint.h"
#include "pchie_c/harness.h"
#include "pchie_c/maze_rl.h"
#include "pchie_c/research.h"

enum { PCHIE_FROM_GO_EXPLORE = 1, PCHIE_FROM_LOOKAHEAD = 2, PCHIE_FROM_TOT = 3, PCHIE_FROM_CONSTRAINT = 4 };

typedef struct {
    uint64_t decisions, go_explore_proposals, lookahead_proposals, lookahead_unknown_state, scored_moves, transitions,
        lessons, tot_runs, tot_proposals, smt_questions, smt_unreachable, smt_proposals, z3_checks, z3_agree;
} pchie_maze_advisor_stats;

typedef struct pchie_maze_advisor {
    pchie_research_flags f;
    pchie_goexplore explore;
    pchie_expmap map;
    pchie_own_sight sight;
    const pchie_dispatcher *jobs;
    pchie_pinned_solver z3_pin;
    pchie_pinned_file z3_lib;
    bool have_z3;
    char last_graph[65];
    pchie_step_weights scorer;
    pchie_frozen_dyn model;
    bool model_ready;
    pchie_side_log log;
    pchie_maze_advisor_stats st;
    char err[512];
    bool have_origin;
    int32_t ox, oy;
    bool opened;
    uint8_t heading;
    bool pending;
    int32_t pending_token;
    pchie_self_obs pending_from;
    pchie_research_view pending_after;
    bool pending_from_opened;
    pchie_self_obs last_obs;
    uint32_t last_task;
    pchie_research_proposal *props;
    size_t n_props, cap_props;
    pchie_research_cap *caps;
    size_t n_caps, cap_caps;
    pchie_transition *transitions;
    size_t n_tr, cap_tr;
    pchie_run_trace trace;
    int32_t go_explore_share_q20, lookahead_share_q20, tot_share_q20, smt_share_q20;
    uint32_t z3_max_checks;
    char z3_scratch[4096];
    pchie_research_advisor vtable; /* advise/decided/end_run; ctx = this */
} pchie_maze_advisor;

void pchie_maze_advisor_init(pchie_maze_advisor *a, pchie_research_flags flags);
void pchie_maze_advisor_free(pchie_maze_advisor *a);
void pchie_maze_advisor_set_jobs(pchie_maze_advisor *a, const pchie_dispatcher *jobs);
bool pchie_maze_advisor_prepare(pchie_maze_advisor *a, char *err, size_t err_cap);
bool pchie_maze_advisor_engaged(const pchie_maze_advisor *a);
const pchie_maze_advisor_stats *pchie_maze_advisor_get_stats(const pchie_maze_advisor *a);
const pchie_side_log *pchie_maze_advisor_log(const pchie_maze_advisor *a);
const char *pchie_maze_advisor_error(const pchie_maze_advisor *a);
bool pchie_maze_advisor_digest(const pchie_maze_advisor *a, char out[65]);
uint64_t pchie_maze_advisor_model_state(int32_t x, int32_t y, bool have_key, bool opened);
int pchie_maze_advisor_act_of_token(int32_t token);
int32_t pchie_maze_advisor_token_of_act(int act);
/* The vtable already stored in a->vtable (ctx = a). */
const pchie_research_advisor *pchie_maze_advisor_as(pchie_maze_advisor *a);
#endif
