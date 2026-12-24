/* Bolt PCHIE (C port) - fresh-prefix reconstruction test (register claim T1-G4-FIDELITY).
 * Gizmo's experiment (T1-G4 review, Section 3): the g4_dump golden establishes that the corrected
 * fork_at(12) scenario is self-consistent; this test asks whether the restored state is correct.
 * Identical model, input and configuration in both runs, on the corrected fixture of the T1-G4
 * adjudication (cache 128 x 8, keep_swa_history on, so the parent retains its swa history):
 *   Run A: advance to position 40, then fork backward to position 12.
 *   Run B: a fresh branch, identical initialization, replayed directly to position 12.
 * The state at position 12 is compared first (position, and the relevant KV contents: every layer's
 * K and V rows for positions [0, n_past) in both pools, read through the public read API, so physical
 * page identity cannot enter the comparison). Then six subsequent forward passes (positions 12 to
 * 17, fed the same tokens the parent consumed there) are compared field by field: position, output
 * token (argmax), the full logit vector (FNV hash, plus the largest absolute difference), and the
 * relevant KV contents after each pass.
 *   g4_fidelity MODEL THREADS
 * Output is canonical (no thread count, no timings) so runs at different thread counts can be
 * diffed directly. Exit 0 when the two runs are bit-identical, 1 on the first divergence found
 * (every compared field is printed either way), 2 on a harness error.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/g4_kernels.h"
#include "pchie_c/gemma4.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pchie_g4_model M;
static pchie_thread_pool *POOL;
static int V;
static float *LG;

static void die(const pchie_err *e) {
    printf("ERROR %s\n", e->msg);
    exit(2);
}
static uint64_t hlog(const float *lg, int n) {
    uint64_t h = PCHIE_FNV_OFFSET;
    for (int i = 0; i < n; ++i) {
        uint32_t u;
        memcpy(&u, &lg[i], 4);
        h = pchie_hash_mix64(h, u);
    }
    return h;
}
static int argmax(const float *lg) {
    int best = 0;
    for (int v = 1; v < V; ++v)
        if (lg[v] > lg[best]) best = v;
    return best;
}
static uint64_t lcg = 12345;
static int32_t rtok(void) {
    lcg = lcg * 6364136223846793005ull + 1442695040888963407ull;
    return (int32_t)((lcg >> 33) % (uint64_t)V);
}
/* The relevant KV contents of a branch: for each pool-local layer, for each position below n, the
 * K row then the V row (heads*dim floats each), hashed in that fixed order. */
static uint64_t kv_hash(const pchie_kv_pool *p, const pchie_kv_table *t, uint32_t n) {
    uint64_t h = PCHIE_FNV_OFFSET;
    const uint32_t row = p->heads * p->dim;
    for (uint32_t l = 0; l < p->layers; ++l) {
        for (uint32_t pos = 0; pos < n; ++pos) {
            const char *err = NULL;
            const float *k = pchie_kv_k_read(p, t, l, pos, &err);
            const float *v = pchie_kv_v_read(p, t, l, pos, &err);
            if (!k || !v) {
                printf("ERROR kv read at layer %u pos %u: %s\n", l, pos, err ? err : "?");
                exit(2);
            }
            for (uint32_t i = 0; i < row; ++i) {
                uint32_t u;
                memcpy(&u, &k[i], 4);
                h = pchie_hash_mix64(h, u);
            }
            for (uint32_t i = 0; i < row; ++i) {
                uint32_t u;
                memcpy(&u, &v[i], 4);
                h = pchie_hash_mix64(h, u);
            }
        }
    }
    return h;
}

typedef struct {
    uint32_t n_past;
    int top;
    uint64_t h, kv_swa, kv_glob;
    float *logits; /* owned copy, V floats */
} rec;

static void snapshot(rec *r, const pchie_g4_branch *b) {
    r->n_past = b->n_past;
    r->kv_swa = kv_hash(&M.pool_swa, &b->swa, b->n_past);
    r->kv_glob = kv_hash(&M.pool_glob, &b->glob, b->n_past);
}
static void fwd_rec(pchie_g4_branch *b, int32_t t, rec *r) {
    pchie_err e = {{0}};
    if (!pchie_g4_forward(&M, b, t, LG, POOL, &e)) die(&e);
    snapshot(r, b);
    r->top = argmax(LG);
    r->h = hlog(LG, V);
    r->logits = (float *)malloc(sizeof(float) * (size_t)V);
    if (!r->logits) {
        printf("ERROR out of memory\n");
        exit(2);
    }
    memcpy(r->logits, LG, sizeof(float) * (size_t)V);
}
static void fwd_plain(pchie_g4_branch *b, int32_t t) {
    pchie_err e = {{0}};
    if (!pchie_g4_forward(&M, b, t, LG, POOL, &e)) die(&e);
}

