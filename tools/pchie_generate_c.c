/* Bolt PCHIE (C port) - generation gate: greedy generation from a fixed prompt with the GGUF tokenizer.
 * Port of tests/pchie_generate.cpp. Prints the text, tokens/s and a run hash over (token ids + every
 * logit's bits). Tier 1 = the run hash is identical at 1, 2 and 16 threads, and on either backend.
 *   pchie_generate_c [--backend c|cuda] [--gpu-layers N] [--reserve-mb N] [--gpu-head]
 *                    <model.gguf> <threads> [max_new] [chat|raw] [prompt]
 * Without options the output is the C++ tool's, line for line (the timing figures aside).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/gemma4.h"
#include "pchie_c/run_manifest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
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
/* P1 provenance manifest (docs/Run-Manifest-Schema-v1.md): written at run start,
 * before the first forward pass, only when PCHIE_MANIFEST_OUT names a path. Unset,
 * the run is exactly the C++ tool's, byte for byte. Set, a manifest failure fails
 * the run closed: a run that asked for provenance and did not get it must not
 * masquerade as a manifested run. The generate run has no hash-chain journal (its
 * run hash below is an FNV diagnostic, non-evidence since T1), and the manifest
 * says so in CHAIN_MODE rather than claiming a binding it does not have. */
static int write_run_manifest(const char *out_path, const char *model_path, const char *backend, int threads,
                              int max_new, int chat, const char *user, const char **merr) {
    const char *err = NULL;
    uint8_t model_hash[32];
    uint64_t model_bytes = 0;
    if (!pchie_manifest_hash_file(model_path, model_hash, &model_bytes, &err)) { *merr = err; return 1; }
    const char *base = strrchr(model_path, '/');
    base = base ? base + 1 : model_path;
    uint8_t nonce[16];
    pchie_manifest_nonce(nonce);
    char run_id[80];
    const char *env_run = getenv("PCHIE_RUN_ID");
    if (env_run && env_run[0]) {
        snprintf(run_id, sizeof run_id, "%s", env_run);
    } else {
        static const char *H = "0123456789abcdef";
        char *w = run_id;
        w += snprintf(w, sizeof run_id, "generate-");
        for (int i = 0; i < 8; ++i) { *w++ = H[nonce[i] >> 4]; *w++ = H[nonce[i] & 15]; }
        *w = '\0';
    }
    /* The full effective configuration, canonical key=value form. The prompt is
     * part of it; line breaks in it are flattened so the form stays one line
     * per key. */
    char prompt_flat[1024];
    snprintf(prompt_flat, sizeof prompt_flat, "%s", user);
    for (char *p = prompt_flat; *p; ++p)
        if (*p == '\n' || *p == '\r') *p = ' ';
    pchie_buf cfg;
    pchie_buf_init(&cfg);
    pchie_buf_printf(&cfg, "backend=%s\n", backend);
    pchie_buf_printf(&cfg, "cache_tokens=4096\n");
    pchie_buf_printf(&cfg, "chat=%d\n", chat);
    pchie_buf_printf(&cfg, "max_new=%d\n", max_new);
    pchie_buf_printf(&cfg, "model=%s\n", base);
    pchie_buf_printf(&cfg, "prompt=%s\n", prompt_flat);
    pchie_buf_printf(&cfg, "swa_window=2\n");
    pchie_buf_printf(&cfg, "threads=%d\n", threads);
    char host[256];
    host[0] = '\0';
#ifndef _WIN32
    if (gethostname(host, sizeof host) != 0) host[0] = '\0';
    host[sizeof host - 1] = '\0';
#endif
    pchie_manifest m;
    pchie_manifest_init(&m);
    bool ok = pchie_manifest_fill_build_identity(&m, &err) &&
              pchie_manifest_fill_platform(&m, strcmp(backend, "c") == 0 ? "cpu-c" : backend, (uint32_t)threads, &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_PROFILE, "BASE", &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_RUN_ID, run_id, &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_BRANCH_ID, "main", &err) &&
              pchie_manifest_set_u64(&m, PCHIE_MF_EPOCH, 0, &err) &&
              pchie_manifest_set_u64(&m, PCHIE_MF_LOGICAL_CLOCK_START, 0, &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_PRODUCER_ID, "pchie_generate_c", &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_MODEL_ID, base, &err) &&
              pchie_manifest_set_sha256(&m, PCHIE_MF_MODEL_SHA256, model_hash, &err) &&
              pchie_manifest_set_u64(&m, PCHIE_MF_MODEL_BYTES, model_bytes, &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_OBSERVATION_SCHEMA, "gguf-tokenizer (pchie_g4_tok)", &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_QUANTIZATION, "gguf per-tensor (see artifact bytes)", &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_LOADER_VERSION, "pchie_g4_model_load (gguf)", &err) &&
              pchie_manifest_set_u64(&m, PCHIE_MF_SEED_AGENT, 0, &err) &&
              pchie_manifest_set_u64(&m, PCHIE_MF_SEED_ENVIRONMENT, 0, &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_RNG_SCHEDULE,
                                     "greedy argmax, lowest id wins ties; no stochastic draws; agent and environment seed streams declared, neither consumed",
                                     &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_SAMPLING_ALGORITHM, "greedy-argmax-lowest-id", &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_NOISE_TYPE, "NONE", &err) &&
              pchie_manifest_set_bytes(&m, PCHIE_MF_CONFIG_CANONICAL, cfg.data, cfg.len, &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_RESOURCE_LIMITS, "cache_tokens=4096", &err) &&
              pchie_manifest_set_str(&m, PCHIE_MF_CHAIN_MODE,
                                     "journal: none (generate run hash is an FNV diagnostic, non-evidence)", &err) &&
              pchie_manifest_set_bytes(&m, PCHIE_MF_INSTANCE_NONCE, nonce, 16, &err) &&
              pchie_manifest_set_u64(&m, PCHIE_MF_START_UNIX_SECONDS, (uint64_t)time(NULL), &err) &&
              (!host[0] || pchie_manifest_set_str(&m, PCHIE_MF_HOST_ID, host, &err)) &&
              pchie_manifest_check_complete(&m, &err) &&
              pchie_manifest_write_file(&m, out_path, &err);
    pchie_manifest_free(&m);
    pchie_buf_free(&cfg);
    if (!ok) { *merr = err; return 1; }
    return 0;
}

