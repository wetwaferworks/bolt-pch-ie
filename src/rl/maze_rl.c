/* Bolt PCHIE (C port) - rl::MazeRl (see maze_rl.h). MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/maze_rl.h"
#include "pchie_c/gguf.h"
#include "pchie_c/pc_math.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q20 PCHIE_RL_Q20

static void set_err(char *err, size_t cap, const char *fmt, ...) PCHIE_PRINTF(3, 4);
static void set_err(char *err, size_t cap, const char *fmt, ...) {
    if (!cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

const char *pchie_maze_rl_action_word(int32_t a) {
    switch (a) {
        case PCHIE_ACT_NORTH: return " North";
        case PCHIE_ACT_SOUTH: return " South";
        case PCHIE_ACT_EAST: return " East";
        case PCHIE_ACT_WEST: return " West";
        case PCHIE_ACT_PICKUP: return " Pickup";
        case PCHIE_ACT_USE: return " Use";
        default: return " North";
    }
}
static int action_slot(int32_t tok) { return (tok >= 7 && tok <= 12) ? (int)(tok - 7) : -1; }
const char *pchie_maze_rl_header_text(void) {
    return "You are Little Nemo, an agent in a grid maze. x grows to the East and y grows to the "
           "South. North means y-1, South means y+1, East means x+1, West means x-1. Pickup takes a "
           "key on your cell. Use opens an adjacent door when you hold the key. You will see your "
           "position, your target and the cells around you, then a list of moves. Answer whether "
           "those moves bring you closer to the target, farther from it, or leave you stuck.\n";
}
#define MOVES_TEXT "\nMoves:"
#define VERDICT_TEXT "\nVerdict:"

void pchie_maze_rl_init(pchie_maze_rl *r) {
    memset(r, 0, sizeof *r);
    r->flags = pchie_rl_official_defaults();
    r->domain_version = 1;
    r->mem_boost_q20 = Q20 / 2;
    r->run_label = "rl";
    r->max_ctx = 256;
    r->hdr = pchie_g4_new_branch();
    r->dec = pchie_g4_new_branch();
    for (int s = 0; s < 6; ++s) pchie_ids_init(&r->word_ids[s]);
    r->verdict_id[0] = r->verdict_id[1] = r->verdict_id[2] = -1;
    pchie_ids_init(&r->moves_ids);
    pchie_ids_init(&r->verdict_ids);
}
static void cache_clear(pchie_maze_rl *r) {
    for (size_t i = 0; i < r->n_cache; ++i) free(r->cache[i].rel);
    r->n_cache = 0;
}
static void release_branch(pchie_maze_rl *r, pchie_g4_branch *b) {
    pchie_err e;
    memset(&e, 0, sizeof e);
    (void)pchie_nemo_release(r->model, b, &e);
}
void pchie_maze_rl_free(pchie_maze_rl *r) {
    if (r->model && r->have_dec) release_branch(r, &r->dec);
    if (r->model && r->have_hdr) release_branch(r, &r->hdr);
    for (size_t i = 0; i < r->n_tuples; ++i) pchie_decision_tuple_free(&r->tuples[i]);
    free(r->tuples);
    free(r->seals);
    for (int s = 0; s < 6; ++s) pchie_ids_free(&r->word_ids[s]);
    pchie_ids_free(&r->moves_ids);
    pchie_ids_free(&r->verdict_ids);
    cache_clear(r);
    free(r->cache);
    pchie_maze_rl_init(r);
}
static bool prior_model(const pchie_maze_rl *r) { return r->flags.puct_prior == PCHIE_PRIOR_MODEL; }
static pchie_value_src value_src(const pchie_maze_rl *r) { return r->flags.puct_value; }
bool pchie_maze_rl_unwired_flag_on(const pchie_maze_rl *r) {
    const pchie_rl_flags *f = &r->flags;
    return f->fork_score || f->belief || f->vision_only || f->options || f->symbolic_peer || f->symbolic_weight_q20 != 0 ||
           f->verifier;
}
static bool research_on(const pchie_maze_rl *r) { return r->research && r->research->engaged(r->research->ctx); }
bool pchie_maze_rl_engaged(const pchie_maze_rl *r) {
    return r->force_rl_loop || prior_model(r) || value_src(r) != PCHIE_VALUE_ORACLE || r->flags.qbp ||
           pchie_maze_rl_unwired_flag_on(r) || research_on(r);
}
bool pchie_maze_rl_needs_model(const pchie_maze_rl *r) { return prior_model(r) || value_src(r) == PCHIE_VALUE_MODEL; }
void pchie_maze_rl_begin_run(pchie_maze_rl *r) {
    if (r->memory) r->memory->run_live = true;
    if (r->model && r->model->loaded) memcpy(r->weights_hash, r->model->weights_sha256, 32);
}
void pchie_maze_rl_end_run(pchie_maze_rl *r) {
    if (research_on(r) && r->research->end_run) r->research->end_run(r->research->ctx);
    if (r->memory) r->memory->run_live = false;
    if (r->model && r->have_hdr) {
        release_branch(r, &r->hdr);
        r->have_hdr = false;
    }
}

static double oracle(pchie_maze_rl *r, const pchie_maze_traits *tr, const void *g, uint32_t task) {
    ++r->st.oracle_calls;
    if (r->poison_oracle) {
        uint64_t z = r->st.oracle_calls * 0x9E3779B97F4A7C15ULL;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z ^= z >> 31;
        return (double)(z % 1000ULL) / 1000.0;
    }
    return tr->oracle_value(tr->ctx, g, task);
}
static uint32_t to_q20(double v) {
    if (v < 0.0) v = 0.0;
    if (v > 1.0) v = 1.0;
    return (uint32_t)(v * (double)PCHIE_PUCT_Q20);
}

/* ---- state copies (G has value semantics in the C++) ---- */
static void *state_dup(const pchie_maze_traits *tr, const void *g) {
    void *c = malloc(tr->state_size ? tr->state_size : 1);
    if (c && !tr->copy(tr->ctx, c, g)) { free(c); c = NULL; }
    return c;
}
static void state_free(const pchie_maze_traits *tr, void *c) {
    if (!c) return;
    if (tr->drop) tr->drop(tr->ctx, c);
    free(c);
}

