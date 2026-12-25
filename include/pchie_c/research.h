/* Bolt PCHIE (C port) - the research layers, on Little Nemo's own experience only.
 * Port of include/pchie/research/{SelfObservation,ExperienceMap,GoExplore,StepScorer,Reflexion,FrozenDynamics,
 * TreeOfThoughts,ContextBudget,ResearchFlags}.h and their .cpp files (7227c05). Scratch research, never the
 * official chain. Integer-only scoring and fixed tie orders, so every run is identical on every machine.
 * The C++ std::map iteration order is kept with sorted key arrays (pchie_kmap): same keys, same order.
 * Tree of Thoughts scores on a dispatcher (static ranges, slot per job, join = phase boundary). No mutex.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_RESEARCH_H
#define PCHIE_C_RESEARCH_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_RESEARCH_ERR_BAD_FROZEN_DYNAMICS_ENTRY "bad frozen dynamics entry"
#define PCHIE_RESEARCH_ERR_BAD_FROZEN_DYNAMICS_HEADER "bad frozen dynamics header"
#define PCHIE_RESEARCH_ERR_BAD_FROZEN_DYNAMICS_VALUE "bad frozen dynamics value"
#define PCHIE_RESEARCH_ERR_BAD_FROZEN_DYNAMICS_VALUES "bad frozen dynamics values"
#define PCHIE_RESEARCH_ERR_FROZEN_DYNAMICS_DID_NOT_ROUND_TRIP "frozen dynamics did not round-trip"
#define PCHIE_RESEARCH_ERR_FROZEN_DYNAMICS_DO_NOT_MATCH_THEIR_PIN "frozen dynamics do not match their pin"
#define PCHIE_RESEARCH_ERR_OUT_OF_MEMORY "out of memory"
#define PCHIE_RESEARCH_ERR_TRUNCATED_FROZEN_DYNAMICS "truncated frozen dynamics"
#define PCHIE_RESEARCH_MIN_CAP 64
#include "pchie_c/common.h"
#include "pchie_c/dispatch.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- sorted map: (hi, lo) keys in ascending order, fixed-size values (std::map stand-in) */
typedef struct
{
	uint64_t hi, lo;
} pchie_k2;
typedef struct
{
	pchie_k2 *keys;
	uint8_t *vals;
	size_t n, cap, vsize;
	bool oom;
} pchie_kmap;
void pchie_kmap_init(pchie_kmap *m, size_t vsize);
void pchie_kmap_free(pchie_kmap *m);
size_t pchie_kmap_lower(const pchie_kmap *m, uint64_t hi, uint64_t lo);	  /* first index with key >= (hi, lo) */
ptrdiff_t pchie_kmap_find(const pchie_kmap *m, uint64_t hi, uint64_t lo); /* -1 when absent */
/* Index of (hi, lo), inserting a zeroed value when absent (*created set); -1 on OOM (m->oom set). Indices of
 * later keys shift by one on insert, so re-find after any insert. */
ptrdiff_t pchie_kmap_upsert(pchie_kmap *m, uint64_t hi, uint64_t lo, bool *created);
static inline void *pchie_kmap_val(const pchie_kmap *m, size_t i) { return m->vals + i * m->vsize; }

/* ---- SelfObservation */
enum
{
	PCHIE_NORTH = 0,
	PCHIE_EAST = 1,
	PCHIE_SOUTH = 2,
	PCHIE_WEST = 3,
	PCHIE_MOVES = 4
};
enum
{
	PCHIE_PICKUP = 4,
	PCHIE_USE = 5,
	PCHIE_ACTS = 6
};
static inline int pchie_move_dx(int m) { return m == PCHIE_EAST ? 1 : (m == PCHIE_WEST ? -1 : 0); }
static inline int pchie_move_dy(int m) { return m == PCHIE_SOUTH ? 1 : (m == PCHIE_NORTH ? -1 : 0); }
static inline int pchie_reverse_move(int m) { return (m + 2) & 3; }

typedef struct
{
	int32_t x, y;	 /* odometry, start = (0, 0) */
	uint8_t heading; /* last move he made */
	bool have_key, key_here, door_near, at_exit;
	uint8_t danger_mask; /* bit m: a pit one step in move m */
	uint16_t view_bucket;
} pchie_self_obs;
static inline pchie_self_obs pchie_self_obs_zero(void)
{
	pchie_self_obs o = {0, 0, PCHIE_NORTH, false, false, false, false, 0, 0};
	return o;
}
static inline uint64_t pchie_cell_key(const pchie_self_obs *o, bool use_heading)
{
	const uint64_t ux = (uint64_t)((uint32_t)(o->x + 32768) & 0xFFFF);
	const uint64_t uy = (uint64_t)((uint32_t)(o->y + 32768) & 0xFFFF);
	const uint64_t h = use_heading ? (uint64_t)(o->heading & 3) : 0;
	return (ux << 48) | (uy << 32) | (h << 30) | ((uint64_t)o->have_key << 29) | (uint64_t)o->view_bucket;
}
static inline uint64_t pchie_place_key(int32_t x, int32_t y)
{
	return ((uint64_t)((uint32_t)(x + 32768) & 0xFFFF) << 16) | (uint64_t)((uint32_t)(y + 32768) & 0xFFFF);
}

