/* Bolt PCHIE (C port) - mutex-free worker pool. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Original implementation (C++ ThreadPool): Cortana. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/thread_pool.h"
#include <stdatomic.h>
#include <stdlib.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <process.h>
#include <windows.h>
typedef HANDLE pc_thread;
#else
#include <threads.h>
#include <time.h>
typedef thrd_t pc_thread;
#endif

static void cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(_WIN32)
    SwitchToThread();
#else
    thrd_yield();
#endif
}
static void yield_now(void) {
#if defined(_WIN32)
    SwitchToThread();
#else
    thrd_yield();
#endif
}
static void sleep_50us(void) {
#if defined(_WIN32)
    Sleep(0); /* std::this_thread::sleep_for(50us) is a scheduler-granular sleep on Windows too */
#else
    struct timespec ts = {0, 50000};
    thrd_sleep(&ts, NULL);
#endif
}

struct pchie_thread_pool {
    int n;
    pc_thread *workers;
    int n_started;
    pchie_job_fn fn; /* written only before the FORK publish */
    void *ctx;
    int count;
    atomic_int next;
    atomic_int remaining;
    atomic_uint_fast64_t gen;
    atomic_bool stop;
    atomic_int failed;
};

static void run_items(pchie_thread_pool *p) {
    for (int i; (i = atomic_fetch_add_explicit(&p->next, 1, memory_order_relaxed)) < p->count;) {
        if (atomic_load_explicit(&p->failed, memory_order_relaxed)) continue;
        if (!p->fn(p->ctx, i)) {
            int expect = 0;
            atomic_compare_exchange_strong_explicit(&p->failed, &expect, 1, memory_order_acq_rel, memory_order_acquire);
        }
    }
}

static void worker_loop(pchie_thread_pool *p) {
    uint_fast64_t seen = 0;
    unsigned idle = 0;
    for (;;) {
        if (atomic_load_explicit(&p->stop, memory_order_acquire)) return;
        const uint_fast64_t g = atomic_load_explicit(&p->gen, memory_order_acquire);
        if (g == seen) {
            ++idle;
            if (idle < 4096) cpu_relax();
            else if (idle < 8192) yield_now();
            else sleep_50us();
            continue;
        }
        idle = 0;
        seen = g;
        run_items(p);
        atomic_fetch_sub_explicit(&p->remaining, 1, memory_order_acq_rel);
    }
}
#if defined(_WIN32)
static unsigned __stdcall worker_main(void *arg) {
    worker_loop((pchie_thread_pool *)arg);
    return 0;
}
#else
static int worker_main(void *arg) {
    worker_loop((pchie_thread_pool *)arg);
    return 0;
}
#endif

static void stop_join(pchie_thread_pool *p) {
    atomic_store_explicit(&p->stop, true, memory_order_release);
    for (int t = 0; t < p->n_started; ++t) {
#if defined(_WIN32)
        WaitForSingleObject(p->workers[t], INFINITE);
        CloseHandle(p->workers[t]);
#else
        thrd_join(p->workers[t], NULL);
#endif
    }
    p->n_started = 0;
}

pchie_thread_pool *pchie_thread_pool_new(int n) {
    pchie_thread_pool *p = (pchie_thread_pool *)calloc(1, sizeof *p);
    if (!p) return NULL;
    p->n = n < 1 ? 1 : n;
    atomic_init(&p->next, 0);
    atomic_init(&p->remaining, 0);
    atomic_init(&p->gen, 0);
    atomic_init(&p->stop, false);
    atomic_init(&p->failed, 0);
    if (p->n > 1) {
        p->workers = (pc_thread *)calloc((size_t)p->n - 1, sizeof(pc_thread));
        if (!p->workers) {
            free(p);
            return NULL;
        }
    }
    for (int t = 1; t < p->n; ++t) {
#if defined(_WIN32)
        const uintptr_t h = _beginthreadex(NULL, 0, worker_main, p, 0, NULL);
        if (h == 0) {
            pchie_thread_pool_free(p);
            return NULL;
        }
        p->workers[p->n_started++] = (HANDLE)h;
#else
        if (thrd_create(&p->workers[p->n_started], worker_main, p) != thrd_success) {
            pchie_thread_pool_free(p);
            return NULL;
        }
        p->n_started++;
#endif
    }
    return p;
}

void pchie_thread_pool_free(pchie_thread_pool *p) {
    if (!p) return;
    stop_join(p);
    free(p->workers);
    free(p);
}

int pchie_thread_pool_size(const pchie_thread_pool *p) {
    return p->n;
}

bool pchie_parallel_for(pchie_thread_pool *p, int count, pchie_job_fn fn, void *ctx) {
    if (p->n == 1 || count == 1) {
        for (int i = 0; i < count; ++i)
            if (!fn(ctx, i)) return false;
        return true;
    }
    p->fn = fn;
    p->ctx = ctx;
    p->count = count;
    atomic_store_explicit(&p->failed, 0, memory_order_relaxed);
    atomic_store_explicit(&p->next, 0, memory_order_relaxed);
    atomic_store_explicit(&p->remaining, p->n - 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&p->gen, 1, memory_order_acq_rel); /* FORK edge */
    run_items(p);
    unsigned spins = 0;
    while (atomic_load_explicit(&p->remaining, memory_order_acquire) != 0) { /* JOIN edge */
        if (++spins < 4096) cpu_relax();
        else yield_now();
    }
    return atomic_load_explicit(&p->failed, memory_order_acquire) == 0;
}
