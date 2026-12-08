/* Bolt PCHIE (C port) - MJHEMI2 sample sets and verdicts. Port of src/hemispheres/SampleSet.cpp.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/hemi_set.h"
#include "pchie_c/pc_math.h"
#include "pchie_c/sha256.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t kMagic[8] = {'M', 'J', 'H', 'E', 'M', 'I', '2', 0};
#define KVERSION 2u

static int32_t to_bp(int32_t diff) { return (int32_t)(((int64_t)diff * 10000) / (int64_t)PCHIE_HEMI_PROB_ONE); }

uint32_t pchie_hemi_tally_judged(const pchie_hemi_tally *t) {
    return t->agree_right + t->agree_wrong + t->object_right + t->object_wrong;
}
uint32_t pchie_hemi_tally_judged_right(const pchie_hemi_tally *t) { return t->agree_right + t->object_right; }
uint32_t pchie_hemi_tally_judge_bp(const pchie_hemi_tally *t) {
    const uint32_t j = pchie_hemi_tally_judged(t);
    return j ? (uint32_t)((uint64_t)pchie_hemi_tally_judged_right(t) * 10000u / j) : 0u;
}

void pchie_hemi_header_default(pchie_hemi_header *h) {
    memset(h, 0, sizeof *h);
    h->pass = 1;
    h->actor_side = PCHIE_SIDE_LEFT;
    h->world = PCHIE_WORLD_GRID_MAZE;
    h->purpose = PCHIE_PURPOSE_LESSON;
}

void pchie_hemi_record_default(pchie_hemi_record *r) {
    memset(r, 0, sizeof *r);
    r->grade = PCHIE_GRADE_UNGRADED;
    r->verdict.reason = PCHIE_REASON_AGREE;
}

uint32_t pchie_hemi_pick(const uint16_t *probs, uint32_t n_actions, uint32_t legal) {
    uint32_t best = PCHIE_HEMI_MAX_ACTIONS;
    if (n_actions > PCHIE_HEMI_MAX_ACTIONS) return PCHIE_HEMI_MAX_ACTIONS;
    for (uint32_t a = 0; a < n_actions; ++a) {
        if (!(legal & (1u << a))) continue;
        if (best == PCHIE_HEMI_MAX_ACTIONS || probs[a] > probs[best]) best = a;
    }
    return best;
}

pchie_hemi_verdict pchie_hemi_judge(const uint16_t *p, uint32_t n_actions, uint32_t legal, uint32_t actor_move) {
    pchie_hemi_verdict v = {0, PCHIE_REASON_AGREE, 0, 0};
    uint32_t top = PCHIE_HEMI_MAX_ACTIONS, second = PCHIE_HEMI_MAX_ACTIONS;
    int32_t p_top = 0, p_second = 0, p_other = 0;
    bool any_other = false;
    if (n_actions > PCHIE_HEMI_MAX_ACTIONS) n_actions = PCHIE_HEMI_MAX_ACTIONS;
    for (uint32_t a = 0; a < n_actions; ++a) {
        if (!(legal & (1u << a))) continue;
        const int32_t q = p[a];
        if (top == PCHIE_HEMI_MAX_ACTIONS || q > p_top) { second = top; p_second = p_top; top = a; p_top = q; }
        else if (second == PCHIE_HEMI_MAX_ACTIONS || q > p_second) { second = a; p_second = q; }
    }
    if (second == PCHIE_HEMI_MAX_ACTIONS) p_second = 0;
    v.choice = (uint8_t)(top == PCHIE_HEMI_MAX_ACTIONS ? 0 : top);
    v.confidence_bp = (uint16_t)to_bp(p_top - p_second);
    if (actor_move >= n_actions || !(legal & (1u << actor_move))) {
        v.reason = PCHIE_REASON_ILLEGAL;
        v.score_bp = -10000;
        return v;
    }
    const int32_t p_actor = p[actor_move];
    for (uint32_t a = 0; a < n_actions; ++a) {
        if (a == actor_move || !(legal & (1u << a))) continue;
        if (!any_other || (int32_t)p[a] > p_other) p_other = p[a];
        any_other = true;
    }
    v.score_bp = (int16_t)to_bp(p_actor - p_other);
    if (top == actor_move) v.reason = PCHIE_REASON_AGREE;
    else if (v.confidence_bp < PCHIE_HEMI_UNSURE_BP) v.reason = PCHIE_REASON_UNSURE;
    else v.reason = PCHIE_REASON_PREFER_OTHER;
    return v;
}

bool pchie_hemi_to_q16(const float *logits, uint32_t n, uint32_t legal, uint16_t *out) {
    if (n == 0 || n > PCHIE_HEMI_MAX_ACTIONS) return false;
    double mx = -INFINITY;
    uint32_t best = PCHIE_HEMI_MAX_ACTIONS;
    for (uint32_t a = 0; a < PCHIE_HEMI_MAX_ACTIONS; ++a) out[a] = 0;
    for (uint32_t a = 0; a < n; ++a) {
        if (!(legal & (1u << a))) continue;
        if (!isfinite(logits[a])) return false;
        if (best == PCHIE_HEMI_MAX_ACTIONS || (double)logits[a] > mx) { mx = logits[a]; best = a; }
    }
    if (best == PCHIE_HEMI_MAX_ACTIONS) return false;
    double e[PCHIE_HEMI_MAX_ACTIONS] = {0}, sum = 0.0;
    for (uint32_t a = 0; a < n; ++a)
        if (legal & (1u << a)) { e[a] = pc_exp((double)logits[a] - mx); sum += e[a]; }
    uint32_t total = 0;
    for (uint32_t a = 0; a < n; ++a)
        if (legal & (1u << a)) { out[a] = (uint16_t)floor(e[a] / sum * (double)PCHIE_HEMI_PROB_ONE); total += out[a]; }
    if (total > PCHIE_HEMI_PROB_ONE) return false; /* cannot happen with a finite softmax; refuse rather than wrap */
    out[best] = (uint16_t)(out[best] + (PCHIE_HEMI_PROB_ONE - total));
    return true;
}

