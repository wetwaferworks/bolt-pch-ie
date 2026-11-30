/* Bolt PCHIE (C port) - RunCompare: parse [RLON] logs and judge Planner comparison / Query-before-plan.
 * Port of include/pchie/rl/RunCompare.h (7227c05). Post-hoc reading of finished logs only.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/run_compare.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *dup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}
static char *dup_s(const char *s) { return dup_n(s, s ? strlen(s) : 0); }

static void kv_free(pchie_rlon_kv *m) {
    if (!m) return;
    for (size_t i = 0; i < m->n; ++i) {
        free(m->keys[i]);
        free(m->vals[i]);
    }
    free(m->keys);
    free(m->vals);
    memset(m, 0, sizeof *m);
}
static bool kv_grow(pchie_rlon_kv *m) {
    size_t cap = m->cap ? m->cap * 2 : 16;
    char **k = (char **)realloc(m->keys, cap * sizeof *k);
    char **v = (char **)realloc(m->vals, cap * sizeof *v);
    if (!k || !v) {
        if (k) m->keys = k;
        if (v) m->vals = v;
        return false;
    }
    m->keys = k;
    m->vals = v;
    m->cap = cap;
    return true;
}
static size_t kv_find(const pchie_rlon_kv *m, const char *k, size_t kn) {
    for (size_t i = 0; i < m->n; ++i)
        if (strlen(m->keys[i]) == kn && memcmp(m->keys[i], k, kn) == 0) return i;
    return (size_t)-1;
}
static bool kv_set(pchie_rlon_kv *m, const char *k, size_t kn, const char *v, size_t vn) {
    size_t i = kv_find(m, k, kn);
    char *nv = dup_n(v, vn);
    if (!nv) return false;
    if (i != (size_t)-1) {
        free(m->vals[i]);
        m->vals[i] = nv;
        return true;
    }
    if (m->n == m->cap && !kv_grow(m)) {
        free(nv);
        return false;
    }
    char *nk = dup_n(k, kn);
    if (!nk) {
        free(nv);
        return false;
    }
    m->keys[m->n] = nk;
    m->vals[m->n] = nv;
    m->n++;
    return true;
}
static bool kv_append_word(pchie_rlon_kv *m, const char *k, const char *tok, size_t tn) {
    size_t i = kv_find(m, k, strlen(k));
    if (i == (size_t)-1) return true; /* C++ only appends when last is set, which is a key already in the map */
    size_t old = strlen(m->vals[i]);
    char *nv = (char *)realloc(m->vals[i], old + 1 + tn + 1);
    if (!nv) return false;
    nv[old] = ' ';
    memcpy(nv + old + 1, tok, tn);
    nv[old + 1 + tn] = '\0';
    m->vals[i] = nv;
    return true;
}

/* key=value tokens separated by spaces. A token without '=' belongs to the previous value ("err=step budget"). */
static void parse_kv(pchie_rlon_kv *m, const char *s, size_t n) {
    const char *p = s, *end = s + n;
    char *last = NULL;
    while (p < end) {
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end) break;
        const char *ts = p;
        while (p < end && !isspace((unsigned char)*p)) p++;
        size_t tn = (size_t)(p - ts);
        const char *eq = NULL;
        for (size_t i = 0; i < tn; ++i)
            if (ts[i] == '=') {
                eq = ts + i;
                break;
            }
        if (!eq || eq == ts) {
            if (last) kv_append_word(m, last, ts, tn);
            continue;
        }
        size_t kn = (size_t)(eq - ts);
        if (!kv_set(m, ts, kn, eq + 1, tn - kn - 1)) continue;
        free(last);
        last = dup_n(ts, kn);
    }
    free(last);
}

