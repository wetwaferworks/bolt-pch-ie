/* Bolt PCHIE (C port) - PUCT search and the search rulings (see pchie_c/search.h).
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "pchie_c/search.h"
#include "pchie_c/g4_kernels.h"
#include "pchie_c/gguf.h"
#include <stdlib.h>
#include <string.h>

double pchie_det_ln(double x) {
    if (!(x > 0.0)) return -1.0e300;
    uint64_t u;
    memcpy(&u, &x, 8);
    int e = (int)((u >> 52) & 0x7FF);
    if (e == 0) { x = x * 18014398509481984.0; memcpy(&u, &x, 8); e = (int)((u >> 52) & 0x7FF) - 54; }
    e -= 1023;
    u = (u & 0x000FFFFFFFFFFFFFULL) | 0x3FF0000000000000ULL;
    double m;
    memcpy(&m, &u, 8);
    if (m > 1.41421356237309504880) { m = m * 0.5; e += 1; }
    const double s = (m - 1.0) / (m + 1.0), s2 = s * s;
    double p = 1.0 / 17.0;
    p = 1.0 / 15.0 + s2 * p; p = 1.0 / 13.0 + s2 * p; p = 1.0 / 11.0 + s2 * p;
    p = 1.0 / 9.0 + s2 * p;  p = 1.0 / 7.0 + s2 * p;  p = 1.0 / 5.0 + s2 * p;
    p = 1.0 / 3.0 + s2 * p;  p = 1.0 + s2 * p;
    return (double)e * 0.69314718055994530942 + 2.0 * s * p;
}
double pchie_det_sigmoid(double x) { return 1.0 / (1.0 + (double)pchie_exp_det((float)(-x))); }
double pchie_det_pow(double base, double y) { return (double)pchie_exp_det((float)(y * pchie_det_ln(base))); }

/* NodeSeed (splitmix64, child seed, uniform) lives in src/maze.c (shared with the maze). */

pchie_search_config pchie_search_config_default(void) {
    pchie_search_config c = {3, 2, 11, 50, 1.25f, 40, 0, 4, 0.0};
    return c;
}

