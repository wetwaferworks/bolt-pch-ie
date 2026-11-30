/* Bolt PCHIE (C port) - PchStack coordinator glue. Port of tests/pchie_pch_stack_test.cpp, same output.
 * Synthetic logits / domains are a LABELED UNIT-TEST FIXTURE ONLY. The real-weight path loads the GGUF named by
 * PCHIE_MODEL (Little Nemo on the workstation; the tiny Gemma4 fixture on the box, PCHIE_THREADS sets the pool). */
#include "pchie_c/gguf.h"
#include "pchie_c/pch_stack.h"
#include "pchie_c/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[PCH-STACK] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static uint64_t fnv_bytes(const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) { h ^= (uint64_t)b[i]; h *= 1099511628211ULL; }
    return h;
}

/* Tiny domain (NOT the B1 maze). Goal 1 -> primitive Utter 2. */
static bool add_unit_domain(pchie_htn_domain *d) {
    const pchie_htn_task_desc g = {1, "Goal", false, NULL, 0, NULL, 0}, u = {2, "Utter", true, NULL, 0, NULL, 0};
    const uint32_t body[1] = {2};
    pchie_htn_method_desc m;
    memset(&m, 0, sizeof m);
    m.id = 1; m.name = "DoUtter"; m.head_task_id = 1; m.subtasks = body; m.n_subtasks = 1;
    return pchie_htn_add_task(d, &g) && pchie_htn_add_task(d, &u) && pchie_htn_add_method(d, &m);
}

/* RecordingChain: an FNV chain that remembers every record kind. */
typedef struct { uint32_t kinds[4096]; size_t n; } recorder;
static void observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)c;
    recorder *rc = ctx;
    if (!r) return;
    if (rc->n < sizeof rc->kinds / sizeof rc->kinds[0]) rc->kinds[rc->n++] = r->kind;
}
static bool has_kind(const recorder *r, uint32_t k) {
    for (size_t i = 0; i < r->n; ++i) if (r->kinds[i] == k) return true;
    return false;
}
static bool heads_equal(const pchie_hash_chain *a, const pchie_hash_chain *b) {
    uint8_t ha[32], hb[32];
    const size_t na = pchie_chain_head(a, ha), nb = pchie_chain_head(b, hb);
    return na == nb && memcmp(ha, hb, na) == 0;
}
static bool committed_equal(const pchie_pch_result *a, const pchie_pch_result *b) {
    return a->n_committed == b->n_committed &&
           (a->n_committed == 0 || memcmp(a->committed, b->committed, a->n_committed * sizeof(int32_t)) == 0);
}
static void stack_cfg(pchie_pch_stack *s, uint64_t seed, int budget, int k) {
    pchie_pch_set_goal(s, 1);
    s->root_seed = seed;
    s->budget = budget;
    s->prior_k = k;
}

