/* Bolt PCHIE (C port) - the eval harness: transcripts, tasks (samples + solver + scorer), the eval runner and the
 * research side log. Port of harness/Transcript, harness/Task, harness/Eval, research/SideLog and research/Digest.
 * Scratch research only, never the official chain. Scores are integers (Q16, 65536 = full marks).
 * Samples may run in parallel on a dispatcher (static ranges; thread join is the phase boundary); every sample
 * writes only its own slot, and after the join the results and transcripts are written in sample order onto the
 * side chain, so the digest and side-chain head are the same at every thread count. No mutex, no atomic.
 * C differences: the C++ solver exception path is a solver returning false with err set to the text the run
 * should log (a C solver that wants the C++ "exception: boom" writes exactly that); OOM is reported as
 * "out of memory".
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_HARNESS_H
#define PCHIE_C_HARNESS_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_HARNESS_ERR_CANNOT_OPEN_THE_RESEARCH_LOG "cannot open the research log"
#define PCHIE_HARNESS_ERR_CANNOT_WRITE_THE_RESEARCH_LOG "cannot write the research log"
#define PCHIE_HARNESS_ERR_OUT_OF_MEMORY "out of memory"
#include "pchie_c/common.h"
#include "pchie_c/dispatch.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_FULL_SCORE 65536

/* ---- Digest.h */
void pchie_hex_lower(const uint8_t *bytes, size_t n, char *out); /* out holds 2n+1 */
void pchie_sha256_hex(const void *data, size_t n, char out[65]);

/* ---- Transcript */
typedef enum
{
	PCHIE_EV_INPUT = 0,
	PCHIE_EV_OBSERVATION,
	PCHIE_EV_ACTION,
	PCHIE_EV_MODEL,
	PCHIE_EV_SCORE,
	PCHIE_EV_NOTE,
	PCHIE_EV_ERROR
} pchie_event_kind;
const char *pchie_event_kind_name(pchie_event_kind k);
typedef struct
{
	pchie_event_kind kind;
	uint32_t step;
	char *text;
	size_t len;
} pchie_transcript_event;
typedef struct
{
	pchie_transcript_event *ev;
	size_t n, cap;
	bool oom;
} pchie_transcript;
void pchie_transcript_init(pchie_transcript *t);
void pchie_transcript_free(pchie_transcript *t);
bool pchie_transcript_add(pchie_transcript *t, pchie_event_kind kind, uint32_t step, const char *text, size_t len);
bool pchie_transcript_add_str(pchie_transcript *t, pchie_event_kind kind, uint32_t step, const char *text);
bool pchie_transcript_canonical(const pchie_transcript *t, pchie_buf *out); /* appends */
bool pchie_transcript_sha256(const pchie_transcript *t, char out[65]);
/* JSON string escaping (quotes, backslash, \n \r \t, other control bytes as \u00xx); bytes >= 0x80 pass. Appends. */
bool pchie_json_escape(pchie_buf *out, const char *s, size_t n);

/* ---- Task */
typedef struct
{
	const char *id, *input, *target; /* borrowed; target "" when the scorer grades the state */
	uint64_t seed;
	const char *const *choices;
	size_t n_choices;
} pchie_sample;

typedef struct
{
	pchie_buf key, value;
} pchie_fact;
typedef struct
{
	const pchie_sample *sample;
	pchie_buf prompt, output;
	pchie_transcript transcript;
	bool completed;
	uint32_t steps, step_budget;
	bool success;
	int32_t progress, progress_target;
	pchie_fact *facts;
	size_t n_facts, cap_facts;
} pchie_task_state;
void pchie_task_state_init(pchie_task_state *st, const pchie_sample *s);
void pchie_task_state_free(pchie_task_state *st);
bool pchie_task_state_add_fact(pchie_task_state *st, const char *key, const char *value);

/* One model call; must be deterministic and, for a parallel eval, thread-safe. fn NULL = no model. */
typedef struct
{
	bool (*fn)(void *ctx, const char *prompt, size_t n, pchie_buf *out);
	void *ctx;
} pchie_generate;

