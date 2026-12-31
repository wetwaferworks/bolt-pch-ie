/* Bolt PCHIE (C port) - PchStack, the CPU leaf path and the DualPool / joined step-back. */
#include "pchie_c/pch_stack.h"
#include "pchie_c/gguf.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- PchCpuLeafPath ---- */
bool pchie_cpu_leaf_init(pchie_cpu_leaf *l)
{
	memset(l, 0, sizeof *l);
	l->alpha = 0.7;
	l->beta = 0.0;
	l->last = pchie_leaf_context_default();
	return pchie_reject_gate_init_default(&l->gate);
}
bool pchie_cpu_leaf_init_ids(pchie_cpu_leaf *l, double alpha, double beta, const int32_t *reject, size_t n)
{
	memset(l, 0, sizeof *l);
	l->alpha = alpha;
	l->beta = beta;
	l->last = pchie_leaf_context_default();
	return pchie_reject_gate_init(&l->gate, reject, n);
}
void pchie_cpu_leaf_free(pchie_cpu_leaf *l) { pchie_reject_gate_free(&l->gate); }
double pchie_cpu_leaf_evaluate(pchie_cpu_leaf *l,
							   pchie_proposal_tokens proposal,
							   const float *logits,
							   size_t n_logits,
							   uint32_t depth,
							   double sum_log_prob,
							   const float *hidden,
							   size_t hidden_n,
							   bool terminal)
{
	l->last = pchie_leaf_context_default();
	l->last.depth = depth;
	l->last.sum_log_prob = sum_log_prob;
	l->last.gate_pass = pchie_pch_gate_pass(&l->gate, proposal);
	l->last.hidden_state = hidden;
	l->last.hidden_size = hidden_n;
	if(terminal || n_logits == 0)
	{
		l->last.entropy = 0.0;
	}
	else
	{
		pchie_logit_stats st;
		pchie_logit_stats_init(&st, logits, n_logits);
		l->last.entropy = st.entropy;
	}
	return pchie_leaf_eval(l->alpha, l->beta, &l->last);
}

/* ---- DualPoolForkSnapshotStore ---- */
void pchie_dualpool_init(pchie_dualpool_store *s, pchie_kv_pool *swa, pchie_kv_pool *glob)
{
	memset(s, 0, sizeof *s);
	s->swa = swa;
	s->glob = glob;
}
static void release_snap(pchie_dualpool_store *s, pchie_dualpool_snap *sn)
{
	if(!sn->valid) return;
	/* Snapshot tables are store-owned and were produced by audited forks, so these releases cannot
	 * fail for them; the void callers (free, invalidate) have no error channel to propagate to. */
	pchie_kv_release(s->swa, &sn->branch.swa);
	pchie_kv_release(s->glob, &sn->branch.glob);
	pchie_kv_table_free(&sn->branch.swa);
	pchie_kv_table_free(&sn->branch.glob);
	sn->valid = false;
}
/* Release both tables of a staged branch and free its arrays (cleanup for a branch that was never
 * published). A staged table always passes release; if one ever did not, its array is kept, since
 * the entries are the only record of the references it holds. */
static void release_staged(pchie_dualpool_store *s, pchie_g4_branch *b)
{
	if(pchie_kv_release(s->swa, &b->swa)) pchie_kv_table_free(&b->swa);
	if(pchie_kv_release(s->glob, &b->glob)) pchie_kv_table_free(&b->glob);
}
void pchie_dualpool_free(pchie_dualpool_store *s)
{
	for(size_t i = 0; i < s->n; ++i)
		release_snap(s, &s->snaps[i]);
	free(s->snaps);
	s->snaps = NULL;
	s->n = s->cap = 0;
}
/* The checked two-pool owner (the same discipline as pchie_g4_fork): stage both tables, publish
 * only on success, unwind exactly what was acquired when the second pool fails. */
