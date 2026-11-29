/* Bolt PCHIE (C port) - NCM spans joined to HTN and PUCT. Port of tests/pchie_ncm_join_test.cpp, same output.
 * Synthetic parts are LABELED UNIT-TEST FIXTURES ONLY. The real part loads the GGUF named by PCHIE_MODEL; two of its
 * checks pin Little Nemo's own tokenizer and output (prompt ids {2, 10979}, span sanity), so on the box's tiny
 * fixture they FAIL in the C++ test too and the golden keeps those lines as the C++ printed them. */
#include "pchie_c/pch_stack.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[NCM-JOIN] %-74s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}

static pchie_ncm_concept C(uint32_t id, const char *name, const int32_t *t, size_t n, double score) {
    pchie_ncm_concept c;
    pchie_ncm_concept_make(&c, id, name, t, n, score);
    return c;
}

/* Verbatim port of the P4 edges_from_ncm algorithm (1-token concepts only). */
static size_t legacy_edges(const pchie_ncm_concept *cs, size_t n, float temp, uint64_t seed, pchie_puct_edge *e) {
    float lg[64];
    int32_t toks[64];
    size_t m = 0;
    for (size_t i = 0; i < n; ++i) {
        if (cs[i].n_tokens != 1) continue;
        lg[m] = (float)cs[i].score;
        toks[m++] = cs[i].tokens[0];
    }
    if (m == 0 || temp <= 0.0f) return 0;
    pchie_puct_edge raw[64];
    const size_t nr = pchie_puct_priors_from_logits(lg, m, (int)m, temp, seed, raw);
    size_t k = 0;
    for (size_t i = 0; i < nr; ++i) {
        if (raw[i].token < 0 || (size_t)raw[i].token >= m) continue;
        pchie_puct_edge ed = raw[i];
        ed.token = toks[raw[i].token];
        e[k++] = ed;
    }
    for (size_t i = 1; i < k; ++i) /* insertion sort by token (std::sort; tokens distinct) */
        for (size_t j = i; j > 0 && e[j - 1].token > e[j].token; --j) {
            pchie_puct_edge t = e[j]; e[j] = e[j - 1]; e[j - 1] = t;
        }
    return k;
}
static bool same_edges(const pchie_puct_edge *a, size_t na, const pchie_puct_edge *b, size_t nb) {
    if (na != nb) return false;
    for (size_t i = 0; i < na; ++i)
        if (a[i].token != b[i].token || a[i].prior_q20 != b[i].prior_q20 || a[i].child != b[i].child) return false;
    return true;
}
typedef struct { pchie_puct_edge *v; size_t n; } edges;
static edges edges_at(const pchie_ncm_trie *t, const int32_t *p, size_t n) {
    edges e = {NULL, 0};
    pchie_ncm_trie_edges_at(t, p, n, &e.v, &e.n);
    return e;
}

enum { tG = 1, tSay = 2, tWave = 3 };
static void small_domain(pchie_htn_domain *d) {
    pchie_htn_domain_init(d);
    const pchie_htn_task_desc g = {tG, "Greet", false, NULL, 0, NULL, 0}, s = {tSay, "Say", true, NULL, 0, NULL, 0},
                              w = {tWave, "Wave", true, NULL, 0, NULL, 0};
    (void)pchie_htn_add_task(d, &g);
    (void)pchie_htn_add_task(d, &s);
    (void)pchie_htn_add_task(d, &w);
    const uint32_t body[1] = {tSay};
    pchie_htn_method_desc m;
    memset(&m, 0, sizeof m);
    m.id = 10; m.name = "SayHi"; m.head_task_id = tG; m.subtasks = body; m.n_subtasks = 1;
    (void)pchie_htn_add_method(d, &m);
}
static bool bindc(pchie_ncm_binder *b, pchie_htn_domain *d, pchie_ncm_concept c, uint32_t head, const char **err,
                  const pchie_htn_condition *pre, int32_t prio) {
    const bool ok = pchie_ncm_bind(b, d, &c, head, pre, prio, err);
    pchie_ncm_concept_free(&c);
    return ok;
}
static bool decomp(const pchie_htn_domain *d, const uint32_t *facts, size_t nf, uint32_t *first, size_t *n) {
    pchie_htn_state st;
    pchie_htn_state_init(&st, facts, nf);
    pchie_htn_decomposition o;
    pchie_htn_decomposition_init(&o);
    pchie_htn_err e;
    pchie_htn_err_init(&e);
    const bool ok = pchie_htn_decompose_with_state(d, tG, &st, &o, &e, PCHIE_HTN_DEFAULT_MAX_EXPANSIONS);
    *n = o.tasks.n;
    *first = o.tasks.n ? o.tasks.v[0]->id : 0;
    pchie_htn_decomposition_free(&o);
    pchie_htn_err_free(&e);
    pchie_htn_state_free(&st);
    return ok;
}