bool pchie_hemi_header_ok(const pchie_hemi_header *h) {
    if (h->pass != 1 && h->pass != 2) return false;
    if (h->actor_side > 1) return false;
    if (h->world < 1 || h->world > 3) return false;
    if (h->n_features < 1 || h->n_features > PCHIE_HEMI_MAX_FEATURES) return false;
    if (h->n_actions < 2 || h->n_actions > PCHIE_HEMI_MAX_ACTIONS) return false;
    if (h->purpose != 1 && h->purpose != 2) return false;
    return true;
}

static bool probs_ok(const uint16_t *p, uint32_t na) {
    uint32_t sum = 0;
    for (uint32_t a = 0; a < PCHIE_HEMI_MAX_ACTIONS; ++a) {
        if (a >= na && p[a] != 0) return false;
        sum += p[a];
    }
    return sum + na >= PCHIE_HEMI_PROB_ONE && sum <= PCHIE_HEMI_PROB_ONE + na;
}

bool pchie_hemi_record_ok(const pchie_hemi_header *h, const pchie_hemi_record *r) {
    if (!pchie_hemi_header_ok(h)) return false;
    if (r->actor_move >= h->n_actions || r->verdict.choice >= h->n_actions) return false;
    if (r->grade < 1 || r->grade > 3) return false;
    if (r->verdict.reason < 1 || r->verdict.reason > 4) return false;
    if (r->verdict.score_bp < -10000 || r->verdict.score_bp > 10000) return false;
    if (r->verdict.confidence_bp > 10000) return false;
    for (uint32_t f = h->n_features; f < PCHIE_HEMI_MAX_FEATURES; ++f)
        if (r->features[f] != 0) return false;
    return probs_ok(r->actor_probs, h->n_actions) && probs_ok(r->watcher_probs, h->n_actions);
}

void pchie_hemi_set_init(pchie_hemi_set *s, const pchie_hemi_header *h) {
    if (h) s->h = *h;
    else pchie_hemi_header_default(&s->h);
    s->r = NULL;
    s->n = s->cap = 0;
}

void pchie_hemi_set_free(pchie_hemi_set *s) {
    free(s->r);
    s->r = NULL;
    s->n = s->cap = 0;
}

static bool reserve(pchie_hemi_set *s, size_t cap) {
    if (cap <= s->cap) return true;
    pchie_hemi_record *p = (pchie_hemi_record *)realloc(s->r, cap * sizeof *p);
    if (!p) return false;
    s->r = p;
    s->cap = cap;
    return true;
}

bool pchie_hemi_set_copy(pchie_hemi_set *dst, const pchie_hemi_set *src) {
    pchie_hemi_set t;
    pchie_hemi_set_init(&t, &src->h);
    if (src->n && !reserve(&t, src->n)) return false;
    if (src->n) memcpy(t.r, src->r, src->n * sizeof *t.r);
    t.n = src->n;
    pchie_hemi_set_free(dst);
    *dst = t;
    return true;
}

