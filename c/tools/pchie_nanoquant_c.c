/* pchie_c port: POSIX declarations (clock_gettime, mkdir) under -std=c11. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
/* Bolt PCHIE - NanoQuant factor tool: reads a safetensors or GGUF model read-only
 * and writes low-rank binary factors under --out. See docs/ternary/nanoquant.md.
 * C11 port of Cortana's tools/pchie_nanoquant.cpp: same arguments, messages, files and bytes.
 * Built as pchie_nanoquant_c so it can never replace the pchie_nanoquant.exe in use. */
#include "pchie/pchie_nanoquant.h"
#include "pchie/pchie_nanoquant_recon.h"
#include "pchie/pchie_ternary_convert.h"
#include "pj_sha256.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <fcntl.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

/* std::chrono::steady_clock */
static double now_s(void) {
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

/* A growing heap string (std::string), aborting like std::bad_alloc on exhaustion. */
static char *cat(const char *a, const char *b, const char *c) {
    const size_t na = strlen(a), nb = strlen(b), nc = c ? strlen(c) : 0;
    char *s = (char *)malloc(na + nb + nc + 1);
    if (!s) { fprintf(stderr, "out of memory\n"); exit(1); }
    memcpy(s, a, na);
    memcpy(s + na, b, nb);
    if (nc) memcpy(s + na + nb, c, nc);
    s[na + nb + nc] = 0;
    return s;
}

static void *xcalloc(size_t n, size_t size) {
    void *p = calloc(n ? n : 1, size ? size : 1);
    if (!p) { fprintf(stderr, "out of memory\n"); exit(1); }
    return p;
}

static int mkdir_one(const char *path) {
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0755);
#endif
}

static int mkdir_p(const char *path) {
    const size_t n = strlen(path);
    if (n == 0) return -1;
    char *s = cat(path, "", NULL);
    for (size_t i = 1; i < n; ++i) {
        if (s[i] == '/' || s[i] == '\\') {
            char c = s[i];
            s[i] = 0;
            mkdir_one(s);
            s[i] = c;
        }
    }
    mkdir_one(s);
    free(s);
    return 0;
}

static void hex32(const uint8_t h[32], char out[65]) {
    static const char *d = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out[2 * i] = d[h[i] >> 4];
        out[2 * i + 1] = d[h[i] & 15];
    }
    out[64] = 0;
}

static int sha256_file(const char *path, uint8_t out[32], char *error, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(error, cap, "could not open %s to hash", path);
        return 0;
    }
    pj_sha256 ctx;
    pj_sha256_init(&ctx);
    uint8_t buf[1 << 16];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) pj_sha256_update(&ctx, buf, n);
    if (ferror(f)) {
        fclose(f);
        snprintf(error, cap, "short or failed read while hashing %s", path);
        return 0;
    }
    fclose(f);
    pj_sha256_final(&ctx, out);
    return 1;
}

static int is_linear_weight(const ternary_source_tensor *t) {
    if (!t || t->dimension_count < 2) return 0;
    if (t->rows <= 0 || t->columns <= 0) return 0;
    if (t->type != TERNARY_SOURCE_WEIGHT_F32 && t->type != TERNARY_SOURCE_WEIGHT_F16 &&
        t->type != TERNARY_SOURCE_WEIGHT_BF16)
        return 0;
    if (!t->name) return 0;
    const char *n = t->name;
    if (!strstr(n, "weight")) return 0;
    if (strstr(n, "embed") || strstr(n, "norm") || strstr(n, "Norm") ||
        strstr(n, "bias") || strstr(n, "conv1d") || strstr(n, "rotary") ||
        strstr(n, "A_log") || strstr(n, "dt_bias"))
        return 0;
    return 1;
}