static void test_binder(void) {
    pchie_htn_domain d;
    small_domain(&d);
    pchie_ncm_binder b;
    pchie_ncm_binder_init(&b);
    const char *err = "";
    const int32_t t3[3] = {11, 22, 33};
    pchie_ncm_concept c = C(7, "hello_there", t3, 3, 1.5);
    check(pchie_ncm_bind(&b, &d, &c, tG, NULL, 0, &err), "bind 3-token concept as a method on compound Greet");
    const uint32_t tid = pchie_ncm_concept_task_id(7);
    check(pchie_htn_find_task(&d, tid) && pchie_htn_find_task(&d, tid)->primitive && pchie_htn_has_method(&d, pchie_ncm_method_id(7)),
          "concept task (primitive) and method exist at reserved ids");
    const pchie_ncm_concept *f = pchie_ncm_concept_for_task(&b, tid);
    check(f && f->n_tokens == 3 && f->tokens[0] == 11 && f->tokens[1] == 22 && f->tokens[2] == 33,
          "binder resolves concept task -> span");
    uint32_t first = 0;
    size_t n = 0;
    check(decomp(&d, NULL, 0, &first, &n) && n == 1 && first == tSay, "priority 0 bound method loses to authored lower id");
    check(!pchie_ncm_bind(&b, &d, &c, tG, NULL, 0, &err) && strcmp(err, "method id taken") == 0,
          "rebinding the same concept fails closed");
    pchie_ncm_concept_free(&c);
    const int32_t t44 = 44;
    const uint32_t req5[1] = {5};
    pchie_htn_condition pre5 = {(uint32_t *)req5, 1, NULL, 0};
    check(bindc(&b, &d, C(8, "", &t44, 1, 0.0), tG, &err, &pre5, 3), "bind with precondition and priority 3");
    check(decomp(&d, req5, 1, &first, &n) && first == pchie_ncm_concept_task_id(8),
          "precondition holds + priority: concept method chosen over authored");
    check(decomp(&d, NULL, 0, &first, &n) && first == tSay, "precondition false: authored method chosen");
    int32_t seventeen[17];
    for (int i = 0; i < 17; ++i) seventeen[i] = 1;
    const int32_t one = 1, neg = -1;
    struct { uint32_t id; const int32_t *t; size_t n; double score; uint32_t head; } bad[] = {
        {20, NULL, 0, 0.0, tG}, {21, seventeen, 17, 0.0, tG}, {22, &neg, 1, 0.0, tG}, {23, &one, 1, NAN, tG},
        {24, &one, 1, 0.0, tSay}, {25, &one, 1, 0.0, 999}, {26, &one, 1, 0.0, pchie_ncm_concept_task_id(7)},
        {0x20000000u, &one, 1, 0.0, tG},
    };
    bool all_rejected = true, untouched = true;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        if (bindc(&b, &d, C(bad[i].id, "", bad[i].t, bad[i].n, bad[i].score), bad[i].head, &err, NULL, 0)) all_rejected = false;
        if (bad[i].id <= PCHIE_NCM_MAX_CONCEPT_ID &&
            (pchie_htn_find_task(&d, pchie_ncm_concept_task_id(bad[i].id)) || pchie_htn_has_method(&d, pchie_ncm_method_id(bad[i].id))))
            untouched = false;
    }
    check(all_rejected, "binder rejects empty/17-token/negative/NaN/primitive/unknown/concept head/id range");
    check(untouched, "rejected binds add no task and no method (fail closed, no partial mutation)");
    pchie_htn_domain d2;
    small_domain(&d2);
    const int32_t t99 = 99;
    check(!bindc(&b, &d2, C(7, "other", &t99, 1, 0.0), tG, &err, NULL, 0), "same concept id with a different span is refused");
    const uint32_t wave[1] = {tWave};
    pchie_htn_method_desc hm;
    memset(&hm, 0, sizeof hm);
    hm.id = pchie_ncm_method_id(9); hm.name = "x"; hm.head_task_id = tG; hm.subtasks = wave; hm.n_subtasks = 1;
    check(!pchie_htn_add_method(&d, &hm) || !bindc(&b, &d, C(9, "", &one, 1, 0.0), tG, &err, NULL, 0),
          "a hand-added method in the reserved range blocks the bind");
    pchie_htn_domain_free(&d2);
    pchie_htn_domain_free(&d);
    pchie_ncm_binder_free(&b);
}

