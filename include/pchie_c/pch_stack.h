/* Bolt PCHIE (C port) - PchStack: one coordinator-driven pass wiring the HTN planner, the NCM candidate
 * generator, MctsSearch, the CPU leaf path (PchGate + LogProbLeafEvaluator) and the DualPool step-back.
 * Ports PchStack.h, PchCpuLeafPath.h, DualPoolForkSnapshotStore.h, MctsDualPoolStepBack.h,
 * PuctTreeCheckpoint.h and MctsJoinedStepBack.h. Serial and deterministic: no locks, no atomics (the gate's
 * diagnostic counters are the only atomics and are never hashed). The model is the one IModel implementation,
 * pchie_nemo_model; a ModelBranch is a pchie_g4_branch. */
#ifndef PCHIE_C_PCH_STACK_H
#define PCHIE_C_PCH_STACK_H
/* Most steps the fallback plan proposes when the primary planning attempt finds none. */
#define PCHIE_PCH_FALLBACK_STEPS 4
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_PCH_STACK_ERR_CHECKPOINT_KV_MISSING "checkpoint KV missing"
#define PCHIE_PCH_STACK_ERR_CHECKPOINT_TREE_DIGEST_MISMATCH_REFUSED_BEFORE_RESTORE                                     \
	"checkpoint tree digest mismatch (refused before restore)"
#define PCHIE_PCH_STACK_ERR_CONFIG "config"
#define PCHIE_PCH_STACK_ERR_EMPTY_TREE "empty tree"
#define PCHIE_PCH_STACK_ERR_FORK_FAILED "fork failed"
#define PCHIE_PCH_STACK_ERR_FORWARD_FAILED "forward failed"
#define PCHIE_PCH_STACK_ERR_KV_ROLLBACK "kv rollback"
#define PCHIE_PCH_STACK_ERR_NONE ""
#define PCHIE_PCH_STACK_ERR_NO_ROOT_LOGITS "no root logits"
#define PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY "out of memory"
#define PCHIE_PCH_STACK_ERR_TASK_ID_MISMATCH "task id mismatch"
#define PCHIE_PCH_STACK_ERR_UNKNOWN_CHECKPOINT "unknown checkpoint"
#define PCHIE_PCH_STACK_ERR_VIRTUAL_LOSS_IN_FLIGHT_NOT_A_PHASE_BOUNDARY "virtual loss in flight (not a phase boundary)"
#include "pchie_c/gate.h"
#include "pchie_c/htn.h"
#include "pchie_c/mcts.h"
#include "pchie_c/ncm.h"
#include "pchie_c/nemo_model.h"
#include "pchie_c/rl_flags.h"

/* ---- PchCpuLeafPath ---- */
typedef struct
{
	double alpha, beta;
	pchie_reject_gate gate;
	pchie_leaf_context last;
} pchie_cpu_leaf;
bool pchie_cpu_leaf_init(pchie_cpu_leaf *l); /* 0.7, 0.0, PchGate() */
bool pchie_cpu_leaf_init_ids(pchie_cpu_leaf *l, double alpha, double beta, const int32_t *reject, size_t n);
void pchie_cpu_leaf_free(pchie_cpu_leaf *l);
double pchie_cpu_leaf_evaluate(pchie_cpu_leaf *l,
							   pchie_proposal_tokens proposal,
							   const float *logits,
							   size_t n_logits,
							   uint32_t depth,
							   double sum_log_prob,
							   const float *hidden,
							   size_t hidden_n,
							   bool terminal);

/* ---- DualPoolForkSnapshotStore / MctsDualPoolStepBack ---- */
typedef struct
{
	uint32_t node_id;
	pchie_g4_branch branch;
	uint8_t head[32];
	size_t head_len, chain_length;
	bool valid;
} pchie_dualpool_snap;
typedef struct
{
	pchie_kv_pool *swa, *glob;
	pchie_dualpool_snap *snaps;
	size_t n, cap;
} pchie_dualpool_store;
void pchie_dualpool_init(pchie_dualpool_store *s, pchie_kv_pool *swa, pchie_kv_pool *glob);
void pchie_dualpool_free(pchie_dualpool_store *s); /* releases every snapshot */
bool pchie_dualpool_snapshot(pchie_dualpool_store *s,
							 uint32_t node_id,
							 const pchie_g4_branch *b,
							 const uint8_t *head,
							 size_t head_len,
							 size_t chain_length);
bool pchie_dualpool_rollback(pchie_dualpool_store *s,
							 uint32_t node_id,
							 pchie_g4_branch *out,
							 uint8_t head_out[32],
							 size_t *head_len,
							 size_t *chain_length);
void pchie_dualpool_invalidate(pchie_dualpool_store *s, uint32_t node_id);
void pchie_dualpool_invalidate_from(pchie_dualpool_store *s, uint32_t first);
size_t pchie_dualpool_valid_count(const pchie_dualpool_store *s);
const pchie_dualpool_snap *pchie_dualpool_find(const pchie_dualpool_store *s, uint32_t node_id);
/* MctsDualPoolStepBack: the chain head travels with the KV; a ratcheted chain re-roots at the fork point. */
bool pchie_dualpool_stepback_snapshot(pchie_dualpool_store *s,
									  uint32_t node_id,
									  const pchie_g4_branch *b,
									  const pchie_hash_chain *chain);
bool pchie_dualpool_stepback_rollback(pchie_dualpool_store *s,
									  uint32_t node_id,
									  pchie_g4_branch *out,
									  pchie_hash_chain *chain);

