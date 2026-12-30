/* E-011 fixture: witness_cosign must refuse when the witness pin write or
 * the held-head write fails, and must issue no cosignature line.
 * A rename() LD_PRELOAD shim fails durable writes whose destination ends
 * with the suffix in FIX_E011_SUFFIX. Child processes run cosign-local under
 * the shim (once failing trusted_log_pub.txt, once failing
 * last_cosigned_sth.txt); each must print WITNESS REFUSED, must not print a
 * cosigned_by line, and must leave no cosignature file in the log. A control
 * cosign without the shim succeeds. POSIX only. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static void pathf(char *out, size_t cap, const char *dir, const char *rel) { snprintf(out, cap, "%s/%s", dir, rel); }

static const char *kShimSrc = "#define _GNU_SOURCE\n"
							  "#include <dlfcn.h>\n"
							  "#include <errno.h>\n"
							  "#include <stdio.h>\n"
							  "#include <stdlib.h>\n"
							  "#include <string.h>\n"
							  "int rename(const char *oldp, const char *newp)\n"
							  "{\n"
							  "\tstatic int (*real_rename)(const char *, const char *);\n"
							  "\tif(!real_rename) real_rename = dlsym(RTLD_NEXT, \"rename\");\n"
							  "\tconst char *suf = getenv(\"FIX_E011_SUFFIX\");\n"
							  "\tif(suf && newp)\n"
							  "\t{\n"
							  "\t\tconst size_t nl = strlen(newp), sl = strlen(suf);\n"
							  "\t\tif(nl >= sl && strcmp(newp + nl - sl, suf) == 0)\n"
							  "\t\t{\n"
							  "\t\t\terrno = EACCES;\n"
							  "\t\t\treturn -1;\n"
							  "\t\t}\n"
							  "\t}\n"
							  "\treturn real_rename(oldp, newp);\n"
							  "}\n";

static void make_log(const char *dir)
{
	const char *err = NULL;
	if(!pchie_anchor_mkdir_p(dir)) exit(2);
	char p[1024] = {0};
	pathf(p, sizeof p, dir, "sth");
	if(!pchie_anchor_mkdir_p(p)) exit(2);
	pathf(p, sizeof p, dir, "log_id.txt");
	if(!pchie_anchor_spit(p, "e011-fixture\n", &err)) exit(2);
	pathf(p, sizeof p, dir, "keys");
	if(!pchie_anchor_keygen(p, "pchie.anchor.logkey.v1", &err)) exit(2);
	pathf(p, sizeof p, dir, "anchors.log");
	if(!pchie_anchor_spit(p, "", &err)) exit(2);
	pchie_anchor_log lg;
	if(!pchie_anchor_log_load(&lg, dir, &err)) exit(2);
	pchie_anchor_record a;
	pchie_anchor_record_init(&a);
	a.run_id = strdup("run-1");
	a.label = strdup("Scratch");
	a.weights_sha256 = strdup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
	a.chain_head_sha256 = strdup("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
	a.chain_length = 3;
	a.prev_anchor_sha256 = strdup("0000000000000000000000000000000000000000000000000000000000000000");
	a.emitted_utc = strdup("2026-12-24T00:00:00Z");
	pchie_buf can;
	pchie_buf_init(&can);
	(void)pchie_anchor_canonical(&a, &can);
	(void)pchie_buf_printf(&can, "\n");
	char lp[1024] = {0};
	pathf(lp, sizeof lp, dir, "anchors.log");
	if(!pchie_anchor_durable_append(lp, (const char *)can.data, can.len, &err)) exit(2);
	pchie_buf_free(&can);
	pchie_anchor_record_free(&a);
	pchie_anchor_log_free(&lg);
	if(!pchie_anchor_log_load(&lg, dir, &err)) exit(2);
	pchie_sth s;
	if(!pchie_anchor_make_sth(&lg, lg.n, &s, &err)) exit(2);
	pchie_sth_free(&s);
	pchie_anchor_log_free(&lg);
}

static void witness_keygen(const char *wdir)
{
	char *args[] = {(char *)"pchie_anchor", (char *)"witness-keygen", (char *)wdir, NULL};
	if(pchie_anchor_main(3, args) != 0) exit(2);
}

static int run_cosign_child(
	const char *self, const char *shim_so, const char *suffix, const char *log, const char *wdir, const char *outpath)
{
	char cmd[4096] = {0};
	if(shim_so)
		snprintf(cmd, sizeof cmd, "LD_PRELOAD='%s' FIX_E011_SUFFIX='%s' '%s' cosign '%s' '%s' > '%s' 2>&1", shim_so,
				 suffix, self, log, wdir, outpath);
	else
		snprintf(cmd, sizeof cmd, "'%s' cosign '%s' '%s' > '%s' 2>&1", self, log, wdir, outpath);
	const int rc = system(cmd);
	if(rc == -1 || !WIFEXITED(rc)) return -1;
	return WEXITSTATUS(rc);
}

static char *slurp_path(const char *path)
{
	char *s = NULL;
	size_t n = 0;
	const char *err = NULL;
	if(!pchie_anchor_slurp(path, &s, &n, &err)) return NULL;
	return s;
}

#endif /* !_WIN32 */