static void test_trie_identity_and_spans(void) {
    const float lg[8] = {0.5f, 3.0f, -1.0f, 3.0f, 2.25f, -7.0f, 0.0f, 1.0f};
    pchie_ncm_gen g;
    pchie_ncm_gen_init(&g);
    (void)pchie_ncm_gen_propose_from_logits(&g, lg, 8, 6);
    bool same = true;
    const uint64_t seeds[3] = {0ull, 7ull, 0xDEADBEEFull};
    const float temps[3] = {1.0f, 1.25f, 0.5f};
    for (int si = 0; si < 3; ++si)
        for (int ti = 0; ti < 3; ++ti) {
            pchie_ncm_trie tr;
            pchie_ncm_trie_init(&tr);
            pchie_puct_edge le[64];
            bool ok = pchie_ncm_trie_build(&tr, g.items.v, g.items.n, temps[ti], seeds[si]);
            if (ok) {
                edges r = edges_at(&tr, NULL, 0);
                const size_t nl = legacy_edges(g.items.v, g.items.n, temps[ti], seeds[si], le);
                ok = same_edges(r.v, r.n, le, nl);
                free(r.v);
            }
            same = same && ok;
            pchie_ncm_trie_free(&tr);
        }
    check(same, "1-token concepts: span-trie root edges == original edges_from_ncm (bit-exact)");
    pchie_ncm_gen_free(&g);

    const int32_t s1[3] = {5, 9, 2}, s2[3] = {5, 9, 7}, s3[1] = {3};
    pchie_ncm_concept cs[3] = {C(1, "a", s1, 3, 2.0), C(2, "b", s2, 3, 1.0), C(3, "c", s3, 1, 0.5)};
    pchie_ncm_trie tr;
    pchie_ncm_trie_init(&tr);
    check(pchie_ncm_trie_build(&tr, cs, 3, 1.0f, 42), "trie builds from multi-token spans");
    edges r = edges_at(&tr, NULL, 0);
    const int32_t z0 = 0, z1 = 1, z2 = 2;
    pchie_ncm_concept mc[3] = {C(1, "", &z0, 1, 2.0), C(2, "", &z1, 1, 1.0), C(3, "", &z2, 1, 0.5)};
    pchie_puct_edge masses[8];
    legacy_edges(mc, 3, 1.0f, 42, masses);
    check(r.n == 2 && r.v[0].token == 3 && r.v[1].token == 5 && r.v[0].prior_q20 == masses[2].prior_q20 &&
              r.v[1].prior_q20 == masses[0].prior_q20 + masses[1].prior_q20,
          "root: one edge per first token; shared prefix sums concept masses");
    const int32_t p5[1] = {5}, p59[2] = {5, 9}, p592[3] = {5, 9, 2}, p4[1] = {4};
    edges n5 = edges_at(&tr, p5, 1);
    check(n5.n == 1 && n5.v[0].token == 9 && n5.v[0].prior_q20 == PCHIE_PUCT_Q20, "mid-span single continuation gets prior 1.0");
    edges n59 = edges_at(&tr, p59, 2);
    check(n59.n == 2 && n59.v[0].token == 2 && n59.v[1].token == 7 && n59.v[0].prior_q20 > n59.v[1].prior_q20 &&
              n59.v[0].prior_q20 + n59.v[1].prior_q20 <= PCHIE_PUCT_Q20 &&
              n59.v[0].prior_q20 + n59.v[1].prior_q20 >= PCHIE_PUCT_Q20 - 2,
          "branch inside span: renormalized integer priors, higher score first");
    check(pchie_ncm_trie_continues(&tr, p5, 1) && pchie_ncm_trie_continues(&tr, p59, 2) &&
              !pchie_ncm_trie_continues(&tr, p592, 3) && pchie_ncm_trie_ends(&tr, p592, 3) && pchie_ncm_trie_ends(&tr, s3, 1),
          "continues/ends report span structure");
    edges e592 = edges_at(&tr, p592, 3), e4 = edges_at(&tr, p4, 1);
    check(e592.n == 0 && e4.n == 0, "complete or unknown prefix has no trie edges");
    const int32_t a5[1] = {5}, a56[2] = {5, 6};
    pchie_ncm_concept c2[2] = {C(1, "", a5, 1, 1.0), C(2, "", a56, 2, 1.0)};
    pchie_ncm_trie tr2;
    pchie_ncm_trie_init(&tr2);
    (void)pchie_ncm_trie_build(&tr2, c2, 2, 1.0f, 1);
    check(tr2.stop_dropped == 1, "concept ending inside a longer one is counted (longest-span policy)");
    int32_t sev[17];
    for (int i = 0; i < 17; ++i) sev[i] = 1;
    const int32_t one = 1, m3 = -3;
    pchie_ncm_concept b17 = C(1, "", sev, 17, 0.0), bnan = C(1, "", &one, 1, NAN), bneg = C(1, "", &m3, 1, 0.0);
    pchie_ncm_trie bad;
    pchie_ncm_trie_init(&bad);
    check(!pchie_ncm_trie_build(&bad, NULL, 0, 1.0f, 0) && !pchie_ncm_trie_build(&bad, cs, 3, 0.0f, 0) &&
              !pchie_ncm_trie_build(&bad, &b17, 1, 1.0f, 0) && !pchie_ncm_trie_build(&bad, &bnan, 1, 1.0f, 0) &&
              !pchie_ncm_trie_build(&bad, &bneg, 1, 1.0f, 0) && bad.n == 0,
          "trie rejects empty set, temp<=0, 17 tokens, NaN, negative token");
    free(r.v); free(n5.v); free(n59.v); free(e592.v); free(e4.v);
    for (int i = 0; i < 3; ++i) { pchie_ncm_concept_free(&cs[i]); pchie_ncm_concept_free(&mc[i]); }
    for (int i = 0; i < 2; ++i) pchie_ncm_concept_free(&c2[i]);
    pchie_ncm_concept_free(&b17); pchie_ncm_concept_free(&bnan); pchie_ncm_concept_free(&bneg);
    pchie_ncm_trie_free(&tr); pchie_ncm_trie_free(&tr2); pchie_ncm_trie_free(&bad);
}

