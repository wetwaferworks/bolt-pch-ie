/* D-006 fixture (neml part): releasing a stale writer handle must not
 * unlink a second writer's live claim at the same path. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/neml.h"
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

static int g_pass = 0, g_fail = 0;
static void check(int ok, const char *what)
{
	printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
	if(ok)
		++g_pass;
	else
		++g_fail;
}

static bool exists(const char *path)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	fclose(f);
	return true;
}

int main(void)
{
	char dir[192];
	snprintf(dir, sizeof dir, "%s/lifecycle-d006-XXXXXX", tmp_root());
	if(!mkdtemp(dir))
	{
		printf("mkdtemp failed\n");
		return 1;
	}
	char lockpath[512] = {0};
	snprintf(lockpath, sizeof lockpath, "%s/nemo_episodic.lock", dir);

	pchie_neml_writer w1 = {0};
	pchie_neml_writer_init(&w1);
	check(pchie_neml_writer_acquire(&w1, dir, NULL), "first writer acquires the claim");
	/* Operator removes the claim; a second writer acquires the same path. */
	remove(lockpath);
	pchie_neml_writer w2 = {0};
	pchie_neml_writer_init(&w2);
	check(pchie_neml_writer_acquire(&w2, dir, NULL), "second writer acquires the same path");
	/* The stale first release must not delete the second writer's claim. */
	pchie_neml_writer_release(&w1);
	check(exists(lockpath), "second writer's claim file survives the stale release");
	pchie_neml_writer w3 = {0};
	pchie_neml_writer_init(&w3);
	check(!pchie_neml_writer_acquire(&w3, dir, NULL), "a third acquire is still refused while the second holds");
	pchie_neml_writer_release(&w2);
	check(!exists(lockpath), "the live holder's own release removes its claim");
	printf("test_fix_lifecycle_d006: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
