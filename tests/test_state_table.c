/* Metacognate state table tests (Dec 6, 2026): Gibson's pattern (Zenodo
 * 10.5281/zenodo.24850413) applied to PCHIE. A declarative spec compiles to an exact
 * integer transition table; the compiler states its coverage (which pairs are
 * SENTINEL is enumerated, never silent); the executor fails closed on any pair it
 * cannot answer for; and seated at the metacognate, the table takes proposals from
 * the hemispheres and seals every executed transition in the harness hash chain.
 * The horizon test drives an S3 permutation-group tracking task for 64,000 steps and
 * checks the table's state against a slow reference that composes permutation arrays
 * directly, step by step: zero drift, by construction, proven at horizon. */
#include "pchie_c/metacognate.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[STATE-TABLE] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

/* ---- minimal stub models (this test is about the table, not the loop) ---- */
static bool m_swap(void *self, pchie_err *err) {
    (void)self;
    (void)err;
    return true;
}
static bool m_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    (void)self;
    (void)err;
    return pchie_rec_reading_from_feed(out, feed, "stub");
}
static const char *m_name(const void *self) {
    (void)self;
    return "stub";
}
static const pchie_rec_interp_ops m_iops = {m_swap, m_interpret, NULL, m_name, NULL, NULL};
static bool m_compose(void *self, const char *q, const pchie_rec_reading *l, const pchie_rec_reading *r,
                      pchie_buf *a, pchie_err *err) {
    (void)self;
    (void)l;
    (void)r;
    (void)err;
    return pchie_buf_printf(a, "A=%s", q);
}
static const pchie_metacognate_ops m_rops = {m_compose, m_name, NULL};

static bool make_system(pchie_metacognate_system *sys, pchie_err *err) {
    pchie_rec_interpreter li = {&m_iops, NULL}, ri = {&m_iops, NULL};
    pchie_metacognate rec = {&m_rops, NULL};
    return pchie_metacognate_system_init(sys, li, ri, rec, err);
}

/* ---- the journal, recorded: an observer that keeps every record it is shown ---- */
#define REC_MAX 80
typedef struct {
    pchie_chain_record recs[REC_MAX];
    uint8_t *bufs[REC_MAX];
    size_t n;
} journal_recorder;

static void rec_observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)c;
    journal_recorder *jr = ctx;
    if (!r || jr->n >= REC_MAX) return;
    uint8_t *copy = malloc(r->payload_len ? r->payload_len : 1);
    if (!copy) return;
    memcpy(copy, r->payload, r->payload_len);
    jr->bufs[jr->n] = copy;
    jr->recs[jr->n].kind = r->kind;
    jr->recs[jr->n].payload = copy;
    jr->recs[jr->n].payload_len = r->payload_len;
    ++jr->n;
}
static void rec_free(journal_recorder *jr) {
    for (size_t i = 0; i < jr->n; ++i) free(jr->bufs[i]);
    jr->n = 0;
}
static uint32_t rd_u32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint64_t rd_u64be(const uint8_t *p) { return ((uint64_t)rd_u32be(p) << 32) | rd_u32be(p + 4); }

/* ---- the partial machine shared by the coverage and metacognate tests ----
 * 3 states x 3 symbols, 5 rules: pairs (0,2), (1,1), (1,2), (2,2) are SENTINEL. */
static const pchie_st_rule PARTIAL_RULES[] = {{0, 0, 1}, {0, 1, 2}, {1, 0, 2}, {2, 0, 0}, {2, 1, 1}};
#define PARTIAL_N_RULES (sizeof PARTIAL_RULES / sizeof PARTIAL_RULES[0])

