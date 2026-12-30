/* Bolt PCHIE (C port) - copy-on-write paged KV pools. Port of src/pchie_kv_pools.cpp.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#include "pchie_c/kv_pool.h"
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Checked size_t multiplication for the arena geometry: layers, heads, dim and
 * max_pages all come from model/config input, and an unchecked product wraps
 * silently, so a geometry whose true size exceeds the size_t range was accepted
 * with a wrapped page_floats and an arena far smaller than the geometry claims
 * (GZ-P01). A product that cannot be represented is refused before any
 * allocation, in the same entry-refusal shape as the max_pages guard below. */
static bool mul_size(size_t a, size_t b, size_t *out)
{
	if(b != 0 && a > SIZE_MAX / b) return false;
	*out = a * b;
	return true;
}

bool pchie_kv_pool_init(pchie_kv_pool *p, uint32_t layers, uint32_t kv_heads, uint32_t head_dim, uint32_t max_pages)
{
	memset(p, 0, sizeof *p);
	if(max_pages > (uint32_t)INT32_MAX)
	{ /* the free-list fill below walks page ids as int32_t; refuse before any allocation */
		p->err = "KV pool page count exceeds the int32 range";
		return false;
	}
	p->layers = layers;
	p->heads = kv_heads;
	p->dim = head_dim;
	p->max_pages = max_pages;
	size_t pf = 0;
	if(!mul_size((size_t)layers, 2, &pf) || !mul_size(pf, PCHIE_KV_PAGE_TOKENS, &pf) ||
	   !mul_size(pf, (size_t)kv_heads, &pf) || !mul_size(pf, (size_t)head_dim, &pf))
	{
		p->err = "KV pool page geometry exceeds the size range";
		return false;
	}
	size_t nf = 0;
	if(!mul_size(pf, (size_t)max_pages, &nf) || nf > SIZE_MAX / sizeof(float))
	{
		p->err = "KV pool arena size exceeds the size range";
		return false;
	}
	p->page_floats = pf;
	p->arena = (float *)calloc(nf ? nf : 1, sizeof(float));
	p->refs = (uint32_t *)calloc(max_pages ? max_pages : 1, sizeof(uint32_t));
	p->free_list = (int32_t *)malloc((max_pages ? max_pages : 1) * sizeof(int32_t));
	if(!p->arena || !p->refs || !p->free_list)
	{
		pchie_kv_pool_free(p);
		p->err = "out of memory for the KV pool";
		return false;
	}
	for(int32_t i = (int32_t)max_pages - 1; i >= 0; --i)
		p->free_list[p->n_free++] = i;
	return true;
}
void pchie_kv_pool_free(pchie_kv_pool *p)
{
	free(p->arena);
	free(p->refs);
	free(p->free_list);
	free(p->audit_ids);
	const char *e = p->err;
	memset(p, 0, sizeof *p);
	p->err = e;
}

void pchie_kv_table_init(pchie_kv_table *t)
{
	t->pages = NULL;
	t->n = t->cap = 0;
}
void pchie_kv_table_free(pchie_kv_table *t)
{
	free(t->pages);
	pchie_kv_table_init(t);
}
static bool table_resize(pchie_kv_table *t, size_t n, int32_t fill)
{
	if(n > t->cap)
	{
		size_t nc = t->cap ? t->cap : 8;
		while(nc < n)
			nc *= 2;
		int32_t *q = (int32_t *)realloc(t->pages, nc * sizeof(int32_t));
		if(!q) return false;
		t->pages = q;
		t->cap = nc;
	}
	for(size_t i = t->n; i < n; ++i)
		t->pages[i] = fill;
	t->n = n;
	return true;
}
bool pchie_kv_table_copy(pchie_kv_table *dst, const pchie_kv_table *src)
{
	pchie_kv_table t;
	pchie_kv_table_init(&t);
	if(!table_resize(&t, src->n, -1)) return false;
	if(src->n) memcpy(t.pages, src->pages, src->n * sizeof(int32_t));
	*dst = t;
	return true;
}