/* ---- model pieces ---- */
static void fwd(pchie_maze_rl *r, pchie_g4_branch *b, int32_t t) {
    pchie_err e;
    memset(&e, 0, sizeof e);
    (void)pchie_nemo_forward(r->model, b, t, &e);
    ++r->st.model_forwards;
    if (b->n_past > r->st.max_ctx_used) r->st.max_ctx_used = b->n_past;
}
static void tok_no_bos(pchie_maze_rl *r, const char *s, pchie_ids *out) {
    out->n = 0;
    pchie_nemo_tokenize_no_bos(r->model, s, out);
}
static void ensure_ids(pchie_maze_rl *r) {
    if (r->ids_ready) return;
    for (int s = 0; s < 6; ++s) tok_no_bos(r, pchie_maze_rl_action_word(7 + s), &r->word_ids[s]);
    static const char *vw[3] = {" closer", " farther", " stuck"};
    pchie_ids t;
    pchie_ids_init(&t);
    for (int k = 0; k < 3; ++k) {
        tok_no_bos(r, vw[k], &t);
        r->verdict_id[k] = t.n ? t.v[0] : -1;
    }
    pchie_ids_free(&t);
    tok_no_bos(r, MOVES_TEXT, &r->moves_ids);
    tok_no_bos(r, VERDICT_TEXT, &r->verdict_ids);
    r->ids_ready = true;
}
static bool prime_decision(pchie_maze_rl *r, const int32_t *obs, size_t n_obs, char *err, size_t cap) {
    ensure_ids(r);
    if (!r->have_hdr) {
        pchie_ids h;
        pchie_ids_init(&h);
        pchie_nemo_tokenize(r->model, pchie_maze_rl_header_text(), &h); /* trusted framing, one BOS */
        r->hdr = pchie_g4_new_branch();
        for (size_t i = 0; i < h.n; ++i) fwd(r, &r->hdr, h.v[i]);
        pchie_ids_free(&h);
        r->have_hdr = true;
    }
    const uint32_t need = r->hdr.n_past + (uint32_t)(n_obs + r->moves_ids.n) + 24;
    if (need > r->max_ctx) {
        set_err(err, cap, "rl: context budget exceeded (fail closed)");
        return false;
    }
    pchie_err e;
    memset(&e, 0, sizeof e);
    r->dec = pchie_g4_new_branch();
    if (!pchie_nemo_fork(r->model, &r->hdr, &r->dec, &e)) {
        set_err(err, cap, "rl: fork failed: %s", e.msg);
        return false;
    }
    r->have_dec = true;
    for (size_t i = 0; i < n_obs; ++i) fwd(r, &r->dec, obs[i]);
    for (size_t i = 0; i < r->moves_ids.n; ++i) fwd(r, &r->dec, r->moves_ids.v[i]);
    return true;
}
static void copy6(const pchie_maze_rl *r, float *out) {
    const float *lg = r->model->logits;
    const size_t n = r->model->n_logits;
    for (int s = 0; s < 6; ++s) {
        const pchie_ids *ids = &r->word_ids[s];
        out[s] = (ids->n && ids->v[0] >= 0 && (size_t)ids->v[0] < n) ? lg[ids->v[0]] : -1.0e9f;
    }
}
static void release_dec(pchie_maze_rl *r) {
    if (r->have_dec) {
        release_branch(r, &r->dec);
        r->have_dec = false;
    }
}
static pchie_rl_cache_entry *cache_find(pchie_maze_rl *r, const int32_t *rel, size_t n) {
    for (size_t i = 0; i < r->n_cache; ++i)
        if (r->cache[i].n == n && (n == 0 || memcmp(r->cache[i].rel, rel, n * sizeof *rel) == 0)) return &r->cache[i];
    return NULL;
}
static bool eval(pchie_maze_rl *r, const int32_t *rel, size_t n_rel, bool need_value, pchie_rl_eval *out, char *err,
                 size_t cap) {
    pchie_rl_cache_entry *it = cache_find(r, rel, n_rel);
    if (it && (it->e.has_value || !need_value)) {
        ++r->st.model_cache_hits;
        *out = it->e;
        return true;
    }
    if (!r->have_dec) {
        set_err(err, cap, "rl: no decision branch");
        return false;
    }
    uint32_t extra = (uint32_t)r->verdict_ids.n;
    for (size_t i = 0; i < n_rel; ++i) {
        const int s = action_slot(rel[i]);
        extra += s >= 0 ? (uint32_t)r->word_ids[s].n : 1u;
    }
    if (r->dec.n_past + extra > r->max_ctx) {
        set_err(err, cap, "rl: context budget exceeded at leaf (fail closed)");
        return false;
    }
    pchie_err pe;
    memset(&pe, 0, sizeof pe);
    pchie_g4_branch b = pchie_g4_new_branch();
    if (!pchie_nemo_fork(r->model, &r->dec, &b, &pe)) {
        set_err(err, cap, "rl: fork failed: %s", pe.msg);
        return false;
    }
    for (size_t i = 0; i < n_rel; ++i) {
        const int s = action_slot(rel[i]);
        if (s < 0) continue;
        for (size_t k = 0; k < r->word_ids[s].n; ++k) fwd(r, &b, r->word_ids[s].v[k]);
    }
    pchie_rl_eval e;
    memset(&e, 0, sizeof e);
    copy6(r, e.lg6);
    if (need_value) {
        for (size_t k = 0; k < r->verdict_ids.n; ++k) fwd(r, &b, r->verdict_ids.v[k]);
        const float *lg = r->model->logits;
        const size_t nl = r->model->n_logits;
        double l[3];
        for (int k = 0; k < 3; ++k)
            l[k] = (r->verdict_id[k] >= 0 && (size_t)r->verdict_id[k] < nl) ? (double)lg[r->verdict_id[k]] : -1.0e9;
        const double m = l[0] > l[1] ? (l[0] > l[2] ? l[0] : l[2]) : (l[1] > l[2] ? l[1] : l[2]);
        const double e0 = pc_exp(l[0] - m), e1 = pc_exp(l[1] - m), e2 = pc_exp(l[2] - m);
        e.vq = to_q20(e0 / (e0 + e1 + e2));
        e.has_value = true;
    }
    release_branch(r, &b);
    ++r->st.model_leaf_evals;
    if (!it) {
        if (r->n_cache == r->cap_cache) {
            const size_t c2 = r->cap_cache ? r->cap_cache * 2 : 32;
            pchie_rl_cache_entry *v = realloc(r->cache, c2 * sizeof *v);
            if (!v) { set_err(err, cap, "out of memory"); return false; }
            r->cache = v;
            r->cap_cache = c2;
        }
        it = &r->cache[r->n_cache];
        it->rel = n_rel ? malloc(n_rel * sizeof *rel) : NULL;
        if (n_rel && !it->rel) { set_err(err, cap, "out of memory"); return false; }
        if (n_rel) memcpy(it->rel, rel, n_rel * sizeof *rel);
        it->n = n_rel;
        ++r->n_cache;
    }
    it->e = e;
    *out = e;
    return true;
}

