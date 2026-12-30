/* E-004 fixture: the ratchet journal writer checks its stdio results and
 * fsyncs the chain file at writer close.
 * The test builds an LD_PRELOAD shim that counts fsync calls whose target
 * (via /proc/self/fd) is the chain file named by FIX_E004_TARGET, appending
 * one line per call to FIX_E004_COUNT. A child process writes a chain file
 * through the writer under the shim; the parent requires at least one sync
 * of the chain file and a chain file that re-derives cleanly.
 * The sync-failure variant runs too (fixes round completion commit):
 * writer_close returns bool, and a second shim fails fsync for the chain
 * file with EIO; a child run under it must surface the failure through the
 * close result (write_chain returns 5).
 * POSIX only; other platforms print NOT RUN. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include "pchie_c/chain.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <sys/wait.h>
#endif
#include <unistd.h>
#include "pchie_c/posix_compat.h"
#if !defined(_WIN32)
/* Everything from here to main serves only main's POSIX section:
 * the Windows main reports NOT RUN and returns, because the
 * machinery these helpers drive is POSIX-only in this tree. */

static const char *tmp_root(void)
{
	const char *t = getenv("TMPDIR");
	return t && *t ? t : "/tmp";
}

static int fails = 0;
static void check(int ok, const char *what)
{
	printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
	if(!ok) ++fails;
}

static const char *kShimSrc = "#define _GNU_SOURCE\n"
							  "#include <dlfcn.h>\n"
							  "#include <stdio.h>\n"
							  "#include <stdlib.h>\n"
							  "#include <string.h>\n"
							  "#include <unistd.h>\n"
							  "int fsync(int fd)\n"
							  "{\n"
							  "\tstatic int (*real_fsync)(int);\n"
							  "\tif(!real_fsync) real_fsync = dlsym(RTLD_NEXT, \"fsync\");\n"
							  "\tconst char *target = getenv(\"FIX_E004_TARGET\");\n"
							  "\tconst char *countf = getenv(\"FIX_E004_COUNT\");\n"
							  "\tif(target && countf)\n"
							  "\t{\n"
							  "\t\tchar linkpath[64], buf[1024];\n"
							  "\t\tsnprintf(linkpath, sizeof linkpath, \"/proc/self/fd/%d\", fd);\n"
							  "\t\tconst ssize_t tn = readlink(linkpath, buf, sizeof buf - 1);\n"
							  "\t\tif(tn > 0)\n"
							  "\t\t{\n"
							  "\t\t\tbuf[tn] = 0;\n"
							  "\t\t\tif(!strcmp(buf, target))\n"
							  "\t\t\t{\n"
							  "\t\t\t\tFILE *f = fopen(countf, \"a\");\n"
							  "\t\t\t\tif(f)\n"
							  "\t\t\t\t{\n"
							  "\t\t\t\t\tfputs(\"1\\n\", f);\n"
							  "\t\t\t\t\tfclose(f);\n"
							  "\t\t\t\t}\n"
							  "\t\t\t}\n"
							  "\t\t}\n"
							  "\t}\n"
							  "\treturn real_fsync(fd);\n"
							  "}\n";

static int write_chain(const char *path)
{
	pchie_ratchet_genesis g;
	pchie_ratchet_genesis_init(&g);
	const char *err = NULL;
	uint8_t wts[32] = {0};
	memset(wts, 0xaa, sizeof wts);
	memcpy(g.weights_sha256, wts, 32);
	g.weights_len = 32;
	g.run_id = "run-e004";
	g.harness_version = "e004 fixture";
	pchie_hash_chain c;
	if(!pchie_chain_init_ratchet(&c, &g, &err)) return 2;
	pchie_ratchet_file_writer w;
	if(!pchie_ratchet_file_writer_open(&w, path, &c, &err)) return 3;
	char store[80] = {0};
	for(int i = 0; i < 3; ++i)
	{
		char rec[80] = {0};
		snprintf(rec, sizeof rec, "decide t=%d move=%d", i, i % 4);
		pchie_chain_record r = {0};
		r.kind = PCHIE_REC_COMMIT;
		snprintf(store, sizeof store, "%s", rec);
		r.payload = (const uint8_t *)store;
		r.payload_len = strlen(store);
		if(!pchie_ratchet_file_writer_append(&w, &r, &err)) return 4;
	}
	if(!pchie_ratchet_file_writer_close(&w))
	{
		pchie_chain_destroy(&c);
		return 5;
	}
	pchie_chain_destroy(&c);
	return 0;
}

