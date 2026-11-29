/* Bolt PCHIE (C port) - harness transcripts, tasks, solvers, scorers and the side log. See include/pchie_c/harness.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/harness.h"

#include "pchie_c/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Digest */
void pchie_hex_lower(const uint8_t *b, size_t n, char *out) {
    static const char k[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) { out[2 * i] = k[b[i] >> 4]; out[2 * i + 1] = k[b[i] & 15]; }
    out[2 * n] = 0;
}
void pchie_sha256_hex(const void *data, size_t n, char out[65]) {
    uint8_t d[32];
    pchie_sha256(data, n, d);
    pchie_hex_lower(d, 32, out);
}

/* ---- Transcript */
const char *pchie_event_kind_name(pchie_event_kind k) {
    switch (k) {
        case PCHIE_EV_INPUT: return "input";
        case PCHIE_EV_OBSERVATION: return "observation";
        case PCHIE_EV_ACTION: return "action";
        case PCHIE_EV_MODEL: return "model";
        case PCHIE_EV_SCORE: return "score";
        case PCHIE_EV_NOTE: return "note";
        case PCHIE_EV_ERROR: return "error";
    }
    return "note";
}
bool pchie_json_escape(pchie_buf *o, const char *s, size_t n) {
    bool ok = pchie_buf_reserve(o, o->len + n + 8);
    for (size_t i = 0; ok && i < n; ++i) {
        const unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': ok = pchie_buf_append(o, "\\\"", 2); break;
            case '\\': ok = pchie_buf_append(o, "\\\\", 2); break;
            case '\n': ok = pchie_buf_append(o, "\\n", 2); break;
            case '\r': ok = pchie_buf_append(o, "\\r", 2); break;
            case '\t': ok = pchie_buf_append(o, "\\t", 2); break;
            default:
                if (c < 0x20) ok = pchie_buf_printf(o, "\\u%04x", (unsigned)c);
                else ok = pchie_buf_append(o, &s[i], 1);
        }
    }
    return ok;
}
void pchie_transcript_init(pchie_transcript *t) { memset(t, 0, sizeof *t); }
void pchie_transcript_free(pchie_transcript *t) {
    for (size_t i = 0; i < t->n; ++i) free(t->ev[i].text);
    free(t->ev);
    memset(t, 0, sizeof *t);
}
bool pchie_transcript_add(pchie_transcript *t, pchie_event_kind kind, uint32_t step, const char *text, size_t len) {
    if (t->n == t->cap) {
        const size_t nc = t->cap ? t->cap * 2 : 8;
        pchie_transcript_event *p = realloc(t->ev, nc * sizeof *p);
        if (!p) { t->oom = true; return false; }
        t->ev = p;
        t->cap = nc;
    }
    char *c = malloc(len + 1);
    if (!c) { t->oom = true; return false; }
    if (len) memcpy(c, text, len);
    c[len] = 0;
    t->ev[t->n++] = (pchie_transcript_event){kind, step, c, len};
    return true;
}
bool pchie_transcript_add_str(pchie_transcript *t, pchie_event_kind kind, uint32_t step, const char *text) {
    return pchie_transcript_add(t, kind, step, text, strlen(text));
}
bool pchie_transcript_canonical(const pchie_transcript *t, pchie_buf *s) {
    bool ok = !t->oom;
    for (size_t i = 0; ok && i < t->n; ++i) {
        const pchie_transcript_event *e = &t->ev[i];
        ok = pchie_buf_printf(s, "%s|%u|", pchie_event_kind_name(e->kind), (unsigned)e->step) &&
             pchie_json_escape(s, e->text, e->len) && pchie_buf_append(s, "\n", 1);
    }
    return ok;
}
bool pchie_transcript_sha256(const pchie_transcript *t, char out[65]) {
    pchie_buf b;
    pchie_buf_init(&b);
    const bool ok = pchie_transcript_canonical(t, &b);
    pchie_sha256_hex(b.data ? (const void *)b.data : "", b.len, out);
    pchie_buf_free(&b);
    return ok;
}

