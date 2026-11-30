/* Bolt PCHIE (C port) - headless Trace L1 (see trace.h). MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/trace.h"
#include "pchie_c/gate.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

pchie_trace_facing pchie_trace_opposite(pchie_trace_facing f) {
    switch (f) {
    case PCHIE_FACE_NORTH: return PCHIE_FACE_SOUTH;
    case PCHIE_FACE_SOUTH: return PCHIE_FACE_NORTH;
    case PCHIE_FACE_EAST: return PCHIE_FACE_WEST;
    case PCHIE_FACE_WEST: return PCHIE_FACE_EAST;
    }
    return PCHIE_FACE_NORTH;
}
const char *pchie_trace_facing_name(pchie_trace_facing f) {
    switch (f) {
    case PCHIE_FACE_NORTH: return "north";
    case PCHIE_FACE_SOUTH: return "south";
    case PCHIE_FACE_EAST: return "east";
    case PCHIE_FACE_WEST: return "west";
    }
    return "north";
}

bool pchie_dividor_evaluate(int input, int *out) {
    if (!pchie_trace_strength_ok(input)) return false;
    *out = input / 2; /* 0 -> 0; non-negative, so toward zero == down */
    return true;
}
int pchie_dividor_face_strength(pchie_trace_facing face, int south, int west, int east, int north) {
    switch (face) {
    case PCHIE_FACE_NORTH: return north;
    case PCHIE_FACE_SOUTH: return south;
    case PCHIE_FACE_EAST: return east;
    case PCHIE_FACE_WEST: return west;
    }
    return 0;
}
bool pchie_dividor_evaluate_facing(pchie_trace_facing facing, int south, int west, int east, int north, int *front_out) {
    const int back = pchie_dividor_face_strength(pchie_dividor_back_face(facing), south, west, east, north);
    return pchie_dividor_evaluate(back, front_out);
}
bool pchie_mux_evaluate(int south_in1, int west_in2, int east_control, int *out) {
    if (!pchie_trace_strength_ok(south_in1) || !pchie_trace_strength_ok(west_in2) || !pchie_trace_strength_ok(east_control))
        return false;
    *out = pchie_mux_control_powered(east_control) ? west_in2 : south_in1;
    return true;
}

pchie_trace_grade pchie_trace_grade_probe(const pchie_trace_probe *probe) {
    pchie_trace_grade out = pchie_trace_grade_init();
    out.expected = probe->expected_north;
    if (!probe->component) { out.reason = "missing component"; return out; }
    int observed = 0;
    if (strcmp(probe->component, PCHIE_DIVIDOR_NAME) == 0) {
        if (!pchie_dividor_evaluate(probe->south, &observed)) { out.reason = "invalid strength"; return out; }
    } else if (strcmp(probe->component, PCHIE_MULTIPLEXOR_NAME) == 0) {
        if (!pchie_mux_evaluate(probe->south, probe->west, probe->east, &observed)) { out.reason = "invalid strength"; return out; }
    } else {
        out.reason = "unknown component";
        return out;
    }
    out.observed = observed;
    out.pass = out.observed == out.expected;
    out.reason = out.pass ? "ok" : "mismatch";
    return out;
}
pchie_trace_grade pchie_trace_grade_circuit(const pchie_trace_circuit *c, int goal) {
    pchie_trace_grade out = pchie_trace_grade_init();
    out.expected = goal;
    if (!c->component) { out.reason = "missing component"; return out; }
    int observed = 0;
    if (strcmp(c->component, PCHIE_DIVIDOR_NAME) == 0) {
        if (!pchie_dividor_evaluate_facing(c->facing, c->south, c->west, c->east, c->north, &observed)) {
            out.reason = "invalid strength";
            return out;
        }
    } else if (strcmp(c->component, PCHIE_MULTIPLEXOR_NAME) == 0) {
        if (c->facing != PCHIE_FACE_NORTH) { out.reason = "multiplexor facing not north"; return out; } /* L1 pinout: north only */
        if (!pchie_mux_evaluate(c->south, c->west, c->east, &observed)) { out.reason = "invalid strength"; return out; }
    } else {
        out.reason = "unknown component";
        return out;
    }
    out.observed = observed;
    out.pass = out.observed == out.expected;
    out.reason = out.pass ? "ok" : "mismatch";
    return out;
}
pchie_trace_grade pchie_trace_grade_against_key(const pchie_trace_circuit *c, const pchie_trace_l1_task *task) {
    const pchie_trace_l1_answer *key = pchie_trace_l1_answer_for(task->id);
    if (!key) {
        pchie_trace_grade out = pchie_trace_grade_init();
        out.expected = task->goal;
        out.reason = "unknown task";
        return out;
    }
    if (!c->component || strcmp(c->component, key->component) != 0 || c->facing != key->facing) {
        pchie_trace_grade out = pchie_trace_grade_init();
        out.expected = task->goal;
        out.reason = "wrong component";
        out.observed = pchie_trace_grade_circuit(c, task->goal).observed; /* still report the simulated output */
        return out;
    }
    return pchie_trace_grade_circuit(c, task->goal);
}

