/* Bolt PCHIE (C port) - C1 allocation fault-injection suite (T1-A03).
 *
 * Gizmo's question, from his T1 review: if the table-audit helper allocates temporary memory,
 * could a release fail from allocation exhaustion AFTER an earlier preflight succeeded?
 * "Incapable of failure" must be proven by fault injection, not assumed.
 *
 * Method: malloc and realloc are wrapped; while armed, the harness counts allocations and
 * fails the Nth. Each operation is first run clean to count its allocations A. Then, for
 * every n in 1..A, the fixture is rebuilt, the failure is armed at n, and the operation must
 * either succeed completely (ending in exactly the clean run's end state) or fail with the
 * pre-operation state preserved exactly: pool reference counts, live page counts, table
 * contents, branch positions, snapshot records, chain head, length and detached flag, search
 * tree digest. Cleanup after every run must leave residual 0/0. Every injected run also
 * asserts the countdown was actually consumed at that ordinal, so a silently unwrapped build
 * fails this suite instead of passing it (the T1 discipline).
 *
 * The fix this proves: the occurrence audit's temporary id array is pool-owned scratch that
 * grows monotonically (kv_pool.h), so after an operation's preflights have run, its unwind
 * releases perform no allocation at all. Before the fix, every audit malloc'd, and the
 * unwind release inside a two-pool fork was one of the allocating calls: an exhaustion
 * failure there stranded the references the fork had already taken.
 *
 * Operations swept: pchie_kv_fork, pchie_kv_release, pchie_g4_fork, pchie_g4_fork_at,
 * pchie_dualpool_snapshot (replacement over an existing snapshot), pchie_dualpool_rollback,
 * pchie_dualpool_stepback_rollback (the T1-ATOMIC transactional path), pchie_joined_checkpoint
 * and pchie_joined_step_back.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/pch_stack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *__real_malloc(size_t);
void *__real_realloc(void *, size_t);
static long g_count, g_fail_at;
static int g_armed;
void *__wrap_malloc(size_t n) {
    if (g_armed) {
        ++g_count;
        if (g_fail_at && g_count == g_fail_at) return NULL;
    }
    return __real_malloc(n);
}
void *__wrap_realloc(void *p, size_t n) {
    if (g_armed) {
        ++g_count;
        if (g_fail_at && g_count == g_fail_at) return NULL;
    }
    return __real_realloc(p, n);
}
static void arm(long fail_at) {
    g_count = 0;
    g_fail_at = fail_at;
    g_armed = 1;
}
static void disarm(void) { g_armed = 0; }

static int g_fail = 0;
static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

/* ---- comparable state: everything an operation is allowed to change, and nothing else ---- */
typedef struct {
    uint32_t refs_s[8], refs_g[8];
    uint32_t live_s, live_g;
    uint64_t sum_a_s, sum_a_g, sum_b_s, sum_b_g, sum_o_s, sum_o_g;
    uint32_t past_a, past_b, past_o;
    size_t snaps;
    uint8_t head[32];
    size_t chain_len;
    int detached;
    uint64_t digest;
    size_t n_nodes, step_backs;
    int has_ckpt;
} state_t;
static int state_eq(const state_t *a, const state_t *b) { return memcmp(a, b, sizeof *a) == 0; }

static uint64_t table_sum(const pchie_kv_pool *p, const pchie_kv_table *t) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < t->n; ++i)
        if (t->pages[i] >= 0) h = h * 1099511628211ULL ^ pchie_kv_page_checksum(p, t->pages[i]);
    return h;
}

/* ---- shared fixture pieces: a zeroed model header, two 8-page pools, branch a with 32 tokens ---- */
typedef struct {
    pchie_g4_model m;
    pchie_g4_branch a, b, out;
    pchie_dualpool_store d;
    pchie_joined_stepback j;
    pchie_mcts mcts;
    pchie_hash_chain chain;
    pchie_kv_pool *s, *g;
    pchie_err e;
    int has_d, has_j, has_mcts, has_chain;
} fixture;