/* file_name_for: '/', '\\', ':' and ' ' become '.', the last 180 bytes are kept, + ".nq1". */
static char *file_name_for(const char *tensor_name) {
    const size_t n = strlen(tensor_name);
    char *s = (char *)xcalloc(n + 5, 1);
    for (size_t i = 0; i < n; ++i) {
        char c = tensor_name[i];
        if (c == '/' || c == '\\' || c == ':' || c == ' ') c = '.';
        s[i] = c;
    }
    size_t len = n;
    if (len > 180) {
        memmove(s, s + (len - 180), 180);
        len = 180;
    }
    memcpy(s + len, ".nq1", 5);
    return s;
}

static int write_nq1(const char *path, const char *name, const pchie_nq_stats *st, const int8_t *u, const int8_t *v,
                     const float *s1, const float *s2) {
    char *partial = cat(path, ".partial", NULL);
    FILE *f = fopen(partial, "wb");
    if (!f) { free(partial); return 0; }
    const uint64_t ubits = (uint64_t)st->rows * (uint64_t)st->rank;
    const uint64_t vbits = (uint64_t)st->cols * (uint64_t)st->rank;
    const size_t usz = (size_t)((ubits + 7) / 8), vsz = (size_t)((vbits + 7) / 8);
    uint8_t *up = (uint8_t *)xcalloc(usz, 1), *vp = (uint8_t *)xcalloc(vsz, 1);
    pchie_nq_pack_signs(u, ubits, up);
    pchie_nq_pack_signs(v, vbits, vp);
    const char magic[4] = {'N', 'Q', '1', '\0'};
    const uint32_t version = 1;
    const uint32_t nlen = (uint32_t)strlen(name);
    int ok = 1;
    ok = ok && fwrite(magic, 1, 4, f) == 4;
    ok = ok && fwrite(&version, 4, 1, f) == 1;
    ok = ok && fwrite(&st->rows, 4, 1, f) == 1;
    ok = ok && fwrite(&st->cols, 4, 1, f) == 1;
    ok = ok && fwrite(&st->rank, 4, 1, f) == 1;
    ok = ok && fwrite(&nlen, 4, 1, f) == 1;
    ok = ok && fwrite(name, 1, nlen, f) == nlen;
    ok = ok && fwrite(up, 1, usz, f) == usz;
    ok = ok && fwrite(vp, 1, vsz, f) == vsz;
    ok = ok && fwrite(s1, 4, (size_t)st->rows, f) == (size_t)st->rows;
    ok = ok && fwrite(s2, 4, (size_t)st->cols, f) == (size_t)st->cols;
    ok = ok && fwrite(&st->cosine, 8, 1, f) == 1;
    ok = ok && fwrite(&st->relative_error, 8, 1, f) == 1;
    fclose(f);
    free(up);
    free(vp);
    if (!ok) {
        remove(partial);
        free(partial);
        return 0;
    }
#ifdef _WIN32
    if (rename(partial, path) != 0) {
        remove(path);
        if (rename(partial, path) != 0) { free(partial); return 0; }
    }
#else
    if (rename(partial, path) != 0) { free(partial); return 0; }
#endif
    free(partial);
    return 1;
}

static void usage(void) {
    fprintf(stderr,
            "usage: pchie_nanoquant factor MODEL --out DIR [--bits 1.0] [--bits 0.8]\n"
            "                                 [--iters 400] [--seed 0] [--rank N]\n"
            "                                 [--cpu | --cuda]\n"
            "       pchie_nanoquant reconstruct --out DIR [--tiny] [--blocks N] [--hidden N]\n"
            "                                 [--mid N] [--vocab N] [--samples N] [--seq N]\n"
            "                                 [--bits 1.0] [--iters 400] [--seed 0]\n"
            "                                 [--stop-after-blocks N] [--pause-input-ms MS]\n"
            "                                 [--respect-gpu-busy] [--cpu | --cuda]\n"
            "  factor: read a model read-only and write low-rank binary factors under --out.\n"
            "  reconstruct: resume (or start, with --tiny) a block+model reconstruction under --out.\n"
            "  Originals are never written. A reconstruct without --tiny resumes an existing journal.\n");
}

