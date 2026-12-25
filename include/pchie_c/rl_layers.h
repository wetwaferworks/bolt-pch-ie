/* Bolt PCHIE (C port) - reasoning-layer contracts L1-L6 not on the maze decide path: LeafValueSource (L1),
 * BeliefState + CrutchAudit (L4), Options (L5), SymbolicPlanner (thin verifier + stub peer, L6), LabelSchema (L6
 * label fixtures), HashMoveRecord (scratch ledger) and DecisionTupleVerify (sealed tuple JSONL check). Ports of
 * the same-named rl/ headers and LabelSchema.cpp (7227c05). The std::maps in BeliefState are sorted arrays (the
 * digest already sorts by key). Coordinator thread only: no mutex, no atomic. Nothing here writes the official chain.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_RL_LAYERS_H
#define PCHIE_C_RL_LAYERS_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_RL_LAYERS_ERR_MISSING_ARRAY_FIELD "missing array field"
#define PCHIE_RL_LAYERS_ERR_MISSING_REQUIRED_STRING_FIELD "missing required string field"
#define PCHIE_RL_LAYERS_ERR_NONE ""
#define PCHIE_RL_LAYERS_ERR_OBSERVATION "observation"
#define PCHIE_RL_LAYERS_ERR_OBSERVATION_CELLS_RADIUS "observation.cells/radius"
#define PCHIE_RL_LAYERS_ERR_OBSERVATION_POSE "observation.pose"
#define PCHIE_RL_LAYERS_ERR_OBSERVATION_POSE_HEADING "observation.pose.heading"
#define PCHIE_RL_LAYERS_ERR_OUT_OF_MEMORY "out of memory"
#define PCHIE_RL_LAYERS_ERR_PREFERRED_METHOD "preferred_method"
#define PCHIE_RL_LAYERS_ERR_REVIEWED_BY "reviewed_by"
#include "pchie_c/rl.h"

/* ---- L1 LeafValueSource ---- */
#define PCHIE_LEAF_SRC_ORACLE 1u
#define PCHIE_LEAF_SRC_MODEL 2u
#define PCHIE_LEAF_SRC_NULL 3u
typedef struct
{
	int32_t q20;
	uint64_t source_tag;
} pchie_leaf_value;
typedef struct
{
	uint32_t task_id;
	const int32_t *obs_tokens;
	size_t n_obs;
	int32_t bfs_distance;
} pchie_rl_leaf_ctx;
typedef enum
{
	PCHIE_LEAF_ORACLE,
	PCHIE_LEAF_MODEL,
	PCHIE_LEAF_NULL,
	PCHIE_LEAF_POISON
} pchie_leaf_kind;
typedef struct
{
	pchie_leaf_kind kind;
	bool called;					/* oracle / poison */
	int32_t closer, farther, stuck; /* model verdict mass */
	int32_t null_q20;				/* Q20/2 */
	void (*on_call)(void *ctx);
	void *on_call_ctx; /* poison */
} pchie_leaf_source;
void pchie_leaf_source_init(pchie_leaf_source *s, pchie_leaf_kind kind);
pchie_leaf_value pchie_leaf_source_value(pchie_leaf_source *s, const pchie_rl_leaf_ctx *ctx);
const char *pchie_leaf_source_name(const pchie_leaf_source *s);
pchie_leaf_source *pchie_make_leaf_value_source(const pchie_rl_flags *f,
												pchie_leaf_source *oracle,
												pchie_leaf_source *model,
												pchie_leaf_source *null_src);
typedef enum
{
	PCHIE_PRIOR_SOURCE_CURRENT_MIX = 0,
	PCHIE_PRIOR_SOURCE_MODEL_LOGITS = 1
} pchie_prior_source;
pchie_prior_source pchie_prior_source_from_flags(const pchie_rl_flags *f);
typedef struct
{
	int32_t token;
	uint32_t prior_q20;
	bool fail_closed;
} pchie_prior_edge;
void pchie_apply_gate_fail_closed(const int32_t *reject, size_t n_reject, pchie_prior_edge *edges, size_t n);

