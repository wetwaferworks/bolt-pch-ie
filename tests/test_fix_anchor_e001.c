/* E-001 fixture: two consecutive durable writes to one path both succeed on
 * POSIX and the second payload is what a reader sees. The Windows replace
 * case (MoveFileExA) is BLOCKED on this bench: no Windows host. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "pchie_c/posix_compat.h"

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

int main(void)
{
	char dir[192];
	snprintf(dir, sizeof dir, "%s/pchie-fix-e001-XXXXXX", tmp_root());
	if(!mkdtemp(dir))
	{
		printf("mkdtemp failed\n");
		return 2;
	}
	char path[1024] = {0};
	snprintf(path, sizeof path, "%s/state.txt", dir);
	const char *err = NULL;
	check(pchie_anchor_durable_write(path, "first", 5, &err), "first durable write succeeds");
	check(pchie_anchor_durable_write(path, "second-payload", 14, &err), "second durable write replaces the first");
	char *s = NULL;
	size_t n = 0;
	check(pchie_anchor_slurp(path, &s, &n, &err) && n == 14 && s && memcmp(s, "second-payload", 14) == 0,
		  "reader sees the second payload");
	free(s);
	unlink(path);
	rmdir(dir);
	printf("test_fix_anchor_e001: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
}
