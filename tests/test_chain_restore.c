/* Bolt PCHIE (C port) - C1 transactional chain restore suite (T1-ATOMIC).
 *
 * Pins the property Gizmo's five-step transaction sequence requires of the stepback rollback:
 * validate and prepare, stage, verify, publish on success, and on any failure preserve the
 * original state exactly. Before C1 the sequence was: publish the branch, restore the chain
 * head, then re-root; a failed re-root left the branch published and the chain detached.
 *
 * Cases:
 *   1  ratchet happy path: the post-rollback head equals an independently recomputed
 *      restore-then-re-root on a scratch chain, and both chains seal identical continuations.
 *   2  prepare rejects a bad snapshot head (0 and 33 bytes) and leaves the live chain untouched
 *      and appendable; a valid prepare stages without touching the live chain; dispose is a
 *      no-op on the live chain; commit publishes and fires the restore notification once.
 *   3  SHA-256 chain: prepare and commit restore the head with no length change (no re-root).
 *   4  stepback rollback with an induced re-root failure: returns false with the live branch,
 *      the chain head and length, and appendability all exactly as they were (the regression
 *      case). The failure is induced white-box (the public constructors refuse an empty epoch
 *      run id, so the state cannot arise through them); the property under test is failure
 *      atomicity given a failing re-root, not the likelihood of one.
 *   5  joined checkpoint step-back still succeeds on the happy path is covered by the existing
 *      core suites that drive PchStack; this suite stays at the dualpool and chain level,
 *      where the transaction lives.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/pch_stack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

static void make_ratchet(pchie_hash_chain *c, const char *run_id) {
    pchie_ratchet_genesis g;
    pchie_ratchet_genesis_init(&g);
    for (int i = 0; i < 32; ++i) g.weights_sha256[i] = (uint8_t)(0xA0 + i);
    g.weights_len = 32;
    g.run_id = run_id;
    g.harness_version = "c1-chain-restore-test";
    const char *err = NULL;
    if (!pchie_chain_init_ratchet(c, &g, &err)) {
        printf("ratchet init failed: %s\n", err ? err : "?");
        exit(2);
    }
}
static void append_rec(pchie_hash_chain *c, const char *payload) {
    pchie_chain_record r = {PCHIE_REC_CUSTOM, (const uint8_t *)payload, strlen(payload)};
    const char *err = NULL;
    if (!pchie_chain_append(c, &r, &err)) {
        printf("append failed: %s\n", err ? err : "?");
        exit(2);
    }
}
static void head_of(const pchie_hash_chain *c, uint8_t out[32]) { (void)pchie_chain_head(c, out); }

/* ---- dualpool fixture, same shape as the T1 ownership suite ---- */
typedef struct {
    pchie_g4_model m;
    pchie_g4_branch a, out;
    pchie_dualpool_store d;
    pchie_kv_pool *s, *g;
    pchie_err e;
} fixture;
static void fx_init(fixture *f) {
    memset(f, 0, sizeof *f);
    f->a = pchie_g4_new_branch();
    f->out = pchie_g4_new_branch();
    f->s = &f->m.pool_swa;
    f->g = &f->m.pool_glob;
    if (!pchie_kv_pool_init(f->s, 1, 1, 1, 8) || !pchie_kv_pool_init(f->g, 1, 1, 1, 8)) {
        printf("fixture pool init failed\n");
        exit(2);
    }
    for (int t = 0; t < 32; ++t) {
        if (!pchie_kv_k_write(f->s, &f->a.swa, 0, (uint32_t)t) || !pchie_kv_k_write(f->g, &f->a.glob, 0, (uint32_t)t)) {
            printf("fixture write failed at %d\n", t);
            exit(2);
        }
    }
    f->a.n_past = 32;
    pchie_dualpool_init(&f->d, f->s, f->g);
    if (!pchie_g4_fork(&f->m, &f->a, &f->out, &f->e)) {
        printf("fixture fork failed\n");
        exit(2);
    }
}
static void fx_free(fixture *f) {
    pchie_g4_release(&f->m, &f->out, &f->e);
    pchie_dualpool_free(&f->d);
    pchie_g4_release(&f->m, &f->a, &f->e);
    const uint32_t rs = pchie_kv_live_pages(f->s), rg = pchie_kv_live_pages(f->g);
    check(rs == 0 && rg == 0, "fixture residual 0/0");
    pchie_kv_pool_free(f->s);
    pchie_kv_pool_free(f->g);
}
static uint64_t table_sum(const pchie_kv_pool *p, const pchie_kv_table *t) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < t->n; ++i)
        if (t->pages[i] >= 0) h = h * 1099511628211ULL ^ pchie_kv_page_checksum(p, t->pages[i]);
    return h;
}

