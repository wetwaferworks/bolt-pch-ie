/* Bolt PCHIE (C port) - small skill-check suite (lm-evaluation-harness idea): fixed questions with known
 * answers, scored exactly, run before and after any change to his model so a regression shows up as a
 * number. Port of src/harness/SkillChecks.cpp (7227c05). Runs through pchie_run_eval on the caller's
 * dispatcher (static ranges, slot per sample). No mutex.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/game_plug.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const kDir[4] = {"north", "east", "south", "west"};

static pchie_solver *chain2(const char *tmpl) {
    pchie_solver *p[2] = {pchie_solver_prompt_template(tmpl), pchie_solver_generate()};
    if (!p[0] || !p[1]) {
        pchie_solver_destroy(p[0]);
        pchie_solver_destroy(p[1]);
        return NULL;
    }
    pchie_solver *c = pchie_solver_chain(p, 2);
    if (!c) {
        pchie_solver_destroy(p[0]);
        pchie_solver_destroy(p[1]);
    }
    return c;
}
static pchie_solver *one_word_solver(void *ctx) { (void)ctx; return chain2("Answer with one word.\n{input}\nAnswer:"); }
static pchie_solver *letter_solver(void *ctx) { (void)ctx; return chain2("{input}\n{choices}Answer with the letter only.\nAnswer:"); }

static const char *const ch_door[4] = {"a lamp", "the key", "a pit", "waiting"};
static const char *const ch_pit[4] = {"walk forward", "pick it up", "go around it", "use the key on it"};
static const char *const ch_key[4] = {"pick it up", "walk past", "turn around", "wait"};
static const char *const ch_exit[4] = {"at the start", "at the key", "at the door", "at the exit"};
static const char *const ch_wall[4] = {"you pass through", "you stay where you are", "you fall", "the maze ends"};
static const char *const ch_loop[4] = {"try a way you have not tried", "repeat the same moves", "stop forever", "walk into the wall"};
static const pchie_sample maze_rules_samples[6] = {
    {"door", "What opens a shut door?", "B", 0, ch_door, 4},
    {"pit", "A pit is directly ahead. What should you do?", "C", 0, ch_pit, 4},
    {"key", "A key is at your feet. What do you do?", "A", 0, ch_key, 4},
    {"exit", "Where does the maze end?", "D", 0, ch_exit, 4},
    {"wall", "You walk into a wall. What happens?", "B", 0, ch_wall, 4},
    {"loop", "You are back where you were three moves ago. What is best?", "A", 0, ch_loop, 4},
};

static void put(pchie_skill_suite *s, size_t *k) {
    s->samples[*k].id = s->ids[*k];
    s->samples[*k].input = s->inputs[*k];
    s->samples[*k].target = s->targets[*k];
    s->samples[*k].seed = 0;
    s->samples[*k].choices = NULL;
    s->samples[*k].n_choices = 0;
    ++*k;
}
static const char *grid_word(char c) {
    switch (c) {
        case '#': return "wall";
        case 'K': return "key";
        case 'D': return "door";
        case 'E': return "exit";
        case '@': return "you";
        default: return "floor";
    }
}

void pchie_skill_suite_init(pchie_skill_suite *s) {
    memset(s, 0, sizeof *s);
    size_t k = 0;
    /* compass */
    for (int d = 0; d < 4; ++d) {
        snprintf(s->ids[k], sizeof s->ids[k], "opp_%s", kDir[d]);
        snprintf(s->inputs[k], sizeof s->inputs[k], "What direction is the opposite of %s?", kDir[d]);
        snprintf(s->targets[k], sizeof s->targets[k], "%s", kDir[(d + 2) & 3]);
        put(s, &k);
        snprintf(s->ids[k], sizeof s->ids[k], "right_%s", kDir[d]);
        snprintf(s->inputs[k], sizeof s->inputs[k], "You face %s and turn right. Which way do you face now?", kDir[d]);
        snprintf(s->targets[k], sizeof s->targets[k], "%s", kDir[(d + 1) & 3]);
        put(s, &k);
        snprintf(s->ids[k], sizeof s->ids[k], "left_%s", kDir[d]);
        snprintf(s->inputs[k], sizeof s->inputs[k], "You face %s and turn left. Which way do you face now?", kDir[d]);
        snprintf(s->targets[k], sizeof s->targets[k], "%s", kDir[(d + 3) & 3]);
        put(s, &k);
    }
    /* glyph_count */
    uint64_t rng = pchie_splitmix64(0x5C111C0DEULL);
    for (int i = 0; i < 12; ++i) {
        char row[16];
        int walls = 0;
        const int len = 8 + i % 5;
        for (int c = 0; c < len; ++c) {
            rng = pchie_splitmix64(rng);
            const bool wall = (rng % 3) == 0;
            row[c] = wall ? '#' : '.';
            walls += wall ? 1 : 0;
        }
        row[len] = 0;
        snprintf(s->ids[k], sizeof s->ids[k], "row_%d", i);
        snprintf(s->inputs[k], sizeof s->inputs[k], "How many # are in this row? %s", row);
        snprintf(s->targets[k], sizeof s->targets[k], "%d", walls);
        put(s, &k);
    }
    /* grid_lookup */
    static const char *const grid[3] = {"#K.", ".@#", "D.E"};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            snprintf(s->ids[k], sizeof s->ids[k], "r%dc%d", r + 1, c + 1);
            snprintf(s->inputs[k], sizeof s->inputs[k],
                     "Grid (# wall, . floor, K key, D door, E exit, @ you):\n%s\n%s\n%s\nWhat is at row %d, column %d? Give its name.", grid[0], grid[1],
                     grid[2], r + 1, c + 1);
            snprintf(s->targets[k], sizeof s->targets[k], "%s", grid_word(grid[r][c]));
            put(s, &k);
        }
    for (int i = 0; i < 6; ++i) s->samples[k++] = maze_rules_samples[i];
    static const char *const names[PCHIE_SKILL_TASKS] = {"compass", "glyph_count", "grid_lookup", "maze_rules"};
    static const size_t counts[PCHIE_SKILL_TASKS] = {12, 12, 9, 6};
    size_t off = 0;
    for (int t = 0; t < PCHIE_SKILL_TASKS; ++t) {
        pchie_task *x = &s->tasks[t];
        x->name = names[t];
        x->version = "1";
        x->samples = &s->samples[off];
        x->n_samples = counts[t];
        x->solver.make = t == 3 ? letter_solver : one_word_solver;
        x->solver.ctx = NULL;
        x->scorer = t == 3 ? &pchie_scorer_choice_letter : &pchie_scorer_first_word_match;
        x->step_budget = 0;
        off += counts[t];
    }
}