bool pchie_hemi_set_add(pchie_hemi_set *s, const pchie_hemi_record *r, pchie_err *err) {
    if (!pchie_hemi_record_ok(&s->h, r)) { pchie_err_set(err, "record does not fit the header or is out of range"); return false; }
    if (s->n >= PCHIE_HEMI_MAX_RECORDS) { pchie_err_set(err, "too many records"); return false; }
    if (s->n) {
        const pchie_hemi_record *p = &s->r[s->n - 1];
        if (r->episode < p->episode || (r->episode == p->episode && r->step <= p->step)) {
            pchie_err_set(err, "records must be strictly increasing by (episode, step)");
            return false;
        }
    }
    if (s->n == s->cap && !reserve(s, s->cap ? s->cap * 2 : 64)) { pchie_err_set(err, "out of memory"); return false; }
    s->r[s->n++] = *r;
    return true;
}

pchie_hemi_tally pchie_hemi_set_tally(const pchie_hemi_set *s) {
    pchie_hemi_tally t;
    memset(&t, 0, sizeof t);
    for (size_t k = 0; k < s->n; ++k) {
        const pchie_hemi_record *r = &s->r[k];
        const uint32_t cleared = r->grade == PCHIE_GRADE_CLEARED, failed = r->grade == PCHIE_GRADE_NOT_YET;
        ++t.steps;
        t.cleared += cleared;
        t.not_yet += failed;
        if (r->verdict.reason == PCHIE_REASON_UNSURE) ++t.unsure;
        if (r->verdict.reason == PCHIE_REASON_AGREE) {
            t.agree_right += cleared;
            t.agree_wrong += failed;
        } else if (r->verdict.reason == PCHIE_REASON_PREFER_OTHER || r->verdict.reason == PCHIE_REASON_ILLEGAL) {
            t.object_right += failed;
            t.object_wrong += cleared;
        }
    }
    return t;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t get32(const uint8_t *p) { uint32_t v = 0; for (int i = 3; i >= 0; --i) v = (v << 8) | p[i]; return v; }
static uint64_t get64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; --i) v = (v << 8) | p[i]; return v; }

bool pchie_hemi_set_encode(const pchie_hemi_set *s, pchie_buf *out) {
    const pchie_hemi_header *h = &s->h;
    const uint32_t rb = PCHIE_HEMI_RECORD_FIXED + h->n_features + 4u * h->n_actions;
    const size_t total = (size_t)PCHIE_HEMI_HEADER_BYTES + s->n * rb + PCHIE_HEMI_TRAILER_BYTES;
    pchie_buf b;
    pchie_buf_init(&b);
    if (!pchie_buf_reserve(&b, total)) return false;
    memset(b.data, 0, total);
    b.len = total;
    uint8_t *p = b.data;
    memcpy(p, kMagic, 8);
    put16(p + 8, KVERSION);
    put16(p + 10, PCHIE_HEMI_HEADER_BYTES);
    put32(p + 12, h->round);
    p[16] = h->pass;
    p[17] = h->actor_side;
    p[18] = h->world;
    p[19] = h->n_features;
    p[20] = h->n_actions;
    p[21] = h->purpose;
    put64(p + 24, h->seed);
    memcpy(p + 32, h->actor, PCHIE_HEMI_FINGERPRINT);
    memcpy(p + 64, h->observer, PCHIE_HEMI_FINGERPRINT);
    put32(p + 96, (uint32_t)s->n);
    put32(p + 100, rb);
    uint8_t *q = p + PCHIE_HEMI_HEADER_BYTES;
    for (size_t k = 0; k < s->n; ++k) {
        const pchie_hemi_record *r = &s->r[k];
        put32(q, r->episode);
        put16(q + 4, r->step);
        q[6] = r->actor_move;
        q[7] = r->grade;
        q[8] = r->verdict.choice;
        q[9] = r->verdict.reason;
        put16(q + 10, (uint32_t)(uint16_t)r->verdict.score_bp);
        put16(q + 12, r->verdict.confidence_bp);
        q += PCHIE_HEMI_RECORD_FIXED;
        memcpy(q, r->features, h->n_features);
        q += h->n_features;
        for (uint32_t a = 0; a < h->n_actions; ++a, q += 2) put16(q, r->actor_probs[a]);
        for (uint32_t a = 0; a < h->n_actions; ++a, q += 2) put16(q, r->watcher_probs[a]);
    }
    pchie_sha256(b.data, total - PCHIE_HEMI_TRAILER_BYTES, b.data + total - PCHIE_HEMI_TRAILER_BYTES);
    pchie_buf_free(out);
    *out = b;
    return true;
}

