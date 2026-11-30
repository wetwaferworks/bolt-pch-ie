/* Bolt PCHIE (C port) - reasoning-layer contracts and flags-off identity (port of tests/rl/pchie_rl_contract_test.cpp,
 * same output line for line). LABELED UNIT-TEST FIXTURE ONLY where the L6 stubs are loaded; the stubs are copied to
 * tests/fixtures/reasoning/data/labels/v0. The flags-off official-token regression stays deferred as in the C++.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/rl_layers.h"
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

static int g_fail = 0;
static char g_root[1024];
static void check(bool ok, const char *what) {
    printf("[RL] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void mkdirs(const char *path) {
    char t[1024];
    snprintf(t, sizeof t, "%s", path);
    for (char *p = t + 1; *p; ++p)
        if (*p == '/') { *p = '\0'; MKDIR(t); *p = '/'; }
    MKDIR(t);
}
static const char *at(const char *rel) { /* g_root + "/" + rel (one at a time) */
    static char b[2][1200];
    static int k = 0;
    k ^= 1;
    snprintf(b[k], sizeof b[k], "%s/%s", g_root, rel);
    return b[k];
}
static void test_root_init(void) {
    const char *td = getenv("TMPDIR");
    snprintf(g_root, sizeof g_root, "%s/pchie-rl-contract/scratch/rl/tmp-test", td && *td ? td : "/tmp");
    mkdirs(g_root);
}
/* clean_tree: the C++ remove_all's the tree; the test only ever writes these files. */
static void clean_tree(void) {
    static const char *files[] = {"hash_moves.jsonl", "mem/verified.jsonl", "mem/mixed.jsonl", "mem/tamper.jsonl"};
    for (size_t i = 0; i < sizeof files / sizeof files[0]; ++i) remove(at(files[i]));
    mkdirs(g_root);
}
/* Strict C11 has no S_ISDIR: a directory "exists" here when its first stub opens (the C++ asks is_directory). */
static bool is_dir(const char *p) {
    char f[1300];
    snprintf(f, sizeof f, "%s/L6-v0-001.json", p);
    FILE *fp = fopen(f, "rb");
    if (fp) fclose(fp);
    return fp != NULL;
}
/* labels_dir: walk up from cwd for reasoning/data/labels/v0 (C++ layout) or tests/fixtures/... (this tree). */
static bool labels_dir(char *out, size_t cap) {
    static const char *rels[] = {"reasoning/data/labels/v0", "tests/fixtures/reasoning/data/labels/v0"};
    char base[1024] = ".";
    for (int i = 0; i < 10; ++i) {
        for (size_t r = 0; r < 2; ++r) {
            snprintf(out, cap, "%s/%s", base, rels[r]);
            if (is_dir(out)) {
                strncat(out, "/", cap - strlen(out) - 1);
                return true;
            }
        }
        strncat(base, "/..", sizeof base - strlen(base) - 1);
    }
    out[0] = '\0';
    return false;
}
static pchie_symbol_grid grid3(const char *g[3]) {
    pchie_symbol_grid s = {1, g, 3};
    return s;
}

