/* Bolt PCHIE (C port) - MctsSearch. See include/pchie_c/mcts.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/mcts.h"

#include <stdlib.h>
#include <string.h>

static void put_u32(pchie_bytebuf *b, uint32_t v) {
    const uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    pchie_bytes_put(b, x, 4);
}
static void put_i32(pchie_bytebuf *b, int32_t v) { put_u32(b, (uint32_t)v); }

static void append(pchie_mcts *s, pchie_hash_chain *chain, uint32_t kind, pchie_bytebuf *p) {
    if (chain) {
        if (p->oom) s->failed = true;
        else {
            if (s->on_record) s->on_record(s->on_record_ctx, kind);
            const pchie_chain_record r = {kind, p->p, p->n};
            const char *err = NULL;
            if (!pchie_chain_append(chain, &r, &err)) s->failed = true;
        }
    }
    pchie_bytes_free(p);
}

bool pchie_mcts_init(pchie_mcts *s) {
    memset(s, 0, sizeof *s);
    pchie_puct_init(&s->puct);
    return pchie_mcts_reset(s, 0, 0);
}
void pchie_mcts_free(pchie_mcts *s) { pchie_puct_free(&s->puct); }

bool pchie_mcts_reset(pchie_mcts *s, uint64_t root_seed, uint32_t task_id) {
    if (!pchie_puct_reset(&s->puct)) { s->failed = true; return false; }
    s->puct.nodes[0].seed = root_seed;
    s->task_id = task_id;
    return true;
}

void pchie_mcts_expand(pchie_mcts *s, uint32_t node, const pchie_puct_edge *edges, size_t n, pchie_hash_chain *chain) {
    if (node >= s->puct.n_nodes) return;
    if (!pchie_puct_expand(&s->puct, node, edges, n)) { s->failed = true; return; }
    if (!chain) return;
    pchie_bytebuf p;
    pchie_bytes_init(&p);
    const pchie_puct_node *nd = &s->puct.nodes[node];
    put_u32(&p, s->task_id);
    put_u32(&p, node);
    put_u32(&p, (uint32_t)nd->n_edges);
    for (size_t i = 0; i < nd->n_edges; ++i) {
        put_i32(&p, nd->edges[i].token);
        put_u32(&p, nd->edges[i].prior_q20);
    }
    append(s, chain, PCHIE_REC_EXPANSION, &p);
}

static void pick_clear(pchie_puct_pick *out) {
    out->leaf = out->parent = 0;
    out->token = 0;
    out->terminal = false;
    out->path_len = 0;
}

bool pchie_mcts_select(pchie_mcts *s, pchie_puct_pick *out, pchie_hash_chain *chain) {
    pick_clear(out); /* PuctPick{}: never leak a stale terminal flag */
    if (s->puct.n_nodes == 0 || !s->puct.nodes[0].expanded) return false;
    bool logic = false;
    if (!pchie_puct_select(&s->puct, out, &logic)) {
        pick_clear(out);
        if (s->puct.oom) s->failed = true;
        return false;
    }
    if (chain) {
        pchie_bytebuf p;
        pchie_bytes_init(&p);
        put_u32(&p, s->task_id);
        put_u32(&p, out->parent);
        put_u32(&p, out->leaf);
        put_i32(&p, out->token);
        put_u32(&p, out->terminal ? 1u : 0u);
        append(s, chain, PCHIE_REC_SELECTION, &p);
    }
    return true;
}

void pchie_mcts_record_leaf(pchie_mcts *s, uint32_t leaf, uint32_t value_q20, bool gate_pass, int32_t last_reject,
                            pchie_hash_chain *chain) {
    if (!chain) return;
    pchie_bytebuf v, g;
    pchie_bytes_init(&v);
    put_u32(&v, s->task_id);
    put_u32(&v, leaf);
    put_u32(&v, value_q20);
    append(s, chain, PCHIE_REC_LEAF_VALUE, &v);
    pchie_bytes_init(&g);
    put_u32(&g, s->task_id);
    put_u32(&g, gate_pass ? 1u : 0u);
    put_i32(&g, last_reject);
    append(s, chain, PCHIE_REC_GATE_VERDICT, &g);
}

void pchie_mcts_backup(pchie_mcts *s, const pchie_puct_pick *p, uint32_t value_q20, pchie_hash_chain *chain) {
    for (size_t i = 0; i < p->path_len; ++i)
        if (p->path[i] >= s->puct.n_nodes) return;
    if (!pchie_puct_backup(&s->puct, p, value_q20)) { s->failed = true; return; } /* the C++ logic_error */
    if (chain) {
        pchie_bytebuf b;
        pchie_bytes_init(&b);
        put_u32(&b, s->task_id);
        put_u32(&b, p->leaf);
        put_u32(&b, value_q20);
        append(s, chain, PCHIE_REC_BACKUP, &b);
    }
}

void pchie_mcts_mark_terminal(pchie_mcts *s, uint32_t node, uint32_t value_q20) {
    if (node >= s->puct.n_nodes) return;
    pchie_puct_mark_terminal(&s->puct, node, value_q20);
}

bool pchie_mcts_commit(pchie_mcts *s, pchie_hash_chain *chain, int32_t **out, size_t *n) {
    *out = NULL;
    *n = 0;
    size_t cap = 0;
    if (s->puct.n_nodes == 0) return true;
    uint32_t cur = 0;
    const size_t steps = s->puct.n_nodes;
    for (size_t step = 0; step < steps; ++step) {
        if (cur >= s->puct.n_nodes || !s->puct.nodes[cur].expanded) break;
        const int ei = pchie_commit_select(s->puct.cfg.commit_temp, &s->puct, cur);
        if (ei < 0) break;
        const pchie_puct_node *nd = &s->puct.nodes[cur];
        if ((size_t)ei >= nd->n_edges) break;
        if (*n == cap) {
            cap = cap ? cap * 2 : 8;
            int32_t *q = realloc(*out, cap * sizeof *q);
            if (!q) { free(*out); *out = NULL; *n = 0; s->failed = true; return false; }
            *out = q;
        }
        (*out)[(*n)++] = nd->edges[ei].token;
        const uint32_t nxt = nd->edges[ei].child;
        if (nxt == PCHIE_PUCT_NONE) break;
        cur = nxt;
    }
    if (chain) {
        pchie_bytebuf p;
        pchie_bytes_init(&p);
        put_u32(&p, s->task_id);
        put_u32(&p, (uint32_t)*n);
        for (size_t i = 0; i < *n; ++i) put_i32(&p, (*out)[i]);
        append(s, chain, PCHIE_REC_COMMIT, &p);
    }
    return true;
}

uint64_t pchie_mcts_digest(const pchie_mcts *s) { return pchie_puct_digest(&s->puct); }
