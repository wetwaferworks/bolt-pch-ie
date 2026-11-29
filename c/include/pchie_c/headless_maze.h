/* Bolt PCHIE (C port) - B1 headless maze driver built on PchStack. Port of include/pchie/HeadlessMaze.h (7227c05).
 * Serial, deterministic, no mutex, no atomic. MCTS expands legal maze actions; the leaf value is gated maze
 * progress. Model path: one Little Nemo forward per HTN primitive for action priors + NCM; rollouts stay on the grid.
 * Opt-in pieces (default off): Mirror-Sim commit gate, tiptoe crossing check, the reasoning layer (rl hook), memory
 * prior (NEML snapshot). On by default: loop guard v2, TESLA stream auth + attestation (side-only).
 * NEML receipts are written at teardown when recording is on (write_receipt; no file lock — see locks-and-backends.md).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_HEADLESS_MAZE_H
#define PCHIE_C_HEADLESS_MAZE_H
#include "pchie_c/chain.h"
#include "pchie_c/htn.h"
#include "pchie_c/loop_guard.h"
#include "pchie_c/maze.h"
#include "pchie_c/mirror_sim.h"
#include "pchie_c/ncm.h"
#include "pchie_c/neml.h"
#include "pchie_c/nemo_model.h"
#include "pchie_c/pch_stack.h"
#include "pchie_c/stream_auth.h"

#define PCHIE_NEML_NOT_PORTED "neml ledger write not in the C port yet"

enum {
    PCHIE_HM_MISSION = 1, PCHIE_HM_GET_KEY_A = 2, PCHIE_HM_OPEN_DOOR_A = 3, PCHIE_HM_GO_TO_EXIT = 4,
    PCHIE_HM_GO_TO_KEY_A = 5, PCHIE_HM_PICK_UP_KEY_A = 6, PCHIE_HM_GO_TO_DOOR_A = 7, PCHIE_HM_USE_KEY_A = 8,
    PCHIE_HM_METHOD_MISSION = 10, PCHIE_HM_METHOD_GET_KEY_A = 11, PCHIE_HM_METHOD_OPEN_DOOR_A = 12
};
enum { PCHIE_BUDGET_NODES = 1, PCHIE_BUDGET_TICKS = 2, PCHIE_BUDGET_TOKENS = 3 };
#define PCHIE_HM_LOGIT_MIX 0.05f
#define PCHIE_HM_MIX_CAP_FRAC 0.25f

typedef struct {
    pchie_htn_plan plan; /* points into the maze's domain: valid while the maze lives */
    int32_t *actions; size_t n_actions, cap_actions;
    int path_length, bfs_length;
    bool reached_exit, within_oracle, ok;
    char err[160];
    uint64_t h_world_fnv;
    uint8_t h_world_sha[32]; bool has_h_world_sha;
    size_t chain_length;
    pchie_ncm_list last_ncm;
    bool budget_exhausted;
    int max_nodes, ticks_used, exhaust_records;
    int mirror_allowed, mirror_refused;
    bool mirror_stalled;
    uint8_t mirror_log_sha[32]; bool has_mirror_log_sha;
    uint64_t mirror_log_fnv;
    int bfs_length_avoiding_pits;
    int tiptoe_checks, tiptoe_crossings, tiptoe_footing_ok, tiptoe_footing_fail;
    int loop_triggers;
    char **loop_log; size_t n_loop_log;
    pchie_stream_auth_result auth; /* tesla_* / attest_* fields */
    uint32_t neml_receipt_id;
    char neml_err[96];
    size_t neml_events;
    int neml_forks, neml_dead_ends;
    uint8_t neml_snapshot_sha[32]; bool has_neml_snapshot_sha;
    int neml_memory_nudges;
} pchie_maze_result;
void pchie_maze_result_init(pchie_maze_result *r);
void pchie_maze_result_free(pchie_maze_result *r);
void pchie_maze_result_reset(pchie_maze_result *r); /* MazeResult{} */

/* What Little Nemo sees from where he stands (rl::ResearchView). */
typedef struct {
    int x, y;
    bool have_key, key_here, door_near, at_exit;
    uint8_t open_mask, danger_mask, key_mask, door_mask, exit_mask; /* bit m: N, E, S, W */
} pchie_research_view;

struct pchie_headless_maze;
/* Opt-in reasoning layer (rl::MazeRl). engaged() false or hook NULL: the official search runs. */
typedef struct {
    bool (*engaged)(void *ctx);
    bool (*decide)(void *ctx, struct pchie_headless_maze *hm, pchie_pch_stack *stack, const pchie_maze *g,
                   uint32_t task_id, const int32_t *actions, size_t n_actions, const float *logits, size_t n_logits,
                   pchie_nemo_model *model, pchie_hash_chain *chain, int budget, uint64_t step_seed, int32_t *act,
                   char *err, size_t err_cap);
    void *ctx;
} pchie_maze_rl_hook;