static const char *kFailShimSrc = "#define _GNU_SOURCE\n"
								  "#include <dlfcn.h>\n"
								  "#include <errno.h>\n"
								  "#include <stdio.h>\n"
								  "#include <stdlib.h>\n"
								  "#include <string.h>\n"
								  "#include <unistd.h>\n"
								  "int fsync(int fd)\n"
								  "{\n"
								  "\tstatic int (*real_fsync)(int);\n"
								  "\tif(!real_fsync) real_fsync = dlsym(RTLD_NEXT, \"fsync\");\n"
								  "\tconst char *target = getenv(\"FIX_E004_TARGET\");\n"
								  "\tif(target)\n"
								  "\t{\n"
								  "\t\tchar linkpath[64], buf[1024];\n"
								  "\t\tsnprintf(linkpath, sizeof linkpath, \"/proc/self/fd/%d\", fd);\n"
								  "\t\tconst ssize_t tn = readlink(linkpath, buf, sizeof buf - 1);\n"
								  "\t\tif(tn > 0)\n"
								  "\t\t{\n"
								  "\t\t\tbuf[tn] = 0;\n"
								  "\t\t\tif(!strcmp(buf, target))\n"
								  "\t\t\t{\n"
								  "\t\t\t\terrno = EIO;\n"
								  "\t\t\t\treturn -1;\n"
								  "\t\t\t}\n"
								  "\t\t}\n"
								  "\t}\n"
								  "\treturn real_fsync(fd);\n"
								  "}\n";

#endif /* !_WIN32 */

int main(int argc, char **argv)
{
#if defined(_WIN32)
	(void)argc;
	(void)argv;
	printf("test_fix_anchor_e004: NOT RUN (LD_PRELOAD counting shim is POSIX-only)\n");
	return 0;
#else
	char dir[192];
	snprintf(dir, sizeof dir, "%s/pchie-fix-e004-XXXXXX", tmp_root());
	if(!mkdtemp(dir))
	{
		printf("mkdtemp failed\n");
		return 2;
	}
	char chain[1024] = {0};
	snprintf(chain, sizeof chain, "%s/chain.txt", dir);
	if(argc > 2 && !strcmp(argv[1], "child")) return write_chain(argv[2]);
	/* Direct run: the writer produces a chain file that re-derives. */
	check(write_chain(chain) == 0, "writer open/append/close succeeds");
	pchie_ratchet_file_result rr = pchie_rederive_ratchet_chain(chain, NULL, 0);
	check(rr.ok && rr.length == 3, "chain file re-derives after close");
	/* Shim run: count fsyncs of the chain file during a fresh write. */
	char shim_c[1024] = {0}, shim_so[1024] = {0}, countf[1024] = {0}, cmd[4096] = {0};
	snprintf(shim_c, sizeof shim_c, "%s/shim.c", dir);
	snprintf(shim_so, sizeof shim_so, "%s/shim.so", dir);
	snprintf(countf, sizeof countf, "%s/count.txt", dir);
	FILE *f = fopen(shim_c, "w");
	if(!f)
	{
		printf("test_fix_anchor_e004: shim NOT RUN (cannot stage shim source)\n");
		return fails ? 1 : 0;
	}
	fputs(kShimSrc, f);
	fclose(f);
	snprintf(cmd, sizeof cmd, "cc -shared -fPIC -o '%s' '%s' -ldl", shim_so, shim_c);
	check(system(cmd) == 0, "fsync counting shim builds");
	unlink(chain);
	snprintf(cmd, sizeof cmd, "LD_PRELOAD='%s' FIX_E004_TARGET='%s' FIX_E004_COUNT='%s' '%s' child '%s'", shim_so,
			 chain, countf, argv[0], chain);
	const int rc = system(cmd);
	check(rc != -1 && WIFEXITED(rc) && WEXITSTATUS(rc) == 0, "child writer run under the shim succeeds");
	char *s = NULL;
	size_t n = 0;
	const char *err = NULL;
	int lines = 0;
	if(pchie_anchor_slurp(countf, &s, &n, &err) && s)
		for(size_t i = 0; i < n; ++i)
			if(s[i] == '\n') ++lines;
	free(s);
	check(lines >= 1, "at least one fsync of the chain file happened before the child exited (writer close)");
	/* Fail-shim run: fsync of the chain file fails with EIO, so the child
	 * must surface the failure through the writer close result (exit 5). */
	char fshim_c[1024] = {0}, fshim_so[1024] = {0};
	snprintf(fshim_c, sizeof fshim_c, "%s/fshim.c", dir);
	snprintf(fshim_so, sizeof fshim_so, "%s/fshim.so", dir);
	FILE *ff = fopen(fshim_c, "w");
	if(!ff)
	{
		printf("test_fix_anchor_e004: fail shim NOT RUN (cannot stage shim source)\n");
		return fails ? 1 : 0;
	}
	fputs(kFailShimSrc, ff);
	fclose(ff);
	snprintf(cmd, sizeof cmd, "cc -shared -fPIC -o '%s' '%s' -ldl", fshim_so, fshim_c);
	check(system(cmd) == 0, "fsync failing shim builds");
	unlink(chain);
	snprintf(cmd, sizeof cmd, "LD_PRELOAD='%s' FIX_E004_TARGET='%s' '%s' child '%s'", fshim_so, chain, argv[0], chain);
	const int frc = system(cmd);
	check(frc != -1 && WIFEXITED(frc) && WEXITSTATUS(frc) == 5,
		  "child surfaces the close-time sync failure through the writer close result");
	printf("test_fix_anchor_e004: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
#endif
}
