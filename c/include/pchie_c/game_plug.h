/* Bolt PCHIE (C port) - one plug interface for many games (BALROG pattern), built-in plugs and the skill
 * checks. Port of include/pchie/harness/GamePlug.h, src/harness/{GamePlug,Plugs,SkillChecks}.cpp (7227c05).
 * Every game exposes the same reset/step surface with a text observation (plus an optional glyph picture
 * and his own senses), a fixed action list, integer rewards and a state digest. Grading stays outside the
 * agent: grade() reads the world after the episode and nothing from it is ever passed to act().
 * Scratch research only, off the official path. No threads of its own; game tasks and the skill suite run
 * through pchie_run_eval on a dispatcher (static ranges, slot per sample). No mutex.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_GAME_PLUG_H
#define PCHIE_C_GAME_PLUG_H
#include "pchie_c/harness.h"
#include "pchie_c/maze.h"
#include "pchie_c/research.h"

typedef struct {
    const char *name, *version, *family;
    bool stub;
    const char *const *actions;
    size_t n_actions;
    const char *instructions;
} pchie_plug_info; /* static strings */

typedef struct {
    pchie_buf text, glyphs; /* glyph rows joined with '\n' */
    int glyph_cols, glyph_rows;
    bool has_self;
    pchie_self_obs self;
    uint8_t open_mask;
} pchie_plug_obs;
void pchie_plug_obs_init(pchie_plug_obs *o);
void pchie_plug_obs_free(pchie_plug_obs *o);
bool pchie_plug_obs_copy(pchie_plug_obs *dst, const pchie_plug_obs *src);

typedef struct { pchie_plug_obs obs; int32_t reward; bool action_ok, done, success; } pchie_plug_step;
typedef struct { bool success; int32_t progress, target; char note[64]; } pchie_plug_grade;

typedef struct pchie_game pchie_game;
typedef struct {
    const pchie_plug_info *(*info)(const pchie_game *g);
    bool (*reset)(pchie_game *g, uint64_t seed, pchie_plug_obs *out); /* false on OOM */
    bool (*step)(pchie_game *g, int action, pchie_plug_step *out);    /* out->obs init'd by caller */
    void (*grade)(const pchie_game *g, pchie_plug_grade *out);
    bool (*state_digest)(const pchie_game *g, char out[65]);
    void (*destroy)(pchie_game *g);
} pchie_game_ops;
struct pchie_game { const pchie_game_ops *ops; };
void pchie_game_destroy(pchie_game *g);

typedef struct pchie_agent pchie_agent;
typedef struct {
    const char *(*name)(const pchie_agent *a);
    bool (*reset)(pchie_agent *a, const pchie_plug_info *info);
    int (*act)(pchie_agent *a, const pchie_plug_obs *obs, const char **why); /* index into info.actions */
    void (*outcome)(pchie_agent *a, int action, const pchie_plug_step *step); /* may be NULL */
    void (*destroy)(pchie_agent *a);
} pchie_agent_ops;
struct pchie_agent { const pchie_agent_ops *ops; };
void pchie_agent_destroy(pchie_agent *a);
typedef struct { pchie_agent *(*make)(void *ctx); void *ctx; } pchie_agent_factory;

#define PCHIE_N_PLUGS 4
extern const char *const pchie_plug_names[PCHIE_N_PLUGS];
/* lithokraft.maze.b1, lithokraft.maze.stagea, litholattice.testbed.stub, craftax_like.grid; NULL + err otherwise. */
pchie_game *pchie_make_plug(const char *name, pchie_buf *err);
pchie_game *pchie_make_maze_plug(bool stagea);
pchie_game *pchie_make_testbed_stub(void);
pchie_game *pchie_make_craftax_like(void);

typedef struct {
    bool done, success;
    uint32_t steps, failed_actions;
    int64_t reward;
    pchie_plug_grade grade;
    char actions_sha256[65], final_state[65];
    pchie_buf err;
} pchie_episode_result;
void pchie_episode_result_init(pchie_episode_result *r);
void pchie_episode_result_free(pchie_episode_result *r);
/* One episode; with a transcript every observation and action is recorded. False only on OOM. */
bool pchie_run_episode(pchie_game *game, pchie_agent *agent, uint64_t seed, uint32_t budget, pchie_transcript *tr,
                       pchie_episode_result *r);

pchie_agent *pchie_go_explore_agent(bool sense_open);
pchie_agent *pchie_cycle_agent(const char *const *names, size_t n); /* names borrowed */
pchie_agent *pchie_go_explore_agent_make(void *ctx);                 /* factory: ctx NULL = sense, else *(bool*)ctx */

extern const pchie_scorer pchie_scorer_game_progress;

/* game_task: one sample per seed ("PLUG#seed"), the solver plays one episode. Owns its strings. */
typedef struct {
    pchie_task task;
    char *name, *plug;
    pchie_sample *samples;
    char **ids;
    size_t n;
    pchie_agent_factory agent;
} pchie_game_task;
bool pchie_game_task_init(pchie_game_task *t, const char *plug, const uint64_t *seeds, size_t n, uint32_t step_budget,
                          pchie_agent_factory agent);
void pchie_game_task_free(pchie_game_task *t);

/* ---- skill checks: compass, glyph_count, grid_lookup (first word) and maze_rules (multiple choice) */
#define PCHIE_SKILL_TASKS 4
#define PCHIE_SKILL_SAMPLES 39
typedef struct {
    pchie_task tasks[PCHIE_SKILL_TASKS];
    pchie_sample samples[PCHIE_SKILL_SAMPLES];
    char ids[PCHIE_SKILL_SAMPLES][16], inputs[PCHIE_SKILL_SAMPLES][192], targets[PCHIE_SKILL_SAMPLES][16];
} pchie_skill_suite;
void pchie_skill_suite_init(pchie_skill_suite *s);

typedef struct { const char *task; int32_t mean_q16; uint32_t samples, errors; char digest[65]; } pchie_skill_line;
typedef struct {
    pchie_skill_line lines[PCHIE_SKILL_TASKS];
    size_t n_lines;
    char digest[65], side_head[65];
    bool ok;
    pchie_buf err;
} pchie_skill_report;
void pchie_skill_report_free(pchie_skill_report *r);
/* side_log_path NULL/"" = nothing written; else PATH.TASK.jsonl per task. */
void pchie_run_skill_suite(const pchie_generate *gen, const pchie_dispatcher *jobs, const char *side_log_path, const char *run_id,
                           pchie_skill_report *r);
typedef struct { const char *task; int32_t before_q16, after_q16; } pchie_skill_regression;
size_t pchie_skill_regressions(const pchie_skill_report *before, const pchie_skill_report *after, int32_t tolerance_q16,
                               pchie_skill_regression out[PCHIE_SKILL_TASKS]);
bool pchie_skill_report_text(const pchie_skill_report *r, pchie_buf *out); /* appends */
#endif
