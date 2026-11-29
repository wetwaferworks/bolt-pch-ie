/* Bolt PCHIE (C port) - GauntletChainTrace, InjectionChainAudit, DeterminismGauntlet. */
#include "pchie_c/gauntlet.h"
#include "pchie_c/sha256.h"
#include "pchie_c/thread_pool.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- recording chain ---- */
static void trace_clear(pchie_gauntlet_trace *t) {
    t->n = 0;
    for (size_t i = 0; i < t->n_payloads; ++i) free(t->payloads[i]);
    t->n_payloads = 0;
}
static bool trace_grow(pchie_gauntlet_trace *t) {
    if (t->n < t->cap) return true;
    const size_t c = t->cap ? t->cap * 2 : 256;
    uint32_t *k = realloc(t->kinds, c * sizeof *k);
    if (k) t->kinds = k;
    uint8_t (*h)[32] = realloc(t->heads, c * sizeof *h);
    if (h) t->heads = h;
    uint8_t (*f)[8] = realloc(t->fnv_heads, c * sizeof *f);
    if (f) t->fnv_heads = f;
    bool ok = k && h && f;
    if (ok && t->keep_payloads) {
        uint8_t **p = realloc(t->payloads, c * sizeof *p);
        if (p) t->payloads = p;
        size_t *l = realloc(t->payload_lens, c * sizeof *l);
        if (l) t->payload_lens = l;
        ok = p && l;
    }
    if (ok) t->cap = c;
    return ok;
}
static void trace_observer(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    pchie_gauntlet_trace *t = ctx;
    if (r) { /* append */
        (void)pchie_chain_append(&t->fnv, r, NULL);
        if (!trace_grow(t)) { t->oom = true; return; }
        t->kinds[t->n] = r->kind;
        pchie_chain_head(c, t->heads[t->n]);
        pchie_chain_head(&t->fnv, t->fnv_heads[t->n]);
        if (t->keep_payloads) {
            uint8_t *p = malloc(r->payload_len ? r->payload_len : 1);
            if (!p) { t->oom = true; return; }
            if (r->payload_len) memcpy(p, r->payload, r->payload_len);
            t->payloads[t->n] = p;
            t->payload_lens[t->n] = r->payload_len;
            t->n_payloads = t->n + 1;
        }
        ++t->n;
        return;
    }
    /* restore_head(h, n): the SHA chain is already restored */
    const size_t n = pchie_chain_length(c);
    if (n == 0 || n > t->n) {
        if (n == 0) {
            pchie_chain_reset(&t->fnv, NULL);
            trace_clear(t);
        } else {
            static const uint8_t zero[8] = {0};
            pchie_chain_restore_head(&t->fnv, zero, 8, n);
        }
        return;
    }
    if (t->keep_payloads)
        for (size_t i = n; i < t->n_payloads; ++i) free(t->payloads[i]);
    if (t->keep_payloads && n < t->n_payloads) t->n_payloads = n;
    t->n = n;
    pchie_chain_restore_head(&t->fnv, t->fnv_heads[n - 1], 8, n);
}
void pchie_gtrace_init(pchie_gauntlet_trace *t, bool keep_payloads) {
    memset(t, 0, sizeof *t);
    t->keep_payloads = keep_payloads;
    pchie_chain_init_sha256(&t->chain);
    pchie_chain_init_fnv(&t->fnv);
    t->chain.observer = trace_observer;
    t->chain.observer_ctx = t;
}
void pchie_gtrace_reset(pchie_gauntlet_trace *t) {
    pchie_chain_reset(&t->chain, NULL);
    pchie_chain_reset(&t->fnv, NULL);
    trace_clear(t);
}
void pchie_gtrace_free(pchie_gauntlet_trace *t) {
    trace_clear(t);
    free(t->kinds);
    free(t->heads);
    free(t->fnv_heads);
    free(t->payloads);
    free(t->payload_lens);
    pchie_chain_destroy(&t->chain);
    pchie_chain_destroy(&t->fnv);
    memset(t, 0, sizeof *t);
}
uint64_t pchie_gtrace_fnv_head_u64(const pchie_gauntlet_trace *t) {
    uint8_t h[32];
    const size_t n = pchie_chain_head(&t->fnv, h);
    uint64_t v = 0;
    for (size_t i = 0; i < n && i < 8; ++i) v |= (uint64_t)h[i] << (8 * i);
    return v;
}
bool pchie_gtrace_payload_contains(const pchie_gauntlet_trace *t, const char *needle) {
    const size_t nl = needle ? strlen(needle) : 0;
    if (nl == 0) return false;
    for (size_t k = 0; k < t->n_payloads; ++k) {
        const uint8_t *p = t->payloads[k];
        const size_t pl = t->payload_lens[k];
        if (pl < nl) continue;
        for (size_t i = 0; i + nl <= pl; ++i)
            if (memcmp(p + i, needle, nl) == 0) return true;
    }
    return false;
}
pchie_gauntlet_diff pchie_gauntlet_first_diff(const pchie_gauntlet_trace *a, const pchie_gauntlet_trace *b) {
    pchie_gauntlet_diff d;
    memset(&d, 0, sizeof d);
    d.index = -1;
    d.kind_a = d.kind_b = PCHIE_REC_CUSTOM;
    const size_t na = a->n, nb = b->n, n = na < nb ? na : nb;
    for (size_t i = 0; i < n; ++i) {
        if (a->kinds[i] != b->kinds[i] || memcmp(a->heads[i], b->heads[i], 32) != 0) {
            d.index = (long long)i;
            d.kind_a = a->kinds[i];
            d.kind_b = b->kinds[i];
            d.kind_a_present = d.kind_b_present = true;
            return d;
        }
    }
    if (na != nb) {
        d.index = (long long)n;
        if (n < na) { d.kind_a = a->kinds[n]; d.kind_a_present = true; }
        if (n < nb) { d.kind_b = b->kinds[n]; d.kind_b_present = true; }
    }
    return d;
}