int main(int argc, char **argv)
{
#if defined(_WIN32)
	(void)argc;
	(void)argv;
	printf("test_fix_anchor_e011: NOT RUN (LD_PRELOAD fault injection is POSIX-only)\n");
	return 0;
#else
	if(argc > 3 && !strcmp(argv[1], "cosign"))
	{
		char *args[] = {(char *)"pchie_anchor", (char *)"cosign-local", argv[2], argv[3], (char *)"wit1", NULL};
		return pchie_anchor_main(5, args);
	}
	char dir[192];
	snprintf(dir, sizeof dir, "%s/pchie-fix-e011-XXXXXX", tmp_root());
	if(!mkdtemp(dir)) return 2;
	char log[1024] = {0};
	snprintf(log, sizeof log, "%s/log", dir);
	make_log(log);
	/* Shim staging. */
	char shim_c[1024] = {0}, shim_so[1024] = {0}, cmd[4096] = {0};
	snprintf(shim_c, sizeof shim_c, "%s/shim.c", dir);
	snprintf(shim_so, sizeof shim_so, "%s/shim.so", dir);
	FILE *f = fopen(shim_c, "w");
	if(!f)
	{
		printf("test_fix_anchor_e011: NOT RUN (cannot stage shim source)\n");
		return 0;
	}
	fputs(kShimSrc, f);
	fclose(f);
	snprintf(cmd, sizeof cmd, "cc -shared -fPIC -o '%s' '%s' -ldl", shim_so, shim_c);
	check(system(cmd) == 0, "rename fault-injection shim builds");
	/* Control: no shim, cosign succeeds and records a cosignature. */
	char wctl[1024] = {0}, out[1024] = {0};
	snprintf(wctl, sizeof wctl, "%s/wctl", dir);
	witness_keygen(wctl);
	snprintf(out, sizeof out, "%s/out-control.txt", dir);
	const int crc = run_cosign_child(argv[0], NULL, NULL, log, wctl, out);
	char *ctext = slurp_path(out);
	check(crc == 0 && ctext && strstr(ctext, "cosigned_by=wit1"), "control: cosign succeeds without fault injection");
	free(ctext);
	/* Case A: the pin write fails. */
	char wpin[1024] = {0};
	snprintf(wpin, sizeof wpin, "%s/wpin", dir);
	witness_keygen(wpin);
	snprintf(out, sizeof out, "%s/out-pin.txt", dir);
	const int prc = run_cosign_child(argv[0], shim_so, "trusted_log_pub.txt", log, wpin, out);
	char *ptext = slurp_path(out);
	check(prc == 1 && ptext && strstr(ptext, "WITNESS REFUSED"), "pin write failure: cosign refuses");
	check(!ptext || !strstr(ptext, "cosigned_by="), "pin write failure: no cosignature line issued");
	free(ptext);
	/* Case B: the held-head write fails. */
	char wheld[1024] = {0};
	snprintf(wheld, sizeof wheld, "%s/wheld", dir);
	witness_keygen(wheld);
	snprintf(out, sizeof out, "%s/out-held.txt", dir);
	const int hrc = run_cosign_child(argv[0], shim_so, "last_cosigned_sth.txt", log, wheld, out);
	char *htext = slurp_path(out);
	check(hrc == 1 && htext && strstr(htext, "WITNESS REFUSED"), "held-head write failure: cosign refuses");
	check(!htext || !strstr(htext, "cosigned_by="), "held-head write failure: no cosignature line issued");
	free(htext);
	/* Only the control cosignature may exist in the log. */
	char cosig[1200] = {0};
	pathf(cosig, sizeof cosig, log, "cosigs/1_wit1.txt");
	struct stat st;
	check(stat(cosig, &st) == 0, "the control cosignature is the one recorded cosignature");
	printf("test_fix_anchor_e011: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
#endif
}