/* ---- ExperienceMap */
typedef enum
{
	PCHIE_EDGE_UNKNOWN = 0,
	PCHIE_EDGE_OPEN = 1,
	PCHIE_EDGE_BLOCKED = 2
} pchie_edge;
typedef struct
{
	int32_t x, y;
	uint32_t visits;
	uint8_t edge[PCHIE_MOVES];
	uint32_t tries[PCHIE_MOVES];
	bool saw_key, saw_door, saw_exit;
} pchie_place;
typedef struct
{
	pchie_kmap places;
} pchie_expmap; /* key (place_key, 0) -> pchie_place */
void pchie_expmap_init(pchie_expmap *m);
void pchie_expmap_free(pchie_expmap *m);
bool pchie_expmap_ok(const pchie_expmap *m); /* false after an allocation failure */
void pchie_expmap_stand(pchie_expmap *m, const pchie_self_obs *o);
void pchie_expmap_sense(pchie_expmap *m, int32_t x, int32_t y, uint8_t open_mask);
void pchie_expmap_tried(pchie_expmap *m, int32_t x, int32_t y, int move, bool moved);
void pchie_expmap_forget_blocks(pchie_expmap *m, int32_t x, int32_t y);
void pchie_expmap_forget_door_blocks(pchie_expmap *m);
const pchie_place *pchie_expmap_find(const pchie_expmap *m, int32_t x, int32_t y); /* valid until the next insert */
pchie_edge pchie_expmap_edge(const pchie_expmap *m, int32_t x, int32_t y, int move);
static inline size_t pchie_expmap_places(const pchie_expmap *m) { return m->places.n; }
/* Shortest path over Open edges (compass order on ties) into out (cap >= places). *ok false when unreachable.
 * Returns the length. */
size_t
pchie_expmap_path(const pchie_expmap *m, int32_t fx, int32_t fy, int32_t tx, int32_t ty, uint8_t **out, bool *ok);
bool pchie_expmap_nearest_frontier(const pchie_expmap *m, int32_t fx, int32_t fy, int32_t *tx, int32_t *ty);
bool pchie_expmap_canonical(const pchie_expmap *m, pchie_buf *out); /* appends */

/* ---- GoExplore */
typedef struct
{
	uint32_t explore_steps;
	bool use_heading;
} pchie_goexplore_cfg;
static inline pchie_goexplore_cfg pchie_goexplore_cfg_default(void)
{
	pchie_goexplore_cfg c = {8, false};
	return c;
}
typedef struct
{
	int32_t x, y;
	bool have_key;
	uint32_t visits, chosen, first_step;
} pchie_archive_cell;
typedef struct
{
	bool use_heading;
	pchie_kmap cells;
} pchie_go_archive; /* key (cell_key, 0) */
typedef enum
{
	PCHIE_GO_EXPLORE = 0,
	PCHIE_GO_RETURN = 1
} pchie_go_phase;
typedef struct
{
	pchie_goexplore_cfg cfg;
	pchie_expmap map;
	pchie_go_archive archive;
	pchie_go_phase phase;
	uint8_t *path;
	size_t path_head, path_len, path_cap; /* deque */
	uint32_t budget, step, returns, failed_returns;
	pchie_self_obs last;
	int last_choice;
	pchie_kmap used_at; /* key (place_key, 0), 1-byte value */
} pchie_goexplore;
void pchie_goexplore_init(pchie_goexplore *p, pchie_goexplore_cfg cfg);
void pchie_goexplore_free(pchie_goexplore *p);
bool pchie_goexplore_ok(const pchie_goexplore *p);
int pchie_goexplore_decide(pchie_goexplore *p, const pchie_self_obs *o); /* move/kPickup/kUse, -1 at the exit */
void pchie_goexplore_outcome(pchie_goexplore *p, int action, bool succeeded);
static inline void pchie_goexplore_sense(pchie_goexplore *p, const pchie_self_obs *o, uint8_t open_mask)
{
	pchie_expmap_sense(&p->map, o->x, o->y, open_mask);
}
bool pchie_goexplore_digest(const pchie_goexplore *p, char out[65]); /* SHA-256 over archive + "\n" + map */
bool pchie_go_archive_canonical(const pchie_go_archive *a, pchie_buf *out);

