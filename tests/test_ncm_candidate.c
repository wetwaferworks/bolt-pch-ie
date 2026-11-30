/* Bolt PCHIE (C port) - NcmCandidateGenerator: score then id, 16-token cap. Port of
 * tests/pchie_ncm_candidate_test.cpp, same output. Synthetic concepts are a LABELED UNIT-TEST FIXTURE ONLY; the
 * real-weight part loads the GGUF named by PCHIE_MODEL. */
#include "pchie_c/gguf.h"
#include "pchie_c/ncm.h"
#include "pchie_c/nemo_model.h"
#include "pchie_c/sha256.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[NCM] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static uint64_t fnv_bytes(const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) { h ^= (uint64_t)b[i]; h *= 1099511628211ULL; }
    return h;
}
static bool order_ok(const pchie_ncm_list *c) {
    for (size_t i = 1; i < c->n; ++i) {
        if (c->v[i - 1].score > c->v[i].score) continue;
        if (c->v[i - 1].score == c->v[i].score && c->v[i - 1].id < c->v[i].id) continue;
        return false;
    }
    return true;
}
/* NcmConcept(id, name, tokens, score) as a temporary */
static pchie_ncm_concept C(uint32_t id, const char *name, const int32_t *t, size_t n, double score) {
    pchie_ncm_concept c;
    pchie_ncm_concept_make(&c, id, name, t, n, score);
    return c;
}
static bool add(pchie_ncm_gen *g, pchie_ncm_concept c) {
    const bool ok = pchie_ncm_gen_add(g, &c);
    pchie_ncm_concept_free(&c);
    return ok;
}

static void test_concept_value_and_cap(void) {
    pchie_ncm_gen g0;
    pchie_ncm_gen_init(&g0);
    check(PCHIE_NCM_MAX_SPAN == 16 && pchie_ncm_gen_max_span(&g0) == 16, "max_span is 16 tokens");
    const int32_t t3[3] = {10, 11, 12};
    pchie_ncm_concept a = C(3, "latch", t3, 3, 0.5);
    check(a.id == 3 && strcmp(a.name, "latch") == 0 && a.n_tokens == 3 && a.score == 0.5,
          "NcmConcept stores id, name, tokens, score");
    check(a.tokens[0] == 10 && a.tokens[2] == 12, "token expansion of a concept is the stored span, in order");
    pchie_ncm_concept_free(&a);
    int32_t sev[17];
    for (int i = 0; i < 17; ++i) sev[i] = 7;
    pchie_ncm_gen g;
    pchie_ncm_gen_init(&g);
    check(add(&g, C(1, "ok16", sev, 16, 1.0)) == true, "add accepts a 16-token span (at the cap)");
    check(add(&g, C(2, "too_long", sev, 17, 2.0)) == false, "add rejects a 17-token span (over the cap)");
    check(add(&g, C(3, "empty", NULL, 0, 1.0)) == false, "add rejects an empty token span");
    const pchie_ncm_list *cs = &g.items;
    check(cs->n == 1 && cs->v[0].id == 1 && cs->v[0].n_tokens == 16, "candidates() keeps only the in-cap concept");
    pchie_ncm_gen_free(&g);
    pchie_ncm_gen_free(&g0);
}

static void test_score_then_id_and_ties(void) {
    pchie_ncm_gen g;
    pchie_ncm_gen_init(&g);
    const int32_t t1 = 1, t2 = 2, t3 = 3, t4 = 4;
    check(add(&g, C(5, "b", &t2, 1, 1.0)), "add id 5 score 1.0");
    check(add(&g, C(2, "a", &t1, 1, 1.0)), "add id 2 score 1.0 (tie)");
    check(add(&g, C(9, "c", &t3, 1, 2.0)), "add id 9 score 2.0");
    check(add(&g, C(1, "d", &t4, 1, 0.25)), "add id 1 score 0.25");
    const pchie_ncm_list *cs = &g.items;
    check(cs->n == 4, "four accepted concepts");
    check(cs->n == 4 && cs->v[0].id == 9 && cs->v[1].id == 2 && cs->v[2].id == 5 && cs->v[3].id == 1,
          "order is score descending, then id ascending (2 before 5 on a 1.0 tie)");
    check(order_ok(cs), "pairwise score-then-id order holds");
    pchie_ncm_gen_free(&g);
}