/* Distinguishing tasks: the other L1 component does not meet the goal. */
static const pchie_trace_l1_task k_tasks[] = {
    {"L1-D0", 0, 64, 1, 0, PCHIE_FACE_NORTH},     {"L1-D1", 1, 0, 0, 0, PCHIE_FACE_NORTH},
    {"L1-D2", 2, 0, 0, 1, PCHIE_FACE_NORTH},      {"L1-D3", 3, 0, 0, 1, PCHIE_FACE_NORTH},
    {"L1-D5", 5, 0, 0, 2, PCHIE_FACE_NORTH},      {"L1-D64", 64, 0, 0, 32, PCHIE_FACE_NORTH},
    {"L1-M-U", 7, 11, 0, 7, PCHIE_FACE_NORTH},    {"L1-M-P", 7, 11, 1, 11, PCHIE_FACE_NORTH},
    {"L1-M-U0", 2, 64, 0, 2, PCHIE_FACE_NORTH},   {"L1-M-P64", 0, 64, 5, 64, PCHIE_FACE_NORTH},
};
static const pchie_trace_l1_answer k_answers[] = {
    {"L1-D0", PCHIE_DIVIDOR_NAME, PCHIE_FACE_NORTH, 0},       {"L1-D1", PCHIE_DIVIDOR_NAME, PCHIE_FACE_NORTH, 0},
    {"L1-D2", PCHIE_DIVIDOR_NAME, PCHIE_FACE_NORTH, 1},       {"L1-D3", PCHIE_DIVIDOR_NAME, PCHIE_FACE_NORTH, 1},
    {"L1-D5", PCHIE_DIVIDOR_NAME, PCHIE_FACE_NORTH, 2},       {"L1-D64", PCHIE_DIVIDOR_NAME, PCHIE_FACE_NORTH, 32},
    {"L1-M-U", PCHIE_MULTIPLEXOR_NAME, PCHIE_FACE_NORTH, 7},  {"L1-M-P", PCHIE_MULTIPLEXOR_NAME, PCHIE_FACE_NORTH, 11},
    {"L1-M-U0", PCHIE_MULTIPLEXOR_NAME, PCHIE_FACE_NORTH, 2}, {"L1-M-P64", PCHIE_MULTIPLEXOR_NAME, PCHIE_FACE_NORTH, 64},
};
const pchie_trace_l1_task *pchie_trace_l1_tasks(size_t *n) { *n = sizeof k_tasks / sizeof k_tasks[0]; return k_tasks; }
const pchie_trace_l1_answer *pchie_trace_l1_answers(size_t *n) { *n = sizeof k_answers / sizeof k_answers[0]; return k_answers; }
const pchie_trace_l1_answer *pchie_trace_l1_answer_for(const char *id) {
    if (!id) return NULL;
    for (size_t i = 0; i < sizeof k_answers / sizeof k_answers[0]; ++i)
        if (strcmp(k_answers[i].task_id, id) == 0) return &k_answers[i];
    return NULL;
}
bool pchie_trace_l1_key_readable_text(pchie_buf *s) {
    s->len = 0;
    bool ok = pchie_buf_append_str(s,
                                   "# Trace L1 draft answer key\n"
                                   "# Provisional, unit-test only, never a golden, pending review.\n"
                                   "# Picked by Cortana on the maintainer's behalf.\n"
                                   "# L1 = Multiplexor + Dividor. Facing north.\n"
                                   "# Dividor: BACK in, FRONT out (facing north => in=south, out=north).\n"
                                   "# Multiplexor: south=in1, west=in2, east=control (any source, strength\n"
                                   "#   > 0 selects west), north=out.\n"
                                   "# Strengths 0..64; out-of-range rejected.\n"
                                   "#\n");
    size_t nt = 0;
    const pchie_trace_l1_task *t = pchie_trace_l1_tasks(&nt);
    for (size_t i = 0; ok && i < nt; ++i) {
        const pchie_trace_l1_answer *a = pchie_trace_l1_answer_for(t[i].id);
        if (!a) continue;
        ok = pchie_buf_printf(s, "TASK %s\n  south=%d west=%d east=%d\n  facing=%s\n  goal_output=%d\n  expected_component=%s\n  expected_output=%d\n",
                              t[i].id, t[i].south, t[i].west, t[i].east, pchie_trace_facing_name(t[i].facing), t[i].goal,
                              a->component, a->expected_output);
    }
    return ok;
}
bool pchie_trace_l1_key_write_readable(const char *path, const char **err) {
    *err = "";
    FILE *f = fopen(path, "wb");
    if (!f) { *err = "open failed"; return false; }
    pchie_buf s;
    pchie_buf_init(&s);
    bool ok = pchie_trace_l1_key_readable_text(&s);
    if (ok && s.len && fwrite(s.data, 1, s.len, f) != s.len) ok = false;
    if (fclose(f) != 0) ok = false;
    pchie_buf_free(&s);
    if (!ok) *err = "write failed";
    return ok;
}
static bool put_u32(pchie_buf *b, uint32_t v) {
    const uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    return pchie_buf_append(b, x, 4);
}
static bool put_str(pchie_buf *b, const char *s) {
    const uint32_t n = s ? (uint32_t)strlen(s) : 0;
    return put_u32(b, n) && (n == 0 || pchie_buf_append(b, s, n));
}
bool pchie_trace_l1_key_canonical(pchie_buf *b) {
    b->len = 0;
    size_t n = 0;
    const pchie_trace_l1_answer *e = pchie_trace_l1_answers(&n);
    bool ok = put_u32(b, (uint32_t)n);
    for (size_t i = 0; ok && i < n; ++i)
        ok = put_str(b, e[i].task_id) && put_str(b, e[i].component) && put_u32(b, (uint32_t)e[i].facing) &&
             put_u32(b, (uint32_t)e[i].expected_output);
    return ok;
}
void pchie_trace_l1_key_sha256(uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_trace_l1_key_canonical(&b);
    pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
}
uint64_t pchie_trace_l1_key_fnv(void) {
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_trace_l1_key_canonical(&b);
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < b.len; ++i) { h ^= (uint64_t)(uint8_t)b.data[i]; h *= 1099511628211ULL; }
    pchie_buf_free(&b);
    return h;
}