static void test_compiler_validation(void) {
    pchie_err err;
    pchie_state_table t;
    pchie_st_report rep;
    static const pchie_st_rule dup[] = {{0, 0, 1}, {0, 0, 2}};
    check(!pchie_st_build(&t, "dup", 2, 2, 0, dup, 2, &rep, &err),
          "compiler: a pair ruled twice is refused (ambiguous spec)");
    static const pchie_st_rule bad_from[] = {{2, 0, 1}};
    check(!pchie_st_build(&t, "bad", 2, 2, 0, bad_from, 1, &rep, &err), "compiler: a rule from a non-state is refused");
    static const pchie_st_rule bad_sym[] = {{0, 2, 1}};
    check(!pchie_st_build(&t, "bad", 2, 2, 0, bad_sym, 1, &rep, &err), "compiler: a rule on a non-symbol is refused");
    static const pchie_st_rule bad_to[] = {{0, 0, 2}};
    check(!pchie_st_build(&t, "bad", 2, 2, 0, bad_to, 1, &rep, &err), "compiler: a rule to a non-state is refused");
    check(!pchie_st_build(&t, "bad", 2, 2, 2, PARTIAL_RULES, 1, &rep, &err),
          "compiler: an initial state outside the machine is refused");
    check(!pchie_st_build(&t, "bad", 0, 2, 0, NULL, 0, &rep, &err), "compiler: a zero-state machine is refused");
    check(!pchie_st_build(&t, "bad", 2, 2, 0, NULL, 1, &rep, &err), "compiler: counted-but-absent rules are refused");
    check(pchie_st_build(&t, "ok", 2, 2, 0, PARTIAL_RULES, 1, NULL, &err),
          "compiler: a build without a report still compiles");
    pchie_st_free(&t);
}

static void test_coverage_is_stated(void) {
    pchie_err err;
    pchie_state_table t;
    pchie_st_report rep;
    check(pchie_st_build(&t, "partial", 3, 3, 0, PARTIAL_RULES, PARTIAL_N_RULES, &rep, &err),
          "coverage: the partial machine compiles");
    check(rep.total_pairs == 9 && rep.covered_pairs == 5 && rep.sentinel_pairs == 4,
          "coverage: the report states 9 total, 5 covered, 4 sentinel");
    pchie_st_pair pairs[4];
    const uint32_t n = pchie_st_sentinel_pairs(&t, pairs, 4);
    static const pchie_st_pair want[4] = {{0, 2}, {1, 1}, {1, 2}, {2, 2}};
    check(n == 4 && memcmp(pairs, want, sizeof want) == 0,
          "coverage: the sentinel pairs are enumerated exactly, in order");
    pchie_st_pair two[2];
    check(pchie_st_sentinel_pairs(&t, two, 2) == 4 && two[0].state == 0 && two[1].state == 1,
          "coverage: a short buffer still learns the full sentinel count");
    check(pchie_st_peek(&t, 0, 0) == 1 && pchie_st_peek(&t, 2, 1) == 1, "coverage: covered pairs peek their targets");
    check(pchie_st_peek(&t, 1, 1) == PCHIE_ST_SENTINEL && pchie_st_peek(&t, 9, 0) == PCHIE_ST_SENTINEL,
          "coverage: sentinel and out-of-range pairs peek SENTINEL");
    pchie_st_free(&t);
}

static void test_standalone_fail_closed(void) {
    pchie_err err;
    pchie_state_table t;
    check(pchie_st_build(&t, "partial", 3, 3, 0, PARTIAL_RULES, PARTIAL_N_RULES, NULL, &err),
          "fail-closed: the partial machine compiles");
    uint32_t from = 99, to = 99;
    check(pchie_st_step(&t, 0, &from, &to, &err) && from == 0 && to == 1 && pchie_st_state(&t) == 1 &&
              pchie_st_steps(&t) == 1,
          "fail-closed: a covered symbol steps 0 -> 1");
    check(!pchie_st_step(&t, 1, &from, &to, &err), "fail-closed: a SENTINEL pair (1,1) is refused");
    check(pchie_st_state(&t) == 1 && pchie_st_steps(&t) == 1,
          "fail-closed: the refusal leaves state and step count untouched");
    check(!pchie_st_step(&t, 7, &from, &to, &err) && pchie_st_state(&t) == 1 && pchie_st_steps(&t) == 1,
          "fail-closed: an out-of-range symbol is refused the same way");
    check(pchie_st_step(&t, 0, &from, &to, &err) && to == 2, "fail-closed: the machine still steps after refusals");
    pchie_st_reset(&t);
    check(pchie_st_state(&t) == 0 && pchie_st_steps(&t) == 0, "fail-closed: reset returns to the initial state");
    uint8_t d1[32], d2[32];
    pchie_st_digest(&t, d1);
    pchie_state_table t2;
    check(pchie_st_build(&t2, "partial", 3, 3, 0, PARTIAL_RULES, PARTIAL_N_RULES, NULL, &err),
          "digest: the same spec compiles again");
    pchie_st_digest(&t2, d2);
    check(memcmp(d1, d2, 32) == 0, "digest: the same machine has the same identity");
    pchie_st_free(&t);
    pchie_st_free(&t2);
}

