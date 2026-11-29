/* Bolt PCHIE (C port) - StageBDoorMaze: the labeled 2-door logic-gate maze driver. Port of
 * include/pchie/StageBDoorMaze.h (7227c05). Deterministic, no mutex, official chain untouched. Navigation is the
 * official PUCT loop (same scoring as HeadlessMaze, over the Stage B grid). Door answers go through
 * StageBLogicDoor. Loop guard v2 and TESLA/attestation are on by default; failed-actuation retry and the
 * identical-retry stop are off. MazeRl decide is wired (Stage B traits; official runners never set rl). The NEML tracker runs on the Stage B
 * grid (same triggers as HeadlessMaze). write_receipt is wired (no file lock — see locks-and-backends.md).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_STAGEB_MAZE_H
#define PCHIE_C_STAGEB_MAZE_H
#include "pchie_c/htn.h"
#include "pchie_c/loop_guard.h"
#include "pchie_c/nemo_model.h"
#include "pchie_c/neml.h"
#include "pchie_c/mirror_sim.h"
#include "pchie_c/retry.h"
#include "pchie_c/stageb.h"
#include "pchie_c/stream_auth.h"

#define PCHIE_SB_MISSION 20u
#define PCHIE_SB_METHOD_MISSION 30u

typedef struct {
    int32_t *actions; size_t n_actions, cap_actions; /* committed moves only */
    pchie_sb_attempt *attempts; size_t n_attempts, cap_attempts; /* strings owned */
    uint32_t *plan_ids; size_t n_plan;
    int path_length, bfs_length, cap, steps_used;
    bool door_open[PCHIE_SB_DOORS];
    int attempts_per_door[PCHIE_SB_DOORS];
    int stalled_door;          /* -1 if none */
    bool early_stopped, reached_exit, win, ok;
    char err[160];
    uint8_t h_world_sha[32]; bool has_h_world;
    uint64_t h_world_fnv;
    int mirror_allowed, mirror_refused;
    uint8_t mirror_log_sha[32]; bool has_mirror_log;
    uint64_t mirror_log_fnv;
    int injections, tabu_masks, symbolic_fallbacks, noop_recoveries, exhausted_rounds;
    pchie_sb_retry_step *retry_steps; size_t n_retry, cap_retry; /* strings owned */
    int loop_triggers;
    char **loop_log; size_t n_loop_log, cap_loop_log;
    /* TESLA / attestation receipt (side-only). */
    pchie_stream_auth_result auth;
    /* NEML receipt is not written in this port (see file comment). */
    uint32_t neml_receipt_id;
    char neml_err[160];
    size_t neml_events;
    int neml_forks, neml_dead_ends;
} pchie_sb_result;

void pchie_sb_result_init(pchie_sb_result *r);
void pchie_sb_result_free(pchie_sb_result *r);

typedef const char *(*pchie_sb_unit_proposer)(void *ctx, int door, const pchie_trace_l1_task *task);
typedef int (*pchie_sb_unit_ranker)(void *ctx, int door, const pchie_trace_l1_task *task, int n_failed,
                                    const char **out, int max);

typedef struct pchie_sb_maze {
    pchie_sb_grid grid;
    uint64_t seed;
    struct pchie_maze_rl *rl; /* opt-in; official runners never set this */
    pchie_loop_guard lg;
    pchie_stream_auth_flags stream_auth;
    int search_budget; /* 16 */
    int step_budget;   /* 0 = default cap max(32, 4*bfs) */
    int attempts, mirror_refusals;
    pchie_mirror_log *mirror_log; /* borrowed */
    pchie_identical_retry_stop retry_stop;
    bool retry_on;
    int trace_budget; /* 80 */
    pchie_sb_unit_ranker ranker;
    pchie_world_tabu tabu;
    bool neml_record, neml_record_unit;
    pchie_neml_tracker neml_trk;
    const pchie_neml_config *neml_cfg; /* borrowed; NULL = process_config() */
} pchie_sb_maze;

void pchie_sb_maze_init(pchie_sb_maze *m, const pchie_sb_grid *grid);
void pchie_sb_maze_free(pchie_sb_maze *m);
bool pchie_sb_make_domain(pchie_htn_domain *d); /* d must be init'd */
static inline void pchie_sb_maze_set_search_budget(pchie_sb_maze *m, int b) { m->search_budget = b; }
static inline void pchie_sb_maze_set_step_budget(pchie_sb_maze *m, int b) { m->step_budget = b; }
static inline void pchie_sb_maze_enable_mirror(pchie_sb_maze *m, pchie_mirror_log *log) { m->mirror_log = log; }
static inline void pchie_sb_maze_set_rl(pchie_sb_maze *m, struct pchie_maze_rl *r) { m->rl = r; }
static inline void pchie_sb_maze_set_neml_record(pchie_sb_maze *m, bool on) { m->neml_record = on; }
static inline void pchie_sb_maze_set_neml_record_unit(pchie_sb_maze *m, bool on) { m->neml_record_unit = on; }
static inline void pchie_sb_maze_set_neml_config(pchie_sb_maze *m, const pchie_neml_config *c) { m->neml_cfg = c; }
static inline void pchie_sb_maze_enable_loop_guard(pchie_sb_maze *m, bool on) { pchie_loop_guard_set_enabled(&m->lg, on); }
static inline void pchie_sb_maze_set_stream_auth(pchie_sb_maze *m, pchie_stream_auth_flags f) { m->stream_auth = f; }
static inline bool pchie_sb_maze_set_identical_retry_stop(pchie_sb_maze *m, int n) { return pchie_irs_set_limit(&m->retry_stop, n); }
static inline void pchie_sb_maze_enable_retry(pchie_sb_maze *m, bool on) { m->retry_on = on; }
static inline void pchie_sb_maze_set_retry_trace_budget(pchie_sb_maze *m, int tokens) { m->trace_budget = tokens > 0 ? tokens : 0; }
double pchie_sb_maze_value(const pchie_sb_grid *g, uint32_t task_id);
bool pchie_sb_maze_run_unit(pchie_sb_maze *m, pchie_sb_unit_proposer proposer, void *ctx, pchie_sb_result *out);
bool pchie_sb_maze_run_unit_ranked(pchie_sb_maze *m, pchie_sb_unit_ranker ranker, void *ctx, pchie_sb_result *out);
bool pchie_sb_maze_run(pchie_sb_maze *m, pchie_nemo_model *model, pchie_sb_result *out);

#endif