static uint64_t fold(uint64_t h, const float *lg, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        uint32_t u;
        memcpy(&u, &lg[i], 4);
        h = pchie_hash_mix64(h, u);
    }
    return h;
}

int PCHIE_TOOL_ENTRY(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    pchie_g4_backend_options bo;
    pchie_g4_backend_options_default(&bo);
    const char *backend = "c";
    int a = 1;
    while (a < argc && strncmp(argv[a], "--", 2) == 0) {
        if (strcmp(argv[a], "--backend") == 0 && a + 1 < argc) backend = argv[a + 1], a += 2;
        else if (strcmp(argv[a], "--gpu-layers") == 0 && a + 1 < argc) bo.gpu_layers = atoi(argv[a + 1]), a += 2;
        else if (strcmp(argv[a], "--reserve-mb") == 0 && a + 1 < argc) bo.reserve_mb = (size_t)atoll(argv[a + 1]), a += 2;
        else if (strcmp(argv[a], "--gpu-head") == 0) bo.gpu_head = true, a += 1;
        else break;
    }
    argc -= a - 1;
    argv += a - 1;
    if (argc < 3) {
        printf("usage: pchie_generate <model.gguf> <threads> [max_new] [chat|raw] [prompt]\n");
        return 2;
    }
    const int threads = atoi(argv[2]);
    const int max_new = argc > 3 ? atoi(argv[3]) : 48;
    const bool chat = !(argc > 4 && strcmp(argv[4], "raw") == 0);
    const char *user = argc > 5 ? argv[5] : "In two sentences, explain why the sky is blue.";
    pchie_g4_model m;
    pchie_g4_model_init(&m);
    pchie_err err = {{0}};
    if (!pchie_g4_model_load(&m, argv[1], &err)) {
        printf("LOAD ERROR: %s\n", err.msg);
        pchie_g4_model_free(&m);
        return 1;
    }
    const char *manifest_out = getenv("PCHIE_MANIFEST_OUT");
    if (manifest_out && manifest_out[0]) {
        const char *merr = NULL;
        if (write_run_manifest(manifest_out, argv[1], backend, threads, max_new, chat ? 1 : 0, user, &merr) != 0) {
            printf("MANIFEST ERROR: %s\n", merr ? merr : "unknown");
            pchie_g4_model_free(&m);
            return 1;
        }
    }
    pchie_buf prompt;
    pchie_buf_init(&prompt);
    if (chat) pchie_buf_printf(&prompt, "<bos><|turn>user\n%s<turn|>\n<|turn>model\n", user);
    else pchie_buf_printf(&prompt, "<bos>%s", user);
    pchie_ids ids;
    pchie_ids_init(&ids);
    pchie_g4_tok_encode(&m.tok, (const char *)prompt.data, prompt.len, true, &ids);
    printf("prompt tokens (%zu):", ids.n);
    for (size_t i = 0; i < ids.n; ++i) printf(" %d", ids.v[i]);
    printf("\n");
    int rc = 1;
    pchie_thread_pool *pool = NULL;
    float *logits = NULL;
    pchie_g4_backend be;
    memset(&be, 0, sizeof be);
    pchie_g4_branch br = pchie_g4_new_branch();
    pchie_buf piece;
    pchie_buf_init(&piece);
    if (!pchie_g4_init_cache(&m, 4096, 2, false, &err)) goto fail;
    pool = pchie_thread_pool_new(threads);
    logits = (float *)malloc(sizeof(float) * (size_t)m.cfg.n_vocab);
    if (!pool || !logits) {
        pchie_err_set(&err, "out of memory");
        goto fail;
    }
    if (!pchie_g4_backend_open(&be, backend, &m, &bo, &err)) goto fail;
    if (strcmp(backend, "c") != 0)
        fprintf(stderr, "backend %s: %d GPU layers, %zu device bytes\n", be.ops->name, be.ops->gpu_layers(&be),
                be.ops->device_bytes(&be));
    uint64_t h = PCHIE_FNV_OFFSET;
    const int32_t stop = pchie_g4_tok_id_of(&m.tok, "<turn|>", 7);
    const double t0 = now_s();
    for (size_t i = 0; i < ids.n; ++i)
        if (!pchie_g4_backend_forward(&be, &br, ids.v[i], logits, pool, &err)) goto fail;
    const double t1 = now_s();
    h = fold(h, logits, (size_t)m.cfg.n_vocab);
    int produced = 0;
    for (int s = 0; s < max_new; ++s) {
        int32_t best = 0;
        for (int32_t v = 1; v < m.cfg.n_vocab; ++v)
            if (logits[v] > logits[best]) best = v; /* lowest id wins ties */
        h = pchie_hash_mix64(h, (uint64_t)best);
        if (best == m.tok.eos || best == stop) break;
        piece.len = 0;
        pchie_g4_tok_decode(&m.tok, best, &piece);
        ++produced;
        printf("%s", pchie_buf_cstr(&piece));
        fflush(stdout);
        if (!pchie_g4_backend_forward(&be, &br, best, logits, pool, &err)) goto fail;
        h = fold(h, logits, (size_t)m.cfg.n_vocab);
    }
    const double t2 = now_s();
    const double pp = t1 - t0, tg = t2 - t1;
    printf("\n---\nthreads=%d prompt=%zu tok in %.2fs (%.2f tok/s)  generated=%d tok in %.2fs (%.2f tok/s)\n", threads, ids.n, pp,
           (double)ids.n / pp, produced, tg, produced / (tg > 0 ? tg : 1));
    printf("[PCHIE GATE] step3 run hash=0x%016llX\n", (unsigned long long)h);
    rc = 0;
    goto done;
fail:
    fflush(stdout);
    fprintf(stderr, "pchie_generate: %s\n", err.msg);
done:
    if (m.have_cache) pchie_g4_release(&m, &br, &err);
    pchie_kv_table_free(&br.swa);
    pchie_kv_table_free(&br.glob);
    pchie_g4_backend_close(&be);
    pchie_thread_pool_free(pool);
    free(logits);
    pchie_buf_free(&piece);
    pchie_buf_free(&prompt);
    pchie_ids_free(&ids);
    pchie_g4_model_free(&m);
    return rc;
}