static void test_flags_off_identity(void) {
    const pchie_rl_flags f = pchie_rl_official_defaults();
    pchie_rl_hooks hooks;
    memset(&hooks, 0, sizeof hooks);
    check(pchie_rl_flags_off_hooks_are_idle(&f, &hooks), "flags-off identity: hooks idle, official_clean");
    const char *log = at("hash_moves.jsonl");
    check(pchie_hash_move_count(log) == 0, "flags-off identity: no hash_moves.jsonl records exist");
    pchie_hash_move rec;
    memset(&rec, 0, sizeof rec);
    rec.run_id = "rl-flags-off";
    rec.token = "H_world";
    rec.cause = "should not be written to an official path";
    rec.attribution = "unknown";
    char err[160];
    check(!pchie_append_hash_move("/tmp/official-chain.jsonl", &rec, err, sizeof err) && err[0],
          "hash-move append refuses a path outside scratch/rl/");
    check(pchie_hash_move_count(log) == 0, "refused append wrote 0 records");
    pchie_rl_side_chain side;
    pchie_rl_chain_reset(&side);
    char hx[65], zeros[65];
    pchie_rl_to_hex(side.head, 32, hx);
    memset(zeros, '0', 64);
    zeros[64] = '\0';
    check(side.length == 0 && strcmp(hx, zeros) == 0, "scratch side chain starts at 32 zero bytes");
    check(!pchie_rl_chain_append_jsonl(&side, "/tmp/official-side.jsonl", "{}", err, sizeof err),
          "side chain refuses a path outside scratch/rl/");
    check(side.length == 0, "refused side-chain write did not advance the head");
}
static void test_hash_move_scratch(void) {
    const char *log = at("hash_moves.jsonl");
    pchie_hash_move rec = {"rl-L1-fixture", "pchie_rl_contract_test", "tree_digest", "tree digest", "aaa", "bbb",
                           "post-gate-split baseline (98 tokens)", "L1:--rl-puct-model", "L1 value/prior source = model",
                           "single-flag ablation", false};
    char err[160];
    check(pchie_append_hash_move(log, &rec, err, sizeof err) && !err[0], "hash-move append under scratch/rl/ succeeds");
    check(pchie_hash_move_count(log) == 1, "one hash-move record written");
    remove(log);
    check(pchie_hash_move_count(log) == 0, "fixture record cleaned; default log empty again");
}
static void test_l1(void) {
    pchie_leaf_source oracle, model, null_src, poison;
    pchie_leaf_source_init(&oracle, PCHIE_LEAF_ORACLE);
    pchie_leaf_source_init(&model, PCHIE_LEAF_MODEL);
    pchie_leaf_source_init(&null_src, PCHIE_LEAF_NULL);
    const pchie_rl_flags off = pchie_rl_official_defaults();
    pchie_leaf_source *src = pchie_make_leaf_value_source(&off, &oracle, &model, &null_src);
    check(src == &oracle && strcmp(pchie_leaf_source_name(src), "oracle") == 0, "flags off: leaf source is oracle");
    pchie_rl_leaf_ctx ctx = {0, NULL, 0, 0};
    const pchie_leaf_value v0 = pchie_leaf_source_value(src, &ctx);
    check(v0.source_tag == PCHIE_LEAF_SRC_ORACLE && v0.q20 == PCHIE_RL_Q20, "oracle at distance 0 is Q20");
    ctx.bfs_distance = 1;
    const pchie_leaf_value v1 = pchie_leaf_source_value(&oracle, &ctx);
    check(v1.q20 == PCHIE_RL_Q20 / 2, "oracle at distance 1 is Q20/2 (1/(1+1))");
    const pchie_leaf_value v1b = pchie_leaf_source_value(&oracle, &ctx);
    check(v1.q20 == v1b.q20 && v1.source_tag == v1b.source_tag, "oracle is deterministic");

    pchie_leaf_source_init(&poison, PCHIE_LEAF_POISON);
    model.closer = PCHIE_RL_Q20;
    model.farther = model.stuck = 0;
    const char *on_args[] = {"--rl-puct-model"};
    const pchie_rl_flags on = pchie_rl_parse_args(on_args, 1).flags;
    pchie_leaf_source *msrc = pchie_make_leaf_value_source(&on, &oracle, &model, &null_src);
    check(msrc == &model, "--rl-puct-model selects ModelLeafValue");
    oracle.called = false;
    const pchie_leaf_value mv = pchie_leaf_source_value(msrc, &ctx);
    check(mv.source_tag == PCHIE_LEAF_SRC_MODEL && mv.q20 == PCHIE_RL_Q20, "model closer-mass = 1 is Q20");
    check(!oracle.called && !poison.called, "oracle-poison: model path does not call the oracle");
    (void)pchie_leaf_source_value(&poison, &ctx);
    check(poison.called, "poison oracle would fire if selected (control)");

    const char *nf_args[] = {"--rl-puct-value=null"};
    const pchie_rl_flags nf = pchie_rl_parse_args(nf_args, 1).flags;
    pchie_leaf_source *nsrc = pchie_make_leaf_value_source(&nf, &oracle, &model, &null_src);
    check(nsrc == &null_src && pchie_leaf_source_value(nsrc, &ctx).source_tag == PCHIE_LEAF_SRC_NULL, "null control selected");
    check(pchie_leaf_source_value(&null_src, &ctx).q20 == PCHIE_RL_Q20 / 2, "null control is the uniform Q20/2 constant");

    pchie_prior_edge edges[3] = {{10, 1000, false}, {99, 2000, false}, {11, 3000, false}};
    const int32_t rej[1] = {99};
    pchie_apply_gate_fail_closed(rej, 1, edges, 3);
    check(edges[0].prior_q20 == 1000 && !edges[0].fail_closed, "legal edge prior unchanged");
    check(edges[1].prior_q20 == 0 && edges[1].fail_closed, "illegal-move edge prior 0 and fail-closed");
    check(pchie_prior_source_from_flags(&off) == PCHIE_PRIOR_SOURCE_CURRENT_MIX, "flags off: prior source is current mix");
    check(pchie_prior_source_from_flags(&on) == PCHIE_PRIOR_SOURCE_MODEL_LOGITS, "L1 flag: prior source is model logits");
}
static pchie_situation_key key_of(uint32_t task, const int32_t *obs, size_t n) {
    pchie_situation_key k;
    memset(&k, 0, sizeof k);
    k.task_id = task;
    k.obs_tokens = obs;
    k.n_obs = n;
    return k;
}
static pchie_memory_row row_of(const pchie_situation_key *k, int32_t *frag, size_t n, pchie_truth truth) {
    pchie_memory_row r;
    memset(&r, 0, sizeof r);
    pchie_situation_hash(k, r.situation_hash);
    r.plan_fragment = frag;
    r.n_plan = n;
    r.truth = (uint8_t)truth;
    return r;
}
static void test_l2(void) {
    mkdirs(at("mem"));
    const int32_t obs[3] = {1, 2, 3};
    const pchie_memory_row *hit = NULL;
    {
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, at("mem/verified.jsonl"), PCHIE_MIN_TRUTH_SIM);
        check(mem.load_ok && mem.n_rows == 0, "empty store loads as empty");
        const pchie_situation_key key = key_of(1, obs, 3);
        const bool miss = pchie_plan_memory_query(&mem, &key, &hit);
        check(!miss && mem.miss_count == 1, "empty store: miss recorded");
        mem.run_live = true;
        int32_t eee[3] = {1, 1, 1};
        const pchie_memory_row row = row_of(&key, eee, 3, PCHIE_TRUTH_SIM);
        check(!pchie_plan_memory_append(&mem, &row) && mem.last_append_refused, "mid-run write is refused");
        mem.run_live = false;
        check(pchie_plan_memory_append(&mem, &row), "between-run write of a verified row succeeds");
        check(mem.n_rows == 1, "store has one row");
        pchie_plan_memory_free(&mem);
    }
    {
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, at("mem/verified.jsonl"), PCHIE_MIN_TRUTH_SIM);
        check(mem.load_ok && mem.n_rows == 1, "store reloads one chained row");
        const pchie_situation_key key = key_of(1, obs, 3);
        const bool h = pchie_plan_memory_query(&mem, &key, &hit);
        check(h && hit->n_plan == 3 && mem.hit_count == 1, "seeded verified fragment is a hit");
        check(h && hit->chain_valid && hit->truth == PCHIE_TRUTH_SIM, "hit is chain_valid and SimVerified");
        pchie_plan_memory_free(&mem);
    }
    {
        const char *p2 = at("mem/mixed.jsonl");
        char p2c[1200];
        snprintf(p2c, sizeof p2c, "%s", p2);
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, p2c, PCHIE_MIN_TRUTH_SIM);
        const pchie_situation_key ku = key_of(2, NULL, 0), kr = key_of(3, NULL, 0), kh = key_of(4, NULL, 0);
        int32_t f0[1] = {0}, f2[1] = {2};
        const pchie_memory_row u = row_of(&ku, f0, 1, PCHIE_TRUTH_UNVERIFIED), r = row_of(&kr, f0, 1, PCHIE_TRUTH_REFUTED),
                               h = row_of(&kh, f2, 1, PCHIE_TRUTH_HUMAN);
        check(pchie_plan_memory_append(&mem, &u) && pchie_plan_memory_append(&mem, &r) && pchie_plan_memory_append(&mem, &h),
              "mixed-truth rows append");
        const bool qu = pchie_plan_memory_query(&mem, &ku, &hit);
        const bool qr = !qu && pchie_plan_memory_query(&mem, &kr, &hit);
        check(!qu && !qr, "unverified and refuted are never returned");
        check(pchie_plan_memory_query(&mem, &kh, &hit), "HumanVerified is returned at min-truth=sim");
        pchie_plan_memory human;
        pchie_plan_memory_open(&human, p2c, PCHIE_MIN_TRUTH_HUMAN);
        check(pchie_plan_memory_query(&human, &kh, &hit), "min-truth=human returns HumanVerified");
        pchie_plan_memory_free(&human);
        pchie_plan_memory_free(&mem);
    }
    {
        char p3[1200];
        snprintf(p3, sizeof p3, "%s", at("mem/tamper.jsonl"));
        const int32_t o7[1] = {7};
        const pchie_situation_key k = key_of(9, o7, 1);
        {
            pchie_plan_memory mem;
            pchie_plan_memory_open(&mem, p3, PCHIE_MIN_TRUTH_SIM);
            int32_t f1[1] = {1};
            const pchie_memory_row row = row_of(&k, f1, 1, PCHIE_TRUTH_SIM);
            check(pchie_plan_memory_append(&mem, &row), "tamper fixture wrote one honest row");
            pchie_plan_memory_free(&mem);
        }
        {
            char line[4096] = "";
            FILE *in = fopen(p3, "rb");
            if (in) {
                if (!fgets(line, sizeof line, in)) line[0] = '\0';
                fclose(in);
            }
            line[strcspn(line, "\n")] = '\0';
            char *pos = strstr(line, "\"row_hash\":\"");
            check(pos != NULL, "tamper fixture has row_hash");
            if (pos && pos[12]) pos[12] = pos[12] == 'a' ? 'b' : 'a';
            FILE *out = fopen(p3, "wb");
            if (out) {
                fprintf(out, "%s\n", line);
                fclose(out);
            }
        }
        pchie_plan_memory mem;
        pchie_plan_memory_open(&mem, p3, PCHIE_MIN_TRUTH_SIM);
        check(!mem.load_ok && mem.broken_link, "tampered row_hash reports a broken link");
        check(!pchie_plan_memory_query(&mem, &k, &hit), "tampered row is never returned");
        pchie_plan_memory_free(&mem);
    }
    {
        pchie_prior_edge e[1] = {{99, 4096, false}};
        const int32_t rej[1] = {99};
        pchie_apply_gate_fail_closed(rej, 1, e, 1);
        check(e[0].fail_closed && e[0].prior_q20 == 0, "poisoned fragment (illegal move) is rejected by the gate and fails closed");
    }
}
static void test_l3(void) {
    /* The C++ step_back_allowed_v is a compile-time trait; here it is the same runtime rule, checked twice. */
    const char *err = "";
    check(pchie_may_step_back(PCHIE_CHAIN_SCRATCH, &err), "compile-time: scratch step_back allowed");
    check(!pchie_may_step_back(PCHIE_CHAIN_OFFICIAL, &err), "compile-time: official step_back forbidden");
    err = "";
    check(!pchie_may_step_back(PCHIE_CHAIN_OFFICIAL, &err) && strstr(err, "official") != NULL,
          "runtime: official-chain step_back is refused");
    check(pchie_may_step_back(PCHIE_CHAIN_SCRATCH, &err) && !err[0], "runtime: scratch step_back allowed");

    int32_t opts[4] = {0, 1, 2, 3}, dist[4] = {100, 200, 300, 400};
    pchie_decision_tuple t;
    pchie_decision_tuple_init(&t);
    memset(t.state_hash, 0x11, 32);
    t.options = opts;
    t.n_options = 4;
    t.decision = 1;
    t.distribution_q20 = dist;
    t.n_distribution = 4;
    t.confidence_q20 = 200;
    memset(t.weights_hash, 0x22, 32);
    t.blank_control_decision = 0;
    t.verifier_verdict = 0xFF;
    uint8_t seal[32];
    pchie_seal_decision_tuple(&t, seal);
    check(pchie_tuple_rehashes_to(&t, seal), "decision tuple re-hashes to its sealed value");
    t.decision = 2;
    check(!pchie_tuple_rehashes_to(&t, seal), "a changed decision breaks the seal");

    const pchie_fork_work_item a[3] = {{3, 10}, {1, 20}, {2, 30}}, b[3] = {{2, 30}, {3, 10}, {1, 20}}, c[3] = {{1, 20}, {3, 10}, {2, 30}};
    check(pchie_fold_digest(a, 3) == pchie_fold_digest(b, 3) && pchie_fold_digest(b, 3) == pchie_fold_digest(c, 3),
          "fork-join fold is independent of arrival order");
}
static void test_l4(void) {
    pchie_belief b, b2, loop;
    pchie_belief_init(&b);
    pchie_belief_init(&b2);
    pchie_belief_init(&loop);
    const char *g1[3] = {"UWU", "FVF", "UWU"};
    const pchie_symbol_grid sg1 = grid3(g1);
    const pchie_pose at11 = {1, 1, PCHIE_HEAD_E};
    pchie_belief_observe(&b, &sg1, at11);
    check(pchie_belief_cell(&b, 1, 1) == PCHIE_BCELL_VISITED, "agent cell is Visited");
    check(pchie_belief_cell(&b, 1, 0) == PCHIE_BCELL_WALL && pchie_belief_cell(&b, 1, 2) == PCHIE_BCELL_WALL, "north/south walls observed");
    check(pchie_belief_cell(&b, 0, 1) == PCHIE_BCELL_FLOOR && pchie_belief_cell(&b, 2, 1) == PCHIE_BCELL_FLOOR, "west/east floor observed");
    check(pchie_belief_cell(&b, 0, 0) == PCHIE_BCELL_UNKNOWN, "unknown stays unknown");
    const pchie_action_mask m0 = pchie_belief_mask(&b);
    check(m0.e && m0.w && !m0.n && !m0.s, "mask excludes observed walls, allows floor");
    uint8_t d1[32], d2[32];
    pchie_belief_digest(&b, d1);
    pchie_belief_observe(&b2, &sg1, at11);
    pchie_belief_digest(&b2, d2);
    check(memcmp(d1, d2, 32) == 0, "belief digest is deterministic for a fixed observation sequence");
    pchie_belief_move_result(&b, 1, PCHIE_MOVE_BLOCKED);
    check(pchie_belief_cell(&b, 2, 1) == PCHIE_BCELL_BUMPED, "blocked move marks Bumped");
    check(!pchie_belief_mask(&b).e, "mask then excludes the bumped direction");
    check(b.pose.x == 1 && b.pose.y == 1, "blocked move does not change pose");

    const char *g2[3] = {"UFU", "FVF", "UFU"};
    const pchie_symbol_grid sg2 = grid3(g2);
    const pchie_pose p00 = {0, 0, PCHIE_HEAD_N};
    pchie_belief_observe(&loop, &sg2, p00);
    pchie_belief_move_result(&loop, 0, PCHIE_MOVE_MOVED);
    check(pchie_belief_revisits(&loop, 0, -1) == 1, "first visit count is 1");
    pchie_belief_move_result(&loop, 2, PCHIE_MOVE_MOVED);
    pchie_belief_move_result(&loop, 0, PCHIE_MOVE_MOVED);
    check(pchie_belief_revisits(&loop, 0, -1) >= 2, "revisit counts grow on a loop path");

    const char *text = PCHIE_IM_START_LITERAL " " PCHIE_BOS_LITERAL;
    pchie_untrusted_request req = {text, false, false};
    int32_t *tok = NULL;
    size_t n = 0;
    const char *err = "";
    const bool ok = pchie_rl_tokenize_untrusted(&req, &tok, &n, &err);
    check(ok && n > 0, "untrusted tokenize accepts special-token *strings*");
    bool same = ok && n == strlen(text);
    for (size_t i = 0; same && i < n; ++i) same = (char)tok[i] == text[i];
    check(same, "special-token strings stay plain tokens (parse_special=false)");
    free(tok); /* each call hands back a fresh buffer */
    tok = NULL;
    req.parse_special = true;
    check(!pchie_rl_tokenize_untrusted(&req, &tok, &n, &err), "parse_special=true is refused");
    req.parse_special = false;
    req.add_bos = true;
    check(!pchie_rl_tokenize_untrusted(&req, &tok, &n, &err), "BOS is refused");
    free(tok);

    pchie_crutch_audit audit;
    memset(&audit, 0, sizeof audit);
    check(pchie_crutch_note_world_read(&audit, "get_block"), "world read allowed when audit is off");
    audit.on = true;
    check(!pchie_crutch_note_world_read(&audit, "get_block") && audit.violated,
          "deliberate world read under --rl-vision-only aborts with CRUTCH_VIOLATION");
    check(strstr(audit.msg, "CRUTCH_VIOLATION") != NULL, "message names CRUTCH_VIOLATION");
    pchie_belief_free(&b);
    pchie_belief_free(&b2);
    pchie_belief_free(&loop);
}
static void test_l5(void) {
    pchie_option_registry reg;
    memset(&reg, 0, sizeof reg);
    const pchie_option_spec s1 = pchie_spec_follow_corridor(), s2 = pchie_spec_turn(), s3 = pchie_spec_backout(), s4 = pchie_spec_probe();
    check(pchie_option_add(&reg, &s1) && pchie_option_add(&reg, &s2) && pchie_option_add(&reg, &s3) && pchie_option_add(&reg, &s4),
          "built-in options register in the reserved range");
    pchie_option_spec bad = pchie_spec_probe();
    bad.id = 7;
    check(!pchie_option_add(&reg, &bad) && strstr(reg.err, "reserved") != NULL, "id outside the reserved range is refused at registration");

    pchie_belief b;
    pchie_belief_init(&b);
    const char *g[3] = {"UFU", "WVW", "UFU"};
    const pchie_symbol_grid sg = grid3(g);
    const pchie_pose p = {1, 1, PCHIE_HEAD_N};
    pchie_belief_observe(&b, &sg, p);
    check(s1.can_start(&b), "N-S corridor can start FollowCorridor");
    pchie_option_spec cap = pchie_spec_follow_corridor();
    cap.max_steps = 1;
    const pchie_option_result rcap = pchie_run_option(&cap, &b, NULL, 0);
    check(rcap.ok && rcap.stop == PCHIE_OPT_CAP && rcap.n_committed == 1, "max_steps is honored");
    const int32_t rej[1] = {0};
    const pchie_option_result rrej = pchie_run_option(&s1, &b, rej, 1);
    check(!rrej.ok && rrej.stop == PCHIE_OPT_GATE_REJECT && rrej.n_committed == 0,
          "gate-rejected step fails closed and leaves no partial action committed");
    check(rrej.end.x == rrej.start.x && rrej.end.y == rrej.start.y, "fail-closed leaves pose uncommitted");
    const pchie_option_result a = pchie_run_option(&s2, &b, NULL, 0), c = pchie_run_option(&s2, &b, NULL, 0);
    check(a.ok && a.n_committed == c.n_committed && memcmp(a.committed, c.committed, a.n_committed * sizeof(int32_t)) == 0 && a.stop == c.stop,
          "option boundaries are deterministic on a fixed belief");
    pchie_belief_free(&b);
}
static void test_l6(void) {
    printf("[RL] %s\n", PCHIE_LABEL_FIXTURE_BANNER);
    pchie_belief b, w;
    pchie_belief_init(&b);
    pchie_belief_init(&w);
    const char *g1[3] = {"UFU", "FVF", "UFU"}, *g2[3] = {"UWU", "FVF", "UWU"};
    const pchie_symbol_grid sg1 = grid3(g1), sg2 = grid3(g2);
    const pchie_pose pe = {1, 1, PCHIE_HEAD_E}, pn = {1, 1, PCHIE_HEAD_N};
    pchie_belief_observe(&b, &sg1, pe);
    pchie_rl_proposal loop = {PCHIE_PSRC_MODEL, {1, 3}, 2, 0, ""};
    const pchie_verifier_result vr = pchie_thin_verifier_check(&loop, &b);
    check(vr.v == PCHIE_VERDICT_INCOHERENT && (vr.reason_bits & PCHIE_REASON_IMMEDIATE_LOOP), "verifier flags a 2-cycle loop as Incoherent");
    pchie_belief_observe(&w, &sg2, pn);
    pchie_rl_proposal into_wall = {PCHIE_PSRC_MODEL, {0}, 1, 0, ""};
    const pchie_verifier_result vw = pchie_thin_verifier_check(&into_wall, &w);
    check(vw.v == PCHIE_VERDICT_INCOHERENT && (vw.reason_bits & PCHIE_REASON_INTO_KNOWN_WALL),
          "verifier flags a move into ObservedWall as Incoherent");
    pchie_rl_proposal legal = {PCHIE_PSRC_SYMBOLIC, {1}, 1, 1000, ""};
    const pchie_verifier_result vl = pchie_thin_verifier_check(&legal, &w);
    check(vl.v == PCHIE_VERDICT_COHERENT, "legal step under belief is Coherent");
    const int32_t before = 1000;
    const int32_t rec = pchie_apply_verdict(before, vl, PCHIE_VERIFIER_RECORD);
    const int32_t enf_ok = pchie_apply_verdict(before, vl, PCHIE_VERIFIER_ENFORCE);
    const int32_t enf_bad = pchie_apply_verdict(before, vw, PCHIE_VERIFIER_ENFORCE);
    check(rec == before, "record mode leaves the prior unchanged");
    check(enf_ok == before && !pchie_verdict_raised_prior(before, enf_ok), "coherent enforce does not raise the prior");
    check(enf_bad == 0 && !pchie_verdict_raised_prior(before, enf_bad), "incoherent enforce zeros the prior, never raises");
    pchie_verifier_result bogus = vl;
    bogus.score_q20 = 999999;
    check(pchie_apply_verdict(before, bogus, PCHIE_VERIFIER_ENFORCE) == before, "even a huge verifier score cannot raise the prior");
    const pchie_rl_proposal prop = pchie_stub_symbolic_propose(&w);
    check(prop.src == PCHIE_PSRC_SYMBOLIC, "symbolic-only proposals are tagged");
    check(prop.n_steps > 0, "no candidate appears with a missing source or empty untagged plan");

    char dir[1200];
    const bool have = labels_dir(dir, sizeof dir);
    check(have, "in-repo L6 label fixtures are at reasoning/data/labels/v0");
    static const char *ids[5] = {"L6-v0-001", "L6-v0-002", "L6-v0-003", "L6-v0-004", "L6-v0-005"};
    int stub_ok = 0;
    char path[1400], what[160];
    for (int i = 0; i < 5; ++i) {
        snprintf(path, sizeof path, "%s%s.json", dir, ids[i]);
        pchie_label_load loaded, run;
        memset(&loaded, 0, sizeof loaded);
        memset(&run, 0, sizeof run);
        pchie_load_label_file(path, &loaded);
        snprintf(what, sizeof what, "schema-test load %s", ids[i]);
        check(loaded.ok, what);
        if (!loaded.ok) {
            printf("    err: %s\n", loaded.err);
            pchie_label_free(&loaded.example);
            continue;
        }
        snprintf(what, sizeof what, "%s status is STUB_AWAITING_JD_REVIEW", ids[i]);
        check(strcmp(loaded.example.status, PCHIE_LABEL_STUB) == 0, what);
        snprintf(what, sizeof what, "%s schema l6-label-v0", ids[i]);
        check(strcmp(loaded.example.schema_version, PCHIE_LABEL_SCHEMA_VERSION) == 0, what);
        char h[65] = "";
        pchie_label_hash_hex(&loaded.example, h);
        snprintf(what, sizeof what, "%s label_hash matches canonical SHA-256", ids[i]);
        check(strcmp(loaded.example.label_hash, h) == 0, what);
        pchie_load_label_for_run(path, &run);
        snprintf(what, sizeof what, "%s is refused for runs", ids[i]);
        check(!run.ok && strstr(run.err, "not for any run") != NULL, what);
        ++stub_ok;
        pchie_label_free(&loaded.example);
        pchie_label_free(&run.example);
    }
    check(stub_ok == 5, "all 5 stubs load for schema tests and are refused for runs");
    snprintf(path, sizeof path, "%sL6-v0-004.json", dir);
    pchie_label_load s4;
    memset(&s4, 0, sizeof s4);
    pchie_load_label_file(path, &s4);
    bool has_hidden = false;
    if (s4.ok)
        for (size_t i = 0; i < s4.example.reason_codes.n; ++i)
            if (strcmp(s4.example.reason_codes.v[i], "USES_HIDDEN_INFO") == 0) has_hidden = true;
    check(s4.ok && has_hidden && strcmp(s4.example.coherence_label, "incoherent") == 0,
          "USES_HIDDEN_INFO on the vision-path stub is labeled incoherent");
    pchie_label_free(&s4.example);
    pchie_belief_free(&b);
    pchie_belief_free(&w);
}
int main(void) {
    test_root_init();
    clean_tree();
    test_flags_off_identity();
    test_hash_move_scratch();
    test_l1();
    test_l2();
    test_l3();
    test_l4();
    test_l5();
    test_l6();
    if (g_fail) {
        printf("[RL] %d FAILED\n", g_fail);
        return 1;
    }
    printf("[RL] ALL PASS (contract / flags-off identity). 98/98 official-token regression is DEFERRED.\n");
    return 0;
}