/* ---- PuctTreeCheckpoint / MctsJoinedStepBack ---- */
typedef struct
{
	bool valid;
	uint32_t task_id;
	pchie_puct_node *nodes; /* deep copy */
	size_t n_nodes;
	uint64_t digest;
} pchie_puct_checkpoint;
typedef struct
{
	pchie_dualpool_store node_kv; /* per PUCT node id */
	pchie_dualpool_store ckpt_kv; /* per checkpoint label */
	pchie_puct_checkpoint *ckpts;
	size_t n_ckpts;
	size_t step_backs;
} pchie_joined_stepback;
void pchie_joined_init(pchie_joined_stepback *j, pchie_kv_pool *swa, pchie_kv_pool *glob);
void pchie_joined_free(pchie_joined_stepback *j);
bool pchie_joined_kv_snapshot(pchie_joined_stepback *j,
							  uint32_t node_id,
							  const pchie_g4_branch *b,
							  const pchie_hash_chain *kv_chain);
bool pchie_joined_kv_reposition(pchie_joined_stepback *j,
								uint32_t node_id,
								pchie_g4_branch *out,
								pchie_hash_chain *kv_chain);
bool pchie_joined_checkpoint(pchie_joined_stepback *j,
							 uint32_t label,
							 const pchie_mcts *s,
							 const pchie_g4_branch *b,
							 const pchie_hash_chain *kv_chain,
							 const char **err);
bool pchie_joined_step_back(pchie_joined_stepback *j,
							uint32_t label,
							pchie_mcts *s,
							pchie_g4_branch *out,
							pchie_hash_chain *kv_chain,
							const char **err);
void pchie_joined_drop_checkpoint(pchie_joined_stepback *j, uint32_t label);
bool pchie_joined_has_checkpoint(const pchie_joined_stepback *j, uint32_t label);
/* Deep copies of PUCT node tables (shared with the maze driver). */
bool pchie_puct_nodes_copy(const pchie_puct_node *src, size_t n, pchie_puct_node **out);
void pchie_puct_nodes_free(pchie_puct_node *nodes, size_t n);

/* ---- PchStack ---- */
typedef struct
{
	pchie_htn_plan plan;
	int32_t *committed;
	size_t n_committed, cap_committed;
	uint64_t puct_digest;
	size_t chain_length;
	bool ok;
	bool fallback; /* the plan came from the bounded fallback, not the primary planner */
	char err[192];
	uint64_t gate_rejects;
	bool last_gate_pass;
	double last_value;
	pchie_ncm_list last_ncm;
	uint32_t last_task_id;
	size_t span_expansions, concept_tasks, span_stop_dropped, step_backs;
} pchie_pch_result;
void pchie_pch_result_init(pchie_pch_result *r);
void pchie_pch_result_free(pchie_pch_result *r);
void pchie_pch_result_reset(pchie_pch_result *r); /* PchStackResult{} */

typedef bool (*pchie_pch_discard_hook)(void *ctx, uint32_t task_id, int iteration);
typedef struct
{
	pchie_htn_planner planner;
	pchie_ncm_gen ncm;
	pchie_mcts search;
	pchie_cpu_leaf leaf;
	int budget, prior_k;
	uint64_t root_seed;
	bool span_mode, use_plan_state;
	pchie_htn_state plan_state;
	pchie_ncm_list root_spans;
	const pchie_ncm_binder *binder;
	pchie_ncm_trie trie;
	pchie_pch_discard_hook discard_hook;
	void *discard_ctx;
	pchie_rl_flags rl_flags;
} pchie_pch_stack;
/* leaf NULL: PchCpuLeafPath() defaults. The stack takes ownership of *leaf (do not free it yourself). */
bool pchie_pch_stack_init(pchie_pch_stack *s, pchie_cpu_leaf *leaf);
void pchie_pch_stack_free(pchie_pch_stack *s);
static inline void pchie_pch_set_goal(pchie_pch_stack *s, uint32_t g) { pchie_htn_planner_set_goal(&s->planner, g); }
bool pchie_pch_set_plan_state(pchie_pch_stack *s, const pchie_htn_state *start);
void pchie_pch_clear_plan_state(pchie_pch_stack *s);
bool pchie_pch_set_root_spans(pchie_pch_stack *s, const pchie_ncm_concept *v, size_t n);
bool pchie_pch_rl_idle(const pchie_pch_stack *s);
/* Full pass. The caller has already forwarded prompt on root (root is not mutated or released). */
bool pchie_pch_run(pchie_pch_stack *s,
				   pchie_nemo_model *m,
				   const pchie_g4_branch *root,
				   const int32_t *prompt,
				   size_t n_prompt,
				   const float *root_logits,
				   size_t n_logits,
				   const float *root_hidden,
				   size_t n_hidden,
				   const pchie_htn_domain *domain,
				   const char *world_text,
				   pchie_hash_chain *chain,
				   pchie_pch_result *out);
/* Labeled unit-test fixture only: no model, no DualPool, synthetic logits. */
bool pchie_pch_run_unit_fixture(pchie_pch_stack *s,
								const pchie_htn_domain *domain,
								const char *world_text,
								const float *root_logits,
								size_t n_logits,
								const int32_t *prompt,
								size_t n_prompt,
								pchie_hash_chain *chain,
								pchie_pch_result *out);

/* NcmSpanProposer: top `branches` root tokens (logit desc, ties lowest id), each extended greedily up to span_len
 * tokens (stops after a turn-boundary token). Score = root logit + sum ln P(continuation). Every fork released. */
bool pchie_ncm_span_propose(pchie_nemo_model *m,
							const pchie_g4_branch *root,
							const float *root_logits,
							size_t n,
							int branches,
							int span_len,
							uint32_t id_base,
							pchie_ncm_list *out,
							const char **err);
#endif
