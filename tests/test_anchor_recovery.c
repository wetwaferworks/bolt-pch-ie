/* Bolt PCHIE (C port) - C1 transactional anchor recovery suite (amendment C1-A01).
 *
 * Before C1, an emit interrupted mid-signing left stale claim files behind and wedged the log
 * permanently; the only recovery was deleting lock files by hand (P2-ANCHOR-STALELOCK). This
 * suite builds real anchor logs with the library, then fault-injects the interruption windows
 * with forked children that die holding locks and half-finished work:
 *   1  child dies holding anchors.lock after appending a record: INTERRUPTED (stale lock plus
 *      an appended-but-unacknowledged record); recovery completes it and the covering STH
 *      verifies; a later emit succeeds.
 *   2  child dies inside signing after reserving a leaf (advanced key saved, no signature):
 *      the leaf is burned, never reused; recovery completes; the next STH uses a later leaf;
 *      no leaf index is ever used twice across all persisted STHs.
 *   3  a torn final record (partial append, no newline) is truncated by recovery; the log
 *      ends exactly at the last acknowledged record.
 *   4  a corrupted signing key is INCONSISTENT and recovery refuses.
 *   5  a rolled-back signing key (next_q at or below a leaf a persisted STH already used) is
 *      INCONSISTENT with Q_REUSE_RISK and recovery refuses: the critical next_q case. No code
 *      path advances next_q past a suspected reuse.
 *   6  a lock held by a live process is ACTIVE and recovery refuses; after release the log is
 *      COMPLETED.
 *   7  an unstamped (pre-C1) lock is treated as held: recovery refuses by default and only
 *      reclaims it under the explicit operator option.
 *   8  a corrupted mid-log record is INCONSISTENT and recovery refuses.
 *
 * C1-R04 (Gizmo's C1 review) adds the interruption boundary battery, cases 9 to 16:
 *   9  death BEFORE signing-index reservation (key lock held, key untouched);
 *  10  death DURING key persistence (an orphaned durable-write temp file beside the key);
 *  11  death AFTER signature generation but BEFORE publication (a signature exists in a
 *      scratch file, no STH was ever persisted; the reserved leaf is burned, never reused);
 *  12  death AFTER publication but BEFORE acknowledgment (the STH is on disk and covers the
 *      record; recovery must not issue a duplicate);
 *  13  two recovery processes racing the same interrupted log;
 *  14  recovery racing a live emitter (refused while the emitter holds its claim);
 *  15  a lock swapped in after classification (a live lock where a stale one stood) is
 *      never reclaimed;
 *  16  quarantine hygiene: a successful reclaim leaves no .reclaim-* files behind.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <dirent.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int g_fail = 0;
static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

static void pathf(char *out, size_t cap, const char *dir, const char *rel) { snprintf(out, cap, "%s/%s", dir, rel); }

static void make_log(const char *dir) {
    const char *err = NULL;
    if (!pchie_anchor_mkdir_p(dir)) exit(2);
    char p[1024];
    pathf(p, sizeof p, dir, "sth");
    if (!pchie_anchor_mkdir_p(p)) exit(2);
    pathf(p, sizeof p, dir, "log_id.txt");
    if (!pchie_anchor_spit(p, "c1-recovery-test\n", &err)) exit(2);
    pathf(p, sizeof p, dir, "keys");
    if (!pchie_anchor_keygen(p, "pchie.anchor.logkey.v1", &err)) {
        printf("keygen failed: %s\n", err ? err : "?");
        exit(2);
    }
    pathf(p, sizeof p, dir, "anchors.log");
    if (!pchie_anchor_spit(p, "", &err)) exit(2);
}

/* One emit, library-level: append the canonical record, then the STH at the new size. */
static void emit_record(const char *dir, const char *run_id, int sth) {
    const char *err = NULL;
    pchie_anchor_log lg;
    if (!pchie_anchor_log_load(&lg, dir, &err)) exit(2);
    pchie_anchor_record a;
    pchie_anchor_record_init(&a);
    a.run_id = strdup(run_id);
    a.label = strdup("Scratch");
    a.weights_sha256 = strdup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    a.chain_head_sha256 = strdup("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    a.chain_length = 3;
    if (lg.n) {
        pchie_anchor_record prev;
        pchie_anchor_record_init(&prev);
        if (!pchie_anchor_record_parse(lg.recs[lg.n - 1], &prev, &err)) exit(2);
        uint8_t h[32];
        pchie_anchor_record_hash(&prev, h);
        char hx[65];
        pchie_hex(h, 32, hx);
        a.prev_anchor_sha256 = strdup(hx);
        pchie_anchor_record_free(&prev);
    } else {
        a.prev_anchor_sha256 = strdup("0000000000000000000000000000000000000000000000000000000000000000");
    }
    a.emitted_utc = strdup("2026-12-22T00:00:00Z");
    pchie_buf can;
    pchie_buf_init(&can);
    (void)pchie_anchor_canonical(&a, &can);
    (void)pchie_buf_printf(&can, "\n");
    char lp[1024];
    pathf(lp, sizeof lp, dir, "anchors.log");
    if (!pchie_anchor_durable_append(lp, (const char *)can.data, can.len, &err)) exit(2);
    pchie_buf_free(&can);
    pchie_anchor_record_free(&a);
    pchie_anchor_log_free(&lg);
    if (sth) {
        if (!pchie_anchor_log_load(&lg, dir, &err)) exit(2);
        pchie_sth s;
        if (!pchie_anchor_make_sth(&lg, lg.n, &s, &err)) {
            printf("make_sth failed: %s\n", err ? err : "?");
            exit(2);
        }
        pchie_sth_free(&s);
        pchie_anchor_log_free(&lg);
    }
}

static void fresh_dir(char *dir, size_t cap) {
    snprintf(dir, cap, "/tmp/pchie-c1-anchor-XXXXXX");
    if (!mkdtemp(dir)) {
        printf("mkdtemp failed\n");
        exit(2);
    }
    make_log(dir);
}
static pchie_anchor_report inspect(const char *dir) {
    pchie_anchor_report rep;
    const char *err = NULL;
    (void)pchie_anchor_inspect(dir, &rep, &err);
    return rep;
}
static uint32_t key_next_q(const char *dir) {
    char kp[1024];
    pathf(kp, sizeof kp, dir, "keys/signing.key");
    pchie_hbs_key k;
    const char *err = NULL;
    if (!pchie_anchor_load_key(kp, &k, &err)) return 0xFFFFFFFFu;
    const uint32_t q = k.next_q;
    pchie_hbs_key_free(&k);
    return q;
}

#if !defined(_WIN32)
static void case1(void) {
    printf("CASE 1 child dies holding anchors.lock with an unacknowledged record\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char lp[1024];
        pathf(lp, sizeof lp, dir, "anchors.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) _exit(3);
        emit_record(dir, "run-2", 0); /* appended, never signed over */
        _exit(0);                     /* die holding the lock */
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INTERRUPTED, "state is INTERRUPTED");
    check(rep.conditions & PCHIE_ANCHOR_C_STALE_ANCHORS_LOCK, "stale anchors.lock detected");
    check(rep.conditions & PCHIE_ANCHOR_C_UNACKED_RECORDS, "appended-but-unacknowledged record detected");
    check(rep.records == 2 && rep.covered == 1, "2 records, STH covers 1");
    pchie_anchor_recover_opts opts = {0};
    const char *err = NULL;
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED && rep.covered == 2, "COMPLETED with coverage 2");
    emit_record(dir, "run-3", 1);
    rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED && rep.records == 3, "a later emit succeeds and verifies");
}

