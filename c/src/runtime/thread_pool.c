/* Bolt PCHIE (C port) - mutex-free worker pool. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Original implementation (C++ ThreadPool): Cortana.
 * Work is split into static ranges (item i -> worker i * n / count, same split as join.c). Each
 * worker records the lowest failing item in its range; after the join the caller reports the
 * lowest index. No fetch_add claim and no first-error CAS. */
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
    Sleep(0);
#else
    struct timespec ts = {0, 50000};
    thrd_sleep(&ts, NULL);
#endif
}

typedef struct worker_arg {
    struct pchie_thread_pool *p;
    int tid;
} worker_arg;

struct pchie_thread_pool {
    int n;
    pc_thread *workers;
    worker_arg *args;
    int n_started;
    pchie_job_fn fn;
    void *ctx;
    int count;
    atomic_int remaining;
    atomic_uint_fast64_t gen;
    atomic_bool stop;
    int *fail_at; /* length n; count means no failure in that range; written by the owner, read after join */
    int first_error; /* -1 after a successful parallel_for; else the lowest failing item */
};

static int range_begin(int count, int n, int tid) { return (int)(((int64_t)count * tid) / n); }
static int range_end(int count, int n, int tid) { return (int)(((int64_t)count * (tid + 1)) / n); }

static void run_range(pchie_thread_pool *p, int tid) {
    const int begin = range_begin(p->count, p->n, tid);
    const int end = range_end(p->count, p->n, tid);
    p->fail_at[tid] = p->count;
    for (int i = begin; i < end; ++i) {
        if (!p->fn(p->ctx, i)) {
            p->fail_at[tid] = i;
            break;
        }
    }
}

static void worker_loop(pchie_thread_pool *p, int tid) {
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
        run_range(p, tid);
        atomic_fetch_sub_explicit(&p->remaining, 1, memory_order_acq_rel);
    }
}
#if defined(_WIN32)
static unsigned __stdcall worker_main(void *arg) {
    worker_arg *a = (worker_arg *)arg;
    worker_loop(a->p, a->tid);
    return 0;
}
#else
static int worker_main(void *arg) {
    worker_arg *a = (worker_arg *)arg;
    worker_loop(a->p, a->tid);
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

static int fold_first_error(pchie_thread_pool *p, int workers) {
    int best = p->count;
    for (int t = 0; t < workers; ++t)
        if (p->fail_at[t] < best) best = p->fail_at[t];
    p->first_error = best < p->count ? best : -1;
    return p->first_error;
}

pchie_thread_pool *pchie_thread_pool_new(int n) {
    pchie_thread_pool *p = (pchie_thread_pool *)calloc(1, sizeof *p);
    if (!p) return NULL;
    p->n = n < 1 ? 1 : n;
    p->first_error = -1;
    atomic_init(&p->remaining, 0);
    atomic_init(&p->gen, 0);
    atomic_init(&p->stop, false);
    p->fail_at = (int *)calloc((size_t)p->n, sizeof(int));
    if (!p->fail_at) {
        free(p);
        return NULL;
    }
    if (p->n > 1) {
        p->workers = (pc_thread *)calloc((size_t)p->n - 1, sizeof(pc_thread));
        p->args = (worker_arg *)calloc((size_t)p->n - 1, sizeof(worker_arg));
        if (!p->workers || !p->args) {
            free(p->workers);
            free(p->args);
            free(p->fail_at);
            free(p);
            return NULL;
        }
    }
    for (int t = 1; t < p->n; ++t) {
        p->args[p->n_started].p = p;
        p->args[p->n_started].tid = t;
#if defined(_WIN32)
        const uintptr_t h = _beginthreadex(NULL, 0, worker_main, &p->args[p->n_started], 0, NULL);
        if (h == 0) {
            pchie_thread_pool_free(p);
            return NULL;
        }
        p->workers[p->n_started++] = (HANDLE)h;
#else
        if (thrd_create(&p->workers[p->n_started], worker_main, &p->args[p->n_started]) != thrd_success) {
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
    free(p->args);
    free(p->fail_at);
    free(p);
}

int pchie_thread_pool_size(const pchie_thread_pool *p) {
    return p->n;
}

int pchie_thread_pool_first_error(const pchie_thread_pool *p) {
    return p->first_error;
}

bool pchie_parallel_for(pchie_thread_pool *p, int count, pchie_job_fn fn, void *ctx) {
    p->fn = fn;
    p->ctx = ctx;
    p->count = count;
    p->first_error = -1;
    if (count <= 0) return true;
    /* Single worker or a single item: run on the caller (the only range). */
    if (p->n == 1 || count == 1) {
        const int n_save = p->n;
        p->n = 1;
        run_range(p, 0);
        p->n = n_save;
        fold_first_error(p, 1);
        return p->first_error < 0;
    }
    for (int t = 0; t < p->n; ++t) p->fail_at[t] = count;
    atomic_store_explicit(&p->remaining, p->n - 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&p->gen, 1, memory_order_acq_rel); /* FORK edge */
    run_range(p, 0);
    unsigned spins = 0;
    while (atomic_load_explicit(&p->remaining, memory_order_acquire) != 0) { /* JOIN edge */
        if (++spins < 4096) cpu_relax();
        else yield_now();
    }
    fold_first_error(p, p->n);
    return p->first_error < 0;
}