/* ---- gauntlet ---- */
void pchie_gauntlet_result_init(pchie_gauntlet_result *r) { memset(r, 0, sizeof *r); }
void pchie_gauntlet_result_free(pchie_gauntlet_result *r) {
    free(r->rows);
    memset(r, 0, sizeof *r);
}
void pchie_gauntlet_init(pchie_gauntlet *g) {
    memset(g, 0, sizeof *g);
    static const int w[5] = {1, 2, 4, 8, 16};
    memcpy(g->workers, w, sizeof w);
    g->n_workers = 5;
    g->runs = 100;
    g->seed = 1;
    g->width = g->height = 16;
    g->pc = g->pr = -1;
}
bool pchie_gauntlet_set_workers(pchie_gauntlet *g, const int *w, size_t n) {
    if (n > sizeof g->workers / sizeof g->workers[0]) return false;
    if (n) memcpy(g->workers, w, n * sizeof *w);
    g->n_workers = n;
    return true;
}
void pchie_gauntlet_hash_actions(const int32_t *acts, size_t n, uint8_t out[32]) {
    uint8_t *b = malloc(n ? n * 4 : 1);
    if (!b) { pchie_sha256(NULL, 0, out); return; }
    for (size_t i = 0; i < n; ++i) {
        const uint32_t v = (uint32_t)acts[i];
        b[i * 4] = (uint8_t)v; b[i * 4 + 1] = (uint8_t)(v >> 8); b[i * 4 + 2] = (uint8_t)(v >> 16); b[i * 4 + 3] = (uint8_t)(v >> 24);
    }
    pchie_sha256(n ? b : NULL, n * 4, out);
    free(b);
}
static bool run_maze(const pchie_gauntlet *g, uint64_t seed, pchie_nemo_model *m, pchie_gauntlet_trace *ch,
                     pchie_maze_result *res) {
    pchie_headless_maze maze;
    pchie_hm_init(&maze, seed, g->width, g->height);
    const bool ok = m ? pchie_hm_run(&maze, m, "", &ch->chain, res) : pchie_hm_run_unit(&maze, "", &ch->chain, res);
    pchie_hm_free(&maze);
    return ok;
}
static bool run_common(const pchie_gauntlet *g, pchie_nemo_model *model, pchie_gauntlet_result *out) {
    pchie_gauntlet_result_free(out);
    if (g->n_workers == 0) { snprintf(out->err, sizeof out->err, "no workers"); return false; }
    if (g->runs <= 0) { snprintf(out->err, sizeof out->err, "no runs"); return false; }
    pchie_gauntlet_trace ref;
    pchie_gtrace_init(&ref, false);
    pchie_gtrace_reset(&ref);
    pchie_maze_result rr;
    pchie_maze_result_init(&rr);
    const bool rok = run_maze(g, g->seed, model, &ref, &rr);
    if (!rok || !rr.ok) {
        snprintf(out->err, sizeof out->err, "%s", rr.err[0] ? rr.err : "reference maze failed");
        pchie_maze_result_free(&rr);
        pchie_gtrace_free(&ref);
        return false;
    }
    pchie_chain_head(&ref.chain, out->ref_head_sha);
    memcpy(out->ref_world_sha, rr.h_world_sha, 32);
    pchie_gauntlet_hash_actions(rr.actions, rr.n_actions, out->ref_actions_sha);
    out->has_ref = true;
    out->ref_chain_length = pchie_chain_length(&ref.chain);
    pchie_maze_result_free(&rr);
    out->rows = calloc(g->n_workers, sizeof *out->rows);
    if (!out->rows) { pchie_gtrace_free(&ref); snprintf(out->err, sizeof out->err, "out of memory"); return false; }
    uint8_t (*hashes)[32] = malloc((size_t)g->runs * sizeof *hashes);
    if (!hashes) { pchie_gtrace_free(&ref); snprintf(out->err, sizeof out->err, "out of memory"); return false; }
    bool all_pass = true;
    for (size_t ci = 0; ci < g->n_workers; ++ci) {
        const int w = g->workers[ci];
        pchie_gauntlet_row *row = &out->rows[out->n_rows++];
        row->workers = w;
        row->runs = g->runs;
        row->first_diff.index = -1;
        row->first_diff.kind_a = row->first_diff.kind_b = PCHIE_REC_CUSTOM;
        row->first_diff_run = -1;
        if (w <= 0 || w > PCHIE_GAUNTLET_MAX_WORKERS) {
            row->unique_hashes = 0;
            row->pass = false;
            all_pass = false;
            snprintf(out->err, sizeof out->err, "invalid workers");
            continue;
        }
        /* the dispatcher hook: the model's forward runs on a w-worker pool for this row, then gets its own back */
        pchie_thread_pool *disp = NULL;
        if (model) {
            disp = pchie_join_dispatcher_new(w);
            if (!disp) { snprintf(out->err, sizeof out->err, "thread pool"); all_pass = false; row->pass = false; continue; }
            pchie_nemo_set_dispatcher(model, disp);
        }
        for (int r = 0; r < g->runs; ++r) {
            uint64_t seed = g->seed;
            if ((int)ci == g->pc && r == g->pr) seed = g->seed + 1; /* labeled unit-test hook only */
            pchie_gauntlet_trace ch;
            pchie_gtrace_init(&ch, false);
            pchie_gtrace_reset(&ch);
            pchie_maze_result res;
            pchie_maze_result_init(&res);
            const bool ok = run_maze(g, seed, model, &ch, &res);
            ++out->total_runs;
            if (!ok || !res.ok) ++row->b1_failures;
            pchie_chain_head(&ch.chain, hashes[r]);
            if (!row->has_head) {
                memcpy(row->head_sha, hashes[r], 32);
                row->has_head = true;
                row->head_fnv = pchie_gtrace_fnv_head_u64(&ch);
            }
            if (row->first_diff.index < 0) {
                const pchie_gauntlet_diff d = pchie_gauntlet_first_diff(&ref, &ch);
                if (d.index >= 0) { row->first_diff = d; row->first_diff_run = r; }
            }
            pchie_maze_result_free(&res);
            pchie_gtrace_free(&ch);
        }
        if (model) {
            pchie_nemo_set_dispatcher(model, NULL);
            pchie_thread_pool_free(disp);
        }
        int u = 0;
        for (int i = 0; i < g->runs; ++i) {
            bool seen = false;
            for (int j = 0; j < i; ++j)
                if (memcmp(hashes[j], hashes[i], 32) == 0) { seen = true; break; }
            if (!seen) ++u;
        }
        row->unique_hashes = u;
        row->pass = row->b1_failures == 0 && row->unique_hashes == 1 && memcmp(row->head_sha, out->ref_head_sha, 32) == 0 &&
                    row->first_diff.index < 0;
        if (!row->pass) all_pass = false;
    }
    free(hashes);
    pchie_gtrace_free(&ref);
    out->pass = all_pass;
    if (!all_pass && !out->err[0]) snprintf(out->err, sizeof out->err, "gauntlet mismatch");
    return all_pass;
}
bool pchie_gauntlet_run_unit(const pchie_gauntlet *g, pchie_gauntlet_result *out) { return run_common(g, NULL, out); }
bool pchie_gauntlet_run(const pchie_gauntlet *g, pchie_nemo_model *m, pchie_gauntlet_result *out) { return run_common(g, m, out); }
bool pchie_gauntlet_run_cuda_unsupported(pchie_gauntlet_result *out) {
    pchie_gauntlet_result_free(out);
    snprintf(out->err, sizeof out->err, "CUDA gauntlet is not built (PCHIE_CUDA=OFF; no GPU path). Not faked.");
    return false;
}
bool pchie_gauntlet_run_b3_unsupported(pchie_gauntlet_result *out) {
    pchie_gauntlet_result_free(out);
    snprintf(out->err, sizeof out->err, "Trace fixture is not built (needs the Trace grader). Not faked.");
    return false;
}