static bool fork_branch(pchie_dualpool_store *s, const pchie_g4_branch *b, pchie_g4_branch *out)
{
	pchie_g4_branch n = pchie_g4_new_branch();
	if(!pchie_kv_fork(s->swa, &b->swa, &n.swa)) return false;
	if(!pchie_kv_fork(s->glob, &b->glob, &n.glob))
	{
		if(pchie_kv_release(s->swa, &n.swa))
		{
			pchie_kv_table_free(&n.swa);
			pchie_kv_table_free(&n.glob);
		}
		return false;
	}
	n.n_past = b->n_past;
	*out = n;
	return true;
}
bool pchie_dualpool_snapshot(pchie_dualpool_store *s,
							 uint32_t node_id,
							 const pchie_g4_branch *b,
							 const uint8_t *head,
							 size_t head_len,
							 size_t chain_length)
{
	if(head_len > 32) return false; /* reject a wrong head length instead of clipping it */
	/* Build the independent replacement first, while the old record is still fully accessible;
	 * nothing is released until the replacement exists. Forking before any growth also keeps a
	 * borrowed b valid even when b aliases a stored snapshot. */
	pchie_g4_branch nb;
	if(!fork_branch(s, b, &nb)) return false;
	if(node_id >= s->n)
	{
		const size_t need = (size_t)node_id + 1;
		if(need > s->cap)
		{
			size_t c = s->cap ? s->cap : 16;
			while(c < need)
			{
				if(c > (size_t)-1 / 2)
				{
					release_staged(s, &nb);
					return false;
				}
				c *= 2;
			}
			if(c > (size_t)-1 / sizeof(pchie_dualpool_snap))
			{
				release_staged(s, &nb);
				return false;
			}
			pchie_dualpool_snap *p = realloc(s->snaps, c * sizeof *p);
			if(!p)
			{
				release_staged(s, &nb);
				return false;
			}
			s->snaps = p;
			s->cap = c;
		}
		memset(s->snaps + s->n, 0, (need - s->n) * sizeof *s->snaps);
		s->n = need;
	}
	pchie_dualpool_snap *sn = &s->snaps[node_id];
	release_snap(s, sn); /* the old record goes away only now, at the no-fail commit */
	sn->node_id = node_id;
	sn->branch = nb;
	memcpy(sn->head, head, head_len);
	sn->head_len = head_len;
	sn->chain_length = chain_length;
	sn->valid = true;
	return true;
}
const pchie_dualpool_snap *pchie_dualpool_find(const pchie_dualpool_store *s, uint32_t node_id)
{
	if(node_id >= s->n || !s->snaps[node_id].valid) return NULL;
	return &s->snaps[node_id];
}
bool pchie_dualpool_rollback(pchie_dualpool_store *s,
							 uint32_t node_id,
							 pchie_g4_branch *out,
							 uint8_t head_out[32],
							 size_t *head_len,
							 size_t *chain_length)
{
	const pchie_dualpool_snap *sn = pchie_dualpool_find(s, node_id);
	if(!sn) return false;
	if(out == &sn->branch) return false; /* a snapshot cannot roll back onto itself */
	/* Preflight the destination's tables, then build the replacement: a failed rollback leaves the
	 * live branch, the checkpoint and every output parameter exactly as they were. */
	if(!pchie_kv_table_validate(s->swa, &out->swa) || !pchie_kv_table_validate(s->glob, &out->glob)) return false;
	pchie_g4_branch nb;
	if(!fork_branch(s, &sn->branch, &nb)) return false;
	/* Commit. The releases cannot fail: both tables were validated above and the fork only added
	 * references, so every count they are checked against has only grown. */
	pchie_kv_release(s->swa, &out->swa);
	pchie_kv_release(s->glob, &out->glob);
	pchie_kv_table_free(&out->swa);
	pchie_kv_table_free(&out->glob);
	*out = nb;
	memcpy(head_out, sn->head, sn->head_len);
	*head_len = sn->head_len;
	*chain_length = sn->chain_length;
	return true;
}
void pchie_dualpool_invalidate(pchie_dualpool_store *s, uint32_t node_id)
{
	if(node_id < s->n) release_snap(s, &s->snaps[node_id]);
}
void pchie_dualpool_invalidate_from(pchie_dualpool_store *s, uint32_t first)
{
	for(size_t i = first; i < s->n; ++i)
		release_snap(s, &s->snaps[i]);
}
size_t pchie_dualpool_valid_count(const pchie_dualpool_store *s)
{
	size_t n = 0;
	for(size_t i = 0; i < s->n; ++i)
		n += s->snaps[i].valid ? 1u : 0u;
	return n;
}
bool pchie_dualpool_stepback_snapshot(pchie_dualpool_store *s,
									  uint32_t node_id,
									  const pchie_g4_branch *b,
									  const pchie_hash_chain *chain)
{
	uint8_t h[32];
	const size_t hl = pchie_chain_head(chain, h);
	return pchie_dualpool_snapshot(s, node_id, b, h, hl, pchie_chain_length(chain));
}
bool pchie_dualpool_stepback_rollback(pchie_dualpool_store *s,
									  uint32_t node_id,
									  pchie_g4_branch *out,
									  pchie_hash_chain *chain)
{
	const pchie_dualpool_snap *sn = pchie_dualpool_find(s, node_id);
	if(!sn) return false;
	if(out == &sn->branch) return false; /* a snapshot cannot roll back onto itself */
	/* T1-ATOMIC, closed in C1: Gizmo's five-step transaction sequence.
	 * (1) Validate and prepare: the destination tables are preflighted, and the chain restore,
	 *     re-root included, is staged on a private copy of the chain. Nothing live has moved.
	 * (2) Stage: the replacement branch is forked beside the live one.
	 * (3) Verify: the staged branch's tables validate against the pools (the staged chain state
	 *     was already verified inside prepare).
	 * (4) Publish: the old tables are released, the staged branch is assigned and the prepared
	 *     chain state is committed. None of these steps can fail after the checks above: the
	 *     releases were preflighted and the fork only added references.
	 * (5) Any failure before publish returns with the live branch, the snapshot and the chain
	 *     exactly as they were; in particular the chain is never left detached by a restore whose
	 *     re-root then failed, which is the state the pre-C1 sequence could strand. One observable
	 *     difference from that sequence: the chain's restore notification fires at commit, after
	 *     success is certain, instead of before a re-root that might still fail. */
	if(!pchie_kv_table_validate(s->swa, &out->swa) || !pchie_kv_table_validate(s->glob, &out->glob)) return false;
	const uint64_t where[2] = {(uint64_t)node_id, (uint64_t)sn->chain_length};
	pchie_chain_restore_prep prep;
	const char *cerr = NULL;
	if(!pchie_chain_prepare_restore(&prep, chain, sn->head, sn->head_len, sn->chain_length, "fork", "dualpool.rollback",
									where, 2, &cerr))
		return false;
	pchie_g4_branch nb;
	if(!fork_branch(s, &sn->branch, &nb))
	{
		pchie_chain_restore_prep_dispose(&prep);
		return false;
	}
	if(!pchie_kv_table_validate(s->swa, &nb.swa) || !pchie_kv_table_validate(s->glob, &nb.glob))
	{
		release_staged(s, &nb);
		pchie_chain_restore_prep_dispose(&prep);
		return false;
	}
	pchie_kv_release(s->swa, &out->swa);
	pchie_kv_release(s->glob, &out->glob);
	pchie_kv_table_free(&out->swa);
	pchie_kv_table_free(&out->glob);
	*out = nb;
	pchie_chain_commit_restore(chain, &prep);
	return true;
}

/* ---- PUCT node tables ---- */
void pchie_puct_nodes_free(pchie_puct_node *nodes, size_t n)
{
	if(!nodes) return;
	for(size_t i = 0; i < n; ++i)
		free(nodes[i].edges);
	free(nodes);
}
bool pchie_puct_nodes_copy(const pchie_puct_node *src, size_t n, pchie_puct_node **out)
{
	*out = NULL;
	if(n == 0) return true;
	pchie_puct_node *d = malloc(n * sizeof *d);
	if(!d) return false;
	for(size_t i = 0; i < n; ++i)
	{
		d[i] = src[i];
		d[i].edges = NULL;
		if(src[i].n_edges)
		{
			d[i].edges = malloc(src[i].n_edges * sizeof *d[i].edges);
			if(!d[i].edges)
			{
				pchie_puct_nodes_free(d, i);
				return false;
			}
			memcpy(d[i].edges, src[i].edges, src[i].n_edges * sizeof *d[i].edges);
		}
	}
	*out = d;
	return true;
}
static uint64_t nodes_digest(pchie_puct_node *nodes, size_t n)
{
	pchie_puct_search probe = {
		.cfg = pchie_search_config_default(),
		.vloss_weight_q20 = PCHIE_PUCT_Q20,
	};
	probe.nodes = nodes;
	probe.n_nodes = n;
	return pchie_puct_digest(&probe); /* probe borrows the table: never freed here */
}