void pchie_rlon_run_init(pchie_rlon_run *r) { memset(r, 0, sizeof *r); }
void pchie_rlon_run_free(pchie_rlon_run *r) {
    if (!r) return;
    kv_free(&r->start);
    kv_free(&r->flags);
    kv_free(&r->result);
    kv_free(&r->tokens);
    kv_free(&r->stats);
    kv_free(&r->g5);
    memset(r, 0, sizeof *r);
}
const char *pchie_rlon_get(const pchie_rlon_kv *m, const char *k) {
    if (!m || !k) return "";
    size_t i = kv_find(m, k, strlen(k));
    return i == (size_t)-1 ? "" : m->vals[i];
}
int64_t pchie_rlon_num(const pchie_rlon_kv *m, const char *k, int64_t dflt) {
    const char *v = pchie_rlon_get(m, k);
    if (!v || !v[0]) return dflt;
    char *e = NULL;
    long long x = strtoll(v, &e, 10);
    return (e && *e == 0) ? (int64_t)x : dflt;
}
bool pchie_rlon_complete(const pchie_rlon_run *r) {
    return r && r->have_start && r->have_result && r->have_tokens && r->have_stats && r->have_g5;
}
const char *pchie_rlon_label(const pchie_rlon_run *r) { return r ? pchie_rlon_get(&r->start, "label") : ""; }
int64_t pchie_rlon_progress(const pchie_rlon_run *r) {
    if (!r) return -1;
    if (strcmp(pchie_rlon_get(&r->result, "maze"), "stageb") == 0)
        return pchie_rlon_num(&r->result, "door0", 0) + pchie_rlon_num(&r->result, "door1", 0) +
               2 * pchie_rlon_num(&r->result, "exit", 0);
    int64_t s = pchie_rlon_num(&r->result, "bfs_start", -1), rem = pchie_rlon_num(&r->result, "bfs_remaining_posthoc", -1);
    return (s < 0 || rem < 0) ? -1 : s - rem;
}

void pchie_parse_rlon_log(const char *text, pchie_rlon_run *out) {
    pchie_rlon_run_free(out);
    pchie_rlon_run_init(out);
    if (!text) return;
    const char *p = text;
    while (*p) {
        const char *ls = p;
        while (*p && *p != '\n') p++;
        size_t ln = (size_t)(p - ls);
        if (*p == '\n') p++;
        if (ln && ls[ln - 1] == '\r') ln--;
        static const char pref[] = "[RLON] ";
        if (ln < sizeof pref - 1 || memcmp(ls, pref, sizeof pref - 1) != 0) continue;
        const char *rest = ls + (sizeof pref - 1);
        size_t rn = ln - (sizeof pref - 1);
        const char *sp = memchr(rest, ' ', rn);
        if (!sp) continue;
        size_t kn = (size_t)(sp - rest);
        const char *body = sp + 1;
        size_t bn = rn - kn - 1;
        if (kn == 5 && memcmp(rest, "start", 5) == 0) {
            const char *a = NULL;
            for (size_t i = 0; i + 7 <= bn; ++i)
                if (memcmp(body + i, "flags={", 7) == 0) {
                    a = body + i;
                    break;
                }
            const char *b = NULL;
            if (a) {
                const char *from = a;
                const char *end = body + bn;
                for (const char *q = from; q < end; ++q)
                    if (*q == '}') {
                        b = q;
                        break;
                    }
            }
            if (a && b) {
                parse_kv(&out->flags, a + 7, (size_t)(b - (a + 7)));
                /* rest = before flags={ + after } */
                pchie_buf tmp;
                pchie_buf_init(&tmp);
                pchie_buf_append(&tmp, body, (size_t)(a - body));
                pchie_buf_append(&tmp, b + 1, (size_t)((body + bn) - (b + 1)));
                parse_kv(&out->start, (const char *)tmp.data, tmp.len);
                pchie_buf_free(&tmp);
            } else {
                parse_kv(&out->start, body, bn);
            }
            out->have_start = true;
        } else if (kn == 6 && memcmp(rest, "result", 6) == 0) {
            parse_kv(&out->result, body, bn);
            out->have_result = true;
        } else if (kn == 6 && memcmp(rest, "tokens", 6) == 0) {
            parse_kv(&out->tokens, body, bn);
            out->have_tokens = true;
        } else if (kn == 5 && memcmp(rest, "stats", 5) == 0) {
            parse_kv(&out->stats, body, bn);
            out->have_stats = true;
        } else if (kn == 2 && memcmp(rest, "g5", 2) == 0) {
            parse_kv(&out->g5, body, bn);
            out->have_g5 = true;
        }
    }
}

