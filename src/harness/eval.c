/* Bolt PCHIE (C port) - the harness eval runner. See include/pchie_c/harness.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/harness.h"

#include <stdlib.h>
#include <string.h>

static const char *cs(const pchie_buf *b) { return b->data ? (const char *)b->data : ""; }

typedef struct {
    const pchie_task *task;
    const pchie_generate *gen;
    const pchie_eval_options *opt;
    pchie_sample_result *results;
    pchie_transcript *transcripts;
} eval_job;

/* One sample into its own slot; slots are read only after the join. Always true: errors are per sample. */
static bool run_one(void *ctx, int idx) {
    const eval_job *j = ctx;
    const size_t i = (size_t)idx;
    pchie_sample_result *r = &j->results[i];
    pchie_task_state st;
    pchie_task_state_init(&st, &j->task->samples[i]);
    bool mem = pchie_buf_append_str(&st.prompt, st.sample->input) && pchie_buf_append_str(&r->id, st.sample->id);
    st.step_budget = j->opt->step_budget ? j->opt->step_budget : j->task->step_budget;
    pchie_solver *s = j->task->solver.make ? j->task->solver.make(j->task->solver.ctx) : NULL;
    pchie_buf err;
    pchie_buf_init(&err);
    if (!mem) pchie_buf_append_str(&r->err, "out of memory");
    else if (!s) pchie_buf_append_str(&r->err, "task has no solver");
    else if (!s->ops->solve(s, &st, j->gen, &err)) pchie_buf_append_str(&r->err, err.len ? cs(&err) : "solver failed");
    pchie_solver_destroy(s);
    pchie_buf_free(&err);
    if (r->err.len == 0 && j->task->scorer && !j->task->scorer->score(j->task->scorer, &st, &r->score))
        pchie_buf_append_str(&r->err, "out of memory");
    if (r->err.len) {
        pchie_score_free(&r->score);
        pchie_score_init(&r->score);
        pchie_transcript_add(&st.transcript, PCHIE_EV_ERROR, st.steps, cs(&r->err), r->err.len);
    } else {
        pchie_buf t;
        pchie_buf_init(&t);
        if (pchie_buf_printf(&t, "value_q16=%d answer=", (int)r->score.value_q16) &&
            pchie_buf_append(&t, cs(&r->score.answer), r->score.answer.len) && pchie_buf_append_str(&t, " why=") &&
            pchie_buf_append(&t, cs(&r->score.explanation), r->score.explanation.len))
            pchie_transcript_add(&st.transcript, PCHIE_EV_SCORE, st.steps, cs(&t), t.len);
        else st.transcript.oom = true;
        pchie_buf_free(&t);
    }
    r->completed = st.completed;
    r->success = st.success;
    r->progress = st.progress;
    r->progress_target = st.progress_target;
    r->steps = st.steps;
    r->events = st.transcript.n;
    if (!pchie_transcript_sha256(&st.transcript, r->transcript_sha256) && r->err.len == 0)
        pchie_buf_append_str(&r->err, "out of memory");
    j->transcripts[i] = st.transcript; /* moved out */
    pchie_transcript_init(&st.transcript);
    pchie_task_state_free(&st);
    return true;
}

bool pchie_canonical_results(const pchie_eval_log *log, pchie_buf *o) {
    bool ok = pchie_buf_printf(o, "task=%s version=%s solver=%s scorer=%s\n", cs(&log->task), cs(&log->version),
                               cs(&log->solver), cs(&log->scorer));
    for (size_t i = 0; ok && i < log->n_results; ++i) {
        const pchie_sample_result *r = &log->results[i];
        ok = pchie_buf_append(o, cs(&r->id), r->id.len) &&
             pchie_buf_printf(o, "|%d|%d|%d|%d/%d|%u|%zu|%s|", (int)r->score.value_q16, (int)r->completed, (int)r->success,
                              (int)r->progress, (int)r->progress_target, (unsigned)r->steps, r->events, r->transcript_sha256) &&
             pchie_json_escape(o, cs(&r->err), r->err.len) && pchie_buf_append(o, "\n", 1);
    }
    return ok;
}

static bool q(pchie_buf *b, const char *s, size_t n) {
    return pchie_buf_append(b, "\"", 1) && pchie_json_escape(b, s, n) && pchie_buf_append(b, "\"", 1);
}
static bool qs(pchie_buf *b, const pchie_buf *s) { return q(b, cs(s), s->len); }

void pchie_eval_log_free(pchie_eval_log *log) {
    for (size_t i = 0; i < log->n_results; ++i) {
        pchie_buf_free(&log->results[i].id);
        pchie_score_free(&log->results[i].score);
        pchie_buf_free(&log->results[i].err);
    }
    free(log->results);
    pchie_buf_free(&log->err);
    pchie_buf_free(&log->task);
    pchie_buf_free(&log->version);
    pchie_buf_free(&log->solver);
    pchie_buf_free(&log->scorer);
    pchie_buf_free(&log->run_id);
    memset(log, 0, sizeof *log);
}

