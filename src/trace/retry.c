/* Bolt PCHIE (C port) - failed-actuation retry pieces (see retry.h). MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/retry.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *dupstr(const char *s) {
    const size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

/* ---- FailureTrace ---- */
void pchie_ftrace_init(pchie_failure_trace *t) { memset(t, 0, sizeof *t); }
void pchie_ftrace_clear(pchie_failure_trace *t) {
    for (size_t i = 0; i < t->n; ++i) pchie_ids_free(&t->blocks[i]);
    t->n = 0;
}
void pchie_ftrace_free(pchie_failure_trace *t) {
    pchie_ftrace_clear(t);
    free(t->blocks);
    pchie_ftrace_init(t);
}
static bool put_tok(pchie_ids *b, const pchie_nemo_model *m, const char *s, bool untrusted) {
    pchie_ids x;
    pchie_ids_init(&x);
    if (untrusted) pchie_nemo_tokenize_untrusted(m, s, &x);
    else pchie_nemo_tokenize_no_bos(m, s, &x);
    bool ok = true;
    for (size_t i = 0; ok && i < x.n; ++i) ok = pchie_ids_push(b, x.v[i]);
    pchie_ids_free(&x);
    return ok;
}
static int quant(int v) { return v < -9999 ? -9999 : (v > 9999 ? 9999 : v); }
bool pchie_ftrace_add_failure(pchie_failure_trace *t, const pchie_nemo_model *m, int attempt_no, const char *proposed,
                              const char *reason, int observed, bool world_changed) {
    char na[16], no[16];
    snprintf(na, sizeof na, "%d", quant(attempt_no));
    snprintf(no, sizeof no, "%d", quant(observed));
    pchie_ids b;
    pchie_ids_init(&b);
    bool ok = put_tok(&b, m, "\nAttempt ", false) && put_tok(&b, m, na, true) && put_tok(&b, m, " failed: component=", false) &&
              put_tok(&b, m, proposed ? proposed : "", true) && put_tok(&b, m, " result=", false) &&
              put_tok(&b, m, reason ? reason : "", true) && put_tok(&b, m, " north=", false) && put_tok(&b, m, no, true) &&
              put_tok(&b, m, " world_changed=", false) && put_tok(&b, m, world_changed ? "1" : "0", true) &&
              put_tok(&b, m, ". Try a different component.", false);
    if (ok && t->n == t->cap) {
        const size_t cap = t->cap ? t->cap * 2 : 8;
        pchie_ids *v = realloc(t->blocks, cap * sizeof *v);
        if (!v) ok = false;
        else { t->blocks = v; t->cap = cap; }
    }
    if (!ok) { pchie_ids_free(&b); return false; }
    t->blocks[t->n++] = b;
    return true;
}
bool pchie_ftrace_ids(const pchie_failure_trace *t, size_t budget, pchie_ids *out) {
    out->n = 0;
    size_t used = 0, first = t->n;
    while (first > 0 && used + t->blocks[first - 1].n <= budget) {
        used += t->blocks[first - 1].n;
        --first;
    }
    for (size_t i = first; i < t->n; ++i)
        for (size_t j = 0; j < t->blocks[i].n; ++j)
            if (!pchie_ids_push(out, t->blocks[i].v[j])) return false;
    return true;
}
size_t pchie_ftrace_blocks_fitting(const pchie_failure_trace *t, size_t budget) {
    size_t used = 0, n = 0;
    for (size_t k = t->n; k > 0 && used + t->blocks[k - 1].n <= budget; --k) {
        used += t->blocks[k - 1].n;
        ++n;
    }
    return n;
}

/* ---- IdenticalRetryStop ---- */
void pchie_irs_init(pchie_identical_retry_stop *s) { memset(s, 0, sizeof *s); }
void pchie_irs_free(pchie_identical_retry_stop *s) { free(s->last); pchie_irs_init(s); }
void pchie_irs_reset(pchie_identical_retry_stop *s) {
    free(s->last);
    s->last = NULL;
    s->run = 0;
    s->have = false;
}
bool pchie_irs_set_limit(pchie_identical_retry_stop *s, int n) {
    if (n != 0 && n < 2) return false;
    s->limit = n;
    pchie_irs_reset(s);
    return true;
}
bool pchie_irs_observe(pchie_identical_retry_stop *s, const char *key) {
    if (!pchie_irs_enabled(s)) return false;
    if (!key) key = "";
    if (s->have && strcmp(key, s->last) == 0) {
        ++s->run;
    } else {
        char *d = dupstr(key);
        if (!d) return false;
        free(s->last);
        s->last = d;
        s->run = 1;
        s->have = true;
    }
    return s->run >= s->limit;
}

