/* Bolt PCHIE (C port) - the metacognate state table: compile a declarative spec into
 * an exact integer transition table, then execute it fail-closed. See state_table.h
 * for the design (Gibson's pattern: discover continuously, execute discretely; a
 * symbol the table cannot answer for is a halt, not a guess).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/state_table.h"
#include "pchie_c/chain.h"
#include "pchie_c/sha256.h"
#include <stdlib.h>
#include <string.h>

bool pchie_st_build(pchie_state_table *t, const char *name, uint32_t n_states, uint32_t n_symbols, uint32_t initial,
                    const pchie_st_rule *rules, size_t n_rules, pchie_st_report *report, pchie_err *err) {
    if (!t) {
        if (err) pchie_err_set(err, "state table: build needs a table");
        return false;
    }
    memset(t, 0, sizeof *t);
    if (n_states == 0 || n_symbols == 0) {
        if (err) pchie_err_set(err, "state table: a machine needs at least one state and one symbol");
        return false;
    }
    if ((uint64_t)n_states * (uint64_t)n_symbols > (uint64_t)PCHIE_ST_MAX_PAIRS) {
        if (err)
            pchie_err_set(err, "state table: %u x %u pairs exceeds the %u-pair cap", n_states, n_symbols,
                          PCHIE_ST_MAX_PAIRS);
        return false;
    }
    if (initial >= n_states) {
        if (err) pchie_err_set(err, "state table: initial state %u is not a state of a %u-state machine", initial, n_states);
        return false;
    }
    if (n_rules > 0 && !rules) {
        if (err) pchie_err_set(err, "state table: rules counted but not given");
        return false;
    }
    const size_t total = (size_t)n_states * (size_t)n_symbols;
    uint32_t *cells = malloc(total * sizeof *cells);
    char *label = malloc(strlen(name ? name : "") + 1);
    if (!cells || !label) {
        free(cells);
        free(label);
        if (err) pchie_err_set(err, "state table: out of memory compiling the table");
        return false;
    }
    strcpy(label, name ? name : "");
    /* Every pair starts SENTINEL; a rule is the only way a pair earns a transition, so
     * the coverage the report states is exactly the coverage the spec asked for. */
    for (size_t i = 0; i < total; ++i) cells[i] = PCHIE_ST_SENTINEL;
    for (size_t i = 0; i < n_rules; ++i) {
        const pchie_st_rule *r = &rules[i];
        if (r->from >= n_states || r->symbol >= n_symbols || r->to >= n_states) {
            free(cells);
            free(label);
            if (err)
                pchie_err_set(err, "state table: rule %zu (%u, %u -> %u) names a state or symbol outside the machine",
                              i, r->from, r->symbol, r->to);
            return false;
        }
        uint32_t *cell = &cells[(size_t)r->from * n_symbols + r->symbol];
        if (*cell != PCHIE_ST_SENTINEL) {
            free(cells);
            free(label);
            if (err)
                pchie_err_set(err, "state table: rule %zu rules (%u, %u) a second time; an ambiguous spec is refused",
                              i, r->from, r->symbol);
            return false;
        }
        *cell = r->to;
    }
    t->name = label;
    t->n_states = n_states;
    t->n_symbols = n_symbols;
    t->initial = initial;
    t->current = initial;
    t->steps = 0;
    t->cells = cells;
    if (report) pchie_st_coverage(t, report);
    return true;
}

void pchie_st_free(pchie_state_table *t) {
    if (!t) return;
    free(t->name);
    free(t->cells);
    memset(t, 0, sizeof *t);
}

void pchie_st_coverage(const pchie_state_table *t, pchie_st_report *report) {
    if (!report) return;
    report->total_pairs = 0;
    report->covered_pairs = 0;
    report->sentinel_pairs = 0;
    if (!t || !t->cells) return;
    const size_t total = (size_t)t->n_states * (size_t)t->n_symbols;
    report->total_pairs = (uint32_t)total;
    for (size_t i = 0; i < total; ++i)
        if (t->cells[i] != PCHIE_ST_SENTINEL) ++report->covered_pairs;
    report->sentinel_pairs = report->total_pairs - report->covered_pairs;
}

uint32_t pchie_st_sentinel_pairs(const pchie_state_table *t, pchie_st_pair *out, uint32_t cap) {
    if (!t || !t->cells) return 0;
    uint32_t found = 0;
    for (uint32_t state = 0; state < t->n_states; ++state)
        for (uint32_t symbol = 0; symbol < t->n_symbols; ++symbol)
            if (t->cells[(size_t)state * t->n_symbols + symbol] == PCHIE_ST_SENTINEL) {
                if (out && found < cap) {
                    out[found].state = state;
                    out[found].symbol = symbol;
                }
                ++found;
            }
    return found;
}

uint32_t pchie_st_peek(const pchie_state_table *t, uint32_t state, uint32_t symbol) {
    if (!t || !t->cells || state >= t->n_states || symbol >= t->n_symbols) return PCHIE_ST_SENTINEL;
    return t->cells[(size_t)state * t->n_symbols + symbol];
}

bool pchie_st_step(pchie_state_table *t, uint32_t symbol, uint32_t *from_out, uint32_t *to_out, pchie_err *err) {
    if (!t || !t->cells) {
        if (err) pchie_err_set(err, "state table: step on an unbuilt table");
        return false;
    }
    if (symbol >= t->n_symbols) {
        if (err)
            pchie_err_set(err, "state table: symbol %u is not a symbol of a %u-symbol machine", symbol, t->n_symbols);
        return false;
    }
    const uint32_t to = t->cells[(size_t)t->current * t->n_symbols + symbol];
    if (to == PCHIE_ST_SENTINEL) {
        /* Fail closed: no transition is taken, no default is substituted, the state
         * and the step count stay exactly where they were. */
        if (err)
            pchie_err_set(err, "state table: no transition from state %u on symbol %u; the table fails closed",
                          t->current, symbol);
        return false;
    }
    if (from_out) *from_out = t->current;
    if (to_out) *to_out = to;
    t->current = to;
    ++t->steps;
    return true;
}

void pchie_st_reset(pchie_state_table *t) {
    if (!t) return;
    t->current = t->initial;
    t->steps = 0;
}

uint32_t pchie_st_state(const pchie_state_table *t) { return t ? t->current : 0; }
uint64_t pchie_st_steps(const pchie_state_table *t) { return t ? t->steps : 0; }

void pchie_st_digest(const pchie_state_table *t, uint8_t out[32]) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    if (t && t->cells) {
        pchie_bytes_put_u32be(&b, t->n_states);
        pchie_bytes_put_u32be(&b, t->n_symbols);
        pchie_bytes_put_u32be(&b, t->initial);
        const size_t total = (size_t)t->n_states * (size_t)t->n_symbols;
        for (size_t i = 0; i < total; ++i) pchie_bytes_put_u32be(&b, t->cells[i]);
    }
    pchie_sha256(b.p, b.n, out);
    pchie_bytes_free(&b);
}
