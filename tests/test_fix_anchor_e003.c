/* E-003 fixture: ignored sync returns in anchor_fs.c.
 * Normal mode: durable write and lock acquire succeed.
 * Fault mode: the test builds an LD_PRELOAD shim whose fsync fails (EIO) for
 * directory descriptors and for paths ending in ".lock" (resolved through
 * /proc/self/fd), then re-runs itself as a child under the shim. The child
 * requires the durable write to return false (directory sync failed) and the
 * lock acquire to return false (stamp sync failed), and exits 42 only when
 * both refusals happen. POSIX only; other platforms print NOT RUN. */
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
							  "#include <stdio.h>\n"
							  "#include <string.h>\n"
							  "#include <sys/stat.h>\n"
							  "#include <unistd.h>\n"
							  "int fsync(int fd)\n"
							  "{\n"
							  "\tstatic int (*real_fsync)(int);\n"
							  "\tif(!real_fsync) real_fsync = dlsym(RTLD_NEXT, \"fsync\");\n"
							  "\tchar linkpath[64], target[1024];\n"
							  "\tsnprintf(linkpath, sizeof linkpath, \"/proc/self/fd/%d\", fd);\n"
							  "\tconst ssize_t tn = readlink(linkpath, target, sizeof target - 1);\n"
							  "\tstruct stat st;\n"
							  "\tif(tn > 0)\n"
							  "\t{\n"
							  "\t\ttarget[tn] = 0;\n"
							  "\t\tconst size_t tl = strlen(target);\n"
							  "\t\tif(tl >= 5 && strcmp(target + tl - 5, \".lock\") == 0)\n"
							  "\t\t{\n"
							  "\t\t\terrno = EIO;\n"
							  "\t\t\treturn -1;\n"
							  "\t\t}\n"
							  "\t}\n"
							  "\tif(fstat(fd, &st) == 0 && S_ISDIR(st.st_mode))\n"
							  "\t{\n"
							  "\t\terrno = EIO;\n"
							  "\t\treturn -1;\n"
							  "\t}\n"
							  "\treturn real_fsync(fd);\n"
							  "}\n";

static int child_mode(const char *dir)
{
	char path[1024] = {0};
	snprintf(path, sizeof path, "%s/state.txt", dir);
	const char *err = NULL;
	if(pchie_anchor_durable_write(path, "payload", 7, &err)) return 1; /* sync failure was swallowed */
	char lockp[1024] = {0};
	snprintf(lockp, sizeof lockp, "%s/claim.lock", dir);
	pchie_anchor_lock lk;
	char lerr[160] = {0};
	if(pchie_anchor_lock_acquire(&lk, lockp, lerr, sizeof lerr))
	{
		pchie_anchor_lock_release(&lk);
		return 2; /* stamp sync failure was swallowed */
	}
	struct stat st;
	if(stat(lockp, &st) == 0) return 3; /* a failed acquire left a claim file behind */
	return 42;
}

#endif /* !_WIN32 */

int main(int argc, char **argv)
{
#if defined(_WIN32)
	(void)argc;
	(void)argv;
	printf("test_fix_anchor_e003: NOT RUN (LD_PRELOAD fault injection is POSIX-only)\n");
	return 0;
#else
	if(argc > 2 && !strcmp(argv[1], "child")) return child_mode(argv[2]);
	char dir[192];
	snprintf(dir, sizeof dir, "%s/pchie-fix-e003-XXXXXX", tmp_root());
	if(!mkdtemp(dir))
	{
		printf("mkdtemp failed\n");
		return 2;
	}
	char path[1024] = {0};
	snprintf(path, sizeof path, "%s/state.txt", dir);
	const char *err = NULL;
	check(pchie_anchor_durable_write(path, "payload", 7, &err), "normal durable write succeeds");
	char lockp[1024] = {0};
	snprintf(lockp, sizeof lockp, "%s/claim.lock", dir);
	pchie_anchor_lock lk;
	char lerr[160] = {0};
	check(pchie_anchor_lock_acquire(&lk, lockp, lerr, sizeof lerr), "normal lock acquire succeeds");
	pchie_anchor_lock_release(&lk);
	/* Build the fsync fault-injection shim and re-run as a child under it. */
	char shim_c[1024] = {0}, shim_so[1024] = {0}, cmd[4096] = {0};
	snprintf(shim_c, sizeof shim_c, "%s/shim.c", dir);
	snprintf(shim_so, sizeof shim_so, "%s/shim.so", dir);
	FILE *f = fopen(shim_c, "w");
	if(!f)
	{
		printf("test_fix_anchor_e003: NOT RUN (cannot stage shim source)\n");
		return fails ? 1 : 0;
	}
	fputs(kShimSrc, f);
	fclose(f);
	snprintf(cmd, sizeof cmd, "cc -shared -fPIC -o '%s' '%s' -ldl", shim_so, shim_c);
	check(system(cmd) == 0, "fsync fault-injection shim builds");
	snprintf(cmd, sizeof cmd, "LD_PRELOAD='%s' '%s' child '%s'", shim_so, argv[0], dir);
	const int rc = system(cmd);
	check(rc != -1 && WIFEXITED(rc) && WEXITSTATUS(rc) == 42,
		  "under fsync fault injection: durable write fails and lock acquire fails, no claim left");
	printf("test_fix_anchor_e003: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
#endif
}
