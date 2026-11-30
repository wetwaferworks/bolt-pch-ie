/* Bolt PCHIE (C port) - step scorer, Reflexion, frozen dynamics look-ahead, Tree of Thoughts, context budget
 * and research flags. See include/pchie_c/research.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/harness.h"
#include "pchie_c/research.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *cs(const pchie_buf *b) { return b->data ? (const char *)b->data : ""; }
static bool is_ws(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

/* ---- StepScorer */
const char *pchie_feature_name(int f) {
    static const char *k[PCHIE_FEATURES] = {"untried", "open", "blocked", "danger", "reverse",
                                            "new_place", "crowded", "toward_goal", "away_from_goal"};
    return (f >= 0 && f < PCHIE_FEATURES) ? k[f] : "?";
}
pchie_step_features pchie_step_features_of(const pchie_expmap *m, const pchie_self_obs *o, int mv, int goal_delta) {
    pchie_step_features f;
    memset(&f, 0, sizeof f);
    if (mv < 0 || mv >= PCHIE_MOVES) return f;
    const pchie_edge e = pchie_expmap_edge(m, o->x, o->y, mv);
    f.v[PCHIE_FEAT_UNTRIED] = e == PCHIE_EDGE_UNKNOWN;
    f.v[PCHIE_FEAT_OPEN] = e == PCHIE_EDGE_OPEN;
    f.v[PCHIE_FEAT_BLOCKED] = e == PCHIE_EDGE_BLOCKED;
    f.v[PCHIE_FEAT_DANGER] = (o->danger_mask >> mv) & 1;
    f.v[PCHIE_FEAT_REVERSE] = mv == pchie_reverse_move(o->heading);
    const pchie_place *q = pchie_expmap_find(m, o->x + pchie_move_dx(mv), o->y + pchie_move_dy(mv));
    f.v[PCHIE_FEAT_NEW_PLACE] = (q == NULL || q->visits == 0);
    f.v[PCHIE_FEAT_CROWDED] = (q != NULL && q->visits >= 3);
    f.v[PCHIE_FEAT_TOWARD_GOAL] = goal_delta < 0;
    f.v[PCHIE_FEAT_AWAY_FROM_GOAL] = goal_delta > 0;
    return f;
}
int32_t pchie_weighted_score(const pchie_step_weights *w, const pchie_step_features *f) {
    int64_t s = w->bias;
    for (int i = 0; i < PCHIE_FEATURES; ++i) s += (int64_t)w->w[i] * f->v[i];
    if (s < 0) s = 0;
    if (s > PCHIE_Q20) s = PCHIE_Q20;
    return (int32_t)s;
}
pchie_step_weights pchie_rule_step_weights(void) {
    pchie_step_weights w;
    memset(&w, 0, sizeof w);
    w.bias = PCHIE_Q20 / 2;
    w.w[PCHIE_FEAT_UNTRIED] = PCHIE_Q20 / 8;
    w.w[PCHIE_FEAT_OPEN] = 0;
    w.w[PCHIE_FEAT_BLOCKED] = -PCHIE_Q20 / 2;
    w.w[PCHIE_FEAT_DANGER] = -PCHIE_Q20;
    w.w[PCHIE_FEAT_REVERSE] = -PCHIE_Q20 / 16;
    w.w[PCHIE_FEAT_NEW_PLACE] = PCHIE_Q20 / 8;
    w.w[PCHIE_FEAT_CROWDED] = -PCHIE_Q20 / 8;
    w.w[PCHIE_FEAT_TOWARD_GOAL] = PCHIE_Q20 / 4;
    w.w[PCHIE_FEAT_AWAY_FROM_GOAL] = -PCHIE_Q20 / 8;
    return w;
}
bool pchie_step_table_text(const pchie_step_weights *w, pchie_buf *o) {
    bool ok = pchie_buf_printf(o, "pchie.step_scorer.v1\nbias %d\n", (int)w->bias);
    for (int i = 0; ok && i < PCHIE_FEATURES; ++i) ok = pchie_buf_printf(o, "%s %d\n", pchie_feature_name(i), (int)w->w[i]);
    return ok;
}
void pchie_rule_step_sha256(char out[65]) {
    const pchie_step_weights w = pchie_rule_step_weights();
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_step_table_text(&w, &b);
    pchie_sha256_hex(cs(&b), b.len, out);
    pchie_buf_free(&b);
}
/* istream "key >> long long": whitespace-separated key, then a decimal (sign allowed); rest ignored. */
static bool parse_line(const char *s, size_t n, char *key, size_t kcap, long long *val) {
    size_t i = 0;
    while (i < n && is_ws(s[i])) ++i;
    const size_t k0 = i;
    while (i < n && !is_ws(s[i])) ++i;
    if (i == k0 || i - k0 >= kcap) return false;
    memcpy(key, s + k0, i - k0);
    key[i - k0] = 0;
    while (i < n && is_ws(s[i])) ++i;
    char num[64];
    size_t j = 0;
    if (i < n && (s[i] == '+' || s[i] == '-')) num[j++] = s[i++];
    const size_t d0 = j;
    while (i < n && s[i] >= '0' && s[i] <= '9' && j < sizeof num - 1) num[j++] = s[i++];
    if (j == d0) return false;
    if (i < n && s[i] >= '0' && s[i] <= '9') return false; /* absurdly long: overflow */
    num[j] = 0;
    errno = 0;
    *val = strtoll(num, NULL, 10);
    return errno != ERANGE;
}
void pchie_frozen_step_scorer_load(pchie_frozen_step_scorer *s, const char *text, size_t n, const char *pinned) {
    memset(s, 0, sizeof *s);
    s->w.bias = PCHIE_Q20 / 2;
    s->err = "";
    pchie_sha256_hex(text, n, s->sha);
    if (strcmp(s->sha, pinned) != 0) { s->err = "table does not match its pin"; return; }
    size_t i = 0;
    /* first line */
    size_t e = i;
    while (e < n && text[e] != '\n') ++e;
    if (n == 0 || e - i != strlen("pchie.step_scorer.v1") || memcmp(text, "pchie.step_scorer.v1", e - i) != 0) {
        s->err = "bad header";
        return;
    }
    i = e < n ? e + 1 : n;
    bool seen[PCHIE_FEATURES] = {false};
    bool bias = false;
    while (i < n) {
        e = i;
        while (e < n && text[e] != '\n') ++e;
        const size_t len = e - i;
        const char *line = text + i;
        i = e < n ? e + 1 : n;
        if (len == 0) continue;
        char key[64];
        long long val = 0;
        if (!parse_line(line, len, key, sizeof key, &val) || val < -((long long)PCHIE_Q20 * 4) || val > (long long)PCHIE_Q20 * 4) {
            s->err = "bad line";
            return;
        }
        if (!strcmp(key, "bias")) { s->w.bias = (int32_t)val; bias = true; continue; }
        int idx = -1;
        for (int f = 0; f < PCHIE_FEATURES; ++f)
            if (!strcmp(key, pchie_feature_name(f))) idx = f;
        if (idx < 0 || seen[idx]) { s->err = "unknown or repeated feature"; return; }
        seen[idx] = true;
        s->w.w[idx] = (int32_t)val;
    }
    for (int f = 0; f < PCHIE_FEATURES; ++f)
        if (!seen[f]) { s->err = "missing feature"; return; }
    if (!bias) { s->err = "missing bias"; return; }
    s->loaded = true;
}
int32_t pchie_enforce_prior_q20(int32_t prior, int32_t score) {
    if (prior <= 0) return 0;
    if (score < 0) score = 0;
    if (score > PCHIE_Q20) score = PCHIE_Q20;
    const int64_t v = ((int64_t)prior * ((int64_t)score + PCHIE_Q20)) >> 21;
    return (int32_t)(v < prior ? v : prior);
}