typedef bool (*pchie_freeze_check)(void *ctx, uint32_t task_id, int step, int iter);
typedef void (*pchie_iter_done)(void *ctx, uint32_t task_id, int step, int iter);

typedef struct pchie_headless_maze {
    pchie_maze grid;
    uint64_t seed;
    pchie_htn_domain domain;
    int search_budget, step_budget, node_budget, tick_budget, token_budget, ticks_used;
    pchie_freeze_check freeze_check;
    pchie_iter_done iter_done;
    void *freeze_ctx;
    pchie_mirror_gate mirror_gate;
    pchie_mirror_log *mirror_log;
    int mirror_refusals;
    const pchie_maze_rl_hook *rl;
    bool tiptoe;
    int tiptoe_checks, tiptoe_crossings, tiptoe_footing_ok, tiptoe_footing_fail;
    pchie_loop_guard lg;
    pchie_stream_auth_flags stream_auth;
    bool neml_record, neml_record_unit;
    pchie_neml_tracker neml_trk;
    const pchie_neml_config *neml_cfg; /* borrowed; NULL = process_config() */
    const pchie_neml_snapshot *mem;
    uint64_t mem_key;
    int mem_nudges;
    bool oom;
} pchie_headless_maze;

/* HeadlessMaze(seed, w, h) / HeadlessMaze(MazeGrid): init_grid takes ownership of *grid (left empty). */
bool pchie_hm_init(pchie_headless_maze *hm, uint64_t seed, int width, int height);
bool pchie_hm_init_grid(pchie_headless_maze *hm, pchie_maze *grid);
void pchie_hm_free(pchie_headless_maze *hm);
bool pchie_hm_make_domain(pchie_htn_domain *d); /* d must be init'd */
static inline void pchie_hm_enable_mirror_sim(pchie_headless_maze *hm, pchie_mirror_log *log) {
    hm->mirror_log = log;
    pchie_mirror_gate_use_default_pit_trap(&hm->mirror_gate);
}
static inline void pchie_hm_enable_loop_guard(pchie_headless_maze *hm, bool on) { pchie_loop_guard_set_enabled(&hm->lg, on); }
static inline void pchie_hm_set_neml_record(pchie_headless_maze *hm, bool on) { hm->neml_record = on; }
static inline void pchie_hm_set_neml_record_unit(pchie_headless_maze *hm, bool on) { hm->neml_record_unit = on; }
static inline void pchie_hm_set_neml_config(pchie_headless_maze *hm, const pchie_neml_config *c) { hm->neml_cfg = c; }
static inline void pchie_hm_set_memory(pchie_headless_maze *hm, const pchie_neml_snapshot *s) { hm->mem = s; }
uint64_t pchie_hm_maze_key(const pchie_headless_maze *hm);
bool pchie_hm_pit_adjacent(const pchie_maze *g, int x, int y);

double pchie_hm_maze_value(const pchie_maze *g, uint32_t task_id);
bool pchie_hm_logit_mix_allowed(double mv, double best_mv);
float pchie_hm_mixed_prior_score(double mv, double best_mv, float logit, int n_same_mv, float mix_cap, float group_raw_lo,
                                 float group_raw_hi);
int32_t pchie_hm_pick_root_action(const pchie_puct_search *S, const pchie_maze *g, uint32_t task_id);
/* edges_from_actions (+ the memory prior when set): *out malloc'd, sorted by token. */
bool pchie_hm_official_edges(pchie_headless_maze *hm, const pchie_action *acts, size_t n, const pchie_maze *st,
                             uint32_t task_id, const float *logits, size_t n_logits, pchie_nemo_model *model, float temp,
                             uint64_t seed, pchie_puct_edge **out, size_t *n_out);
pchie_research_view pchie_hm_research_view(const pchie_maze *g);
bool pchie_hm_rl_goal(const pchie_maze *g, uint32_t task_id);
uint64_t pchie_hm_lg_key(const pchie_maze *g);
const char *pchie_hm_task_name(uint32_t id);

bool pchie_hm_run_unit(pchie_headless_maze *hm, const char *world_text, pchie_hash_chain *chain, pchie_maze_result *out);
bool pchie_hm_run(pchie_headless_maze *hm, pchie_nemo_model *model, const char *world_text, pchie_hash_chain *chain,
                  pchie_maze_result *out);
#endif