static int cmp_desc(const void *a, const void *b)
{
	const int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
	return (x < y) - (x > y);
}
static void resort(pchie_kv_pool *p) { qsort(p->free_list, p->n_free, sizeof(int32_t), cmp_desc); }
static bool checked_ref(pchie_kv_pool *p, int32_t pg)
{
	if(pg < 0 || (uint32_t)pg >= p->max_pages || p->refs[pg] == 0)
	{
		p->err = "KV page is outside the pool or has no live reference";
		return false;
	}
	return true;
}
static int32_t alloc_page(pchie_kv_pool *p)
{
	if(p->n_free == 0)
	{
		p->err = "KV pool exhausted";
		return -1;
	}
	const int32_t pg = p->free_list[--p->n_free];
	p->refs[pg] = 1;
	return pg;
}

/* Occurrence audit over t[from, to): gather the live page ids, sort them, and check each distinct
 * page against the pool, counting repeated ids. AUDIT_FORK requires refs + occurrences to stay
 * within the counter; AUDIT_RELEASE requires refs to cover every occurrence. Nothing is mutated,
 * so a failed audit leaves the pool and the table exactly as they were. */
enum audit_mode
{
	AUDIT_FORK,
	AUDIT_RELEASE
};
static int cmp_asc(const void *a, const void *b)
{
	const int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
	return (x > y) - (x < y);
}
static bool table_audit(pchie_kv_pool *p, const pchie_kv_table *t, size_t from, size_t to, enum audit_mode mode)
{
	if(to > t->n) to = t->n;
	if(from >= to) return true;
	size_t live = 0;
	for(size_t i = from; i < to; ++i)
	{
		const int32_t pg = t->pages[i];
		if(pg == -1) continue;
		if(pg < 0)
		{
			p->err = "KV page id below the released sentinel";
			return false;
		}
		++live;
	}
	if(live == 0) return true;
	/* Pool-owned scratch, grown monotonically (C1, T1-A03): after the first successful audit on
	 * this pool, no audit on it allocates again, which is what makes the two-pool owners' unwind
	 * releases incapable of failing from allocation exhaustion once their preflights have run.
	 * A growth failure is an ordinary preflight failure: nothing has been mutated yet. */
	if(live > p->audit_ids_cap)
	{
		int32_t *ids = (int32_t *)realloc(p->audit_ids, live * sizeof *ids);
		if(!ids)
		{
			p->err = "out of memory auditing a KV page table";
			return false;
		}
		p->audit_ids = ids;
		p->audit_ids_cap = live;
	}
	int32_t *ids = p->audit_ids;
	size_t k = 0;
	for(size_t i = from; i < to; ++i)
		if(t->pages[i] >= 0) ids[k++] = t->pages[i];
	qsort(ids, live, sizeof *ids, cmp_asc);
	bool ok = true;
	for(size_t i = 0; i < live && ok;)
	{
		size_t j = i + 1;
		while(j < live && ids[j] == ids[i])
			++j;
		const int32_t pg = ids[i];
		const size_t occ = j - i;
		if((uint32_t)pg >= p->max_pages || p->refs[pg] == 0)
		{
			p->err = "KV page is outside the pool or has no live reference";
			ok = false;
		}
		else if(mode == AUDIT_FORK && (uint64_t)p->refs[pg] + (uint64_t)occ > (uint64_t)UINT32_MAX)
		{
			p->err = "KV ref count overflow";
			ok = false;
		}
		else if(mode == AUDIT_RELEASE && (uint64_t)p->refs[pg] < (uint64_t)occ)
		{
			p->err = "KV page has fewer references than the table holds";
			ok = false;
		}
		i = j;
	}
	return ok;
}
bool pchie_kv_table_validate(pchie_kv_pool *p, const pchie_kv_table *t)
{
	return table_audit(p, t, 0, t->n, AUDIT_RELEASE);
}