static void test_negative_nan_inf_and_empty_short(void) {
    pchie_ncm_gen g;
    pchie_ncm_gen_init(&g);
    const double nan_ = NAN, pinf = INFINITY, ninf = -INFINITY;
    const int32_t t1 = 1, t2 = 2, t3 = 3, t4 = 4, t5 = 5;
    check(add(&g, C(4, "neg", &t1, 1, -1.5)) == true, "add accepts a negative finite score");
    check(add(&g, C(3, "nan", &t2, 1, nan_)) == false, "add rejects a NaN score");
    check(add(&g, C(1, "pinf", &t3, 1, pinf)) == true, "add accepts +Inf (sorts first)");
    check(add(&g, C(2, "ninf", &t4, 1, ninf)) == true, "add accepts -Inf (sorts last)");
    check(add(&g, C(5, "zero", &t5, 1, 0.0)) == true, "add accepts score 0");
    const pchie_ncm_list *cs = &g.items;
    const bool ok = cs->n == 4 && cs->v[0].id == 1 && isinf(cs->v[0].score) && cs->v[0].score > 0 &&
                    cs->v[1].id == 5 && cs->v[1].score == 0.0 && cs->v[2].id == 4 && cs->v[2].score == -1.5 &&
                    cs->v[3].id == 2 && isinf(cs->v[3].score) && cs->v[3].score < 0;
    check(ok, "NaN dropped; +Inf first, then 0, then -1.5, then -Inf");
    check(order_ok(cs) || cs->n != 4, "finite/Inf order is score descending then id");
    pchie_ncm_gen empty;
    pchie_ncm_gen_init(&empty);
    check(empty.items.n == 0, "empty generator has no candidates");
    check(pchie_ncm_gen_propose_from_logits(&empty, NULL, 0, 8) == true, "propose_from_logits on empty logits succeeds");
    check(empty.items.n == 0, "empty logits yields no candidates");
    pchie_ncm_gen one;
    pchie_ncm_gen_init(&one);
    const float short_lg[1] = {0.75f};
    check(pchie_ncm_gen_propose_from_logits(&one, short_lg, 1, 0) == true, "propose_from_logits on a 1-logit vector succeeds");
    check(one.items.n == 1 && one.items.v[0].id == 0 && one.items.v[0].n_tokens == 1 && one.items.v[0].tokens[0] == 0 &&
              one.items.v[0].score == 0.75,
          "short input: one 1-token concept, id=0, score=logit");
    pchie_ncm_gen_free(&g); pchie_ncm_gen_free(&empty); pchie_ncm_gen_free(&one);
}

static void test_propose_from_logits_fixture(void) {
    const float lg[4] = {0.1f, 2.0f, 2.0f, -0.5f};
    pchie_ncm_gen a, b;
    pchie_ncm_gen_init(&a);
    pchie_ncm_gen_init(&b);
    check(pchie_ncm_gen_propose_from_logits(&a, lg, 4, 0) && pchie_ncm_gen_propose_from_logits(&b, lg, 4, 0),
          "two propose_from_logits calls succeed");
    check(pchie_ncm_list_equal(&a.items, &b.items) && a.items.n == 4,
          "propose_from_logits is deterministic and keeps all finite logits");
    const pchie_ncm_list *cs = &a.items;
    check(cs->n == 4 && cs->v[0].id == 1 && cs->v[1].id == 2 && cs->v[2].id == 0 && cs->v[3].id == 3,
          "logit ties break by lower token id; all spans have length 1");
    check(cs->n && cs->v[0].n_tokens == 1 && cs->v[0].tokens[0] == 1, "concept tokens() is {id}");
    pchie_ncm_gen top;
    pchie_ncm_gen_init(&top);
    check(pchie_ncm_gen_propose_from_logits(&top, lg, 4, 2) == true && top.items.n == 2 && top.items.v[0].id == 1 &&
              top.items.v[1].id == 2,
          "max_candidates=2 keeps the top two after score-then-id");
    const float with_nan[3] = {1.0f, NAN, 0.5f};
    pchie_ncm_gen n;
    pchie_ncm_gen_init(&n);
    check(pchie_ncm_gen_propose_from_logits(&n, with_nan, 3, 0) == true && n.items.n == 2 && n.items.v[0].id == 0 &&
              n.items.v[1].id == 2,
          "NaN logit entries are skipped, remaining stay ordered");
    pchie_ncm_gen_free(&a); pchie_ncm_gen_free(&b); pchie_ncm_gen_free(&top); pchie_ncm_gen_free(&n);
}