static float g_fix[64];
static void fixture_logits(void) {
    for (size_t i = 0; i < 64; ++i) g_fix[i] = (float)((i * 37) % 23) * 0.25f - 2.0f;
}
static bool head_equal(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 32) == 0; }
static bool commit_eq(const pchie_pch_result *a, const pchie_pch_result *b) {
    return a->n_committed == b->n_committed &&
           (a->n_committed == 0 || memcmp(a->committed, b->committed, a->n_committed * sizeof(int32_t)) == 0);
}
static bool unit_run(const pchie_htn_domain *d, const pchie_ncm_binder *b, bool span_mode, int budget,
                     pchie_pch_result *r, uint8_t head[32]) {
    static const int32_t prompt[2] = {5, 6};
    pchie_pch_stack s;
    pchie_pch_stack_init(&s, NULL);
    pchie_pch_set_goal(&s, tG);
    s.budget = budget;
    s.span_mode = span_mode;
    s.binder = b;
    pchie_htn_state empty;
    pchie_htn_state_init(&empty, NULL, 0);
    pchie_pch_set_plan_state(&s, &empty);
    pchie_htn_state_free(&empty);
    pchie_hash_chain c;
    pchie_chain_init_sha256(&c);
    const bool ok = pchie_pch_run_unit_fixture(&s, d, "", g_fix, 64, prompt, 2, &c, r);
    pchie_chain_head(&c, head);
    pchie_pch_stack_free(&s);
    return ok;
}