bool pchie_kv_fork(pchie_kv_pool *p, const pchie_kv_table *parent, pchie_kv_table *out)
{
	/* Preflight the whole parent table, cumulative reference delta included, before copying or
	 * taking a single reference: a failed fork takes no references at all. (The C++ fork left the
	 * references already taken when a later page failed; that divergence is intentional, see the
	 * header's error contract.) */
	if(!table_audit(p, parent, 0, parent->n, AUDIT_FORK)) return false;
	pchie_kv_table t;
	if(!pchie_kv_table_copy(&t, parent))
	{
		p->err = "out of memory for a KV page table";
		return false;
	}
	for(size_t i = 0; i < t.n; ++i)
		if(t.pages[i] >= 0) p->refs[t.pages[i]]++;
	*out = t;
	return true;
}

/* Release logical pages [from, to) of t; the range is audited before anything is dropped, so a
 * failure mutates nothing. The free list is sorted once at the end. */
static bool drop_range(pchie_kv_pool *p, pchie_kv_table *t, size_t from, size_t to)
{
	if(!table_audit(p, t, from, to, AUDIT_RELEASE)) return false;
	bool dirty = false;
	const size_t end = to < t->n ? to : t->n;
	for(size_t lp = from; lp < end; ++lp)
	{
		int32_t *pg = &t->pages[lp];
		if(*pg < 0) continue;
		if(--p->refs[*pg] == 0)
		{
			p->free_list[p->n_free++] = *pg;
			dirty = true;
		}
		*pg = -1;
	}
	if(dirty) resort(p);
	return true;
}
bool pchie_kv_release(pchie_kv_pool *p, pchie_kv_table *t)
{
	if(!drop_range(p, t, 0, t->n)) return false;
	t->n = 0;
	return true;
}
bool pchie_kv_trim_before(pchie_kv_pool *p, pchie_kv_table *t, uint32_t first_needed)
{
	return drop_range(p, t, 0, first_needed / PCHIE_KV_PAGE_TOKENS); /* pages < last_dead are fully dead */
}
bool pchie_kv_truncate(pchie_kv_pool *p, pchie_kv_table *t, uint32_t n_tokens)
{
	const size_t keep = ((size_t)n_tokens + PCHIE_KV_PAGE_TOKENS - 1) / PCHIE_KV_PAGE_TOKENS;
	if(!drop_range(p, t, keep, t->n)) return false;
	if(t->n > keep) t->n = keep;
	return true;
}

static bool ensure_private(pchie_kv_pool *p, pchie_kv_table *t, uint32_t pos)
{
	const uint32_t lp = pos / PCHIE_KV_PAGE_TOKENS;
	/* A hard ceiling on the page table: 2^20 pages = 16M tokens; refuses a wild position. */
	if(lp >= (1u << 20))
	{
		p->err = "KV position exceeds the page-table ceiling";
		return false;
	}
	/* Failure-atomic preparation (GZ-P02): the resize below commits the new
	 * logical length before the page acquisition that can fail, so the length
	 * is remembered here and handed back on that failure path; a failed write
	 * leaves the logical table exactly as it was. The entries the resize
	 * filled are the released sentinel, so restoring the length restores the
	 * whole logical state; the grown capacity is not logical state. */
	const size_t n_before = t->n;
	if(t->n <= lp && !table_resize(t, (size_t)lp + 1, -1))
	{
		p->err = "out of memory for a KV page table";
		return false;
	}
	int32_t *pg = &t->pages[lp];
	if(*pg < 0)
	{
		const int32_t np = alloc_page(p);
		if(np < 0)
		{
			t->n = n_before;
			return false;
		}
		*pg = np;
		return true;
	}
	if(!checked_ref(p, *pg)) return false;
	if(p->refs[*pg] > 1)
	{ /* copy-on-write */
		const int32_t np = alloc_page(p);
		if(np < 0) return false;
		memcpy(&p->arena[(size_t)np * p->page_floats], &p->arena[(size_t)*pg * p->page_floats],
			   p->page_floats * sizeof(float));
		if(p->on_copy && !p->on_copy(p->on_copy_ctx, *pg, np))
		{
			p->refs[np] = 0;
			p->free_list[p->n_free++] = np;
			resort(p);
			p->err = "KV copy-on-write mirror copy failed";
			return false;
		}
		p->refs[*pg]--;
		++p->cow_copies;
		*pg = np;
	}
	if(p->refs[*pg] != 1) ++p->overwrite_violations; /* a write must only ever hit a private page */
	return true;
}

