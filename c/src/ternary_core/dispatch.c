/* Bolt PCHIE (C port) - serial and pool dispatchers (port of SerialJobDispatcher / ThreadPool as IJobDispatcher).
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "pchie_c/dispatch.h"

static bool serial_for(void *self, int count, pchie_job_fn fn, void *ctx) {
    (void)self;
    bool ok = true;
    for (int i = 0; i < count; ++i)
        if (!fn(ctx, i)) { ok = false; break; }
    return ok;
}
static int serial_size(void *self) { (void)self; return 1; }
static bool pool_for(void *self, int count, pchie_job_fn fn, void *ctx) {
    return pchie_parallel_for((pchie_thread_pool *)self, count, fn, ctx);
}
static int pool_size(void *self) { return pchie_thread_pool_size((const pchie_thread_pool *)self); }

pchie_dispatcher pchie_serial_dispatcher(void) {
    pchie_dispatcher d = {serial_for, serial_size, 0};
    return d;
}
pchie_dispatcher pchie_pool_dispatcher(pchie_thread_pool *pool) {
    pchie_dispatcher d = {pool_for, pool_size, pool};
    return d;
}
