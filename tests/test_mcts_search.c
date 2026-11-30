/* Bolt PCHIE (C port) - MctsSearch wrapper around the PUCT search, coordinator-only opaque records.
 * Port of tests/pchie_mcts_search_test.cpp, same output. The synthetic prior path is a LABELED UNIT-TEST FIXTURE
 * ONLY. The real-weight path loads the GGUF named by PCHIE_MODEL / PCHIE_MODELS (the forward pool size comes from
 * PCHIE_THREADS, default 1; every size must print the same lines). */
#include "pchie_c/gate.h"
#include "pchie_c/gguf.h"
#include "pchie_c/mcts.h"
#include "pchie_c/nemo_model.h"
#include "pchie_c/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[MCTS] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}

static uint64_t fnv_bytes(const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < n; ++i) { h ^= (uint64_t)b[i]; h *= 1099511628211ULL; }
    return h;
}
static void hex32(const uint8_t d[32], char out[65]) {
    for (int i = 0; i < 32; ++i) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

typedef struct { uint32_t kinds[4096]; size_t n; } recorder;
static void on_record(void *ctx, uint32_t kind) {
    recorder *r = ctx;
    if (r->n < sizeof r->kinds / sizeof r->kinds[0]) r->kinds[r->n++] = kind;
}
static bool rec_has(const recorder *r, uint32_t k) {
    for (size_t i = 0; i < r->n; ++i) if (r->kinds[i] == k) return true;
    return false;
}

static uint32_t to_q20(double v) {
    if (v < 0.0) v = 0.0;
    if (v > 1.0) v = 1.0;
    return (uint32_t)(v * (double)PCHIE_PUCT_Q20);
}

static void run_fixture(pchie_mcts *S, pchie_hash_chain *chain, int budget) {
    pchie_mcts_reset(S, 42, 7);
    const pchie_puct_edge root[2] = {pchie_puct_edge_make(1, (uint32_t)((double)PCHIE_PUCT_Q20 * 0.7)),
                                     pchie_puct_edge_make(2, (uint32_t)((double)PCHIE_PUCT_Q20 * 0.3))};
    pchie_mcts_expand(S, 0, root, 2, chain);
    pchie_puct_pick p;
    pchie_puct_pick_init(&p);
    for (int i = 0; i < budget; ++i) {
        if (!pchie_mcts_select(S, &p, chain)) break;
        const uint32_t v = (p.token == 1) ? (uint32_t)((double)PCHIE_PUCT_Q20 * 0.7) : (uint32_t)((double)PCHIE_PUCT_Q20 * 0.2);
        if (p.leaf >= S->puct.n_nodes) break;
        if (!p.terminal && !S->puct.nodes[p.leaf].expanded) {
            const pchie_puct_edge e = pchie_puct_edge_make(9, PCHIE_PUCT_Q20 - 1);
            pchie_mcts_expand(S, p.leaf, &e, 1, chain);
        }
        pchie_mcts_record_leaf(S, p.leaf, v, true, -1, chain);
        pchie_mcts_backup(S, &p, v, chain);
    }
    pchie_puct_pick_free(&p);
    int32_t *c = NULL;
    size_t n = 0;
    pchie_mcts_commit(S, chain, &c, &n);
    free(c);
}

static bool same_path(const int32_t *a, size_t an, const int32_t *b, size_t bn) {
    return an == bn && (an == 0 || memcmp(a, b, an * sizeof *a) == 0);
}

static void test_fixture_synthetic_priors(void) {
    pchie_hash_chain a, b;
    pchie_chain_init_fnv(&a);
    pchie_chain_init_fnv(&b);
    recorder ra = {{0}, 0}, rb = {{0}, 0};
    pchie_mcts s1, s2;
    pchie_mcts_init(&s1);
    pchie_mcts_init(&s2);
    s1.on_record = on_record; s1.on_record_ctx = &ra;
    s2.on_record = on_record; s2.on_record_ctx = &rb;
    run_fixture(&s1, &a, 4);
    run_fixture(&s2, &b, 4);

    check(s1.task_id == 7 && s2.task_id == 7, "reset stores task_id (per-task search)");
    check(s1.puct.n_nodes > 1 && s1.puct.nodes[0].expanded, "fixture expands the PUCT root via the wrapper");
    check(pchie_mcts_digest(&s1) != 0 && pchie_mcts_digest(&s1) == pchie_mcts_digest(&s2),
          "fixture digest is nonzero and run-to-run deterministic");
    int32_t *c1 = NULL, *c2 = NULL;
    size_t n1 = 0, n2 = 0;
    pchie_mcts_commit(&s1, NULL, &c1, &n1);
    pchie_mcts_commit(&s2, NULL, &c2, &n2);
    check(n1 > 0 && same_path(c1, n1, c2, n2), "fixture commit path is nonempty and deterministic");
    uint8_t ha[32], hb[32];
    const size_t la = pchie_chain_head(&a, ha), lb = pchie_chain_head(&b, hb);
    check(pchie_chain_length(&a) == pchie_chain_length(&b) && pchie_chain_length(&a) > 0 && la == lb && !memcmp(ha, hb, la),
          "fixture coordinator chain length and FNV head are deterministic");
    check(ra.n > 0 && ra.kinds[0] == PCHIE_REC_EXPANSION, "fixture chain starts with Expansion");
    check(ra.n > 0 && ra.kinds[ra.n - 1] == PCHIE_REC_COMMIT, "fixture chain ends with Commit");
    check(rec_has(&ra, PCHIE_REC_SELECTION) && rec_has(&ra, PCHIE_REC_LEAF_VALUE) && rec_has(&ra, PCHIE_REC_BACKUP) &&
              rec_has(&ra, PCHIE_REC_GATE_VERDICT),
          "fixture chain records Selection, LeafValue, Backup, GateVerdict");

    pchie_mcts s3;
    pchie_mcts_init(&s3);
    pchie_mcts_reset(&s3, 42, 7);
    const pchie_puct_edge e1 = pchie_puct_edge_make(1, PCHIE_PUCT_Q20 - 1);
    pchie_mcts_expand(&s3, 0, &e1, 1, NULL);
    pchie_puct_pick p;
    pchie_puct_pick_init(&p);
    check(pchie_mcts_select(&s3, &p, NULL) && p.terminal == false && p.leaf != 0,
          "first select creates a non-terminal leaf and zeros the pick");
    pchie_mcts_mark_terminal(&s3, p.leaf, PCHIE_PUCT_Q20 / 2);
    pchie_mcts_record_leaf(&s3, p.leaf, PCHIE_PUCT_Q20 / 2, true, -1, NULL);
    pchie_mcts_backup(&s3, &p, PCHIE_PUCT_Q20 / 2, NULL);
    check(pchie_mcts_select(&s3, &p, NULL) && p.terminal == true && p.leaf != 0, "re-hit of a terminal sets pick.terminal");
    pchie_mcts_backup(&s3, &p, PCHIE_PUCT_Q20 / 2, NULL);
    pchie_puct_pick_free(&p);

    uint8_t sha[32];
    pchie_sha256(c1, n1 * sizeof(int32_t), sha);
    const uint64_t fnv = fnv_bytes(c1, n1 * sizeof(int32_t));
    const bool collide8 = memcmp(&fnv, sha, 8) == 0;
    check(!collide8, "commit-path FNV-1a64 != first 8 bytes of SHA-256 (no accidental agreement)");
    if (collide8) printf("[MCTS] ALERT: FNV vs SHA disagreement FAILED on commit path -- report it immediately\n");
    char hx[65];
    hex32(sha, hx);
    printf("[MCTS] fixture digest=0x%016llX commit_sha256=%s fnv=0x%016llX\n", (unsigned long long)pchie_mcts_digest(&s1),
           hx, (unsigned long long)fnv);
    free(c1);
    free(c2);
    pchie_mcts_free(&s1);
    pchie_mcts_free(&s2);
    pchie_mcts_free(&s3);
    pchie_chain_destroy(&a);
    pchie_chain_destroy(&b);
}

/* the token path of a pick: p.path is node ids root..leaf; the root has no inbound token */
static size_t token_path(const pchie_puct_search *S, const pchie_puct_pick *p, int32_t *out) {
    size_t n = 0;
    for (size_t i = 1; i < p->path_len; ++i) {
        const uint32_t id = p->path[i];
        if (id >= S->n_nodes) break;
        const pchie_puct_node *nd = &S->nodes[id];
        if (nd->parent >= S->n_nodes) break;
        const pchie_puct_node *par = &S->nodes[nd->parent];
        if (nd->edge_in >= par->n_edges) break;
        out[n++] = par->edges[nd->edge_in].token;
    }
    return n;
}

typedef struct { pchie_g4_branch *v; size_t n, cap; } branches;
static bool br_resize(branches *b, size_t n) {
    if (n > b->cap) {
        size_t c = b->cap ? b->cap : 4;
        while (c < n) c *= 2;
        pchie_g4_branch *q = realloc(b->v, c * sizeof *q);
        if (!q) return false;
        b->v = q;
        b->cap = c;
    }
    for (size_t i = b->n; i < n; ++i) b->v[i] = pchie_g4_new_branch();
    if (n > b->n) b->n = n;
    return true;
}

static bool run_real_search(pchie_nemo_model *m, const pchie_g4_branch *root, const float *root_logits, size_t n_root,
                            size_t prompt_len, pchie_hash_chain *chain, uint64_t *digest, int32_t **committed,
                            size_t *n_committed, branches *live) {
    pchie_err err = {{0}};
    pchie_mcts S;
    pchie_mcts_init(&S);
    bool ok = false;
    pchie_puct_pick p;
    pchie_puct_pick_init(&p);
    pchie_reject_gate gate;
    pchie_reject_gate_init_default(&gate);
    const int32_t stops[2] = {1, 106};
    pchie_terminal_policy stop;
    pchie_terminal_policy_init(&stop, stops, 2);
    pchie_puct_edge *e = malloc((n_root ? n_root : 1) * sizeof *e);
    int32_t path[256];
    *committed = NULL;
    *n_committed = 0;
    if (!e) goto done;
    pchie_mcts_reset(&S, 123, 5);
    const int K = 8;
    const float tau = S.puct.cfg.prior_temp;
    if (S.puct.n_nodes == 0) goto done;
    size_t ne = pchie_puct_priors_from_logits(root_logits, n_root, K, tau, S.puct.nodes[0].seed, e);
    pchie_mcts_expand(&S, 0, e, ne, chain);
    live->n = 0;
    if (!br_resize(live, 1) || !pchie_nemo_fork(m, root, &live->v[0], &err)) goto done;
    for (int i = 0; i < 2; ++i) {
        if (!pchie_mcts_select(&S, &p, chain)) goto done;
        if (p.parent >= live->n) goto done;
        if (p.leaf >= live->n && !br_resize(live, (size_t)p.leaf + 1)) goto done;
        if (!p.terminal) {
            pchie_g4_branch nb;
            if (!pchie_nemo_fork(m, &live->v[p.parent], &nb, &err)) goto done;
            live->v[p.leaf] = nb; /* the C++ overwrites the slot (a default branch holds no pages) */
            if (!pchie_nemo_forward(m, &live->v[p.leaf], p.token, &err)) goto done;
        }
        const size_t np = token_path(&S.puct, &p, path);
        const bool term = p.terminal || pchie_terminal_policy_is_terminal(&stop, p.token);
        /* PchCpuLeafPath(0.7, 0.0).Evaluate */
        pchie_leaf_context ctx = pchie_leaf_context_default();
        ctx.depth = (uint32_t)(prompt_len + np);
        ctx.sum_log_prob = 0.0;
        ctx.gate_pass = pchie_pch_gate_pass(&gate, pchie_proposal_from(path, np));
        ctx.hidden_state = m->hidden;
        ctx.hidden_size = m->n_hidden;
        if (term || m->n_logits == 0) ctx.entropy = 0.0;
        else {
            pchie_logit_stats st;
            pchie_logit_stats_init(&st, m->logits, m->n_logits);
            ctx.entropy = st.entropy;
        }
        const uint32_t vq = to_q20(pchie_leaf_eval(0.7, 0.0, &ctx));
        if (term) {
            pchie_mcts_mark_terminal(&S, p.leaf, vq);
        } else {
            if (p.leaf >= S.puct.n_nodes) goto done;
            pchie_puct_edge *e2 = realloc(e, (m->n_logits ? m->n_logits : 1) * sizeof *e2);
            if (!e2) goto done;
            e = e2;
            ne = pchie_puct_priors_from_logits(m->logits, m->n_logits, K, tau, S.puct.nodes[p.leaf].seed, e);
            pchie_mcts_expand(&S, p.leaf, e, ne, chain);
        }
        pchie_mcts_record_leaf(&S, p.leaf, vq, ctx.gate_pass, pchie_reject_gate_last_token(&gate), chain);
        pchie_mcts_backup(&S, &p, vq, chain);
    }
    pchie_mcts_commit(&S, chain, committed, n_committed);
    *digest = pchie_mcts_digest(&S);
    ok = *n_committed > 0 && *digest != 0;
done:
    free(e);
    pchie_terminal_policy_free(&stop);
    pchie_reject_gate_free(&gate);
    pchie_puct_pick_free(&p);
    pchie_mcts_free(&S);
    return ok;
}

static void release_all(pchie_nemo_model *m, branches *b) {
    pchie_err err = {{0}};
    for (size_t i = 0; i < b->n; ++i) pchie_nemo_release(m, &b->v[i], &err);
    free(b->v);
    b->v = NULL;
    b->n = b->cap = 0;
}

static void test_real_little_nemo(void) {
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    const char *te = getenv("PCHIE_THREADS");
    const int threads = te && te[0] ? atoi(te) : 1;
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, threads, &err)) {
        check(false, "real-weight MCTS: NemotronModel::load(Little Nemo) succeeds");
        printf("[MCTS] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    pchie_ids ids, gated;
    pchie_ids_init(&ids);
    pchie_ids_init(&gated);
    pchie_nemo_tokenize(&m, "Hi", &ids);
    if (ids.n == 0) {
        check(false, "real-weight MCTS: tokenize(\"Hi\") nonempty");
        pchie_ids_free(&ids); pchie_ids_free(&gated); pchie_nemo_free(&m);
        return;
    }
    pchie_nemo_init_cache(&m, 32, 16, &err);
    pchie_g4_branch root = pchie_g4_new_branch();
    for (size_t i = 0; i < ids.n; ++i) pchie_nemo_forward(&m, &root, ids.v[i], &err);
    const size_t n_root = m.n_logits;
    float *root_logits = malloc((n_root ? n_root : 1) * sizeof(float));
    if (root_logits && n_root) memcpy(root_logits, m.logits, n_root * sizeof(float));
    check(n_root > 0, "real-weight MCTS: root logits present");
    pchie_nemo_tokenize_no_bos(&m, "Hi", &gated);

    pchie_hash_chain fnv1, fnv2, sha1, sha2;
    pchie_chain_init_fnv(&fnv1); pchie_chain_init_fnv(&fnv2);
    uint64_t d1 = 0, d2 = 0, ds1 = 0, ds2 = 0;
    int32_t *c1, *c2, *cs1, *cs2;
    size_t n1, n2, ns1, ns2;
    branches live1 = {0}, live2 = {0}, ls1 = {0}, ls2 = {0};
    const bool ok1 = run_real_search(&m, &root, root_logits, n_root, gated.n, &fnv1, &d1, &c1, &n1, &live1);
    const bool ok2 = run_real_search(&m, &root, root_logits, n_root, gated.n, &fnv2, &d2, &c2, &n2, &live2);
    check(ok1 && ok2, "real Little Nemo two serial searches complete (budget 2)");
    check(d1 == d2 && d1 != 0, "real Little Nemo PUCT digest is run-to-run deterministic");
    check(same_path(c1, n1, c2, n2) && n1 > 0, "real Little Nemo commit path is run-to-run deterministic");
    uint8_t h1[32], h2[32];
    size_t l1 = pchie_chain_head(&fnv1, h1), l2 = pchie_chain_head(&fnv2, h2);
    check(pchie_chain_length(&fnv1) == pchie_chain_length(&fnv2) && pchie_chain_length(&fnv1) > 0 && l1 == l2 && !memcmp(h1, h2, l1),
          "real Little Nemo FNV chain head is run-to-run deterministic");

    pchie_chain_init_sha256(&sha1); pchie_chain_init_sha256(&sha2);
    (void)run_real_search(&m, &root, root_logits, n_root, gated.n, &sha1, &ds1, &cs1, &ns1, &ls1);
    (void)run_real_search(&m, &root, root_logits, n_root, gated.n, &sha2, &ds2, &cs2, &ns2, &ls2);
    l1 = pchie_chain_head(&sha1, h1);
    l2 = pchie_chain_head(&sha2, h2);
    check(pchie_chain_length(&sha1) == pchie_chain_length(&sha2) && l1 == l2 && !memcmp(h1, h2, l1),
          "real Little Nemo SHA-256 chain head is run-to-run deterministic");
    check(ds1 == d1 && same_path(cs1, ns1, c1, n1), "real Little Nemo digest/commit match the FNV-chain runs");

    uint8_t sha[32];
    pchie_sha256(c1, n1 * sizeof(int32_t), sha);
    const uint64_t fnv = fnv_bytes(c1, n1 * sizeof(int32_t));
    const bool collide8 = memcmp(&fnv, sha, 8) == 0;
    check(!collide8, "real commit-path FNV-1a64 != first 8 bytes of SHA-256");
    if (collide8) printf("[MCTS] ALERT: FNV vs SHA disagreement FAILED on real commit path -- report it immediately\n");
    char hx[65];
    hex32(sha, hx);
    printf("[MCTS] real digest=0x%016llX commit_sha256=%s fnv=0x%016llX n=%zu\n", (unsigned long long)d1, hx,
           (unsigned long long)fnv, n1);

    release_all(&m, &live1); release_all(&m, &live2); release_all(&m, &ls1); release_all(&m, &ls2);
    pchie_nemo_release(&m, &root, &err);
    free(c1); free(c2); free(cs1); free(cs2); free(root_logits);
    pchie_chain_destroy(&fnv1); pchie_chain_destroy(&fnv2); pchie_chain_destroy(&sha1); pchie_chain_destroy(&sha2);
    pchie_ids_free(&ids); pchie_ids_free(&gated);
    pchie_nemo_free(&m);
}

int main(void) {
    printf("[PCH] MctsSearch wrapper tests (synthetic fixture + Little Nemo)\n");
    test_fixture_synthetic_priors();
    test_real_little_nemo();
    printf("[PCH] MctsSearch %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