int64_t pchie_vloss_effective_q(int64_t weight_q20, int64_t w_q20, uint32_t n, uint32_t n_virt) {
    const int64_t d = (int64_t)n + (int64_t)n_virt;
    return d ? (w_q20 - weight_q20 * (int64_t)n_virt) / d : 0;
}
uint64_t pchie_isqrt64(uint64_t x) {
    uint64_t r = 0, b = 1ULL << 62;
    while (b > x) b >>= 2;
    while (b) { if (x >= r + b) { x -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; }
    return r;
}
int64_t pchie_fpu_value(uint32_t num, uint32_t den, int64_t v, uint64_t p_q20) {
    const uint64_t sq_q20 = pchie_isqrt64(p_q20 << 20);
    return v - (int64_t)(((uint64_t)num * sq_q20) / den);
}

pchie_puct_edge pchie_puct_edge_make(int32_t token, uint32_t prior_q20) {
    pchie_puct_edge e = {token, prior_q20, PCHIE_PUCT_NONE, 0.0};
    return e;
}
static pchie_puct_node node_default(void) {
    pchie_puct_node n;
    memset(&n, 0, sizeof n);
    n.parent = PCHIE_PUCT_NONE;
    n.tree_node = PCHIE_PUCT_NONE;
    return n;
}
void pchie_puct_init(pchie_puct_search *s) {
    memset(s, 0, sizeof *s);
    s->cfg = pchie_search_config_default();
    s->vloss_weight_q20 = PCHIE_PUCT_Q20;
}
static void free_nodes(pchie_puct_search *s) {
    for (size_t i = 0; i < s->n_nodes; ++i) free(s->nodes[i].edges);
    s->n_nodes = 0;
}
void pchie_puct_free(pchie_puct_search *s) {
    free_nodes(s);
    free(s->nodes);
    s->nodes = NULL;
    s->cap_nodes = 0;
}
static bool push_node(pchie_puct_search *s, pchie_puct_node n) {
    if (s->n_nodes >= (size_t)PCHIE_PUCT_NONE) { s->oom = true; return false; } /* node ids are uint32 */
    if (s->n_nodes == s->cap_nodes) {
        if (s->cap_nodes > SIZE_MAX / 2 / sizeof(pchie_puct_node)) { s->oom = true; return false; }
        const size_t nc = s->cap_nodes ? s->cap_nodes * 2 : 16;
        pchie_puct_node *q = (pchie_puct_node *)realloc(s->nodes, nc * sizeof *q);
        if (!q) { s->oom = true; return false; }
        s->nodes = q;
        s->cap_nodes = nc;
    }
    s->nodes[s->n_nodes++] = n;
    return true;
}
bool pchie_puct_reset(pchie_puct_search *s) {
    free_nodes(s);
    return push_node(s, node_default());
}

typedef struct { float lg; uint64_t key; int32_t idx; } prio_item;
static int prio_cmp(const void *pa, const void *pb) { /* the C++ comparator: a strict total order */
    const prio_item *a = (const prio_item *)pa, *b = (const prio_item *)pb;
    if (a->lg != b->lg) return a->lg > b->lg ? -1 : 1;
    if (a->key != b->key) return a->key < b->key ? -1 : 1;
    return a->idx < b->idx ? -1 : (a->idx > b->idx);
}
static int edge_token_cmp(const void *pa, const void *pb) {
    const pchie_puct_edge *a = (const pchie_puct_edge *)pa, *b = (const pchie_puct_edge *)pb;
    return a->token < b->token ? -1 : (a->token > b->token);
}
size_t pchie_puct_priors_from_logits(const float *lg, size_t n, int K, float temp, uint64_t node_seed, pchie_puct_edge *out) {
    if (n == 0 || K <= 0) return 0;
    if ((size_t)K > n) K = (int)n;
    if (n > SIZE_MAX / sizeof(prio_item)) return 0;
    prio_item *it = (prio_item *)malloc(n * sizeof *it);
    float *p = (float *)malloc((size_t)K * sizeof *p);
    if (!it || !p) { free(it); free(p); return 0; }
    for (size_t i = 0; i < n; ++i) {
        it[i].lg = lg[i];
        it[i].idx = (int32_t)i;
        it[i].key = pchie_splitmix64(node_seed ^ (uint64_t)(uint32_t)i);
    }
    /* A total order makes the first K of a full sort equal to std::partial_sort's first K, in the same order. */
    qsort(it, n, sizeof *it, prio_cmp);
    const float inv_t = 1.0f / temp, mx = it[0].lg;
    float sum = 0.0f;
    for (int i = 0; i < K; ++i) { p[i] = pchie_exp_det((it[i].lg - mx) * inv_t); sum = sum + p[i]; }
    for (int i = 0; i < K; ++i) {
        out[i] = pchie_puct_edge_make(it[i].idx, (uint32_t)((p[i] / sum) * (float)PCHIE_PUCT_Q20));
    }
    qsort(out, (size_t)K, sizeof *out, edge_token_cmp); /* tokens are distinct: unstable sort is exact */
    free(it);
    free(p);
    return (size_t)K;
}
bool pchie_puct_expand(pchie_puct_search *s, uint32_t node, const pchie_puct_edge *edges, size_t n) {
    pchie_puct_edge *e = NULL;
    if (n) {
        if (n > SIZE_MAX / sizeof *e) { s->oom = true; return false; }
        e = (pchie_puct_edge *)malloc(n * sizeof *e);
        if (!e) { s->oom = true; return false; }
        memcpy(e, edges, n * sizeof *e);
    }
    free(s->nodes[node].edges);
    s->nodes[node].edges = e;
    s->nodes[node].n_edges = n;
    s->nodes[node].expanded = true;
    return true;
}
void pchie_puct_mark_terminal(pchie_puct_search *s, uint32_t node, uint32_t v) {
    pchie_puct_node *nd = &s->nodes[node];
    nd->terminal = true;
    nd->expanded = false;
    nd->value_q20 = v;
    free(nd->edges);
    nd->edges = NULL;
    nd->n_edges = 0;
}
void pchie_puct_pick_init(pchie_puct_pick *p) { memset(p, 0, sizeof *p); }
void pchie_puct_pick_free(pchie_puct_pick *p) { free(p->path); memset(p, 0, sizeof *p); }
static bool path_push(pchie_puct_pick *p, uint32_t v) {
    if (p->path_len == p->path_cap) {
        const size_t nc = p->path_cap ? p->path_cap * 2 : 16;
        uint32_t *q = (uint32_t *)realloc(p->path, nc * sizeof *q);
        if (!q) return false;
        p->path = q;
        p->path_cap = nc;
    }
    p->path[p->path_len++] = v;
    return true;
}
bool pchie_puct_select(pchie_puct_search *s, pchie_puct_pick *out, bool *logic_error) {
    out->path_len = 0;
    if (logic_error) *logic_error = false;
    uint32_t cur = 0;
    if (!s->nodes[0].expanded) { if (logic_error) *logic_error = true; return false; }
    for (;;) {
        if (!path_push(out, cur)) { s->oom = true; out->path_len = 0; return false; }
        const pchie_puct_node *nd = &s->nodes[cur];
        uint64_t ntot = (uint64_t)nd->n + nd->vl;
        if (ntot < 1) ntot = 1;
        const uint64_t sq_q10 = pchie_isqrt64(ntot << 20);
        uint64_t vis_p = 0;
        for (size_t i = 0; i < nd->n_edges; ++i)
            if (nd->edges[i].child != PCHIE_PUCT_NONE) vis_p += nd->edges[i].prior_q20;
        const int64_t v_parent = nd->n ? nd->w / (int64_t)nd->n : (int64_t)nd->value_q20;
        const int64_t fpu = pchie_fpu_value(s->cfg.c_fpu_num, s->cfg.c_fpu_den, v_parent, vis_p);
        int64_t best = INT64_MIN;
        int bi = -1;
        for (size_t i = 0; i < nd->n_edges; ++i) {
            const pchie_puct_edge *e = &nd->edges[i];
            int64_t q = fpu;
            uint64_t neff = 0;
            if (e->child != PCHIE_PUCT_NONE) {
                const pchie_puct_node *c = &s->nodes[e->child];
                if (!c->expanded && !c->terminal) continue;
                neff = (uint64_t)c->n + c->vl;
                q = pchie_vloss_effective_q(s->vloss_weight_q20, c->w, c->n, c->vl);
            }
            const int64_t u = (int64_t)(((uint64_t)s->cfg.c_puct_num * e->prior_q20 * sq_q10) /
                                        ((uint64_t)s->cfg.c_puct_den * (1 + neff)) >> 10);
            const int64_t sc = q + u;
            if (sc > best) { best = sc; bi = (int)i; }
        }
        if (bi < 0) { out->path_len = 0; return false; }
        pchie_puct_edge *e = &s->nodes[cur].edges[bi];
        if (e->child == PCHIE_PUCT_NONE) {
            pchie_puct_node leaf = node_default();
            leaf.parent = cur;
            leaf.edge_in = (uint32_t)bi;
            leaf.depth = s->nodes[cur].depth + 1;
            leaf.seed = pchie_node_seed_child(s->nodes[cur].seed, e->token, leaf.depth);
            const uint32_t id = (uint32_t)s->n_nodes;
            const int32_t tok = e->token;
            /* Path slot first, then the node: an allocation failure leaves the tree exactly as it was. */
            if (!path_push(out, id)) { s->oom = true; out->path_len = 0; return false; }
            if (!push_node(s, leaf)) { out->path_len = 0; return false; } /* realloc may move nodes: e is not used after this */
            s->nodes[cur].edges[bi].child = id;
            for (size_t a = 0; a < out->path_len; ++a) s->nodes[out->path[a]].vl++;
            out->leaf = id;
            out->parent = cur;
            out->token = tok;
            return true;
        }
        if (s->nodes[e->child].terminal) {
            if (!path_push(out, e->child)) { s->oom = true; out->path_len = 0; return false; }
            for (size_t a = 0; a < out->path_len; ++a) s->nodes[out->path[a]].vl++;
            out->leaf = e->child;
            out->parent = cur;
            out->token = e->token;
            out->terminal = true;
            return true;
        }
        cur = e->child;
    }
}
bool pchie_puct_backup(pchie_puct_search *s, const pchie_puct_pick *p, uint32_t v) {
    for (size_t i = 0; i < p->path_len; ++i) {
        pchie_puct_node *nd = &s->nodes[p->path[i]];
        if (nd->vl == 0) return false; /* "PUCT backup without virtual loss" (the C++ throws here, mid-path too) */
        nd->vl--;
        nd->n++;
        nd->w += (int64_t)v;
    }
    return true;
}
uint64_t pchie_puct_digest(const pchie_puct_search *s) {
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < s->n_nodes; ++i) {
        const pchie_puct_node *n = &s->nodes[i];
        h = pchie_hash_mix64(h, n->parent); h = pchie_hash_mix64(h, n->edge_in); h = pchie_hash_mix64(h, n->n);
        h = pchie_hash_mix64(h, (uint64_t)n->w); h = pchie_hash_mix64(h, n->tree_node);
        h = pchie_hash_mix64(h, n->terminal ? 1u : 0u); h = pchie_hash_mix64(h, n->seed);
        for (size_t k = 0; k < n->n_edges; ++k) {
            const pchie_puct_edge *e = &n->edges[k];
            h = pchie_hash_mix64(h, (uint32_t)e->token); h = pchie_hash_mix64(h, e->prior_q20); h = pchie_hash_mix64(h, e->child);
        }
    }
    return h;
}