/* ---- WorldTabu ---- */
void pchie_tabu_init(pchie_world_tabu *t) { memset(t, 0, sizeof *t); }
void pchie_tabu_clear(pchie_world_tabu *t) {
    for (size_t i = 0; i < t->n; ++i) free(t->e[i].name);
    t->n = 0;
}
void pchie_tabu_free(pchie_world_tabu *t) { pchie_tabu_clear(t); free(t->e); pchie_tabu_init(t); }
bool pchie_tabu_contains(const pchie_world_tabu *t, uint64_t world, int site, const char *name) {
    if (!name) return false;
    for (size_t i = 0; i < t->n; ++i)
        if (t->e[i].world == world && t->e[i].site == site && strcmp(t->e[i].name, name) == 0) return true;
    return false;
}
bool pchie_tabu_add(pchie_world_tabu *t, uint64_t world, int site, const char *name) {
    if (!name || pchie_tabu_contains(t, world, site, name)) return false;
    if (t->n == t->cap) {
        const size_t cap = t->cap ? t->cap * 2 : 8;
        pchie_tabu_entry *v = realloc(t->e, cap * sizeof *v);
        if (!v) return false;
        t->e = v;
        t->cap = cap;
    }
    char *d = dupstr(name);
    if (!d) return false;
    t->e[t->n++] = (pchie_tabu_entry){world, site, d};
    return true;
}
void pchie_tabu_clear_for(pchie_world_tabu *t, uint64_t world, int site) {
    size_t k = 0;
    for (size_t i = 0; i < t->n; ++i) {
        if (t->e[i].world == world && t->e[i].site == site) free(t->e[i].name);
        else t->e[k++] = t->e[i]; /* keeps order, like the C++ copy-and-swap */
    }
    t->n = k;
}

/* ---- TraceL1RetryHarness ---- */
void pchie_rh_init(pchie_retry_harness *h) {
    memset(h, 0, sizeof *h);
    h->br = pchie_g4_new_branch();
    h->base_first = -1;
}
void pchie_rh_release(pchie_retry_harness *h, pchie_nemo_model *m) {
    if (h->primed) {
        pchie_err e;
        memset(&e, 0, sizeof e);
        (void)pchie_nemo_release(m, &h->br, &e);
    }
    h->primed = false;
}
void pchie_rh_free(pchie_retry_harness *h, pchie_nemo_model *m) {
    pchie_rh_release(h, m);
    free(h->base_logits);
    pchie_rh_init(h);
}
bool pchie_rh_prime(pchie_retry_harness *h, pchie_nemo_model *m, const pchie_trace_l1_task *task, const char **err) {
    *err = "";
    if (h->primed) pchie_rh_release(h, m);
    char prompt[256];
    pchie_trace_l1_prompt_for(task, prompt, sizeof prompt);
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_nemo_tokenize(m, prompt, &ids);
    if (ids.n == 0) { pchie_ids_free(&ids); *err = "empty prompt"; return false; }
    h->br = pchie_g4_new_branch();
    pchie_err e;
    memset(&e, 0, sizeof e);
    for (size_t i = 0; i < ids.n; ++i) (void)pchie_nemo_forward(m, &h->br, ids.v[i], &e);
    free(h->base_logits);
    h->base_logits = NULL;
    h->n_base_logits = 0;
    if (m->n_logits) {
        h->base_logits = malloc(m->n_logits * sizeof *h->base_logits);
        if (h->base_logits) {
            memcpy(h->base_logits, m->logits, m->n_logits * sizeof *h->base_logits);
            h->n_base_logits = m->n_logits;
        }
    }
    h->base_len = ids.n;
    h->base_first = ids.v[0];
    h->primed = true;
    pchie_ids_free(&ids);
    if (!h->n_base_logits) { *err = "no logits"; return false; }
    return true;
}
static int cand_cmp(const pchie_retry_candidate *a, const pchie_retry_candidate *b) {
    if (a->logit != b->logit) return a->logit > b->logit ? -1 : 1;
    return a->id < b->id ? -1 : (a->id > b->id ? 1 : 0);
}
bool pchie_rh_rank(pchie_retry_harness *h, pchie_nemo_model *m, const int32_t *trace, size_t n_trace,
                   pchie_retry_candidate out[2], size_t *n_out, const char **err) {
    *n_out = 0;
    *err = "";
    if (!h->primed) { *err = "trace without a primed frame"; return false; }
    float *lg = NULL;
    size_t nl = 0;
    pchie_err e;
    memset(&e, 0, sizeof e);
    if (n_trace == 0) {
        lg = h->base_logits;
        nl = h->n_base_logits;
    } else {
        pchie_g4_branch f = pchie_g4_new_branch();
        if (!pchie_nemo_fork(m, &h->br, &f, &e)) { *err = "fork failed"; return false; }
        for (size_t i = 0; i < n_trace; ++i) (void)pchie_nemo_forward(m, &f, trace[i], &e);
        if (m->n_logits) {
            lg = malloc(m->n_logits * sizeof *lg);
            if (lg) { memcpy(lg, m->logits, m->n_logits * sizeof *lg); nl = m->n_logits; }
        }
        (void)pchie_nemo_release(m, &f, &e);
    }
    if (!nl) { if (lg != h->base_logits) free(lg); *err = "no logits"; return false; }
    static const char *const names[2] = {PCHIE_DIVIDOR_NAME, PCHIE_MULTIPLEXOR_NAME};
    for (int k = 0; k < 2; ++k) {
        pchie_retry_candidate c;
        c.name = names[k];
        c.id = -1;
        c.logit = 0.0f;
        pchie_ids_init(&c.path);
        pchie_nemo_tokenize_no_bos(m, names[k], &c.path);
        if (c.path.n == 0) { pchie_ids_free(&c.path); continue; }
        c.id = c.path.v[0];
        if (c.id < 0 || (size_t)c.id >= nl) { pchie_ids_free(&c.path); continue; }
        c.logit = lg[c.id];
        out[(*n_out)++] = c;
    }
    if (lg != h->base_logits) free(lg);
    /* stable sort of at most two */
    if (*n_out == 2 && cand_cmp(&out[1], &out[0]) < 0) {
        const pchie_retry_candidate t = out[0];
        out[0] = out[1];
        out[1] = t;
    }
    return true;
}
