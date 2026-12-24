/* Engine command line tests (Data's correctness grade, Dec 6, 2026: the legacy --one-shot path
 * failed because the original engine was handed --no-spec, which it does not know).
 *   1. The original nq2_glimmer_infer, set up the way the pet sets it up for the legacy engine
 *      (no GPU, draft, mirror or KV settings), gets exactly its old arguments:
 *      engine --ckpt C --pack P --threads N, and nothing else.
 *   2. spec = 0 gives --no-spec; spec = 4 gives --spec 4; gpu = 0 gives --no-gpu; mirror and kv
 *      appear only when set. The engine is never run. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/glimmer_process.h"
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[ARGV] %-78s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}
static bool same(const char **argv, int n, const char *const *want, int nw)
{
	if(n != nw) return false;
	for(int i = 0; i < n; ++i)
		if(strcmp(argv[i], want[i])) return false;
	return true;
}
int main(void)
{
	pchie_glimmer_process g;
	pchie_err err;
	memset(&err, 0, sizeof err);
	const char *argv[24];
	char bufs[3][16];
	check(pchie_glimmer_process_init(&g, "bin/nq2_glimmer_infer.exe", "ckpt", NULL, "left", 8, 16, 4, &err),
		  "adapter init");
	snprintf(g.pack, sizeof g.pack, "%s", "pack.nq2");
	int n = pchie_glimmer_process_argv(&g, argv, bufs);
	const char *legacy[] = {"bin/nq2_glimmer_infer.exe", "--ckpt", "ckpt", "--pack", "pack.nq2", "--threads", "8"};
	check(same(argv, n, legacy, 7), "original engine, defaults: exactly its old arguments (no --no-spec, no --no-gpu)");
	g.spec = 0;
	n = pchie_glimmer_process_argv(&g, argv, bufs);
	check(n == 8 && !strcmp(argv[7], "--no-spec"), "spec 0: --no-spec");
	g.spec = 4;
	g.gpu = 0;
	snprintf(g.mirror, sizeof g.mirror, "%s", "D:/pack.nq2");
	snprintf(g.kv, sizeof g.kv, "%s", "self/kv-left.bin");
	n = pchie_glimmer_process_argv(&g, argv, bufs);
	const char *live[] = {"bin/nq2_glimmer_infer.exe",
						  "--ckpt",
						  "ckpt",
						  "--pack",
						  "pack.nq2",
						  "--threads",
						  "8",
						  "--mirror",
						  "D:/pack.nq2",
						  "--kv",
						  "self/kv-left.bin",
						  "--no-gpu",
						  "--spec",
						  "4"};
	check(same(argv, n, live, 14), "spec 4, no GPU, mirror and KV: each switch once, in order");
	pchie_glimmer_process_free(&g);
	printf("test_glimmer_argv: %s\n", g_fail ? "FAIL" : "all passed");
	return g_fail ? 1 : 0;
}