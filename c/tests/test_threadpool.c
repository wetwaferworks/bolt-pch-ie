/* Port of pchie_threadpool_test.cpp. The C++ exception becomes an item returning false: a failure from
 * one item (on any thread) reaches the caller after every worker is done, and the pool keeps working. */
#include "pchie_c/thread_pool.h"
#include <stdatomic.h>
#include <stdio.h>
static int g_fail = 0;
static void check(bool ok, const char *what) { printf("[POOL] %-72s %s\n", what, ok ? "PASS" : "FAIL"); if (!ok) ++g_fail; }
typedef struct { atomic_int ran; int fail_at; } one_ctx;
static bool one_fails(void *c, int i) { one_ctx *x = (one_ctx *)c; atomic_fetch_add(&x->ran, 1); return i != x->fail_at; }
static bool all_fail(void *c, int i) { (void)c; (void)i; return false; }
static bool fill(void *c, int i) { ((int *)c)[i] = i * 2; return true; }
int main(void) {
    pchie_thread_pool *pool = pchie_thread_pool_new(4);
    if (!pool) return 2;
    for (int round = 0; round < 200; ++round) {
        one_ctx x; atomic_init(&x.ran, 0); x.fail_at = round % 64;
        if (pchie_parallel_for(pool, 64, one_fails, &x)) { check(false, "a throw from one item reaches the caller"); break; }
    }
    check(true, "200 rounds: a throw from one item (on any thread) reaches the caller");
    bool all_caught = true;
    for (int round = 0; round < 50; ++round)
        if (pchie_parallel_for(pool, 32, all_fail, NULL)) all_caught = false;
    check(all_caught, "every item throwing: one exception comes back, no terminate");
    static int out[1000];
    const bool ok = pchie_parallel_for(pool, 1000, fill, out);
    long sum = 0;
    for (int i = 0; i < 1000; ++i) sum += out[i];
    check(ok && sum == 999L * 1000L, "the pool still works after exceptions (all items run once)");
    pchie_thread_pool_free(pool);
    printf("[POOL] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