static void test_real_little_nemo(void) {
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    const char *te = getenv("PCHIE_THREADS");
    const int threads = te && te[0] ? atoi(te) : 1;
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, threads, &err)) {
        check(false, "real-weight NCM: NemotronModel::load(Little Nemo) succeeds");
        printf("[NCM] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_nemo_tokenize(&m, "Hi", &ids);
    if (ids.n == 0) {
        check(false, "real-weight NCM: tokenize(\"Hi\") nonempty");
        pchie_ids_free(&ids); pchie_nemo_free(&m);
        return;
    }
    pchie_nemo_init_cache(&m, 32, 2, &err);
    pchie_g4_branch br = pchie_g4_new_branch();
    for (size_t i = 0; i < ids.n; ++i) pchie_nemo_forward(&m, &br, ids.v[i], &err);
    const size_t nl = m.n_logits;
    float *logits = malloc((nl ? nl : 1) * sizeof(float));
    memcpy(logits, m.logits, nl * sizeof(float));
    check(nl > 0, "real-weight NCM: logits present");
    pchie_ncm_gen a, b;
    pchie_ncm_gen_init(&a);
    pchie_ncm_gen_init(&b);
    check(pchie_ncm_gen_propose_from_logits(&a, logits, nl, 8) && pchie_ncm_gen_propose_from_logits(&b, logits, nl, 8),
          "real Little Nemo propose_from_logits(K=8) succeeds twice");
    check(pchie_ncm_list_equal(&a.items, &b.items) && a.items.n == 8,
          "real Little Nemo candidates are run-to-run deterministic, size 8");
    check(order_ok(&a.items), "real Little Nemo order is score descending then id");
    bool spans_ok = true;
    for (size_t i = 0; i < a.items.n; ++i)
        if (a.items.v[i].n_tokens != 1 || a.items.v[i].n_tokens > PCHIE_NCM_MAX_SPAN) spans_ok = false;
    check(spans_ok, "real Little Nemo proposed spans are length 1 and within the cap");
    uint32_t id_list[8];
    size_t nid = 0;
    for (size_t i = 0; i < a.items.n && nid < 8; ++i) id_list[nid++] = a.items.v[i].id;
    uint8_t sha[32];
    pchie_sha256((const uint8_t *)id_list, nid * sizeof(uint32_t), sha);
    const uint64_t fnv = fnv_bytes(id_list, nid * sizeof(uint32_t));
    const bool collide8 = memcmp(&fnv, sha, 8) == 0;
    check(!collide8, "candidate-id FNV-1a64 != first 8 bytes of SHA-256");
    if (collide8) printf("[NCM] ALERT: FNV vs SHA disagreement FAILED on NCM ids -- report it immediately\n");
    char hex[65];
    pchie_hex(sha, 32, hex);
    printf("[NCM] ids sha256=%s fnv=0x%016llX first_id=%u score=%.6f\n", hex, (unsigned long long)fnv,
           a.items.n ? a.items.v[0].id : 0u, a.items.n ? a.items.v[0].score : 0.0);
    pchie_nemo_release(&m, &br, &err);
    pchie_ncm_gen_free(&a); pchie_ncm_gen_free(&b);
    free(logits);
    pchie_ids_free(&ids);
    pchie_nemo_free(&m);
}

int main(void) {
    printf("[PCH] NcmCandidateGenerator tests (score then id, max_span=16)\n");
    test_concept_value_and_cap();
    test_score_then_id_and_ties();
    test_negative_nan_inf_and_empty_short();
    test_propose_from_logits_fixture();
    test_real_little_nemo();
    printf("[PCH] NcmCandidateGenerator %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