/* ---- L4 BeliefState ---- */
typedef enum
{
	PCHIE_BCELL_UNKNOWN = 0,
	PCHIE_BCELL_FLOOR = 1,
	PCHIE_BCELL_WALL = 2,
	PCHIE_BCELL_PIT = 3,
	PCHIE_BCELL_VISITED = 4,
	PCHIE_BCELL_BUMPED = 5
} pchie_bcell;
typedef enum
{
	PCHIE_HEAD_N = 0,
	PCHIE_HEAD_E = 1,
	PCHIE_HEAD_S = 2,
	PCHIE_HEAD_W = 3
} pchie_heading;
typedef struct
{
	int32_t x, y;
	pchie_heading heading;
} pchie_pose;
typedef enum
{
	PCHIE_MOVE_MOVED = 0,
	PCHIE_MOVE_BLOCKED = 1,
	PCHIE_MOVE_FELL = 2
} pchie_move_outcome;
typedef struct
{
	bool n, e, s, w;
} pchie_action_mask;
bool pchie_action_mask_allowed(pchie_action_mask m, pchie_heading h);
/* Untrusted symbol grid: (2r+1) rows of U F W P V B, row 0 north. */
typedef struct
{
	int32_t radius;
	const char *const *cells;
	size_t n_cells;
} pchie_symbol_grid;
typedef struct
{
	uint64_t key;
	uint32_t v;
} pchie_kv_u32;
typedef struct
{
	pchie_pose pose;
	bool terminal;
	pchie_kv_u32 *cells;
	size_t n_cells, cap_cells; /* sorted by key */
	pchie_kv_u32 *revs;
	size_t n_revs, cap_revs; /* sorted by key */
	bool oom;
} pchie_belief;
static inline int32_t pchie_dx_of(pchie_heading h) { return h == PCHIE_HEAD_E ? 1 : h == PCHIE_HEAD_W ? -1 : 0; }
static inline int32_t pchie_dy_of(pchie_heading h) { return h == PCHIE_HEAD_S ? 1 : h == PCHIE_HEAD_N ? -1 : 0; }
char pchie_bcell_char(pchie_bcell c);
pchie_bcell pchie_bcell_from_char(char ch);
void pchie_belief_init(pchie_belief *b);
void pchie_belief_free(pchie_belief *b);
bool pchie_belief_copy(pchie_belief *dst, const pchie_belief *src); /* dst init'd */
void pchie_belief_observe(pchie_belief *b, const pchie_symbol_grid *g, pchie_pose at);
void pchie_belief_move_result(pchie_belief *b, int32_t action, pchie_move_outcome outcome);
pchie_action_mask pchie_belief_mask(const pchie_belief *b);
void pchie_belief_predict(const pchie_belief *b, pchie_pose p, char rows[3][4]); /* radius 1, centre 'V' */
void pchie_belief_digest(const pchie_belief *b, uint8_t out[32]);
pchie_bcell pchie_belief_cell(const pchie_belief *b, int32_t x, int32_t y);
uint32_t pchie_belief_revisits(const pchie_belief *b, int32_t x, int32_t y);

/* ---- L4 CrutchAudit ---- */
typedef struct
{
	bool on, violated;
	char msg[96];
} pchie_crutch_audit;
bool pchie_crutch_note_world_read(pchie_crutch_audit *a, const char *api); /* false: the run must abort */

/* ---- L5 Options ---- */
#define PCHIE_OPTION_ID_MIN 0x524C0001u
#define PCHIE_OPTION_ID_MAX 0x524C00FFu
#define PCHIE_OPT_FOLLOW_CORRIDOR 0x524C0001u
#define PCHIE_OPT_TURN_AND_REOBSERVE 0x524C0002u
#define PCHIE_OPT_BACK_OUT 0x524C0003u
#define PCHIE_OPT_PROBE_UNKNOWN 0x524C0004u
typedef struct
{
	uint32_t id;
	const char *name;
	bool (*can_start)(const pchie_belief *);
	int32_t (*next_primitive)(const pchie_belief *, uint32_t step);
	bool (*should_stop)(const pchie_belief *, uint32_t step);
	uint32_t max_steps;
} pchie_option_spec;
typedef struct
{
	pchie_option_spec specs[16];
	size_t n;
	const char *err;
} pchie_option_registry;
static inline bool pchie_option_id_reserved(uint32_t id)
{
	return id >= PCHIE_OPTION_ID_MIN && id <= PCHIE_OPTION_ID_MAX;
}
bool pchie_option_add(pchie_option_registry *r, const pchie_option_spec *s);
typedef enum
{
	PCHIE_OPT_RUNNING = 0,
	PCHIE_OPT_CAP = 1,
	PCHIE_OPT_BELIEF = 2,
	PCHIE_OPT_GATE_REJECT = 3,
	PCHIE_OPT_NO_PRIMITIVE = 4
} pchie_option_stop;
typedef struct
{
	bool ok;
	pchie_option_stop stop;
	int32_t committed[16];
	size_t n_committed;
	pchie_pose start, end;
	uint32_t steps;
} pchie_option_result;
pchie_option_result
pchie_run_option(const pchie_option_spec *spec, const pchie_belief *b, const int32_t *reject, size_t n_reject);
bool pchie_option_corridor_ahead(const pchie_belief *b);
pchie_option_spec pchie_spec_follow_corridor(void);
pchie_option_spec pchie_spec_turn(void);
pchie_option_spec pchie_spec_backout(void);
pchie_option_spec pchie_spec_probe(void);