/* ---- MctsJoinedStepBack ---- */
void pchie_joined_init(pchie_joined_stepback *j, pchie_kv_pool *swa, pchie_kv_pool *glob)
{
	memset(j, 0, sizeof *j);
	pchie_dualpool_init(&j->node_kv, swa, glob);
	pchie_dualpool_init(&j->ckpt_kv, swa, glob);
}
static void ckpt_clear(pchie_puct_checkpoint *c)
{
	pchie_puct_nodes_free(c->nodes, c->n_nodes);
	memset(c, 0, sizeof *c);
}
void pchie_joined_free(pchie_joined_stepback *j)
{
	for(size_t i = 0; i < j->n_ckpts; ++i)
		ckpt_clear(&j->ckpts[i]);
	free(j->ckpts);
	j->ckpts = NULL;
	j->n_ckpts = 0;
	pchie_dualpool_free(&j->node_kv);
	pchie_dualpool_free(&j->ckpt_kv);
}
bool pchie_joined_kv_snapshot(pchie_joined_stepback *j,
							  uint32_t node_id,
							  const pchie_g4_branch *b,
							  const pchie_hash_chain *kv_chain)
{
	return pchie_dualpool_stepback_snapshot(&j->node_kv, node_id, b, kv_chain);
}
bool pchie_joined_kv_reposition(pchie_joined_stepback *j,
								uint32_t node_id,
								pchie_g4_branch *out,
								pchie_hash_chain *kv_chain)
{
	return pchie_dualpool_stepback_rollback(&j->node_kv, node_id, out, kv_chain);
}
bool pchie_joined_checkpoint(pchie_joined_stepback *j,
							 uint32_t label,
							 const pchie_mcts *s,
							 const pchie_g4_branch *b,
							 const pchie_hash_chain *kv_chain,
							 const char **err)
{
	static const char *sink;
	if(!err) err = &sink;
	*err = PCHIE_PCH_STACK_ERR_NONE;
	const pchie_puct_search *P = &s->puct;
	if(P->n_nodes == 0)
	{
		*err = PCHIE_PCH_STACK_ERR_EMPTY_TREE;
		return false;
	}
	for(size_t i = 0; i < P->n_nodes; ++i)
		if(P->nodes[i].vl != 0)
		{
			*err = PCHIE_PCH_STACK_ERR_VIRTUAL_LOSS_IN_FLIGHT_NOT_A_PHASE_BOUNDARY;
			return false;
		}
	if(label >= j->n_ckpts)
	{
		pchie_puct_checkpoint *p = realloc(j->ckpts, ((size_t)label + 1) * sizeof *p);
		if(!p)
		{
			*err = PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY;
			return false;
		}
		memset(p + j->n_ckpts, 0, ((size_t)label + 1 - j->n_ckpts) * sizeof *p);
		j->ckpts = p;
		j->n_ckpts = (size_t)label + 1;
	}
	/* Stage the replacement first: the previous checkpoint (tree copy and KV snapshot alike) stays
	 * intact until both halves of the new one exist, and is published over only at the end. */
	pchie_puct_checkpoint staged = {0};
	staged.task_id = s->task_id;
	if(!pchie_puct_nodes_copy(P->nodes, P->n_nodes, &staged.nodes))
	{
		*err = PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY;
		return false;
	}
	staged.n_nodes = P->n_nodes;
	staged.digest = pchie_mcts_digest(s);
	if(!pchie_dualpool_stepback_snapshot(&j->ckpt_kv, label, b, kv_chain))
	{
		ckpt_clear(&staged);
		*err = PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY;
		return false;
	}
	pchie_puct_checkpoint *c = &j->ckpts[label];
	ckpt_clear(c);
	staged.valid = true;
	*c = staged;
	return true;
}
bool pchie_joined_step_back(pchie_joined_stepback *j,
							uint32_t label,
							pchie_mcts *s,
							pchie_g4_branch *out,
							pchie_hash_chain *kv_chain,
							const char **err)
{
	static const char *sink;
	if(!err) err = &sink;
	*err = PCHIE_PCH_STACK_ERR_NONE;
	if(label >= j->n_ckpts || !j->ckpts[label].valid)
	{
		*err = PCHIE_PCH_STACK_ERR_UNKNOWN_CHECKPOINT;
		return false;
	}
	const pchie_puct_checkpoint *c = &j->ckpts[label];
	if(s->task_id != c->task_id)
	{
		*err = PCHIE_PCH_STACK_ERR_TASK_ID_MISMATCH;
		return false;
	}
	if(!pchie_dualpool_find(&j->ckpt_kv, label))
	{
		*err = PCHIE_PCH_STACK_ERR_CHECKPOINT_KV_MISSING;
		return false;
	}
	if(nodes_digest(c->nodes, c->n_nodes) != c->digest)
	{
		*err = PCHIE_PCH_STACK_ERR_CHECKPOINT_TREE_DIGEST_MISMATCH_REFUSED_BEFORE_RESTORE;
		return false;
	}
	pchie_puct_node *copy = NULL;
	if(!pchie_puct_nodes_copy(c->nodes, c->n_nodes, &copy))
	{
		*err = PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY;
		return false;
	}
	/* Verify the staged copy before anything is published: the digest is a pure function of the
	 * node table, so checking the copy here replaces the old post-restore check, which could only
	 * fail after the live tree had already been switched. */
	if(nodes_digest(copy, c->n_nodes) != c->digest)
	{
		pchie_puct_nodes_free(copy, c->n_nodes);
		*err = PCHIE_PCH_STACK_ERR_CHECKPOINT_TREE_DIGEST_MISMATCH_REFUSED_BEFORE_RESTORE;
		return false;
	}
	if(!pchie_dualpool_stepback_rollback(&j->ckpt_kv, label, out, kv_chain))
	{
		pchie_puct_nodes_free(copy, c->n_nodes);
		*err = PCHIE_PCH_STACK_ERR_KV_ROLLBACK;
		return false;
	}
	/* Commit once: swap the tree, drop the node snapshots the restore leaves stale, count it. */
	pchie_puct_free(&s->puct);
	s->puct.nodes = copy;
	s->puct.n_nodes = s->puct.cap_nodes = c->n_nodes;
	pchie_dualpool_invalidate_from(&j->node_kv, (uint32_t)c->n_nodes);
	++j->step_backs;
	return true;
}
void pchie_joined_drop_checkpoint(pchie_joined_stepback *j, uint32_t label)
{
	if(label < j->n_ckpts && j->ckpts[label].valid)
	{
		ckpt_clear(&j->ckpts[label]);
		pchie_dualpool_invalidate(&j->ckpt_kv, label);
	}
}
bool pchie_joined_has_checkpoint(const pchie_joined_stepback *j, uint32_t label)
{
	return label < j->n_ckpts && j->ckpts[label].valid;
}

