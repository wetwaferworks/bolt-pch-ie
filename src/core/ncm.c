/* Bolt PCHIE (C port) - NCM concepts, candidate generator, method binder and span trie. */
#include "pchie_c/ncm.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *dup_str(const char *s)
{
	if(!s) s = "";
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if(p) memcpy(p, s, n + 1);
	return p;
}

bool pchie_ncm_concept_make(
	pchie_ncm_concept *c, uint32_t id, const char *name, const int32_t *tokens, size_t n, double score)
{
	memset(c, 0, sizeof *c);
	c->id = id;
	c->score = score;
	c->name = dup_str(name);
	if(!c->name) return false;
	if(n)
	{
		c->tokens = malloc(n * sizeof *c->tokens);
		if(!c->tokens)
		{
			free(c->name);
			c->name = NULL;
			return false;
		}
		memcpy(c->tokens, tokens, n * sizeof *c->tokens);
	}
	c->n_tokens = n;
	return true;
}
bool pchie_ncm_concept_copy(pchie_ncm_concept *dst, const pchie_ncm_concept *src)
{
	return pchie_ncm_concept_make(dst, src->id, src->name, src->tokens, src->n_tokens, src->score);
}
void pchie_ncm_concept_free(pchie_ncm_concept *c)
{
	free(c->name);
	free(c->tokens);
	memset(c, 0, sizeof *c);
}
bool pchie_ncm_concept_equal(const pchie_ncm_concept *a, const pchie_ncm_concept *b)
{
	if(a->id != b->id || a->n_tokens != b->n_tokens || a->score != b->score) return false;
	if(strcmp(a->name ? a->name : "", b->name ? b->name : "") != 0) return false;
	return a->n_tokens == 0 || memcmp(a->tokens, b->tokens, a->n_tokens * sizeof *a->tokens) == 0;
}

void pchie_ncm_list_init(pchie_ncm_list *l) { memset(l, 0, sizeof *l); }
void pchie_ncm_list_clear(pchie_ncm_list *l)
{
	for(size_t i = 0; i < l->n; ++i)
		pchie_ncm_concept_free(&l->v[i]);
	l->n = 0;
}
void pchie_ncm_list_free(pchie_ncm_list *l)
{
	pchie_ncm_list_clear(l);
	free(l->v);
	memset(l, 0, sizeof *l);
}
static bool list_reserve(pchie_ncm_list *l, size_t n)
{
	if(n <= l->cap) return true;
	size_t c = l->cap ? l->cap : 8;
	while(c < n)
		c *= 2;
	pchie_ncm_concept *p = realloc(l->v, c * sizeof *p);
	if(!p) return false;
	l->v = p;
	l->cap = c;
	return true;
}
bool pchie_ncm_list_push(pchie_ncm_list *l, const pchie_ncm_concept *c)
{
	if(!list_reserve(l, l->n + 1)) return false;
	if(!pchie_ncm_concept_copy(&l->v[l->n], c)) return false;
	++l->n;
	return true;
}
bool pchie_ncm_list_append(pchie_ncm_list *dst, const pchie_ncm_concept *v, size_t n)
{
	for(size_t i = 0; i < n; ++i)
		if(!pchie_ncm_list_push(dst, &v[i])) return false;
	return true;
}
bool pchie_ncm_list_copy(pchie_ncm_list *dst, const pchie_ncm_list *src)
{
	pchie_ncm_list_clear(dst);
	return pchie_ncm_list_append(dst, src->v, src->n);
}
bool pchie_ncm_list_equal(const pchie_ncm_list *a, const pchie_ncm_list *b)
{
	if(a->n != b->n) return false;
	for(size_t i = 0; i < a->n; ++i)
		if(!pchie_ncm_concept_equal(&a->v[i], &b->v[i])) return false;
	return true;
}