static void case2(void) {
    printf("CASE 2 child dies inside signing after reserving a leaf\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1); /* uses leaf 0; next_q becomes 1 */
    check(key_next_q(dir) == 1, "next_q is 1 after the first STH");
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char lp[1024], kp[1024];
        pathf(lp, sizeof lp, dir, "keys/signing.key.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) _exit(3);
        pathf(kp, sizeof kp, dir, "keys/signing.key");
        pchie_hbs_key k;
        const char *e2 = NULL;
        if (!pchie_anchor_load_key(kp, &k, &e2)) _exit(4);
        pchie_hbs_key adv = k;
        adv.T = NULL;
        adv.next_q = k.next_q + 1; /* reserve leaf 1 durably, exactly as sign_persist does */
        if (!pchie_anchor_save_key(kp, &adv, &e2)) _exit(5);
        _exit(0); /* die before signing: leaf 1 is burned */
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INTERRUPTED, "state is INTERRUPTED");
    check(rep.conditions & PCHIE_ANCHOR_C_STALE_KEY_LOCK, "stale signing.key.lock detected");
    check(rep.conditions & PCHIE_ANCHOR_C_BURNED_LEAVES, "burned leaf reported as a note");
    check(rep.key_next_q == 2, "next_q stands at 2 (the reservation was durable)");
    pchie_anchor_recover_opts opts = {0};
    const char *err = NULL;
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "COMPLETED after recovery");
    emit_record(dir, "run-2", 1); /* must sign with leaf 2, never reusing leaf 1 */
    rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "post-recovery emit verifies");
    check(rep.max_used_q == 2 && key_next_q(dir) == 3, "the new STH used leaf 2; next_q is 3");
    /* No leaf used twice, ever: leaves in STHs are exactly {0, 2}. */
    check(rep.burned_leaves == 1, "exactly one burned leaf on the books (leaf 1)");
}
#endif /* !_WIN32 */