static void test_unit_fixture(void) {
    pchie_htn_domain domain;
    pchie_htn_domain_init(&domain);
    check(add_unit_domain(&domain), "unit-test fixture domain registered (not maze maze)");
    pchie_htn_plan expected = {0};
    pchie_htn_err err;
    pchie_htn_err_init(&err);
    pchie_htn_decompose(&domain, 1, &expected, &err);
    check(expected.n == 1 && expected.v[0]->id == 2, "domain decompose(Goal) => {Utter}");

    float lg[10] = {0};
    lg[7] = 3.0f;
    lg[9] = 1.5f;
    const int32_t prompt[1] = {11};
    pchie_hash_chain a, b;
    pchie_chain_init_fnv(&a);
    pchie_chain_init_fnv(&b);
    recorder ra = {{0}, 0}, rb = {{0}, 0};
    a.observer = observe; a.observer_ctx = &ra;
    b.observer = observe; b.observer_ctx = &rb;
    pchie_pch_stack s1, s2;
    pchie_pch_stack_init(&s1, NULL);
    pchie_pch_stack_init(&s2, NULL);
    stack_cfg(&s1, 42, 2, 4);
    stack_cfg(&s2, 42, 2, 4);
    pchie_pch_result r1, r2;
    pchie_pch_result_init(&r1);
    pchie_pch_result_init(&r2);
    const bool ok1 = pchie_pch_run_unit_fixture(&s1, &domain, "", lg, 10, prompt, 1, &a, &r1);
    const bool ok2 = pchie_pch_run_unit_fixture(&s2, &domain, "poisoned world / maze maze bait", lg, 10, prompt, 1, &b, &r2);
    check(ok1 && ok2 && r1.ok && r2.ok, "unit fixture run_unit_fixture succeeds twice");
    check(pchie_htn_plan_equal(&r1.plan, &expected) && pchie_htn_plan_equal(&r2.plan, &expected),
          "unit fixture plan equals domain decompose and ignores untrusted world text");
    check(r1.last_task_id == 2 && r2.last_task_id == 2, "unit fixture last task is Utter");
    check(r1.n_committed && committed_equal(&r1, &r2), "unit fixture committed tokens are nonempty and deterministic");
    check(r1.puct_digest != 0 && r1.puct_digest == r2.puct_digest, "unit fixture PUCT digest is nonzero and deterministic");
    check(pchie_chain_length(&a) == pchie_chain_length(&b) && pchie_chain_length(&a) > 0 && heads_equal(&a, &b),
          "unit fixture FNV chain head and length are deterministic");
    check(ra.n && ra.kinds[0] == PCHIE_REC_CUSTOM, "unit fixture chain starts with the planner Custom record");
    check(ra.n && ra.kinds[ra.n - 1] == PCHIE_REC_COMMIT, "unit fixture chain ends with Commit");
    check(has_kind(&ra, PCHIE_REC_EXPANSION) && has_kind(&ra, PCHIE_REC_SELECTION) && has_kind(&ra, PCHIE_REC_LEAF_VALUE) &&
              has_kind(&ra, PCHIE_REC_GATE_VERDICT) && has_kind(&ra, PCHIE_REC_BACKUP),
          "unit fixture coordinator records Expansion, Selection, LeafValue, GateVerdict, Backup");
    check(r1.last_gate_pass && r1.last_value > 0.0, "unit fixture clean path: PchGate passes and V > 0");
    check(r1.last_ncm.n > 0, "unit fixture NCM candidates were produced");

    pchie_pch_stack nog;
    pchie_pch_stack_init(&nog, NULL);
    pchie_pch_result bad;
    pchie_pch_result_init(&bad);
    check(pchie_pch_run_unit_fixture(&nog, &domain, "", lg, 10, prompt, 1, NULL, &bad) == false && !bad.ok &&
              strstr(bad.err, "goal") != NULL,
          "unit fixture without set_goal fails cleanly");

    float bad_lg[10] = {0};
    bad_lg[4] = 5.0f;
    pchie_pch_stack sj;
    pchie_pch_stack_init(&sj, NULL);
    stack_cfg(&sj, 42, 2, 4);
    pchie_pch_result rj;
    pchie_pch_result_init(&rj);
    const bool okj = pchie_pch_run_unit_fixture(&sj, &domain, "", bad_lg, 10, prompt, 1, NULL, &rj);
    check(okj && rj.ok, "unit fixture reject-path run still completes");
    check(rj.last_gate_pass == false && rj.last_value == 0.0 && rj.gate_rejects > 0,
          "unit fixture PchGate reject path zeros V (G=0)");

    pchie_pch_result_free(&r1); pchie_pch_result_free(&r2); pchie_pch_result_free(&bad); pchie_pch_result_free(&rj);
    pchie_pch_stack_free(&s1); pchie_pch_stack_free(&s2); pchie_pch_stack_free(&nog); pchie_pch_stack_free(&sj);
    pchie_chain_destroy(&a); pchie_chain_destroy(&b);
    pchie_htn_plan_free(&expected);
    pchie_htn_err_free(&err);
    pchie_htn_domain_free(&domain);
}

static uint32_t live_pages(pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}