void pchie_compare_verdict_init(pchie_compare_verdict *v) {
    memset(v, 0, sizeof *v);
    v->exit_code = 2;
}
void pchie_compare_verdict_free(pchie_compare_verdict *v) {
    if (!v) return;
    free(v->verdict);
    for (size_t i = 0; i < v->n_lines; ++i) free(v->lines[i]);
    free(v->lines);
    memset(v, 0, sizeof *v);
    v->exit_code = 2;
}
static bool v_push(pchie_compare_verdict *v, const char *s) {
    if (v->n_lines == v->cap_lines) {
        size_t cap = v->cap_lines ? v->cap_lines * 2 : 8;
        char **n = (char **)realloc(v->lines, cap * sizeof *n);
        if (!n) return false;
        v->lines = n;
        v->cap_lines = cap;
    }
    char *d = dup_s(s);
    if (!d) return false;
    v->lines[v->n_lines++] = d;
    return true;
}
static bool v_pushf(pchie_compare_verdict *v, const char *fmt, ...) PCHIE_PRINTF(2, 3);
static bool v_pushf(pchie_compare_verdict *v, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return v_push(v, buf);
}
static bool v_set_verdict(pchie_compare_verdict *v, const char *s) {
    free(v->verdict);
    v->verdict = dup_s(s);
    return v->verdict != NULL;
}

typedef struct {
    char **s;
    size_t n, cap;
} strlist;
static void sl_init(strlist *l) { memset(l, 0, sizeof *l); }
static void sl_free(strlist *l) {
    for (size_t i = 0; i < l->n; ++i) free(l->s[i]);
    free(l->s);
    memset(l, 0, sizeof *l);
}
static bool sl_push(strlist *l, const char *s) {
    if (l->n == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : 8;
        char **n = (char **)realloc(l->s, cap * sizeof *n);
        if (!n) return false;
        l->s = n;
        l->cap = cap;
    }
    char *d = dup_s(s);
    if (!d) return false;
    l->s[l->n++] = d;
    return true;
}
static bool sl_pushf(strlist *l, const char *fmt, ...) PCHIE_PRINTF(2, 3);
static bool sl_pushf(strlist *l, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return sl_push(l, buf);
}

static bool same_settings(const pchie_rlon_run *a, const pchie_rlon_run *b, strlist *why) {
    static const char *ks[] = {"maze", "steps", "budget", "ctx", "poison", "loop_guard"};
    bool ok = true;
    for (size_t i = 0; i < sizeof ks / sizeof ks[0]; ++i) {
        const char *k = ks[i];
        const char *av = pchie_rlon_get(&a->start, k), *bv = pchie_rlon_get(&b->start, k);
        if (strcmp(av, bv) != 0) {
            ok = false;
            sl_pushf(why, "setting differs: %s %s=%s %s=%s", k, pchie_rlon_label(a), av, pchie_rlon_label(b), bv);
        }
    }
    return ok;
}
static bool flag_is(const pchie_rlon_run *r, const char *k, const char *want, strlist *why) {
    const char *got = pchie_rlon_get(&r->flags, k);
    if (strcmp(got, want) == 0) return true;
    sl_pushf(why, "%s: expected %s=%s, got %s", pchie_rlon_label(r), k, want, got[0] ? got : "(missing)");
    return false;
}
static bool common_ok(const pchie_rlon_run *r, const char *role, strlist *why) {
    if (!pchie_rlon_complete(r)) {
        sl_pushf(why, "%s log is incomplete (no result/tokens/stats/g5 line; cancelled or still running?)", role);
        return false;
    }
    bool ok = true;
    if (strcmp(pchie_rlon_get(&r->g5, "tuples_rehash"), "PASS") != 0) {
        ok = false;
        sl_pushf(why, "%s: g5 tuples_rehash is not PASS", role);
    }
    if (pchie_rlon_num(&r->g5, "live_pages_end", -1) != 0) {
        ok = false;
        sl_pushf(why, "%s: KV pages left live at the end", role);
    }
    return ok;
}
static const char *head8(const pchie_rlon_kv *m, const char *k, char buf[9]) {
    const char *v = pchie_rlon_get(m, k);
    size_t n = strlen(v);
    if (n > 8) n = 8;
    memcpy(buf, v, n);
    buf[n] = '\0';
    return buf;
}
static bool line_for(pchie_buf *o, const pchie_rlon_run *r, const char *role) {
    char act[9];
    pchie_buf_init(o);
    return pchie_buf_printf(o, "%s %s: exit=%s path=%s progress=%lld unique_cells=%s actions=%s forwards=%s oracle_calls=%s wall_s=%s",
                            role, pchie_rlon_label(r), pchie_rlon_get(&r->result, "exit"), pchie_rlon_get(&r->result, "path"),
                            (long long)pchie_rlon_progress(r), pchie_rlon_get(&r->result, "unique_cells"),
                            head8(&r->tokens, "actions_sha256", act), pchie_rlon_get(&r->stats, "model_forwards"),
                            pchie_rlon_get(&r->stats, "oracle_calls"), pchie_rlon_get(&r->stats, "wall_s"));
}
static void pct(int64_t a, int64_t b, char *out, size_t cap) {
    if (b <= 0) {
        snprintf(out, cap, "n/a");
        return;
    }
    snprintf(out, cap, "%.1f%%", 100.0 * (double)(a - b) / (double)b);
}