static void fx_base(fixture *f) {
    memset(f, 0, sizeof *f);
    f->a = pchie_g4_new_branch();
    f->b = pchie_g4_new_branch();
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
}
static void fx_residual(fixture *f) {
    const uint32_t rs = pchie_kv_live_pages(f->s), rg = pchie_kv_live_pages(f->g);
    char what[80];
    snprintf(what, sizeof what, "residual 0/0 (got %u/%u)", rs, rg);
    check(rs == 0 && rg == 0, what);
    pchie_kv_pool_free(f->s);
    pchie_kv_pool_free(f->g);
}
static void fx_snap(const fixture *f, state_t *st) {
    memset(st, 0, sizeof *st);
    memcpy(st->refs_s, f->s->refs, sizeof st->refs_s);
    memcpy(st->refs_g, f->g->refs, sizeof st->refs_g);
    st->live_s = pchie_kv_live_pages(f->s);
    st->live_g = pchie_kv_live_pages(f->g);
    st->sum_a_s = table_sum(f->s, &f->a.swa);
    st->sum_a_g = table_sum(f->g, &f->a.glob);
    st->sum_b_s = table_sum(f->s, &f->b.swa);
    st->sum_b_g = table_sum(f->g, &f->b.glob);
    st->sum_o_s = table_sum(f->s, &f->out.swa);
    st->sum_o_g = table_sum(f->g, &f->out.glob);
    st->past_a = f->a.n_past;
    st->past_b = f->b.n_past;
    st->past_o = f->out.n_past;
    if (f->has_d) st->snaps = pchie_dualpool_valid_count(&f->d);
    if (f->has_j) {
        st->snaps = pchie_dualpool_valid_count(&f->j.ckpt_kv);
        st->step_backs = f->j.step_backs;
        st->has_ckpt = pchie_joined_has_checkpoint(&f->j, 0) ? 1 : 0;
    }
    if (f->has_chain) {
        (void)pchie_chain_head(&f->chain, st->head);
        st->chain_len = pchie_chain_length(&f->chain);
        st->detached = f->chain.detached ? 1 : 0;
    }
    if (f->has_mcts) {
        st->digest = pchie_mcts_digest(&f->mcts);
        st->n_nodes = f->mcts.puct.n_nodes;
    }
}
/* Release order: joined store, dualpool store, branches, mcts, chain, pools. */
static void fx_cleanup(fixture *f) {
    if (f->has_j) pchie_joined_free(&f->j);
    if (f->has_d) pchie_dualpool_free(&f->d);
    pchie_g4_release(&f->m, &f->out, &f->e);
    pchie_g4_release(&f->m, &f->b, &f->e);
    if (f->has_mcts) pchie_mcts_free(&f->mcts);
    pchie_g4_release(&f->m, &f->a, &f->e);
    if (f->has_chain) pchie_chain_destroy(&f->chain);
    fx_residual(f);
}

