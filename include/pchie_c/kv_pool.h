/* Bolt PCHIE (C port) - split copy-on-write paged KV pools for Gemma 4. Port of pchie_kv_pools.h/.cpp.
 *
 * A page holds 16 tokens of K and V (fp32) for every layer in its pool, so one page table per branch per
 * pool is enough. Forking shares pages (ref count + 1); the first write into a shared page copies it (CoW).
 * The C++ exceptions become false/NULL returns with the same message in pool->err.
 *
 * Error contract (T1, PCH Upgrade Packet item 1; this intentionally diverges from the C++ original):
 * fork, release, trim and truncate are failure-atomic. Each one preflights the whole table (sentinels,
 * ranges, live counts, and the cumulative reference delta, counting repeated page ids) before it
 * mutates anything, so a failed call leaves the pool and the table exactly as they were. Write
 * preparation carries the same guarantee (GZ-P02): growing the logical table is the first step of
 * preparing a write, so when the page acquisition after it fails, the grown length is handed back
 * and a failed k_write or v_write likewise leaves the pool and the table exactly as they were. The C++
 * fork, by contrast, left the references it had already taken when a later page failed, and its
 * release could stop part way through a table; both behaviors are defects this port no longer keeps.
 *
 * Thread contract (fix run 2026-12-22, review N3): a pool is NOT thread-safe. All calls on one
 * pool, including the audit scratch the T1 checks store on the pool object, belong on a single
 * coordinator thread, the same contract the chain header states for its own state.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_KV_POOL_H
#define PCHIE_C_KV_POOL_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_KV_POOL_ERR_KV_PAGE_IS_OUTSIDE_THE_POOL_OR_HAS_NO_LIVE_REFERENCE                                         \
	"KV page is outside the pool or has no live reference"
#define PCHIE_KV_POOL_ERR_KV_READ_OUTSIDE_THE_LAYER_OR_PAGE_TABLE "KV read outside the layer or page table"
#include "pchie_c/common.h"

#define PCHIE_KV_PAGE_TOKENS 16u
/* Sentinel returned by pchie_kv_page_checksum for a page id outside [0, max_pages): no valid page
 * checksum is read for such an id, and callers must treat this value as "no such page", never as
 * the checksum of a real page. */
#define PCHIE_KV_PAGE_CHECKSUM_INVALID 0ULL

typedef struct pchie_kv_table
{					/* one branch's view of the pool */
	int32_t *pages; /* logical page -> physical page (-1 = released) */
	size_t n, cap;
} pchie_kv_table;

/* Called after a CoW copy (src page -> dst page) so a mirror arena (GPU) can copy too. Returning false
 * undoes the copy and fails the write (the C++ hook threw). */
typedef bool (*pchie_kv_copy_hook)(void *ctx, int32_t src, int32_t dst);

typedef struct pchie_kv_pool
{
	uint32_t layers, heads, dim, max_pages;
	size_t page_floats;
	float *arena;
	uint32_t *refs;
	int32_t *free_list; /* descending; the last entry is the lowest id */
	uint32_t n_free;
	uint64_t cow_copies, overwrite_violations;
	pchie_kv_copy_hook on_copy;
	void *on_copy_ctx;
	const char *err; /* static text of the last failure */
	/* Occurrence-audit scratch (C1, T1-A03). The audit sorts a copy of a table's live page ids;
	 * it used to malloc that copy on every call, which left one allocation inside the unwind
	 * releases of the two-pool owners, after their preflights had already succeeded: under
	 * allocation exhaustion a release could fail mid-unwind and strand references. The scratch
	 * is pool-owned, grows monotonically and is never shrunk, so the first successful audit on a
	 * pool sizes it for every table the pool can hold, and every later audit on that pool is
	 * allocation-free. An audit that cannot grow the scratch still fails before any mutation,
	 * like every audit failure. Freed by pchie_kv_pool_free. */
	int32_t *audit_ids;
	size_t audit_ids_cap;
} pchie_kv_pool;

bool pchie_kv_pool_init(pchie_kv_pool *p, uint32_t layers, uint32_t kv_heads, uint32_t head_dim, uint32_t max_pages);
void pchie_kv_pool_free(pchie_kv_pool *p);

void pchie_kv_table_init(pchie_kv_table *t);
void pchie_kv_table_free(pchie_kv_table *t); /* frees the array only (no page references) */
/* A plain copy of the table, no references taken (the C++ read-only Branch copy).
 * The destination is overwritten without releasing whatever it held; pass a fresh or
 * already-released table. */
bool pchie_kv_table_copy(pchie_kv_table *dst, const pchie_kv_table *src);
/* True when every entry of t is the released sentinel or a live page whose reference count covers
 * every occurrence of that page in t. Mutates nothing; the checked preflight the two-pool owners
 * run before a commit that must not fail part way. */
bool pchie_kv_table_validate(pchie_kv_pool *p, const pchie_kv_table *t);

bool pchie_kv_fork(pchie_kv_pool *p,
				   const pchie_kv_table *parent,
				   pchie_kv_table *out); /* share every live page; failure takes no references */
bool pchie_kv_release(pchie_kv_pool *p, pchie_kv_table *t);
/* Pointers for writing token pos of layer (CoW on first write to a shared page). NULL on failure. */
float *pchie_kv_k_write(pchie_kv_pool *p, pchie_kv_table *t, uint32_t layer, uint32_t pos);
float *pchie_kv_v_write(pchie_kv_pool *p, pchie_kv_table *t, uint32_t layer, uint32_t pos);
/* NULL (and *err set to a static message) when outside the layer or page table. Reads carry the
 * same single-coordinator contract as every other call on the pool (see the thread contract above). */
const float *
pchie_kv_k_read(const pchie_kv_pool *p, const pchie_kv_table *t, uint32_t layer, uint32_t pos, const char **err);
const float *
pchie_kv_v_read(const pchie_kv_pool *p, const pchie_kv_table *t, uint32_t layer, uint32_t pos, const char **err);
/* Drop pages that hold only positions < first_needed (sliding window ring cap). */
bool pchie_kv_trim_before(pchie_kv_pool *p, pchie_kv_table *t, uint32_t first_needed);
/* Keep only the pages holding positions < n_tokens (step back / fork at an earlier node). */
bool pchie_kv_truncate(pchie_kv_pool *p, pchie_kv_table *t, uint32_t n_tokens);

uint32_t pchie_kv_live_pages(const pchie_kv_pool *p);
/* FNV over the page's float bits; PCHIE_KV_PAGE_CHECKSUM_INVALID for a page outside [0, max_pages). */
uint64_t pchie_kv_page_checksum(const pchie_kv_pool *p, int32_t page);
uint32_t pchie_kv_table_live(const pchie_kv_table *t);
/* Float offset of (layer, token slot inside its page, K or V) within one page. */
size_t pchie_kv_elem_offset(const pchie_kv_pool *p, uint32_t layer, uint32_t pos, bool v);
int32_t pchie_kv_page_of(const pchie_kv_table *t, uint32_t pos);

#endif