static void steal_why_invalid(pchie_compare_verdict *v, strlist *why, const char *header) {
    v_set_verdict(v, "INVALID");
    v_push(v, header);
    for (size_t i = 0; i < why->n; ++i) v_push(v, why->s[i]);
    v->valid = false;
    v->exit_code = 2;
}

void pchie_judge_l1_separation(const pchie_rlon_run *l1, const pchie_rlon_run *nul, const pchie_rlon_run *orc,
                               pchie_compare_verdict *out) {
    pchie_compare_verdict_free(out);
    pchie_compare_verdict_init(out);
    strlist why;
    sl_init(&why);
    bool ok = true;
    ok = common_ok(l1, "L1", &why) && ok;
    ok = common_ok(nul, "null", &why) && ok;
    ok = common_ok(orc, "oracle", &why) && ok;
    if (ok) {
        ok = same_settings(l1, nul, &why) && ok;
        ok = same_settings(l1, orc, &why) && ok;
        ok = flag_is(l1, "puct_model", "1", &why) && ok;
        ok = flag_is(l1, "puct_prior", "model", &why) && ok;
        ok = flag_is(l1, "puct_value", "model", &why) && ok;
        ok = flag_is(nul, "puct_prior", "model", &why) && ok;
        ok = flag_is(nul, "puct_value", "null", &why) && ok;
        ok = flag_is(orc, "puct_value", "oracle", &why) && ok;
        ok = flag_is(orc, "puct_prior", "current", &why) && ok;
        const pchie_rlon_run *rs[3] = {l1, nul, orc};
        for (int i = 0; i < 3; ++i) ok = flag_is(rs[i], "qbp", "0", &why) && ok;
        if (strcmp(pchie_rlon_get(&l1->start, "engaged"), "1") != 0 || strcmp(pchie_rlon_get(&nul->start, "engaged"), "1") != 0) {
            ok = false;
            sl_push(&why, "L1 and null must both run engaged=1");
        }
        if (strcmp(pchie_rlon_get(&orc->start, "engaged"), "0") != 0) {
            ok = false;
            sl_push(&why, "oracle reference must run engaged=0 (the official search path)");
        }
        if (pchie_rlon_num(&l1->stats, "oracle_calls", -1) != 0) {
            ok = false;
            sl_push(&why, "L1 made oracle calls; it must not use the BFS oracle in the tree");
        }
        if (pchie_rlon_progress(l1) < 0 || pchie_rlon_progress(nul) < 0 || pchie_rlon_progress(orc) < 0) {
            ok = false;
            sl_push(&why, "progress could not be read from a result line");
        }
    }
    if (!ok) {
        steal_why_invalid(out, &why, "planner comparison verdict: INVALID (runs cannot be compared)");
        sl_free(&why);
        return;
    }
    sl_free(&why);
    out->valid = true;
    const bool same_walk = strcmp(pchie_rlon_get(&l1->tokens, "actions_sha256"), pchie_rlon_get(&nul->tokens, "actions_sha256")) == 0;
    const int64_t pl = pchie_rlon_progress(l1), pn = pchie_rlon_progress(nul), po = pchie_rlon_progress(orc);
    const bool l1_exit = strcmp(pchie_rlon_get(&l1->result, "exit"), "1") == 0;
    const bool n_exit = strcmp(pchie_rlon_get(&nul->result, "exit"), "1") == 0;
    const bool beats = !same_walk && (pl > pn || (l1_exit && !n_exit));
    if (beats) {
        v_set_verdict(out, "SEPARATED");
        out->exit_code = 0;
    } else {
        v_set_verdict(out, same_walk ? "NO_SEPARATION_SAME_WALK" : "NO_SEPARATION_NOT_BETTER");
        out->stop_and_report = true;
        out->exit_code = 10;
    }
    v_pushf(out, "planner comparison verdict: %s (maze=%s steps=%s budget=%s)", out->verdict,
            pchie_rlon_get(&l1->start, "maze"), pchie_rlon_get(&l1->start, "steps"), pchie_rlon_get(&l1->start, "budget"));
    pchie_buf line;
    if (line_for(&line, l1, "L1    ")) v_push(out, pchie_buf_cstr(&line));
    pchie_buf_free(&line);
    if (line_for(&line, nul, "null  ")) v_push(out, pchie_buf_cstr(&line));
    pchie_buf_free(&line);
    if (line_for(&line, orc, "oracle")) v_push(out, pchie_buf_cstr(&line));
    pchie_buf_free(&line);
    v_pushf(out, "L1 progress %lld vs null %lld vs oracle %lld%s", (long long)pl, (long long)pn, (long long)po,
            same_walk ? "; L1 and null committed the same walk" : "; L1 and null walks differ");
    v_push(out, out->stop_and_report
                    ? "STOP AND REPORT: L1 did not beat null at this budget. Do not start a higher-budget run; report it first."
                    : "L1 beat null at this budget. Report it before choosing the next budget.");
}