bool pchie_hemi_set_parse(const uint8_t *buf, size_t len, pchie_hemi_set *out, pchie_err *err) {
    pchie_hemi_set_free(out);
    pchie_hemi_set_init(out, NULL);
    if (buf == NULL || len < (size_t)PCHIE_HEMI_HEADER_BYTES + PCHIE_HEMI_TRAILER_BYTES) { pchie_err_set(err, "too short"); return false; }
    if (memcmp(buf, kMagic, 8) != 0) { pchie_err_set(err, "not MJHEMI2"); return false; }
    if (get16(buf + 8) != KVERSION || get16(buf + 10) != PCHIE_HEMI_HEADER_BYTES) { pchie_err_set(err, "unknown version"); return false; }
    uint8_t sha[32];
    pchie_sha256(buf, len - PCHIE_HEMI_TRAILER_BYTES, sha);
    if (memcmp(sha, buf + len - PCHIE_HEMI_TRAILER_BYTES, 32) != 0) { pchie_err_set(err, "the seal does not match"); return false; }
    if (buf[22] || buf[23]) { pchie_err_set(err, "reserved bytes are not zero"); return false; }
    for (size_t k = 104; k < PCHIE_HEMI_HEADER_BYTES; ++k)
        if (buf[k]) { pchie_err_set(err, "reserved bytes are not zero"); return false; }
    pchie_hemi_header h;
    pchie_hemi_header_default(&h);
    h.round = get32(buf + 12);
    h.pass = buf[16];
    h.actor_side = buf[17];
    h.world = buf[18];
    h.n_features = buf[19];
    h.n_actions = buf[20];
    h.purpose = buf[21];
    h.seed = get64(buf + 24);
    memcpy(h.actor, buf + 32, PCHIE_HEMI_FINGERPRINT);
    memcpy(h.observer, buf + 64, PCHIE_HEMI_FINGERPRINT);
    if (!pchie_hemi_header_ok(&h)) { pchie_err_set(err, "header out of range"); return false; }
    const uint32_t n = get32(buf + 96), rb = get32(buf + 100);
    if (rb != PCHIE_HEMI_RECORD_FIXED + h.n_features + 4u * h.n_actions || n > PCHIE_HEMI_MAX_RECORDS) { pchie_err_set(err, "bad record size or count"); return false; }
    if ((uint64_t)len != (uint64_t)PCHIE_HEMI_HEADER_BYTES + (uint64_t)n * rb + PCHIE_HEMI_TRAILER_BYTES) { pchie_err_set(err, "length does not match"); return false; }
    pchie_hemi_set set;
    pchie_hemi_set_init(&set, &h);
    if (n && !reserve(&set, n)) { pchie_err_set(err, "out of memory"); return false; }
    const uint8_t *q = buf + PCHIE_HEMI_HEADER_BYTES;
    for (uint32_t i = 0; i < n; ++i) {
        pchie_hemi_record r;
        pchie_hemi_record_default(&r);
        r.episode = get32(q);
        r.step = (uint16_t)get16(q + 4);
        r.actor_move = q[6];
        r.grade = q[7];
        r.verdict.choice = q[8];
        r.verdict.reason = q[9];
        r.verdict.score_bp = (int16_t)(uint16_t)get16(q + 10);
        r.verdict.confidence_bp = (uint16_t)get16(q + 12);
        q += PCHIE_HEMI_RECORD_FIXED;
        memcpy(r.features, q, h.n_features);
        q += h.n_features;
        for (uint32_t a = 0; a < h.n_actions; ++a, q += 2) r.actor_probs[a] = (uint16_t)get16(q);
        for (uint32_t a = 0; a < h.n_actions; ++a, q += 2) r.watcher_probs[a] = (uint16_t)get16(q);
        if (!pchie_hemi_set_add(&set, &r, err)) { pchie_hemi_set_free(&set); return false; }
    }
    *out = set;
    return true;
}

bool pchie_hemi_set_save(const pchie_hemi_set *s, const char *path, uint8_t sha[32], pchie_err *err) {
    pchie_buf b, tmp;
    pchie_buf_init(&b);
    pchie_buf_init(&tmp);
    if (!pchie_hemi_set_encode(s, &b)) { pchie_err_set(err, "out of memory"); return false; }
    pchie_sha256(b.data, b.len, sha);
    bool ok = pchie_buf_append_str(&tmp, path) && pchie_buf_append_str(&tmp, ".new");
    if (!ok) { pchie_buf_free(&b); pchie_err_set(err, "out of memory"); return false; }
    const char *t = pchie_buf_cstr(&tmp);
    FILE *f = fopen(t, "wb");
    if (!f) { pchie_err_set(err, "cannot write %s", t); goto fail; }
    ok = fwrite(b.data, 1, b.len, f) == b.len;
    if (fclose(f) != 0 || !ok) { remove(t); pchie_err_set(err, "cannot write %s", t); goto fail; }
    remove(path);
    if (rename(t, path) != 0) { remove(t); pchie_err_set(err, "cannot rename to %s", path); goto fail; }
    pchie_buf_free(&b);
    pchie_buf_free(&tmp);
    return true;
fail:
    pchie_buf_free(&b);
    pchie_buf_free(&tmp);
    return false;
}
