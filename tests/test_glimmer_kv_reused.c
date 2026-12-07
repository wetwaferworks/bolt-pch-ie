/* The pet's "KV reused: N tokens" line (Data's correctness grade, Dec 6, 2026: prefix KV reuse
 * worked but the pet never said so). The engine prints "kv: reused N of M prompt positions from
 * FILE"; the harness reads N from it, and -1 means the run printed no such line. */
#include "pchie_c/glimmer_process.h"
#include <stdio.h>

static int g_fail = 0;
static void check(int ok, const char *what) {
    printf("[KVREUSE] %-74s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
int main(void) {
    check(pchie_glimmer_kv_reused("load: 2.1 s\nkv: reused 412 of 431 prompt positions from D:/self/kv-left.bin\nprefill: 9.5 s for 19 positions\n") == 412,
          "a reused prefix is read from the engine's kv line (412 tokens)");
    check(pchie_glimmer_kv_reused("kv: reused 0 of 431 prompt positions from none\n") == 0, "a first sitting reuses 0 tokens");
    check(pchie_glimmer_kv_reused("prefill: 30.1 s for 431 positions\n") == -1, "no kv line (KV off, or the original engine) reads as not reported");
    check(pchie_glimmer_kv_reused(NULL) == -1, "no engine output reads as not reported");
    pchie_glimmer_process g; pchie_err e = {0};
    const int made = pchie_glimmer_process_init(&g, "nq2_glimmer_live.exe", "ckpt", NULL, NULL, 8, 16, 0, &e);
    check(made && g.last_kv_reused == -1, "a new engine handle starts as not reported");
    if (made) pchie_glimmer_process_free(&g);
    printf("test_glimmer_kv_reused: %s\n", g_fail ? "FAIL" : "all passed");
    return g_fail ? 1 : 0;
}