static int cmd_reconstruct(int argc, char **argv) {
    const char *out = NULL;
    int tiny = 0, blocks = 2, hidden = 16, mid = 32, vocab = 16;
    pchie_nq_recon_config cfg;
    pchie_nq_recon_config_init(&cfg);
    cfg.use_cuda = 1; /* auto; tests and the idle runner can pass --cpu */
    for (int i = 2; i < argc; ++i) {
        const int need = i + 1 < argc;
        if (strcmp(argv[i], "--out") == 0 && need) out = argv[++i];
        else if (strcmp(argv[i], "--tiny") == 0) tiny = 1;
        else if (strcmp(argv[i], "--blocks") == 0 && need) blocks = atoi(argv[++i]);
        else if (strcmp(argv[i], "--hidden") == 0 && need) hidden = atoi(argv[++i]);
        else if (strcmp(argv[i], "--mid") == 0 && need) mid = atoi(argv[++i]);
        else if (strcmp(argv[i], "--vocab") == 0 && need) vocab = atoi(argv[++i]);
        else if (strcmp(argv[i], "--samples") == 0 && need) cfg.samples = atoi(argv[++i]);
        else if (strcmp(argv[i], "--seq") == 0 && need) cfg.seq = atoi(argv[++i]);
        else if (strcmp(argv[i], "--bits") == 0 && need) cfg.bits = (float)atof(argv[++i]);
        else if (strcmp(argv[i], "--iters") == 0 && need) cfg.admm_outer_iters = atoi(argv[++i]);
        else if (strcmp(argv[i], "--seed") == 0 && need) cfg.seed = (uint64_t)strtoull(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--stop-after-blocks") == 0 && need) cfg.stop_after_blocks = atoi(argv[++i]);
        else if (strcmp(argv[i], "--pause-input-ms") == 0 && need) cfg.pause_if_input_ms = atoi(argv[++i]);
        else if (strcmp(argv[i], "--respect-gpu-busy") == 0) cfg.respect_gpu_busy = 1;
        else if (strcmp(argv[i], "--cpu") == 0) cfg.use_cuda = 0;
        else if (strcmp(argv[i], "--cuda") == 0) cfg.use_cuda = 2;
        else {
            usage();
            return 2;
        }
    }
    if (!out) {
        usage();
        return 2;
    }
    /* Tiny tests should stay off the GPU unless --cuda was given. */
    if (tiny && cfg.use_cuda == 1) cfg.use_cuda = 0;
    if (tiny && cfg.seq == 2048) cfg.seq = 8;
    if (tiny && cfg.samples == 128) cfg.samples = 8;
    pchie_nq_recon_stats st; /* zeroed: the C++ tool printed uninitialized stack values when the library refused early */
    memset(&st, 0, sizeof st);
    char err[PCHIE_NQ_ERROR_CAPACITY] = {0};
    pchie_nq_recon_status s;
    if (tiny)
        s = pchie_nq_recon_tiny(out, blocks, hidden, mid, vocab, &cfg, &st, err, sizeof err);
    else
        s = pchie_nq_recon_resume(out, &cfg, &st, err, sizeof err);
    const char *name = "ok";
    if (s == PCHIE_NQ_RECON_PAUSED) name = "paused";
    else if (s == PCHIE_NQ_RECON_BUSY) name = "busy";
    else if (s == PCHIE_NQ_RECON_IO) name = "io";
    else if (s == PCHIE_NQ_RECON_MISMATCH) name = "mismatch";
    else if (s == PCHIE_NQ_RECON_BAD_ARGUMENT) name = "bad-argument";
    else if (s == PCHIE_NQ_RECON_NO_MEMORY) name = "no-memory";
    else if (s != PCHIE_NQ_RECON_OK) name = "error";
    printf("reconstruct %s  blocks %d already %d this_run %d  kd_loss %.6g\n", name, st.blocks,
           st.blocks_already, st.blocks_done_this_run, st.model_kd_loss);
    if (err[0]) fprintf(stderr, "%s\n", err);
    if (s == PCHIE_NQ_RECON_OK) return 0;
    if (s == PCHIE_NQ_RECON_PAUSED || s == PCHIE_NQ_RECON_BUSY) return 0;
    return 1;
}

/* Built alone this is main; the pchie_c multiplexer builds it with PCHIE_TOOL_ENTRY renamed. */
#ifndef PCHIE_TOOL_ENTRY
#define PCHIE_TOOL_ENTRY main
#endif
static int cmd_factor(int argc, char **argv, float *bits_list) {
    const char *model = NULL, *out = NULL;
    size_t n_bits = 0;
    int iters = 400, rank_override = 0, use_cuda = 1;
    uint64_t seed = 0;
    if (argc < 2 || strcmp(argv[1], "factor") != 0) {
        usage();
        return 2;
    }
    for (int i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out = argv[++i];
        else if (strcmp(argv[i], "--bits") == 0 && i + 1 < argc) bits_list[n_bits++] = (float)atof(argv[++i]);
        else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) iters = atoi(argv[++i]);
        else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) seed = (uint64_t)strtoull(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--rank") == 0 && i + 1 < argc) rank_override = atoi(argv[++i]);
        else if (strcmp(argv[i], "--cpu") == 0) use_cuda = 0;
        else if (strcmp(argv[i], "--cuda") == 0) use_cuda = 2;
        else if (!model && argv[i][0] != '-') model = argv[i];
        else {
            usage();
            return 2;
        }
    }
    if (!model || !out) {
        usage();
        return 2;
    }
    if (n_bits == 0) bits_list[n_bits++] = 1.0f;

    char error[TERNARY_CONVERT_ERROR_CAPACITY];
    uint8_t sha[32];
    if (!sha256_file(model, sha, error, sizeof error)) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    char sha_hex[65];
    hex32(sha, sha_hex);
    mkdir_p(out);
    {
        char *sp = cat(out, "/source.sha256", NULL);
        FILE *sf = fopen(sp, "wb");
        if (sf) {
            fprintf(sf, "%s  %s\n", sha_hex, model);
            fclose(sf);
        }
        free(sp);
    }
    printf("source sha256 %s (read-only)\n", sha_hex);
    fflush(stdout);

    ternary_source_file src;
    memset(&src, 0, sizeof src);
    if (!ternary_open_source(model, &src, error, sizeof error)) {
        fprintf(stderr, "open failed: %s\n", error);
        return 1;
    }
    FILE *file = fopen(model, "rb");
    if (!file) {
        fprintf(stderr, "could not reopen model read-only\n");
        ternary_source_file_clear(&src);
        return 1;
    }

    int rc = 0;
    const pchie_nq_cuda_info ci = pchie_nq_query_cuda();
    if (use_cuda == 2 && !(ci.built && ci.device_count > 0)) {
        fprintf(stderr, "CUDA was required, but this build has no device (built=%d devices=%d)\n", ci.built,
                ci.device_count);
        fclose(file);
        ternary_source_file_clear(&src);
        return 1;
    }
    if (use_cuda == 0) {
        printf("backend: CPU (requested)\n");
    } else if (ci.built && ci.device_count > 0) {
        printf("backend: CUDA %s  %.0f MiB total, %.0f MiB free  (use_cuda=%d)\n", ci.device_name,
               ci.total_bytes / (1024.0 * 1024.0), ci.free_bytes / (1024.0 * 1024.0), use_cuda);
    } else {
        printf("backend: CPU (no CUDA device, built=%d)\n", ci.built);
    }
    fflush(stdout);

    for (size_t b = 0; b < n_bits; ++b) {
        const float bits = bits_list[b];
        char bitdir[1024];
        snprintf(bitdir, sizeof bitdir, "%s/bits-%.2f", out, bits);
        mkdir_p(bitdir);
        char *tdir = cat(bitdir, "/tensors", NULL);
        mkdir_p(tdir);
        char *tsvp = cat(bitdir, "/layers.tsv", NULL);
        char *sump = cat(bitdir, "/summary.txt", NULL);
        FILE *tsv = fopen(tsvp, "wb");
        if (tsv) fprintf(tsv, "name\trows\tcols\trank\tweights\tbytes\tbpw\tbpw_fp16\tcosine\trel\tsecs\n");

        pchie_nq_config cfg;
        pchie_nq_config_init(&cfg);
        cfg.bits = bits;
        cfg.rank = rank_override;
        cfg.outer_iters = iters;
        cfg.seed = seed;
        cfg.use_cuda = use_cuda;

        uint64_t n_ok = 0, n_skip = 0, n_fail = 0, n_already = 0;
        uint64_t weights = 0, packed = 0;
        double cosine_w = 0, rel_w = 0;
        const double t0all = now_s();
        uint8_t *raw = NULL;
        size_t raw_cap = 0;

        for (size_t i = 0; i < src.tensor_count; ++i) {
            const ternary_source_tensor *t = &src.tensors[i];
            if (!is_linear_weight(t)) {
                ++n_skip;
                continue;
            }
            if (t->rows > (uint64_t)INT32_MAX || t->columns > (uint64_t)INT32_MAX) {
                fprintf(stderr, "skip too large %s\n", t->name);
                ++n_skip;
                continue;
            }
            const int rows = (int)t->rows, cols = (int)t->columns;
            char *leaf = file_name_for(t->name);
            char *fn = cat(tdir, "/", leaf);
            char *okf = cat(fn, ".ok", NULL);
            free(leaf);
            FILE *ex = fopen(okf, "rb");
            if (ex) {
                fclose(ex);
                ++n_already;
                free(fn);
                free(okf);
                continue;
            }
            float *W = (float *)xcalloc((size_t)rows * (size_t)cols, sizeof(float));
            if (!ternary_read_rows(file, &src, t, 0, (uint64_t)rows, &raw, &raw_cap, W, error, sizeof error)) {
                fprintf(stderr, "read failed %s: %s\n", t->name, error);
                ++n_fail;
                rc = 1;
                free(W); free(fn); free(okf);
                continue;
            }
            const int rank = cfg.rank > 0 ? cfg.rank : pchie_nq_choose_rank(rows, cols, bits);
            int8_t *U = (int8_t *)xcalloc((size_t)rows * (size_t)rank, 1), *V = (int8_t *)xcalloc((size_t)cols * (size_t)rank, 1);
            float *s1 = (float *)xcalloc((size_t)rows, sizeof(float)), *s2 = (float *)xcalloc((size_t)cols, sizeof(float));
            pchie_nq_stats st;
            char nerr[PCHIE_NQ_ERROR_CAPACITY];
            printf("begin %s  %dx%d r=%d\n", t->name, rows, cols, rank);
            fflush(stdout);
            const double t0 = now_s();
            const pchie_nq_status stt = pchie_nq_factorize(W, rows, cols, NULL, NULL, &cfg, U, V, s1, s2, &st, nerr, sizeof nerr);
            const double secs = now_s() - t0;
            int good = 1;
            if (stt != PCHIE_NQ_OK) {
                fprintf(stderr, "factor failed %s: %s\n", t->name, nerr);
                ++n_fail;
                rc = 1;
                good = 0;
            } else if (!write_nq1(fn, t->name, &st, U, V, s1, s2)) {
                fprintf(stderr, "write failed %s\n", t->name);
                ++n_fail;
                rc = 1;
                good = 0;
            }
            if (good) {
                FILE *ok = fopen(okf, "wb");
                if (ok) {
                    fprintf(ok, "secs=%.3f cosine=%.6f rel=%.6f\n", secs, st.cosine, st.relative_error);
                    fclose(ok);
                }
                ++n_ok;
                weights += st.weight_count;
                packed += st.packed_bytes;
                cosine_w += st.cosine * (double)st.weight_count;
                rel_w += st.relative_error * (double)st.weight_count;
                if (tsv)
                    fprintf(tsv, "%s\t%d\t%d\t%d\t%llu\t%llu\t%.6f\t%.6f\t%.6f\t%.6f\t%.3f\n", t->name, st.rows,
                            st.cols, st.rank, (unsigned long long)st.weight_count, (unsigned long long)st.packed_bytes,
                            st.bits_per_weight, st.bits_per_weight_fp16, st.cosine, st.relative_error, secs);
                printf("ok %s  %dx%d r=%d  bpw=%.3f (fp16 %.3f)  cos=%.4f rel=%.4f  %.1fs  %s  dev=%llu B\n", t->name,
                       st.rows, st.cols, st.rank, st.bits_per_weight, st.bits_per_weight_fp16, st.cosine,
                       st.relative_error, secs, st.backend ? "cuda" : "cpu", (unsigned long long)st.device_bytes);
                fflush(stdout);
            }
            free(W); free(U); free(V); free(s1); free(s2); free(fn); free(okf);
        }
        free(raw);
        const double elapsed = now_s() - t0all;
        const double cos_avg = weights ? cosine_w / (double)weights : 0.0;
        const double rel_avg = weights ? rel_w / (double)weights : 0.0;
        const double bpw = weights ? (8.0 * (double)packed) / (double)weights : 0.0;
        if (tsv) fclose(tsv);
        FILE *sum = fopen(sump, "wb");
        if (sum) {
            fprintf(sum, "NanoQuant LB-ADMM initialization\n");
            fprintf(sum, "source: %s\n", model);
            fprintf(sum, "source sha256: %s (file opened read-only; not written)\n", sha_hex);
            fprintf(sum, "bits target: %.2f  iters: %d  seed: %llu\n", bits, iters, (unsigned long long)seed);
            fprintf(sum, "tensors factored: %llu  already present: %llu  skipped: %llu  failed: %llu\n",
                    (unsigned long long)n_ok, (unsigned long long)n_already, (unsigned long long)n_skip,
                    (unsigned long long)n_fail);
            fprintf(sum, "weights: %llu  packed bytes: %llu  GiB: %.3f  bits/weight (fp32 scales): %.4f\n",
                    (unsigned long long)weights, (unsigned long long)packed, packed / (1024.0 * 1024.0 * 1024.0), bpw);
            fprintf(sum, "weight-averaged cosine: %.6f  weight-averaged relative error: %.6f\n", cos_avg, rel_avg);
            fprintf(sum, "time: %.1f s\n", elapsed);
            fprintf(sum,
                    "These numbers compare each factored matrix with its source matrix only; they are not a "
                    "measure of model quality. Hessian diagonals were taken as 1 (no calibration set).\n");
            fclose(sum);
        }
        printf("bits %.2f done  factored=%llu already=%llu fail=%llu  weights=%llu  GiB=%.3f  bpw=%.4f  "
               "cos=%.4f rel=%.4f  %.1fs\n",
               bits, (unsigned long long)n_ok, (unsigned long long)n_already, (unsigned long long)n_fail,
               (unsigned long long)weights, packed / (1024.0 * 1024.0 * 1024.0), bpw, cos_avg, rel_avg, elapsed);
        fflush(stdout);
        free(tdir); free(tsvp); free(sump);
    }

    fclose(file);
    /* Re-hash the source and refuse if it moved. */
    uint8_t sha2[32];
    if (!sha256_file(model, sha2, error, sizeof error) || memcmp(sha, sha2, 32) != 0) {
        fprintf(stderr, "source hash changed or could not be re-read; the original must stay untouched\n");
        ternary_source_file_clear(&src);
        return 1;
    }
    printf("source sha256 unchanged %s\n", sha_hex);
    ternary_source_file_clear(&src);
    return rc;
}

int PCHIE_TOOL_ENTRY(int argc, char **argv);
void pchie_utf8_args(int *argc, char ***argv); /* pchie_c/common.h: UTF-8 arguments on Windows */
int PCHIE_TOOL_ENTRY(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    if (argc >= 2 && strcmp(argv[1], "reconstruct") == 0) return cmd_reconstruct(argc, argv);
    float *bits_list = (float *)xcalloc((size_t)argc + 1, sizeof(float));
    const int rc = cmd_factor(argc, argv, bits_list);
    free(bits_list);
    return rc;
}