bool pchie_root_noise_apply(uint32_t num, uint32_t den, pchie_puct_edge *edges, size_t n, uint64_t root_seed) {
    if (num == 0 || den == 0 || n == 0) return true;
    double *g = (double *)malloc(n * sizeof *g), sum = 0.0;
    if (!g) return false;
    for (size_t i = 0; i < n; ++i) {
        g[i] = -pchie_det_ln(pchie_node_seed_uniform(pchie_splitmix64(root_seed ^ (uint64_t)(uint32_t)edges[i].token)));
        sum = sum + g[i];
    }
    for (size_t i = 0; i < n; ++i) {
        const uint64_t noise_q20 = (uint64_t)((g[i] / sum) * (double)PCHIE_PUCT_Q20);
        edges[i].prior_q20 = (uint32_t)(((uint64_t)(den - num) * edges[i].prior_q20 + (uint64_t)num * noise_q20) / den);
    }
    free(g);
    return true;
}
static double commit_weight(const pchie_puct_search *s, const pchie_puct_node *nd, size_t i, double temp) {
    const uint32_t c = nd->edges[i].child;
    return (c != PCHIE_PUCT_NONE && s->nodes[c].n) ? pchie_det_pow((double)s->nodes[c].n, 1.0 / temp) : 0.0;
}
int pchie_commit_select(double temp, const pchie_puct_search *s, uint32_t node) {
    const pchie_puct_node *nd = &s->nodes[node];
    int best = -1;
    uint32_t bn = 0;
    for (size_t i = 0; i < nd->n_edges; ++i) {
        const uint32_t c = nd->edges[i].child;
        if (c != PCHIE_PUCT_NONE && s->nodes[c].n > bn) { bn = s->nodes[c].n; best = (int)i; }
    }
    if (best < 0 || !(temp > 0.0)) return best;
    /* No allocation: the deterministic weight is recomputed in the second pass (same bits, same order). */
    double sum = 0.0;
    for (size_t i = 0; i < nd->n_edges; ++i) sum = sum + commit_weight(s, nd, i, temp);
    double u = pchie_node_seed_uniform(pchie_splitmix64(nd->seed)) * sum;
    for (size_t i = 0; i < nd->n_edges; ++i) {
        const double w = commit_weight(s, nd, i, temp);
        if (w > 0.0 && u < w) return (int)i;
        u = u - w;
    }
    return best;
}