void pchie_judge_l2_qbp(const pchie_rlon_run *seeded, const pchie_rlon_run *empty, const pchie_rlon_run *nul_seeded,
                        pchie_compare_verdict *out) {
    pchie_compare_verdict_free(out);
    pchie_compare_verdict_init(out);
    strlist why;
    sl_init(&why);
    bool ok = true;
    ok = common_ok(seeded, "L1 seeded", &why) && ok;
    ok = common_ok(empty, "L1 empty", &why) && ok;
    ok = common_ok(nul_seeded, "null seeded", &why) && ok;
    static const char kZero64[] = "0000000000000000000000000000000000000000000000000000000000000000";
    if (ok) {
        ok = same_settings(seeded, empty, &why) && ok;
        ok = same_settings(seeded, nul_seeded, &why) && ok;
        const pchie_rlon_run *rs[3] = {seeded, empty, nul_seeded};
        for (int i = 0; i < 3; ++i) {
            const pchie_rlon_run *r = rs[i];
            ok = flag_is(r, "qbp", "1", &why) && ok;
            ok = flag_is(r, "qbp_write", "0", &why) && ok;
            const char *head = pchie_rlon_get(&r->stats, "qbp_side_head");
            if (!head[0] || strcmp(head, kZero64) == 0) {
                ok = false;
                sl_pushf(&why, "%s: qbp_side_head is zero; L2 left no record on the scratch side chain", pchie_rlon_label(r));
            }
            if (pchie_rlon_num(&r->stats, "mem_q", -1) != pchie_rlon_num(&r->stats, "decisions", -1)) {
                ok = false;
                sl_pushf(&why, "%s: memory was not queried once per decision", pchie_rlon_label(r));
            }
        }
        ok = flag_is(seeded, "puct_model", "1", &why) && ok;
        ok = flag_is(empty, "puct_model", "1", &why) && ok;
        ok = flag_is(nul_seeded, "puct_value", "null", &why) && ok;
        if (pchie_rlon_num(&seeded->stats, "mem_hit", -1) <= 0) {
            ok = false;
            sl_push(&why, "L1 seeded: no memory hits; the seeded store was not used");
        }
        if (pchie_rlon_num(&empty->stats, "mem_hit", -1) != 0) {
            ok = false;
            sl_push(&why, "L1 empty: memory hits from a store that should be empty");
        }
    }
    if (!ok) {
        steal_why_invalid(out, &why, "query-before-plan verdict: INVALID (runs cannot be compared)");
        sl_free(&why);
        return;
    }
    sl_free(&why);
    out->valid = true;
    out->exit_code = 0;
    const bool changed =
        strcmp(pchie_rlon_get(&seeded->tokens, "actions_sha256"), pchie_rlon_get(&empty->tokens, "actions_sha256")) != 0;
    v_set_verdict(out, changed ? "L2_ENGAGED_WALK_CHANGED" : "L2_ENGAGED_WALK_UNCHANGED");
    v_pushf(out, "query-before-plan verdict: %s (maze=%s steps=%s budget=%s)", out->verdict,
            pchie_rlon_get(&seeded->start, "maze"), pchie_rlon_get(&seeded->start, "steps"),
            pchie_rlon_get(&seeded->start, "budget"));
    const pchie_rlon_run *rows[3] = {seeded, empty, nul_seeded};
    static const char *roles[3] = {"L1 seeded  ", "L1 empty   ", "null seeded"};
    for (int i = 0; i < 3; ++i) {
        const pchie_rlon_run *r = rows[i];
        pchie_buf line;
        char head[9];
        if (!line_for(&line, r, roles[i])) {
            pchie_buf_free(&line);
            continue;
        }
        pchie_buf_printf(&line, " mem_hit=%s/%s mem_rej=%s gate_fail_closed=%s qbp_side_head=%s",
                         pchie_rlon_get(&r->stats, "mem_hit"), pchie_rlon_get(&r->stats, "mem_q"),
                         pchie_rlon_get(&r->stats, "mem_rej"), pchie_rlon_get(&r->stats, "gate_fail_closed"),
                         head8(&r->stats, "qbp_side_head", head));
        v_push(out, pchie_buf_cstr(&line));
        pchie_buf_free(&line);
    }
    char pbuf[32];
    pct(pchie_rlon_num(&seeded->stats, "model_forwards", -1), pchie_rlon_num(&empty->stats, "model_forwards", -1), pbuf,
        sizeof pbuf);
    v_pushf(out, "L1 seeded vs empty: progress %lld vs %lld, model forwards %s vs %s (%s)",
            (long long)pchie_rlon_progress(seeded), (long long)pchie_rlon_progress(empty),
            pchie_rlon_get(&seeded->stats, "model_forwards"), pchie_rlon_get(&empty->stats, "model_forwards"), pbuf);
    v_push(out, changed ? "Memory hits changed the committed walk (hits are prior boosts after the gate and legality checks, never a bypass)."
                        : "Memory hits were used as proposals but did not change the committed walk at this budget.");
}