/* ---- Task state, score */
void pchie_task_state_init(pchie_task_state *st, const pchie_sample *s) {
    memset(st, 0, sizeof *st);
    st->sample = s;
    pchie_buf_init(&st->prompt);
    pchie_buf_init(&st->output);
    pchie_transcript_init(&st->transcript);
}
void pchie_task_state_free(pchie_task_state *st) {
    pchie_buf_free(&st->prompt);
    pchie_buf_free(&st->output);
    pchie_transcript_free(&st->transcript);
    for (size_t i = 0; i < st->n_facts; ++i) { pchie_buf_free(&st->facts[i].key); pchie_buf_free(&st->facts[i].value); }
    free(st->facts);
    memset(st, 0, sizeof *st);
}
bool pchie_task_state_add_fact(pchie_task_state *st, const char *key, const char *value) {
    if (st->n_facts == st->cap_facts) {
        const size_t nc = st->cap_facts ? st->cap_facts * 2 : 4;
        pchie_fact *p = realloc(st->facts, nc * sizeof *p);
        if (!p) return false;
        st->facts = p;
        st->cap_facts = nc;
    }
    pchie_fact *f = &st->facts[st->n_facts++];
    pchie_buf_init(&f->key);
    pchie_buf_init(&f->value);
    return pchie_buf_append_str(&f->key, key) && pchie_buf_append_str(&f->value, value);
}
void pchie_score_init(pchie_score *s) {
    s->value_q16 = 0;
    pchie_buf_init(&s->answer);
    pchie_buf_init(&s->explanation);
}
void pchie_score_free(pchie_score *s) {
    pchie_buf_free(&s->answer);
    pchie_buf_free(&s->explanation);
    s->value_q16 = 0;
}
void pchie_solver_destroy(pchie_solver *s) {
    if (s && s->ops->destroy) s->ops->destroy(s);
}

/* ASCII only, the C locale's isspace/tolower/toupper */
static bool is_space(unsigned char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static char to_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }
static char to_upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }

bool pchie_trim_lower(const char *s, size_t n, pchie_buf *out) {
    size_t a = 0, b = n;
    while (a < b && is_space((unsigned char)s[a])) ++a;
    while (b > a && is_space((unsigned char)s[b - 1])) --b;
    if (!pchie_buf_reserve(out, out->len + (b - a))) return false;
    for (size_t i = a; i < b; ++i) {
        const char c = to_lower(s[i]);
        if (!pchie_buf_append(out, &c, 1)) return false;
    }
    if (!out->data) return pchie_buf_reserve(out, 1);
    return true;
}

/* ---- solvers */
typedef struct { pchie_solver base; char *tmpl; } prompt_template_solver;
static bool pt_name(const pchie_solver *s, pchie_buf *out) { (void)s; return pchie_buf_append_str(out, "prompt_template"); }
static bool replace_all(pchie_buf *s, const char *from, const char *to, size_t to_len) {
    const size_t fl = strlen(from);
    if (!fl || !s->data) return true;
    pchie_buf o;
    pchie_buf_init(&o);
    size_t i = 0;
    bool ok = true;
    while (ok && i < s->len) {
        if (i + fl <= s->len && !memcmp(s->data + i, from, fl)) { ok = pchie_buf_append(&o, to, to_len); i += fl; }
        else { ok = pchie_buf_append(&o, s->data + i, 1); ++i; }
    }
    if (ok) pchie_buf_swap(s, &o);
    pchie_buf_free(&o);
    return ok;
}
static bool pt_solve(pchie_solver *s, pchie_task_state *st, const pchie_generate *gen, pchie_buf *err) {
    (void)gen;
    prompt_template_solver *p = (prompt_template_solver *)s;
    if (!st->sample) { pchie_buf_append_str(err, "no sample"); return false; }
    pchie_buf t, ch;
    pchie_buf_init(&t);
    pchie_buf_init(&ch);
    bool ok = pchie_buf_append_str(&t, p->tmpl);
    for (size_t i = 0; ok && i < st->sample->n_choices && i < 26; ++i)
        ok = pchie_buf_printf(&ch, "%c) %s\n", (char)('A' + i), st->sample->choices[i]);
    ok = ok && replace_all(&t, "{choices}", ch.data ? (const char *)ch.data : "", ch.len) &&
         replace_all(&t, "{input}", st->sample->input, strlen(st->sample->input));
    if (ok) {
        st->prompt.len = 0;
        ok = pchie_buf_append(&st->prompt, t.data ? (const void *)t.data : "", t.len);
    }
    pchie_buf_free(&t);
    pchie_buf_free(&ch);
    if (!ok) pchie_buf_append_str(err, "out of memory");
    return ok;
}
static void pt_destroy(pchie_solver *s) { free(((prompt_template_solver *)s)->tmpl); free(s); }
static const pchie_solver_ops pt_ops = {pt_name, pt_solve, pt_destroy};
pchie_solver *pchie_solver_prompt_template(const char *tmpl) {
    prompt_template_solver *p = malloc(sizeof *p);
    if (!p) return NULL;
    p->base.ops = &pt_ops;
    p->tmpl = malloc(strlen(tmpl) + 1);
    if (!p->tmpl) { free(p); return NULL; }
    strcpy(p->tmpl, tmpl);
    return &p->base;
}