static int g_observer_calls = 0;
static void counting_observer(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)ctx;
    (void)c;
    if (r == NULL) ++g_observer_calls; /* NULL record: a restore notification */
}

static void case1(void) {
    printf("CASE 1 ratchet stepback rollback, independently recomputed\n");
    fixture f;
    fx_init(&f);
    pchie_hash_chain chain;
    make_ratchet(&chain, "c1-atomic-happy");
    append_rec(&chain, "one");
    append_rec(&chain, "two");
    uint8_t snap_head[32];
    head_of(&chain, snap_head);
    check(pchie_dualpool_stepback_snapshot(&f.d, 7, &f.a, &chain), "snapshot at chain length 2");
    append_rec(&chain, "three");
    append_rec(&chain, "four");
    append_rec(&chain, "five");
    check(pchie_chain_length(&chain) == 5, "chain advanced to length 5");
    check(pchie_dualpool_stepback_rollback(&f.d, 7, &f.out, &chain), "rollback succeeds");
    check(pchie_chain_length(&chain) == 3, "chain length is snapshot 2 + 1 re-root");
    check(!chain.detached, "chain is not detached after rollback");
    /* Independent recomputation on a scratch chain. */
    pchie_hash_chain want;
    make_ratchet(&want, "c1-atomic-happy");
    pchie_chain_restore_head(&want, snap_head, 32, 2);
    const uint64_t where[2] = {7, 2};
    check(pchie_reroot_if_ratcheted(&want, "fork", "dualpool.rollback", where, 2), "scratch re-root succeeds");
    uint8_t got_h[32], want_h[32];
    head_of(&chain, got_h);
    head_of(&want, want_h);
    check(memcmp(got_h, want_h, 32) == 0, "post-rollback head matches the independent recomputation");
    append_rec(&chain, "six");
    append_rec(&want, "six");
    head_of(&chain, got_h);
    head_of(&want, want_h);
    check(memcmp(got_h, want_h, 32) == 0 && pchie_chain_length(&chain) == pchie_chain_length(&want),
          "both chains seal an identical continuation");
    check(f.out.n_past == 32, "rolled-back branch carries the snapshot position");
    pchie_chain_destroy(&chain);
    pchie_chain_destroy(&want);
    fx_free(&f);
}

static void case2(void) {
    printf("CASE 2 prepare validation, staging isolation, commit notification\n");
    pchie_hash_chain chain;
    make_ratchet(&chain, "c1-atomic-prepare");
    append_rec(&chain, "alpha");
    append_rec(&chain, "beta");
    uint8_t head_before[32];
    head_of(&chain, head_before);
    const size_t len_before = pchie_chain_length(&chain);
    uint8_t snap[32];
    memset(snap, 0x5A, sizeof snap);
    pchie_chain_restore_prep prep;
    const char *err = NULL;
    const uint64_t where[2] = {3, 1};
    check(!pchie_chain_prepare_restore(&prep, &chain, snap, 33, 1, "fork", "dualpool.rollback", where, 2, &err),
          "prepare rejects a 33-byte head");
    check(!pchie_chain_prepare_restore(&prep, &chain, snap, 0, 1, "fork", "dualpool.rollback", where, 2, &err),
          "prepare rejects an empty head");
    uint8_t head_now[32];
    head_of(&chain, head_now);
    check(memcmp(head_now, head_before, 32) == 0 && pchie_chain_length(&chain) == len_before && !chain.detached,
          "failed prepares leave the live chain untouched");
    check(pchie_chain_prepare_restore(&prep, &chain, snap, 32, 1, "fork", "dualpool.rollback", where, 2, &err),
          "a valid prepare succeeds");
    check(prep.valid && prep.length == 2 && !prep.detached, "staged state verified: length 2, not detached");
    head_of(&chain, head_now);
    check(memcmp(head_now, head_before, 32) == 0 && pchie_chain_length(&chain) == len_before,
          "staging alone does not move the live chain");
    pchie_chain_restore_prep_dispose(&prep);
    head_of(&chain, head_now);
    check(memcmp(head_now, head_before, 32) == 0 && pchie_chain_length(&chain) == len_before,
          "dispose leaves the live chain untouched");
    /* Commit publishes and notifies exactly once. */
    g_observer_calls = 0;
    chain.observer = counting_observer;
    check(pchie_chain_prepare_restore(&prep, &chain, snap, 32, 1, "fork", "dualpool.rollback", where, 2, &err),
          "prepare again for commit");
    uint8_t staged_head[32];
    memcpy(staged_head, prep.head, 32);
    pchie_chain_commit_restore(&chain, &prep);
    check(g_observer_calls == 1, "commit fires the restore notification exactly once");
    check(pchie_chain_length(&chain) == 2 && !chain.detached, "committed chain: length 2, appendable");
    uint8_t committed[32];
    head_of(&chain, committed);
    check(memcmp(committed, staged_head, 32) == 0, "committed head is the staged head");
    check(memcmp(committed, head_before, 32) != 0, "committed head is not the pre-restore head");
    append_rec(&chain, "gamma");
    check(pchie_chain_length(&chain) == 3, "committed chain accepts appends");
    pchie_chain_destroy(&chain);
}

