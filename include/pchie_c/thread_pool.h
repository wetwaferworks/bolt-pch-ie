/* Bolt PCHIE (C port) - fixed-size mutex-free worker pool (port of ThreadPool in pchie_gemma4.cpp).
 * parallel_for hands out items; each output element is produced by exactly one thread with a fixed
 * inner order, so results never depend on the thread count. C11 atomics and plain threads only
 * (C11 <threads.h> on POSIX, the Win32 thread API under mingw, which has no <threads.h>).
 *   FORK edge : the caller writes fn/ctx/count/remaining, then publishes a new generation
 *               (acq_rel RMW); workers acquire-load the generation.
 *   PHASE     : static ranges, worker t owns [count*t/n, count*(t+1)/n). No fetch_add claim.
 *   JOIN edge : each worker does an acq_rel decrement of remaining; the caller acquire-loads until 0.
 *   Idle      : spin (pause) -> yield -> 50 us sleep backoff. Nothing is held across any wait.
 * The C++ exception path becomes per-worker failure slots: a worker stops at the first false in its
 * range and records that item index; after the join, parallel_for reports the lowest index (or -1)
 * and returns false if any slot failed.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_THREAD_POOL_H
#define PCHIE_C_THREAD_POOL_H
#include "pchie_c/common.h"

typedef bool (*pchie_job_fn)(void *ctx, int i);
typedef struct pchie_thread_pool pchie_thread_pool;

/* n < 1 is treated as 1 (the caller is the only thread). NULL when a thread cannot be started. */
pchie_thread_pool *pchie_thread_pool_new(int n);
void pchie_thread_pool_free(pchie_thread_pool *p);
int pchie_thread_pool_size(const pchie_thread_pool *p);
/* Caller contract (D-002): one caller thread at a time per pool. pchie_parallel_for must not be
 * called concurrently on the same pool from two caller threads, and must not be nested: a job
 * running under pchie_parallel_for must not call pchie_parallel_for on the same pool.
 * pchie_thread_pool_free may only be called when no pchie_parallel_for is in flight on the pool.
 * The pool carries no interlock for these cases; concurrent or nested calls overwrite the
 * in-flight job state and are out of contract. */
/* Runs fn(ctx, i) for i in [0, count). False if any item returned false. */
bool pchie_parallel_for(pchie_thread_pool *p, int count, pchie_job_fn fn, void *ctx);
/* After pchie_parallel_for: the lowest failing item index, or -1 if every item returned true. */
int pchie_thread_pool_first_error(const pchie_thread_pool *p);

#endif