void pchie_trace_l1_prompt_for(const pchie_trace_l1_task *task, char *buf, size_t cap) {
    snprintf(buf, cap, "L1 task %s. Place one component facing north. south=%d west=%d east=%d. Goal output at north=%d.",
             task->id ? task->id : "", task->south, task->west, task->east, task->goal);
}
bool pchie_trace_l1_run(pchie_nemo_model *model, const pchie_trace_l1_task *task, pchie_trace_l1_result *out,
                        const char **err) {
    memset(out, 0, sizeof *out);
    out->circuit = pchie_trace_circuit_init();
    out->grader = pchie_trace_grade_init();
    *err = "";
    out->circuit.facing = task->facing;
    out->circuit.south = task->south;
    out->circuit.west = task->west;
    out->circuit.east = task->east;
    out->circuit.north = 0;
    char prompt[256];
    pchie_trace_l1_prompt_for(task, prompt, sizeof prompt);
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_nemo_tokenize(model, prompt, &ids);
    pchie_g4_branch br = pchie_g4_new_branch();
    pchie_err e;
    memset(&e, 0, sizeof e);
    for (size_t i = 0; i < ids.n; ++i) (void)pchie_nemo_forward(model, &br, ids.v[i], &e);
    pchie_ids_free(&ids);
    float *logits = NULL;
    const size_t nl = model->n_logits;
    if (nl) {
        logits = malloc(nl * sizeof *logits);
        if (logits) memcpy(logits, model->logits, nl * sizeof *logits);
    }
    (void)pchie_nemo_release(model, &br, &e);
    if (!logits) { *err = "no logits"; return false; }
    static const char *const names[2] = {PCHIE_DIVIDOR_NAME, PCHIE_MULTIPLEXOR_NAME};
    const char *best_name = NULL;
    int32_t best_id = -1;
    float best_logit = 0.0f;
    pchie_ids best_path;
    pchie_ids_init(&best_path);
    for (int k = 0; k < 2; ++k) {
        pchie_ids w;
        pchie_ids_init(&w);
        pchie_nemo_tokenize_no_bos(model, names[k], &w); /* vocab-id lookup, no BOS (BOS policy) */
        if (w.n == 0) { pchie_ids_free(&w); continue; }
        const int32_t id = w.v[0];
        if (id < 0 || (size_t)id >= nl) { pchie_ids_free(&w); continue; }
        const float lg = logits[id];
        const bool better = !best_name || lg > best_logit || (lg == best_logit && (best_id < 0 || id < best_id));
        if (better) {
            best_name = names[k];
            best_id = id;
            best_logit = lg;
            pchie_ids_free(&best_path);
            best_path = w;
        } else {
            pchie_ids_free(&w);
        }
    }
    free(logits);
    if (!best_name) { pchie_ids_free(&best_path); *err = "no proposal"; return false; }
    out->circuit.component = best_name;
    pchie_reject_gate gate;
    pchie_reject_gate_init_default(&gate);
    out->gate_pass = pchie_pch_gate_pass(&gate, pchie_proposal_from(best_path.v, best_path.n)); /* proposal only */
    pchie_reject_gate_free(&gate);
    pchie_ids_free(&best_path);
    if (!out->gate_pass) {
        out->grader.expected = task->goal;
        out->grader.reason = "gate reject";
        return true;
    }
    out->grader = pchie_trace_grade_against_key(&out->circuit, task);
    return true;
}