/* ---- candidate generator ---- */
void pchie_ncm_gen_init(pchie_ncm_gen *g) { pchie_ncm_list_init(&g->items); }
void pchie_ncm_gen_free(pchie_ncm_gen *g) { pchie_ncm_list_free(&g->items); }
void pchie_ncm_gen_clear(pchie_ncm_gen *g) { pchie_ncm_list_clear(&g->items); }
bool pchie_ncm_accept(const pchie_ncm_concept *c)
{
	if(c->n_tokens == 0 || c->n_tokens > PCHIE_NCM_MAX_SPAN) return false;
	return !isnan(c->score);
}

typedef struct
{
	pchie_ncm_concept c;
	size_t idx;
} sort_item;
static int cmp_item(const void *pa, const void *pb)
{
	const sort_item *a = pa, *b = pb;
	if(a->c.score != b->c.score) return a->c.score > b->c.score ? -1 : 1;
	if(a->c.id != b->c.id) return a->c.id < b->c.id ? -1 : 1;
	return a->idx < b->idx ? -1 : (a->idx > b->idx);
}
/* std::stable_sort(score desc, id asc) == qsort with the original index as the last key. */
static bool sort_now(pchie_ncm_list *l)
{
	if(l->n < 2) return true;
	sort_item *t = malloc(l->n * sizeof *t);
	if(!t) return false;
	for(size_t i = 0; i < l->n; ++i)
	{
		t[i].c = l->v[i];
		t[i].idx = i;
	}
	qsort(t, l->n, sizeof *t, cmp_item);
	for(size_t i = 0; i < l->n; ++i)
		l->v[i] = t[i].c;
	free(t);
	return true;
}
bool pchie_ncm_gen_add(pchie_ncm_gen *g, const pchie_ncm_concept *c)
{
	if(!pchie_ncm_accept(c)) return false;
	if(!pchie_ncm_list_push(&g->items, c)) return false;
	return sort_now(&g->items);
}
bool pchie_ncm_gen_propose_from_logits(pchie_ncm_gen *g, const float *logits, size_t n, int max_candidates)
{
	pchie_ncm_list_clear(&g->items);
	const size_t n_ok = n > (size_t)INT32_MAX ? (size_t)INT32_MAX + 1 : n;
	if(!list_reserve(&g->items, n_ok)) return false;
	for(size_t i = 0; i < n_ok; ++i)
	{
		if(isnan(logits[i])) continue;
		pchie_ncm_concept *c = &g->items.v[g->items.n];
		/* name "" and tokens {i}: built in place (no extra copy) */
		int32_t tok = (int32_t)i;
		if(!pchie_ncm_concept_make(c, (uint32_t)i, "", &tok, 1, (double)logits[i])) return false;
		++g->items.n;
	}
	if(!sort_now(&g->items)) return false;
	if(max_candidates > 0 && g->items.n > (size_t)max_candidates)
	{
		for(size_t i = (size_t)max_candidates; i < g->items.n; ++i)
			pchie_ncm_concept_free(&g->items.v[i]);
		g->items.n = (size_t)max_candidates;
	}
	return true;
}

/* ---- method binder ---- */
void pchie_ncm_binder_init(pchie_ncm_binder *b) { pchie_ncm_list_init(&b->concepts); }
void pchie_ncm_binder_free(pchie_ncm_binder *b) { pchie_ncm_list_free(&b->concepts); }
bool pchie_htn_condition_contradictory(const pchie_htn_condition *c)
{
	if(!c) return false;
	for(size_t i = 0; i < c->n_require; ++i)
		for(size_t j = 0; j < c->n_forbid; ++j)
			if(c->require[i] == c->forbid[j]) return true;
	return false;
}
static const pchie_ncm_concept *binder_find(const pchie_ncm_binder *b, uint32_t id)
{
	for(size_t i = 0; i < b->concepts.n; ++i)
		if(b->concepts.v[i].id == id) return &b->concepts.v[i];
	return NULL;
}
/* Validation stage for pchie_ncm_bind: every guard, in the original order, with the
 * original messages. On success it also reports the derived ids and lookups the
 * binding stage needs, so no check runs twice and no effect is reordered. */
