/* GZ-001 fixture: durable write must not report success when the parent
 * directory cannot be opened for the directory sync.
 * Normal mode: durable write succeeds and the payload lands.
 * Fault mode: the test builds an LD_PRELOAD shim whose open and openat fail
 * with EACCES for the parent directory path named by PCHIE_GZ001_DIR (the
 * temp-file create in the same directory uses a different path and is not
 * touched), then re-runs itself as a child under the shim. The child
 * requires the durable write to return false with an error recorded, and
 * requires the renamed file to still be present with its payload (a
 * completed rename, retained for inspection, is not a verified durable
 * commit). The child exits 42 only when both hold. Before the fix the
 * directory-open failure was silently skipped and the write returned true,
 * so the child exits 1. POSIX only; other platforms print NOT RUN. */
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

static const char *kShimSrc = "#define _GNU_SOURCE\n"
							  "#include <dlfcn.h>\n"
							  "#include <errno.h>\n"
							  "#include <fcntl.h>\n"
							  "#include <stdarg.h>\n"
							  "#include <stdlib.h>\n"
							  "#include <string.h>\n"
							  "#include <sys/stat.h>\n"
							  "static int gz001_hit(const char *path, int flags)\n"
							  "{\n"
							  "\tconst char *target = getenv(\"PCHIE_GZ001_DIR\");\n"
							  "\treturn target && path && !(flags & O_CREAT) && strcmp(path, target) == 0;\n"
							  "}\n"
							  "int open(const char *path, int flags, ...)\n"
							  "{\n"
							  "\tstatic int (*real_open)(const char *, int, mode_t);\n"
							  "\tif(!real_open) real_open = dlsym(RTLD_NEXT, \"open\");\n"
							  "\tmode_t mode = 0;\n"
							  "\tif(flags & (O_CREAT | O_TMPFILE))\n"
							  "\t{\n"
							  "\t\tva_list ap;\n"
							  "\t\tva_start(ap, flags);\n"
							  "\t\tmode = va_arg(ap, mode_t);\n"
							  "\t\tva_end(ap);\n"
							  "\t}\n"
							  "\tif(gz001_hit(path, flags))\n"
							  "\t{\n"
							  "\t\terrno = EACCES;\n"
							  "\t\treturn -1;\n"
							  "\t}\n"
							  "\treturn real_open(path, flags, mode);\n"
							  "}\n"
							  "int openat(int dirfd, const char *path, int flags, ...)\n"
							  "{\n"
							  "\tstatic int (*real_openat)(int, const char *, int, mode_t);\n"
							  "\tif(!real_openat) real_openat = dlsym(RTLD_NEXT, \"openat\");\n"
							  "\tmode_t mode = 0;\n"
							  "\tif(flags & (O_CREAT | O_TMPFILE))\n"
							  "\t{\n"
							  "\t\tva_list ap;\n"
							  "\t\tva_start(ap, flags);\n"
							  "\t\tmode = va_arg(ap, mode_t);\n"
							  "\t\tva_end(ap);\n"
							  "\t}\n"
							  "\tif(dirfd == AT_FDCWD && gz001_hit(path, flags))\n"
							  "\t{\n"
							  "\t\terrno = EACCES;\n"
							  "\t\treturn -1;\n"
							  "\t}\n"
							  "\treturn real_openat(dirfd, path, flags, mode);\n"
							  "}\n";

static int child_mode(const char *dir)
{
	char path[1024] = {0};
	snprintf(path, sizeof path, "%s/state.txt", dir);
	const char *err = NULL;
	if(pchie_anchor_durable_write(path, "payload", 7, &err)) return 1; /* directory-open failure was swallowed */
	if(!err || !err[0]) return 2;									   /* refusal recorded no error */
	FILE *f = fopen(path, "rb");
	if(!f) return 3; /* the renamed file was not retained for inspection */
	char buf[16] = {0};
	const size_t n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	if(n != 7 || memcmp(buf, "payload", 7) != 0) return 4; /* retained file lost the payload */
	return 42;
}

#endif /* !_WIN32 */

int main(int argc, char **argv)
{
#if defined(_WIN32)
	(void)argc;
	(void)argv;
	printf("test_fix_anchor_gz001: NOT RUN (LD_PRELOAD fault injection is POSIX-only)\n");
	return 0;
#else
	if(argc > 2 && !strcmp(argv[1], "child")) return child_mode(argv[2]);
	char dir[192];
	snprintf(dir, sizeof dir, "%s/pchie-fix-gz001-XXXXXX", tmp_root());
	if(!mkdtemp(dir))
	{
		printf("mkdtemp failed\n");
		return 2;
	}
	char path[1024] = {0};
	snprintf(path, sizeof path, "%s/state.txt", dir);
	const char *err = NULL;
	check(pchie_anchor_durable_write(path, "payload", 7, &err), "normal durable write succeeds");
	/* Build the directory-open fault-injection shim and re-run as a child under it. */
	char shim_c[1024] = {0}, shim_so[1024] = {0}, cmd[4096] = {0};
	snprintf(shim_c, sizeof shim_c, "%s/shim.c", dir);
	snprintf(shim_so, sizeof shim_so, "%s/shim.so", dir);
	FILE *f = fopen(shim_c, "w");
	if(!f)
	{
		printf("test_fix_anchor_gz001: NOT RUN (cannot stage shim source)\n");
		return fails ? 1 : 0;
	}
	fputs(kShimSrc, f);
	fclose(f);
	snprintf(cmd, sizeof cmd, "cc -shared -fPIC -o '%s' '%s' -ldl", shim_so, shim_c);
	check(system(cmd) == 0, "directory-open fault-injection shim builds");
	snprintf(cmd, sizeof cmd, "PCHIE_GZ001_DIR='%s' LD_PRELOAD='%s' '%s' child '%s'", dir, shim_so, argv[0], dir);
	const int rc = system(cmd);
	check(rc != -1 && WIFEXITED(rc) && WEXITSTATUS(rc) == 42,
		  "under directory-open fault injection: durable write refuses, error recorded, file retained");
	printf("test_fix_anchor_gz001: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
#endif
}
