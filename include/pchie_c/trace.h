/* Bolt PCHIE (C port) - headless Trace L1: facing, strength domain, Dividor, Multiplexor, probes and circuits, the
 * sim grader, the L1 curriculum, the draft answer key and the minimal Little Nemo placement harness. Ports of
 * TraceFacing.h, TraceStrength.h, Dividor.h, Multiplexor.h, TraceProbe.h, TraceCircuit.h, TraceGrade.h,
 * SimTraceGrader.h, TraceL1Task.h, TraceL1Curriculum.h, TraceL1AnswerKey.h and TraceL1Harness.h (7227c05).
 * Deterministic like compiler keywords; strengths 0..64, out-of-range rejected (never clamped). No official chain
 * append, no mutex. The draft key is provisional, unit-test only, never a golden.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_TRACE_H
#define PCHIE_C_TRACE_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_TRACE_ERR_NONE ""
#define PCHIE_TRACE_ERR_NO_LOGITS "no logits"
#define PCHIE_TRACE_ERR_NO_PROPOSAL "no proposal"
#define PCHIE_TRACE_ERR_OPEN_FAILED "open failed"
#define PCHIE_TRACE_ERR_WRITE_FAILED "write failed"
#include "pchie_c/common.h"
#include "pchie_c/nemo_model.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum
{
	PCHIE_FACE_NORTH = 0,
	PCHIE_FACE_SOUTH = 1,
	PCHIE_FACE_EAST = 2,
	PCHIE_FACE_WEST = 3
} pchie_trace_facing;
pchie_trace_facing pchie_trace_opposite(pchie_trace_facing f);
const char *pchie_trace_facing_name(pchie_trace_facing f);

#define PCHIE_TRACE_STRENGTH_MIN 0
#define PCHIE_TRACE_STRENGTH_MAX 64
static inline bool pchie_trace_strength_ok(int s)
{
	return s >= PCHIE_TRACE_STRENGTH_MIN && s <= PCHIE_TRACE_STRENGTH_MAX;
}

#define PCHIE_DIVIDOR_NAME "dividor"
#define PCHIE_MULTIPLEXOR_NAME "multiplexor"
/* Dividor: halves rounding down, 0 -> 0. BACK in, FRONT out. */
static inline pchie_trace_facing pchie_dividor_front_face(pchie_trace_facing f) { return f; }
static inline pchie_trace_facing pchie_dividor_back_face(pchie_trace_facing f) { return pchie_trace_opposite(f); }
bool pchie_dividor_evaluate(int input, int *out);
int pchie_dividor_face_strength(pchie_trace_facing face, int south, int west, int east, int north);
bool pchie_dividor_evaluate_facing(pchie_trace_facing facing, int south, int west, int east, int north, int *front_out);
/* Multiplexor: south=in1, west=in2, east=control (any source, > 0 selects west), north=out. */
static inline bool pchie_mux_control_powered(int east) { return east > 0; }
bool pchie_mux_evaluate(int south_in1, int west_in2, int east_control, int *out);

typedef struct
{
	bool pass;
	int expected, observed;
	const char *reason;
} pchie_trace_grade;
typedef struct
{
	const char *component;
	int south, west, east, expected_north;
} pchie_trace_probe;
typedef struct
{
	const char *component;
	pchie_trace_facing facing;
	int south, west, east, north;
} pchie_trace_circuit;
typedef struct
{
	const char *id;
	int south, west, east, goal;
	pchie_trace_facing facing;
} pchie_trace_l1_task;
typedef struct
{
	const char *task_id, *component;
	pchie_trace_facing facing;
	int expected_output;
} pchie_trace_l1_answer;

static inline pchie_trace_grade pchie_trace_grade_init(void)
{
	pchie_trace_grade g = {false, 0, 0, ""};
	return g;
}
static inline pchie_trace_probe pchie_trace_probe_init(void)
{
	pchie_trace_probe p = {"", 0, 0, 0, 0};
	return p;
}
static inline pchie_trace_circuit pchie_trace_circuit_init(void)
{
	pchie_trace_circuit c = {"", PCHIE_FACE_NORTH, 0, 0, 0, 0};
	return c;
}

/* SimTraceGrader */
pchie_trace_grade pchie_trace_grade_probe(const pchie_trace_probe *probe);
pchie_trace_grade pchie_trace_grade_circuit(const pchie_trace_circuit *c, int goal);
pchie_trace_grade pchie_trace_grade_against_key(const pchie_trace_circuit *c, const pchie_trace_l1_task *task);

/* TraceL1Curriculum: a static table (n out). */
const pchie_trace_l1_task *pchie_trace_l1_tasks(size_t *n);
/* TraceL1AnswerKey */
const pchie_trace_l1_answer *pchie_trace_l1_answers(size_t *n);
const pchie_trace_l1_answer *pchie_trace_l1_answer_for(const char *task_id);
bool pchie_trace_l1_key_readable_text(pchie_buf *out); /* resets out; NUL-terminated beyond len */
bool pchie_trace_l1_key_write_readable(const char *path, const char **err);
bool pchie_trace_l1_key_canonical(pchie_buf *out); /* resets out */
void pchie_trace_l1_key_sha256(uint8_t out[32]);
uint64_t pchie_trace_l1_key_fnv(void);

/* TraceL1Harness */
typedef struct
{
	pchie_trace_circuit circuit;
	bool gate_pass;
	pchie_trace_grade grader;
} pchie_trace_l1_result;
/* prompt_for: writes the C++ prompt into buf (NUL-terminated). */
void pchie_trace_l1_prompt_for(const pchie_trace_l1_task *task, char *buf, size_t cap);
bool pchie_trace_l1_run(pchie_nemo_model *model,
						const pchie_trace_l1_task *task,
						pchie_trace_l1_result *out,
						const char **err);
#endif