/* ---- StepScorer (Q20) */
#define PCHIE_Q20 (1 << 20)
enum
{
	PCHIE_FEAT_UNTRIED = 0,
	PCHIE_FEAT_OPEN,
	PCHIE_FEAT_BLOCKED,
	PCHIE_FEAT_DANGER,
	PCHIE_FEAT_REVERSE,
	PCHIE_FEAT_NEW_PLACE,
	PCHIE_FEAT_CROWDED,
	PCHIE_FEAT_TOWARD_GOAL,
	PCHIE_FEAT_AWAY_FROM_GOAL,
	PCHIE_FEATURES
};
typedef struct
{
	int32_t v[PCHIE_FEATURES];
} pchie_step_features;
typedef struct
{
	int32_t bias;
	int32_t w[PCHIE_FEATURES];
} pchie_step_weights;
const char *pchie_feature_name(int f);
pchie_step_features pchie_step_features_of(const pchie_expmap *m, const pchie_self_obs *o, int move, int goal_delta);
int32_t pchie_weighted_score(const pchie_step_weights *w, const pchie_step_features *f);
pchie_step_weights pchie_rule_step_weights(void);
bool pchie_step_table_text(const pchie_step_weights *w, pchie_buf *out); /* appends */
void pchie_rule_step_sha256(char out[65]);
typedef struct
{
	pchie_step_weights w;
	bool loaded;
	char sha[65];
	const char *err;
} pchie_frozen_step_scorer;
void pchie_frozen_step_scorer_load(pchie_frozen_step_scorer *s, const char *text, size_t n, const char *pinned_sha);
static inline int32_t pchie_frozen_step_score(const pchie_frozen_step_scorer *s, const pchie_step_features *f)
{
	return s->loaded ? pchie_weighted_score(&s->w, f) : 0;
}
int32_t pchie_enforce_prior_q20(int32_t prior_q20, int32_t score_q20);

/* ---- Reflexion */
typedef struct
{
	int32_t x, y;
	int action;
	bool succeeded, fell;
} pchie_step_record;
typedef struct
{
	const char *run_id;
	pchie_step_record *steps;
	size_t n, cap;
	bool reached_exit;
	uint32_t step_budget;
} pchie_run_trace;
bool pchie_run_trace_push(pchie_run_trace *t, pchie_step_record r);
void pchie_run_trace_free(pchie_run_trace *t);
typedef enum
{
	PCHIE_LESSON_PIT = 0,
	PCHIE_LESSON_BUMP,
	PCHIE_LESSON_LOOP,
	PCHIE_LESSON_DOOR_STALL,
	PCHIE_LESSON_TIMEOUT
} pchie_lesson_kind;
typedef struct
{
	pchie_lesson_kind kind;
	int32_t x, y;
	int move;
	uint32_t count, first_step;
	char *text;
} pchie_lesson;
typedef struct
{
	pchie_lesson *v;
	size_t n;
} pchie_lessons;
bool pchie_reflect(const pchie_run_trace *t, pchie_lessons *out); /* sorted by kind, first step, place, move */
void pchie_lessons_free(pchie_lessons *l);
const char *pchie_lesson_kind_name(pchie_lesson_kind k);
bool pchie_lesson_prompt_block(const pchie_lessons *l, size_t max_chars, pchie_buf *out);
/* Lesson ledger: JSONL side chain at path. err: static text or written into errbuf. */
bool pchie_lesson_ledger_append(const char *path, const char *run_id, const pchie_lessons *l, pchie_buf *err);
bool pchie_lesson_ledger_verify(const char *path, char head[65], size_t *lines, pchie_buf *err);

/* ---- FrozenDynamics */
typedef struct
{
	uint64_t state;
	uint8_t action;
	uint64_t next;
	int32_t reward_q20;
} pchie_transition;
typedef struct
{
	uint64_t next;
	uint32_t count;
	int32_t reward_q20;
} pchie_dyn_entry;
typedef struct
{
	uint32_t depth, actions;
	int32_t untried_value_q20, step_cost_q20, discount_num, discount_den;
} pchie_lookahead_cfg;
static inline pchie_lookahead_cfg pchie_lookahead_cfg_default(void)
{
	pchie_lookahead_cfg c = {3, 6, 1 << 18, 1 << 8, 63, 64};
	return c;
}
typedef struct
{
	int action;
	int64_t value_q20;
	uint64_t nodes;
} pchie_lookahead_choice;
typedef struct
{
	pchie_kmap seen;
} pchie_dyn_trainer; /* (state, action) -> tally */
typedef struct
{
	pchie_kmap table, values;
	uint32_t value_sweeps;
	char sha[65];
} pchie_frozen_dyn;
void pchie_dyn_trainer_init(pchie_dyn_trainer *t);
void pchie_dyn_trainer_free(pchie_dyn_trainer *t);
bool pchie_dyn_trainer_add(pchie_dyn_trainer *t, const pchie_transition *tr);
static inline size_t pchie_dyn_trainer_size(const pchie_dyn_trainer *t) { return t->seen.n; }
bool pchie_dyn_freeze(const pchie_dyn_trainer *t, const pchie_lookahead_cfg *value_cfg, pchie_frozen_dyn *out);
void pchie_frozen_dyn_init(pchie_frozen_dyn *f);
void pchie_frozen_dyn_free(pchie_frozen_dyn *f);
bool pchie_frozen_dyn_predict(const pchie_frozen_dyn *f, uint64_t state, uint8_t action, pchie_dyn_entry *out);
pchie_lookahead_choice
pchie_frozen_dyn_best_action(const pchie_frozen_dyn *f, uint64_t state, const pchie_lookahead_cfg *cfg);
bool pchie_frozen_dyn_knows(const pchie_frozen_dyn *f, uint64_t state);
bool pchie_frozen_dyn_canonical(const pchie_frozen_dyn *f, pchie_buf *out);
static inline size_t pchie_frozen_dyn_size(const pchie_frozen_dyn *f) { return f->table.n; }
bool pchie_frozen_dyn_from_canonical(
	const char *text, size_t n, const char *pin, pchie_frozen_dyn *out, const char **err);