/* ---- S3: the permutation group on three elements, as a tracking task ----
 * States are the six permutations (lexicographic); symbols are two generators.
 * The table is compiled from the group law; the reference below composes the
 * permutation ARRAYS directly and never touches an index or the table. */
static const uint8_t S3_PERMS[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
static const uint8_t S3_GEN[2][3] = {{1, 0, 2}, {1, 2, 0}}; /* swap(0,1); cycle(0->1->2) */

static int s3_index_of(const uint8_t p[3]) {
    for (int i = 0; i < 6; ++i)
        if (memcmp(S3_PERMS[i], p, 3) == 0) return i;
    return -1;
}
static bool build_s3(pchie_state_table *t, pchie_st_report *rep, pchie_err *err) {
    pchie_st_rule rules[12];
    size_t n = 0;
    for (int s = 0; s < 6; ++s)
        for (int g = 0; g < 2; ++g) {
            uint8_t q[3];
            for (int i = 0; i < 3; ++i) q[i] = S3_PERMS[s][S3_GEN[g][i]];
            const int to = s3_index_of(q);
            if (to < 0) return false;
            rules[n].from = (uint32_t)s;
            rules[n].symbol = (uint32_t)g;
            rules[n].to = (uint32_t)to;
            ++n;
        }
    return pchie_st_build(t, "s3-tracker", 6, 2, 0, rules, n, rep, err);
}

static void test_group_table_compiles_total(void) {
    pchie_err err;
    pchie_state_table t;
    pchie_st_report rep;
    check(build_s3(&t, &rep, &err), "S3: the group table compiles from its Cayley spec");
    check(rep.total_pairs == 12 && rep.covered_pairs == 12 && rep.sentinel_pairs == 0,
          "S3: a group table is total (12 of 12 covered, no sentinel pairs)");
    check(pchie_st_sentinel_pairs(&t, NULL, 0) == 0, "S3: the sentinel enumeration is empty");
    pchie_st_free(&t);
}

static void test_metacognate_sealing(void) {
    pchie_err err;
    pchie_metacognate_system sys;
    check(make_system(&sys, &err), "sealing: system builds");
    journal_recorder jr;
    memset(&jr, 0, sizeof jr);
    sys.journal.observer = rec_observe;
    sys.journal.observer_ctx = &jr;

    pchie_state_table t;
    check(pchie_st_build(&t, "partial", 3, 3, 0, PARTIAL_RULES, PARTIAL_N_RULES, NULL, &err),
          "sealing: the partial machine compiles");
    check(pchie_metacognate_system_attach_state_table(&sys, &t, &err), "sealing: the table attaches at the metacognate");
    check(pchie_metacognate_system_state_table(&sys) == &t, "sealing: the attached table is the system's table");
    check(jr.n == 1 && jr.recs[0].kind == PCHIE_REC_CUSTOM && jr.recs[0].payload[0] == PCHIE_META_EV_STATE_TABLE,
          "sealing: attaching seals one STATE_TABLE record");
    /* The identity record's fields: lp(name) | states | symbols | initial | sentinels | digest. */
    const uint8_t *p = jr.recs[0].payload + 1;
    const uint32_t name_len = rd_u32be(p);
    p += 4;
    const bool name_ok = name_len == 7 && memcmp(p, "partial", 7) == 0;
    p += name_len;
    uint8_t want_digest[32];
    pchie_st_digest(&t, want_digest);
    check(name_ok && rd_u32be(p) == 3 && rd_u32be(p + 4) == 3 && rd_u32be(p + 8) == 0 && rd_u32be(p + 12) == 4 &&
              memcmp(p + 16, want_digest, 32) == 0,
          "sealing: the record states the machine's name, shape, sentinel count, digest");

    /* A short walk, proposed from alternating sides: 0 -0-> 1 -0-> 2 -1-> 1 -0-> 2. */
    static const struct {
        int side;
        uint32_t sym, from, to;
    } walk[4] = {{PCHIE_IV_LEFT, 0, 0, 1}, {PCHIE_IV_RIGHT, 0, 1, 2}, {PCHIE_IV_LEFT, 1, 2, 1}, {PCHIE_IV_RIGHT, 0, 1, 2}};
    bool walk_ok = true;
    for (int i = 0; i < 4; ++i) {
        uint32_t to = 99;
        if (!pchie_metacognate_system_state_propose(&sys, walk[i].side, walk[i].sym, &to, &err) || to != walk[i].to)
            walk_ok = false;
    }
    check(walk_ok && pchie_st_state(&t) == 2 && pchie_st_steps(&t) == 4,
          "sealing: the proposed walk executes, state and steps track it");
    bool records_ok = jr.n == 5;
    for (int i = 0; i < 4 && records_ok; ++i) {
        const uint8_t *q = jr.recs[1 + i].payload;
        records_ok = jr.recs[1 + i].kind == PCHIE_REC_CUSTOM && q[0] == PCHIE_META_EV_STATE_TRANSITION &&
                     q[1] == (uint8_t)walk[i].side && rd_u32be(q + 2) == walk[i].sym &&
                     rd_u32be(q + 6) == walk[i].from && rd_u32be(q + 10) == walk[i].to &&
                     rd_u64be(q + 14) == (uint64_t)(i + 1);
    }
    check(records_ok, "sealing: transitions are journaled in order, chained from/to, step ordinals 1..4");

    /* The recorded journal replays to the system's own head; a flipped byte breaks it. */
    uint8_t head[32];
    pchie_metacognate_system_journal_head(&sys, head);
    pchie_hash_chain scratch;
    pchie_chain_init_sha256(&scratch);
    check(pchie_chain_verify(&scratch, jr.recs, jr.n, head, 32).ok,
          "sealing: the recorded journal verifies against the chain head");
    jr.bufs[2][3] ^= 0x01;
    check(!pchie_chain_verify(&scratch, jr.recs, jr.n, head, 32).ok,
          "sealing: a tampered transition record fails verification");
    jr.bufs[2][3] ^= 0x01;
    pchie_chain_destroy(&scratch);
    rec_free(&jr);
    pchie_st_free(&t);
    pchie_metacognate_system_destroy(&sys);
}

static void test_metacognate_fail_closed(void) {
    pchie_err err;
    pchie_metacognate_system bare;
    check(make_system(&bare, &err), "fail-closed(rec): a bare system builds");
    uint32_t to = 0;
    check(!pchie_metacognate_system_state_propose(&bare, PCHIE_IV_LEFT, 0, &to, &err),
          "fail-closed(rec): a proposal with no table attached is refused");
    pchie_metacognate_system_destroy(&bare);

    pchie_metacognate_system sys;
    check(make_system(&sys, &err), "fail-closed(rec): system builds");
    pchie_state_table t;
    check(pchie_st_build(&t, "partial", 3, 3, 0, PARTIAL_RULES, PARTIAL_N_RULES, NULL, &err),
          "fail-closed(rec): the partial machine compiles");
    check(pchie_metacognate_system_attach_state_table(&sys, &t, &err), "fail-closed(rec): the table attaches");
    check(pchie_metacognate_system_state_propose(&sys, PCHIE_IV_LEFT, 0, &to, &err) && to == 1,
          "fail-closed(rec): a covered proposal executes (0 -> 1)");
    const size_t j = pchie_metacognate_system_journal_length(&sys);
    /* From state 1, symbol 1 is a SENTINEL pair: the proposal must fail closed under
     * clean-refusal semantics: error returned, state unmoved, journal untouched. */
    check(!pchie_metacognate_system_state_propose(&sys, PCHIE_IV_RIGHT, 1, &to, &err),
          "fail-closed(rec): a SENTINEL proposal is refused (clean refusal)");
    check(pchie_st_state(&t) == 1 && pchie_st_steps(&t) == 1 && pchie_metacognate_system_journal_length(&sys) == j,
          "fail-closed(rec): state, steps, and journal are exactly as they were");
    check(!pchie_metacognate_system_state_propose(&sys, PCHIE_IV_LEFT, 42, &to, &err) &&
              pchie_metacognate_system_journal_length(&sys) == j,
          "fail-closed(rec): an out-of-range symbol is refused the same way");
    check(!pchie_metacognate_system_state_propose(&sys, 2, 0, &to, &err) && pchie_metacognate_system_journal_length(&sys) == j,
          "fail-closed(rec): a bad side is refused the same way");
    check(pchie_metacognate_system_state_propose(&sys, PCHIE_IV_LEFT, 0, &to, &err) && to == 2,
          "fail-closed(rec): the machine still executes after refusals");
    check(pchie_metacognate_system_attach_state_table(&sys, NULL, &err) &&
              !pchie_metacognate_system_state_propose(&sys, PCHIE_IV_LEFT, 0, &to, &err),
          "fail-closed(rec): after detach, proposals are refused again");
    pchie_st_free(&t);
    pchie_metacognate_system_destroy(&sys);
}

static void test_horizon_exactness(void) {
    enum { STEPS = 64000 };
    pchie_err err;
    uint8_t *symbols = malloc(STEPS);
    check(symbols != NULL, "horizon: symbol stream allocated");
    if (!symbols) return;
    uint64_t x = UINT64_C(0x9E3779B97F4A7C15);
    for (int i = 0; i < STEPS; ++i) {
        x = x * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
        symbols[i] = (uint8_t)((x >> 33) & 1u);
    }

    pchie_metacognate_system sys;
    check(make_system(&sys, &err), "horizon: system builds");
    pchie_state_table t;
    check(build_s3(&t, NULL, &err), "horizon: the S3 table compiles");
    check(pchie_metacognate_system_attach_state_table(&sys, &t, &err), "horizon: the table attaches");
    const size_t j0 = pchie_metacognate_system_journal_length(&sys);

    /* Drive the table through the metacognate, and the reference beside it: the
     * reference holds a permutation array and composes it with the generator array
     * at every step, the slow way, never consulting an index or the table. */
    uint8_t ref[3] = {0, 1, 2};
    bool ok = true;
    bool mid_ok = true;
    for (int i = 0; i < STEPS; ++i) {
        const int side = (i & 1) ? PCHIE_IV_RIGHT : PCHIE_IV_LEFT;
        if (!pchie_metacognate_system_state_propose(&sys, side, symbols[i], NULL, &err)) {
            ok = false;
            break;
        }
        uint8_t next[3];
        for (int k = 0; k < 3; ++k) next[k] = ref[S3_GEN[symbols[i]][k]];
        memcpy(ref, next, 3);
        if (i + 1 == 4096 || i + 1 == 32768)
            if (memcmp(S3_PERMS[pchie_st_state(&t)], ref, 3) != 0) mid_ok = false;
    }
    check(ok, "horizon: 64,000 proposals executed through the metacognate");
    check(mid_ok, "horizon: table state equals the reference at steps 4096 and 32768");
    check(memcmp(S3_PERMS[pchie_st_state(&t)], ref, 3) == 0,
          "horizon: after 64,000 steps the table state IS the reference composition (zero drift)");
    check(pchie_st_steps(&t) == (uint64_t)STEPS, "horizon: the step count is exactly 64,000");
    check(pchie_metacognate_system_journal_length(&sys) == j0 + (size_t)STEPS,
          "horizon: every one of the 64,000 transitions is sealed in the journal");
    free(symbols);
    pchie_st_free(&t);
    pchie_metacognate_system_destroy(&sys);

    /* Determinism: a second system driven the same way for 300 steps seals the same
     * head (the reference scenario's replay guarantee, at table scale). */
    pchie_metacognate_system a, b;
    pchie_state_table ta, tb;
    bool built = make_system(&a, &err) && make_system(&b, &err) && build_s3(&ta, NULL, &err) &&
                 build_s3(&tb, NULL, &err) && pchie_metacognate_system_attach_state_table(&a, &ta, &err) &&
                 pchie_metacognate_system_attach_state_table(&b, &tb, &err);
    check(built, "horizon: twin systems build for the determinism check");
    if (built) {
        uint64_t y = UINT64_C(0xD1B54A32D192ED03);
        bool both = true;
        for (int i = 0; i < 300; ++i) {
            y = y * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
            const uint32_t sym = (uint32_t)((y >> 33) & 1u);
            const int side = (i & 1) ? PCHIE_IV_RIGHT : PCHIE_IV_LEFT;
            both = pchie_metacognate_system_state_propose(&a, side, sym, NULL, &err) &&
                   pchie_metacognate_system_state_propose(&b, side, sym, NULL, &err) && both;
        }
        uint8_t ha[32], hb[32];
        pchie_metacognate_system_journal_head(&a, ha);
        pchie_metacognate_system_journal_head(&b, hb);
        check(both && memcmp(ha, hb, 32) == 0, "horizon: identical drives seal identical journal heads");
    }
    pchie_st_free(&ta);
    pchie_st_free(&tb);
    pchie_metacognate_system_destroy(&a);
    pchie_metacognate_system_destroy(&b);
}

int main(void) {
    test_compiler_validation();
    test_coverage_is_stated();
    test_standalone_fail_closed();
    test_group_table_compiles_total();
    test_metacognate_sealing();
    test_metacognate_fail_closed();
    test_horizon_exactness();
    printf("[STATE-TABLE] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