typedef struct
{
	int32_t value_q16;
	pchie_buf answer, explanation;
} pchie_score;
void pchie_score_init(pchie_score *s);
void pchie_score_free(pchie_score *s);

typedef struct pchie_solver pchie_solver;
typedef struct
{
	bool (*name)(const pchie_solver *s, pchie_buf *out); /* appends */
	bool (*solve)(pchie_solver *s, pchie_task_state *st, const pchie_generate *gen, pchie_buf *err);
	void (*destroy)(pchie_solver *s);
} pchie_solver_ops;
struct pchie_solver
{
	const pchie_solver_ops *ops;
};
void pchie_solver_destroy(pchie_solver *s);

typedef struct pchie_scorer pchie_scorer;
struct pchie_scorer
{
	const char *(*name)(const pchie_scorer *s);
	bool (*score)(const pchie_scorer *s, const pchie_task_state *st, pchie_score *out); /* false only on OOM */
	void *ctx;
};

/* A fresh solver per sample (NULL = none / OOM). */
typedef struct
{
	pchie_solver *(*make)(void *ctx);
	void *ctx;
} pchie_solver_factory;

typedef struct
{
	const char *name, *version;
	const pchie_sample *samples;
	size_t n_samples;
	pchie_solver_factory solver;
	const pchie_scorer *scorer;
	uint32_t step_budget;
} pchie_task;

pchie_solver *pchie_solver_prompt_template(const char *tmpl);
pchie_solver *pchie_solver_generate(void);
/* Takes ownership of parts (destroyed with the chain; a NULL entry fails at solve time like the C++). NULL on OOM. */
pchie_solver *pchie_solver_chain(pchie_solver **parts, size_t n);

extern const pchie_scorer pchie_scorer_exact_match;
extern const pchie_scorer pchie_scorer_first_word_match;
extern const pchie_scorer pchie_scorer_includes;
extern const pchie_scorer pchie_scorer_choice_letter;
bool pchie_trim_lower(const char *s, size_t n, pchie_buf *out); /* appends */

/* ---- SideLog */
typedef struct
{
	const char *path;
	char head[65];
	size_t lines;
} pchie_side_log;
void pchie_side_log_init(pchie_side_log *l, const char *path); /* NULL or "" = compute the chain, write nothing */
/* body: a JSON object without its closing brace; ,"prev":"..." and ,"sha256":"..."} are added. err: static text. */
bool pchie_side_log_append(pchie_side_log *l, const char *body, size_t n, const char **err);
bool pchie_side_log_verify(const char *path, char head[65], size_t *lines, pchie_buf *err);

/* ---- Eval */
typedef struct
{
	pchie_buf id;
	pchie_score score;
	bool completed, success;
	int32_t progress, progress_target;
	uint32_t steps;
	size_t events;
	char transcript_sha256[65];
	pchie_buf err;
} pchie_sample_result;

typedef struct
{
	const char *run_id;			  /* NULL = "run" */
	const char *side_log_path;	  /* NULL/"" = head computed, nothing written */
	uint32_t step_budget;		  /* 0 = the task's own */
	const pchie_dispatcher *jobs; /* NULL or size 0: serial */
} pchie_eval_options;

typedef struct
{
	bool ok;
	pchie_buf err, task, version, solver, scorer, run_id;
	pchie_sample_result *results;
	size_t n_results;
	uint32_t completed, errors;
	int32_t mean_q16;
	char side_head[65];
	size_t side_lines;
	char digest[65];
} pchie_eval_log;

/* Always fills *log (free with pchie_eval_log_free); log->ok false with log->err on a side-log or OOM failure. */
void pchie_run_eval(const pchie_task *task,
					const pchie_generate *gen,
					const pchie_eval_options *opt,
					pchie_eval_log *log);
void pchie_eval_log_free(pchie_eval_log *log);
bool pchie_canonical_results(const pchie_eval_log *log, pchie_buf *out); /* appends */
#endif