/* Model edges over legal actions; a gate-rejected token keeps prior 0 (fail closed). Sorted by token. */
bool pchie_maze_rl_model_edges(pchie_maze_rl *r, const int32_t *acts, size_t n, const float *lg6, float temp, uint64_t seed,
                        pchie_reject_gate *gate, const int32_t *prefix, size_t n_prefix, pchie_puct_edge *out, size_t *n_out) {
    *n_out = 0;
    float lg[8];
    for (size_t i = 0; i < n; ++i) {
        const int s = action_slot(acts[i]);
        lg[i] = s >= 0 ? lg6[s] : -1.0e9f;
    }
    pchie_puct_edge raw[8];
    const size_t nr = pchie_puct_priors_from_logits(lg, n, (int)n, temp, seed, raw);
    int32_t *pp = malloc((n_prefix + 1) * sizeof *pp);
    if (!pp) return false;
    if (n_prefix) memcpy(pp, prefix, n_prefix * sizeof *pp);
    for (size_t i = 0; i < nr; ++i) {
        pchie_puct_edge ed = raw[i];
        if (ed.token < 0 || (size_t)ed.token >= n) continue;
        ed.token = acts[ed.token];
        pp[n_prefix] = ed.token;
        if (!pchie_reject_gate_pass(gate, pp, n_prefix + 1)) {
            ed.prior_q20 = 0;
            ++r->st.gate_fail_closed;
        }
        out[(*n_out)++] = ed;
    }
    free(pp);
    for (size_t i = 1; i < *n_out; ++i) { /* tokens are distinct */
        const pchie_puct_edge x = out[i];
        size_t j = i;
        while (j > 0 && x.token < out[j - 1].token) { out[j] = out[j - 1]; --j; }
        out[j] = x;
    }
    return true;
}

int32_t pchie_maze_rl_pick(const pchie_puct_search *S) {
    const pchie_puct_node *root = &S->nodes[0];
    int best = -1;
    uint32_t best_n = 0;
    int64_t best_q = 0;
    int32_t best_tok = 0;
    for (size_t i = 0; i < root->n_edges; ++i) {
        const pchie_puct_edge *e = &root->edges[i];
        uint32_t n = 0;
        int64_t q = 0;
        if (e->child != 0xFFFFFFFFu && e->child < S->n_nodes) {
            n = S->nodes[e->child].n;
            q = n ? S->nodes[e->child].w / (int64_t)n : 0;
        }
        const uint32_t lead = n > best_n ? n - best_n : best_n - n;
        const bool tie = lead <= 1u;
        const bool better = best < 0 || (!tie && n > best_n) || (tie && (q > best_q || (q == best_q && e->token < best_tok)));
        if (better) {
            best = (int)i;
            best_n = n;
            best_q = q;
            best_tok = e->token;
        }
    }
    return best < 0 ? 0 : root->edges[best].token;
}

/* token_path: prefix + the edge tokens down p.path. *out malloc'd. */
static bool token_path(const pchie_puct_search *S, const pchie_puct_pick *p, const int32_t *prefix, size_t n_prefix,
                       int32_t **out, size_t *n_out) {
    *out = malloc((n_prefix + p->path_len + 1) * sizeof **out);
    if (!*out) return false;
    if (n_prefix) memcpy(*out, prefix, n_prefix * sizeof **out);
    size_t n = n_prefix;
    for (size_t i = 1; i < p->path_len; ++i) {
        const uint32_t id = p->path[i];
        if (id >= S->n_nodes) break;
        const pchie_puct_node *nd = &S->nodes[id];
        if (nd->parent >= S->n_nodes) break;
        const pchie_puct_node *par = &S->nodes[nd->parent];
        if (nd->edge_in >= par->n_edges) break;
        (*out)[n++] = par->edges[nd->edge_in].token;
    }
    *n_out = n;
    return true;
}

/* Loop guard cautious check: a move whose landing is unsafe is dropped while a safe one exists. */
static size_t careful(const pchie_maze_traits *tr, const void *g, int32_t *legal, size_t n) {
    int32_t safe[8];
    size_t ns = 0;
    for (size_t i = 0; i < n; ++i) {
        void *c = state_dup(tr, g);
        if (c && tr->apply(tr->ctx, c, legal[i]) && !tr->unsafe(tr->ctx, c)) safe[ns++] = legal[i];
        state_free(tr, c);
    }
    if (ns > 0 && ns < n) {
        memcpy(legal, safe, ns * sizeof *safe);
        return ns;
    }
    return n;
}