static void case3(void) {
    printf("CASE 3 torn final record\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    const char *err = NULL;
    char lp[1024];
    pathf(lp, sizeof lp, dir, "anchors.log");
    if (!pchie_anchor_durable_append(lp, "pchie.anchor.v1|run_id=tor", 26, &err)) exit(2);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INTERRUPTED, "state is INTERRUPTED");
    check(rep.conditions & PCHIE_ANCHOR_C_TORN_TAIL, "torn tail detected");
    check(rep.records == 1, "one parseable record");
    pchie_anchor_recover_opts opts = {0};
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED && rep.records == 1 && rep.covered == 1,
          "COMPLETED; the torn bytes are gone and coverage is exact");
    char *raw = NULL;
    size_t n = 0;
    if (!pchie_anchor_slurp(lp, &raw, &n, &err)) exit(2);
    check(n > 0 && raw[n - 1] == '\n', "the log ends at a record boundary");
    free(raw);
}

static void case4(void) {
    printf("CASE 4 corrupted signing key\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    char kp[1024];
    pathf(kp, sizeof kp, dir, "keys/signing.key");
    const char *err = NULL;
    if (!pchie_anchor_spit(kp, "I=zz\nseed=yy\nnext_q=1\n", &err)) exit(2);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INCONSISTENT, "state is INCONSISTENT");
    check(rep.conditions & PCHIE_ANCHOR_C_KEY_UNREADABLE, "key unreadable");
    pchie_anchor_recover_opts opts = {0};
    check(!pchie_anchor_recover(dir, &opts, &rep, &err), "recovery refuses");
}

static void case5(void) {
    printf("CASE 5 rolled-back signing key (next_q reuse risk)\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    char kp[1024];
    pathf(kp, sizeof kp, dir, "keys/signing.key");
    char *saved = NULL;
    size_t sn = 0;
    const char *err = NULL;
    if (!pchie_anchor_slurp(kp, &saved, &sn, &err)) exit(2);
    emit_record(dir, "run-2", 1); /* uses leaf 1; next_q becomes 2 */
    check(key_next_q(dir) == 2, "next_q is 2 after the second STH");
    if (!pchie_anchor_spit(kp, saved, &err)) exit(2); /* roll the key file back to next_q 1 */
    free(saved);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INCONSISTENT, "state is INCONSISTENT");
    check(rep.conditions & PCHIE_ANCHOR_C_Q_REUSE_RISK, "Q_REUSE_RISK: next_q 1 does not exceed used leaf 1");
    pchie_anchor_recover_opts opts = {0};
    check(!pchie_anchor_recover(dir, &opts, &rep, &err), "recovery refuses (no silent next_q repair)");
    check(key_next_q(dir) == 1, "the key file was left exactly as found");
}

static void case6(void) {
    printf("CASE 6 live lock is ACTIVE\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    char lp[1024];
    pathf(lp, sizeof lp, dir, "anchors.lock");
    pchie_anchor_lock lk;
    char lerr[160];
    if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) exit(2);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_ACTIVE, "state is ACTIVE while a live holder holds the lock");
    pchie_anchor_recover_opts opts = {0};
    const char *err = NULL;
    check(!pchie_anchor_recover(dir, &opts, &rep, &err), "recovery refuses");
    pchie_anchor_lock_release(&lk);
    rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "COMPLETED after the holder releases");
}

static void case7(void) {
    printf("CASE 7 unstamped pre-C1 lock\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    char lp[1024];
    pathf(lp, sizeof lp, dir, "anchors.lock");
    const char *err = NULL;
    if (!pchie_anchor_spit(lp, "", &err)) exit(2); /* an empty, unstamped claim file */
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_ACTIVE, "unstamped lock is treated as held");
    check(rep.conditions & PCHIE_ANCHOR_C_UNSTAMPED_LOCK, "unstamped condition recorded");
    pchie_anchor_recover_opts opts = {0};
    check(!pchie_anchor_recover(dir, &opts, &rep, &err), "recovery refuses by default");
    opts.allow_unstamped = 1;
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds under the explicit operator option");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "COMPLETED after the operator-option recovery");
}