/* ---- Tree of Thoughts */
typedef struct
{
	uint32_t id, parent, depth;
	char *text;
	uint8_t *moves;
	size_t n_moves;
	int32_t score_q20;
} pchie_thought;
typedef struct
{
	pchie_thought *v;
	size_t n, cap;
} pchie_thoughts;
bool pchie_thought_copy(pchie_thought *dst, const pchie_thought *src); /* dst uninitialised */
void pchie_thought_free(pchie_thought *t);
bool pchie_thoughts_push(pchie_thoughts *l, pchie_thought *t); /* takes ownership (t zeroed) */
void pchie_thoughts_free(pchie_thoughts *l);
typedef struct
{
	uint32_t breadth, depth, beam;
} pchie_tot_cfg;
/* propose appends children of parent to out; evaluate must be pure (it may run on several threads). */
typedef bool (*pchie_tot_propose_fn)(void *ctx, const pchie_thought *parent, uint32_t breadth, pchie_thoughts *out);
typedef int32_t (*pchie_tot_evaluate_fn)(void *ctx, const pchie_thought *t);
typedef struct
{
	pchie_thought best;
	pchie_thoughts evaluated;
	uint32_t levels;
	char digest[65];
} pchie_tot_result;
bool pchie_tot_run(const pchie_tot_cfg *cfg,
				   const pchie_thought *root,
				   pchie_tot_propose_fn propose,
				   void *pctx,
				   pchie_tot_evaluate_fn evaluate,
				   void *ectx,
				   const pchie_dispatcher *jobs,
				   pchie_tot_result *res);
void pchie_tot_result_free(pchie_tot_result *r);

/* ---- ContextBudget */
typedef struct
{
	const char *name;
	int cols, rows;
} pchie_view_slot;
typedef struct
{
	uint32_t ctx;
	pchie_view_slot views[3];
	size_t n_views;
	int view_tokens, instruction_tokens, answer_tokens, total_tokens;
	bool fits;
} pchie_context_plan;
int pchie_ascii_view_tokens(int cols, int rows);
pchie_context_plan
pchie_context_plan_for(uint32_t ctx, int instruction_tokens, int answer_tokens); /* C++ defaults 160, 48 */
bool pchie_context_describe(const pchie_context_plan *p, pchie_buf *out);

/* ---- ResearchFlags (strings borrowed from the parsed arguments) */
typedef enum
{
	PCHIE_SCORER_RECORD = 0,
	PCHIE_SCORER_ENFORCE = 1
} pchie_scorer_mode;
typedef struct
{
	bool go_explore, smt;
	const char *smt_binary, *smt_sha, *smt_lib, *smt_lib_sha; /* "" = unset */
	bool step_scorer;
	pchie_scorer_mode step_scorer_mode;
	bool tree_of_thoughts;
	uint32_t tot_breadth, tot_depth;
	bool reflexion, lookahead;
	uint32_t lookahead_depth;
	const char *dynamics, *dynamics_sha, *log, *lessons;
	uint32_t ctx;
} pchie_research_flags;
#define PCHIE_LESSON_INJECTION_ALLOWED 0
pchie_research_flags pchie_research_defaults(void);
bool pchie_research_any_on(const pchie_research_flags *f);
bool pchie_research_identity_line(const pchie_research_flags *f, pchie_buf *out);
bool pchie_research_runner_clean(const pchie_research_flags *f);
typedef struct
{
	pchie_research_flags flags;
	bool ok;
	char err[512];
} pchie_research_parse_result;
pchie_research_parse_result pchie_research_parse_args(const char *const *args, size_t n);
#endif