static bool ncm_bind_validate(pchie_ncm_binder *b,
							  pchie_htn_domain *d,
							  const pchie_ncm_concept *c,
							  uint32_t head_task_id,
							  const pchie_htn_condition *pre,
							  const char **err,
							  uint32_t *tid_out,
							  uint32_t *mid_out,
							  const pchie_htn_task **existing_out,
							  const pchie_ncm_concept **known_out,
							  char tname[PCHIE_NCM_TNAME_CAP])
{
	if(c->n_tokens == 0 || c->n_tokens > PCHIE_NCM_MAX_SPAN)
	{
		*err = PCHIE_NCM_ERR_SPAN_LENGTH;
		return false;
	}
	if(isnan(c->score))
	{
		*err = PCHIE_NCM_ERR_NAN_SCORE;
		return false;
	}
	for(size_t i = 0; i < c->n_tokens; ++i)
		if(c->tokens[i] < 0)
		{
			*err = PCHIE_NCM_ERR_NEGATIVE_TOKEN;
			return false;
		}
	if(c->id > PCHIE_NCM_MAX_CONCEPT_ID)
	{
		*err = PCHIE_NCM_ERR_CONCEPT_ID_RANGE;
		return false;
	}
	if(pchie_ncm_is_concept_task(head_task_id))
	{
		*err = PCHIE_NCM_ERR_HEAD_CONCEPT_TASK;
		return false;
	}
	const pchie_htn_task *head = pchie_htn_find_task(d, head_task_id);
	if(!head)
	{
		*err = PCHIE_NCM_ERR_UNKNOWN_HEAD;
		return false;
	}
	if(head->primitive)
	{
		*err = PCHIE_NCM_ERR_HEAD_PRIMITIVE;
		return false;
	}
	if(pchie_htn_condition_contradictory(pre))
	{
		*err = PCHIE_NCM_ERR_CONTRADICTORY_PRE;
		return false;
	}
	const uint32_t tid = pchie_ncm_concept_task_id(c->id);
	const uint32_t mid = pchie_ncm_method_id(c->id);
	if(pchie_htn_has_method(d, mid))
	{
		*err = PCHIE_NCM_ERR_METHOD_ID_TAKEN;
		return false;
	}
	snprintf(tname, PCHIE_NCM_TNAME_CAP, "ncm.concept:%u", c->id);
	const pchie_htn_task *existing = pchie_htn_find_task(d, tid);
	if(existing && (!existing->primitive || strcmp(existing->name, tname) != 0))
	{
		*err = PCHIE_NCM_ERR_TASK_ID_TAKEN;
		return false;
	}
	const pchie_ncm_concept *known = binder_find(b, c->id);
	if(known && !pchie_ncm_concept_equal(known, c))
	{
		*err = PCHIE_NCM_ERR_CONCEPT_REBOUND;
		return false;
	}
	*tid_out = tid;
	*mid_out = mid;
	*existing_out = existing;
	*known_out = known;
	return true;
}
bool pchie_ncm_bind(pchie_ncm_binder *b,
					pchie_htn_domain *d,
					const pchie_ncm_concept *c,
					uint32_t head_task_id,
					const pchie_htn_condition *pre,
					int32_t priority,
					const char **err)
{
	static const char *sink;
	if(!err) err = &sink;
	*err = PCHIE_NCM_ERR_NONE;
	uint32_t tid = 0, mid = 0;
	const pchie_htn_task *existing = NULL;
	const pchie_ncm_concept *known = NULL;
	char tname[PCHIE_NCM_TNAME_CAP];
	if(!ncm_bind_validate(b, d, c, head_task_id, pre, err, &tid, &mid, &existing, &known, tname)) return false;
	if(!existing)
	{
		pchie_htn_task_desc td = {tid, tname, true, NULL, 0, NULL, 0};
		if(!pchie_htn_add_task(d, &td))
		{
			*err = PCHIE_NCM_ERR_ADD_TASK;
			return false;
		}
	}
	char idbuf[PCHIE_NCM_MAX_ID_BUF];
	snprintf(idbuf, sizeof idbuf, "%u", c->id);
	const char *nm = (c->name && c->name[0]) ? c->name : idbuf;
	size_t ml = strlen(nm) + sizeof("ncm:");
	char *mname = malloc(ml);
	if(!mname)
	{
		*err = PCHIE_NCM_ERR_ADD_METHOD;
		return false;
	}
	snprintf(mname, ml, "ncm:%s", nm);
	pchie_htn_method_desc md;
	memset(&md, 0, sizeof md);
	md.id = mid;
	md.name = mname;
	md.head_task_id = head_task_id;
	md.subtasks = &tid;
	md.n_subtasks = 1;
	if(pre)
	{
		md.require = pre->require;
		md.n_require = pre->n_require;
		md.forbid = pre->forbid;
		md.n_forbid = pre->n_forbid;
	}
	md.priority = priority;
	const bool ok = pchie_htn_add_method(d, &md);
	free(mname);
	if(!ok)
	{
		*err = PCHIE_NCM_ERR_ADD_METHOD;
		return false;
	}
	if(!known && !pchie_ncm_list_push(&b->concepts, c))
	{
		*err = PCHIE_NCM_ERR_ADD_METHOD;
		return false;
	}
	return true;
}
const pchie_ncm_concept *pchie_ncm_concept_for_task(const pchie_ncm_binder *b, uint32_t task_id)
{
	if(!pchie_ncm_is_concept_task(task_id)) return NULL;
	return binder_find(b, task_id - PCHIE_NCM_CONCEPT_TASK_BASE);
}

