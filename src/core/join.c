/* Bolt PCHIE (C port) - DeterministicJoin and JoinJobDispatcher (see pchie_c/join.h).
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "pchie_c/join.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <process.h>
#include <windows.h>
#else
#include <threads.h>
#endif

bool pchie_det_join_init(pchie_det_join *j, size_t count, size_t elem_size)
{
	memset(j, 0, sizeof *j);
	j->count = count;
	j->elem_size = elem_size;
	if(count > SIZE_MAX / sizeof(atomic_uchar) || (elem_size && count > SIZE_MAX / elem_size)) return false;
	j->slots = (uint8_t *)calloc(count ? count : 1, elem_size ? elem_size : 1);
	j->filled = (atomic_uchar *)malloc((count ? count : 1) * sizeof(atomic_uchar));
	j->claimed = (atomic_uchar *)malloc((count ? count : 1) * sizeof(atomic_uchar));
	atomic_init(&j->out_of_range, false);
	atomic_init(&j->duplicate, false);
	if(!j->slots || !j->filled || !j->claimed)
	{
		pchie_det_join_free(j);
		return false;
	}
	for(size_t i = 0; i < count; ++i)
	{
		atomic_init(&j->filled[i], 0);
		atomic_init(&j->claimed[i], 0);
	}
	return true;
}
void pchie_det_join_free(pchie_det_join *j)
{
	free(j->slots);
	free((void *)j->filled);
	free((void *)j->claimed);
	j->slots = NULL;
	j->filled = NULL;
	j->claimed = NULL;
}
bool pchie_det_join_deposit(pchie_det_join *j, uint64_t work_id, const void *value)
{
	if(work_id >= j->count)
	{
		atomic_store_explicit(&j->out_of_range, true, memory_order_relaxed);
		return false;
	}
	if(atomic_exchange_explicit(&j->claimed[work_id], 1, memory_order_acq_rel))
	{
		atomic_store_explicit(&j->duplicate, true, memory_order_relaxed);
		return false;
	}
	memcpy(j->slots + (size_t)work_id * j->elem_size, value, j->elem_size);
	atomic_store_explicit(&j->filled[work_id], 1, memory_order_release);
	return true;
}
bool pchie_det_join_complete(const pchie_det_join *j)
{
	pchie_det_join *m = (pchie_det_join *)j;
	if(atomic_load_explicit(&m->out_of_range, memory_order_relaxed) ||
	   atomic_load_explicit(&m->duplicate, memory_order_relaxed))
		return false;
	for(size_t i = 0; i < j->count; ++i)
		if(!atomic_load_explicit(&m->filled[i], memory_order_acquire)) return false;
	return true;
}
bool pchie_det_join_fold_ready(const pchie_det_join *j, char *err, size_t cap)
{
	pchie_det_join *m = (pchie_det_join *)j;
	if(atomic_load_explicit(&m->out_of_range, memory_order_relaxed))
	{
		if(cap) snprintf(err, cap, "work id out of range");
		return false;
	}
	if(atomic_load_explicit(&m->duplicate, memory_order_relaxed))
	{
		if(cap) snprintf(err, cap, "duplicate work id");
		return false;
	}
	for(size_t i = 0; i < j->count; ++i)
		if(!atomic_load_explicit(&m->filled[i], memory_order_acquire))
		{
			if(cap) snprintf(err, cap, "missing work id %zu", i);
			return false;
		}
	return true;
}
const void *pchie_det_join_slot(const pchie_det_join *j, size_t i) { return j->slots + i * j->elem_size; }

bool pchie_join_dispatcher_init(pchie_join_dispatcher *d, int workers)
{
	if(workers <= 0 || workers > PCHIE_JOIN_MAX_WORKERS)
	{
		d->workers = 0;
		return false;
	}
	d->workers = workers;
	return true;
}

typedef struct
{
	pchie_job_fn fn;
	void *ctx;
	int begin, end;
	bool ok;
} join_range;
static void run_range(join_range *r)
{
	r->ok = true;
	for(int i = r->begin; i < r->end; ++i)
		if(!r->fn(r->ctx, i))
		{
			r->ok = false;
			return;
		}
}
#if defined(_WIN32)
static unsigned __stdcall range_main(void *p)
{
	run_range((join_range *)p);
	return 0;
}
#else
static int range_main(void *p)
{
	run_range((join_range *)p);
	return 0;
}
#endif

bool pchie_join_parallel_for(pchie_join_dispatcher *d, int count, pchie_job_fn fn, void *ctx)
{
	if(d->workers <= 0) return false;
	if(count <= 0) return true;
	if(d->workers == 1 || count == 1)
	{
		for(int i = 0; i < count; ++i)
			if(!fn(ctx, i)) return false;
		return true;
	}
	const int n = d->workers < count ? d->workers : count;
	join_range r[PCHIE_JOIN_MAX_WORKERS];
#if defined(_WIN32)
	HANDLE th[PCHIE_JOIN_MAX_WORKERS];
#else
	thrd_t th[PCHIE_JOIN_MAX_WORKERS];
#endif
	bool started[PCHIE_JOIN_MAX_WORKERS] = {false};
	bool spawn_ok = true;
	for(int t = 0; t < n; ++t)
	{
		r[t].fn = fn;
		r[t].ctx = ctx;
		r[t].begin = (int)(((int64_t)count * t) / n);
		r[t].end = (int)(((int64_t)count * (t + 1)) / n);
		r[t].ok = true;
#if defined(_WIN32)
		th[t] = (HANDLE)_beginthreadex(NULL, 0, range_main, &r[t], 0, NULL);
		started[t] = th[t] != 0;
#else
		started[t] = thrd_create(&th[t], range_main, &r[t]) == thrd_success;
#endif
		if(!started[t])
		{
			spawn_ok = false;
			break;
		}
	}
	for(int t = 0; t < n; ++t)
	{
		if(!started[t]) continue;
#if defined(_WIN32)
		WaitForSingleObject(th[t], INFINITE);
		CloseHandle(th[t]);
#else
		thrd_join(th[t], NULL);
#endif
	}
	if(!spawn_ok) return false; /* the C++ joins what started and rethrows the spawn failure */
	for(int t = 0; t < n; ++t)
		if(!r[t].ok) return false;
	return true;
}
static bool jd_pf(void *self, int count, pchie_job_fn fn, void *ctx)
{
	return pchie_join_parallel_for((pchie_join_dispatcher *)self, count, fn, ctx);
}
static int jd_size(void *self) { return ((pchie_join_dispatcher *)self)->workers; }
pchie_dispatcher pchie_join_dispatcher_as(pchie_join_dispatcher *d)
{
	pchie_dispatcher o = {jd_pf, jd_size, d};
	return o;
}