static void case8(void) {
    printf("CASE 8 corrupted mid-log record\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    emit_record(dir, "run-2", 1);
    char lp[1024];
    pathf(lp, sizeof lp, dir, "anchors.log");
    char *raw = NULL;
    size_t n = 0;
    const char *err = NULL;
    if (!pchie_anchor_slurp(lp, &raw, &n, &err)) exit(2);
    raw[20] = raw[20] == 'a' ? 'b' : 'a'; /* inside the first record, newline structure intact */
    if (!pchie_anchor_spit(lp, raw, &err)) exit(2);
    free(raw);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INCONSISTENT, "state is INCONSISTENT");
    check(rep.conditions & (PCHIE_ANCHOR_C_RECORD_CORRUPT | PCHIE_ANCHOR_C_STH_INVALID),
          "corruption is detected (record parse and/or STH root)");
    pchie_anchor_recover_opts opts = {0};
    check(!pchie_anchor_recover(dir, &opts, &rep, &err), "recovery refuses");
}

#if !defined(_WIN32)
/* Write a lock file stamped with a verified-dead pid (a child forked and reaped for
 * exactly this purpose) and this host, in the anchor_fs stamp format. */
static void make_stale_lock(const char *path) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) _exit(0);
    int status = 0;
    (void)waitpid(pid, &status, 0);
    char host[128] = "";
    if (gethostname(host, sizeof host - 1) != 0) exit(2);
    host[sizeof host - 1] = 0;
    char stamp[256];
    snprintf(stamp, sizeof stamp, "pid=%ld host=%s nonce=0123456789abcdef\n", (long)pid, host);
    const char *err = NULL;
    if (!pchie_anchor_spit(path, stamp, &err)) exit(2);
}
static int count_reclaim_files(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    int count = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        if (strstr(e->d_name, ".reclaim-") != NULL) ++count;
    closedir(d);
    return count;
}

static void case9(void) {
    printf("CASE 9 (C1-R04) death before signing-index reservation\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1); /* next_q 1 */
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char lp[1024];
        pathf(lp, sizeof lp, dir, "keys/signing.key.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) _exit(3);
        _exit(0); /* die holding the key lock, the key itself untouched */
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INTERRUPTED, "state is INTERRUPTED");
    check(rep.conditions & PCHIE_ANCHOR_C_STALE_KEY_LOCK, "stale signing.key.lock detected");
    check(rep.key_next_q == 1 && rep.burned_leaves == 0, "no reservation was made: next_q 1, no burned leaves");
    pchie_anchor_recover_opts opts = {0};
    const char *err = NULL;
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED && key_next_q(dir) == 1,
          "COMPLETED; next_q still 1 (recovery reserved nothing)");
}

static void case10(void) {
    printf("CASE 10 (C1-R04) death during key persistence (orphaned temp file)\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char lp[1024], tp[1024];
        pathf(lp, sizeof lp, dir, "keys/signing.key.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) _exit(3);
        /* The durable key write died half way: its temp file (named exactly as
         * pchie_anchor_durable_write names it) sits beside the intact key. */
        pathf(tp, sizeof tp, dir, "keys/signing.key.tmp.4242.0123456789abcdef01234567");
        const char *e2 = NULL;
        if (!pchie_anchor_spit(tp, "I=partial-write-garbage", &e2)) _exit(4);
        _exit(0);
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INTERRUPTED, "state is INTERRUPTED");
    check(rep.key_read && rep.key_next_q == 1, "the intact key still parses at next_q 1");
    pchie_anchor_recover_opts opts = {0};
    const char *err = NULL;
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED && key_next_q(dir) == 1, "COMPLETED; the key was never rewritten");
    char tp[1024];
    pathf(tp, sizeof tp, dir, "keys/signing.key.tmp.4242.0123456789abcdef01234567");
    char *raw = NULL;
    size_t n = 0;
    check(pchie_anchor_slurp(tp, &raw, &n, &err) && raw != NULL,
          "the orphaned temp file is preserved as evidence (recovery deletes nothing it did not classify)");
    free(raw);
}