/* ---- PchStack ---- */
void pchie_pch_result_init(pchie_pch_result *r)
{
	memset(r, 0, sizeof *r);
	r->last_gate_pass = true;
}
void pchie_pch_result_free(pchie_pch_result *r)
{
	pchie_htn_plan_free(&r->plan);
	free(r->committed);
	pchie_ncm_list_free(&r->last_ncm);
	pchie_pch_result_init(r);
}
void pchie_pch_result_reset(pchie_pch_result *r)
{
	pchie_htn_plan plan = r->plan;
	int32_t *committed = r->committed;
	size_t cap = r->cap_committed;
	pchie_ncm_list ncm = r->last_ncm;
	pchie_ncm_list_clear(&ncm);
	pchie_pch_result_init(r);
	plan.n = 0;
	r->plan = plan;
	r->committed = committed;
	r->cap_committed = cap;
	r->last_ncm = ncm;
}
static void set_err(pchie_pch_result *r, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(r->err, sizeof r->err, fmt, ap);
	va_end(ap);
}
static bool push_committed(pchie_pch_result *r, const int32_t *v, size_t n)
{
	if(r->n_committed + n > r->cap_committed)
	{
		size_t c = r->cap_committed ? r->cap_committed : 16;
		while(c < r->n_committed + n)
			c *= 2;
		int32_t *p = realloc(r->committed, c * sizeof *p);
		if(!p) return false;
		r->committed = p;
		r->cap_committed = c;
	}
	if(n) memcpy(r->committed + r->n_committed, v, n * sizeof *v);
	r->n_committed += n;
	return true;
}

bool pchie_pch_stack_init(pchie_pch_stack *s, pchie_cpu_leaf *leaf)
{
	memset(s, 0, sizeof *s);
	pchie_htn_planner_init(&s->planner);
	pchie_ncm_gen_init(&s->ncm);
	pchie_ncm_list_init(&s->root_spans);
	pchie_ncm_trie_init(&s->trie);
	s->budget = 2;
	s->prior_k = 8;
	s->root_seed = 42;
	s->rl_flags = pchie_rl_official_defaults();
	if(leaf)
	{
		s->leaf = *leaf;
		memset(leaf, 0, sizeof *leaf);
	}
	else if(!pchie_cpu_leaf_init(&s->leaf))
	{
		return false;
	}
	return pchie_mcts_init(&s->search);
}
void pchie_pch_stack_free(pchie_pch_stack *s)
{
	pchie_ncm_gen_free(&s->ncm);
	pchie_mcts_free(&s->search);
	pchie_cpu_leaf_free(&s->leaf);
	pchie_htn_state_free(&s->plan_state);
	pchie_ncm_list_free(&s->root_spans);
	pchie_ncm_trie_free(&s->trie);
	memset(s, 0, sizeof *s);
}
bool pchie_pch_set_plan_state(pchie_pch_stack *s, const pchie_htn_state *start)
{
	pchie_htn_state_free(&s->plan_state);
	if(!pchie_htn_state_copy(&s->plan_state, start)) return false;
	s->use_plan_state = true;
	return true;
}
void pchie_pch_clear_plan_state(pchie_pch_stack *s)
{
	s->use_plan_state = false;
	pchie_htn_state_free(&s->plan_state);
}
bool pchie_pch_set_root_spans(pchie_pch_stack *s, const pchie_ncm_concept *v, size_t n)
{
	pchie_ncm_list_clear(&s->root_spans);
	return pchie_ncm_list_append(&s->root_spans, v, n);
}
bool pchie_pch_rl_idle(const pchie_pch_stack *s) { return pchie_rl_official_runner_clean(&s->rl_flags); }