typedef struct { const pchie_maze_traits *tr; const void *g; } next_key_ctx;
static bool next_key(void *vctx, int action, uint64_t *key) {
    const next_key_ctx *c = vctx;
    void *s = state_dup(c->tr, c->g);
    bool ok = s && c->tr->apply(c->tr->ctx, s, action) && c->tr->state_key(c->tr->ctx, s, key);
    state_free(c->tr, s);
    return ok;
}

static void l2_query(pchie_maze_rl *r, uint32_t task_id, const int32_t *obs, size_t n_obs, const void *g,
                     const pchie_maze_traits *tr, const int32_t *prefix, size_t n_prefix, pchie_reject_gate *gate,
                     pchie_puct_edge *edges, size_t n_edges) {
    pchie_situation_key key;
    memset(&key, 0, sizeof key);
    key.task_id = task_id;
    key.obs_tokens = obs;
    key.n_obs = n_obs;
    memcpy(key.weights_hash, r->weights_hash, 32);
    key.domain_version = r->domain_version;
    uint8_t sit[32] = {0};
    (void)pchie_situation_hash(&key, sit);
    ++r->st.mem_queries;
    const pchie_memory_row *row = NULL;
    (void)pchie_plan_memory_query(r->memory, &key, &row);
    const char *result = "miss";
    char row_hex[65] = "";
    if (row && row->n_plan) {
        pchie_rl_to_hex(row->row_hash, 32, row_hex);
        const int32_t a = row->plan_fragment[0];
        bool legal_ok = false;
        int32_t la[8];
        const size_t nl = tr->legal(tr->ctx, g, la);
        for (size_t i = 0; i < nl; ++i) legal_ok = legal_ok || la[i] == a;
        void *probe = state_dup(tr, g);
        legal_ok = legal_ok && probe && tr->apply(tr->ctx, probe, a);
        state_free(tr, probe);
        int32_t *pp = malloc((n_prefix + 1) * sizeof *pp);
        bool gate_ok = false;
        if (pp) {
            if (n_prefix) memcpy(pp, prefix, n_prefix * sizeof *pp);
            pp[n_prefix] = a;
            gate_ok = pchie_reject_gate_pass(gate, pp, n_prefix + 1);
            free(pp);
        }
        pchie_puct_edge *hit = NULL;
        for (size_t i = 0; i < n_edges; ++i)
            if (edges[i].token == a) hit = &edges[i];
        if (legal_ok && gate_ok && hit) {
            const uint64_t keep = (uint64_t)(Q20 - r->mem_boost_q20);
            for (size_t i = 0; i < n_edges; ++i) edges[i].prior_q20 = (uint32_t)(((uint64_t)edges[i].prior_q20 * keep) >> 20);
            hit->prior_q20 += (uint32_t)r->mem_boost_q20;
            ++r->st.mem_hits;
            result = "hit";
        } else {
            ++r->st.mem_rejected;
            result = gate_ok ? "hit_rejected_illegal" : "hit_rejected_gate";
        }
    } else {
        ++r->st.mem_misses;
    }
    pchie_buf o;
    pchie_buf_init(&o);
    char sh[65];
    pchie_rl_to_hex(sit, 32, sh);
    bool ok = pchie_buf_append_str(&o, "{\"run\":\"") && pchie_rl_json_escape(&o, r->run_label ? r->run_label : "") &&
              pchie_buf_printf(&o, "\",\"decision\":%llu,\"task\":%u,\"situation\":\"%s\",\"result\":\"%s\",\"row\":\"%s\"}",
                               (unsigned long long)r->st.decisions, task_id, sh, result, row_hex);
    if (ok) {
        const char *line = pchie_buf_cstr(&o);
        if (r->qbp_log && *r->qbp_log) {
            char e2[160];
            if (!pchie_rl_chain_append_jsonl(&r->qbp_chain, r->qbp_log, line, e2, sizeof e2)) snprintf(r->last_err, sizeof r->last_err, "%s", e2);
        } else {
            pchie_rl_chain_append(&r->qbp_chain, o.data, o.len);
        }
    }
    pchie_buf_free(&o);
}

