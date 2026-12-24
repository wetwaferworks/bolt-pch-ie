/* Bolt PCHIE (C port) - T1 ownership regression suite (PCH Upgrade Packet, Section 2 and T1).
 *
 * Gadget's reproduced probe cases GAD-00 to GAD-06 (his C11 implementation report, Appendix A),
 * converted into permanent assertions of the REQUIRED behavior:
 *   0  ordinary fork succeeds, child reads, cleanup balanced
 *   1  second allocation fails during G4 fork: failure leaves both pools and the destination
 *      unchanged, no reference survives, residual 0/0
 *   2  second page at the reference-count limit: no earlier increment survives a failed fork
 *   3  failed snapshot replacement: the previous checkpoint stays readable and intact
 *      (and an over-long head is rejected, never clipped into a replacement)
 *   4  failed rollback: live tables, position, outputs and the checkpoint all unchanged
 *   5  fork at a future position: rejected, no references taken
 *   6  fork into trimmed history: rejected; the same fork on untrimmed history succeeds
 *
 * Fault injection follows Gadget's kit: realloc is wrapped and a countdown fails the Nth call.
 * Every injection case also asserts the countdown was consumed, so a silently unwrapped build
 * fails the suite instead of passing it. Residual counts pages still live after every
 * legitimate owner has been released, before the pools are destroyed.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/pch_stack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *__real_realloc(void *, size_t);
static int countdown;
void *__wrap_realloc(void *p, size_t n) {
    if (countdown && --countdown == 0) return NULL;
    return __real_realloc(p, n);
}

static int g_fail = 0;
static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

/* One fixture per case, built exactly as Gadget's probe built it: a zeroed model header, two
 * pools of 8 pages with one 16-token page written per position step, 32 positions in branch a. */
typedef struct {
    pchie_g4_model m;
    pchie_g4_branch a, b;
    pchie_dualpool_store d;
    pchie_kv_pool *s, *g;
    pchie_err e;
} fixture;

static void fx_init(fixture *f) {
    memset(f, 0, sizeof *f);
    f->a = pchie_g4_new_branch();
    f->b = pchie_g4_new_branch();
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
}

/* Release every legitimate owner in Gadget's order, then count what is still live. */
static void fx_residual(fixture *f, const char *tag) {
    char what[96];
    pchie_g4_release(&f->m, &f->b, &f->e);
    pchie_dualpool_free(&f->d);
    pchie_g4_release(&f->m, &f->a, &f->e);
    const uint32_t rs = pchie_kv_live_pages(f->s), rg = pchie_kv_live_pages(f->g);
    snprintf(what, sizeof what, "%s residual 0/0 (got %u/%u)", tag, rs, rg);
    check(rs == 0 && rg == 0, what);
    pchie_kv_pool_free(f->s);
    pchie_kv_pool_free(f->g);
}

static uint64_t table_sum(const pchie_kv_pool *p, const pchie_kv_table *t) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < t->n; ++i)
        if (t->pages[i] >= 0) h = h * 1099511628211ULL ^ pchie_kv_page_checksum(p, t->pages[i]);
    return h;
}

static void case0(void) {
    printf("GAD-00 ordinary fork\n");
    fixture f;
    fx_init(&f);
    const bool ok = pchie_g4_fork(&f.m, &f.a, &f.b, &f.e);
    check(ok, "fork succeeds");
    check(f.b.n_past == 32, "child position is 32");
    const char *err = NULL;
    check(pchie_kv_k_read(f.s, &f.b.swa, 0, 31, &err) != NULL, "child reads position 31 (swa)");
    check(pchie_kv_k_read(f.g, &f.b.glob, 0, 31, &err) != NULL, "child reads position 31 (glob)");
    check(pchie_dualpool_valid_count(&f.d) == 0, "no snapshots");
    fx_residual(&f, "GAD-00");
}

