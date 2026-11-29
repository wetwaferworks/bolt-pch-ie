/* Bolt PCHIE (C port) - CUDA gates: the CUDA backend against the CPU path for the gemma4 forward pass.
 * Port of tests/pchie_cuda_gate.cpp; same arguments, output lines and exit code.
 *   Tier 1: two CUDA runs give the same run hash.
 *   Tier 2: CUDA and CPU pick the same greedy tokens, the top-8 logit ranks match at every step, and the
 *           tool counts logits whose bits differ (bonus: zero = bit-exact).
 *   pchie_cuda_gate_c <model.gguf> <threads> [max_new] [gpu_layers|-1] [gpu_head 0|1] [reserve_mb] [prompt]
 * In a C-only build it stops at the device query ("CUDA ERROR: this build has no CUDA backend ...").
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/g4_cuda_ops.h"
#include "pchie_c/gemma4.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* Test hook: PCHIE_GATE_GPU_BACKEND="c" runs the whole gate on the CPU backend twice (no device query),
 * so the comparison code can be checked on a machine without a GPU. Release builds keep "cuda". */
#ifndef PCHIE_GATE_GPU_BACKEND
#define PCHIE_GATE_GPU_BACKEND "cuda"
#endif

#ifndef PCHIE_TOOL_ENTRY
#define PCHIE_TOOL_ENTRY main
#endif