void pchie_run_eval(const pchie_task *task, const pchie_generate *gen, const pchie_eval_options *opt, pchie_eval_log *log) {
    static const pchie_eval_options none = {NULL, NULL, 0, NULL};
    if (!opt) opt = &none;
    memset(log, 0, sizeof *log);
    pchie_buf_init(&log->err);
    const char *run_id = opt->run_id ? opt->run_id : "run";
    bool ok = pchie_buf_append_str(&log->task, task->name ? task->name : "") &&
              pchie_buf_append_str(&log->version, task->version ? task->version : "1") &&
              pchie_buf_append_str(&log->run_id, run_id) &&
              pchie_buf_append_str(&log->scorer, task->scorer ? task->scorer->name(task->scorer) : "-");
    {
        pchie_solver *probe = task->solver.make ? task->solver.make(task->solver.ctx) : NULL;
        ok = ok && (probe ? probe->ops->name(probe, &log->solver) : pchie_buf_append_str(&log->solver, "-"));
        pchie_solver_destroy(probe);
    }
    const size_t n = task->n_samples;
    log->results = calloc(n ? n : 1, sizeof *log->results);
    pchie_transcript *tr = calloc(n ? n : 1, sizeof *tr);
    if (!ok || !log->results || !tr) {
        free(tr);
        pchie_buf_append_str(&log->err, "out of memory");
        return;
    }
    log->n_results = n;
    for (size_t i = 0; i < n; ++i) {
        pchie_buf_init(&log->results[i].id);
        pchie_score_init(&log->results[i].score);
        pchie_buf_init(&log->results[i].err);
        pchie_transcript_init(&tr[i]);
    }
    eval_job job = {task, gen, opt, log->results, tr};
    if (opt->jobs && opt->jobs->size(opt->jobs->self) > 0 && n > 1) pchie_dispatch(opt->jobs, (int)n, run_one, &job);
    else for (size_t i = 0; i < n; ++i) run_one(&job, (int)i);
    /* phase boundary: fold and write in sample order */
    int64_t sum = 0;
    for (size_t i = 0; i < n; ++i) {
        sum += log->results[i].score.value_q16;
        if (log->results[i].completed) ++log->completed;
        if (log->results[i].err.len) ++log->errors;
    }
    log->mean_q16 = n ? (int32_t)(sum / (int64_t)n) : 0;
    pchie_buf c;
    pchie_buf_init(&c);
    ok = pchie_canonical_results(log, &c);
    pchie_sha256_hex(c.data ? (const void *)c.data : "", c.len, log->digest);

    pchie_side_log side;
    pchie_side_log_init(&side, opt->side_log_path);
    const char *err = "out of memory";
    pchie_buf b;
    pchie_buf_init(&b);
#define SIDE(build) (b.len = 0, ok = ok && (build) && pchie_side_log_append(&side, cs(&b), b.len, &err))
    SIDE(pchie_buf_append_str(&b, "{\"format\":\"pchie.harness.eval.v1\",\"run\":") && qs(&b, &log->run_id) &&
         pchie_buf_append_str(&b, ",\"task\":") && qs(&b, &log->task) && pchie_buf_append_str(&b, ",\"version\":") &&
         qs(&b, &log->version) && pchie_buf_append_str(&b, ",\"solver\":") && qs(&b, &log->solver) &&
         pchie_buf_append_str(&b, ",\"scorer\":") && qs(&b, &log->scorer) && pchie_buf_printf(&b, ",\"samples\":%zu", n));
    for (size_t i = 0; ok && i < n; ++i) {
        const pchie_sample_result *r = &log->results[i];
        for (size_t k = 0; ok && k < tr[i].n; ++k) {
            const pchie_transcript_event *e = &tr[i].ev[k];
            SIDE(pchie_buf_append_str(&b, "{\"format\":\"pchie.harness.event.v1\",\"sample\":") && qs(&b, &r->id) &&
                 pchie_buf_printf(&b, ",\"i\":%zu,\"kind\":\"%s\",\"step\":%u,\"text\":", k, pchie_event_kind_name(e->kind),
                                  (unsigned)e->step) &&
                 q(&b, e->text, e->len));
        }
        SIDE(pchie_buf_append_str(&b, "{\"format\":\"pchie.harness.score.v1\",\"sample\":") && qs(&b, &r->id) &&
             pchie_buf_printf(&b, ",\"value_q16\":%d,\"answer\":", (int)r->score.value_q16) && qs(&b, &r->score.answer) &&
             pchie_buf_printf(&b, ",\"completed\":%s,\"success\":%s,\"progress\":%d,\"progress_target\":%d,\"steps\":%u,"
                                  "\"transcript_sha256\":\"%s\",\"err\":",
                              r->completed ? "true" : "false", r->success ? "true" : "false", (int)r->progress,
                              (int)r->progress_target, (unsigned)r->steps, r->transcript_sha256) &&
             qs(&b, &r->err));
    }
    SIDE(pchie_buf_append_str(&b, "{\"format\":\"pchie.harness.summary.v1\",\"run\":") && qs(&b, &log->run_id) &&
         pchie_buf_append_str(&b, ",\"task\":") && qs(&b, &log->task) &&
         pchie_buf_printf(&b, ",\"mean_q16\":%d,\"completed\":%u,\"errors\":%u,\"digest\":\"%s\"", (int)log->mean_q16,
                          (unsigned)log->completed, (unsigned)log->errors, log->digest));
#undef SIDE
    memcpy(log->side_head, side.head, 65);
    log->side_lines = side.lines;
    log->ok = ok;
    if (!ok) pchie_buf_append_str(&log->err, err);
    pchie_buf_free(&b);
    pchie_buf_free(&c);
    for (size_t i = 0; i < n; ++i) pchie_transcript_free(&tr[i]);
    free(tr);
}