static void case11(void) {
    printf("CASE 11 (C1-R04) death after signature generation, before publication\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1); /* leaf 0; next_q 1 */
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char lp[1024], kp[1024], sp[1024];
        pathf(lp, sizeof lp, dir, "keys/signing.key.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) _exit(3);
        pathf(kp, sizeof kp, dir, "keys/signing.key");
        pchie_hbs_key k;
        const char *e2 = NULL;
        if (!pchie_anchor_load_key(kp, &k, &e2)) _exit(4);
        pchie_hbs_key adv = k;
        adv.T = NULL;
        adv.next_q = k.next_q + 1; /* durable reservation of leaf 1 */
        if (!pchie_anchor_save_key(kp, &adv, &e2)) _exit(5);
        k.next_q = k.next_q + 1;   /* sign at leaf 1 in memory */
        uint8_t sig[4096];
        size_t sig_len = 0;
        if (!pchie_hbs_sign(&k, (const uint8_t *)"unpublished-sth", 15, sig, &sig_len, &e2)) _exit(6);
        pathf(sp, sizeof sp, dir, "scratch-sig.bin");
        FILE *f = fopen(sp, "wb");
        if (!f) _exit(7);
        (void)fwrite(sig, 1, sig_len, f);
        fclose(f);
        pchie_hbs_key_free(&k);
        _exit(0); /* die: the signature exists, no STH was ever persisted */
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INTERRUPTED, "state is INTERRUPTED");
    check(rep.conditions & PCHIE_ANCHOR_C_BURNED_LEAVES, "the reserved-but-unpublished leaf is burned");
    check(rep.key_next_q == 2 && rep.covered == 1 && rep.records == 1, "next_q 2; coverage still 1; no phantom STH");
    char sp[1024];
    pathf(sp, sizeof sp, dir, "sth/sth_2.txt");
    char *raw = NULL;
    size_t n = 0;
    const char *err = NULL;
    check(!pchie_anchor_slurp(sp, &raw, &n, &err), "no sth_2.txt exists: the generated signature was never published");
    pchie_anchor_recover_opts opts = {0};
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "COMPLETED after recovery");
    emit_record(dir, "run-2", 1); /* must sign with leaf 2 */
    rep = inspect(dir);
    check(rep.max_used_q == 2 && key_next_q(dir) == 3, "the next STH used leaf 2; leaf 1 was never reused");
    pathf(sp, sizeof sp, dir, "scratch-sig.bin");
    check(pchie_anchor_slurp(sp, &raw, &n, &err) && raw != NULL, "the scratch signature is preserved as evidence");
    free(raw);
}

static void case12(void) {
    printf("CASE 12 (C1-R04) death after publication, before acknowledgment\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char lp[1024];
        pathf(lp, sizeof lp, dir, "anchors.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) _exit(3);
        emit_record(dir, "run-2", 1); /* record AND its covering STH are durable */
        _exit(0);                     /* die before anyone acknowledged the emit */
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INTERRUPTED, "state is INTERRUPTED (stale lock only)");
    check(rep.conditions & PCHIE_ANCHOR_C_STALE_ANCHORS_LOCK, "stale anchors.lock detected");
    check(!(rep.conditions & PCHIE_ANCHOR_C_UNACKED_RECORDS), "no unacknowledged records: the STH already covers run-2");
    check(rep.records == 2 && rep.covered == 2 && key_next_q(dir) == 2, "2 records, coverage 2, next_q 2");
    pchie_anchor_recover_opts opts = {0};
    const char *err = NULL;
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED && key_next_q(dir) == 2,
          "COMPLETED; next_q unchanged (recovery issued no duplicate STH)");
}

