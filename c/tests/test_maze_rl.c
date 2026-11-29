/* Bolt PCHIE (C port) - rl::MazeRl in HeadlessMaze: `--dump` prints the parity/maze_rl_dump.cpp format (official
 * sources, poisoned oracle, null value, fail-closed cases, L2 miss/hit/reject through a scratch store, model modes);
 * `--dump-fast` skips the three slow model search modes (m_pv, m_p_null, m_v). No argument: the dump-fast run plus
 * rl_core self-checks (side chain, tuple seal, fold, plan memory refusal/broken link, untrusted contract).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/maze_rl.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0755)
#endif

static char g_dir[1024];
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[MAZE-RL] %-80s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void hex(const uint8_t *p, size_t n, char *out) { pchie_rl_to_hex(p, n, out); }
static void sha_actions(const int32_t *a, size_t n, char out[65]) {
    pchie_buf b;
    pchie_buf_init(&b);
    for (size_t i = 0; i < n; ++i) pchie_rl_append_i32(&b, a[i]);
    uint8_t h[32];
    pchie_sha256(b.data, b.len, h);
    hex(h, 32, out);
    pchie_buf_free(&b);
}
static void run(const char *name, uint64_t seed, pchie_maze_rl *r, pchie_nemo_model *model) {
    pchie_headless_maze m;
    pchie_hm_init(&m, seed, 16, 16);
    m.search_budget = 16;
    const pchie_maze_rl_hook hook = pchie_maze_rl_hm_hook(r);
    m.rl = &hook;
    pchie_hash_chain ch;
    pchie_chain_init_sha256(&ch);
    pchie_maze_result out;
    pchie_maze_result_init(&out);
    pchie_maze_rl_begin_run(r);
    const bool ok = model ? pchie_hm_run(&m, model, "", &ch, &out) : pchie_hm_run_unit(&m, "", &ch, &out);
    pchie_maze_rl_end_run(r);
    char acts[65], world[65] = "", chain[65], th[65], qh[65];
    sha_actions(out.actions, out.n_actions, acts);
    if (out.has_h_world_sha) hex(out.h_world_sha, 32, world);
    uint8_t head[32];
    const size_t hl = pchie_chain_head(&ch, head);
    hex(head, hl, chain);
    printf("%s seed=%llu ok=%d err=[%s] n=%zu acts=%s path=%d exit=%d world=%s chain=%s\n", name, (unsigned long long)seed,
           (int)ok, out.err, out.n_actions, acts, out.path_length, (int)out.reached_exit, world, chain);
    const pchie_maze_rl_stats *s = &r->st;
    hex(r->tuple_chain.head, 32, th);
    hex(r->qbp_chain.head, 32, qh);
    printf("  digest=%016llx tuple=%s/%zu qbp=%s/%zu tuples=%zu dec=%llu oc=%llu fwd=%llu le=%llu ch=%llu gfc=%llu mq=%llu mh=%llu mm=%llu mr=%llu maxctx=%u last_err=[%s]\n",
           (unsigned long long)s->tree_digest, th, r->tuple_chain.length, qh, r->qbp_chain.length, r->n_tuples,
           (unsigned long long)s->decisions, (unsigned long long)s->oracle_calls, (unsigned long long)s->model_forwards,
           (unsigned long long)s->model_leaf_evals, (unsigned long long)s->model_cache_hits, (unsigned long long)s->gate_fail_closed,
           (unsigned long long)s->mem_queries, (unsigned long long)s->mem_hits, (unsigned long long)s->mem_misses,
           (unsigned long long)s->mem_rejected, s->max_ctx_used, r->last_err);
    if (r->n_tuples) {
        char a[65], b[65];
        hex(r->seals[0], 32, a);
        hex(r->seals[r->n_tuples - 1], 32, b);
        printf("  seal0=%s sealN=%s\n", a, b);
    }
    pchie_maze_result_free(&out);
    pchie_chain_destroy(&ch);
    pchie_hm_free(&m);
}
static bool first_situation(const char *log, char out[65]) {
    out[0] = '\0';
    FILE *f = fopen(log, "rb");
    if (!f) return false;
    char line[4096];
    const bool got = fgets(line, sizeof line, f) != NULL;
    fclose(f);
    if (!got) return false;
    const char *p = strstr(line, "\"situation\":\"");
    if (!p) return false;
    snprintf(out, 65, "%.64s", p + 13);
    return true;
}
static void path_of(char *out, size_t cap, const char *what, const char *tag) { snprintf(out, cap, "%s/%s_%s.jsonl", g_dir, what, tag); }
static void qbp_case(uint64_t seed, int32_t frag, const char *tag) {
    char mem[1200], qlog[1200], tlog[1200], label[64], name[64];
    path_of(mem, sizeof mem, "mem", tag);
    path_of(qlog, sizeof qlog, "qbp", tag);
    path_of(tlog, sizeof tlog, "tuple", tag);
    remove(mem);
    remove(qlog);
    remove(tlog);
    snprintf(label, sizeof label, "qbp-%s", tag);
    int32_t first_act = 0;
    {
        pchie_plan_memory store;
        pchie_plan_memory_open(&store, mem, PCHIE_MIN_TRUTH_SIM);
        pchie_maze_rl r;
        pchie_maze_rl_init(&r);
        r.flags.qbp = true;
        r.memory = &store;
        r.qbp_log = qlog;
        r.tuple_log = tlog;
        r.run_label = label;
        snprintf(name, sizeof name, "qbp1-%s", tag);
        run(name, seed, &r, NULL);
        if (r.n_tuples) first_act = r.tuples[0].decision;
        pchie_memory_row row;
        memset(&row, 0, sizeof row);
        char sit[65];
        first_situation(qlog, sit);
        if (!pchie_rl_from_hex32(sit, strlen(sit), row.situation_hash)) printf("  no situation\n");
        int32_t pf[2] = {frag ? frag : first_act, 9};
        row.plan_fragment = pf;
        row.n_plan = 2;
        row.truth = PCHIE_TRUTH_SIM;
        store.run_live = true;
        const bool refused = !pchie_plan_memory_append(&store, &row) && store.last_append_refused;
        store.run_live = false;
        const bool app = pchie_plan_memory_append(&store, &row);
        char h[65];
        hex(store.head, 32, h);
        printf("  append live_refused=%d ok=%d size=%zu head=%s\n", (int)refused, (int)app, store.n_rows, h);
        pchie_maze_rl_free(&r);
        pchie_plan_memory_free(&store);
    }
    pchie_plan_memory store2;
    pchie_plan_memory_open(&store2, mem, PCHIE_MIN_TRUTH_SIM);
    char h2[65];
    hex(store2.head, 32, h2);
    printf("  reload ok=%d err=[%s] size=%zu head=%s\n", (int)store2.load_ok, store2.load_err, store2.n_rows, h2);
    pchie_maze_rl r2;
    pchie_maze_rl_init(&r2);
    r2.flags.qbp = true;
    r2.memory = &store2;
    r2.run_label = label;
    snprintf(name, sizeof name, "qbp2-%s", tag);
    run(name, seed, &r2, NULL);
    printf("  store hits=%zu misses=%zu\n", store2.hit_count, store2.miss_count);
    pchie_maze_rl_free(&r2);
    pchie_plan_memory human;
    pchie_plan_memory_open(&human, mem, PCHIE_MIN_TRUTH_HUMAN);
    pchie_maze_rl r3;
    pchie_maze_rl_init(&r3);
    r3.flags.qbp = true;
    r3.memory = &human;
    snprintf(name, sizeof name, "qbp3h-%s", tag);
    run(name, seed, &r3, NULL);
    pchie_maze_rl_free(&r3);
    pchie_plan_memory_free(&human);
    pchie_plan_memory_free(&store2);
}
static void mkdirs(const char *path) {
    char t[1024];
    snprintf(t, sizeof t, "%s", path);
    for (char *p = t + 1; *p; ++p)
        if (*p == '/') { *p = '\0'; MKDIR(t); *p = '/'; }
    MKDIR(t);
}
static int dump(bool fast) {
    const char *td = getenv("TMPDIR");
    snprintf(g_dir, sizeof g_dir, "%s/pchie_rl_dump/scratch/rl", td && *td ? td : "/tmp");
    mkdirs(g_dir);
    static const uint64_t seeds[] = {1, 2, 3, 7, 11};
    for (size_t i = 0; i < 5; ++i) {
        pchie_maze_rl r;
        pchie_maze_rl_init(&r); r.force_rl_loop = true; run("force", seeds[i], &r, NULL); pchie_maze_rl_free(&r);
        pchie_maze_rl_init(&r); r.force_rl_loop = true; r.poison_oracle = true; run("poison", seeds[i], &r, NULL); pchie_maze_rl_free(&r);
        pchie_maze_rl_init(&r); r.flags.puct_value = PCHIE_VALUE_NULL; run("null", seeds[i], &r, NULL); pchie_maze_rl_free(&r);
    }
    pchie_maze_rl r;
    pchie_maze_rl_init(&r); r.flags.fork_score = true; run("unwired", 1, &r, NULL); pchie_maze_rl_free(&r);
    pchie_maze_rl_init(&r); r.flags.qbp = true; run("qbp_nomem", 1, &r, NULL); pchie_maze_rl_free(&r);
    pchie_maze_rl_init(&r); r.flags.puct_prior = PCHIE_PRIOR_MODEL; run("nomodel", 1, &r, NULL); pchie_maze_rl_free(&r);
    qbp_case(1, 0, "hit");
    qbp_case(2, 12, "rej");
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) { printf("model: %s\n", perr.msg); return 0; }
    const char *te = getenv("PCHIE_THREADS");
    const int threads = te && atoi(te) > 0 ? atoi(te) : 1;
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, threads, &err)) { printf("model load: %s\n", err.msg); pchie_nemo_free(&m); return 0; }
    pchie_nemo_init_cache(&m, 1024, 8, &err);
    static const uint64_t ms[] = {1, 2};
    for (size_t i = 0; i < 2; ++i) {
        if (!fast) {
            pchie_maze_rl_init(&r); r.model = &m; r.max_ctx = 1024; r.flags.puct_prior = PCHIE_PRIOR_MODEL; r.flags.puct_value = PCHIE_VALUE_MODEL; run("m_pv", ms[i], &r, &m); pchie_maze_rl_free(&r);
            pchie_maze_rl_init(&r); r.model = &m; r.max_ctx = 1024; r.flags.puct_prior = PCHIE_PRIOR_MODEL; r.flags.puct_value = PCHIE_VALUE_NULL; run("m_p_null", ms[i], &r, &m); pchie_maze_rl_free(&r);
            pchie_maze_rl_init(&r); r.model = &m; r.max_ctx = 1024; r.flags.puct_value = PCHIE_VALUE_MODEL; run("m_v", ms[i], &r, &m); pchie_maze_rl_free(&r);
        }
        pchie_maze_rl_init(&r); r.model = &m; r.max_ctx = 1024; r.force_rl_loop = true; run("m_force", ms[i], &r, &m); pchie_maze_rl_free(&r);
    }
    pchie_maze_rl_init(&r); r.model = &m; r.flags.puct_prior = PCHIE_PRIOR_MODEL; r.max_ctx = 64; run("m_ctx64", 1, &r, &m); pchie_maze_rl_free(&r);
    pchie_nemo_free(&m);
    return 0;
}

static void self_checks(void) {
    pchie_rl_side_chain c;
    pchie_rl_chain_reset(&c);
    pchie_rl_chain_append_str(&c, "a");
    uint8_t cat[33] = {0};
    cat[32] = 'a';
    uint8_t want[32];
    pchie_sha256(cat, 33, want);
    check(c.length == 1 && memcmp(c.head, want, 32) == 0, "side chain: h_1 = SHA256(32 zero bytes || payload)");
    char e[160];
    check(!pchie_rl_chain_append_jsonl(&c, "/tmp/elsewhere.jsonl", "{}", e, sizeof e) &&
              strcmp(e, "side chain log must live under scratch/rl/") == 0 && c.length == 1,
          "side chain: a log outside scratch/rl/ is refused, chain unchanged");
    pchie_decision_tuple t;
    pchie_decision_tuple_init(&t);
    int32_t opts[2] = {7, 9}, dist[2] = {1 << 19, 1 << 19};
    t.options = opts; t.n_options = 2; t.distribution_q20 = dist; t.n_distribution = 2; t.decision = 9;
    uint8_t s[32];
    pchie_seal_decision_tuple(&t, s);
    check(pchie_tuple_rehashes_to(&t, s), "decision tuple: rehashes to its seal");
    t.decision = 7;
    check(!pchie_tuple_rehashes_to(&t, s), "decision tuple: a changed decision breaks the seal");
    const char *se = "";
    check(!pchie_may_step_back(PCHIE_CHAIN_OFFICIAL, &se) && pchie_may_step_back(PCHIE_CHAIN_SCRATCH, &se),
          "fork score: official-chain step_back refused, scratch allowed");
    pchie_fork_work_item a[3] = {{3, 30}, {1, 10}, {2, 20}}, b[3] = {{2, 20}, {3, 30}, {1, 10}};
    check(pchie_fold_digest(a, 3) == pchie_fold_digest(b, 3), "fold by work id: arrival order ignored");
    pchie_untrusted_request rq = {"<s>" PCHIE_IM_START_LITERAL, false, false};
    int32_t *v = NULL;
    size_t n = 0;
    check(pchie_rl_tokenize_untrusted(&rq, &v, &n, &se) && n == 15 && v[0] == '<', "untrusted: special strings stay plain bytes");
    free(v);
    rq.add_bos = true;
    check(!pchie_rl_tokenize_untrusted(&rq, &v, &n, &se) && strcmp(se, "tokenize_untrusted forbids BOS") == 0, "untrusted: BOS refused");
    char bad[1200];
    snprintf(bad, sizeof bad, "%s/broken.jsonl", g_dir);
    FILE *f = fopen(bad, "wb");
    if (f) {
        fputs("{\"situation_hash\":\"00\",\"plan_fragment\":[1]}\n", f);
        fclose(f);
    }
    pchie_plan_memory pm;
    pchie_plan_memory_open(&pm, bad, PCHIE_MIN_TRUTH_SIM);
    check(!pm.load_ok && pm.broken_link && strcmp(pm.load_err, "parse error at row 1") == 0, "plan memory: a bad row breaks the store (fail closed)");
    pchie_plan_memory_free(&pm);
    remove(bad);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--dump") == 0) return dump(false);
    if (argc > 1 && strcmp(argv[1], "--dump-fast") == 0) return dump(true);
    dump(true);
    self_checks();
    printf("[MAZE-RL] %s (%d failure(s))\n", g_fail ? "FAIL" : "ALL PASS", g_fail);
    return g_fail ? 1 : 0;
}