void pchie_logit_stats_init(pchie_logit_stats *st, const float *logits, size_t n) {
    st->logits = logits;
    st->n = n;
    st->max = n ? logits[0] : 0.0f;
    for (size_t i = 0; i < n; ++i) if (logits[i] > st->max) st->max = logits[i];
    double z = 0.0, s = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const float d = logits[i] - st->max;
        const double e = (double)pchie_exp_det(d);
        z = z + e;
        s = s + e * (double)d;
    }
    st->log_z = pchie_det_ln(z);
    st->entropy = z > 0.0 ? st->log_z - s / z : 0.0;
    if (st->entropy < 0.0) st->entropy = 0.0;
}
double pchie_logit_stats_log_prob(const pchie_logit_stats *st, int32_t token) {
    return (double)(st->logits[(size_t)token] - st->max) - st->log_z;
}

pchie_leaf_context pchie_leaf_context_default(void) {
    pchie_leaf_context c;
    memset(&c, 0, sizeof c);
    c.gate_pass = true;
    return c;
}
double pchie_leaf_eval(double alpha, double beta, const pchie_leaf_context *ctx) {
    if (!ctx->gate_pass) return 0.0;
    const double L = ctx->depth > 0 ? (double)ctx->depth : 1.0;
    const double x = ctx->sum_log_prob / pchie_det_pow(L, alpha) - beta * ctx->entropy;
    return pchie_det_sigmoid(x);
}

static int i32_cmp(const void *a, const void *b) {
    const int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return x < y ? -1 : (x > y);
}
bool pchie_terminal_policy_init(pchie_terminal_policy *p, const int32_t *tokens, size_t n) {
    p->n = 0;
    p->stops = (int32_t *)malloc((n ? n : 1) * sizeof(int32_t));
    if (!p->stops) return false;
    for (size_t i = 0; i < n; ++i) if (tokens[i] >= 0) p->stops[p->n++] = tokens[i];
    qsort(p->stops, p->n, sizeof(int32_t), i32_cmp);
    size_t k = 0;
    for (size_t i = 0; i < p->n; ++i) if (k == 0 || p->stops[k - 1] != p->stops[i]) p->stops[k++] = p->stops[i];
    p->n = k;
    return true;
}
void pchie_terminal_policy_free(pchie_terminal_policy *p) { free(p->stops); p->stops = NULL; p->n = 0; }
bool pchie_terminal_policy_is_terminal(const pchie_terminal_policy *p, int32_t token) {
    return bsearch(&token, p->stops, p->n, sizeof(int32_t), i32_cmp) != NULL;
}