static uint32_t to_q20(double v)
{
	if(v < 0.0) v = 0.0;
	if(v > 1.0) v = 1.0;
	return (uint32_t)(v * (double)PCHIE_PUCT_Q20);
}
/* token_path(S, p, {}): the edge tokens along the pick path below the root. *out malloc'd. */
static bool token_path(const pchie_puct_search *S, const pchie_puct_pick *p, int32_t **out, size_t *n)
{
	*out = NULL;
	*n = 0;
	if(p->path_len < 2) return true;
	int32_t *t = malloc((p->path_len - 1) * sizeof *t);
	if(!t) return false;
	size_t k = 0;
	for(size_t i = 1; i < p->path_len; ++i)
	{
		const uint32_t id = p->path[i];
		if(id >= S->n_nodes) break;
		const pchie_puct_node *nd = &S->nodes[id];
		if(nd->parent >= S->n_nodes) break;
		const pchie_puct_node *par = &S->nodes[nd->parent];
		if(nd->edge_in >= par->n_edges) break;
		t[k++] = par->edges[nd->edge_in].token;
	}
	*out = t;
	*n = k;
	return true;
}
static int edge_tok_cmp(const void *a, const void *b)
{
	const int32_t x = ((const pchie_puct_edge *)a)->token, y = ((const pchie_puct_edge *)b)->token;
	return (x > y) - (x < y);
}
/* 1-token NCM concepts become PUCT edges (softmax over the compact scores, remapped to token ids). */
static bool edges_from_ncm(const pchie_ncm_gen *ncm, float temp, uint64_t seed, pchie_puct_edge **out, size_t *n_out)
{
	*out = NULL;
	*n_out = 0;
	const pchie_ncm_list *cs = &ncm->items;
	if(cs->n == 0) return true;
	float *lg = malloc(cs->n * sizeof *lg);
	int32_t *toks = malloc(cs->n * sizeof *toks);
	pchie_puct_edge *raw = malloc(cs->n * sizeof *raw);
	if(!lg || !toks || !raw)
	{
		free(lg);
		free(toks);
		free(raw);
		return false;
	}
	size_t m = 0;
	for(size_t i = 0; i < cs->n; ++i)
	{
		if(cs->v[i].n_tokens != 1) continue;
		lg[m] = (float)cs->v[i].score;
		toks[m] = cs->v[i].tokens[0];
		++m;
	}
	if(m == 0 || temp <= 0.0f)
	{
		free(lg);
		free(toks);
		free(raw);
		return true;
	}
	const size_t nr = pchie_puct_priors_from_logits(lg, m, (int)m, temp, seed, raw);
	size_t k = 0;
	for(size_t i = 0; i < nr; ++i)
	{
		if(raw[i].token < 0 || (size_t)raw[i].token >= m) continue;
		pchie_puct_edge e = raw[i];
		e.token = toks[(size_t)raw[i].token];
		raw[k++] = e;
	}
	free(lg);
	free(toks);
	qsort(raw, k, sizeof *raw, edge_tok_cmp); /* tokens distinct after the generator: exact */
	if(k == 0)
	{
		free(raw);
		return true;
	}
	*out = raw;
	*n_out = k;
	return true;
}

static bool fallback_plan(const pchie_pch_stack *s, const pchie_htn_domain *domain, pchie_htn_plan *plan);

static bool prepare_plan(pchie_pch_stack *s,
						 const pchie_htn_domain *domain,
						 const char *world_text,
						 pchie_hash_chain *chain,
						 pchie_pch_result *out)
{
	if(s->budget <= 0)
	{
		set_err(out, "budget");
		return false;
	}
	if(s->prior_k <= 0)
	{
		set_err(out, "prior_k");
		return false;
	}
	pchie_htn_err err;
	pchie_htn_err_init(&err);
	if(s->use_plan_state)
		pchie_htn_plan_with_state(&s->planner, domain, &s->plan_state, world_text, chain, &out->plan, &err, NULL);
	else
		pchie_htn_plan_goal(&s->planner, domain, world_text, chain, &out->plan, &err);
	pchie_htn_err_free(&err);
	if(out->plan.n == 0)
	{
		if(!fallback_plan(s, domain, &out->plan))
		{
			set_err(out, "empty plan");
			return false;
		}
		out->fallback = true;
	}
	else out->fallback = false;
	return true;
}

/* JD's no-stall rule: when the primary planning attempt finds no plan (no goal,
 * no applicable method, an unknown task), the secondary attempt still yields a
 * bounded plan: the domain's primitive tasks in registration order, at most
 * PCHIE_PCH_FALLBACK_STEPS of them. They are the domain's own actions, so every
 * step is one the coordinator can simulate and gate like any planned step.
 * Only a domain with no primitive task at all leaves nothing to propose. */
static bool fallback_action_can_run(const pchie_pch_stack *s, const pchie_htn_domain *domain, const pchie_htn_task *t)
{
	/* Primitive tasks carry no precondition of their own. When a start state is
	 * known, an action can run only if some method that names it as a subtask
	 * has a precondition that holds, or if no method names it at all. */
	if(!s->use_plan_state) return true;
	bool named = false;
	for(size_t i = 0; i < domain->n_methods; ++i)
	{
		const pchie_htn_method *m = domain->methods[i];
		if(!m) continue;
		bool uses = false;
		for(size_t k = 0; k < m->n_subtasks; ++k)
			if(m->subtask_ids[k] == t->id) uses = true;
		if(!uses) continue;
		named = true;
		if(pchie_htn_condition_holds(&m->pre, &s->plan_state)) return true;
	}
	return !named;
}

static bool fallback_collect(const pchie_pch_stack *s, const pchie_htn_domain *domain, pchie_htn_plan *plan, bool only_runnable)
{
	for(size_t i = 0; i < domain->n_tasks && plan->n < PCHIE_PCH_FALLBACK_STEPS; ++i)
	{
		const pchie_htn_task *t = domain->tasks[i];
		if(!t || !t->primitive) continue;
		if(only_runnable && !fallback_action_can_run(s, domain, t)) continue;
		if(plan->n == plan->cap)
		{
			const size_t nc = plan->cap ? plan->cap * 2 : 8;
			const pchie_htn_task **q = (const pchie_htn_task **)realloc((void *)plan->v, nc * sizeof *q);
			if(!q) return false;
			plan->v = q;
			plan->cap = nc;
		}
		plan->v[plan->n++] = t;
	}
	return true;
}