static void test_stack_unit_fixture(void) {
    pchie_htn_domain d;
    small_domain(&d);
    pchie_ncm_binder b;
    pchie_ncm_binder_init(&b);
    const char *err = "";
    const int32_t sp[4] = {12, 34, 56, 9};
    (void)bindc(&b, &d, C(40, "four", sp, 4, 0.0), tG, &err, NULL, 1);
    fixture_logits();
    pchie_pch_result a, a2, z, small;
    pchie_pch_result_init(&a); pchie_pch_result_init(&a2); pchie_pch_result_init(&z); pchie_pch_result_init(&small);
    uint8_t ha[32], ha2[32], hz[32], hs[32];
    check(unit_run(&d, &b, true, 6, &a, ha) && a.ok && a.concept_tasks == 1, "span mode: concept task searched along its span");
    check(a.n_committed >= 4 && memcmp(a.committed, sp, sizeof sp) == 0, "committed tokens start with the concept span 12,34,56,9");
    check(a.span_expansions >= 3, "mid-span nodes were expanded from the trie");
    check(unit_run(&d, &b, true, 6, &a2, ha2) && head_equal(ha, ha2) && a.puct_digest == a2.puct_digest && commit_eq(&a, &a2),
          "span mode is run-to-run deterministic (chain head, digest, commit)");
    check(!unit_run(&d, &b, false, 6, &z, hz) && strcmp(z.err, "concept task needs span mode") == 0,
          "concept task without span mode fails closed");
    check(!unit_run(&d, &b, true, 2, &small, hs) && strstr(small.err, "concept span not committed") != NULL,
          "budget below span length fails closed (no partial span claimed)");
    static const int32_t prompt[2] = {5, 6};
    {
        pchie_htn_domain dg;
        small_domain(&dg);
        pchie_ncm_binder bg;
        pchie_ncm_binder_init(&bg);
        const int32_t badsp[3] = {12, 46, 9};
        (void)bindc(&bg, &dg, C(41, "bad", badsp, 3, 0.0), tG, &err, NULL, 1);
        pchie_pch_stack s;
        pchie_pch_stack_init(&s, NULL);
        pchie_pch_set_goal(&s, tG);
        s.budget = 6;
        s.span_mode = true;
        s.binder = &bg;
        pchie_htn_state empty;
        pchie_htn_state_init(&empty, NULL, 0);
        pchie_pch_set_plan_state(&s, &empty);
        pchie_htn_state_free(&empty);
        pchie_pch_result rg;
        pchie_pch_result_init(&rg);
        check(!pchie_pch_run_unit_fixture(&s, &dg, "", g_fix, 64, prompt, 2, NULL, &rg) &&
                  strstr(rg.err, "concept span not committed") != NULL && rg.gate_rejects > 0,
              "concept span through a PchGate-rejected token fails closed");
        pchie_pch_result_free(&rg);
        pchie_pch_stack_free(&s);
        pchie_ncm_binder_free(&bg);
        pchie_htn_domain_free(&dg);
    }
    {
        pchie_pch_stack s;
        pchie_pch_stack_init(&s, NULL);
        pchie_pch_set_goal(&s, tG);
        s.budget = 6;
        s.span_mode = true;
        s.binder = &b;
        pchie_pch_result rl;
        pchie_pch_result_init(&rl);
        check(pchie_pch_run_unit_fixture(&s, &d, "", g_fix, 64, prompt, 2, NULL, &rl) && rl.plan.n == 1 &&
                  rl.plan.v[0]->id == tSay && rl.concept_tasks == 0,
              "without set_plan_state the legacy lowest-id plan is used (opt-in only)");
        pchie_pch_result_free(&rl);
        pchie_pch_stack_free(&s);
    }
    pchie_htn_domain d1;
    small_domain(&d1);
    pchie_pch_stack s;
    pchie_pch_stack_init(&s, NULL);
    pchie_pch_set_goal(&s, tG);
    s.budget = 6;
    s.span_mode = true;
    const int32_t hot[3] = {7, 8, 9};
    pchie_ncm_concept hc = C(900, "hot", hot, 3, 50.0);
    pchie_pch_set_root_spans(&s, &hc, 1);
    pchie_ncm_concept_free(&hc);
    pchie_pch_result rs;
    pchie_pch_result_init(&rs);
    check(pchie_pch_run_unit_fixture(&s, &d1, "", g_fix, 64, prompt, 2, NULL, &rs) && rs.span_expansions >= 2 &&
              rs.n_committed >= 3 && rs.committed[0] == 7 && rs.committed[1] == 8 && rs.committed[2] == 9,
          "root span with dominant score becomes a multi-token PUCT path and is committed");
    pchie_pch_result_free(&rs);
    pchie_pch_stack_free(&s);
    pchie_htn_domain_free(&d1);
    pchie_pch_result_free(&a); pchie_pch_result_free(&a2); pchie_pch_result_free(&z); pchie_pch_result_free(&small);
    pchie_ncm_binder_free(&b);
    pchie_htn_domain_free(&d);
}