static bool seal(pchie_maze_rl *r, uint32_t task_id, const int32_t *obs, size_t n_obs, const pchie_puct_search *S, int32_t act) {
    const pchie_puct_node *root = &S->nodes[0];
    pchie_decision_tuple t;
    pchie_decision_tuple_init(&t);
    pchie_buf b, o;
    pchie_buf_init(&b);
    pchie_buf_init(&o);
    bool ok = pchie_rl_append_u32(&b, task_id) && pchie_rl_append_u32(&b, (uint32_t)n_obs);
    for (size_t i = 0; ok && i < n_obs; ++i) ok = pchie_rl_append_i32(&b, obs[i]);
    static const uint8_t zero[32] = {0};
    ok = ok && pchie_buf_append(&b, zero, 32); /* belief digest (L4 off) */
    if (ok) pchie_sha256(b.data, b.len, t.state_hash);
    const size_t ne = root->n_edges;
    t.options = ne ? malloc(ne * sizeof *t.options) : NULL;
    t.distribution_q20 = ne ? malloc(ne * sizeof *t.distribution_q20) : NULL;
    uint32_t *cnt = ne ? malloc(ne * sizeof *cnt) : NULL;
    ok = ok && (!ne || (t.options && t.distribution_q20 && cnt));
    uint64_t total = 0;
    for (size_t i = 0; ok && i < ne; ++i) {
        const pchie_puct_edge *e = &root->edges[i];
        t.options[i] = e->token;
        cnt[i] = (e->child != 0xFFFFFFFFu && e->child < S->n_nodes) ? S->nodes[e->child].n : 0u;
        total += cnt[i];
    }
    int32_t conf = 0;
    for (size_t i = 0; ok && i < ne; ++i) {
        const int32_t q = total ? (int32_t)(((uint64_t)cnt[i] << 20) / total) : 0;
        t.distribution_q20[i] = q;
        if (q > conf) conf = q;
    }
    free(cnt);
    t.n_options = t.n_distribution = ok ? ne : 0;
    t.decision = act;
    t.confidence_q20 = conf;
    memcpy(t.weights_hash, r->weights_hash, 32);
    t.blank_control_decision = -1;
    t.verifier_verdict = 0xFF;
    uint8_t s[32] = {0};
    ok = ok && pchie_seal_decision_tuple(&t, s);
    char h1[65], h2[65], h3[65];
    pchie_rl_to_hex(t.state_hash, 32, h1);
    pchie_rl_to_hex(t.weights_hash, 32, h2);
    pchie_rl_to_hex(s, 32, h3);
    ok = ok && pchie_buf_append_str(&o, "{\"run\":\"") && pchie_rl_json_escape(&o, r->run_label ? r->run_label : "") &&
         pchie_buf_printf(&o, "\",\"decision\":%llu,\"task\":%u,\"state_hash\":\"%s\",\"options\":[",
                          (unsigned long long)r->st.decisions, task_id, h1);
    for (size_t i = 0; ok && i < t.n_options; ++i) ok = pchie_buf_printf(&o, "%s%d", i ? "," : "", t.options[i]);
    ok = ok && pchie_buf_append_str(&o, "],\"distribution_q20\":[");
    for (size_t i = 0; ok && i < t.n_distribution; ++i) ok = pchie_buf_printf(&o, "%s%d", i ? "," : "", t.distribution_q20[i]);
    ok = ok && pchie_buf_printf(&o, "],\"decision_token\":%d,\"confidence_q20\":%d,\"weights_hash\":\"%s\",\"blank_control\":-1,\"verifier\":255,\"seal\":\"%s\"}",
                                act, conf, h2, h3);
    if (ok) {
        const char *line = pchie_buf_cstr(&o);
        if (r->tuple_log && *r->tuple_log) {
            char e2[160];
            if (!pchie_rl_chain_append_jsonl(&r->tuple_chain, r->tuple_log, line, e2, sizeof e2)) snprintf(r->last_err, sizeof r->last_err, "%s", e2);
        } else {
            pchie_rl_chain_append(&r->tuple_chain, o.data, o.len);
        }
    }
    pchie_buf_free(&b);
    pchie_buf_free(&o);
    if (ok && r->n_tuples == r->cap_tuples) {
        const size_t c2 = r->cap_tuples ? r->cap_tuples * 2 : 16;
        pchie_decision_tuple *v = realloc(r->tuples, c2 * sizeof *v);
        uint8_t(*sv)[32] = v ? realloc(r->seals, c2 * sizeof *sv) : NULL;
        if (v) r->tuples = v;
        if (sv) { r->seals = sv; r->cap_tuples = c2; }
        else ok = false;
    }
    if (!ok) { pchie_decision_tuple_free(&t); return false; }
    r->tuples[r->n_tuples] = t;
    memcpy(r->seals[r->n_tuples], s, 32);
    ++r->n_tuples;
    ++r->st.tuples_sealed;
    return true;
}

/* Caps first (they only lower priors), then proposals (legal + gate, like an L2 hit). */
static bool research_adjust(pchie_maze_rl *r, uint32_t task_id, const void *g, const pchie_maze_traits *tr,
                            const int32_t *prefix, size_t n_prefix, pchie_reject_gate *gate, pchie_puct_edge *edges,
                            size_t n_edges, char *err, size_t cap) {
    if (!tr->research_view) {
        set_err(err, cap, "rl: research layers need a view this maze does not provide (fail closed)");
        return false;
    }
    int32_t legal[8];
    for (size_t i = 0; i < n_edges; ++i) legal[i] = edges[i].token;
    pchie_research_view v;
    memset(&v, 0, sizeof v);
    tr->research_view(tr->ctx, g, &v);
    const pchie_research_proposal *props = NULL;
    const pchie_research_cap *caps = NULL;
    size_t np = 0, nc = 0;
    if (cap) err[0] = '\0';
    if (!r->research->advise(r->research->ctx, task_id, &v, legal, n_edges, &props, &np, &caps, &nc, err, cap)) return false;
    for (size_t c = 0; c < nc; ++c)
        for (size_t i = 0; i < n_edges; ++i)
            if (edges[i].token == caps[c].token) {
                const int64_t s = caps[c].score_q20 < 0 ? 0 : (caps[c].score_q20 > Q20 ? Q20 : caps[c].score_q20);
                const uint64_t capped = ((uint64_t)edges[i].prior_q20 * (uint64_t)(s + Q20)) >> 21;
                if (capped < edges[i].prior_q20) {
                    edges[i].prior_q20 = (uint32_t)capped;
                    ++r->st.research_capped;
                }
            }
    int32_t *pp = malloc((n_prefix + 1) * sizeof *pp);
    if (!pp) { set_err(err, cap, "out of memory"); return false; }
    if (n_prefix) memcpy(pp, prefix, n_prefix * sizeof *pp);
    for (size_t k = 0; k < np; ++k) {
        ++r->st.research_proposals;
        pchie_puct_edge *hit = NULL;
        for (size_t i = 0; i < n_edges; ++i)
            if (edges[i].token == props[k].token) hit = &edges[i];
        bool ok = hit != NULL && hit->prior_q20 > 0;
        if (ok) {
            void *probe = state_dup(tr, g);
            ok = probe && tr->apply(tr->ctx, probe, props[k].token);
            state_free(tr, probe);
        }
        if (ok) {
            pp[n_prefix] = props[k].token;
            ok = pchie_reject_gate_pass(gate, pp, n_prefix + 1);
        }
        const int32_t share = props[k].share_q20 < 0 ? 0 : (props[k].share_q20 > Q20 ? Q20 : props[k].share_q20);
        if (!ok || share == 0) {
            ++r->st.research_rejected;
            continue;
        }
        const uint64_t keep = (uint64_t)(Q20 - share);
        for (size_t i = 0; i < n_edges; ++i) edges[i].prior_q20 = (uint32_t)(((uint64_t)edges[i].prior_q20 * keep) >> 20);
        hit->prior_q20 += (uint32_t)share;
        ++r->st.research_applied;
    }
    free(pp);
    return true;
}

