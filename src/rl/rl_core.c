/* Bolt PCHIE (C port) - reasoning-layer building blocks (see rl.h). MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/rl.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- RlCommon ---- */
void pchie_rl_to_hex(const uint8_t *p, size_t n, char *out) {
    static const char k[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        out[2 * i] = k[(p[i] >> 4) & 0xF];
        out[2 * i + 1] = k[p[i] & 0xF];
    }
    out[2 * n] = '\0';
}
static int nib(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool pchie_rl_from_hex32(const char *hex, size_t len, uint8_t out[32]) {
    if (len != 64) return false;
    uint8_t t[32];
    for (size_t i = 0; i < 32; ++i) {
        const int hi = nib(hex[2 * i]), lo = nib(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false; /* the C++ leaves out[] partly written; callers drop the row */
        t[i] = (uint8_t)((hi << 4) | lo);
    }
    memcpy(out, t, 32);
    return true;
}
bool pchie_rl_json_escape(pchie_buf *o, const char *s) {
    bool ok = true;
    for (const unsigned char *p = (const unsigned char *)s; ok && *p; ++p) {
        switch (*p) {
            case '"': ok = pchie_buf_append_str(o, "\\\""); break;
            case '\\': ok = pchie_buf_append_str(o, "\\\\"); break;
            case '\b': ok = pchie_buf_append_str(o, "\\b"); break;
            case '\f': ok = pchie_buf_append_str(o, "\\f"); break;
            case '\n': ok = pchie_buf_append_str(o, "\\n"); break;
            case '\r': ok = pchie_buf_append_str(o, "\\r"); break;
            case '\t': ok = pchie_buf_append_str(o, "\\t"); break;
            default:
                if (*p < 0x20) ok = pchie_buf_printf(o, "\\u%04x", *p);
                else ok = pchie_buf_append(o, p, 1);
        }
    }
    return ok;
}
void pchie_rl_sha256(const void *p, size_t n, uint8_t out[32]) { pchie_sha256(p, n, out); }
bool pchie_rl_append_u32(pchie_buf *b, uint32_t v) {
    const uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    return pchie_buf_append(b, x, 4);
}
bool pchie_rl_append_i32(pchie_buf *b, int32_t v) { return pchie_rl_append_u32(b, (uint32_t)v); }

/* ---- RlSideChain ---- */
void pchie_rl_chain_reset(pchie_rl_side_chain *c) { memset(c, 0, sizeof *c); }
bool pchie_rl_chain_append(pchie_rl_side_chain *c, const void *p, size_t n) {
    pchie_sha256_ctx s;
    pchie_sha256_init(&s);
    pchie_sha256_update(&s, c->head, 32);
    if (p && n) pchie_sha256_update(&s, p, n);
    pchie_sha256_final(&s, c->head);
    ++c->length;
    return true;
}
static bool scratch_rl_path(const char *path) {
    return path && (strstr(path, "/scratch/rl/") || strstr(path, "\\scratch\\rl\\"));
}
bool pchie_rl_chain_append_jsonl(pchie_rl_side_chain *c, const char *path, const char *json_line, char *err, size_t err_cap) {
    if (err_cap) err[0] = '\0';
    if (!scratch_rl_path(path)) {
        snprintf(err, err_cap, "side chain log must live under scratch/rl/");
        return false;
    }
    FILE *f = fopen(path, "ab");
    if (!f) {
        snprintf(err, err_cap, "cannot open side chain log: %s", path);
        return false;
    }
    const size_t n = strlen(json_line);
    const bool ok = fwrite(json_line, 1, n, f) == n && fputc('\n', f) != EOF;
    const bool closed = fclose(f) == 0;
    if (!ok || !closed) {
        snprintf(err, err_cap, "write failed");
        return false;
    }
    return pchie_rl_chain_append(c, json_line, n);
}

/* ---- ForkScore ---- */
pchie_fork_score_config pchie_fork_score_from_flags(const pchie_rl_flags *f) {
    pchie_fork_score_config c = {f->fork_horizon, 4, f->fork_budget};
    return c;
}
bool pchie_may_step_back(pchie_chain_kind k, const char **err) {
    if (k == PCHIE_CHAIN_OFFICIAL) {
        *err = "step_back with the official chain is refused by construction";
        return false;
    }
    *err = "";
    return true;
}
void pchie_decision_tuple_init(pchie_decision_tuple *t) {
    memset(t, 0, sizeof *t);
    t->verifier_verdict = 0xFF;
}
void pchie_decision_tuple_free(pchie_decision_tuple *t) {
    free(t->options);
    free(t->distribution_q20);
    pchie_decision_tuple_init(t);
}
bool pchie_decision_tuple_canonical(const pchie_decision_tuple *t, pchie_buf *b) {
    b->len = 0;
    bool ok = pchie_buf_append(b, t->state_hash, 32) && pchie_rl_append_u32(b, (uint32_t)t->n_options);
    for (size_t i = 0; ok && i < t->n_options; ++i) ok = pchie_rl_append_i32(b, t->options[i]);
    ok = ok && pchie_rl_append_i32(b, t->decision) && pchie_rl_append_u32(b, (uint32_t)t->n_distribution);
    for (size_t i = 0; ok && i < t->n_distribution; ++i) ok = pchie_rl_append_i32(b, t->distribution_q20[i]);
    ok = ok && pchie_rl_append_i32(b, t->confidence_q20) && pchie_buf_append(b, t->weights_hash, 32) &&
         pchie_rl_append_i32(b, t->blank_control_decision) && pchie_buf_append(b, &t->verifier_verdict, 1);
    return ok;
}
bool pchie_seal_decision_tuple(const pchie_decision_tuple *t, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    const bool ok = pchie_decision_tuple_canonical(t, &b);
    if (ok) pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
    return ok;
}
bool pchie_tuple_rehashes_to(const pchie_decision_tuple *t, const uint8_t sealed[32]) {
    uint8_t s[32];
    return pchie_seal_decision_tuple(t, s) && memcmp(s, sealed, 32) == 0;
}
void pchie_fold_by_work_id(pchie_fork_work_item *it, size_t n) {
    for (size_t i = 1; i < n; ++i) { /* insertion sort: stable */
        const pchie_fork_work_item x = it[i];
        size_t j = i;
        while (j > 0 && x.work_id < it[j - 1].work_id) { it[j] = it[j - 1]; --j; }
        it[j] = x;
    }
}
uint64_t pchie_fold_digest(const pchie_fork_work_item *items, size_t n) {
    pchie_fork_work_item *c = n ? malloc(n * sizeof *c) : NULL;
    if (n && !c) return 0;
    if (n) memcpy(c, items, n * sizeof *c);
    pchie_fold_by_work_id(c, n);
    pchie_sha256_ctx s;
    pchie_sha256_init(&s);
    for (size_t i = 0; i < n; ++i) {
        uint8_t b[12];
        for (int k = 0; k < 8; ++k) b[k] = (uint8_t)(c[i].work_id >> (8 * k));
        const uint32_t v = (uint32_t)c[i].score_q20;
        b[8] = (uint8_t)v; b[9] = (uint8_t)(v >> 8); b[10] = (uint8_t)(v >> 16); b[11] = (uint8_t)(v >> 24);
        pchie_sha256_update(&s, b, 12);
    }
    uint8_t h[32];
    pchie_sha256_final(&s, h);
    free(c);
    uint64_t u = 0;
    for (int i = 0; i < 8; ++i) u |= (uint64_t)h[i] << (8 * i);
    return u;
}

/* ---- PlanMemory ---- */
bool pchie_situation_hash(const pchie_situation_key *k, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    bool ok = pchie_rl_append_u32(&b, k->task_id) && pchie_rl_append_u32(&b, (uint32_t)k->n_obs);
    for (size_t i = 0; ok && i < k->n_obs; ++i) ok = pchie_rl_append_i32(&b, k->obs_tokens[i]);
    ok = ok && pchie_buf_append(&b, k->belief_digest, 32) && pchie_buf_append(&b, k->weights_hash, 32) &&
         pchie_rl_append_u32(&b, k->domain_version);
    if (ok) pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
    return ok;
}
void pchie_memory_row_free(pchie_memory_row *r) { free(r->plan_fragment); r->plan_fragment = NULL; r->n_plan = 0; }
bool pchie_memory_row_hash(const uint8_t prev_head[32], const pchie_memory_row *r, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    bool ok = pchie_buf_append(&b, prev_head, 32) && pchie_buf_append(&b, r->situation_hash, 32) &&
              pchie_rl_append_u32(&b, (uint32_t)r->n_plan);
    for (size_t i = 0; ok && i < r->n_plan; ++i) ok = pchie_rl_append_i32(&b, r->plan_fragment[i]);
    ok = ok && pchie_buf_append(&b, r->provenance_run, 32) && pchie_buf_append(&b, &r->truth, 1);
    if (ok) pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
    return ok;
}
static bool truth_ok(const pchie_plan_memory *m, uint8_t t) {
    if (t == PCHIE_TRUTH_UNVERIFIED || t == PCHIE_TRUTH_REFUTED) return false;
    if (m->min_truth == PCHIE_MIN_TRUTH_HUMAN) return t == PCHIE_TRUTH_HUMAN;
    return t == PCHIE_TRUTH_SIM || t == PCHIE_TRUTH_HUMAN;
}
static bool push_row(pchie_plan_memory *m, pchie_memory_row *r) { /* takes r's fragment */
    if (m->n_rows == m->cap_rows) {
        const size_t cap = m->cap_rows ? m->cap_rows * 2 : 8;
        pchie_memory_row *v = realloc(m->rows, cap * sizeof *v);
        if (!v) return false;
        m->rows = v;
        m->cap_rows = cap;
    }
    m->rows[m->n_rows++] = *r;
    r->plan_fragment = NULL;
    r->n_plan = 0;
    return true;
}
/* grab(key): the C++ lambda; s and n get the value span (empty when missing). */
static void grab(const char *line, size_t len, const char *key, const char **s, size_t *n) {
    char k[64];
    snprintf(k, sizeof k, "\"%s\":", key);
    const size_t kl = strlen(k);
    *s = "";
    *n = 0;
    const char *p = NULL;
    for (size_t i = 0; i + kl <= len; ++i)
        if (memcmp(line + i, k, kl) == 0) { p = line + i; break; }
    if (!p) return;
    size_t at = (size_t)(p - line) + kl;
    if (at < len && line[at] == '"') {
        const char *e = memchr(line + at + 1, '"', len - at - 1);
        if (!e) return;
        *s = line + at + 1;
        *n = (size_t)(e - (line + at + 1));
        return;
    }
    for (size_t e = at; e < len; ++e)
        if (line[e] == ',' || line[e] == '}') { *s = line + at; *n = e - at; return; }
}
static int atoi_span(const char *s, size_t n) {
    char t[32];
    if (n >= sizeof t) n = sizeof t - 1;
    memcpy(t, s, n);
    t[n] = '\0';
    return atoi(t);
}
static const char *find_in(const char *line, size_t len, const char *needle, size_t from) {
    const size_t nl = strlen(needle);
    for (size_t i = from; i + nl <= len; ++i)
        if (memcmp(line + i, needle, nl) == 0) return line + i;
    return NULL;
}
static bool parse_row(const char *line, size_t len, pchie_memory_row *r, bool *oom) {
    const char *s;
    size_t n;
    grab(line, len, "situation_hash", &s, &n);
    if (!pchie_rl_from_hex32(s, n, r->situation_hash)) return false;
    grab(line, len, "provenance_run", &s, &n);
    if (!pchie_rl_from_hex32(s, n, r->provenance_run)) return false;
    grab(line, len, "row_hash", &s, &n);
    if (!pchie_rl_from_hex32(s, n, r->row_hash)) return false;
    grab(line, len, "chain_valid", &s, &n);
    r->chain_valid = n == 4 && memcmp(s, "true", 4) == 0;
    grab(line, len, "truth", &s, &n);
    r->truth = (uint8_t)atoi_span(s, n);
    pchie_memory_row_free(r);
    const char *fp = find_in(line, len, "\"plan_fragment\":[", 0);
    if (!fp) return false;
    fp = memchr(fp, '[', len - (size_t)(fp - line));
    const char *fe = memchr(fp, ']', len - (size_t)(fp - line));
    if (!fe) return false;
    const char *in = fp + 1;
    const size_t il = (size_t)(fe - in);
    if (il) {
        size_t cap = 1;
        for (size_t i = 0; i < il; ++i) cap += in[i] == ',';
        r->plan_fragment = malloc(cap * sizeof *r->plan_fragment);
        if (!r->plan_fragment) { *oom = true; return false; }
        size_t a = 0;
        for (size_t i = 0; i <= il; ++i) {
            if (i == il || in[i] == ',') {
                if (!(i == il && i == a)) r->plan_fragment[r->n_plan++] = (int32_t)atoi_span(in + a, i - a); /* getline drops a trailing empty piece */
                a = i + 1;
            }
        }
    }
    return true;
}
static void load(pchie_plan_memory *m, bool *oom) {
    m->load_ok = true;
    m->load_err[0] = '\0';
    m->n_rows = 0;
    memset(m->head, 0, 32);
    m->broken_link = false;
    FILE *f = fopen(m->path, "rb");
    if (!f) return; /* an empty store is fine */
    pchie_buf line;
    pchie_buf_init(&line);
    uint8_t prev[32] = {0};
    size_t lineno = 0;
    int c = 0;
    while (c != EOF) {
        line.len = 0;
        while ((c = fgetc(f)) != EOF && c != '\n') {
            const uint8_t ch = (uint8_t)c;
            if (!pchie_buf_append(&line, &ch, 1)) { *oom = true; goto out; }
        }
        if (line.len == 0) continue;
        ++lineno;
        pchie_memory_row r;
        memset(&r, 0, sizeof r);
        if (!parse_row((const char *)line.data, line.len, &r, oom)) {
            pchie_memory_row_free(&r);
            if (*oom) goto out;
            m->load_ok = false;
            snprintf(m->load_err, sizeof m->load_err, "parse error at row %zu", lineno);
            m->broken_link = true;
            goto out;
        }
        uint8_t expect[32];
        if (!pchie_memory_row_hash(prev, &r, expect)) { pchie_memory_row_free(&r); *oom = true; goto out; }
        if (memcmp(r.row_hash, expect, 32) != 0) {
            r.chain_valid = false;
            m->broken_link = true;
            m->load_ok = false;
            snprintf(m->load_err, sizeof m->load_err, "broken link at row %zu", lineno);
            if (!push_row(m, &r)) { pchie_memory_row_free(&r); *oom = true; }
            goto out;
        }
        r.chain_valid = true;
        memcpy(prev, r.row_hash, 32);
        memcpy(m->head, r.row_hash, 32);
        if (!push_row(m, &r)) { pchie_memory_row_free(&r); *oom = true; goto out; }
    }
out:
    pchie_buf_free(&line);
    fclose(f);
}
bool pchie_plan_memory_open(pchie_plan_memory *m, const char *path, pchie_min_truth min_truth) {
    memset(m, 0, sizeof *m);
    m->min_truth = min_truth;
    m->load_ok = true;
    const size_t n = strlen(path ? path : "") + 1;
    m->path = malloc(n);
    if (!m->path) return false;
    memcpy(m->path, path ? path : "", n);
    bool oom = false;
    load(m, &oom);
    return !oom;
}
void pchie_plan_memory_free(pchie_plan_memory *m) {
    for (size_t i = 0; i < m->n_rows; ++i) pchie_memory_row_free(&m->rows[i]);
    free(m->rows);
    free(m->path);
    memset(m, 0, sizeof *m);
}
bool pchie_plan_memory_query(pchie_plan_memory *m, const pchie_situation_key *key, const pchie_memory_row **out) {
    *out = NULL;
    uint8_t h[32];
    if (!pchie_situation_hash(key, h) || m->broken_link) { ++m->miss_count; return false; }
    for (size_t i = 0; i < m->n_rows; ++i) {
        const pchie_memory_row *r = &m->rows[i];
        if (memcmp(r->situation_hash, h, 32) != 0) continue;
        if (!r->chain_valid || !truth_ok(m, r->truth)) { ++m->miss_count; return false; }
        ++m->hit_count;
        m->has_last_hit = true;
        m->last_hit = i;
        *out = r;
        return true;
    }
    ++m->miss_count;
    return false;
}
static bool append_file(const pchie_plan_memory *m, const pchie_memory_row *r) {
    if (!scratch_rl_path(m->path)) return false;
    pchie_buf o;
    pchie_buf_init(&o);
    char a[65], b[65], c[65];
    pchie_rl_to_hex(r->situation_hash, 32, a);
    pchie_rl_to_hex(r->provenance_run, 32, b);
    pchie_rl_to_hex(r->row_hash, 32, c);
    bool ok = pchie_buf_printf(&o, "{\"situation_hash\":\"%s\",\"plan_fragment\":[", a);
    for (size_t i = 0; ok && i < r->n_plan; ++i) ok = pchie_buf_printf(&o, "%s%d", i ? "," : "", r->plan_fragment[i]);
    ok = ok && pchie_buf_printf(&o, "],\"provenance_run\":\"%s\",\"row_hash\":\"%s\",\"chain_valid\":%s,\"truth\":%d}\n", b, c,
                                r->chain_valid ? "true" : "false", (int)r->truth);
    FILE *f = ok ? fopen(m->path, "ab") : NULL;
    if (f) {
        ok = fwrite(o.data, 1, o.len, f) == o.len;
        ok = (fclose(f) == 0) && ok;
    } else {
        ok = false;
    }
    pchie_buf_free(&o);
    return ok;
}
bool pchie_plan_memory_append(pchie_plan_memory *m, const pchie_memory_row *in) {
    if (m->run_live) { m->last_append_refused = true; return false; }
    m->last_append_refused = false;
    if (m->broken_link) return false;
    pchie_memory_row r = *in;
    r.plan_fragment = NULL;
    if (in->n_plan) {
        r.plan_fragment = malloc(in->n_plan * sizeof *r.plan_fragment);
        if (!r.plan_fragment) return false;
        memcpy(r.plan_fragment, in->plan_fragment, in->n_plan * sizeof *r.plan_fragment);
    }
    r.chain_valid = true; /* the C++ sets it before hashing too; the body does not include it */
    if (!pchie_memory_row_hash(m->head, &r, r.row_hash) || !append_file(m, &r)) { pchie_memory_row_free(&r); return false; }
    uint8_t h[32];
    memcpy(h, r.row_hash, 32);
    if (!push_row(m, &r)) { pchie_memory_row_free(&r); return false; }
    memcpy(m->head, h, 32);
    return true;
}

/* ---- UntrustedTokens ---- */
bool pchie_rl_tokenize_untrusted(const pchie_untrusted_request *rq, int32_t **out, size_t *n, const char **err) {
    *out = NULL;
    *n = 0;
    *err = "";
    if (rq->parse_special) { *err = "tokenize_untrusted requires parse_special=false"; return false; }
    if (rq->add_bos) { *err = "tokenize_untrusted forbids BOS"; return false; }
    const size_t len = rq->text ? strlen(rq->text) : 0;
    if (len) {
        *out = malloc(len * sizeof **out);
        if (!*out) { *err = "out of memory"; return false; }
        for (size_t i = 0; i < len; ++i) (*out)[i] = (int32_t)(unsigned char)rq->text[i];
    }
    *n = len;
    return true;
}