typedef void (*setup_fn)(fixture *);
typedef bool (*run_fn)(fixture *);
static void sweep_mode(const char *name, setup_fn setup, run_fn run, int expect_alloc) {
    printf("SWEEP %s\n", name);
    fixture f;
    state_t pre, post;
    setup(&f);
    fx_snap(&f, &pre);
    arm(0);
    const bool ok = run(&f);
    disarm();
    const long total = g_count;
    fx_snap(&f, &post);
    char what[128];
    snprintf(what, sizeof what, "clean run succeeds (%ld allocations)", total);
    check(ok, what);
    if (expect_alloc) {
        check(total > 0, "clean run allocates (the sweep is non-vacuous)");
    } else {
        /* The T1-A03 headline, stated as a measurement: on a pool whose audit scratch is
         * already sized, the operation performs no allocation at all, so there is no ordinal
         * at which exhaustion could make it fail. */
        check(total == 0, "clean run performs ZERO allocations (incapable of exhaustion failure)");
    }
    fx_cleanup(&f);
    if (!expect_alloc) return;
    int failures = 0;
    for (long n = 1; n <= total; ++n) {
        setup(&f);
        state_t s0, s1;
        fx_snap(&f, &s0);
        if (!state_eq(&s0, &pre)) {
            check(0, "fixture is reproducible across rebuilds");
            fx_cleanup(&f);
            return;
        }
        arm(n);
        const bool ok2 = run(&f);
        disarm();
        const int consumed = g_count >= n;
        fx_snap(&f, &s1);
        if (ok2) {
            if (!state_eq(&s1, &post)) {
                snprintf(what, sizeof what, "ordinal %ld: success ends in the clean end state", n);
                check(0, what);
            }
        } else {
            ++failures;
            if (!state_eq(&s1, &s0)) {
                snprintf(what, sizeof what, "ordinal %ld: failure preserves the pre-state exactly", n);
                check(0, what);
            }
        }
        if (!consumed) {
            snprintf(what, sizeof what, "ordinal %ld: countdown consumed (wrap is live)", n);
            check(0, what);
        }
        fx_cleanup(&f);
    }
    snprintf(what, sizeof what, "every ordinal 1..%ld: success is exact or failure is atomic (%d failures injected)", total,
             failures);
    check(1, what);
    check(failures > 0, "at least one ordinal produces a failure (the wrap bites)");
}
static void sweep(const char *name, setup_fn setup, run_fn run) { sweep_mode(name, setup, run, 1); }

/* ---- operations ---- */
static bool run_kv_fork(fixture *f) { return pchie_kv_fork(f->s, &f->a.swa, &f->b.swa); }
static void setup_fork_b(fixture *f) {
    fx_base(f);
    if (!pchie_g4_fork(&f->m, &f->a, &f->b, &f->e)) {
        printf("setup fork failed\n");
        exit(2);
    }
}
static bool run_kv_release(fixture *f) { return pchie_kv_release(f->s, &f->b.swa); }
/* Cold-pool release: branch a's table was built by writes alone, so no audit has sized this
 * pool's scratch yet and the release's own audit must allocate... injectable like any other op. */
static bool run_kv_release_cold(fixture *f) { return pchie_kv_release(f->s, &f->a.swa); }
static bool run_g4_fork(fixture *f) { return pchie_g4_fork(&f->m, &f->a, &f->b, &f->e); }
static bool run_g4_fork_at(fixture *f) { return pchie_g4_fork_at(&f->m, &f->a, 8, &f->b, &f->e); }

static void setup_store(fixture *f) {
    fx_base(f);
    pchie_dualpool_init(&f->d, f->s, f->g);
    f->has_d = 1;
}
static bool run_snapshot_first(fixture *f) {
    uint8_t h[32];
    memset(h, 0x11, sizeof h);
    return pchie_dualpool_snapshot(&f->d, 0, &f->a, h, 32, 111);
}
static void setup_store_with_snap(fixture *f) {
    setup_store(f);
    if (!run_snapshot_first(f)) {
        printf("setup snapshot failed\n");
        exit(2);
    }
    if (!pchie_g4_fork(&f->m, &f->a, &f->out, &f->e)) {
        printf("setup out fork failed\n");
        exit(2);
    }
}
static bool run_snapshot_replace(fixture *f) {
    uint8_t h[32];
    memset(h, 0x22, sizeof h);
    return pchie_dualpool_snapshot(&f->d, 0, &f->a, h, 32, 222);
}
static bool run_rollback(fixture *f) {
    uint8_t h[32];
    size_t hl = 0, cl = 0;
    return pchie_dualpool_rollback(&f->d, 0, &f->out, h, &hl, &cl);
}

