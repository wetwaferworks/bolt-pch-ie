/* Bolt PCHIE (C port) - B4 CPU determinism gauntlet tests. Port of tests/pchie_determinism_gauntlet_test.cpp
 * (7227c05), same output. JoinJobDispatcher is the C fixed-range thread pool (pchie_join_dispatcher_new); a C++
 * worker exception is a C job returning false, reported by parallel_for after the join. The real section loads the
 * GGUF named by PCHIE_MODEL (the tiny Gemma4 fixture on the box). Hashes stay provisional / unlocked. */
#include "pchie_c/g4_kernels.h"
#include "pchie_c/gauntlet.h"
#include "pchie_c/gguf.h"
#include "pchie_c/search.h"
#include "pchie_c/sha256.h"
#include "pchie_c/thread_pool.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[GAUNTLET] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static uint64_t bits_of(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static uint64_t fnv_bytes(const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) { h ^= (uint64_t)b[i]; h *= 1099511628211ULL; }
    return h;
}
static bool collide8(const uint8_t *sha, uint64_t fnv) { return memcmp(&fnv, sha, 8) == 0; }
static void hex(const uint8_t *p, size_t n, char *out) { for (size_t i = 0; i < n; ++i) sprintf(out + 2 * i, "%02x", p[i]); out[2 * n] = 0; }

static void test_det_math_pins(void) {
    static const double xs[] = {1e-9, 0.1, 0.5, 1.0, 2.0, 3.14159, 1000.0, 262144.0};
    static const uint64_t want[] = {
        0xC034B927F32BFFB8ULL, 0xC0026BB1BBB55515ULL, 0xBFE62E42FEFA39EFULL, 0x0000000000000000ULL, 0x3FE62E42FEFA39EFULL,
        0x3FF250CF662ABF9AULL, 0x401BA18A998FFFA0ULL, 0x4028F40B5ED9812DULL, 0x3F35FA3DB7114E2BULL, 0x3FD136561ABDF00AULL,
        0x3FE0000000000000ULL, 0x3FE3EB2FD371BE79ULL, 0x3FEE7B7CBCF0EBF0ULL, 0x3FF9FDF8C0000000ULL, 0x40051CB440000000ULL,
        0x402A73EC00000000ULL, 0x3E21B48660000000ULL, 0x3FD78B5640000000ULL, 0x3FF0000000000000ULL, 0x4001CDE860000000ULL,
        0x40D5829DC0000000ULL};
    uint64_t got[32];
    int k = 0;
    for (int i = 0; i < 8; ++i) got[k++] = bits_of(pchie_det_ln(xs[i]));
    static const double sg[] = {-8.0, -1.0, 0.0, 0.5, 3.0};
    for (int i = 0; i < 5; ++i) got[k++] = bits_of(pchie_det_sigmoid(sg[i]));
    static const double pw[] = {2.0, 4.0, 40.0};
    for (int i = 0; i < 3; ++i) got[k++] = bits_of(pchie_det_pow(pw[i], 0.7));
    static const float ex[] = {-20.0f, -1.0f, 0.0f, 0.8f, 10.0f};
    for (int i = 0; i < 5; ++i) got[k++] = bits_of((double)pchie_exp_det(ex[i]));
    bool ok = sizeof want / sizeof want[0] == (size_t)k;
    for (int i = 0; ok && i < k; ++i) ok = got[i] == want[i];
    check(ok, "unit: Ln / Sigmoid / Pow / exp_deterministic bits pinned (amendment 2)");
}

