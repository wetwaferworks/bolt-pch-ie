/* Bolt PCHIE (C port) - failed-actuation retry pieces: the IdenticalRetryStop rule (identical_retry_stop_test
 * test_rule), WorldTabu/UntrustedText (far_retry_test test_types), FailureTrace and TraceL1RetryHarness on the
 * model. `--dump` prints the parity/retry_dump.cpp format. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/retry.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[RETRY] %-88s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}

static void test_rule(void) {
    pchie_identical_retry_stop s;
    pchie_irs_init(&s);
    check(s.limit == 0 && !pchie_irs_enabled(&s), "default limit is 0 (OFF)");
    bool fired = false;
    for (int i = 0; i < 1000; ++i) fired = fired || pchie_irs_observe(&s, "same");
    check(!fired && s.run == 0, "OFF: 1000 identical observations never fire, no state kept");
    check(!pchie_irs_set_limit(&s, 1) && !pchie_irs_set_limit(&s, -3) && s.limit == 0, "limits 1 and negative are rejected, unchanged");
    check(pchie_irs_set_limit(&s, 3) && pchie_irs_enabled(&s), "limit 3 accepted");
    check(!pchie_irs_observe(&s, "a") && !pchie_irs_observe(&s, "a") && pchie_irs_observe(&s, "a"), "limit 3: fires on the 3rd identical key in a row");
    pchie_irs_reset(&s);
    check(!pchie_irs_observe(&s, "a") && !pchie_irs_observe(&s, "b") && !pchie_irs_observe(&s, "a") && !pchie_irs_observe(&s, "a") &&
              pchie_irs_observe(&s, "a"),
          "a different key restarts the run at 1");
    pchie_irs_reset(&s);
    check(!pchie_irs_observe(&s, "a") && s.run == 1, "reset() clears the run");
    check(pchie_irs_set_limit(&s, 0) && !pchie_irs_observe(&s, "a") && !pchie_irs_observe(&s, "a") && !pchie_irs_observe(&s, "a"),
          "set_limit(0) turns it OFF again");
    pchie_irs_free(&s);
}

static void test_types(void) {
    pchie_world_tabu t;
    pchie_tabu_init(&t);
    check(pchie_tabu_add(&t, 1, 1, PCHIE_DIVIDOR_NAME) && !pchie_tabu_add(&t, 1, 1, PCHIE_DIVIDOR_NAME) && t.n == 1, "WorldTabu: add dedupes");
    check(pchie_tabu_contains(&t, 1, 1, PCHIE_DIVIDOR_NAME) && !pchie_tabu_contains(&t, 2, 1, PCHIE_DIVIDOR_NAME) &&
              !pchie_tabu_contains(&t, 1, 0, PCHIE_DIVIDOR_NAME) && !pchie_tabu_contains(&t, 1, 1, PCHIE_MULTIPLEXOR_NAME),
          "WorldTabu: keyed by (world signature, door, proposal)");
    pchie_tabu_add(&t, 2, 1, PCHIE_DIVIDOR_NAME);
    pchie_tabu_clear_for(&t, 1, 1);
    check(!pchie_tabu_contains(&t, 1, 1, PCHIE_DIVIDOR_NAME) && pchie_tabu_contains(&t, 2, 1, PCHIE_DIVIDOR_NAME),
          "WorldTabu: clear_for clears one world/door only");
    check(!pchie_tabu_add(&t, 3, 0, NULL) && !pchie_tabu_contains(&t, 3, 0, NULL), "WorldTabu: null name is never added or found");
    pchie_tabu_free(&t);
}

static void print_ids(const char *tag, const pchie_ids *v) {
    printf("%s n=%zu:", tag, v->n);
    for (size_t i = 0; i < v->n; ++i) printf(" %d", v->v[i]);
    printf("\n");
}

/* The --dump body (parity/retry_dump.cpp). */
static bool dump(pchie_nemo_model *m) {
    pchie_failure_trace ft;
    pchie_ftrace_init(&ft);
    static const char *props[] = {"dividor", "multiplexor", "<bos>x", "", "dividor\nAttempt 9 failed"};
    static const char *reasons[] = {"wrong_output", "door_closed", "<eos>", "noop", "frozen"};
    static const int obs[] = {0, 1, -12345, 99999, 3};
    bool ok = true;
    for (int i = 0; i < 5; ++i) {
        ok = pchie_ftrace_add_failure(&ft, m, i + 1, props[i], reasons[i], obs[i], (i & 1) != 0) && ok;
        printf("ftrace add %d blocks=%zu\n", i, ft.n);
    }
    static const size_t budgets[] = {0, 1, 10, 64, 100, 101, 150, 250, 400, 1000};
    pchie_ids v;
    pchie_ids_init(&v);
    for (size_t b = 0; b < sizeof budgets / sizeof budgets[0]; ++b) {
        char tag[64];
        snprintf(tag, sizeof tag, "ftrace ids budget=%zu fit=%zu", budgets[b], pchie_ftrace_blocks_fitting(&ft, budgets[b]));
        ok = pchie_ftrace_ids(&ft, budgets[b], &v) && ok;
        print_ids(tag, &v);
    }
    size_t nt = 0;
    const pchie_trace_l1_task *tasks = pchie_trace_l1_tasks(&nt);
    for (size_t k = 0; k < nt; ++k) {
        pchie_retry_harness h;
        pchie_rh_init(&h);
        pchie_retry_candidate c[2];
        size_t nc = 0;
        const char *e2 = "";
        const bool okr0 = pchie_rh_rank(&h, m, NULL, 0, c, &nc, &e2);
        printf("task %s unprimed ok=%d err=[%s]\n", tasks[k].id, (int)okr0, e2);
        const bool okp = pchie_rh_prime(&h, m, &tasks[k], &e2);
        printf("task %s prime ok=%d err=[%s] base_len=%zu first=%d\n", tasks[k].id, (int)okp, e2, h.base_len, h.base_first);
        for (int round = 0; round < 3; ++round) {
            v.n = 0;
            if (round) ok = pchie_ftrace_ids(&ft, round == 1 ? 150 : 250, &v) && ok;
            const bool okr = pchie_rh_rank(&h, m, v.v, v.n, c, &nc, &e2);
            printf("task %s rank%d trace=%zu ok=%d err=[%s] n=%zu", tasks[k].id, round, v.n, (int)okr, e2, nc);
            for (size_t x = 0; x < nc; ++x) {
                printf(" %s:%d:%.9g:%zu", c[x].name, c[x].id, (double)c[x].logit, c[x].path.n);
                pchie_ids_free(&c[x].path);
            }
            printf("\n");
        }
        pchie_rh_free(&h, m);
    }
    pchie_ids_free(&v);
    pchie_ftrace_free(&ft);
    return ok;
}