static void make_ratchet(fixture *f, const char *run_id) {
    pchie_ratchet_genesis g;
    pchie_ratchet_genesis_init(&g);
    for (int i = 0; i < 32; ++i) g.weights_sha256[i] = (uint8_t)(0xA0 + i);
    g.weights_len = 32;
    g.run_id = run_id;
    g.harness_version = "c1-fault-injection";
    const char *err = NULL;
    if (!pchie_chain_init_ratchet(&f->chain, &g, &err)) {
        printf("ratchet init failed: %s\n", err ? err : "?");
        exit(2);
    }
    f->has_chain = 1;
}
static void append_rec(fixture *f, const char *payload) {
    pchie_chain_record r = {PCHIE_REC_CUSTOM, (const uint8_t *)payload, strlen(payload)};
    const char *err = NULL;
    if (!pchie_chain_append(&f->chain, &r, &err)) {
        printf("append failed: %s\n", err ? err : "?");
        exit(2);
    }
}
static void setup_stepback(fixture *f) {
    setup_store(f);
    make_ratchet(f, "c1-inject-stepback");
    append_rec(f, "one");
    append_rec(f, "two");
    if (!pchie_dualpool_stepback_snapshot(&f->d, 5, &f->a, &f->chain)) {
        printf("setup stepback snapshot failed\n");
        exit(2);
    }
    append_rec(f, "three");
    append_rec(f, "four");
    if (!pchie_g4_fork(&f->m, &f->a, &f->out, &f->e)) {
        printf("setup out fork failed\n");
        exit(2);
    }
}
static bool run_stepback_rollback(fixture *f) { return pchie_dualpool_stepback_rollback(&f->d, 5, &f->out, &f->chain); }

static void setup_joined(fixture *f) {
    fx_base(f);
    pchie_joined_init(&f->j, f->s, f->g);
    f->has_j = 1;
    if (!pchie_mcts_init(&f->mcts) || !pchie_mcts_reset(&f->mcts, 42, 7)) {
        printf("setup mcts failed\n");
        exit(2);
    }
    f->has_mcts = 1;
    pchie_chain_init_sha256(&f->chain);
    f->has_chain = 1;
    append_rec(f, "joined");
}
static bool run_joined_checkpoint(fixture *f) {
    const char *err = NULL;
    return pchie_joined_checkpoint(&f->j, 0, &f->mcts, &f->a, &f->chain, &err);
}
static void setup_joined_with_ckpt(fixture *f) {
    setup_joined(f);
    if (!run_joined_checkpoint(f)) {
        printf("setup checkpoint failed\n");
        exit(2);
    }
    /* Grow the live tree past the checkpoint so a step back has something to undo. */
    pchie_puct_edge edge = pchie_puct_edge_make(5, 1u << 20);
    pchie_mcts_expand(&f->mcts, 0, &edge, 1, NULL);
    if (!pchie_g4_fork(&f->m, &f->a, &f->out, &f->e)) {
        printf("setup out fork failed\n");
        exit(2);
    }
}
static bool run_joined_step_back(fixture *f) {
    const char *err = NULL;
    return pchie_joined_step_back(&f->j, 0, &f->mcts, &f->out, &f->chain, &err);
}

int main(void) {
    printf("test_kv_fault_injection: T1-A03 allocation fault injection over the T1 ownership paths\n");
    sweep("pchie_kv_fork", fx_base, run_kv_fork);
    sweep("pchie_kv_release (cold pool)", fx_base, run_kv_release_cold);
    sweep_mode("pchie_kv_release (warm pool, post-preflight)", setup_fork_b, run_kv_release, 0);
    sweep("pchie_g4_fork", fx_base, run_g4_fork);
    sweep("pchie_g4_fork_at", fx_base, run_g4_fork_at);
    sweep("pchie_dualpool_snapshot (first)", setup_store, run_snapshot_first);
    sweep("pchie_dualpool_snapshot (replacement)", setup_store_with_snap, run_snapshot_replace);
    sweep("pchie_dualpool_rollback", setup_store_with_snap, run_rollback);
    sweep("pchie_dualpool_stepback_rollback", setup_stepback, run_stepback_rollback);
    sweep("pchie_joined_checkpoint", setup_joined, run_joined_checkpoint);
    sweep("pchie_joined_step_back", setup_joined_with_ckpt, run_joined_step_back);
    printf("test_kv_fault_injection: %s (%d failed checks)\n", g_fail ? "FAIL" : "all passed", g_fail);
    return g_fail ? 1 : 0;
}
