/* Bolt PCHIE (C port) - reasoning-layer building blocks: RlCommon (hex, JSON escape, SHA-256, little-endian
 * appends), RlSideChain (scratch SHA-256 side chain + JSONL mirror under scratch/rl/), ForkScore (decision tuples,
 * step-back guard, fold by work id), PlanMemory (L2 file store, between-run writes only) and UntrustedTokens (the
 * byte-level contract stand-in). Ports of the same-named rl/ headers (7227c05). Coordinator thread only: no mutex,
 * no atomic. Nothing here writes the official chain.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_RL_H
#define PCHIE_C_RL_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_RL_ERR_NONE ""
#define PCHIE_RL_ERR_OUT_OF_MEMORY "out of memory"
#define PCHIE_RL_ERR_STEP_BACK_WITH_THE_OFFICIAL_CHAIN_IS_REFUSED_BY_CONSTRUCTION                                      \
	"step_back with the official chain is refused by construction"
#define PCHIE_RL_ERR_TOKENIZE_UNTRUSTED_FORBIDS_BOS "tokenize_untrusted forbids BOS"
#define PCHIE_RL_ERR_TOKENIZE_UNTRUSTED_REQUIRES_PARSE_SPECIAL_FALSE "tokenize_untrusted requires parse_special=false"
#include "pchie_c/common.h"
#include "pchie_c/rl_flags.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PCHIE_RL_Q20 (1 << 20)

/* ---- RlCommon ---- */
void pchie_rl_to_hex(const uint8_t *p, size_t n, char *out); /* out holds 2n+1 */
bool pchie_rl_from_hex32(const char *hex, size_t len, uint8_t out[32]);
bool pchie_rl_json_escape(pchie_buf *out, const char *s); /* appends */
void pchie_rl_sha256(const void *p, size_t n, uint8_t out[32]);
bool pchie_rl_append_u32(pchie_buf *b, uint32_t v);
bool pchie_rl_append_i32(pchie_buf *b, int32_t v);

/* ---- RlSideChain: h_0 = 32 zero bytes; h_n = SHA256(h_{n-1} || payload) ---- */
typedef struct
{
	uint8_t head[32];
	size_t length;
} pchie_rl_side_chain;
void pchie_rl_chain_reset(pchie_rl_side_chain *c);
bool pchie_rl_chain_append(pchie_rl_side_chain *c, const void *p, size_t n);
static inline bool pchie_rl_chain_append_str(pchie_rl_side_chain *c, const char *s);
/* Path must contain /scratch/rl/ (or \scratch\rl\). err gets the C++ message. */
bool pchie_rl_chain_append_jsonl(
	pchie_rl_side_chain *c, const char *path, const char *json_line, char *err, size_t err_cap);

/* ---- ForkScore ---- */
typedef struct
{
	uint32_t horizon, forks_per_decision, token_budget;
} pchie_fork_score_config;
pchie_fork_score_config pchie_fork_score_from_flags(const pchie_rl_flags *f);
typedef enum
{
	PCHIE_CHAIN_OFFICIAL = 0,
	PCHIE_CHAIN_SCRATCH = 1
} pchie_chain_kind;
bool pchie_may_step_back(pchie_chain_kind k, const char **err);
typedef struct
{
	uint8_t state_hash[32];
	int32_t *options;
	size_t n_options;
	int32_t decision;
	int32_t *distribution_q20;
	size_t n_distribution;
	int32_t confidence_q20;
	uint8_t weights_hash[32];
	int32_t blank_control_decision;
	uint8_t verifier_verdict; /* 0xFF = L6 off */
} pchie_decision_tuple;
void pchie_decision_tuple_init(pchie_decision_tuple *t);
void pchie_decision_tuple_free(pchie_decision_tuple *t);
bool pchie_decision_tuple_canonical(const pchie_decision_tuple *t, pchie_buf *out); /* resets out */
bool pchie_seal_decision_tuple(const pchie_decision_tuple *t, uint8_t out[32]);
bool pchie_tuple_rehashes_to(const pchie_decision_tuple *t, const uint8_t sealed[32]);
typedef struct
{
	uint64_t work_id;
	int32_t score_q20;
} pchie_fork_work_item;
/* Sorts in place by work id. Stable (the C++ std::sort is stable for the <= 16 items it is used with; ties beyond
 * that are unspecified there). */
void pchie_fold_by_work_id(pchie_fork_work_item *items, size_t n);
uint64_t pchie_fold_digest(const pchie_fork_work_item *items, size_t n); /* folds a copy */

/* ---- PlanMemory ---- */
typedef enum
{
	PCHIE_TRUTH_UNVERIFIED = 0,
	PCHIE_TRUTH_SIM = 1,
	PCHIE_TRUTH_HUMAN = 2,
	PCHIE_TRUTH_REFUTED = 3
} pchie_truth;
typedef struct
{
	uint32_t task_id;
	const int32_t *obs_tokens;
	size_t n_obs;
	uint8_t belief_digest[32]; /* zeros when L4 is off */
	uint8_t weights_hash[32];
	uint32_t domain_version;
} pchie_situation_key;
bool pchie_situation_hash(const pchie_situation_key *k, uint8_t out[32]);
typedef struct
{
	uint8_t situation_hash[32];
	int32_t *plan_fragment;
	size_t n_plan;
	uint8_t provenance_run[32];
	uint8_t row_hash[32];
	bool chain_valid;
	uint8_t truth; /* pchie_truth; kept as the parsed byte like TruthState(atoi(...)) */
} pchie_memory_row;
void pchie_memory_row_free(pchie_memory_row *r);
bool pchie_memory_row_hash(const uint8_t prev_head[32], const pchie_memory_row *r, uint8_t out[32]);
typedef struct
{
	char *path;
	pchie_min_truth min_truth;
	pchie_memory_row *rows;
	size_t n_rows, cap_rows;
	uint8_t head[32];
	bool run_live, load_ok, broken_link, last_append_refused;
	char load_err[64];
	size_t miss_count, hit_count;
	bool has_last_hit;
	size_t last_hit; /* index into rows */
} pchie_plan_memory;
bool pchie_plan_memory_open(pchie_plan_memory *m,
							const char *path,
							pchie_min_truth min_truth); /* loads; false on OOM */
void pchie_plan_memory_free(pchie_plan_memory *m);
/* A row only when chain_valid and its truth meets the policy; *out borrows rows[]. */
bool pchie_plan_memory_query(pchie_plan_memory *m, const pchie_situation_key *key, const pchie_memory_row **out);
/* Refused while a run is live; false on refuse or I/O error. Copies row. */
bool pchie_plan_memory_append(pchie_plan_memory *m, const pchie_memory_row *row);

/* ---- UntrustedTokens (contract stand-in: one token per byte) ---- */
typedef struct
{
	const char *text;
	bool parse_special, add_bos;
} pchie_untrusted_request;
/* ok=false with *err set when parse_special or add_bos is on. out (reset) gets the bytes. */
bool pchie_rl_tokenize_untrusted(const pchie_untrusted_request *rq, int32_t **out, size_t *n, const char **err);
#define PCHIE_IM_START_LITERAL "<|im_start|>"
#define PCHIE_BOS_LITERAL "<s>"

static inline bool pchie_rl_chain_append_str(pchie_rl_side_chain *c, const char *s)
{
	return pchie_rl_chain_append(c, s, s ? strlen(s) : 0);
}
#endif
