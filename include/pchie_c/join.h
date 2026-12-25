/* Bolt PCHIE (C port) - the join-order invariant and the fork/join dispatcher. Port of DeterministicJoin.h and
 * JoinJobDispatcher.h. A published combine of parallel work is a fold by STABLE WORK IDENTITY, never by arrival
 * order: workers deposit (work_id, value) into their own slot in any order; after the phase boundary the
 * coordinator folds in ascending work_id. Duplicate, missing and out-of-range ids fail closed.
 * The template becomes a byte-slot store (elem_size bytes per slot); the fold is the caller's loop over
 * pchie_det_join_slot(j, i) for i = 0..count-1 after pchie_det_join_fold_ready() returns true.
 * The dispatcher spawns its threads per parallel_for (thread join is the phase boundary): static ranges
 * [count*t/n, count*(t+1)/n), 1..16 workers; an item returning false ends its worker's range and the call
 * returns false after every thread is joined (the C++ rethrow of the first worker exception).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_JOIN_H
#define PCHIE_C_JOIN_H
#include "pchie_c/dispatch.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct
{
	uint8_t *slots;
	atomic_uchar *filled;
	atomic_uchar *claimed;
	size_t count, elem_size;
	atomic_bool out_of_range, duplicate;
} pchie_det_join;

bool pchie_det_join_init(pchie_det_join *j, size_t count, size_t elem_size);
void pchie_det_join_free(pchie_det_join *j);
/* One deposit per id, from any thread. An atomic exchange on the separate claimed flag detects
 * duplicates; the payload is copied first and only then published by a release store on filled,
 * so a reader that acquire-loads filled as set never sees a partial payload (D-003). */
bool pchie_det_join_deposit(pchie_det_join *j, uint64_t work_id, const void *value);
bool pchie_det_join_complete(const pchie_det_join *j);
/* Coordinator, after the phase boundary. False with *err ("work id out of range", "duplicate work id",
 * "missing work id N" in err_buf) when the fold must not run. */
bool pchie_det_join_fold_ready(const pchie_det_join *j, char *err_buf, size_t err_cap);
const void *pchie_det_join_slot(const pchie_det_join *j, size_t i);

#define PCHIE_JOIN_MAX_WORKERS 16
typedef struct
{
	int workers;
} pchie_join_dispatcher;
/* False for workers outside 1..16 (the C++ throws invalid_argument). */
bool pchie_join_dispatcher_init(pchie_join_dispatcher *d, int workers);
bool pchie_join_parallel_for(pchie_join_dispatcher *d, int count, pchie_job_fn fn, void *ctx);
pchie_dispatcher pchie_join_dispatcher_as(pchie_join_dispatcher *d);
#endif