int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    if (argc < 3) {
        printf("usage: g4_fidelity MODEL THREADS\n");
        return 2;
    }
    pchie_err e = {{0}};
    pchie_g4_model_init(&M);
    if (!pchie_g4_model_load(&M, argv[1], &e)) die(&e);
    POOL = pchie_thread_pool_new(atoi(argv[2]));
    V = M.cfg.n_vocab;
    LG = (float *)malloc(sizeof(float) * (size_t)V);
    printf("g4_fidelity digest %016llx vocab %d window %d\n", (unsigned long long)pchie_gguf_directory_digest(&M.gguf), V,
           M.cfg.window);

    /* One fixed input: the first 40 draws of g4_dump's LCG, the same tokens its branch a consumes. */
    int32_t seq[40];
    for (int s = 0; s < 40; ++s) seq[s] = rtok();

    rec stA, stB, A[6], B[6];
    memset(&stA, 0, sizeof stA);
    memset(&stB, 0, sizeof stB);
    memset(A, 0, sizeof A);
    memset(B, 0, sizeof B);

    /* ---- Run A: advance to 40 retaining history, fork backward to 12. The parent stays alive
     * during the child's passes, exactly as in g4_dump's fork_at12 block. */
    if (!pchie_g4_init_cache(&M, 128, 8, true, &e)) die(&e);
    {
        pchie_g4_branch a = pchie_g4_new_branch(), h;
        for (int s = 0; s < 40; ++s) fwd_plain(&a, seq[s]);
        if (!pchie_g4_fork_at(&M, &a, 12, &h, &e)) die(&e);
        snapshot(&stA, &h);
        for (int s = 0; s < 6; ++s) fwd_rec(&h, seq[12 + s], &A[s]);
        if (!pchie_g4_release(&M, &h, &e) || !pchie_g4_release(&M, &a, &e)) die(&e);
    }
    /* ---- Run B: fresh cache and branch, identical initialization, replayed directly to 12. */
    if (!pchie_g4_init_cache(&M, 128, 8, true, &e)) die(&e);
    {
        pchie_g4_branch b = pchie_g4_new_branch();
        for (int s = 0; s < 12; ++s) fwd_plain(&b, seq[s]);
        snapshot(&stB, &b);
        for (int s = 0; s < 6; ++s) fwd_rec(&b, seq[12 + s], &B[s]);
        if (!pchie_g4_release(&M, &b, &e)) die(&e);
    }

    int divergent = 0;
    const char *first = "none";
    printf("state12 A n_past=%u kv_swa=%016llx kv_glob=%016llx\n", stA.n_past, (unsigned long long)stA.kv_swa,
           (unsigned long long)stA.kv_glob);
    printf("state12 B n_past=%u kv_swa=%016llx kv_glob=%016llx\n", stB.n_past, (unsigned long long)stB.kv_swa,
           (unsigned long long)stB.kv_glob);
    {
        const int mp = stA.n_past == stB.n_past, ms = stA.kv_swa == stB.kv_swa, mg = stA.kv_glob == stB.kv_glob;
        printf("state12 match n_past=%d kv_swa=%d kv_glob=%d\n", mp, ms, mg);
        if (!mp || !ms || !mg) {
            divergent = 1;
            first = !mp ? "state12 n_past" : !ms ? "state12 kv_swa" : "state12 kv_glob";
        }
    }
    for (int s = 0; s < 6; ++s) {
        double maxd = 0.0;
        for (int i = 0; i < V; ++i) {
            const double d = fabs((double)A[s].logits[i] - (double)B[s].logits[i]);
            if (d > maxd) maxd = d;
        }
        printf("step %d tok=%d A n_past=%u top=%d h=%016llx kv_swa=%016llx kv_glob=%016llx\n", s, seq[12 + s], A[s].n_past,
               A[s].top, (unsigned long long)A[s].h, (unsigned long long)A[s].kv_swa, (unsigned long long)A[s].kv_glob);
        printf("step %d tok=%d B n_past=%u top=%d h=%016llx kv_swa=%016llx kv_glob=%016llx\n", s, seq[12 + s], B[s].n_past,
               B[s].top, (unsigned long long)B[s].h, (unsigned long long)B[s].kv_swa, (unsigned long long)B[s].kv_glob);
        const int mp = A[s].n_past == B[s].n_past, mt = A[s].top == B[s].top, mh = A[s].h == B[s].h,
                  ms = A[s].kv_swa == B[s].kv_swa, mg = A[s].kv_glob == B[s].kv_glob;
        printf("step %d match n_past=%d top=%d logits=%d kv_swa=%d kv_glob=%d max_logit_delta=%.9e\n", s, mp, mt, mh, ms, mg,
               maxd);
        if (!divergent && (!mp || !mt || !mh || !ms || !mg)) {
            divergent = 1;
            if (!mp) first = "step n_past";
            else if (!ms) first = "step kv_swa";
            else if (!mg) first = "step kv_glob";
            else if (!mh) first = "step logits";
            else first = "step top";
            /* keep the step number in the verdict: encode it in the string via a static buffer */
            static char buf[64];
            snprintf(buf, sizeof buf, "%s at step %d", first, s);
            first = buf;
        }
        free(A[s].logits);
        free(B[s].logits);
    }
    printf("verdict %s first=%s steps=6\n", divergent ? "DIVERGENT" : "IDENTICAL", first);
    pchie_g4_model_free(&M);
    pchie_thread_pool_free(POOL);
    free(LG);
    return divergent ? 1 : 0;
}
