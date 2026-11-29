/* Bolt PCHIE (C port) - end-to-end checks of pchie_nanoquant_c against hashes produced by the
 * original C++ pchie_nanoquant (CPU build of public main 7227c05) on the same inputs.
 * Usage: test_nq_tools NANOQUANT_TOOL MAKE_NQ_FIXTURE */
#include "pchie_c/hemi_spawn.h"
#include "test_fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

typedef struct golden { const char *rel, *sha; } golden;

/* factor model.safetensors --bits 1.0 --bits 0.8 --iters 25 --seed 3 --cpu (both bit levels give rank 32 here). */
static const char kUp[] = "0bfa37cc5e1ed269f0afdcb02530b5154ba454f4c901ffa4447d09d894b7c5dd";
static const char kO[] = "63a1e5438718c0f24f124125652be3ae4225b4f727a6b83f8f0b1f10209f5e7f";
static const char kDown[] = "79239824e03598c077f4f7332b714ed84debe0e94e7bd5da8af2692f7ba53a75";
static const char kFixture[] = "b4e4c277175f75ac8973e6d63f41135967f1d5e9a322dd248c41efe2163602ab";
/* reconstruct --tiny --cpu --iters 20 --seed 5 */
static const golden kRecon[] = {
    {"blocks/block-000.nqb", "c7bf5471cb2aac6ecebc12b4f8bfdb59aa4c8c21d5c18cab088839f6cb35f493"},
    {"blocks/block-001.nqb", "425504c470dfd1339783fce79f81fb091c11532cc3501c0a90f776341252301a"},
    {"calib.bin", "11fc714b62f5dfc3f12cb1bdeb4347c396a635eaab6cc039d17252edc0cea368"},
    {"journal.nqj", "7f6574c7c8f04ff5b4114a55430eafc983e600ece5f14c2cc0fc26dc05d71288"},
    {"kd-final.nqk", "e16bb42c26542cd41b8caf3f7f7273148f2dc38418bfcc80e58dc83f10734c27"},
    {"teacher.nqt", "63ebaf678ae504cc519178b12630647286cb17dcb70aa0e553133e068b1bf326"}};
/* reconstruct --tiny --cpu --iters 15 --stop-after-blocks 1, then twice more without the stop. */
static const golden kResume[] = {
    {"blocks/block-000.nqb", "bfdc8ed5512c04b1df0922b8445b21be45b7761b6d250114705df4b949a8bac4"},
    {"blocks/block-001.nqb", "737cba91370c0200f3c44009adc40f695a6f700c2d131ae9ae3070a5e0fd2fac"},
    {"calib.bin", "16e38b5fe70be409d69937ecdc2b1697002213f776fcec054b12f82de47eeb04"},
    {"journal.nqj", "c9ca88fd34cc1877f82a4d942119d5da7b086f4937f310121693add3f4acc5fc"},
    {"kd-final.nqk", "9e6c47fd5da26bab58c94398d250acf735b48a69cd8d78ea698672669c7c3e55"},
    {"teacher.nqt", "b0d74f37d776ed9998cf0c2b0c7f698672484dec88424715ec021db25ceafc61"}};

static char g_root[1024];

static int file_is(const char *dir, const char *rel, const char *want) {
    char p[2048], hex[65];
    snprintf(p, sizeof p, "%s/%s", dir, rel);
    if (!tf_sha256_file(p, hex)) { printf("  missing %s\n", p); return 0; }
    if (strcmp(hex, want) != 0) { printf("  %s: %s (want %s)\n", rel, hex, want); return 0; }
    return 1;
}

static int run(const char *const *av, size_t n) { return pchie_run_program(av, n); }

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: test_nq_tools NANOQUANT_TOOL MAKE_NQ_FIXTURE\n"); return 2; }
    const char *tool = argv[1];
    tf_test_root("pchie-c-nq-tools", g_root, sizeof g_root);
    char model[1100], out[1100], rec[1100], res[1100], bad[1100];
    snprintf(model, sizeof model, "%s/model.safetensors", g_root);
    snprintf(out, sizeof out, "%s/factor", g_root);
    snprintf(rec, sizeof rec, "%s/recon", g_root);
    snprintf(res, sizeof res, "%s/resume", g_root);
    snprintf(bad, sizeof bad, "%s/bad", g_root);
    tf_rm_tree(out); tf_rm_tree(rec); tf_rm_tree(res); tf_rm_tree(bad);

    const char *mk[] = {argv[2], model};
    CHECK(run(mk, 2) == 0);
    char hex[65];
    CHECK(tf_sha256_file(model, hex) && strcmp(hex, kFixture) == 0);

    const char *fac[] = {tool, "factor", model, "--out", out, "--bits", "1.0", "--bits", "0.8", "--iters", "25", "--seed", "3", "--cpu"};
    CHECK(run(fac, 14) == 0);
    const char *bits[] = {"bits-1.00", "bits-0.80"};
    for (int b = 0; b < 2; ++b) {
        char d[1200];
        snprintf(d, sizeof d, "%s/%s/tensors", out, bits[b]);
        CHECK(file_is(d, "model.layers.0.mlp.up_proj.weight.nq1", kUp));
        CHECK(file_is(d, "model.layers.0.self_attn.o_proj.weight.nq1", kO));
        CHECK(file_is(d, "model.layers.1.mlp.down_proj.weight.nq1", kDown));
    }
    /* Second run: everything is already present and nothing is rewritten. */
    CHECK(run(fac, 14) == 0);
    {
        char d[1200];
        snprintf(d, sizeof d, "%s/bits-1.00/tensors", out);
        CHECK(file_is(d, "model.layers.0.mlp.up_proj.weight.nq1", kUp));
    }
    CHECK(tf_sha256_file(model, hex) && strcmp(hex, kFixture) == 0); /* the source is never written */

    const char *rc[] = {tool, "reconstruct", "--out", rec, "--tiny", "--cpu", "--iters", "20", "--seed", "5"};
    CHECK(run(rc, 10) == 0);
    for (size_t i = 0; i < sizeof kRecon / sizeof kRecon[0]; ++i) CHECK(file_is(rec, kRecon[i].rel, kRecon[i].sha));

    const char *r1[] = {tool, "reconstruct", "--out", res, "--tiny", "--cpu", "--iters", "15", "--stop-after-blocks", "1"};
    const char *r2[] = {tool, "reconstruct", "--out", res, "--tiny", "--cpu", "--iters", "15"};
    CHECK(run(r1, 10) == 0);
    CHECK(run(r2, 8) == 0);
    CHECK(run(r2, 8) == 0);
    for (size_t i = 0; i < sizeof kResume / sizeof kResume[0]; ++i) CHECK(file_is(res, kResume[i].rel, kResume[i].sha));

    /* Refusals, with the C++ exit codes. */
    const char *none[] = {tool};
    CHECK(run(none, 1) == 2);
    const char *nout[] = {tool, "factor", model};
    CHECK(run(nout, 3) == 2);
    const char *cuda[] = {tool, "factor", model, "--out", bad, "--cuda"};
    CHECK(run(cuda, 6) == 1);
    const char *rcuda[] = {tool, "reconstruct", "--out", bad, "--tiny", "--cuda"};
    CHECK(run(rcuda, 6) == 1);
    const char *zero[] = {tool, "reconstruct", "--out", bad, "--tiny", "--cpu", "--blocks", "0"};
    CHECK(run(zero, 8) == 1);

    printf("test_nq_tools: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