static bool to_ids_untrusted(pchie_maze_rl *r, const char *text, pchie_ids *out) {
    out->n = 0;
    if (r->model) return pchie_nemo_tokenize_untrusted(r->model, text, out) || true;
    pchie_untrusted_request rq = {text, false, false};
    int32_t *v = NULL;
    size_t n = 0;
    const char *e = "";
    if (!pchie_rl_tokenize_untrusted(&rq, &v, &n, &e)) return false;
    bool ok = true;
    for (size_t i = 0; ok && i < n; ++i) ok = pchie_ids_push(out, v[i]);
    free(v);
    return ok;
}

bool pchie_maze_rl_decide(pchie_maze_rl *r, pchie_pch_stack *stack, const void *g, uint32_t task_id, const int32_t *prefix,
                          size_t n_prefix, const float *task_logits, size_t n_task_logits, pchie_nemo_model *driver_model,
                          pchie_hash_chain *chain, int budget, uint64_t step_seed, const pchie_maze_traits *tr, int32_t *act,
                          char *err, size_t cap) {
    *act = 0;
    if (pchie_maze_rl_unwired_flag_on(r)) {
        set_err(err, cap, "rl: L3/L4/L5/L6 flag set but not wired into the maze loop (fail closed)");
        return false;
    }
    if (pchie_maze_rl_needs_model(r) && !r->model) {
        set_err(err, cap, "rl: model prior/value requested without a model (fail closed)");
        return false;
    }
    if (r->flags.qbp && !r->memory) {
        set_err(err, cap, "rl: qbp set without a plan-memory store (fail closed)");
        return false;
    }
    pchie_loop_guard *lgd = r->loop_guard;
    const bool lg_force = lgd && pchie_loop_guard_forcing(lgd);
    const bool lg_careful = lgd && (pchie_loop_guard_forcing(lgd) || pchie_loop_guard_cautious(lgd)) && tr->unsafe;
    if (lgd) {
        step_seed = pchie_loop_guard_reseed(lgd, step_seed);
        budget = pchie_loop_guard_budget(lgd, budget);
    }
    pchie_mcts *M = &stack->search;
    if (!pchie_mcts_reset(M, step_seed, task_id) || M->puct.n_nodes == 0) {
        set_err(err, cap, "empty tree");
        return false;
    }
    cache_clear(r);
    bool ret = false;
    pchie_buf obs_text;
    pchie_buf_init(&obs_text);
    pchie_ids obs, prime;
    pchie_ids_init(&obs);
    pchie_ids_init(&prime);
    pchie_puct_edge *edges = NULL;
    size_t n_edges = 0;
    int32_t *path = NULL, *le_acts = NULL;
    pchie_puct_pick p;
    pchie_puct_pick_init(&p);
    void *scratch = NULL;
    const float *lg_eval = task_logits;
    const size_t n_lg_eval = task_logits ? n_task_logits : 0;

    if (!tr->obs_text(tr->ctx, g, task_id, &obs_text) || !to_ids_untrusted(r, pchie_buf_cstr(&obs_text), &obs)) {
        set_err(err, cap, "out of memory");
        goto done;
    }
    float root6[6] = {0, 0, 0, 0, 0, 0};
    if (pchie_maze_rl_needs_model(r)) {
        for (size_t i = 0; i < obs.n; ++i) pchie_ids_push(&prime, obs.v[i]); /* L2 keys and seals keep the plain obs */
        if (lg_force && lgd->note[0]) {
            pchie_buf nt;
            pchie_buf_init(&nt);
            pchie_ids ntk;
            pchie_ids_init(&ntk);
            if (pchie_buf_append_str(&nt, "\n") && pchie_buf_append_str(&nt, lgd->note)) {
                pchie_nemo_tokenize_untrusted(r->model, pchie_buf_cstr(&nt), &ntk);
                for (size_t i = 0; i < ntk.n; ++i) pchie_ids_push(&prime, ntk.v[i]);
            }
            pchie_ids_free(&ntk);
            pchie_buf_free(&nt);
        }
        if (prime.oom) { set_err(err, cap, "out of memory"); goto done; }
        if (!prime_decision(r, prime.v, prime.n, err, cap)) goto done;
        copy6(r, root6);
    }
    int32_t legal[8];
    size_t n_legal = tr->legal(tr->ctx, g, legal);
    if (lg_force && tr->state_key) {
        next_key_ctx nk = {tr, g};
        int il[8], keep[8];
        for (size_t i = 0; i < n_legal; ++i) il[i] = legal[i];
        const size_t nkp = pchie_loop_guard_root_filter(lgd, il, n_legal, next_key, &nk, keep);
        for (size_t i = 0; i < nkp; ++i) legal[i] = keep[i];
        n_legal = nkp;
    }
    if (lg_careful) n_legal = careful(tr, g, legal, n_legal);
    if (n_legal == 0) {
        release_dec(r);
        set_err(err, cap, "no legal actions");
        goto done;
    }
    float temp = M->puct.cfg.prior_temp;
    if (!(temp > 0.0f)) temp = 1.0f;
    const uint64_t seed0 = M->puct.nodes[0].seed;
    if (prior_model(r)) {
        edges = malloc(8 * sizeof *edges);
        if (!edges || !pchie_maze_rl_model_edges(r, legal, n_legal, root6, temp, seed0, &stack->leaf.gate, prefix, n_prefix, edges, &n_edges)) {
            set_err(err, cap, "out of memory");
            goto done;
        }
    } else {
        r->st.oracle_calls += n_legal;
        if (!tr->official_edges(tr->ctx, legal, n_legal, g, task_id, task_logits, n_task_logits, driver_model, temp, seed0,
                                &edges, &n_edges)) {
            n_edges = 0;
        }
    }
    if (n_edges == 0) {
        release_dec(r);
        set_err(err, cap, "no expansion edges");
        goto done;
    }
    if (r->flags.qbp && r->memory)
        l2_query(r, task_id, obs.v, obs.n, g, tr, prefix, n_prefix, &stack->leaf.gate, edges, n_edges);
    if (research_on(r) &&
        !research_adjust(r, task_id, g, tr, prefix, n_prefix, &stack->leaf.gate, edges, n_edges, err, cap)) {
        release_dec(r);
        goto done;
    }
    pchie_mcts_expand(M, 0, edges, n_edges, chain);

    for (int i = 0; i < budget; ++i) {
        if (!pchie_mcts_select(M, &p, chain)) {
            release_dec(r);
            set_err(err, cap, "select failed");
            goto done;
        }
        size_t n_path = 0;
        free(path);
        path = NULL;
        if (!token_path(&M->puct, &p, prefix, n_prefix, &path, &n_path)) { set_err(err, cap, "out of memory"); goto done; }
        state_free(tr, scratch);
        scratch = state_dup(tr, g);
        if (!scratch) { set_err(err, cap, "out of memory"); goto done; }
        bool legal_path = true;
        const int32_t *rel = path + n_prefix;
        size_t n_rel = 0;
        for (size_t k = n_prefix; k < n_path; ++k) {
            ++n_rel;
            if (!tr->apply(tr->ctx, scratch, path[k])) {
                legal_path = false;
                break;
            }
        }
        const bool gate_pass = legal_path && pchie_reject_gate_pass(&stack->leaf.gate, path, n_path);
        const bool reached = legal_path && tr->goal(tr->ctx, scratch, task_id);
        const bool term = !legal_path || reached || p.terminal;
        double v = 0.0;
        pchie_rl_eval ev;
        bool have_ev = false;
        if (gate_pass) {
            int32_t tmp[8];
            if (value_src(r) == PCHIE_VALUE_ORACLE) {
                v = oracle(r, tr, scratch, task_id);
            } else if (reached) {
                v = 1.0;
            } else if (tr->legal(tr->ctx, scratch, tmp) == 0) {
                v = 0.0;
            } else if (value_src(r) == PCHIE_VALUE_NULL) {
                v = 0.5;
            } else {
                if (!eval(r, rel, n_rel, true, &ev, err, cap)) {
                    release_dec(r);
                    goto done;
                }
                have_ev = true;
                v = (double)ev.vq / (double)PCHIE_PUCT_Q20;
            }
        } else {
            ++r->st.gate_fail_closed;
        }
        (void)pchie_cpu_leaf_evaluate(&stack->leaf, pchie_proposal_from(path, n_path), lg_eval, n_lg_eval,
                                      (uint32_t)n_path, 0.0, NULL, 0, term);
        const uint32_t vq = (value_src(r) != PCHIE_VALUE_ORACLE && have_ev) ? ev.vq : to_q20(v);
        if (term || !gate_pass) {
            pchie_mcts_mark_terminal(M, p.leaf, vq);
        } else {
            int32_t leg[8];
            size_t n_leg = tr->legal(tr->ctx, scratch, leg);
            if (lg_careful) n_leg = careful(tr, scratch, leg, n_leg);
            bool expanded = false;
            if (n_leg) {
                const uint64_t sd = M->puct.nodes[p.leaf].seed;
                pchie_puct_edge *le = NULL;
                size_t n_le = 0;
                if (prior_model(r)) {
                    if (!have_ev) {
                        if (!eval(r, rel, n_rel, value_src(r) == PCHIE_VALUE_MODEL, &ev, err, cap)) {
                            release_dec(r);
                            goto done;
                        }
                        have_ev = true;
                    }
                    le = malloc(8 * sizeof *le);
                    if (!le || !pchie_maze_rl_model_edges(r, leg, n_leg, ev.lg6, temp, sd, &stack->leaf.gate, path, n_path, le, &n_le)) {
                        free(le);
                        set_err(err, cap, "out of memory");
                        goto done;
                    }
                } else {
                    r->st.oracle_calls += n_leg;
                    if (!tr->official_edges(tr->ctx, leg, n_leg, scratch, task_id, task_logits, n_task_logits, driver_model,
                                            temp, sd, &le, &n_le))
                        n_le = 0;
                }
                if (n_le) {
                    pchie_mcts_expand(M, p.leaf, le, n_le, chain);
                    expanded = true;
                }
                free(le);
            }
            if (!expanded) pchie_mcts_mark_terminal(M, p.leaf, vq);
        }
        pchie_mcts_record_leaf(M, p.leaf, vq, gate_pass, pchie_reject_gate_last_token(&stack->leaf.gate), chain);
        pchie_mcts_backup(M, &p, vq, chain);
    }
    {
        const pchie_puct_search *S = &M->puct;
        if (S->n_nodes == 0 || !S->nodes[0].expanded || S->nodes[0].n_edges == 0) {
            release_dec(r);
            set_err(err, cap, "empty commit");
            goto done;
        }
        if (value_src(r) == PCHIE_VALUE_ORACLE) {
            r->st.oracle_calls += S->nodes[0].n_edges;
            *act = tr->official_pick(tr->ctx, S, g, task_id);
        } else {
            *act = pchie_maze_rl_pick(S);
        }
        const uint64_t d = pchie_mcts_digest(M);
        r->st.tree_digest = r->st.tree_digest ? pchie_hash_mix64(r->st.tree_digest, d) : pchie_hash_mix64(PCHIE_FNV_OFFSET, d);
        if (!seal(r, task_id, obs.v, obs.n, S, *act)) { set_err(err, cap, "out of memory"); goto done; }
        if (research_on(r)) {
            void *after = state_dup(tr, g);
            pchie_research_view v;
            memset(&v, 0, sizeof v);
            if (after) {
                (void)tr->apply(tr->ctx, after, *act);
                tr->research_view(tr->ctx, after, &v);
            }
            r->research->decided(r->research->ctx, *act, &v);
            state_free(tr, after);
        }
        ++r->st.decisions;
        release_dec(r);
        if (r->on_decision) r->on_decision(r->on_decision_ctx, r);
        ret = true;
    }
done:
    if (!ret) release_dec(r); /* every C++ failure path after the prime releases it too */
    state_free(tr, scratch);
    free(path);
    free(le_acts);
    free(edges);
    pchie_puct_pick_free(&p);
    pchie_ids_free(&obs);
    pchie_ids_free(&prime);
    pchie_buf_free(&obs_text);
    return ret;
}