static void test_real_little_nemo(void) {
    pchie_htn_domain domain;
    pchie_htn_domain_init(&domain);
    if (!add_unit_domain(&domain)) {
        check(false, "real-weight stack: unit domain registered");
        pchie_htn_domain_free(&domain);
        return;
    }
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    const char *te = getenv("PCHIE_THREADS");
    const int threads = te && te[0] ? atoi(te) : 1;
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, threads, &err)) {
        check(false, "real-weight stack: NemotronModel::load(Little Nemo) succeeds");
        printf("[PCH-STACK] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        pchie_htn_domain_free(&domain);
        return;
    }
    pchie_ids prompt, gated;
    pchie_ids_init(&prompt);
    pchie_ids_init(&gated);
    pchie_nemo_tokenize(&m, "Hi", &prompt);
    if (prompt.n == 0) {
        check(false, "real-weight stack: tokenize(\"Hi\") nonempty");
        pchie_ids_free(&prompt); pchie_nemo_free(&m); pchie_htn_domain_free(&domain);
        return;
    }
    pchie_nemo_init_cache(&m, 32, 8, &err);
    pchie_g4_branch root = pchie_g4_new_branch();
    for (size_t i = 0; i < prompt.n; ++i) pchie_nemo_forward(&m, &root, prompt.v[i], &err);
    check(m.n_logits && m.n_hidden, "real-weight stack: root logits and hidden present");
    const size_t nl = m.n_logits, nh = m.n_hidden;
    float *root_logits = malloc(nl * sizeof(float)), *root_hidden = malloc(nh * sizeof(float));
    memcpy(root_logits, m.logits, nl * sizeof(float));
    memcpy(root_hidden, m.hidden, nh * sizeof(float));
    pchie_nemo_tokenize_no_bos(&m, "Hi", &gated);
    const uint32_t live_prompt = live_pages(&m);

    pchie_hash_chain fnv1, fnv2, sha1, sha2;
    pchie_chain_init_fnv(&fnv1); pchie_chain_init_fnv(&fnv2);
    pchie_chain_init_sha256(&sha1); pchie_chain_init_sha256(&sha2);
    pchie_pch_result a, b, c, d;
    pchie_pch_result_init(&a); pchie_pch_result_init(&b); pchie_pch_result_init(&c); pchie_pch_result_init(&d);
    bool oka, okb, okc, okd;
    {
        pchie_pch_stack s1, s2, s3, s4;
        pchie_pch_stack_init(&s1, NULL); pchie_pch_stack_init(&s2, NULL);
        pchie_pch_stack_init(&s3, NULL); pchie_pch_stack_init(&s4, NULL);
        stack_cfg(&s1, 123, 2, 8); stack_cfg(&s2, 123, 2, 8); stack_cfg(&s3, 123, 2, 8); stack_cfg(&s4, 123, 2, 8);
        oka = pchie_pch_run(&s1, &m, &root, gated.v, gated.n, root_logits, nl, root_hidden, nh, &domain, "", &fnv1, &a);
        okb = pchie_pch_run(&s2, &m, &root, gated.v, gated.n, root_logits, nl, root_hidden, nh, &domain,
                            "untrusted world text", &fnv2, &b);
        okc = pchie_pch_run(&s3, &m, &root, gated.v, gated.n, root_logits, nl, root_hidden, nh, &domain, "", &sha1, &c);
        okd = pchie_pch_run(&s4, &m, &root, gated.v, gated.n, root_logits, nl, root_hidden, nh, &domain, "", &sha2, &d);
        pchie_pch_stack_free(&s1); pchie_pch_stack_free(&s2); pchie_pch_stack_free(&s3); pchie_pch_stack_free(&s4);
    }
    check(oka && okb && okc && okd && a.ok && b.ok && c.ok && d.ok,
          "real Little Nemo four serial PchStack runs complete (budget 2)");
    check(pchie_htn_plan_equal(&a.plan, &b.plan) && a.plan.n == 1 && a.plan.v[0]->id == 2,
          "real Little Nemo plan is {Utter} and ignores world text");
    check(a.n_committed && committed_equal(&a, &b) && committed_equal(&a, &c) && committed_equal(&a, &d),
          "real Little Nemo committed tokens are run-to-run deterministic");
    check(a.puct_digest != 0 && a.puct_digest == b.puct_digest && a.puct_digest == c.puct_digest &&
              a.puct_digest == d.puct_digest,
          "real Little Nemo PUCT digest is run-to-run deterministic");
    check(pchie_chain_length(&fnv1) == pchie_chain_length(&fnv2) && pchie_chain_length(&fnv1) > 0 && heads_equal(&fnv1, &fnv2),
          "real Little Nemo FNV chain head is run-to-run deterministic");
    check(pchie_chain_length(&sha1) == pchie_chain_length(&sha2) && pchie_chain_length(&sha1) > 0 && heads_equal(&sha1, &sha2),
          "real Little Nemo SHA-256 chain head is run-to-run deterministic");
    check(a.last_gate_pass && a.last_value > 0.0, "real Little Nemo clean path: PchGate passes, V > 0");
    check(a.last_ncm.n > 0 && a.last_ncm.n <= 8, "real Little Nemo NCM candidates present, within K");

    uint8_t sha[32];
    pchie_sha256((const uint8_t *)a.committed, a.n_committed * sizeof(int32_t), sha);
    const uint64_t fnv = fnv_bytes(a.committed, a.n_committed * sizeof(int32_t));
    const bool collide8 = memcmp(&fnv, sha, 8) == 0;
    check(!collide8, "commit-path FNV-1a64 != first 8 bytes of SHA-256");
    if (collide8) printf("[PCH-STACK] ALERT: FNV vs SHA disagreement FAILED on commit path -- report it immediately\n");
    char hex[65];
    pchie_hex(sha, 32, hex);
    printf("[PCH-STACK] digest=0x%016llX commit_sha256=%s fnv=0x%016llX n=%zu V=%.6f\n",
           (unsigned long long)a.puct_digest, hex, (unsigned long long)fnv, a.n_committed, a.last_value);

    const int32_t hi = gated.v[0];
    pchie_cpu_leaf leaf;
    pchie_cpu_leaf_init_ids(&leaf, 0.7, 0.0, &hi, 1);
    pchie_pch_stack rej;
    pchie_pch_stack_init(&rej, &leaf);
    stack_cfg(&rej, 123, 2, 8);
    pchie_pch_result rr;
    pchie_pch_result_init(&rr);
    const bool okr = pchie_pch_run(&rej, &m, &root, gated.v, gated.n, root_logits, nl, root_hidden, nh, &domain, "", NULL, &rr);
    check(okr && rr.ok, "real Little Nemo reject-path run completes");
    check(rr.gate_rejects == 0 && rr.last_gate_pass == true && rr.last_value > 0.0,
          "gate split: rejecting a PROMPT token no longer zeros V (gate sees proposals only)");
    {
        pchie_pch_stack bos_gated;
        pchie_pch_stack_init(&bos_gated, NULL);
        stack_cfg(&bos_gated, 123, 2, 8);
        pchie_pch_result rb;
        pchie_pch_result_init(&rb);
        const bool okb2 = pchie_pch_run(&bos_gated, &m, &root, prompt.v, prompt.n, root_logits, nl, root_hidden, nh,
                                        &domain, "", NULL, &rb);
        check(okb2 && rb.last_gate_pass == true && rb.last_value > 0.0 && rb.gate_rejects == 0,
              "gate split: BOS inside the trusted prompt no longer rejects leaves (OPEN ITEM closed)");
        pchie_pch_result_free(&rb);
        pchie_pch_stack_free(&bos_gated);
    }
    pchie_nemo_release(&m, &root, &err);
    const uint32_t live_end = live_pages(&m);
    check(live_end == 0, "no KV page leak after PchStack runs and root release");
    printf("[PCH-STACK] live_pages prompt=%u end=%u\n", live_prompt, live_end);

    pchie_pch_result_free(&a); pchie_pch_result_free(&b); pchie_pch_result_free(&c); pchie_pch_result_free(&d);
    pchie_pch_result_free(&rr);
    pchie_pch_stack_free(&rej);
    pchie_chain_destroy(&fnv1); pchie_chain_destroy(&fnv2); pchie_chain_destroy(&sha1); pchie_chain_destroy(&sha2);
    free(root_logits);
    free(root_hidden);
    pchie_ids_free(&prompt);
    pchie_ids_free(&gated);
    pchie_nemo_free(&m);
    pchie_htn_domain_free(&domain);
}

int main(void) {
    printf("[PCH] PchStack coordinator glue tests (PchGate path; original AcceptAllGate untouched)\n");
    test_unit_fixture();
    test_real_little_nemo();
    printf("[PCH] PchStack %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