typedef struct { int *hit; int count; int fail_at; } hit_ctx;
static bool hit_job(void *ctx, int k) {
    hit_ctx *c = ctx;
    if (k == c->fail_at) return false; /* the C++ worker throw */
    if (k >= 0 && k < c->count) c->hit[k] += k + 1 > 0 ? 1 : 0;
    return true;
}
static bool slot_job(void *ctx, int k) {
    hit_ctx *c = ctx;
    if (k >= 0 && k < c->count) c->hit[k] = k + 1;
    return true;
}
static void test_join_dispatcher(void) {
    static const int ns[] = {1, 2, 4, 8, 16};
    int sums[5] = {0};
    int visits = 0;
    char what[96];
    for (int i = 0; i < 5; ++i) {
        pchie_thread_pool *d = pchie_join_dispatcher_new(ns[i]);
        snprintf(what, sizeof what, "unit: JoinJobDispatcher(%d).size()", ns[i]);
        check(d && pchie_thread_pool_size(d) == ns[i], what);
        int hit[32] = {0};
        hit_ctx c = {hit, 32, -1};
        pchie_parallel_for(d, 32, slot_job, &c);
        bool once = true;
        int s = 0;
        for (int k = 0; k < 32; ++k) { if (hit[k] != k + 1) once = false; s += hit[k]; }
        sums[i] = s;
        snprintf(what, sizeof what, "unit: n=%d visits each index exactly once", ns[i]);
        check(once, what);
        visits += once ? 1 : 0;
        pchie_thread_pool_free(d);
    }
    check(visits == 5 && sums[0] == sums[1] && sums[1] == sums[2] && sums[2] == sums[3] && sums[3] == sums[4],
          "unit: parallel_for reduction is independent of worker count");
    {
        pchie_nemo_model m;
        pchie_nemo_init(&m);
        pchie_thread_pool *d8 = pchie_join_dispatcher_new(8);
        pchie_nemo_set_dispatcher(&m, d8);
        const int mid = pchie_nemo_dispatcher_size(&m);
        pchie_nemo_set_dispatcher(&m, NULL);
        const int back = pchie_nemo_dispatcher_size(&m);
        check(mid == 8 && back == 1, "unit: NemotronModel::set_dispatcher routes size 8 then back to serial 1");
        pchie_thread_pool_free(d8);
        pchie_nemo_free(&m);
    }
    int refused = 0;
    static const int bad[] = {0, -3, 17};
    for (int i = 0; i < 3; ++i) {
        pchie_thread_pool *d = pchie_join_dispatcher_new(bad[i]);
        if (!d) ++refused; else pchie_thread_pool_free(d);
    }
    check(refused == 3, "unit: workers <=0 or >16 are refused when the dispatcher is built");
}

static void rec(pchie_gauntlet_trace *t, uint32_t kind, const uint8_t *p, size_t n) {
    pchie_chain_record r = {kind, p, n};
    pchie_chain_append(&t->chain, &r, NULL);
}
static bool trace_heads_equal(const pchie_gauntlet_trace *a, const pchie_gauntlet_trace *b) {
    uint8_t ha[32], hb[32];
    const size_t na = pchie_chain_head(&a->chain, ha), nb = pchie_chain_head(&b->chain, hb);
    return na == nb && memcmp(ha, hb, na) == 0;
}
static bool fnv_heads_equal(const pchie_gauntlet_trace *a, const pchie_gauntlet_trace *b) {
    uint8_t ha[32], hb[32];
    const size_t na = pchie_chain_head(&a->fnv, ha), nb = pchie_chain_head(&b->fnv, hb);
    return na == nb && na == 8 && memcmp(ha, hb, na) == 0;
}
static void test_chain_trace(void) {
    pchie_gauntlet_trace a, b, c;
    pchie_gtrace_init(&a, false); pchie_gtrace_init(&b, false); pchie_gtrace_init(&c, false);
    pchie_gtrace_reset(&a);
    pchie_gtrace_reset(&b);
    static const uint8_t p1[4] = {1, 2, 3, 4}, p2[1] = {9}, p3[4] = {7, 8, 9, 10};
    rec(&a, PCHIE_REC_CUSTOM, p1, 4); rec(&a, PCHIE_REC_EXPANSION, p2, 1); rec(&a, PCHIE_REC_COMMIT, p3, 4);
    rec(&b, PCHIE_REC_CUSTOM, p1, 4); rec(&b, PCHIE_REC_EXPANSION, p2, 1); rec(&b, PCHIE_REC_COMMIT, p3, 4);
    check(pchie_gtrace_length(&a) == 3 && a.n == 3 && a.kinds[0] == PCHIE_REC_CUSTOM && a.kinds[2] == PCHIE_REC_COMMIT,
          "unit: GauntletChainTrace records kinds in append order");
    uint8_t h[32];
    check(trace_heads_equal(&a, &b) && pchie_chain_head(&a.chain, h) == 32 && fnv_heads_equal(&a, &b),
          "unit: identical records => identical SHA-256 and FNV heads");
    check(pchie_gauntlet_first_diff(&a, &b).index < 0, "unit: first_diff of identical traces is empty");
    rec(&c, PCHIE_REC_CUSTOM, p1, 4); rec(&c, PCHIE_REC_SELECTION, p2, 1); rec(&c, PCHIE_REC_COMMIT, p3, 4);
    const pchie_gauntlet_diff d = pchie_gauntlet_first_diff(&a, &c);
    check(d.index == 1 && d.kind_a == PCHIE_REC_EXPANSION && d.kind_b == PCHIE_REC_SELECTION,
          "unit: first_diff names the first differing step and both record kinds");
    pchie_chain_head(&a.chain, h);
    const uint64_t fnv = fnv_bytes(h, 32);
    check(!collide8(h, fnv), "unit: trace SHA-256 head FNV != first 8 bytes of SHA-256");
    if (collide8(h, fnv)) printf("[GAUNTLET] ALERT: FNV vs SHA disagreement FAILED on chain head -- report it immediately\n");
    pchie_gtrace_free(&a); pchie_gtrace_free(&b); pchie_gtrace_free(&c);
}

