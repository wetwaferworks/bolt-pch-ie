/* Bolt PCHIE (C port) - end-to-end test of the hemispheres driver on the synthetic CPU
 * fixture with the real Mjolnir gate (mj_hemi): probe, run twice (determinism), sealed
 * evidence goldens, and the refusal paths. Usage: test_e2e HEMI_TOOL MAKE_SYNTHETIC MJ_HEMI */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/common.h"
#include "pchie_c/hemi_spawn.h"
#include "pchie_c/sha256.h"
#include "pchie_c/ternary_folder.h"
#include "test_util.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>


static const char *kSets[] = {"classroom-1-lesson.mjhemi", "classroom-2-lesson.mjhemi", "holdout-0-watched-by-7.mjhemi",
                              "holdout-0-watched-by-8.mjhemi", "holdout-0.mjhemi", "holdout-1-watched-by-7.mjhemi",
                              "holdout-1-watched-by-8.mjhemi", "holdout-1.mjhemi", "holdout-2.mjhemi", "holdout-7.mjhemi",
                              "holdout-8.mjhemi", "swap-1-pass1.mjhemi", "swap-1-pass2.mjhemi"};
#define NSETS (sizeof kSets / sizeof kSets[0])
#define GOLD_TAIL "516a8e5594656592dcf0c81155e5d56fca17d02a55567832c4997f497a444e6b"
#define GOLD_SETS "af243b6029aac23410b7b6426c780052941a1015acb05a2f592b144812666dd5"

static bool file_sha(const char *path, char hex[65]) {
    pchie_buf b;
    pchie_err e;
    pchie_buf_init(&b);
    if (!pchie_read_whole_file(path, 1ull << 30, &b, &e)) { pchie_buf_free(&b); hex[0] = 0; return false; }
    uint8_t s[32];
    pchie_sha256(b.data, b.len, s);
    pchie_hex(s, 32, hex);
    pchie_buf_free(&b);
    return true;
}

static int run(const char **av, size_t n) { return pchie_run_program(av, n); }

static void cleanup_data(const char *d) {
    char p[4096];
    snprintf(p, sizeof p, "%s/new-model", d);
    tu_remove_dir(p);
    tu_remove_dir(d);
}

int main(int argc, char **argv) {
    if (argc != 4) { fprintf(stderr, "usage: test_e2e HEMI_TOOL MAKE_SYNTHETIC MJ_HEMI\n"); return 2; }
    const char *tool = argv[1], *mk = argv[2], *mj = argv[3];
    char fx[4096], d1[4096], d2[4096], gguf[4200], p[4400];
    CHECK(tu_temp_dir("pchie_c_e2e_fixture", fx, sizeof fx));
    CHECK(tu_temp_dir("pchie_c_e2e_data1", d1, sizeof d1));
    CHECK(tu_temp_dir("pchie_c_e2e_data2", d2, sizeof d2));
    cleanup_data(d1);
    cleanup_data(d2);
    { const char *av[] = {mk, fx}; CHECK(run(av, 2) == 0); }
    snprintf(gguf, sizeof gguf, "%s/model.gguf", fx);
    { const char *av[] = {tool, "probe", "--gguf", gguf, "--ternary", fx, "--tail-from", "4"}; CHECK(run(av, 8) == 0); }
    for (int k = 0; k < 2; ++k) {
        const char *av[] = {tool, "run", "--gguf", gguf, "--ternary", fx, "--data", k ? d2 : d1, "--mjolnir", mj, "--tail-from", "4", "--save-model"};
        CHECK(run(av, 13) == 0);
    }
    /* sealed evidence: identical across the two runs and equal to the golden */
    pchie_sha256_ctx all;
    pchie_sha256_init(&all);
    for (size_t i = 0; i < NSETS; ++i) {
        char a[65], b[65];
        snprintf(p, sizeof p, "%s/%s", d1, kSets[i]);
        CHECK(file_sha(p, a));
        snprintf(p, sizeof p, "%s/%s", d2, kSets[i]);
        CHECK(file_sha(p, b));
        CHECK(strcmp(a, b) == 0);
        pchie_buf raw;
        pchie_err e;
        pchie_buf_init(&raw);
        snprintf(p, sizeof p, "%s/%s", d1, kSets[i]);
        if (pchie_read_whole_file(p, 1u << 26, &raw, &e)) pchie_sha256_update(&all, raw.data, raw.len);
        pchie_buf_free(&raw);
    }
    { uint8_t s[32]; char h[65]; pchie_sha256_final(&all, s); pchie_hex(s, 32, h); printf("evidence sha256 %s\n", h); CHECK(strcmp(h, GOLD_SETS) == 0); }
    { char h[65]; snprintf(p, sizeof p, "%s/new-model/tail.bf16", d1); CHECK(file_sha(p, h)); printf("tail sha256 %s\n", h); CHECK(strcmp(h, GOLD_TAIL) == 0); }
    snprintf(p, sizeof p, "%s/hemispheres.mjl", d1);
    CHECK(tu_exists(p));
    /* refusals */
    { const char *av[] = {tool}; CHECK(run(av, 1) == 2); }
    { const char *av[] = {tool, "probe", "--gguf", gguf}; CHECK(run(av, 4) == 2); }
    { const char *av[] = {tool, "probe", "--gguf", gguf, "--ternary", fx, "--tail-from", "6"}; CHECK(run(av, 8) == 1); }
    { const char *av[] = {tool, "probe", "--gguf", gguf, "--ternary", fx, "--size", "4"}; CHECK(run(av, 8) == 2); }
    { const char *av[] = {tool, "run", "--gguf", gguf, "--ternary", fx, "--data", d1, "--mjolnir", fx, "--tail-from", "4"}; CHECK(run(av, 12) == 2); }
    { /* a tensor file that no longer matches the manifest is refused before use */
        snprintf(p, sizeof p, "%s/tensor-03.ptn", fx);
        pchie_buf b;
        pchie_err e;
        pchie_buf_init(&b);
        CHECK(pchie_read_whole_file(p, 1u << 20, &b, &e));
        if (b.len > 40) b.data[40] ^= 1;
        CHECK(tu_write_bytes(p, b.data, b.len));
        pchie_buf_free(&b);
        const char *av[] = {tool, "probe", "--gguf", gguf, "--ternary", fx, "--tail-from", "4"};
        CHECK(run(av, 8) == 1);
    }
    cleanup_data(d1);
    cleanup_data(d2);
    tu_remove_dir(fx);
    printf("pchie_e2e_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