static void case13(void) {
    printf("CASE 13 (C1-R04) two recovery processes racing one interrupted log\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char lp[1024];
        pathf(lp, sizeof lp, dir, "anchors.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) _exit(3);
        emit_record(dir, "run-2", 0);
        _exit(0);
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    pid_t kids[2];
    for (int i = 0; i < 2; ++i) {
        fflush(stdout);
        kids[i] = fork();
        if (kids[i] == 0) {
            pchie_anchor_report rep;
            pchie_anchor_recover_opts opts = {0};
            const char *e2 = NULL;
            _exit(pchie_anchor_recover(dir, &opts, &rep, &e2) ? 0 : 5);
        }
    }
    int successes = 0;
    for (int i = 0; i < 2; ++i) {
        int st = 0;
        (void)waitpid(kids[i], &st, 0);
        if (WIFEXITED(st) && WEXITSTATUS(st) == 0) ++successes;
    }
    check(successes >= 1, "at least one racing recovery completed the log");
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED && rep.covered == 2 && rep.records == 2,
          "the log is COMPLETED exactly once over: coverage 2 of 2, no duplicate STH");
    check(key_next_q(dir) == 2, "exactly one covering STH was issued across both recoveries");
}

static void case14(void) {
    printf("CASE 14 (C1-R04) recovery racing a live emitter\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    int pipefd[2], relfd[2];
    if (pipe(pipefd) != 0 || pipe(relfd) != 0) exit(2);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        close(relfd[1]);
        char lp[1024];
        pathf(lp, sizeof lp, dir, "anchors.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) _exit(3);
        if (write(pipefd[1], "R", 1) != 1) _exit(4);
        char go = 0;
        if (read(relfd[0], &go, 1) != 1) _exit(5); /* hold until the parent signals */
        pchie_anchor_lock_release(&lk);
        _exit(0);
    }
    close(pipefd[1]);
    close(relfd[0]);
    char ready = 0;
    if (read(pipefd[0], &ready, 1) != 1) exit(2);
    close(pipefd[0]);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_ACTIVE, "state is ACTIVE while the emitter holds its claim");
    pchie_anchor_recover_opts opts = {0};
    const char *err = NULL;
    check(!pchie_anchor_recover(dir, &opts, &rep, &err), "recovery refuses while the emitter is live");
    if (write(relfd[1], "G", 1) != 1) exit(2);
    close(relfd[1]);
    int status = 0;
    (void)waitpid(pid, &status, 0);
    rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "COMPLETED once the emitter released");
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery after the race is a clean no-op success");
}

static void case15(void) {
    printf("CASE 15 (C1-R04) a lock swapped in after classification is never reclaimed\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    char lp[1024];
    pathf(lp, sizeof lp, dir, "anchors.lock");
    make_stale_lock(lp);
    pchie_anchor_report rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_INTERRUPTED, "the planted stale lock classifies INTERRUPTED");
    /* The swap: the stale file is replaced by a live claim before recovery runs. */
    if (unlink(lp) != 0) exit(2);
    pchie_anchor_lock lk;
    char lerr[160];
    if (!pchie_anchor_lock_acquire(&lk, lp, lerr, sizeof lerr)) exit(2);
    pchie_anchor_recover_opts opts = {0};
    const char *err = NULL;
    check(!pchie_anchor_recover(dir, &opts, &rep, &err), "recovery refuses: the lock it faces is live, not the stale one");
    char *raw = NULL;
    size_t n = 0;
    check(pchie_anchor_slurp(lp, &raw, &n, &err) && raw != NULL, "the live lock file is untouched by the refused recovery");
    free(raw);
    pchie_anchor_lock_release(&lk);
    rep = inspect(dir);
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "COMPLETED after the live holder releases");
}

static void case16(void) {
    printf("CASE 16 (C1-R04) quarantine hygiene after a successful reclaim\n");
    char dir[256];
    fresh_dir(dir, sizeof dir);
    emit_record(dir, "run-1", 1);
    char lp[1024], kp[1024];
    pathf(lp, sizeof lp, dir, "anchors.lock");
    pathf(kp, sizeof kp, dir, "keys");
    emit_record(dir, "run-2", 0); /* unacknowledged record */
    make_stale_lock(lp);
    pchie_anchor_recover_opts opts = {0};
    pchie_anchor_report rep;
    const char *err = NULL;
    check(pchie_anchor_recover(dir, &opts, &rep, &err), "recovery succeeds");
    check(rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "COMPLETED after recovery");
    check(count_reclaim_files(dir) == 0 && count_reclaim_files(kp) == 0,
          "no .reclaim-* quarantine files remain in the log or keys directories");
}
#endif /* !_WIN32 */

int main(void) {
    printf("test_anchor_recovery: C1-A01 transactional anchor recovery\n");
#if !defined(_WIN32)
    case1();
    case2();
#else
    printf("  fork-based crash cases skipped on this platform\n");
#endif
    case3();
    case4();
    case5();
    case6();
    case7();
    case8();
#if !defined(_WIN32)
    case9();
    case10();
    case11();
    case12();
    case13();
    case14();
    case15();
    case16();
#endif
    printf("test_anchor_recovery: %s (%d failed checks)\n", g_fail ? "FAIL" : "all passed", g_fail);
    return g_fail ? 1 : 0;
}