static bool gen_name(const pchie_solver *s, pchie_buf *out) { (void)s; return pchie_buf_append_str(out, "generate"); }
static bool gen_solve(pchie_solver *s, pchie_task_state *st, const pchie_generate *gen, pchie_buf *err) {
    (void)s;
    if (!gen || !gen->fn) { pchie_buf_append_str(err, "no model to call"); return false; }
    const char *prompt = st->prompt.data ? (const char *)st->prompt.data : "";
    bool ok = pchie_transcript_add(&st->transcript, PCHIE_EV_INPUT, st->steps, prompt, st->prompt.len);
    pchie_buf out;
    pchie_buf_init(&out);
    ok = ok && gen->fn(gen->ctx, prompt, st->prompt.len, &out);
    if (ok) pchie_buf_swap(&st->output, &out);
    pchie_buf_free(&out);
    ++st->steps;
    ok = ok && pchie_transcript_add(&st->transcript, PCHIE_EV_MODEL, st->steps,
                                    st->output.data ? (const char *)st->output.data : "", st->output.len);
    st->completed = true;
    if (!ok) pchie_buf_append_str(err, "out of memory");
    return ok;
}
static void gen_destroy(pchie_solver *s) { free(s); }
static const pchie_solver_ops gen_ops = {gen_name, gen_solve, gen_destroy};
pchie_solver *pchie_solver_generate(void) {
    pchie_solver *s = malloc(sizeof *s);
    if (s) s->ops = &gen_ops;
    return s;
}

typedef struct { pchie_solver base; pchie_solver **parts; size_t n; } chain_solver;
static bool chain_name(const pchie_solver *s, pchie_buf *out) {
    const chain_solver *c = (const chain_solver *)s;
    bool ok = pchie_buf_append_str(out, "chain(");
    for (size_t i = 0; ok && i < c->n; ++i) {
        if (i) ok = pchie_buf_append(out, ",", 1);
        ok = ok && c->parts[i] && c->parts[i]->ops->name(c->parts[i], out);
    }
    return ok && pchie_buf_append(out, ")", 1);
}
static bool chain_solve(pchie_solver *s, pchie_task_state *st, const pchie_generate *gen, pchie_buf *err) {
    chain_solver *c = (chain_solver *)s;
    for (size_t i = 0; i < c->n; ++i) {
        if (!c->parts[i]) { pchie_buf_append_str(err, "empty solver in chain"); return false; }
        if (!c->parts[i]->ops->solve(c->parts[i], st, gen, err)) return false;
        if (st->completed) break;
    }
    return true;
}
static void chain_destroy(pchie_solver *s) {
    chain_solver *c = (chain_solver *)s;
    for (size_t i = 0; i < c->n; ++i) pchie_solver_destroy(c->parts[i]);
    free(c->parts);
    free(c);
}
static const pchie_solver_ops chain_ops = {chain_name, chain_solve, chain_destroy};
pchie_solver *pchie_solver_chain(pchie_solver **parts, size_t n) {
    chain_solver *c = malloc(sizeof *c);
    pchie_solver **p = malloc((n ? n : 1) * sizeof *p);
    if (!c || !p) {
        free(c);
        free(p);
        for (size_t i = 0; i < n; ++i) pchie_solver_destroy(parts[i]);
        return NULL;
    }
    for (size_t i = 0; i < n; ++i) p[i] = parts[i];
    c->base.ops = &chain_ops;
    c->parts = p;
    c->n = n;
    return &c->base;
}