static void norm_path(const char *in, char *out, size_t cap) {
    size_t n = 0;
    for (const char *p = in; *p && n + 1 < cap; ++p) {
        char c = *p;
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[n++] = c;
    }
    while (n > 1 && out[n - 1] == '/') n--;
    out[n] = '\0';
}

bool pchie_mem_path_under_scratch(const char *root, const char *path, char *why, size_t why_cap) {
    char r[1024], p[1024], want[1100];
    norm_path(root ? root : "", r, sizeof r);
    norm_path(path ? path : "", p, sizeof p);
    snprintf(want, sizeof want, "%s/scratch/rl/mem/", r);
    if (!path || !path[0]) {
        if (why && why_cap) snprintf(why, why_cap, "empty store path");
        return false;
    }
    /* C++: p.find("/../") != npos || p.find("..") == 0 */
    if (strstr(p, "/../") != NULL || (p[0] == '.' && p[1] == '.')) {
        if (why && why_cap) snprintf(why, why_cap, "store path may not contain ..");
        return false;
    }
    if (strncmp(p, want, strlen(want)) != 0 || strlen(p) == strlen(want)) {
        if (why && why_cap) snprintf(why, why_cap, "store path must be under %s/scratch/rl/mem/", root);
        return false;
    }
    return true;
}