static const char *kind_name(uint32_t k) {
    switch (k) {
        case PCHIE_REC_GENESIS: return "Genesis";
        case PCHIE_REC_MODEL: return "Model";
        case PCHIE_REC_CONFIG: return "Config";
        case PCHIE_REC_PROMPT: return "Prompt";
        case PCHIE_REC_EXPANSION: return "Expansion";
        case PCHIE_REC_SELECTION: return "Selection";
        case PCHIE_REC_LEAF_VALUE: return "LeafValue";
        case PCHIE_REC_BACKUP: return "Backup";
        case PCHIE_REC_COMMIT: return "Commit";
        case PCHIE_REC_HANDSHAKE: return "Handshake";
        case PCHIE_REC_GATE_VERDICT: return "GateVerdict";
        case PCHIE_REC_CUSTOM: return "Custom";
        default: return "Other";
    }
}

static void test_unit_gauntlet(void) {
    pchie_headless_maze ref;
    pchie_hm_init(&ref, 1, 16, 16);
    pchie_gauntlet_trace ref_ch;
    pchie_gtrace_init(&ref_ch, false);
    pchie_gtrace_reset(&ref_ch);
    pchie_maze_result rr;
    pchie_maze_result_init(&rr);
    const bool ref_ok = pchie_hm_run_unit(&ref, "", &ref_ch.chain, &rr);
    check(ref_ok && rr.ok && rr.reached_exit && rr.within_oracle, "unit: reference maze seed=1 run succeeds (within 1.2x BFS)");

    pchie_gauntlet g;
    pchie_gauntlet_init(&g);
    static const int w5[5] = {1, 2, 4, 8, 16};
    pchie_gauntlet_set_workers(&g, w5, 5);
    g.runs = 100;
    g.seed = 1;
    pchie_gauntlet_result out;
    pchie_gauntlet_result_init(&out);
    const bool ok = pchie_gauntlet_run_unit(&g, &out);
    check(ok && out.pass && out.n_rows == 5, "unit: 100-run gauntlet over workers 1,2,4,8,16 passes");
    bool rows_ok = out.n_rows == 5;
    for (size_t i = 0; i < out.n_rows; ++i) {
        const pchie_gauntlet_row *row = &out.rows[i];
        if (!(row->runs == 100 && row->unique_hashes == 1 && row->b1_failures == 0 && row->pass &&
              memcmp(row->head_sha, out.ref_head_sha, 32) == 0 && row->first_diff.index < 0))
            rows_ok = false;
    }
    check(rows_ok, "unit: each row is 100/100, unique_hashes=1, same H_bolt, no first_diff");
    uint8_t rh[32];
    pchie_chain_head(&ref_ch.chain, rh);
    check(out.has_ref && memcmp(out.ref_head_sha, rh, 32) == 0 && memcmp(out.ref_world_sha, rr.h_world_sha, 32) == 0,
          "unit: gauntlet H_bolt and H_world match the reference maze run_unit");
    check(out.ref_chain_length == pchie_gtrace_length(&ref_ch) && out.ref_chain_length > 0,
          "unit: gauntlet chain length matches the reference maze run");
    const uint64_t hfnv = fnv_bytes(out.ref_head_sha, 32);
    check(out.has_ref && !collide8(out.ref_head_sha, hfnv), "unit: H_bolt FNV != first 8 bytes of SHA-256");
    if (collide8(out.ref_head_sha, hfnv)) printf("[GAUNTLET] ALERT: FNV vs SHA disagreement FAILED on unit H_bolt -- report it immediately\n");
    if (out.n_rows && out.has_ref) {
        uint64_t first8 = 0;
        memcpy(&first8, out.ref_head_sha, 8);
        const bool agree = out.rows[0].head_fnv == first8;
        check(!agree, "unit: FNV-1a64 chain head != first 8 bytes of SHA-256 H_bolt");
        if (agree) printf("[GAUNTLET] ALERT: FNV chain head agrees with first 8 of SHA-256 H_bolt -- report it immediately\n");
    }
    char hx[65] = "";
    if (out.has_ref) hex(out.ref_head_sha, 32, hx);
    printf("[GAUNTLET] unit H_bolt sha256=%s chain_len=%zu (provisional, unlocked)\n", hx, out.ref_chain_length);

    pchie_gauntlet gp;
    pchie_gauntlet_init(&gp);
    static const int w2[2] = {1, 2};
    pchie_gauntlet_set_workers(&gp, w2, 2);
    gp.runs = 8;
    gp.seed = 1;
    gp.pc = 1;
    gp.pr = 3;
    pchie_gauntlet_result bad;
    pchie_gauntlet_result_init(&bad);
    const bool pok = pchie_gauntlet_run_unit(&gp, &bad);
    const pchie_gauntlet_row *failed = NULL;
    for (size_t i = 0; i < bad.n_rows; ++i) if (!bad.rows[i].pass) failed = &bad.rows[i];
    check(pok == false && !bad.pass && failed && failed->workers == 2 && failed->first_diff_run == 3 && failed->first_diff.index >= 0,
          "unit: set_perturb fails the named row and reports first differing step");
    if (failed && failed->first_diff.index >= 0)
        printf("[GAUNTLET] perturb first diff run=%d step=%lld kind_a=%s kind_b=%s\n", failed->first_diff_run,
               (long long)failed->first_diff.index, kind_name(failed->first_diff.kind_a), kind_name(failed->first_diff.kind_b));
    check(pchie_gauntlet_run_cuda_unsupported(&bad) == false && !bad.pass && strstr(bad.err, "CUDA") != NULL,
          "unit: CUDA configuration fails cleanly (not faked)");
    check(pchie_gauntlet_run_b3_unsupported(&bad) == false && !bad.pass && strstr(bad.err, "Trace fixture") != NULL,
          "unit: Trace fixture fails cleanly (not built, not faked)");
    pchie_gauntlet_result_free(&bad);
    pchie_gauntlet_result_free(&out);
    pchie_maze_result_free(&rr);
    pchie_gtrace_free(&ref_ch);
    pchie_hm_free(&ref);
}