void pchie_skill_report_free(pchie_skill_report *r) {
    pchie_buf_free(&r->err);
    memset(r, 0, sizeof *r);
}

void pchie_run_skill_suite(const pchie_generate *gen, const pchie_dispatcher *jobs, const char *side_log_path, const char *run_id,
                           pchie_skill_report *r) {
    memset(r, 0, sizeof *r);
    pchie_buf_init(&r->err);
    r->ok = true;
    pchie_skill_suite *suite = malloc(sizeof *suite);
    if (!suite) { r->ok = false; pchie_buf_append_str(&r->err, "out of memory"); return; }
    pchie_skill_suite_init(suite);
    pchie_buf all, rid, path;
    pchie_buf_init(&all);
    pchie_buf_init(&rid);
    pchie_buf_init(&path);
    bool mem = true;
    for (int t = 0; t < PCHIE_SKILL_TASKS; ++t) {
        const pchie_task *task = &suite->tasks[t];
        rid.len = path.len = 0;
        mem = mem && pchie_buf_printf(&rid, "%s:%s", run_id ? run_id : "", task->name);
        const bool side = side_log_path && *side_log_path;
        if (side) mem = mem && pchie_buf_printf(&path, "%s.%s.jsonl", side_log_path, task->name);
        if (!mem) break;
        pchie_eval_options o = {pchie_buf_cstr(&rid), side ? pchie_buf_cstr(&path) : NULL, 0, jobs};
        pchie_eval_log L;
        pchie_run_eval(task, gen, &o, &L);
        pchie_skill_line *s = &r->lines[r->n_lines++];
        s->task = task->name; /* static */
        s->mean_q16 = L.mean_q16;
        s->samples = (uint32_t)L.n_results;
        s->errors = L.errors;
        memcpy(s->digest, L.digest, 65);
        mem = mem && pchie_buf_printf(&all, "%s|%d|%u|%u|%s\n", s->task, (int)s->mean_q16, s->samples, s->errors, s->digest);
        memcpy(r->side_head, L.side_head, 65);
        if (!L.ok) {
            r->ok = false;
            r->err.len = 0;
            pchie_buf_append(&r->err, L.err.data ? L.err.data : (const uint8_t *)"", L.err.len);
        }
        pchie_eval_log_free(&L);
    }
    if (!mem) { r->ok = false; r->err.len = 0; pchie_buf_append_str(&r->err, "out of memory"); }
    pchie_sha256_hex(all.data ? all.data : (const uint8_t *)"", all.len, r->digest);
    pchie_buf_free(&all);
    pchie_buf_free(&rid);
    pchie_buf_free(&path);
    free(suite);
}

size_t pchie_skill_regressions(const pchie_skill_report *before, const pchie_skill_report *after, int32_t tol, pchie_skill_regression out[PCHIE_SKILL_TASKS]) {
    size_t n = 0;
    for (size_t i = 0; i < before->n_lines; ++i) {
        const pchie_skill_line *b = &before->lines[i];
        int32_t a = 0;
        for (size_t j = 0; j < after->n_lines; ++j)
            if (!strcmp(after->lines[j].task, b->task)) a = after->lines[j].mean_q16;
        if (b->mean_q16 - a > tol && n < PCHIE_SKILL_TASKS) {
            out[n].task = b->task;
            out[n].before_q16 = b->mean_q16;
            out[n].after_q16 = a;
            ++n;
        }
    }
    return n;
}

bool pchie_skill_report_text(const pchie_skill_report *r, pchie_buf *out) {
    bool ok = true;
    for (size_t i = 0; i < r->n_lines; ++i) {
        const pchie_skill_line *l = &r->lines[i];
        ok = ok && pchie_buf_printf(out, "%-12s %3d.%02d%%  (%u samples, %u errors)\n", l->task, (int)(((int64_t)l->mean_q16 * 100) / 65536),
                                    (int)((((int64_t)l->mean_q16 * 10000) / 65536) % 100), l->samples, l->errors);
    }
    return ok && pchie_buf_printf(out, "digest %s\n", r->digest);
}