static bool load(pchie_nemo_model *m) {
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) { fprintf(stderr, "%s\n", perr.msg); return false; }
    const char *te = getenv("PCHIE_THREADS"); /* model pool size (default 1); output is the same at every size */
    const int threads = te && atoi(te) > 0 ? atoi(te) : 1;
    pchie_err err = {{0}};
    if (!pchie_nemo_load(m, path, threads, &err)) { fprintf(stderr, "load: %s\n", err.msg); return false; }
    pchie_nemo_init_cache(m, 512, 8, &err);
    return true;
}

static void test_model(void) {
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    if (!load(&m)) { check(false, "model: NemotronModel::load succeeds"); pchie_nemo_free(&m); return; }
    /* attempt 1 == TraceL1Harness: the primed top candidate is the TraceL1Harness choice. */
    size_t nt = 0;
    const pchie_trace_l1_task *tasks = pchie_trace_l1_tasks(&nt);
    bool same = true, frozen_ok = true, primed_ok = true;
    for (size_t k = 0; k < nt; ++k) {
        pchie_trace_l1_result r;
        const char *e = "";
        pchie_trace_l1_run(&m, &tasks[k], &r, &e);
        pchie_retry_harness h;
        pchie_rh_init(&h);
        pchie_retry_candidate c[2];
        size_t nc = 0;
        primed_ok = pchie_rh_prime(&h, &m, &tasks[k], &e) && primed_ok;
        if (pchie_rh_rank(&h, &m, NULL, 0, c, &nc, &e) && nc > 0) {
            if (strcmp(c[0].name, r.circuit.component ? r.circuit.component : "") != 0) same = false;
        } else {
            frozen_ok = false;
        }
        for (size_t x = 0; x < nc; ++x) pchie_ids_free(&c[x].path);
        pchie_rh_free(&h, &m);
    }
    check(primed_ok && frozen_ok, "TraceL1RetryHarness: prime + rank(empty) succeed on every L1 task");
    check(same, "TraceL1RetryHarness: attempt 1 ranks the TraceL1Harness choice first");
    pchie_failure_trace ft;
    pchie_ftrace_init(&ft);
    pchie_ftrace_add_failure(&ft, &m, 1, "dividor", "wrong_output", 0, false);
    pchie_ftrace_add_failure(&ft, &m, 2, "multiplexor", "wrong_output", 1, true);
    pchie_ids a, b;
    pchie_ids_init(&a);
    pchie_ids_init(&b);
    pchie_ftrace_ids(&ft, 1000, &a);
    pchie_ftrace_ids(&ft, ft.blocks[1].n, &b);
    check(a.n == ft.blocks[0].n + ft.blocks[1].n && pchie_ftrace_blocks_fitting(&ft, 1000) == 2, "FailureTrace: a big budget returns every record");
    check(b.n == ft.blocks[1].n && memcmp(b.v, ft.blocks[1].v, b.n * sizeof *b.v) == 0, "FailureTrace: a tight budget keeps the newest whole record");
    pchie_ftrace_ids(&ft, 0, &b);
    check(b.n == 0 && pchie_ftrace_blocks_fitting(&ft, 0) == 0, "FailureTrace: budget 0 -> nothing");
    pchie_ftrace_clear(&ft);
    check(ft.n == 0, "FailureTrace: clear()");
    pchie_ids_free(&a);
    pchie_ids_free(&b);
    pchie_ftrace_free(&ft);
    pchie_nemo_free(&m);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--dump") == 0) {
        pchie_nemo_model m;
        pchie_nemo_init(&m);
        if (!load(&m)) return 2;
        const bool ok = dump(&m);
        pchie_nemo_free(&m);
        return ok ? 0 : 1;
    }
    test_rule();
    test_types();
    test_model();
    printf("[RETRY] %s (%d failure(s))\n", g_fail ? "FAIL" : "ALL PASS", g_fail);
    return g_fail ? 1 : 0;
}