static void case1(void) {
    printf("GAD-01 second allocation fails during G4 fork\n");
    fixture f;
    fx_init(&f);
    const int32_t pg0 = f.a.swa.pages[0], pg1 = f.a.swa.pages[1];
    countdown = 2;
    bool ok = pchie_g4_fork(&f.m, &f.a, &f.b, &f.e);
    check(!ok, "fork reports failure");
    check(countdown == 0, "fault was injected (countdown consumed)");
    check(f.s->refs[pg0] == 1 && f.s->refs[pg1] == 1, "no swa reference survives the failed fork");
    check(f.b.n_past == 0 && f.b.swa.n == 0 && f.b.glob.n == 0, "destination branch unchanged");
    countdown = 2;
    ok = pchie_g4_fork(&f.m, &f.a, &f.b, &f.e);
    check(!ok && countdown == 0, "a repeated attempt fails the same way");
    check(f.s->refs[pg0] == 1 && f.s->refs[pg1] == 1, "repeated attempt still takes no reference");
    fx_residual(&f, "GAD-01");
}

static void case2(void) {
    printf("GAD-02 second page at the reference-count limit\n");
    fixture f;
    fx_init(&f);
    const int32_t pg0 = f.a.swa.pages[0];
    f.s->refs[1] = UINT32_MAX;
    const bool ok = pchie_kv_fork(f.s, &f.a.swa, &f.b.swa);
    check(!ok, "fork reports failure");
    check(f.s->refs[pg0] == 1, "the first page's increment does not survive");
    check(f.b.swa.n == 0, "destination table unchanged");
    f.s->refs[1] = 1;
    fx_residual(&f, "GAD-02");
}

static void case3(void) {
    printf("GAD-03 failed snapshot replacement\n");
    fixture f;
    fx_init(&f);
    uint8_t h1[32], h2[32];
    for (int i = 0; i < 32; ++i) { h1[i] = (uint8_t)i; h2[i] = (uint8_t)(0xA0 + i); }
    check(pchie_dualpool_snapshot(&f.d, 0, &f.a, h1, 32, 111), "first snapshot succeeds");
    check(pchie_dualpool_valid_count(&f.d) == 1, "one snapshot stored");
    const pchie_dualpool_snap *sn = pchie_dualpool_find(&f.d, 0);
    check(sn != NULL, "snapshot is findable");
    const uint64_t sum_s = table_sum(f.s, &sn->branch.swa), sum_g = table_sum(f.g, &sn->branch.glob);
    countdown = 1;
    const bool ok = pchie_dualpool_snapshot(&f.d, 0, &f.a, h2, 32, 222);
    check(!ok, "replacement reports failure");
    check(countdown == 0, "fault was injected (countdown consumed)");
    check(pchie_dualpool_valid_count(&f.d) == 1, "the previous checkpoint survives (count stays 1)");
    sn = pchie_dualpool_find(&f.d, 0);
    check(sn && sn->head_len == 32 && sn->chain_length == 111 && memcmp(sn->head, h1, 32) == 0,
          "previous checkpoint keeps its original head and chain length");
    check(sn && sn->branch.n_past == 32 && table_sum(f.s, &sn->branch.swa) == sum_s &&
              table_sum(f.g, &sn->branch.glob) == sum_g,
          "previous checkpoint keeps its original pages");
    check(!pchie_dualpool_snapshot(&f.d, 0, &f.a, h1, 33, 333), "a head longer than 32 is rejected, not clipped");
    check(pchie_dualpool_valid_count(&f.d) == 1 && pchie_dualpool_find(&f.d, 0)->chain_length == 111,
          "the rejected head leaves the checkpoint untouched");
    pchie_g4_branch out = pchie_g4_new_branch();
    uint8_t ho[32];
    size_t hl = 0, cl = 0;
    check(pchie_dualpool_rollback(&f.d, 0, &out, ho, &hl, &cl) && out.n_past == 32 && hl == 32 && cl == 111 &&
              memcmp(ho, h1, 32) == 0,
          "the surviving checkpoint still rolls back with its original head");
    pchie_g4_release(&f.m, &out, &f.e);
    fx_residual(&f, "GAD-03");
}