static bool fallback_plan(const pchie_pch_stack *s, const pchie_htn_domain *domain, pchie_htn_plan *plan)
{
	if(!domain || !s) return false;
	pchie_htn_plan_free(plan);
	if(!fallback_collect(s, domain, plan, true)) return false;
	/* No-stall: if every action is blocked, still propose the domain's primitives. */
	if(plan->n == 0 && !fallback_collect(s, domain, plan, false)) return false;
	return plan->n > 0;
}
static float prior_temp(const pchie_pch_stack *s)
{
	float t = s->search.puct.cfg.prior_temp;
	return (t > 0.0f) ? t : 1.0f;
}
static bool expand_node(pchie_pch_stack *s,
						uint32_t node,
						const float *logits,
						size_t n_logits,
						uint64_t seed,
						pchie_hash_chain *chain,
						pchie_pch_result *out)
{
	if(node >= s->search.puct.n_nodes)
	{
		set_err(out, "expand node oob");
		return false;
	}
	if(!pchie_ncm_gen_propose_from_logits(&s->ncm, logits, n_logits, s->prior_k))
	{
		set_err(out, "out of memory");
		return false;
	}
	pchie_puct_edge *e = NULL;
	size_t ne = 0;
	if(!edges_from_ncm(&s->ncm, prior_temp(s), seed, &e, &ne))
	{
		set_err(out, "out of memory");
		return false;
	}
	if(ne == 0)
	{
		set_err(out, "no expansion edges");
		return false;
	}
	pchie_mcts_expand(&s->search, node, e, ne, chain);
	free(e);
	if(s->search.failed)
	{
		set_err(out, "out of memory");
		return false;
	}
	if(!pchie_ncm_list_copy(&out->last_ncm, &s->ncm.items))
	{
		set_err(out, "out of memory");
		return false;
	}
	return true;
}
static bool expand_span_root(pchie_pch_stack *s,
							 uint32_t task_id,
							 const float *root_logits,
							 size_t n_logits,
							 uint64_t seed,
							 pchie_hash_chain *chain,
							 pchie_pch_result *out)
{
	const float temp = prior_temp(s);
	pchie_ncm_list cands = {0};
	const pchie_ncm_concept *bound = s->binder ? pchie_ncm_concept_for_task(s->binder, task_id) : NULL;
	bool ok = true;
	if(pchie_ncm_is_concept_task(task_id))
	{
		if(!bound)
		{
			set_err(out, "unbound concept task");
			return false;
		}
		ok = pchie_ncm_list_push(&cands, bound);
		++out->concept_tasks;
	}
	else
	{
		ok = pchie_ncm_gen_propose_from_logits(&s->ncm, root_logits, n_logits, s->prior_k) &&
			 pchie_ncm_list_copy(&cands, &s->ncm.items) &&
			 pchie_ncm_list_append(&cands, s->root_spans.v, s->root_spans.n);
	}
	if(!ok)
	{
		pchie_ncm_list_free(&cands);
		set_err(out, "out of memory");
		return false;
	}
	if(!pchie_ncm_trie_build(&s->trie, cands.v, cands.n, temp, seed))
	{
		pchie_ncm_list_free(&cands);
		set_err(out, "span trie build failed");
		return false;
	}
	out->span_stop_dropped += s->trie.stop_dropped;
	pchie_puct_edge *e = NULL;
	size_t ne = 0;
	if(!pchie_ncm_trie_edges_at(&s->trie, NULL, 0, &e, &ne))
	{
		pchie_ncm_list_free(&cands);
		set_err(out, "out of memory");
		return false;
	}
	if(ne == 0)
	{
		pchie_ncm_list_free(&cands);
		set_err(out, "no expansion edges");
		return false;
	}
	pchie_mcts_expand(&s->search, 0, e, ne, chain);
	free(e);
	pchie_ncm_list_free(&out->last_ncm);
	out->last_ncm = cands; /* moved */
	if(s->search.failed)
	{
		set_err(out, "out of memory");
		return false;
	}
	return true;
}

typedef struct
{
	pchie_nemo_model *m;
	pchie_g4_branch *work;
	pchie_joined_stepback *step;
	pchie_hash_chain *kv_chain;
} model_ctx;