/* ---- scorers */
static bool verdict(pchie_score *s, bool ok, const char *answer, size_t alen, const char *why) {
    s->value_q16 = ok ? PCHIE_FULL_SCORE : 0;
    s->answer.len = 0;
    s->explanation.len = 0;
    return pchie_buf_append(&s->answer, answer ? answer : "", answer ? alen : 0) && pchie_buf_append_str(&s->explanation, why);
}
static const char *str_of(const pchie_buf *b) { return b->data ? (const char *)b->data : ""; }
static const char *target_of(const pchie_task_state *st) { return st->sample && st->sample->target ? st->sample->target : ""; }

static const char *em_name(const pchie_scorer *s) { (void)s; return "exact_match"; }
static bool em_score(const pchie_scorer *s, const pchie_task_state *st, pchie_score *out) {
    (void)s;
    const char *t = target_of(st);
    const bool eq = st->output.len == strlen(t) && !memcmp(str_of(&st->output), t, st->output.len);
    return verdict(out, eq, str_of(&st->output), st->output.len, eq ? "matches" : "differs");
}
const pchie_scorer pchie_scorer_exact_match = {em_name, em_score, NULL};

static const char *fw_name(const pchie_scorer *s) { (void)s; return "first_word_match"; }
static bool fw_score(const pchie_scorer *s, const pchie_task_state *st, pchie_score *out) {
    (void)s;
    pchie_buf a, t;
    pchie_buf_init(&a);
    pchie_buf_init(&t);
    bool ok = pchie_trim_lower(str_of(&st->output), st->output.len, &a);
    const char *tg = target_of(st);
    ok = ok && pchie_trim_lower(tg, strlen(tg), &t);
    if (ok) {
        for (size_t i = 0; i < a.len; ++i)
            if (strchr(" \t\r\n.,;:!?", a.data[i]) && a.data[i]) { a.len = i; a.data[i] = 0; break; }
        const bool eq = a.len == t.len && (a.len == 0 || !memcmp(a.data, t.data, a.len));
        ok = verdict(out, t.len > 0 && eq, str_of(&a), a.len, eq ? "first word matches" : "first word differs");
    }
    pchie_buf_free(&a);
    pchie_buf_free(&t);
    return ok;
}
const pchie_scorer pchie_scorer_first_word_match = {fw_name, fw_score, NULL};

static const char *inc_name(const pchie_scorer *s) { (void)s; return "includes"; }
static bool inc_score(const pchie_scorer *s, const pchie_task_state *st, pchie_score *out) {
    (void)s;
    pchie_buf a, t;
    pchie_buf_init(&a);
    pchie_buf_init(&t);
    const char *tg = target_of(st);
    bool ok = pchie_trim_lower(str_of(&st->output), st->output.len, &a) && pchie_trim_lower(tg, strlen(tg), &t);
    if (ok) {
        bool found = false;
        for (size_t i = 0; t.len > 0 && !found && i + t.len <= a.len; ++i) found = !memcmp(a.data + i, t.data, t.len);
        ok = verdict(out, found, str_of(&st->output), st->output.len, found ? "target found" : "target not found");
    }
    pchie_buf_free(&a);
    pchie_buf_free(&t);
    return ok;
}
const pchie_scorer pchie_scorer_includes = {inc_name, inc_score, NULL};