static double now_s(void) { /* steady clock, as the C++ tool */
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

typedef struct run {
    int32_t *toks;
    size_t ntoks;
    float *logits; /* steps x V */
    size_t steps;
    uint64_t hash;
    double pp_s, tg_s;
    int produced;
} run;

static void run_free(run *r) {
    free(r->toks);
    free(r->logits);
    memset(r, 0, sizeof *r);
}

/* One greedy run on a fresh branch, as run() in the C++ gate. */
static bool do_run(pchie_g4_model *m, pchie_g4_backend *be, const pchie_ids *ids, int max_new, pchie_thread_pool *pool,
                   run *r, pchie_err *err) {
    const size_t V = (size_t)m->cfg.n_vocab;
    memset(r, 0, sizeof *r);
    r->toks = (int32_t *)malloc(sizeof(int32_t) * (size_t)(max_new > 0 ? max_new : 1));
    r->logits = (float *)malloc(sizeof(float) * V * (size_t)(max_new + 1));
    if (!r->toks || !r->logits) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    pchie_g4_branch br = pchie_g4_new_branch();
    float *lg = r->logits;
    uint64_t h = PCHIE_FNV_OFFSET;
    const int32_t stop = pchie_g4_tok_id_of(&m->tok, "<turn|>", 7);
    bool ok = true;
    const double t0 = now_s();
    for (size_t i = 0; ok && i < ids->n; ++i) ok = pchie_g4_backend_forward(be, &br, ids->v[i], lg, pool, err);
    const double t1 = now_s();
    if (ok) {
        for (size_t i = 0; i < V; ++i) {
            uint32_t u;
            memcpy(&u, &lg[i], 4);
            h = pchie_hash_mix64(h, u);
        }
        r->steps = 1;
    }
    for (int s = 0; ok && s < max_new; ++s) {
        int32_t best = 0;
        for (int32_t v = 1; v < (int32_t)V; ++v)
            if (lg[v] > lg[best]) best = v;
        h = pchie_hash_mix64(h, (uint64_t)best);
        r->toks[r->ntoks++] = best;
        if (best == m->tok.eos || best == stop) break;
        r->produced++;
        float *nx = r->logits + V * r->steps;
        ok = pchie_g4_backend_forward(be, &br, best, nx, pool, err);
        if (!ok) break;
        lg = nx;
        for (size_t i = 0; i < V; ++i) {
            uint32_t u;
            memcpy(&u, &lg[i], 4);
            h = pchie_hash_mix64(h, u);
        }
        r->steps++;
    }
    const double t2 = now_s();
    r->pp_s = t1 - t0;
    r->tg_s = t2 - t1;
    r->hash = h;
    pchie_err rel = {{0}};
    if (!pchie_g4_release(m, &br, &rel) && ok) {
        *err = rel;
        ok = false;
    }
    return ok;
}

/* The first 8 ids under (value descending, id ascending), as the C++ partial_sort. */
static void top8(const float *v, size_t n, int32_t out[8]) {
    size_t k = 0;
    for (size_t i = 0; i < n; ++i) {
        const int32_t id = (int32_t)i;
        size_t pos = k;
        while (pos > 0 && (v[i] > v[out[pos - 1]] || (v[i] == v[out[pos - 1]] && id < out[pos - 1]))) --pos;
        if (pos >= 8) continue;
        for (size_t j = (k < 8 ? k : 7); j > pos; --j) out[j] = out[j - 1];
        out[pos] = id;
        if (k < 8) ++k;
    }
}

static void rep(const char *n, const run *r, size_t nids) {
    printf("%-6s hash=0x%016llX prompt %.2f tok/s  gen %d tok %.2f tok/s\n", n, (unsigned long long)r->hash,
           (double)nids / r->pp_s, r->produced, r->produced / (r->tg_s > 0 ? r->tg_s : 1));
}

int PCHIE_TOOL_ENTRY(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    if (argc < 3) {
        printf("usage: pchie_cuda_gate <model.gguf> <threads> [max_new] [gpu_layers] [gpu_head] [reserve_mb] [prompt]\n");
        return 2;
    }
    const int threads = atoi(argv[2]);
    const int max_new = argc > 3 ? atoi(argv[3]) : 48;
    pchie_g4_backend_options bo;
    pchie_g4_backend_options_default(&bo);
    bo.gpu_layers = argc > 4 ? atoi(argv[4]) : -1;
    bo.gpu_head = argc > 5 && atoi(argv[5]) != 0;
    bo.reserve_mb = argc > 6 ? (size_t)atoll(argv[6]) : 256;
    const char *user = argc > 7 ? argv[7] : "In two sentences, explain why the sky is blue.";
    pchie_g4_model m;
    pchie_g4_model_init(&m);
    pchie_err err = {{0}};
    if (!pchie_g4_model_load(&m, argv[1], &err)) {
        printf("LOAD ERROR: %s\n", err.msg);
        pchie_g4_model_free(&m);
        return 1;
    }
    int rc = 1;
    pchie_buf prompt, text, piece;
    pchie_buf_init(&prompt);
    pchie_buf_init(&text);
    pchie_buf_init(&piece);
    pchie_buf_printf(&prompt, "<bos><|turn>user\n%s<turn|>\n<|turn>model\n", user);
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_g4_tok_encode(&m.tok, (const char *)prompt.data, prompt.len, true, &ids);
    pchie_thread_pool *pool = NULL;
    pchie_g4_backend gpu, cpu;
    memset(&gpu, 0, sizeof gpu);
    memset(&cpu, 0, sizeof cpu);
    run g1, g2, c;
    memset(&g1, 0, sizeof g1);
    memset(&g2, 0, sizeof g2);
    memset(&c, 0, sizeof c);
    char name[256] = {0};
    size_t free_b = 0, total_b = 0;
    int sm = 0;
    if (!pchie_g4_init_cache(&m, 4096, 2, false, &err)) {
        printf("CUDA INIT ERROR: %s\n", err.msg);
        goto done;
    }
    pool = pchie_thread_pool_new(threads);
    if (!pool) {
        printf("out of memory\n");
        goto done;
    }
    const bool on_gpu = strcmp(PCHIE_GATE_GPU_BACKEND, "cuda") == 0;
    if (on_gpu && pchie_cu_query(name, sizeof name, &free_b, &total_b, &sm, err.msg, sizeof err.msg) != 0) {
        printf("CUDA ERROR: %s\n", err.msg);
        goto done;
    }
    printf("GPU %s sm_%d free %zu MiB / %zu MiB before init\n", name, sm, free_b >> 20, total_b >> 20);
    if (!pchie_g4_backend_open(&gpu, PCHIE_GATE_GPU_BACKEND, &m, &bo, &err)) {
        printf("CUDA INIT ERROR: %s\n", err.msg);
        goto done;
    }
    if (on_gpu) pchie_cu_query(name, sizeof name, &free_b, &total_b, &sm, err.msg, sizeof err.msg);
    printf("CUDA backend: %d/%d layers on GPU, gpu_lm_head=%d, allocated %.1f MiB (free after %zu MiB)\n",
           gpu.ops->gpu_layers(&gpu), m.cfg.n_layer, bo.gpu_head ? 1 : 0, (double)gpu.ops->device_bytes(&gpu) / 1048576.0,
           free_b >> 20);
    if (!pchie_g4_backend_open(&cpu, "c", &m, &bo, &err) || !do_run(&m, &gpu, &ids, max_new, pool, &g1, &err) ||
        !do_run(&m, &gpu, &ids, max_new, pool, &g2, &err) || !do_run(&m, &cpu, &ids, max_new, pool, &c, &err)) {
        fflush(stdout);
        fprintf(stderr, "pchie_cuda_gate: %s\n", err.msg);
        goto done;
    }
    rep("cuda#1", &g1, ids.n);
    rep("cuda#2", &g2, ids.n);
    rep("cpu", &c, ids.n);
    for (size_t i = 0; i < g1.ntoks; ++i) pchie_g4_tok_decode(&m.tok, g1.toks[i], &text);
    printf("cuda text: %s\n", pchie_buf_cstr(&text));

    const size_t V = (size_t)m.cfg.n_vocab;
    const bool t1 = g1.hash == g2.hash;
    const bool same_toks = g1.ntoks == c.ntoks && memcmp(g1.toks, c.toks, sizeof(int32_t) * g1.ntoks) == 0;
    const size_t steps = g1.steps < c.steps ? g1.steps : c.steps;
    size_t diff_vals = 0, total = 0;
    int rank_ok = 0, max_xor_bits = 0;
    uint32_t max_ulp = 0;
    for (size_t s = 0; s < steps; ++s) {
        const float *a = g1.logits + V * s, *b = c.logits + V * s;
        for (size_t i = 0; i < V; ++i) {
            uint32_t x, y;
            memcpy(&x, &a[i], 4);
            memcpy(&y, &b[i], 4);
            ++total;
            if (x != y) {
                ++diff_vals;
                const uint32_t u = x > y ? x - y : y - x;
                if (u > max_ulp) max_ulp = u;
                int bits = 0;
                for (uint32_t z = x ^ y; z; z >>= 1) bits += (int)(z & 1u);
                if (bits > max_xor_bits) max_xor_bits = bits;
            }
        }
        int32_t ta[8], tb[8];
        top8(a, V, ta);
        top8(b, V, tb);
        if (memcmp(ta, tb, sizeof ta) == 0) ++rank_ok;
    }
    printf("[PCHIE GATE] step4 tier1 cuda-vs-cuda hash %s (0x%016llX)\n", t1 ? "IDENTICAL" : "DIFFERENT", (unsigned long long)g1.hash);
    printf("[PCHIE GATE] step4 tier2 tokens %s (%zu vs %zu), top-8 rank match %d/%zu steps\n", same_toks ? "MATCH" : "DIFFER",
           g1.ntoks, c.ntoks, rank_ok, steps);
    printf("[PCHIE GATE] step4 logit bits: %zu of %zu logits differ (max ulp %u, max differing bits per value %d)\n", diff_vals,
           total, max_ulp, max_xor_bits);
    printf("[PCHIE GATE] step4 bit-exact CPU==CUDA: %s\n", (g1.hash == c.hash && diff_vals == 0) ? "YES" : "NO");
    rc = (t1 && same_toks && rank_ok == (int)steps) ? 0 : 1;
done:
    run_free(&g1);
    run_free(&g2);
    run_free(&c);
    pchie_g4_backend_close(&gpu);
    pchie_g4_backend_close(&cpu);
    pchie_thread_pool_free(pool);
    pchie_buf_free(&prompt);
    pchie_buf_free(&text);
    pchie_buf_free(&piece);
    pchie_ids_free(&ids);
    pchie_g4_model_free(&m);
    return rc;
}