static bool simulate_task(pchie_pch_stack *s,
						  uint32_t task_id,
						  const float *root_logits,
						  size_t n_logits,
						  const float *root_hidden,
						  size_t n_hidden,
						  size_t n_prompt,
						  const model_ctx *mc,
						  pchie_hash_chain *chain,
						  pchie_pch_result *out)
{
	pchie_mcts *S = &s->search;
	if(!pchie_mcts_reset(S, s->root_seed, task_id))
	{
		set_err(out, "out of memory");
		return false;
	}
	out->last_task_id = task_id;
	if(S->puct.n_nodes == 0)
	{
		set_err(out, "empty tree");
		return false;
	}
	if(s->span_mode)
	{
		if(!expand_span_root(s, task_id, root_logits, n_logits, S->puct.nodes[0].seed, chain, out)) return false;
	}
	else
	{
		if(pchie_ncm_is_concept_task(task_id))
		{
			set_err(out, "concept task needs span mode");
			return false;
		}
		if(!expand_node(s, 0, root_logits, n_logits, S->puct.nodes[0].seed, chain, out)) return false;
	}
	static const int32_t stop_ids[2] = {1, 106};
	pchie_terminal_policy stop;
	if(!pchie_terminal_policy_init(&stop, stop_ids, 2))
	{
		set_err(out, "out of memory");
		return false;
	}
	const bool have_model = mc && mc->m && mc->work && mc->step && mc->kv_chain;
	const bool joined = s->discard_hook && have_model;
	int retried_iteration = -1;
	pchie_puct_pick p = {0};
	float *leaf_lg = NULL, *leaf_hid = NULL;
	int32_t *prop = NULL;
	bool ok = false;
	for(int i = 0; i < s->budget; ++i)
	{
		if(joined)
		{
			const char *cerr = "";
			if(!pchie_joined_checkpoint(mc->step, 0, S, mc->work, mc->kv_chain, &cerr))
			{
				set_err(out, "checkpoint failed: %s", cerr);
				goto done;
			}
		}
		if(!pchie_mcts_select(S, &p, chain))
		{
			set_err(out, "select failed");
			goto done;
		}
		const float *lg = root_logits;
		size_t lg_n = n_logits;
		const float *hid = n_hidden ? root_hidden : NULL;
		size_t hid_n = n_hidden;
		if(have_model && !p.terminal)
		{
			if(!pchie_joined_kv_reposition(mc->step, p.parent, mc->work, mc->kv_chain))
			{
				set_err(out, "rollback failed");
				goto done;
			}
			pchie_err e = {0};
			if(!pchie_nemo_forward(mc->m, mc->work, p.token, &e))
			{
				set_err(out, "forward failed");
				goto done;
			}
			if(!pchie_joined_kv_snapshot(mc->step, p.leaf, mc->work, mc->kv_chain))
			{
				set_err(out, "out of memory");
				goto done;
			}
			free(leaf_lg);
			free(leaf_hid);
			leaf_lg = malloc((mc->m->n_logits ? mc->m->n_logits : 1) * sizeof *leaf_lg);
			leaf_hid = malloc((mc->m->n_hidden ? mc->m->n_hidden : 1) * sizeof *leaf_hid);
			if(!leaf_lg || !leaf_hid)
			{
				set_err(out, "out of memory");
				goto done;
			}
			memcpy(leaf_lg, mc->m->logits, mc->m->n_logits * sizeof *leaf_lg);
			memcpy(leaf_hid, mc->m->hidden, mc->m->n_hidden * sizeof *leaf_hid);
			lg = leaf_lg;
			lg_n = mc->m->n_logits;
			hid = mc->m->n_hidden ? leaf_hid : NULL;
			hid_n = mc->m->n_hidden;
		}
		if(joined && retried_iteration != i && s->discard_hook(s->discard_ctx, task_id, i))
		{
			const char *serr = "";
			if(!pchie_joined_step_back(mc->step, 0, S, mc->work, mc->kv_chain, &serr))
			{
				set_err(out, "step_back failed: %s", serr);
				goto done;
			}
			++out->step_backs;
			retried_iteration = i;
			--i;
			continue;
		}
		size_t n_prop = 0;
		free(prop);
		if(!token_path(&S->puct, &p, &prop, &n_prop))
		{
			set_err(out, "out of memory");
			goto done;
		}
		const uint32_t depth = (uint32_t)(n_prompt + n_prop);
		const bool term = p.terminal || pchie_terminal_policy_is_terminal(&stop, p.token);
		const double v = pchie_cpu_leaf_evaluate(&s->leaf, pchie_proposal_from(prop, n_prop), lg, lg_n, depth, 0.0, hid,
												 hid_n, term);
		out->last_value = v;
		out->last_gate_pass = s->leaf.last.gate_pass;
		out->gate_rejects = pchie_reject_gate_count(&s->leaf.gate);
		const uint32_t vq = to_q20(v);
		if(term || !out->last_gate_pass)
		{
			pchie_mcts_mark_terminal(S, p.leaf, vq);
		}
		else
		{
			if(p.leaf >= S->puct.n_nodes)
			{
				set_err(out, "leaf oob");
				goto done;
			}
			bool from_trie = false;
			if(s->span_mode)
			{
				if(pchie_ncm_trie_continues(&s->trie, prop, n_prop))
				{
					pchie_puct_edge *e = NULL;
					size_t ne = 0;
					if(!pchie_ncm_trie_edges_at(&s->trie, prop, n_prop, &e, &ne))
					{
						set_err(out, "out of memory");
						goto done;
					}
					if(ne == 0)
					{
						set_err(out, "span trie returned no edges");
						goto done;
					}
					pchie_mcts_expand(S, p.leaf, e, ne, chain);
					free(e);
					++out->span_expansions;
					from_trie = true;
				}
			}
			if(!from_trie && !expand_node(s, p.leaf, lg, lg_n, S->puct.nodes[p.leaf].seed, chain, out)) goto done;
		}
		pchie_mcts_record_leaf(S, p.leaf, vq, out->last_gate_pass, pchie_reject_gate_last_token(&s->leaf.gate), chain);
		pchie_mcts_backup(S, &p, vq, chain);
		if(S->failed)
		{
			set_err(out, "out of memory");
			goto done;
		}
	}
	{
		int32_t *committed = NULL;
		size_t nc = 0;
		if(!pchie_mcts_commit(S, chain, &committed, &nc))
		{
			set_err(out, "out of memory");
			goto done;
		}
		if(s->span_mode && s->binder)
		{
			const pchie_ncm_concept *c = pchie_ncm_concept_for_task(s->binder, task_id);
			if(c && (nc < c->n_tokens || memcmp(c->tokens, committed, c->n_tokens * sizeof(int32_t)) != 0))
			{
				free(committed);
				set_err(out, "concept span not committed (budget below span length or gate stop)");
				goto done;
			}
		}
		if(!push_committed(out, committed, nc))
		{
			free(committed);
			set_err(out, "out of memory");
			goto done;
		}
		free(committed);
		const uint64_t d = pchie_mcts_digest(S);
		out->puct_digest =
			out->puct_digest ? pchie_hash_mix64(out->puct_digest, d) : pchie_hash_mix64(PCHIE_FNV_OFFSET, d);
		if(nc == 0 || d == 0)
		{
			set_err(out, "empty commit");
			goto done;
		}
	}
	ok = true;
done:
	free(prop);
	free(leaf_lg);
	free(leaf_hid);
	pchie_puct_pick_free(&p);
	pchie_terminal_policy_free(&stop);
	return ok;
}

bool pchie_pch_run(pchie_pch_stack *s,
				   pchie_nemo_model *m,
				   const pchie_g4_branch *root,
				   const int32_t *prompt,
				   size_t n_prompt,
				   const float *root_logits,
				   size_t n_logits,
				   const float *root_hidden,
				   size_t n_hidden,
				   const pchie_htn_domain *domain,
				   const char *world_text,
				   pchie_hash_chain *chain,
				   pchie_pch_result *out)
{
	(void)prompt;
	pchie_pch_result_reset(out);
	if(!pchie_pch_rl_idle(s))
	{
		set_err(out, "rl layer engaged but not wired (scratch)");
		return false;
	}
	if(!prepare_plan(s, domain, world_text, chain, out)) return false;
	if(n_logits == 0)
	{
		set_err(out, "no root logits");
		return false;
	}
	/* The local FNV chain is step-back coordination state only: it carries no ratchet, is never
	 * signed, and is not evidence of anything the engine executed (conflict C7). C1 replaces it
	 * with the versioned receipt path; until then it is explicitly bounded as non-evidence. */
	pchie_hash_chain kv_chain = {
		.type = PCHIE_CHAIN_FNV,
		.fnv = PCHIE_FNV_OFFSET,
	};
	pchie_chain_reset(&kv_chain, NULL);
	pchie_g4_branch work = pchie_g4_new_branch();
	bool have_work = false, ok = false;
	{
		pchie_joined_stepback step;
		pchie_joined_init(&step, &m->g.pool_swa, &m->g.pool_glob);
		pchie_err e = {0};
		if(!pchie_nemo_fork(m, root, &work, &e))
		{
			set_err(out, "fork failed");
		}
		else
		{
			have_work = true;
			ok = pchie_joined_kv_snapshot(&step, 0, &work, &kv_chain);
			if(!ok) set_err(out, "out of memory");
			model_ctx mc = {m, &work, &step, &kv_chain};
			for(size_t t = 0; ok && t < out->plan.n; ++t)
			{
				if(!pchie_joined_kv_reposition(&step, 0, &work, &kv_chain))
				{
					set_err(out, "root rollback failed");
					ok = false;
					break;
				}
				if(!simulate_task(s, out->plan.v[t]->id, root_logits, n_logits, root_hidden, n_hidden, n_prompt, &mc,
								  chain, out))
					ok = false;
			}
		}
		pchie_joined_free(&step);
	}
	if(have_work)
	{
		pchie_err e = {0};
		/* Cleanup failure is a failure: a run that cannot release its work branch has not finished
		 * cleanly, and the caller hears about it instead of absorbing it silently. */
		if(!pchie_nemo_release(m, &work, &e) && ok)
		{
			set_err(out, "release failed: %s", e.msg);
			ok = false;
		}
	}
	if(!ok) return false;
	if(chain) out->chain_length = pchie_chain_length(chain);
	out->ok = true;
	return true;
}

