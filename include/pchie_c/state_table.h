/* Bolt PCHIE (C port) - the metacognate STATE TABLE: exact discrete state tracking,
 * after the pattern of Gibson's "Continuous Geometric Discovery, Discrete L2
 * Execution" (Zenodo, DOI 10.5281/zenodo.24850413): whatever is learned or proposed in
 * the continuous world is EXECUTED here as an exact integer transition table, so state
 * tracking cannot drift, no matter how long the horizon.
 *
 * A state table is a finite machine: states x symbols -> state, compiled from a
 * declarative rule list by pchie_st_build. A (state, symbol) pair with no rule is a
 * SENTINEL pair: the executor FAILS CLOSED on it, returning a hard error and changing
 * nothing. The table never improvises a transition, never falls back to a default, and
 * never approximates: a symbol it cannot answer for is a halt, not a guess. This is
 * the harness law (halt rather than guess) applied to state.
 *
 * The compiler states its coverage, it does not hide it: pchie_st_build fills a
 * pchie_st_report (total pairs, covered pairs, sentinel pairs), and
 * pchie_st_sentinel_pairs enumerates exactly which pairs fail closed, so a partial
 * machine is a stated fact, never a silent hole.
 *
 * The table is metacognate-side state (see metacognate.h): it is attached to a
 * pchie_metacognate_system like the pillars, hemispheres only ever PROPOSE symbols to it
 * through pchie_metacognate_system_state_propose, and every executed transition is sealed in
 * the harness hash chain. The table's current state is the single source of truth for
 * whatever it tracks; nothing outside this module mutates it.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Architecture by Jaydee Wetwork. */
#ifndef PCHIE_C_STATE_TABLE_H
#define PCHIE_C_STATE_TABLE_H
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The no-transition marker: a cell holding this value fails closed. Chosen outside
 * every legal state index (states are 0..n_states-1 and n_states is capped below). */
#define PCHIE_ST_SENTINEL UINT32_MAX
/* A table may hold at most this many (state, symbol) cells. The pattern's point is a
 * small, exact, cache-resident machine; the cap also keeps a bad spec from asking for
 * an absurd allocation. */
#define PCHIE_ST_MAX_PAIRS (UINT32_C(1) << 20)

/* One declarative transition rule for the compiler: in state `from`, on `symbol`,
 * go to state `to`. */
typedef struct {
    uint32_t from, symbol, to;
} pchie_st_rule;

/* The compiler's coverage statement: of the n_states * n_symbols pairs, how many carry
 * a real transition and how many are SENTINEL (fail closed). */
typedef struct {
    uint32_t total_pairs;
    uint32_t covered_pairs;
    uint32_t sentinel_pairs;
} pchie_st_report;

/* A (state, symbol) pair, for enumerating the sentinel set. */
typedef struct {
    uint32_t state, symbol;
} pchie_st_pair;

/* The compiled machine. Cells are row-major [state * n_symbols + symbol]; a cell is a
 * state index or PCHIE_ST_SENTINEL. `current` is the tracked state, `steps` the count
 * of transitions executed since build/reset: the horizon over which the state has been
 * exact. */
typedef struct {
    char *name; /* owned copy of the caller's label ("" if none) */
    uint32_t n_states, n_symbols;
    uint32_t initial;
    uint32_t current;
    uint64_t steps;
    uint32_t *cells; /* owned, n_states * n_symbols */
} pchie_state_table;

/* Compile a table from a declarative spec. Every rule is validated (indices in range,
 * no (from, symbol) pair ruled twice: an ambiguous spec is refused, not resolved).
 * Pairs no rule covers become SENTINEL. On success *report (if given) carries the
 * coverage counts; on any refusal *t is left zeroed and false is returned. The table
 * starts in its initial state with zero steps. */
bool pchie_st_build(pchie_state_table *t, const char *name, uint32_t n_states, uint32_t n_symbols, uint32_t initial,
                    const pchie_st_rule *rules, size_t n_rules, pchie_st_report *report, pchie_err *err);
void pchie_st_free(pchie_state_table *t);

/* Recompute the coverage statement for a built table. */
void pchie_st_coverage(const pchie_state_table *t, pchie_st_report *report);
/* Enumerate the SENTINEL pairs in (state, symbol) order: fills up to `cap` pairs into
 * `out` (if given) and returns the total sentinel count, so the caller learns the full
 * size even when the buffer is smaller. */
uint32_t pchie_st_sentinel_pairs(const pchie_state_table *t, pchie_st_pair *out, uint32_t cap);
/* The transition a pair names, without executing it: PCHIE_ST_SENTINEL when the pair
 * fails closed or is out of range. */
uint32_t pchie_st_peek(const pchie_state_table *t, uint32_t state, uint32_t symbol);

/* Execute one transition on `symbol`. FAIL CLOSED: an out-of-range symbol or a
 * SENTINEL cell returns false with an error, and the state and step count are left
 * exactly as they were. On success *from_out / *to_out (if given) carry the states
 * crossed and the step count advances. */
bool pchie_st_step(pchie_state_table *t, uint32_t symbol, uint32_t *from_out, uint32_t *to_out, pchie_err *err);
/* Back to the initial state, step count zeroed. */
void pchie_st_reset(pchie_state_table *t);
uint32_t pchie_st_state(const pchie_state_table *t);
uint64_t pchie_st_steps(const pchie_state_table *t);
/* SHA-256 over the machine's canonical bytes (shape, initial state, and every cell,
 * big-endian): the table's identity, the digest the metacognate seals when the table
 * is attached, so the journal states exactly which machine its transitions ran on. */
void pchie_st_digest(const pchie_state_table *t, uint8_t out[32]);

#endif