/* ---- Reflexion */
bool pchie_run_trace_push(pchie_run_trace *t, pchie_step_record r) {
    if (t->n == t->cap) {
        const size_t nc = t->cap ? t->cap * 2 : 64;
        pchie_step_record *p = realloc(t->steps, nc * sizeof *p);
        if (!p) return false;
        t->steps = p;
        t->cap = nc;
    }
    t->steps[t->n++] = r;
    return true;
}
void pchie_run_trace_free(pchie_run_trace *t) {
    free(t->steps);
    t->steps = NULL;
    t->n = t->cap = 0;
}
const char *pchie_lesson_kind_name(pchie_lesson_kind k) {
    switch (k) {
        case PCHIE_LESSON_PIT: return "pit";
        case PCHIE_LESSON_BUMP: return "bump";
        case PCHIE_LESSON_LOOP: return "loop";
        case PCHIE_LESSON_DOOR_STALL: return "door_stall";
        case PCHIE_LESSON_TIMEOUT: return "timeout";
    }
    return "?";
}
static const char *move_word(int m) {
    switch (m) {
        case PCHIE_NORTH: return "north";
        case PCHIE_EAST: return "east";
        case PCHIE_SOUTH: return "south";
        case PCHIE_WEST: return "west";
        case PCHIE_PICKUP: return "pick up";
        case PCHIE_USE: return "use";
    }
    return "?";
}
typedef struct { int32_t x, y; int a; uint32_t n, first; } tally3;
typedef struct { tally3 *v; size_t n, cap; } tallies;
static tally3 *tally_get(tallies *t, int32_t x, int32_t y, int a) {
    for (size_t i = 0; i < t->n; ++i)
        if (t->v[i].x == x && t->v[i].y == y && t->v[i].a == a) return &t->v[i];
    if (t->n == t->cap) {
        const size_t nc = t->cap ? t->cap * 2 : 32;
        tally3 *p = realloc(t->v, nc * sizeof *p);
        if (!p) return NULL;
        t->v = p;
        t->cap = nc;
    }
    t->v[t->n] = (tally3){x, y, a, 0, 0};
    return &t->v[t->n++];
}
static bool lesson_add(pchie_lessons *out, size_t *cap, pchie_lesson l, pchie_buf *text) {
    if (out->n == *cap) {
        const size_t nc = *cap ? *cap * 2 : 16;
        pchie_lesson *p = realloc(out->v, nc * sizeof *p);
        if (!p) return false;
        out->v = p;
        *cap = nc;
    }
    l.text = malloc(text->len + 1);
    if (!l.text) return false;
    memcpy(l.text, cs(text), text->len);
    l.text[text->len] = 0;
    out->v[out->n++] = l;
    text->len = 0;
    return true;
}
typedef struct { pchie_lesson l; size_t idx; } lesson_sort;
static int lesson_cmp(const void *pa, const void *pb) {
    const lesson_sort *a = pa, *b = pb;
#define CMPF(f) if (a->l.f != b->l.f) return a->l.f < b->l.f ? -1 : 1
    if ((int)a->l.kind != (int)b->l.kind) return (int)a->l.kind < (int)b->l.kind ? -1 : 1;
    CMPF(first_step);
    CMPF(x);
    CMPF(y);
    CMPF(move);
#undef CMPF
    return a->idx < b->idx ? -1 : (a->idx > b->idx); /* stable */
}
bool pchie_reflect(const pchie_run_trace *t, pchie_lessons *out) {
    out->v = NULL;
    out->n = 0;
    size_t cap = 0;
    tallies bumps = {0}, fuse = {0}, visits = {0};
    pchie_buf txt;
    pchie_buf_init(&txt);
    bool ok = true;
    for (uint32_t i = 0; ok && i < t->n; ++i) {
        const pchie_step_record *s = &t->steps[i];
        tally3 *v = tally_get(&visits, s->x, s->y, 0);
        if (!v) { ok = false; break; }
        if (v->n++ == 0) v->first = i;
        if (s->fell) {
            pchie_lesson l = {PCHIE_LESSON_PIT, s->x, s->y, s->action, 1, i, NULL};
            ok = pchie_buf_printf(&txt, "Stepping %s from (%d, %d) dropped me into a pit.", move_word(s->action), (int)s->x, (int)s->y) &&
                 lesson_add(out, &cap, l, &txt);
        }
        if (ok && s->action < PCHIE_MOVES && !s->succeeded) {
            tally3 *c = tally_get(&bumps, s->x, s->y, s->action);
            if (!c) ok = false;
            else if (c->n++ == 0) c->first = i;
        }
        if (ok && s->action == PCHIE_USE && !s->succeeded) {
            tally3 *c = tally_get(&fuse, s->x, s->y, s->action);
            if (!c) ok = false;
            else if (c->n++ == 0) c->first = i;
        }
    }
    for (size_t i = 0; ok && i < bumps.n; ++i) {
        const tally3 *c = &bumps.v[i];
        if (c->n < 2) continue;
        pchie_lesson l = {PCHIE_LESSON_BUMP, c->x, c->y, c->a, c->n, c->first, NULL};
        ok = pchie_buf_printf(&txt, "Moving %s from (%d, %d) is blocked; I bumped it %u times.", move_word(c->a), (int)c->x, (int)c->y,
                              (unsigned)c->n) &&
             lesson_add(out, &cap, l, &txt);
    }
    for (size_t i = 0; ok && i < visits.n; ++i) {
        const tally3 *c = &visits.v[i];
        if (c->n < 4) continue;
        pchie_lesson l = {PCHIE_LESSON_LOOP, c->x, c->y, -1, c->n, c->first, NULL};
        ok = pchie_buf_printf(&txt, "I came back to (%d, %d) %u times; next time I should leave it by a way I have not tried.",
                              (int)c->x, (int)c->y, (unsigned)c->n) &&
             lesson_add(out, &cap, l, &txt);
    }
    for (size_t i = 0; ok && i < fuse.n; ++i) {
        const tally3 *c = &fuse.v[i];
        if (c->n < 2) continue;
        pchie_lesson l = {PCHIE_LESSON_DOOR_STALL, c->x, c->y, c->a, c->n, c->first, NULL};
        ok = pchie_buf_printf(&txt, "Using the door at (%d, %d) failed %u times; I need the key before I try again.", (int)c->x,
                              (int)c->y, (unsigned)c->n) &&
             lesson_add(out, &cap, l, &txt);
    }
    if (ok && !t->reached_exit && t->step_budget > 0 && t->n >= t->step_budget) {
        pchie_lesson l = {PCHIE_LESSON_TIMEOUT, 0, 0, -1, (uint32_t)t->n, (uint32_t)t->n, NULL};
        ok = pchie_buf_printf(&txt, "I ran out of steps after %zu moves and %zu places without finding the exit.", t->n, visits.n) &&
             lesson_add(out, &cap, l, &txt);
    }
    if (ok && out->n > 1) {
        lesson_sort *srt = malloc(out->n * sizeof *srt);
        if (!srt) ok = false;
        else {
            for (size_t i = 0; i < out->n; ++i) { srt[i].l = out->v[i]; srt[i].idx = i; }
            qsort(srt, out->n, sizeof *srt, lesson_cmp);
            for (size_t i = 0; i < out->n; ++i) out->v[i] = srt[i].l;
            free(srt);
        }
    }
    free(bumps.v);
    free(fuse.v);
    free(visits.v);
    pchie_buf_free(&txt);
    if (!ok) pchie_lessons_free(out);
    return ok;
}
void pchie_lessons_free(pchie_lessons *l) {
    for (size_t i = 0; i < l->n; ++i) free(l->v[i].text);
    free(l->v);
    l->v = NULL;
    l->n = 0;
}
bool pchie_lesson_prompt_block(const pchie_lessons *l, size_t max_chars, pchie_buf *s) {
    const size_t base = s->len;
    if (!pchie_buf_append_str(s, "Lessons from my earlier runs:\n")) return false;
    for (size_t i = 0; i < l->n; ++i) {
        const size_t line = 2 + strlen(l->v[i].text) + 1;
        if (s->len - base + line > max_chars) break;
        if (!pchie_buf_append_str(s, "- ") || !pchie_buf_append_str(s, l->v[i].text) || !pchie_buf_append(s, "\n", 1)) return false;
    }
    return true;
}
/* Reflexion's own escape: quote, backslash and \n only. */
static bool lesson_escape(pchie_buf *o, const char *s) {
    for (; *s; ++s) {
        bool ok;
        if (*s == '"' || *s == '\\') { const char e[2] = {'\\', *s}; ok = pchie_buf_append(o, e, 2); }
        else if (*s == '\n') ok = pchie_buf_append(o, "\\n", 2);
        else ok = pchie_buf_append(o, s, 1);
        if (!ok) return false;
    }
    return true;
}
static bool lesson_body(pchie_buf *o, const char *run_id, const pchie_lesson *l, const char *prev) {
    return pchie_buf_append_str(o, "{\"format\":\"pchie.lesson.v1\",\"run\":\"") && lesson_escape(o, run_id) &&
           pchie_buf_printf(o, "\",\"kind\":\"%s\",\"x\":%d,\"y\":%d,\"move\":%d,\"count\":%u,\"first_step\":%u,\"text\":\"",
                            pchie_lesson_kind_name(l->kind), (int)l->x, (int)l->y, l->move, (unsigned)l->count,
                            (unsigned)l->first_step) &&
           lesson_escape(o, l->text) && pchie_buf_printf(o, "\",\"prev\":\"%s\"", prev);
}
bool pchie_lesson_ledger_append(const char *path, const char *run_id, const pchie_lessons *l, pchie_buf *err) {
    char head[65];
    size_t lines = 0;
    if (!pchie_lesson_ledger_verify(path, head, &lines, err)) return false;
    FILE *f = fopen(path, "ab");
    if (!f) { pchie_buf_append_str(err, "cannot open the lesson ledger"); return false; }
    bool ok = true;
    pchie_buf b;
    pchie_buf_init(&b);
    for (size_t i = 0; ok && i < l->n; ++i) {
        b.len = 0;
        ok = lesson_body(&b, run_id, &l->v[i], head);
        if (!ok) break;
        pchie_sha256_hex(cs(&b), b.len, head);
        ok = fwrite(cs(&b), 1, b.len, f) == b.len && fprintf(f, ",\"sha256\":\"%s\"}\n", head) > 0;
    }
    pchie_buf_free(&b);
    if (fclose(f) != 0) ok = false;
    return ok;
}
static bool contains(const uint8_t *hay, size_t n, const char *needle) {
    const size_t k = strlen(needle);
    if (k > n) return false;
    for (size_t i = 0; i + k <= n; ++i)
        if (!memcmp(hay + i, needle, k)) return true;
    return false;
}
bool pchie_lesson_ledger_verify(const char *path, char head[65], size_t *lines, pchie_buf *err) {
    memset(head, '0', 64);
    head[64] = 0;
    *lines = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return true;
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
        if (!ok || line.len == 0) continue;
        size_t p = (size_t)-1;
        for (size_t i = line.len >= tl ? line.len - tl + 1 : 0; i-- > 0;)
            if (!memcmp(line.data + i, tag, tl)) { p = i; break; }
        if (p == (size_t)-1 || line.len < p + tl + 66) { pchie_buf_append_str(err, "malformed lesson line"); ok = false; break; }
        char want[80], sha[65];
        snprintf(want, sizeof want, "\"prev\":\"%s\"", head);
        pchie_sha256_hex(line.data, p, sha);
        if (!contains(line.data, p, want) || memcmp(sha, line.data + p + tl, 64) != 0) {
            pchie_buf_printf(err, "lesson chain broken at line %zu", *lines + 1);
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

/* ---- FrozenDynamics */
typedef struct { pchie_kmap next; int64_t reward_sum; uint32_t count; } tally;
void pchie_dyn_trainer_init(pchie_dyn_trainer *t) { pchie_kmap_init(&t->seen, sizeof(tally)); }
void pchie_dyn_trainer_free(pchie_dyn_trainer *t) {
    for (size_t i = 0; i < t->seen.n; ++i) pchie_kmap_free(&((tally *)pchie_kmap_val(&t->seen, i))->next);
    pchie_kmap_free(&t->seen);
}
bool pchie_dyn_trainer_add(pchie_dyn_trainer *t, const pchie_transition *tr) {
    bool created = false;
    const ptrdiff_t i = pchie_kmap_upsert(&t->seen, tr->state, tr->action, &created);
    if (i < 0) return false;
    tally *s = pchie_kmap_val(&t->seen, (size_t)i);
    if (created) pchie_kmap_init(&s->next, sizeof(uint32_t));
    const ptrdiff_t j = pchie_kmap_upsert(&s->next, tr->next, 0, NULL);
    if (j < 0) return false;
    ++*(uint32_t *)pchie_kmap_val(&s->next, (size_t)j);
    s->reward_sum += tr->reward_q20;
    ++s->count;
    return true;
}
void pchie_frozen_dyn_init(pchie_frozen_dyn *f) {
    pchie_kmap_init(&f->table, sizeof(pchie_dyn_entry));
    pchie_kmap_init(&f->values, sizeof(int64_t));
    f->value_sweeps = 0;
    f->sha[0] = 0;
}
void pchie_frozen_dyn_free(pchie_frozen_dyn *f) {
    pchie_kmap_free(&f->table);
    pchie_kmap_free(&f->values);
}
static int64_t *value_at(const pchie_frozen_dyn *f, uint64_t s) {
    const ptrdiff_t i = pchie_kmap_find(&f->values, s, 0);
    return i < 0 ? NULL : (int64_t *)pchie_kmap_val(&f->values, (size_t)i);
}
bool pchie_frozen_dyn_canonical(const pchie_frozen_dyn *f, pchie_buf *o) {
    bool ok = pchie_buf_printf(o, "frozen_dynamics.v1|%zu", f->table.n);
    for (size_t i = 0; ok && i < f->table.n; ++i) {
        const pchie_dyn_entry *e = pchie_kmap_val(&f->table, i);
        ok = pchie_buf_printf(o, "|%llu,%d,%llu,%u,%d", (unsigned long long)f->table.keys[i].hi, (int)f->table.keys[i].lo,
                              (unsigned long long)e->next, (unsigned)e->count, (int)e->reward_q20);
    }
    ok = ok && pchie_buf_printf(o, "|values|%zu", f->values.n);
    for (size_t i = 0; ok && i < f->values.n; ++i)
        ok = pchie_buf_printf(o, "|%llu,%lld", (unsigned long long)f->values.keys[i].hi, (long long)*(int64_t *)pchie_kmap_val(&f->values, i));
    return ok;
}
static bool seal(pchie_frozen_dyn *f) {
    pchie_buf b;
    pchie_buf_init(&b);
    const bool ok = pchie_frozen_dyn_canonical(f, &b);
    pchie_sha256_hex(cs(&b), b.len, f->sha);
    pchie_buf_free(&b);
    return ok;
}
bool pchie_dyn_freeze(const pchie_dyn_trainer *t, const pchie_lookahead_cfg *vc, pchie_frozen_dyn *f) {
    pchie_frozen_dyn_init(f);
    for (size_t i = 0; i < t->seen.n; ++i) {
        const tally *s = pchie_kmap_val(&t->seen, i);
        pchie_dyn_entry e = {0, 0, 0};
        uint32_t best = 0;
        for (size_t j = 0; j < s->next.n; ++j) {
            const uint32_t c = *(const uint32_t *)pchie_kmap_val(&s->next, j);
            if (c > best) { best = c; e.next = s->next.keys[j].hi; }
        }
        e.count = s->count;
        e.reward_q20 = (int32_t)(s->reward_sum / (int64_t)s->count);
        const ptrdiff_t k = pchie_kmap_upsert(&f->table, t->seen.keys[i].hi, t->seen.keys[i].lo, NULL);
        if (k < 0) return false;
        *(pchie_dyn_entry *)pchie_kmap_val(&f->table, (size_t)k) = e;
    }
    for (size_t i = 0; i < f->table.n; ++i) {
        const pchie_dyn_entry *e = pchie_kmap_val(&f->table, i);
        const uint64_t st = f->table.keys[i].hi, nx = e->next;
        if (pchie_kmap_upsert(&f->values, st, 0, NULL) < 0 || pchie_kmap_upsert(&f->values, nx, 0, NULL) < 0) return false;
    }
    for (uint32_t sweep = 0; sweep < 4096; ++sweep) {
        bool changed = false;
        for (size_t i = 0; i < f->values.n; ++i) {
            const uint64_t st = f->values.keys[i].hi;
            int64_t best = 0;
            bool any = false;
            for (uint32_t a = 0; a < vc->actions; ++a) {
                const ptrdiff_t k = pchie_kmap_find(&f->table, st, (uint8_t)a);
                if (k < 0) continue;
                const pchie_dyn_entry *e = pchie_kmap_val(&f->table, (size_t)k);
                if (e->next == st) continue;
                const int64_t tail = e->reward_q20 >= (1 << 20) ? 0 : *value_at(f, e->next) * vc->discount_num / vc->discount_den;
                const int64_t q = (int64_t)e->reward_q20 - vc->step_cost_q20 + tail;
                if (!any || q > best) best = q;
                any = true;
            }
            if (best < 0) best = 0;
            int64_t *v = pchie_kmap_val(&f->values, i);
            if (best != *v) { *v = best; changed = true; }
        }
        f->value_sweeps = sweep + 1;
        if (!changed) break;
    }
    return seal(f);
}
bool pchie_frozen_dyn_knows(const pchie_frozen_dyn *f, uint64_t state) {
    const size_t i = pchie_kmap_lower(&f->table, state, 0);
    return i < f->table.n && f->table.keys[i].hi == state;
}
bool pchie_frozen_dyn_predict(const pchie_frozen_dyn *f, uint64_t state, uint8_t action, pchie_dyn_entry *out) {
    const ptrdiff_t i = pchie_kmap_find(&f->table, state, action);
    if (i < 0) return false;
    *out = *(const pchie_dyn_entry *)pchie_kmap_val(&f->table, (size_t)i);
    return true;
}
static int64_t leaf_value(const pchie_frozen_dyn *f, uint64_t s) {
    const int64_t *v = value_at(f, s);
    return v ? *v : 0;
}
static int64_t value_of(const pchie_frozen_dyn *f, uint64_t s, uint32_t depth, const pchie_lookahead_cfg *c, uint64_t *nodes);
static int64_t step_value(const pchie_frozen_dyn *f, uint64_t s, uint32_t a, uint32_t depth, const pchie_lookahead_cfg *c, uint64_t *nodes) {
    ++*nodes;
    pchie_dyn_entry e;
    if (!pchie_frozen_dyn_predict(f, s, (uint8_t)a, &e)) return c->untried_value_q20;
    if (e.next == s && e.reward_q20 <= 0) return (int64_t)e.reward_q20 - c->step_cost_q20 * 2;
    if (e.reward_q20 >= (1 << 20)) return (int64_t)e.reward_q20 - c->step_cost_q20;
    const int64_t tail = depth == 0 ? leaf_value(f, e.next) : value_of(f, e.next, depth, c, nodes);
    return (int64_t)e.reward_q20 - c->step_cost_q20 + tail * c->discount_num / c->discount_den;
}
static int64_t value_of(const pchie_frozen_dyn *f, uint64_t s, uint32_t depth, const pchie_lookahead_cfg *c, uint64_t *nodes) {
    if (depth == 0) return leaf_value(f, s);
    int64_t best = INT64_MIN;
    for (uint32_t a = 0; a < c->actions; ++a) {
        const int64_t v = step_value(f, s, a, depth - 1, c, nodes);
        if (v > best) best = v;
    }
    return best;
}
pchie_lookahead_choice pchie_frozen_dyn_best_action(const pchie_frozen_dyn *f, uint64_t state, const pchie_lookahead_cfg *c) {
    pchie_lookahead_choice r = {-1, 0, 0};
    const uint32_t rest = c->depth > 0 ? c->depth - 1 : 0;
    for (uint32_t a = 0; a < c->actions; ++a) {
        const int64_t v = step_value(f, state, a, rest, c, &r.nodes);
        if (r.action < 0 || v > r.value_q20) { r.action = (int)a; r.value_q20 = v; }
    }
    return r;
}
static bool num_field(const char *s, size_t n, unsigned long long *v) {
    char tmp[64];
    if (n == 0 || n >= sizeof tmp) {
        if (n == 0) return false;
        /* long fields: strtoull still decides; copy through a heap buffer */
        char *h = malloc(n + 1);
        if (!h) return false;
        memcpy(h, s, n);
        h[n] = 0;
        char *e = NULL;
        *v = strtoull(h, &e, 10);
        const bool ok = e && *e == 0;
        free(h);
        return ok;
    }
    memcpy(tmp, s, n);
    tmp[n] = 0;
    char *e = NULL;
    *v = strtoull(tmp, &e, 10);
    return e && *e == 0;
}
bool pchie_frozen_dyn_from_canonical(const char *text, size_t n, const char *pin, pchie_frozen_dyn *out, const char **err) {
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r')) --n;
    char sha[65];
    pchie_sha256_hex(text, n, sha);
    if (strcmp(sha, pin) != 0) { *err = "frozen dynamics do not match their pin"; return false; }
    /* split on '|' */
    size_t nf = 1;
    for (size_t i = 0; i < n; ++i) nf += text[i] == '|';
    size_t *fs = malloc(nf * sizeof *fs), *fl = malloc(nf * sizeof *fl);
    if (!fs || !fl) { free(fs); free(fl); *err = "out of memory"; return false; }
    size_t s = 0, k = 0;
    for (size_t i = 0; i <= n; ++i)
        if (i == n || text[i] == '|') { fs[k] = s; fl[k] = i - s; ++k; s = i + 1; }
    pchie_frozen_dyn d;
    pchie_frozen_dyn_init(&d);
    bool ok = false;
    unsigned long long cnt = 0;
    char *fld = NULL;
#define FIELD_IS(i, lit) (fl[i] == strlen(lit) && !memcmp(text + fs[i], lit, fl[i]))
#define FIELD_CSTR(i) (free(fld), fld = malloc(fl[i] + 1), fld ? (memcpy(fld, text + fs[i], fl[i]), fld[fl[i]] = 0, fld) : NULL)
    size_t i = 0;
    if (nf < 2 || !FIELD_IS(0, "frozen_dynamics.v1") || !num_field(text + fs[1], fl[1], &cnt)) { *err = "bad frozen dynamics header"; goto done; }
    i = 2;
    for (unsigned long long q = 0; q < cnt; ++q, ++i) {
        if (i >= nf) { *err = "truncated frozen dynamics"; goto done; }
        unsigned long long st = 0, a = 0, nx = 0, c = 0;
        long long r = 0;
        char tail = 0;
        const char *f = FIELD_CSTR(i);
        if (!f) { *err = "out of memory"; goto done; }
        if (sscanf(f, "%llu,%llu,%llu,%llu,%lld%c", &st, &a, &nx, &c, &r, &tail) != 5) { *err = "bad frozen dynamics entry"; goto done; }
        const ptrdiff_t at = pchie_kmap_upsert(&d.table, st, (uint8_t)a, NULL);
        if (at < 0) { *err = "out of memory"; goto done; }
        pchie_dyn_entry *e = pchie_kmap_val(&d.table, (size_t)at);
        e->next = nx;
        e->count = (uint32_t)c;
        e->reward_q20 = (int32_t)r;
    }
    if (i + 1 >= nf || !FIELD_IS(i, "values") || !num_field(text + fs[i + 1], fl[i + 1], &cnt)) { *err = "bad frozen dynamics values"; goto done; }
    i += 2;
    for (unsigned long long q = 0; q < cnt; ++q, ++i) {
        unsigned long long st = 0;
        long long v = 0;
        char tail = 0;
        const char *f = i < nf ? FIELD_CSTR(i) : NULL;
        if (i >= nf || !f || sscanf(f, "%llu,%lld%c", &st, &v, &tail) != 2) { *err = "bad frozen dynamics value"; goto done; }
        const ptrdiff_t at = pchie_kmap_upsert(&d.values, st, 0, NULL);
        if (at < 0) { *err = "out of memory"; goto done; }
        *(int64_t *)pchie_kmap_val(&d.values, (size_t)at) = v;
    }
    seal(&d);
    if (strcmp(d.sha, pin) != 0) { *err = "frozen dynamics did not round-trip"; goto done; }
    ok = true;
done:
#undef FIELD_IS
#undef FIELD_CSTR
    free(fld);
    free(fs);
    free(fl);
    if (ok) { pchie_frozen_dyn_free(out); *out = d; }
    else pchie_frozen_dyn_free(&d);
    return ok;
}

/* ---- Tree of Thoughts */
bool pchie_thought_copy(pchie_thought *d, const pchie_thought *s) {
    *d = *s;
    d->text = NULL;
    d->moves = NULL;
    const size_t tl = s->text ? strlen(s->text) : 0;
    d->text = malloc(tl + 1);
    d->moves = malloc(s->n_moves ? s->n_moves : 1);
    if (!d->text || !d->moves) { pchie_thought_free(d); return false; }
    if (tl) memcpy(d->text, s->text, tl);
    d->text[tl] = 0;
    if (s->n_moves) memcpy(d->moves, s->moves, s->n_moves);
    return true;
}
void pchie_thought_free(pchie_thought *t) {
    free(t->text);
    free(t->moves);
    t->text = NULL;
    t->moves = NULL;
    t->n_moves = 0;
}
bool pchie_thoughts_push(pchie_thoughts *l, pchie_thought *t) {
    if (l->n == l->cap) {
        const size_t nc = l->cap ? l->cap * 2 : 8;
        pchie_thought *p = realloc(l->v, nc * sizeof *p);
        if (!p) { pchie_thought_free(t); return false; }
        l->v = p;
        l->cap = nc;
    }
    l->v[l->n++] = *t;
    memset(t, 0, sizeof *t);
    return true;
}
void pchie_thoughts_free(pchie_thoughts *l) {
    for (size_t i = 0; i < l->n; ++i) pchie_thought_free(&l->v[i]);
    free(l->v);
    memset(l, 0, sizeof *l);
}
typedef struct { pchie_thought *kids; int32_t *slot; pchie_tot_evaluate_fn fn; void *ctx; } tot_job;
static bool tot_eval(void *ctx, int i) {
    tot_job *j = ctx;
    j->slot[i] = j->fn(j->ctx, &j->kids[i]);
    return true;
}
static int thought_rank(const void *pa, const void *pb) {
    const pchie_thought *a = pa, *b = pb;
    if (a->score_q20 != b->score_q20) return a->score_q20 > b->score_q20 ? -1 : 1;
    return a->id < b->id ? -1 : (a->id > b->id);
}
void pchie_tot_result_free(pchie_tot_result *r) {
    pchie_thought_free(&r->best);
    pchie_thoughts_free(&r->evaluated);
}
bool pchie_tot_run(const pchie_tot_cfg *cfg, const pchie_thought *root, pchie_tot_propose_fn propose, void *pctx,
                   pchie_tot_evaluate_fn evaluate, void *ectx, const pchie_dispatcher *jobs, pchie_tot_result *res) {
    memset(res, 0, sizeof *res);
    pchie_thoughts frontier = {0};
    pchie_thought r0;
    bool ok = pchie_thought_copy(&res->best, root) && pchie_thought_copy(&r0, root);
    if (ok) {
        r0.id = 0;
        ok = pchie_thoughts_push(&frontier, &r0);
    }
    uint32_t next_id = 1;
    bool have_best = false;
    for (uint32_t level = 0; ok && level < cfg->depth && frontier.n; ++level) {
        pchie_thoughts kids = {0};
        for (size_t f = 0; ok && f < frontier.n; ++f) {
            const pchie_thought *p = &frontier.v[f];
            pchie_thoughts got = {0};
            ok = propose(pctx, p, cfg->breadth, &got);
            while (got.n > cfg->breadth) pchie_thought_free(&got.v[--got.n]);
            for (size_t g = 0; ok && g < got.n; ++g) {
                got.v[g].id = next_id++;
                got.v[g].parent = p->id;
                got.v[g].depth = p->depth + 1;
                ok = pchie_thoughts_push(&kids, &got.v[g]);
            }
            pchie_thoughts_free(&got);
        }
        if (!ok || kids.n == 0) { pchie_thoughts_free(&kids); break; }
        int32_t *slot = calloc(kids.n, sizeof *slot);
        if (!slot) { ok = false; pchie_thoughts_free(&kids); break; }
        tot_job job = {kids.v, slot, evaluate, ectx};
        if (jobs && jobs->size(jobs->self) > 0) pchie_dispatch(jobs, (int)kids.n, tot_eval, &job);
        else for (size_t i = 0; i < kids.n; ++i) tot_eval(&job, (int)i);
        for (size_t i = 0; i < kids.n; ++i) kids.v[i].score_q20 = slot[i];
        free(slot);
        for (size_t i = 0; ok && i < kids.n; ++i) {
            pchie_thought c;
            ok = pchie_thought_copy(&c, &kids.v[i]) && pchie_thoughts_push(&res->evaluated, &c);
        }
        qsort(kids.v, kids.n, sizeof *kids.v, thought_rank); /* ids are unique: same order as the stable sort */
        while (kids.n > cfg->beam) pchie_thought_free(&kids.v[--kids.n]);
        const pchie_thought *top = &kids.v[0];
        if (ok && (!have_best || top->score_q20 > res->best.score_q20 ||
                   (top->score_q20 == res->best.score_q20 && top->depth > res->best.depth))) {
            pchie_thought_free(&res->best);
            ok = pchie_thought_copy(&res->best, top);
            have_best = true;
        }
        pchie_thoughts_free(&frontier);
        frontier = kids;
        ++res->levels;
    }
    pchie_thoughts_free(&frontier);
    pchie_buf b;
    pchie_buf_init(&b);
    ok = ok && pchie_buf_printf(&b, "tree_of_thoughts.v1|%u|%u|%u", (unsigned)cfg->breadth, (unsigned)cfg->depth, (unsigned)cfg->beam);
    for (size_t i = 0; ok && i < res->evaluated.n; ++i) {
        const pchie_thought *t = &res->evaluated.v[i];
        ok = pchie_buf_printf(&b, "|%u,%u,%s,%d", (unsigned)t->id, (unsigned)t->parent, t->text ? t->text : "", (int)t->score_q20);
    }
    ok = ok && pchie_buf_printf(&b, "|best=%u", (unsigned)res->best.id);
    pchie_sha256_hex(cs(&b), b.len, res->digest);
    pchie_buf_free(&b);
    return ok;
}

/* ---- ContextBudget */
int pchie_ascii_view_tokens(int cols, int rows) {
    if (cols <= 0 || rows <= 0) return 0;
    return (cols * rows + 1) / 2 + rows + 8;
}
pchie_context_plan pchie_context_plan_for(uint32_t ctx, int instruction_tokens, int answer_tokens) {
    pchie_context_plan p;
    memset(&p, 0, sizeof p);
    p.ctx = ctx;
    if (ctx == 1024) {
        p.views[0] = (pchie_view_slot){"fovea_forward", 32, 12};
        p.views[1] = (pchie_view_slot){"fovea_left", 32, 12};
        p.views[2] = (pchie_view_slot){"fovea_right", 32, 12};
    } else if (ctx == 2048) {
        p.views[0] = (pchie_view_slot){"forward", 40, 22};
        p.views[1] = (pchie_view_slot){"fovea_left", 32, 12};
        p.views[2] = (pchie_view_slot){"fovea_right", 32, 12};
    } else {
        return p;
    }
    p.n_views = 3;
    for (size_t i = 0; i < p.n_views; ++i) p.view_tokens += pchie_ascii_view_tokens(p.views[i].cols, p.views[i].rows);
    p.instruction_tokens = instruction_tokens;
    p.answer_tokens = answer_tokens;
    p.total_tokens = p.view_tokens + instruction_tokens + answer_tokens;
    p.fits = p.total_tokens <= (int)ctx;
    return p;
}
bool pchie_context_describe(const pchie_context_plan *p, pchie_buf *o) {
    bool ok = pchie_buf_printf(o, "ctx=%u views=", (unsigned)p->ctx);
    for (size_t i = 0; ok && i < p->n_views; ++i)
        ok = pchie_buf_printf(o, "%s%s:%dx%d", i ? "," : "", p->views[i].name, p->views[i].cols, p->views[i].rows);
    return ok && pchie_buf_printf(o, " view_tokens=%d total=%d fits=%s", p->view_tokens, p->total_tokens, p->fits ? "yes" : "no");
}

/* ---- ResearchFlags */
pchie_research_flags pchie_research_defaults(void) {
    pchie_research_flags f;
    memset(&f, 0, sizeof f);
    f.smt_binary = f.smt_sha = f.smt_lib = f.smt_lib_sha = "";
    f.step_scorer_mode = PCHIE_SCORER_RECORD;
    f.tot_breadth = 3;
    f.tot_depth = 2;
    f.lookahead_depth = 3;
    f.dynamics = f.dynamics_sha = f.log = f.lessons = "";
    f.ctx = 1024;
    return f;
}
bool pchie_research_any_on(const pchie_research_flags *f) {
    return f->go_explore || f->smt || f->smt_binary[0] || f->smt_sha[0] || f->smt_lib[0] || f->smt_lib_sha[0] || f->step_scorer ||
           f->tree_of_thoughts || f->reflexion || f->lookahead || f->dynamics[0] || f->dynamics_sha[0] || f->log[0] || f->lessons[0] ||
           f->ctx != 1024;
}
bool pchie_research_identity_line(const pchie_research_flags *f, pchie_buf *o) {
    const char *bin = !f->smt_binary[0] ? "-" : (!f->smt_sha[0] ? "set" : NULL);
    bool ok = pchie_buf_printf(o, "research.v2 go_explore=%d smt=%d smt_binary=", (int)f->go_explore, (int)f->smt);
    ok = ok && (bin ? pchie_buf_append_str(o, bin) : pchie_buf_printf(o, "%.16s", f->smt_sha));
    ok = ok && pchie_buf_printf(o, " step_scorer=%d step_scorer_mode=%s tot=%d tot_breadth=%u tot_depth=%u reflexion=%d lookahead=%d "
                                   "lookahead_depth=%u dynamics=",
                                (int)f->step_scorer, f->step_scorer_mode == PCHIE_SCORER_ENFORCE ? "enforce" : "record",
                                (int)f->tree_of_thoughts, (unsigned)f->tot_breadth, (unsigned)f->tot_depth, (int)f->reflexion,
                                (int)f->lookahead, (unsigned)f->lookahead_depth);
    ok = ok && (!f->dynamics[0] ? pchie_buf_append_str(o, "-") : pchie_buf_printf(o, "%.16s", f->dynamics_sha));
    return ok && pchie_buf_printf(o, " log=%s lessons=%s ctx=%u", f->log[0] ? "set" : "-", f->lessons[0] ? "set" : "-", (unsigned)f->ctx);
}
bool pchie_research_runner_clean(const pchie_research_flags *f) {
    if (pchie_research_any_on(f)) return false;
    const pchie_research_flags d = pchie_research_defaults();
    pchie_buf a, b;
    pchie_buf_init(&a);
    pchie_buf_init(&b);
    const bool ok = pchie_research_identity_line(f, &a) && pchie_research_identity_line(&d, &b) && a.len == b.len &&
                    !memcmp(a.data, b.data, a.len);
    pchie_buf_free(&a);
    pchie_buf_free(&b);
    return ok;
}
static bool starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
static const char *take(const char *a, const char *key) {
    const size_t k = strlen(key);
    return (!strncmp(a, key, k) && a[k] == '=') ? a + k + 1 : NULL;
}
static bool small_number(const char *v, unsigned long lo, unsigned long hi, uint32_t *out) {
    char *end = NULL;
    const unsigned long n = strtoul(v, &end, 10);
    if (!v[0] || !end || *end || n < lo || n > hi) return false;
    *out = (uint32_t)n;
    return true;
}
pchie_research_parse_result pchie_research_parse_args(const char *const *args, size_t n) {
    pchie_research_parse_result r;
    r.flags = pchie_research_defaults();
    r.ok = true;
    r.err[0] = 0;
#define FAIL(...) do { r.ok = false; snprintf(r.err, sizeof r.err, __VA_ARGS__); return r; } while (0)
    for (size_t i = 0; i < n; ++i) {
        const char *a = args[i], *v;
        if (!a || !starts(a, "--research-")) continue;
        if (!strcmp(a, "--research-go-explore")) r.flags.go_explore = true;
        else if (!strcmp(a, "--research-smt")) r.flags.smt = true;
        else if ((v = take(a, "--research-smt-binary"))) {
            if (!v[0]) FAIL("--research-smt-binary needs a path");
            r.flags.smt = true;
            r.flags.smt_binary = v;
        } else if ((v = take(a, "--research-smt-sha"))) {
            if (strlen(v) != 64) FAIL("bad --research-smt-sha (want 64 hex digits)");
            r.flags.smt_sha = v;
        } else if ((v = take(a, "--research-smt-lib-sha"))) {
            if (strlen(v) != 64) FAIL("bad --research-smt-lib-sha (want 64 hex digits)");
            r.flags.smt_lib_sha = v;
        } else if ((v = take(a, "--research-smt-lib"))) {
            if (!v[0]) FAIL("--research-smt-lib needs a path");
            r.flags.smt_lib = v;
        } else if (!strcmp(a, "--research-step-scorer")) r.flags.step_scorer = true;
        else if ((v = take(a, "--research-step-scorer"))) {
            if (!strcmp(v, "record")) r.flags.step_scorer_mode = PCHIE_SCORER_RECORD;
            else if (!strcmp(v, "enforce")) r.flags.step_scorer_mode = PCHIE_SCORER_ENFORCE;
            else FAIL("bad --research-step-scorer (want record|enforce)");
            r.flags.step_scorer = true;
        } else if (!strcmp(a, "--research-tree-of-thoughts")) r.flags.tree_of_thoughts = true;
        else if ((v = take(a, "--research-tot-breadth"))) {
            if (!small_number(v, 1, 8, &r.flags.tot_breadth)) FAIL("bad --research-tot-breadth (1..8)");
        } else if ((v = take(a, "--research-tot-depth"))) {
            if (!small_number(v, 1, 6, &r.flags.tot_depth)) FAIL("bad --research-tot-depth (1..6)");
        } else if (!strcmp(a, "--research-reflexion")) r.flags.reflexion = true;
        else if (!strcmp(a, "--research-lookahead")) r.flags.lookahead = true;
        else if ((v = take(a, "--research-lookahead"))) {
            if (!small_number(v, 1, 6, &r.flags.lookahead_depth)) FAIL("bad --research-lookahead (1..6)");
            r.flags.lookahead = true;
        } else if ((v = take(a, "--research-dynamics-sha"))) {
            if (strlen(v) != 64) FAIL("bad --research-dynamics-sha (want 64 hex digits)");
            r.flags.dynamics_sha = v;
        } else if ((v = take(a, "--research-dynamics"))) {
            if (!v[0]) FAIL("--research-dynamics needs a path");
            r.flags.dynamics = v;
        } else if ((v = take(a, "--research-log"))) {
            if (!v[0]) FAIL("--research-log needs a path");
            r.flags.log = v;
        } else if ((v = take(a, "--research-lessons"))) {
            if (!v[0]) FAIL("--research-lessons needs a path");
            r.flags.lessons = v;
        } else if ((v = take(a, "--research-ctx"))) {
            if (!strcmp(v, "1024")) r.flags.ctx = 1024;
            else if (!strcmp(v, "2048")) r.flags.ctx = 2048;
            else FAIL("bad --research-ctx (want 1024|2048)");
        } else {
            FAIL("unknown research flag: %.400s", a);
        }
    }
    if (r.flags.lookahead && (!r.flags.dynamics[0] || !r.flags.dynamics_sha[0]))
        FAIL("--research-lookahead needs --research-dynamics and --research-dynamics-sha");
    if (r.flags.smt_binary[0] && !r.flags.smt_sha[0]) FAIL("--research-smt-binary needs --research-smt-sha");
    if (!r.flags.smt_lib[0] != !r.flags.smt_lib_sha[0]) FAIL("--research-smt-lib and --research-smt-lib-sha go together");
    if (r.flags.smt_lib[0] && !r.flags.smt_binary[0]) FAIL("--research-smt-lib needs --research-smt-binary");
    if (r.flags.reflexion && !r.flags.lessons[0]) FAIL("--research-reflexion needs --research-lessons");
#undef FAIL
    return r;
}