bool pchie_pch_run_unit_fixture(pchie_pch_stack *s,
								const pchie_htn_domain *domain,
								const char *world_text,
								const float *root_logits,
								size_t n_logits,
								const int32_t *prompt,
								size_t n_prompt,
								pchie_hash_chain *chain,
								pchie_pch_result *out)
{
	(void)prompt;
	pchie_pch_result_reset(out);
	if(!pchie_pch_rl_idle(s))
	{
		set_err(out, "rl layer engaged but not wired (scratch)");
		return false;
	}
	if(!prepare_plan(s, domain, world_text, chain, out)) return false;
	if(n_logits == 0)
	{
		set_err(out, "no root logits");
		return false;
	}
	for(size_t t = 0; t < out->plan.n; ++t)
		if(!simulate_task(s, out->plan.v[t]->id, root_logits, n_logits, NULL, 0, n_prompt, NULL, chain, out))
			return false;
	if(chain) out->chain_length = pchie_chain_length(chain);
	out->ok = true;
	return true;
}

/* ---- NcmSpanProposer ---- */
typedef struct
{
	float l;
	int32_t id;
} ranked;
static int rank_cmp(const void *pa, const void *pb)
{
	const ranked *a = pa, *b = pb;
	if(a->l != b->l) return a->l > b->l ? -1 : 1;
	return (a->id > b->id) - (a->id < b->id);
}
bool pchie_ncm_span_propose(pchie_nemo_model *m,
							const pchie_g4_branch *root,
							const float *root_logits,
							size_t n,
							int branches,
							int span_len,
							uint32_t id_base,
							pchie_ncm_list *out,
							const char **err)
{
	static const char *sink;
	if(!err) err = &sink;
	pchie_ncm_list_clear(out);
	*err = PCHIE_PCH_STACK_ERR_NONE;
	if(branches <= 0 || span_len <= 0 || span_len > (int)PCHIE_NCM_MAX_SPAN)
	{
		*err = PCHIE_PCH_STACK_ERR_CONFIG;
		return false;
	}
	if(n == 0)
	{
		*err = PCHIE_PCH_STACK_ERR_NO_ROOT_LOGITS;
		return false;
	}
	static const int32_t stop_ids[2] = {1, 106};
	pchie_terminal_policy stop;
	if(!pchie_terminal_policy_init(&stop, stop_ids, 2))
	{
		*err = PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY;
		return false;
	}
	const int B = branches < (int)n ? branches : (int)n;
	ranked *idx = malloc(n * sizeof *idx);
	float *lg = malloc(m->n_logits ? m->n_logits * sizeof *lg : sizeof *lg);
	if(!idx || !lg)
	{
		free(idx);
		free(lg);
		pchie_terminal_policy_free(&stop);
		*err = PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY;
		return false;
	}
	for(size_t i = 0; i < n; ++i)
	{
		idx[i].l = root_logits[i];
		idx[i].id = (int32_t)i;
	}
	/* partial_sort under a strict total order == the first B of a full sort */
	qsort(idx, n, sizeof *idx, rank_cmp);
	bool ok = true;
	for(int bi = 0; ok && bi < B; ++bi)
	{
		int32_t toks[PCHIE_NCM_MAX_SPAN];
		size_t nt = 0;
		toks[nt++] = idx[bi].id;
		double score = (double)root_logits[toks[0]];
		if(!pchie_terminal_policy_is_terminal(&stop, toks[0]) && span_len > 1)
		{
			pchie_err e = {0};
			pchie_g4_branch w;
			if(!pchie_nemo_fork(m, root, &w, &e))
			{
				*err = PCHIE_PCH_STACK_ERR_FORK_FAILED;
				ok = false;
				break;
			}
			int32_t cur = toks[0];
			for(int s = 1; s < span_len; ++s)
			{
				if(!pchie_nemo_forward(m, &w, cur, &e))
				{
					*err = PCHIE_PCH_STACK_ERR_FORWARD_FAILED;
					ok = false;
					break;
				}
				const size_t nl = m->n_logits;
				if(nl == 0) break;
				memcpy(lg, m->logits, nl * sizeof *lg);
				int32_t best = 0;
				for(size_t i = 1; i < nl; ++i)
					if(lg[i] > lg[best]) best = (int32_t)i;
				pchie_logit_stats st;
				pchie_logit_stats_init(&st, lg, nl);
				score += pchie_logit_stats_log_prob(&st, best);
				toks[nt++] = best;
				cur = best;
				if(pchie_terminal_policy_is_terminal(&stop, best)) break;
			}
			pchie_nemo_release(m, &w, &e);
			if(!ok) break;
		}
		char name[24];
		snprintf(name, sizeof name, "span%d", bi);
		pchie_ncm_concept c;
		if(!pchie_ncm_concept_make(&c, id_base + (uint32_t)bi, name, toks, nt, score))
		{
			*err = PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY;
			ok = false;
			break;
		}
		ok = pchie_ncm_list_push(out, &c);
		pchie_ncm_concept_free(&c);
		if(!ok) *err = PCHIE_PCH_STACK_ERR_OUT_OF_MEMORY;
	}
	free(idx);
	free(lg);
	pchie_terminal_policy_free(&stop);
	return ok;
}