static bool span_is_pure_repeat(const int32_t *t, size_t n) {
    if (n >= 2) {
        bool all = true;
        for (size_t i = 1; i < n; ++i) if (t[i] != t[0]) all = false;
        if (all) return true;
    }
    if (n >= 3) {
        bool p2 = true;
        for (size_t i = 2; i < n; ++i) if (t[i] != t[i - 2]) p2 = false;
        if (p2) return true;
    }
    return false;
}
static bool root_is_collapsed(const float *lg, size_t n, const int32_t *prompt, size_t np, double *p_top, int32_t *top_id) {
    if (n == 0) return true;
    size_t best = 0;
    for (size_t i = 1; i < n; ++i) if (lg[i] > lg[best]) best = i;
    double sum = 0.0;
    for (size_t i = 0; i < n; ++i) sum += exp((double)lg[i] - (double)lg[best]);
    const double p = 1.0 / sum;
    if (p_top) *p_top = p;
    if (top_id) *top_id = (int32_t)best;
    return p > 0.99 && np && (int32_t)best == prompt[np - 1];
}
static bool spans_share_one_continuation(const pchie_ncm_concept *s, size_t n) {
    int32_t second = -1;
    size_t multi = 0;
    for (size_t i = 0; i < n; ++i) {
        if (s[i].n_tokens < 2) continue;
        ++multi;
        if (second < 0) second = s[i].tokens[1];
        else if (s[i].tokens[1] != second) return false;
    }
    return multi >= 2;
}
static bool spans_sane(const pchie_ncm_concept *s, size_t n) {
    if (spans_share_one_continuation(s, n)) return false;
    for (size_t i = 0; i < n; ++i) if (span_is_pure_repeat(s[i].tokens, s[i].n_tokens)) return false;
    return true;
}

static void test_n2_sanity_fixture(void) {
    const int32_t o1[3] = {10979, 10979, 10979}, o2[3] = {1018, 10979, 1018}, o3[3] = {3586, 10979, 3586},
                  o4[3] = {236772, 10979, 236772};
    pchie_ncm_concept old[4] = {C(1, "a", o1, 3, 7.1459), C(2, "b", o2, 3, -2.6395), C(3, "c", o3, 3, -2.9851),
                                C(4, "d", o4, 3, -3.9935)};
    bool each = true;
    for (int i = 0; i < 4; ++i) each = each && span_is_pure_repeat(old[i].tokens, old[i].n_tokens);
    check(each && !spans_sane(old, 4), "N2 sanity (fixture): the old BOS-less spans are all rejected");
    const int32_t g1[3] = {1, 2, 3}, g2[2] = {4, 5}, g3[1] = {8};
    pchie_ncm_concept good[3] = {C(5, "e", g1, 3, 1.0), C(6, "f", g2, 2, 0.5), C(7, "g", g3, 1, 0.1)};
    const int32_t nm[4] = {7, 8, 7, 9}, p2[4] = {7, 8, 7, 8};
    check(spans_sane(good, 3) && !span_is_pure_repeat(nm, 4) && span_is_pure_repeat(p2, 4),
          "N2 sanity (fixture): varied spans pass; period-2 is caught, near-miss is not");
    float lg[16] = {0};
    lg[5] = 20.0f;
    double p = 0.0;
    int32_t top = -1;
    const int32_t pr5 = 5, pr6 = 6;
    check(root_is_collapsed(lg, 16, &pr5, 1, &p, &top) && !root_is_collapsed(lg, 16, &pr6, 1, &p, &top),
          "N2 sanity (fixture): collapsed root = top-1 p > 0.99 on the last prompt token");
    for (int i = 0; i < 4; ++i) pchie_ncm_concept_free(&old[i]);
    for (int i = 0; i < 3; ++i) pchie_ncm_concept_free(&good[i]);
}