static void test_adversarial(void) {
    static const uint8_t one[1] = {1}, two[1] = {2}, ten[1] = {10}, eleven[1] = {11}, p123[3] = {1, 2, 3}, nine[1] = {9},
                         seven[1] = {7}, four[1] = {4};
    pchie_gauntlet_trace longc, shortc;
    pchie_gtrace_init(&longc, false); pchie_gtrace_init(&shortc, false);
    rec(&longc, PCHIE_REC_CUSTOM, one, 1); rec(&longc, PCHIE_REC_COMMIT, two, 1);
    rec(&shortc, PCHIE_REC_CUSTOM, one, 1);
    const pchie_gauntlet_diff dl = pchie_gauntlet_first_diff(&longc, &shortc);
    check(dl.index == 1 && dl.kind_a_present && !dl.kind_b_present && dl.kind_a == PCHIE_REC_COMMIT,
          "adversarial: first_diff of a shorter chain names the missing index and kind");
    pchie_gtrace_free(&longc); pchie_gtrace_free(&shortc);

    pchie_gauntlet_trace q1, q2;
    pchie_gtrace_init(&q1, false); pchie_gtrace_init(&q2, false);
    rec(&q1, PCHIE_REC_EXPANSION, ten, 1);
    rec(&q2, PCHIE_REC_EXPANSION, eleven, 1);
    const pchie_gauntlet_diff dp = pchie_gauntlet_first_diff(&q1, &q2);
    check(dp.index == 0 && dp.kind_a == PCHIE_REC_EXPANSION && dp.kind_b == PCHIE_REC_EXPANSION,
          "adversarial: first_diff of same-kind different payload is index 0");
    pchie_gtrace_free(&q1); pchie_gtrace_free(&q2);

    pchie_gauntlet_trace a, b;
    pchie_gtrace_init(&a, false); pchie_gtrace_init(&b, false);
    rec(&a, PCHIE_REC_CUSTOM, p123, 3); rec(&a, PCHIE_REC_EXPANSION, nine, 1); rec(&a, PCHIE_REC_COMMIT, seven, 1);
    uint8_t mid[32];
    memcpy(mid, a.heads[0], 32);
    pchie_chain_restore_head(&a.chain, mid, 32, 1);
    rec(&a, PCHIE_REC_SELECTION, four, 1);
    rec(&b, PCHIE_REC_CUSTOM, p123, 3); rec(&b, PCHIE_REC_SELECTION, four, 1);
    check(pchie_gtrace_length(&a) == 2 && trace_heads_equal(&a, &b) && fnv_heads_equal(&a, &b) && a.n == 2 &&
              a.kinds[1] == PCHIE_REC_SELECTION,
          "adversarial: GauntletChainTrace restore_head then append matches a fresh chain");
    pchie_gtrace_free(&a); pchie_gtrace_free(&b);
    {
        pchie_thread_pool *d = pchie_join_dispatcher_new(2);
        int hit[5] = {0};
        hit_ctx c = {hit, 5, -1};
        pchie_parallel_for(d, 5, hit_job, &c);
        bool okp = true;
        for (int i = 0; i < 5; ++i) if (hit[i] != 1) okp = false;
        check(okp && pchie_thread_pool_size(d) == 2, "adversarial: workers=2, count=5 visits each index once");
        pchie_thread_pool_free(d);
    }
    {
        pchie_thread_pool *d = pchie_join_dispatcher_new(4);
        int hit[8] = {0};
        hit_ctx c = {hit, 8, 5};
        const bool threw = !pchie_parallel_for(d, 8, hit_job, &c); /* reported on the coordinator after the join */
        check(threw, "adversarial: worker exception is rethrown after join");
        pchie_thread_pool_free(d);
    }
    {
        pchie_gauntlet g;
        pchie_gauntlet_init(&g);
        pchie_gauntlet_set_workers(&g, NULL, 0);
        g.runs = 2;
        pchie_gauntlet_result out;
        pchie_gauntlet_result_init(&out);
        check(pchie_gauntlet_run_unit(&g, &out) == false && !out.pass && strstr(out.err, "workers") != NULL,
              "adversarial: empty workers list fails cleanly");
        pchie_gauntlet_result_free(&out);
    }
    {
        pchie_gauntlet g;
        pchie_gauntlet_init(&g);
        static const int w1[1] = {1};
        pchie_gauntlet_set_workers(&g, w1, 1);
        g.runs = 3;
        g.seed = 2;
        pchie_gauntlet_result out;
        pchie_gauntlet_result_init(&out);
        const bool ok = pchie_gauntlet_run_unit(&g, &out);
        check(ok && out.pass && out.n_rows == 1 && out.rows[0].unique_hashes == 1 && out.rows[0].runs == 3 && out.has_ref,
              "adversarial: seed=2 unit 3/3 is deterministic (not a golden)");
        pchie_gauntlet_result_free(&out);
    }
}