/* ---- B1 observation text ---- */
bool pchie_b1_obs_text(const pchie_maze *g, uint32_t task_id, pchie_buf *o) {
    o->len = 0;
    pchie_cell tc = PCHIE_CELL_EXIT;
    const char *tn = "Exit";
    switch (task_id) {
        case 5: case 6: tc = PCHIE_CELL_KEYA; tn = "Key"; break;
        case 7: case 8: tc = PCHIE_CELL_DOORA; tn = "Door"; break;
        default: break;
    }
    int tx = -1, ty = -1;
    if (!pchie_maze_find(g, tc, &tx, &ty) && tc == PCHIE_CELL_KEYA) { tx = g->x; ty = g->y; }
    bool ok = pchie_buf_printf(o, "At x=%d y=%d. %s at x=%d y=%d. Key held: %s.\nView (# wall . floor K key D door E exit O pit @ you):\n",
                               g->x, g->y, tn, tx, ty, g->have_key ? "yes" : "no");
    for (int dy = -2; ok && dy <= 2; ++dy) {
        char row[6];
        for (int dx = -2; dx <= 2; ++dx) {
            const int x = g->x + dx, y = g->y + dy;
            char c = '#';
            if (dx == 0 && dy == 0) c = '@';
            else switch (pchie_maze_cell(g, x, y)) {
                case PCHIE_CELL_FLOOR: case PCHIE_CELL_START: c = '.'; break;
                case PCHIE_CELL_WALL: c = '#'; break;
                case PCHIE_CELL_KEYA: c = 'K'; break;
                case PCHIE_CELL_DOORA: c = g->door_open ? '.' : 'D'; break;
                case PCHIE_CELL_EXIT: c = 'E'; break;
                case PCHIE_CELL_PIT: c = 'O'; break;
            }
            row[dx + 2] = c;
        }
        row[5] = '\n';
        ok = pchie_buf_append(o, row, 6);
    }
    return ok;
}