static const char *cl_name(const pchie_scorer *s) { (void)s; return "choice_letter"; }
static bool cl_score(const pchie_scorer *s, const pchie_task_state *st, pchie_score *out) {
    (void)s;
    char got = 0;
    for (size_t i = 0; i < st->output.len; ++i) {
        const char u = to_upper((char)st->output.data[i]);
        if (u >= 'A' && u <= 'Z') { got = u; break; }
    }
    const char *tg = target_of(st);
    const size_t tl = strlen(tg);
    const bool eq = got ? (tl == 1 && to_upper(tg[0]) == got) : tl == 0;
    return verdict(out, got && eq, got ? &got : "", got ? 1 : 0, eq ? "right choice" : "wrong choice");
}
const pchie_scorer pchie_scorer_choice_letter = {cl_name, cl_score, NULL};

/* ---- SideLog */
void pchie_side_log_init(pchie_side_log *l, const char *path) {
    l->path = (path && path[0]) ? path : NULL;
    memset(l->head, '0', 64);
    l->head[64] = 0;
    l->lines = 0;
}
bool pchie_side_log_append(pchie_side_log *l, const char *body, size_t n, const char **err) {
    pchie_buf full;
    pchie_buf_init(&full);
    if (!pchie_buf_append(&full, body, n) || !pchie_buf_printf(&full, ",\"prev\":\"%s\"", l->head)) {
        pchie_buf_free(&full);
        *err = "out of memory";
        return false;
    }
    char sha[65];
    pchie_sha256_hex(full.data, full.len, sha);
    if (l->path) {
        FILE *f = fopen(l->path, "ab");
        if (!f) { pchie_buf_free(&full); *err = "cannot open the research log"; return false; }
        const bool w = fwrite(full.data, 1, full.len, f) == full.len && fprintf(f, ",\"sha256\":\"%s\"}\n", sha) > 0;
        const bool c = fclose(f) == 0;
        if (!w || !c) { pchie_buf_free(&full); *err = "cannot write the research log"; return false; }
    }
    pchie_buf_free(&full);
    memcpy(l->head, sha, 65);
    ++l->lines;
    return true;
}
bool pchie_side_log_verify(const char *path, char head[65], size_t *lines, pchie_buf *err) {
    memset(head, '0', 64);
    head[64] = 0;
    *lines = 0;
    FILE *f = fopen(path, "rb");
    if (!f) { pchie_buf_append_str(err, "no research log"); return false; }
    static const char tag[] = ",\"sha256\":\"";
    const size_t tl = sizeof tag - 1;
    pchie_buf line;
    pchie_buf_init(&line);
    bool ok = true, eof = false;
    while (ok && !eof) {
        line.len = 0;
        int ch;
        while ((ch = fgetc(f)) != EOF && ch != '\n') {
            const char c = (char)ch;
            if (!pchie_buf_append(&line, &c, 1)) { ok = false; break; }
        }
        if (ch == EOF) eof = true;
        if (!ok) { pchie_buf_append_str(err, "out of memory"); break; }
        if (line.len == 0) continue;
        /* rfind */
        size_t p = (size_t)-1;
        for (size_t i = line.len >= tl ? line.len - tl + 1 : 0; i-- > 0;)
            if (!memcmp(line.data + i, tag, tl)) { p = i; break; }
        if (p == (size_t)-1 || line.len < p + tl + 66) {
            pchie_buf_append_str(err, "malformed research log line");
            ok = false;
            break;
        }
        char want[96];
        const int wl = snprintf(want, sizeof want, ",\"prev\":\"%s\"", head);
        char sha[65];
        pchie_sha256_hex(line.data, p, sha);
        if (p < (size_t)wl || memcmp(line.data + p - (size_t)wl, want, (size_t)wl) != 0 ||
            memcmp(sha, line.data + p + tl, 64) != 0) {
            pchie_buf_printf(err, "research log chain broken at line %zu", *lines + 1);
            ok = false;
            break;
        }
        memcpy(head, line.data + p + tl, 64);
        ++*lines;
    }
    pchie_buf_free(&line);
    fclose(f);
    return ok;
}