static uint32_t live_pages(pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}
static void test_real_little_nemo(void) {
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    const char *te = getenv("PCHIE_THREADS"); /* model pool size (default 1); output is the same at every size */
    const int threads = te && atoi(te) > 0 ? atoi(te) : 1;
    if (!pchie_nemo_load(&m, path, threads, &err)) {
        check(false, "real-weight gauntlet: NemotronModel::load(Little Nemo) succeeds");
        printf("[GAUNTLET] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    pchie_nemo_init_cache(&m, 32, 8, &err);
    const uint32_t live0 = live_pages(&m);
    pchie_gauntlet g;
    pchie_gauntlet_init(&g);
    static const int w5[5] = {1, 2, 4, 8, 16};
    pchie_gauntlet_set_workers(&g, w5, 5);
    g.runs = 2;
    g.seed = 1;
    pchie_gauntlet_result out;
    pchie_gauntlet_result_init(&out);
    const bool ok = pchie_gauntlet_run(&g, &m, &out);
    check(ok && out.pass && out.n_rows == 5, "real Little Nemo: 2-run gauntlet over 1,2,4,8,16 workers passes");
    bool rows_ok = out.n_rows == 5;
    for (size_t i = 0; i < out.n_rows; ++i) {
        const pchie_gauntlet_row *row = &out.rows[i];
        if (!(row->runs == 2 && row->unique_hashes == 1 && row->b1_failures == 0 && row->pass &&
              memcmp(row->head_sha, out.ref_head_sha, 32) == 0 && row->first_diff.index < 0))
            rows_ok = false;
    }
    check(rows_ok, "real Little Nemo: each worker row is 2/2, one H_bolt, no first_diff");
    check(out.has_ref, "real Little Nemo: H_bolt and H_world SHA-256 are 32 bytes");
    const uint64_t hfnv = fnv_bytes(out.ref_head_sha, 32);
    check(!collide8(out.ref_head_sha, hfnv), "real Little Nemo: H_bolt FNV != first 8 bytes of SHA-256");
    if (collide8(out.ref_head_sha, hfnv)) printf("[GAUNTLET] ALERT: FNV vs SHA disagreement FAILED on real H_bolt -- report it immediately\n");
    if (out.n_rows && out.has_ref) {
        uint64_t first8 = 0;
        memcpy(&first8, out.ref_head_sha, 8);
        const bool agree = out.rows[0].head_fnv == first8;
        check(!agree, "real Little Nemo: FNV-1a64 chain head != first 8 bytes of SHA-256 H_bolt");
        if (agree) printf("[GAUNTLET] ALERT: FNV chain head agrees with first 8 of SHA-256 H_bolt -- report it immediately\n");
    }
    char hh[65] = "", hw[65] = "";
    if (out.has_ref) { hex(out.ref_head_sha, 32, hh); hex(out.ref_world_sha, 32, hw); }
    printf("[GAUNTLET] real H_bolt sha256=%s fnv=0x%016llX world=%s (provisional, unlocked)\n", hh, (unsigned long long)hfnv, hw);
    const uint32_t live_end = live_pages(&m);
    check(live_end == live0, "real Little Nemo: no KV page leak after the gauntlet");
    printf("[GAUNTLET] live_pages start=%u end=%u\n", live0, live_end);
    pchie_gauntlet_result_free(&out);
    pchie_nemo_free(&m);
}

int main(int argc, char **argv) {
    const bool unit_only = argc > 1 && strcmp(argv[1], "--unit") == 0;
    printf("[GAUNTLET] CPU determinism gauntlet tests (PchStack/maze; CUDA/Trace fixture/UI deferred)\n");
    test_det_math_pins();
    test_join_dispatcher();
    test_chain_trace();
    test_unit_gauntlet();
    test_adversarial();
    if (!unit_only) test_real_little_nemo();
    printf("[GAUNTLET] gauntlet %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