/* ---- HeadlessMaze::rl_traits ---- */
static bool hm_copy(void *ctx, void *dst, const void *src) {
    (void)ctx;
    pchie_maze_init(dst);
    return pchie_maze_copy(dst, src);
}
static void hm_drop(void *ctx, void *s) { (void)ctx; pchie_maze_free(s); }
static size_t hm_legal(void *ctx, const void *g, int32_t out[8]) {
    (void)ctx;
    pchie_action a[6];
    const uint32_t n = pchie_maze_legal_actions(g, a);
    for (uint32_t i = 0; i < n; ++i) out[i] = (int32_t)a[i];
    return n;
}
static bool hm_apply(void *ctx, void *g, int32_t a) { (void)ctx; return pchie_maze_apply(g, (pchie_action)a); }
static bool hm_goal(void *ctx, const void *g, uint32_t k) { (void)ctx; return pchie_hm_rl_goal(g, k); }
static double hm_oracle(void *ctx, const void *g, uint32_t k) { (void)ctx; return pchie_hm_maze_value(g, k); }
static bool hm_edges(void *ctx, const int32_t *acts, size_t n, const void *g, uint32_t task, const float *logits, size_t n_logits,
                     pchie_nemo_model *model, float temp, uint64_t seed, pchie_puct_edge **out, size_t *n_out) {
    pchie_action a[8];
    for (size_t i = 0; i < n; ++i) a[i] = (pchie_action)acts[i];
    return pchie_hm_official_edges(ctx, a, n, g, task, logits, n_logits, model, temp, seed, out, n_out);
}
static int32_t hm_pick(void *ctx, const pchie_puct_search *S, const void *g, uint32_t k) {
    (void)ctx;
    return pchie_hm_pick_root_action(S, g, k);
}
static bool hm_obs(void *ctx, const void *g, uint32_t k, pchie_buf *out) { (void)ctx; return pchie_b1_obs_text(g, k, out); }
static bool hm_key(void *ctx, const void *g, uint64_t *key) { (void)ctx; *key = pchie_hm_lg_key(g); return true; }
static bool hm_unsafe(void *ctx, const void *g) { (void)ctx; return pchie_maze_in_pit(g); }
static bool hm_view(void *ctx, const void *g, pchie_research_view *v) { (void)ctx; *v = pchie_hm_research_view(g); return true; }

static bool hook_engaged(void *ctx) { return pchie_maze_rl_engaged(ctx); }
static bool hook_decide(void *ctx, struct pchie_headless_maze *hm, pchie_pch_stack *stack, const pchie_maze *g,
                        uint32_t task_id, const int32_t *actions, size_t n_actions, const float *logits, size_t n_logits,
                        pchie_nemo_model *model, pchie_hash_chain *chain, int budget, uint64_t step_seed, int32_t *act,
                        char *err, size_t err_cap) {
    pchie_maze_rl *r = ctx;
    const pchie_maze_traits tr = {sizeof(pchie_maze), hm_copy, hm_drop, hm_legal, hm_apply, hm_goal, hm_oracle, hm_edges,
                                  hm_pick, hm_obs, hm_key, hm_unsafe, hm_view, hm};
    r->loop_guard = &hm->lg;
    return pchie_maze_rl_decide(r, stack, g, task_id, actions, n_actions, logits, n_logits, model, chain, budget, step_seed,
                                &tr, act, err, err_cap);
}
pchie_maze_rl_hook pchie_maze_rl_hm_hook(pchie_maze_rl *r) {
    pchie_maze_rl_hook h = {hook_engaged, hook_decide, r};
    return h;
}
