/* NanoTensor pack feed tests (JD's scope extension, Dec 5 2026): stream a REAL .nq2
 * pack (the Glimmer U4 pack) through pchie_c/nq2_stream.h and verify it against its own
 * identity: the header generation chain must recompute exactly, the byte total must
 * match the container directory, and every tensor's codes/scales FNV must match the
 * .nq2manifest NTSE wrote beside the pack. If no pack is present on this machine the
 * test SKIPS (prints SKIP and passes): packs are data, not code. */
#include "pchie_c/nq2_stream.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[NQ2-STREAM] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

typedef struct {
    uint64_t bytes;
    uint64_t chunks;
    int last_part;
    uint32_t last_tensor;
} count_ctx;
static bool count_sink(void *ctx_, uint32_t tensor, int part, uint64_t offset, const uint8_t *bytes, size_t len) {
    count_ctx *c = ctx_;
    (void)offset;
    (void)bytes;
    c->bytes += len;
    ++c->chunks;
    c->last_tensor = tensor;
    c->last_part = part;
    return true;
}

int main(int argc, char **argv) {
    const char *candidates[4];
    int ncand = 0;
    if (argc > 1) candidates[ncand++] = argv[1];
    const char *env = getenv("PCHIE_NQ2_TEST_PACK");
    if (env) candidates[ncand++] = env;
    candidates[ncand++] = "../../nanotensor/glimmer-packs/glimmer30b-u4.nq2";
    candidates[ncand++] = "/home/hatch/workspace/nanotensor/glimmer-packs/glimmer30b-u4.nq2";

    pchie_nq2_pack *pack = NULL;
    pchie_err err;
    const char *used = NULL;
    for (int i = 0; i < ncand && !pack; ++i)
        if (pchie_nq2_open(candidates[i], &pack, &err)) used = candidates[i];
    if (!pack) {
        printf("[NQ2-STREAM] SKIP: no .nq2 pack found on this machine\n");
        return 0;
    }
    printf("[NQ2-STREAM] pack: %s\n", used);
    check(pchie_nq2_bits(pack) == 4, "pack is U4 (4-bit uniform)");
    check(pchie_nq2_count(pack) == 418, "pack carries 418 tensors");
    check(pchie_nq2_generation(pack) == 0x7550de49b19468fcull, "header generation matches the known pack identity");

    const uint32_t n = pchie_nq2_count(pack);
    uint64_t *cf = calloc(n, sizeof *cf), *sf = calloc(n, sizeof *sf);
    uint64_t expected = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const pchie_nq2_tensor *t = pchie_nq2_tensor_at(pack, i);
        expected += t->cbytes + t->sbytes;
    }
    count_ctx ctx = {0, 0, -1, 0};
    pchie_nq2_receipt receipt;
    check(pchie_nq2_stream_all(pack, count_sink, &ctx, cf, sf, &receipt, &err), "full pack streams without error");
    check(receipt.total_bytes == expected && ctx.bytes == expected, "streamed byte total matches the container directory");
    check(receipt.tensors_done == n && ctx.last_tensor == n - 1 && ctx.last_part == PCHIE_NQ2_PART_SCALES,
          "stream ends at the last tensor's scales, in pack order");
    check(receipt.generation_ok, "generation chain recomputes exactly over the streamed bytes");

    char manifest[1200];
    snprintf(manifest, sizeof manifest, "%smanifest", used);
    bool mok = false;
    char detail[256] = "";
    check(pchie_nq2_manifest_check(manifest, pack, cf, sf, receipt.generation_recomputed, &mok, detail, sizeof detail,
                                   &err) &&
              mok,
          "every tensor's codes/scales FNV matches the .nq2manifest");
    if (!mok && detail[0]) printf("[NQ2-STREAM] manifest detail: %s\n", detail);

    /* Determinism: a second full stream reproduces the identity and the first FNVs. */
    uint64_t *cf2 = calloc(n, sizeof *cf2), *sf2 = calloc(n, sizeof *sf2);
    pchie_nq2_receipt r2;
    count_ctx ctx2 = {0, 0, -1, 0};
    check(pchie_nq2_stream_all(pack, count_sink, &ctx2, cf2, sf2, &r2, &err) &&
              r2.generation_recomputed == receipt.generation_recomputed &&
              memcmp(cf, cf2, n * sizeof *cf) == 0 && memcmp(sf, sf2, n * sizeof *sf) == 0,
          "a second stream is byte-identical in identity (generation + all FNVs)");
    free(cf2);
    free(sf2);
    free(cf);
    free(sf);
    pchie_nq2_close(pack);

    printf("[NQ2-STREAM] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