static void case4(void) {
    printf("GAD-04 failed rollback\n");
    fixture f;
    fx_init(&f);
    uint8_t h1[32];
    for (int i = 0; i < 32; ++i) h1[i] = (uint8_t)i;
    check(pchie_dualpool_snapshot(&f.d, 0, &f.a, h1, 32, 111), "snapshot succeeds");
    const uint64_t sum_s = table_sum(f.s, &f.a.swa), sum_g = table_sum(f.g, &f.a.glob);
    uint8_t ho[32];
    memset(ho, 0xEE, sizeof ho);
    size_t hl = 999, cl = 999;
    countdown = 1;
    const bool ok = pchie_dualpool_rollback(&f.d, 0, &f.a, ho, &hl, &cl);
    check(!ok, "rollback reports failure");
    check(countdown == 0, "fault was injected (countdown consumed)");
    check(f.a.n_past == 32 && f.a.swa.n == 2 && f.a.glob.n == 2, "live tables and position unchanged (2/2, 32)");
    check(table_sum(f.s, &f.a.swa) == sum_s && table_sum(f.g, &f.a.glob) == sum_g, "live page content unchanged");
    check(hl == 999 && cl == 999 && ho[0] == 0xEE, "output parameters untouched on failure");
    check(pchie_dualpool_valid_count(&f.d) == 1, "the saved checkpoint survives");
    fx_residual(&f, "GAD-04");
}

static void case5(void) {
    printf("GAD-05 fork at a future position\n");
    fixture f;
    fx_init(&f);
    const int32_t pg0 = f.a.swa.pages[0], pg1 = f.a.swa.pages[1];
    const bool ok = pchie_g4_fork_at(&f.m, &f.a, 33, &f.b, &f.e);
    check(!ok, "fork_at 33 after 32 positions is rejected");
    check(f.s->refs[pg0] == 1 && f.s->refs[pg1] == 1, "no reference was taken");
    check(f.b.n_past == 0 && f.b.swa.n == 0 && f.b.glob.n == 0, "destination branch unchanged");
    fx_residual(&f, "GAD-05");
}

static void case6(void) {
    printf("GAD-06 fork into trimmed history\n");
    fixture f;
    fx_init(&f);
    check(pchie_kv_trim_before(f.s, &f.a.swa, 16), "trim of positions 0 to 15 succeeds");
    const bool ok = pchie_g4_fork_at(&f.m, &f.a, 8, &f.b, &f.e);
    check(!ok, "fork_at 8 is rejected: required history was trimmed");
    check(f.b.n_past == 0 && f.b.swa.n == 0 && f.b.glob.n == 0, "destination branch unchanged");
    fx_residual(&f, "GAD-06");
    /* Positive control: the same fork on untrimmed history must succeed and read. */
    fixture c;
    fx_init(&c);
    const bool okc = pchie_g4_fork_at(&c.m, &c.a, 8, &c.b, &c.e);
    check(okc && c.b.n_past == 8, "control: fork_at 8 on untrimmed history succeeds");
    const char *err = NULL;
    check(okc && pchie_kv_k_read(c.s, &c.b.swa, 0, 7, &err) != NULL, "control: child reads position 7");
    fx_residual(&c, "GAD-06 control");
}

int main(void) {
    printf("test_kv_ownership: T1 regression suite for the GAD ownership cases\n");
    case0();
    case1();
    case2();
    case3();
    case4();
    case5();
    case6();
    printf("test_kv_ownership: %s (%d failed checks)\n", g_fail ? "FAIL" : "all passed", g_fail);
    return g_fail ? 1 : 0;
}