static void print_span_text(const pchie_nemo_model *m, const pchie_ncm_concept *c) {
    pchie_buf s;
    pchie_buf_init(&s);
    for (size_t i = 0; i < c->n_tokens; ++i) pchie_g4_tok_decode(&m->g.tok, c->tokens[i], &s);
    printf("[NCM-JOIN] real span id=%u len=%zu score=%.4f tokens=", c->id, c->n_tokens, c->score);
    for (size_t i = 0; i < c->n_tokens; ++i) printf("%d ", c->tokens[i]);
    printf("text=\"");
    for (size_t i = 0; i < s.len; ++i) {
        const unsigned char ch = s.data[i];
        if (ch < 0x20 || ch == '"' || ch == '\\') printf("\\x%02X", ch);
        else printf("%c", ch);
    }
    printf("\"\n");
    pchie_buf_free(&s);
}
static uint32_t live_pages(pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}

typedef struct {
    pchie_nemo_model *m;
    const pchie_g4_branch *root;
    const pchie_ids *gated;
    const float *lg, *hid;
    size_t nl, nh;
    pchie_htn_domain *d;
    const pchie_ncm_binder *b;
    const pchie_ncm_list *s1;
} real_ctx;
static bool real_run(const real_ctx *x, pchie_pch_result *r, uint8_t head[32], bool spans_at_root) {
    pchie_pch_stack s;
    pchie_pch_stack_init(&s, NULL);
    pchie_pch_set_goal(&s, tG);
    s.budget = 4;
    s.span_mode = true;
    s.binder = x->b;
    pchie_htn_state empty;
    pchie_htn_state_init(&empty, NULL, 0);
    pchie_pch_set_plan_state(&s, &empty);
    pchie_htn_state_free(&empty);
    if (spans_at_root) pchie_pch_set_root_spans(&s, x->s1->v, x->s1->n);
    pchie_hash_chain c;
    pchie_chain_init_sha256(&c);
    pchie_htn_domain fresh;
    small_domain(&fresh);
    const bool ok = pchie_pch_run(&s, x->m, x->root, x->gated->v, x->gated->n, x->lg, x->nl, x->hid, x->nh,
                                  spans_at_root ? &fresh : x->d, "", &c, r);
    memset(head, 0, 32);
    pchie_chain_head(&c, head);
    pchie_htn_domain_free(&fresh);
    pchie_pch_stack_free(&s);
    return ok;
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
        check(false, "real: NemotronModel::load(Little Nemo) succeeds");
        printf("[NCM-JOIN] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    pchie_ids prompt, gated;
    pchie_ids_init(&prompt);
    pchie_ids_init(&gated);
    pchie_nemo_tokenize(&m, "Hi", &prompt);
    pchie_nemo_tokenize_no_bos(&m, "Hi", &gated);
    check(prompt.n == 2 && prompt.v[0] == 2 && prompt.v[1] == 10979 && gated.n == 1 && gated.v[0] == 10979,
          "real: N2 prompt is {2 BOS, 10979 Hi} (tokenize honors add_bos_token)");
    pchie_nemo_init_cache(&m, 32, 16, &err);
    pchie_g4_branch root = pchie_g4_new_branch();
    for (size_t i = 0; i < prompt.n; ++i) pchie_nemo_forward(&m, &root, prompt.v[i], &err);
    const size_t nl = m.n_logits, nh = m.n_hidden;
    float *root_logits = malloc((nl ? nl : 1) * sizeof(float)), *root_hidden = malloc((nh ? nh : 1) * sizeof(float));
    memcpy(root_logits, m.logits, nl * sizeof(float));
    memcpy(root_hidden, m.hidden, nh * sizeof(float));
    const uint32_t live0 = live_pages(&m);
    double p_top = 0.0;
    int32_t top_id = -1;
    const bool collapsed = root_is_collapsed(root_logits, nl, prompt.v, prompt.n, &p_top, &top_id);
    printf("[NCM-JOIN] real root top-1 id=%d p=%.4f\n", top_id, p_top);
    check(!collapsed, "real: N2 root is not collapsed (no copy loop on the last prompt token)");

    pchie_ncm_list s1, s2;
    pchie_ncm_list_init(&s1);
    pchie_ncm_list_init(&s2);
    const char *perr2 = "";
    const bool p1 = pchie_ncm_span_propose(&m, &root, root_logits, nl, 4, 3, 1000, &s1, &perr2);
    const bool p2 = pchie_ncm_span_propose(&m, &root, root_logits, nl, 4, 3, 1000, &s2, &perr2);
    size_t multi = 0;
    for (size_t i = 0; i < s1.n; ++i) if (s1.v[i].n_tokens >= 2) ++multi;
    check(p1 && p2 && s1.n == 4 && pchie_ncm_list_equal(&s1, &s2), "real: NcmSpanProposer gives 4 spans, deterministic");
    check(multi >= 1, "real: at least one multi-token span from Little Nemo");
    check(live_pages(&m) == live0, "real: proposer releases every fork");
    for (size_t i = 0; i < s1.n; ++i) print_span_text(&m, &s1.v[i]);
    check(spans_sane(s1.v, s1.n), "real: N2 spans are not collapsed or pure-repeat (sanity check)");

    const pchie_ncm_concept *best = NULL;
    pchie_reject_gate span_gate;
    pchie_reject_gate_init_default(&span_gate);
    for (size_t i = 0; i < s1.n; ++i) {
        const pchie_ncm_concept *c = &s1.v[i];
        if (c->n_tokens >= 2 && pchie_pch_gate_pass(&span_gate, pchie_proposal_from(c->tokens, c->n_tokens)) &&
            (!best || c->score > best->score))
            best = c;
    }
    pchie_reject_gate_free(&span_gate);
    pchie_htn_domain d;
    small_domain(&d);
    pchie_ncm_binder b;
    pchie_ncm_binder_init(&b);
    const char *berr = "";
    if (!best || !pchie_ncm_bind(&b, &d, best, tG, NULL, 1, &berr)) {
        check(false, "real: bind best gate-passing multi-token span");
        pchie_nemo_release(&m, &root, &err);
    } else {
        printf("[NCM-JOIN] real N1 bound span id=%u\n", best->id);
        real_ctx x = {&m, &root, &gated, root_logits, root_hidden, nl, nh, &d, &b, &s1};
        pchie_pch_result r1, r2, q1, q2;
        pchie_pch_result_init(&r1); pchie_pch_result_init(&r2); pchie_pch_result_init(&q1); pchie_pch_result_init(&q2);
        uint8_t h1[32], h2[32], g1[32], g2[32];
        const bool ok1 = real_run(&x, &r1, h1, false), ok2 = real_run(&x, &r2, h2, false);
        if (!ok1) printf("[NCM-JOIN] real concept run err: %s\n", r1.err);
        check(ok1 && ok2 && r1.concept_tasks == 1 && r1.n_committed >= best->n_tokens &&
                  memcmp(best->tokens, r1.committed, best->n_tokens * sizeof(int32_t)) == 0,
              "real: HTN concept method -> forced PUCT span, committed with real forwards");
        check(head_equal(h1, h2) && r1.puct_digest == r2.puct_digest && commit_eq(&r1, &r2),
              "real: concept-method run is deterministic");
        const bool okq1 = real_run(&x, &q1, g1, true), okq2 = real_run(&x, &q2, g2, true);
        if (!okq1) printf("[NCM-JOIN] real root-span run err: %s\n", q1.err);
        check(okq1 && okq2 && head_equal(g1, g2) && commit_eq(&q1, &q2) && q1.last_ncm.n >= s1.n,
              "real: root spans merged with model candidates; deterministic");
        printf("[NCM-JOIN] real root-span run: span_expansions=%zu committed_len=%zu stop_dropped=%zu\n",
               q1.span_expansions, q1.n_committed, q1.span_stop_dropped);
        pchie_nemo_release(&m, &root, &err);
        check(live_pages(&m) == 0, "real: no KV page leak after runs and root release");
        pchie_pch_result_free(&r1); pchie_pch_result_free(&r2); pchie_pch_result_free(&q1); pchie_pch_result_free(&q2);
    }
    pchie_ncm_binder_free(&b);
    pchie_htn_domain_free(&d);
    pchie_ncm_list_free(&s1);
    pchie_ncm_list_free(&s2);
    free(root_logits);
    free(root_hidden);
    pchie_ids_free(&prompt);
    pchie_ids_free(&gated);
    pchie_nemo_free(&m);
}

int main(int argc, char **argv) {
    printf("[NCM-JOIN] NCM spans joined to HTN and PUCT - synthetic parts are LABELED UNIT-TEST FIXTURES ONLY\n");
    test_binder();
    test_trie_identity_and_spans();
    test_stack_unit_fixture();
    test_n2_sanity_fixture();
    if (!(argc > 1 && strcmp(argv[1], "--unit") == 0)) test_real_little_nemo();
    else printf("[NCM-JOIN] --unit: real Little Nemo part skipped\n");
    printf("[NCM-JOIN] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