/* ---- span trie ---- */
void pchie_ncm_trie_init(pchie_ncm_trie *t) { memset(t, 0, sizeof *t); }
void pchie_ncm_trie_free(pchie_ncm_trie *t)
{
	for(size_t i = 0; i < t->n; ++i)
		free(t->spans[i]);
	free(t->spans);
	free(t->span_n);
	free(t->mass);
	memset(t, 0, sizeof *t);
}
static bool trie_fail(pchie_ncm_trie *t)
{
	pchie_ncm_trie_free(t);
	return false;
}
static bool has_prefix(const int32_t *s, size_t sn, const int32_t *p, size_t pn)
{
	return sn > pn && (pn == 0 || memcmp(s, p, pn * sizeof *p) == 0);
}
bool pchie_ncm_trie_continues(const pchie_ncm_trie *t, const int32_t *prefix, size_t n)
{
	for(size_t i = 0; i < t->n; ++i)
		if(has_prefix(t->spans[i], t->span_n[i], prefix, n)) return true;
	return false;
}
bool pchie_ncm_trie_ends(const pchie_ncm_trie *t, const int32_t *prefix, size_t n)
{
	for(size_t i = 0; i < t->n; ++i)
		if(t->span_n[i] == n && (n == 0 || memcmp(t->spans[i], prefix, n * sizeof *prefix) == 0)) return true;
	return false;
}
bool pchie_ncm_trie_build(pchie_ncm_trie *t, const pchie_ncm_concept *cs, size_t n, float temp, uint64_t seed)
{
	pchie_ncm_trie_free(t);
	if(n == 0 || !(temp > 0.0f)) return false;
	float *lg = malloc(n * sizeof *lg);
	pchie_puct_edge *raw = malloc(n * sizeof *raw);
	if(!lg || !raw)
	{
		free(lg);
		free(raw);
		return false;
	}
	for(size_t i = 0; i < n; ++i)
	{
		const pchie_ncm_concept *c = &cs[i];
		bool bad = c->n_tokens == 0 || c->n_tokens > PCHIE_NCM_MAX_SPAN || isnan(c->score);
		for(size_t k = 0; !bad && k < c->n_tokens; ++k)
			bad = c->tokens[k] < 0;
		if(bad)
		{
			free(lg);
			free(raw);
			return trie_fail(t);
		}
		lg[i] = (float)c->score;
	}
	const size_t nr = pchie_puct_priors_from_logits(lg, n, (int)n, temp, seed, raw);
	free(lg);
	if(nr != n)
	{
		free(raw);
		return trie_fail(t);
	}
	t->spans = calloc(n, sizeof *t->spans);
	t->span_n = calloc(n, sizeof *t->span_n);
	t->mass = calloc(n, sizeof *t->mass);
	if(!t->spans || !t->span_n || !t->mass)
	{
		free(raw);
		t->n = 0;
		return trie_fail(t);
	}
	t->n = n;
	for(size_t i = 0; i < n; ++i)
	{
		t->spans[i] = malloc(cs[i].n_tokens * sizeof(int32_t));
		if(!t->spans[i])
		{
			free(raw);
			return trie_fail(t);
		}
		memcpy(t->spans[i], cs[i].tokens, cs[i].n_tokens * sizeof(int32_t));
		t->span_n[i] = cs[i].n_tokens;
	}
	for(size_t i = 0; i < nr; ++i)
	{
		if(raw[i].token < 0 || (size_t)raw[i].token >= n)
		{
			free(raw);
			return trie_fail(t);
		}
		t->mass[raw[i].token] = raw[i].prior_q20;
	}
	free(raw);
	for(size_t i = 0; i < n; ++i)
		if(pchie_ncm_trie_continues(t, t->spans[i], t->span_n[i])) ++t->stop_dropped;
	return true;
}
bool pchie_ncm_trie_edges_at(
	const pchie_ncm_trie *t, const int32_t *prefix, size_t d, pchie_puct_edge **out, size_t *n_out)
{
	*out = NULL;
	*n_out = 0;
	if(t->n == 0) return true;
	int32_t *toks = malloc(t->n * sizeof *toks);
	uint64_t *mass = malloc(t->n * sizeof *mass);
	if(!toks || !mass)
	{
		free(toks);
		free(mass);
		return false;
	}
	size_t k_n = 0;
	for(size_t i = 0; i < t->n; ++i)
	{
		if(!has_prefix(t->spans[i], t->span_n[i], prefix, d)) continue;
		const int32_t tk = t->spans[i][d];
		size_t k = 0;
		while(k < k_n && toks[k] < tk)
			++k; /* lower_bound */
		if(k == k_n || toks[k] != tk)
		{
			memmove(toks + k + 1, toks + k, (k_n - k) * sizeof *toks);
			memmove(mass + k + 1, mass + k, (k_n - k) * sizeof *mass);
			toks[k] = tk;
			mass[k] = 0;
			++k_n;
		}
		mass[k] += t->mass[i];
	}
	if(k_n == 0)
	{
		free(toks);
		free(mass);
		return true;
	}
	pchie_puct_edge *e = malloc(k_n * sizeof *e);
	if(!e)
	{
		free(toks);
		free(mass);
		return false;
	}
	uint64_t total = 0;
	for(size_t k = 0; k < k_n; ++k)
		total += mass[k];
	for(size_t k = 0; k < k_n; ++k)
	{
		uint64_t p;
		if(d == 0)
			p = mass[k];
		else if(total == 0)
			p = (uint64_t)PCHIE_PUCT_Q20 / k_n;
		else
			p = (mass[k] * (uint64_t)PCHIE_PUCT_Q20) / total;
		e[k] = pchie_puct_edge_make(toks[k], (uint32_t)(p < 0xFFFFFFFFull ? p : 0xFFFFFFFFull));
	}
	free(toks);
	free(mass);
	*out = e;
	*n_out = k_n;
	return true;
}