size_t pchie_kv_elem_offset(const pchie_kv_pool *p, uint32_t layer, uint32_t pos, bool v)
{
	const uint32_t slot = pos % PCHIE_KV_PAGE_TOKENS;
	return (((size_t)layer * 2 + (v ? 1 : 0)) * PCHIE_KV_PAGE_TOKENS + slot) * p->heads * p->dim;
}
int32_t pchie_kv_page_of(const pchie_kv_table *t, uint32_t pos)
{
	const uint32_t lp = pos / PCHIE_KV_PAGE_TOKENS;
	if(lp >= t->n) return -1; /* the released sentinel: no page at this position */
	return t->pages[lp];
}
static float *kv_write(pchie_kv_pool *p, pchie_kv_table *t, uint32_t layer, uint32_t pos, bool v)
{
	if(layer >= p->layers)
	{
		p->err = "KV write outside the layer range";
		return NULL;
	}
	if(!ensure_private(p, t, pos)) return NULL;
	return &p->arena[(size_t)t->pages[pos / PCHIE_KV_PAGE_TOKENS] * p->page_floats +
					 pchie_kv_elem_offset(p, layer, pos, v)];
}
float *pchie_kv_k_write(pchie_kv_pool *p, pchie_kv_table *t, uint32_t layer, uint32_t pos)
{
	return kv_write(p, t, layer, pos, false);
}
float *pchie_kv_v_write(pchie_kv_pool *p, pchie_kv_table *t, uint32_t layer, uint32_t pos)
{
	return kv_write(p, t, layer, pos, true);
}
static const float *
kv_read(const pchie_kv_pool *p, const pchie_kv_table *t, uint32_t layer, uint32_t pos, bool v, const char **err)
{
	if(layer >= p->layers || pos / PCHIE_KV_PAGE_TOKENS >= t->n)
	{
		if(err) *err = PCHIE_KV_POOL_ERR_KV_READ_OUTSIDE_THE_LAYER_OR_PAGE_TABLE;
		return NULL;
	}
	const int32_t pg = t->pages[pos / PCHIE_KV_PAGE_TOKENS];
	if(pg < 0 || (uint32_t)pg >= p->max_pages || p->refs[pg] == 0)
	{
		if(err) *err = PCHIE_KV_POOL_ERR_KV_PAGE_IS_OUTSIDE_THE_POOL_OR_HAS_NO_LIVE_REFERENCE;
		return NULL;
	}
	return p->arena + (size_t)pg * p->page_floats + pchie_kv_elem_offset(p, layer, pos, v);
}
const float *
pchie_kv_k_read(const pchie_kv_pool *p, const pchie_kv_table *t, uint32_t layer, uint32_t pos, const char **err)
{
	return kv_read(p, t, layer, pos, false, err);
}
const float *
pchie_kv_v_read(const pchie_kv_pool *p, const pchie_kv_table *t, uint32_t layer, uint32_t pos, const char **err)
{
	return kv_read(p, t, layer, pos, true, err);
}

uint32_t pchie_kv_live_pages(const pchie_kv_pool *p) { return p->max_pages - p->n_free; }
uint64_t pchie_kv_page_checksum(const pchie_kv_pool *p, int32_t page)
{
	if(page < 0 || (uint32_t)page >= p->max_pages) return PCHIE_KV_PAGE_CHECKSUM_INVALID;
	uint64_t h = 14695981039346656037ULL;
	const float *f = &p->arena[(size_t)page * p->page_floats];
	for(size_t i = 0; i < p->page_floats; ++i)
	{
		uint32_t u;
		memcpy(&u, &f[i], 4);
		h ^= u;
		h *= 1099511628211ULL;
	}
	return h;
}
uint32_t pchie_kv_table_live(const pchie_kv_table *t)
{
	uint32_t n = 0;
	for(size_t i = 0; i < t->n; ++i)
		if(t->pages[i] >= 0) ++n;
	return n;
}
