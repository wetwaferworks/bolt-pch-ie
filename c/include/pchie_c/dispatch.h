/* Bolt PCHIE (C port) - the job hook at the model runtime boundary (port of IJobDispatcher, SerialJobDispatcher).
 * parallel_for runs fn(ctx, 0..count-1); the serial dispatcher runs them in increasing index order. A thread pool
 * dispatcher wraps pchie_thread_pool. fn returns false to fail the phase (the C++ exception path).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_DISPATCH_H
#define PCHIE_C_DISPATCH_H
#include "pchie_c/thread_pool.h"

typedef struct pchie_dispatcher {
    bool (*parallel_for)(void *self, int count, pchie_job_fn fn, void *ctx);
    int (*size)(void *self);
    void *self;
} pchie_dispatcher;

static inline bool pchie_dispatch(const pchie_dispatcher *d, int count, pchie_job_fn fn, void *ctx) {
    if (!d) {
        bool ok = true;
        for (int i = 0; i < count; ++i)
            if (!fn(ctx, i)) { ok = false; break; }
        return ok;
    }
    return d->parallel_for(d->self, count, fn, ctx);
}
/* A dispatcher that runs every item on the caller, in order (SerialJobDispatcher). */
pchie_dispatcher pchie_serial_dispatcher(void);
/* A dispatcher over a pool (the pool must outlive it). */
pchie_dispatcher pchie_pool_dispatcher(pchie_thread_pool *pool);
#endif
