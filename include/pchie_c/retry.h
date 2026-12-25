/* Bolt PCHIE (C port) - failed-actuation retry pieces: UntrustedText (a plain const char* here: untrusted text is
 * only ever tokenized with tokenize_untrusted), FailureTrace, IdenticalRetryStop, WorldTabu and
 * TraceL1RetryHarness. Ports of the same-named headers (7227c05). Serial, deterministic: no mutex, atomic or thread.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_RETRY_H
#define PCHIE_C_RETRY_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_RETRY_ERR_EMPTY_PROMPT "empty prompt"
#define PCHIE_RETRY_ERR_FORK_FAILED "fork failed"
#define PCHIE_RETRY_ERR_NONE ""
#define PCHIE_RETRY_ERR_NO_LOGITS "no logits"
#define PCHIE_RETRY_ERR_TRACE_WITHOUT_A_PRIMED_FRAME "trace without a primed frame"
#include "pchie_c/trace.h"

/* FailureTrace: trusted frames (literals, tokenize_no_bos) around untrusted fields (tokenize_untrusted). */
typedef struct
{
	pchie_ids *blocks;
	size_t n, cap;
} pchie_failure_trace;
void pchie_ftrace_init(pchie_failure_trace *t);
void pchie_ftrace_free(pchie_failure_trace *t);
void pchie_ftrace_clear(pchie_failure_trace *t);
bool pchie_ftrace_add_failure(pchie_failure_trace *t,
							  const pchie_nemo_model *m,
							  int attempt_no,
							  const char *proposed,
							  const char *reason,
							  int observed,
							  bool world_changed);
/* Newest whole records that fit in budget tokens, chronological. out is reset. */
bool pchie_ftrace_ids(const pchie_failure_trace *t, size_t budget, pchie_ids *out);
size_t pchie_ftrace_blocks_fitting(const pchie_failure_trace *t, size_t budget);
static inline size_t pchie_ftrace_blocks(const pchie_failure_trace *t) { return t->n; }

/* IdenticalRetryStop: limit 0 = off (default); limits 1 and < 0 are rejected. Keys are copied. */
typedef struct
{
	int limit;
	char *last;
	int run;
	bool have;
} pchie_identical_retry_stop;
void pchie_irs_init(pchie_identical_retry_stop *s);
void pchie_irs_free(pchie_identical_retry_stop *s);
bool pchie_irs_set_limit(pchie_identical_retry_stop *s, int n);
void pchie_irs_reset(pchie_identical_retry_stop *s);
static inline bool pchie_irs_enabled(const pchie_identical_retry_stop *s) { return s->limit >= 2; }
bool pchie_irs_observe(pchie_identical_retry_stop *s, const char *key);

/* WorldTabu: (world signature, site, proposal name). Names are copied. */
typedef struct
{
	uint64_t world;
	int site;
	char *name;
} pchie_tabu_entry;
typedef struct
{
	pchie_tabu_entry *e;
	size_t n, cap;
} pchie_world_tabu;
void pchie_tabu_init(pchie_world_tabu *t);
void pchie_tabu_free(pchie_world_tabu *t);
bool pchie_tabu_contains(const pchie_world_tabu *t, uint64_t world, int site, const char *name);
bool pchie_tabu_add(pchie_world_tabu *t, uint64_t world, int site, const char *name);
void pchie_tabu_clear_for(pchie_world_tabu *t, uint64_t world, int site);
void pchie_tabu_clear(pchie_world_tabu *t);

/* TraceL1RetryHarness */
typedef struct
{
	const char *name;
	int32_t id;
	float logit;
	pchie_ids path;
} pchie_retry_candidate;
typedef struct
{
	pchie_g4_branch br;
	float *base_logits;
	size_t n_base_logits;
	size_t base_len;
	int32_t base_first;
	bool primed;
} pchie_retry_harness;
void pchie_rh_init(pchie_retry_harness *h);
void pchie_rh_free(pchie_retry_harness *h, pchie_nemo_model *m); /* releases the primed branch */
bool pchie_rh_prime(pchie_retry_harness *h, pchie_nemo_model *m, const pchie_trace_l1_task *task, const char **err);
/* out: up to 2 candidates, ranked logit desc then id asc; *n_out set. Free each path with pchie_ids_free. */
bool pchie_rh_rank(pchie_retry_harness *h,
				   pchie_nemo_model *m,
				   const int32_t *trace,
				   size_t n_trace,
				   pchie_retry_candidate out[2],
				   size_t *n_out,
				   const char **err);
void pchie_rh_release(pchie_retry_harness *h, pchie_nemo_model *m);
#endif