static void case3(void) {
    printf("CASE 3 SHA-256 chain prepare and commit (no re-root)\n");
    pchie_hash_chain chain;
    pchie_chain_init_sha256(&chain);
    append_rec(&chain, "x");
    append_rec(&chain, "y");
    append_rec(&chain, "z");
    uint8_t snap[32];
    memset(snap, 0x11, sizeof snap);
    pchie_chain_restore_prep prep;
    const char *err = NULL;
    check(pchie_chain_prepare_restore(&prep, &chain, snap, 32, 7, "fork", "dualpool.rollback", NULL, 0, &err),
          "prepare succeeds for a SHA-256 chain");
    check(prep.valid && prep.length == 7, "staged length is the snapshot length (no re-root increment)");
    pchie_chain_commit_restore(&chain, &prep);
    uint8_t h[32];
    head_of(&chain, h);
    check(memcmp(h, snap, 32) == 0 && pchie_chain_length(&chain) == 7, "commit restores head and length");
    append_rec(&chain, "w");
    check(pchie_chain_length(&chain) == 8, "restored SHA-256 chain accepts appends");
    pchie_chain_destroy(&chain);
}

static void case4(void) {
    printf("CASE 4 stepback rollback with an induced re-root failure preserves everything\n");
    fixture f;
    fx_init(&f);
    pchie_hash_chain chain;
    make_ratchet(&chain, "c1-atomic-failure");
    append_rec(&chain, "one");
    append_rec(&chain, "two");
    check(pchie_dualpool_stepback_snapshot(&f.d, 9, &f.a, &chain), "snapshot at chain length 2");
    append_rec(&chain, "three");
    append_rec(&chain, "four");
    const uint64_t out_swa = table_sum(f.s, &f.out.swa), out_glob = table_sum(f.g, &f.out.glob);
    const uint32_t out_past = f.out.n_past;
    uint8_t head_before[32];
    head_of(&chain, head_before);
    /* Induce the re-root failure white-box: the epoch run id is a public field, and emptying it
     * makes pchie_chain_reroot refuse. The public constructors refuse this state (genesis
     * validation), so it cannot be reached through them; the property under test is what the
     * rollback does WHEN a re-root fails. */
    chain.epoch_run_id[0] = '\0';
    check(!pchie_dualpool_stepback_rollback(&f.d, 9, &f.out, &chain), "rollback reports the failure");
    check(f.out.n_past == out_past && table_sum(f.s, &f.out.swa) == out_swa && table_sum(f.g, &f.out.glob) == out_glob,
          "live branch is exactly as it was");
    uint8_t head_now[32];
    head_of(&chain, head_now);
    check(memcmp(head_now, head_before, 32) == 0 && pchie_chain_length(&chain) == 4,
          "chain head and length are exactly as they were");
    check(!chain.detached, "chain is NOT left detached (the pre-C1 failure state)");
    check(pchie_dualpool_valid_count(&f.d) == 1, "the snapshot survives the failed rollback");
    /* Restore the run id: the same rollback now succeeds, proving nothing was stranded. */
    memcpy(chain.epoch_run_id, "c1-atomic-failure", sizeof "c1-atomic-failure");
    check(pchie_dualpool_stepback_rollback(&f.d, 9, &f.out, &chain), "rollback succeeds once the re-root can run");
    check(pchie_chain_length(&chain) == 3 && !chain.detached, "chain at snapshot length + 1, appendable");
    append_rec(&chain, "five");
    pchie_chain_destroy(&chain);
    fx_free(&f);
}

int main(void) {
    case1();
    case2();
    case3();
    case4();
    printf("CHAIN-RESTORE: %s (%d failed)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