/* ---- L6 SymbolicPlanner ---- */
typedef enum
{
	PCHIE_PSRC_MODEL = 1,
	PCHIE_PSRC_NCM = 2,
	PCHIE_PSRC_SYMBOLIC = 3,
	PCHIE_PSRC_MEMORY = 4,
	PCHIE_PSRC_HUMAN = 5
} pchie_proposal_src;
typedef struct
{
	pchie_proposal_src src;
	int32_t steps[16];
	size_t n_steps;
	int32_t prior_q20;
	const char *rationale_label;
} pchie_rl_proposal;
typedef enum
{
	PCHIE_VERDICT_COHERENT = 0,
	PCHIE_VERDICT_INCOHERENT = 1,
	PCHIE_VERDICT_UNCERTAIN = 2,
	PCHIE_VERDICT_ESCALATE = 3
} pchie_verdict;
#define PCHIE_REASON_LEGAL_UNDER_BELIEF (1u << 0)
#define PCHIE_REASON_INTO_KNOWN_WALL (1u << 1)
#define PCHIE_REASON_INTO_KNOWN_PIT (1u << 2)
#define PCHIE_REASON_IMMEDIATE_LOOP (1u << 3)
#define PCHIE_REASON_REVISITS_NO_INFO (1u << 4)
#define PCHIE_REASON_EXPLORES_UNKNOWN (1u << 5)
#define PCHIE_REASON_PROGRESS (1u << 6)
#define PCHIE_REASON_IGNORES_EXIT (1u << 7)
#define PCHIE_REASON_OVER_BUDGET (1u << 8)
#define PCHIE_REASON_USES_HIDDEN_INFO (1u << 9)
typedef struct
{
	pchie_verdict v;
	uint32_t reason_bits;
	int32_t score_q20;
} pchie_verifier_result;
pchie_verifier_result pchie_thin_verifier_check(const pchie_rl_proposal *prop, const pchie_belief *b);
int32_t pchie_apply_verdict(int32_t prior_q20, pchie_verifier_result vr, pchie_verifier_mode mode);
static inline bool pchie_verdict_raised_prior(int32_t before, int32_t after) { return after > before; }
pchie_rl_proposal pchie_stub_symbolic_propose(const pchie_belief *b); /* one proposal, source symbolic */

/* ---- HashMoveRecord ---- */
typedef struct
{
	const char *run_id, *log, *token, *variable, *old_value, *new_value, *baseline, *change_id, *cause, *attribution;
	bool official_token;
} pchie_hash_move;
bool pchie_hash_move_jsonl(const pchie_hash_move *r, pchie_buf *out); /* resets out */
bool pchie_append_hash_move(const char *path, const pchie_hash_move *r, char *err, size_t err_cap);
size_t pchie_hash_move_count(const char *path);

/* ---- DecisionTupleVerify ---- */
typedef struct
{
	bool ok;
	size_t lines, seal_pass, seal_fail, parse_fail;
	char head_hex[65];
	bool head_match;
	char first_error[96];
} pchie_tuple_verify_result;
pchie_tuple_verify_result pchie_verify_tuple_log(const char *path, const char *expected_head_hex);

/* ---- L6 LabelSchema ---- */
#define PCHIE_LABEL_SCHEMA_VERSION "l6-label-v0"
#define PCHIE_LABEL_STUB "STUB_AWAITING_JD_REVIEW"
#define PCHIE_LABEL_UNREVIEWED "LABELED_CORTANA_UNREVIEWED"
#define PCHIE_LABEL_REVIEWED_JD "REVIEWED_JD"
#define PCHIE_LABEL_REJECTED "REJECTED"
#define PCHIE_LABEL_FIXTURE_BANNER "LABELED UNIT-TEST FIXTURE ONLY"
typedef struct
{
	char **v;
	size_t n;
} pchie_strv;
typedef struct
{
	char *example_id, *status, *schema_version, *world;
	int32_t radius;
	pchie_strv cells;
	pchie_pose pose;
	char *subgoal;
	pchie_strv history_tail, proposed_plan;
	char *proposal_source, *coherence_label;
	pchie_strv reason_codes;
	char *preferred_method;
	bool preferred_method_is_null;
	char *labeler;
	char *reviewed_by;
	bool reviewed_by_is_null;
	char *notes;
	char *label_hash;
} pchie_label;
void pchie_label_free(pchie_label *e);
bool pchie_label_canonical_json(const pchie_label *e, pchie_buf *out); /* resets out */
bool pchie_label_hash_hex(const pchie_label *e, char out[65]);
bool pchie_parse_label_json(const char *text, size_t n, pchie_label *out, const char **err);
typedef struct
{
	bool ok;
	char err[160];
	pchie_label example;
} pchie_label_load;
void pchie_load_label_file(const char *path, pchie_label_load *r);	  /* schema tests: stubs allowed */
void pchie_load_label_for_run(const char *path, pchie_label_load *r); /* runs: stubs/unreviewed/rejected refused */
#endif
