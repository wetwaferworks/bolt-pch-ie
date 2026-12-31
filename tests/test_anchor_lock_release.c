/* Windows anchor lock release (December 30, 2026 review, P1 item 1).
 * Releasing a writer lock must remove its lock file, so the next writer can acquire it.
 * The D-006 fixture renames an open lock file by hand, which Windows refuses while the
 * handle is open, so this test checks release directly on every platform.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

static int fails = 0;
static void check(int ok, const char *what)
{
	printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
	if(!ok) ++fails;
}
static int exists_p(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0;
}

int main(void)
{
	char dir[512], path[600];
#ifdef _WIN32
	const char *base = getenv("TEMP");
	if(!base || !*base) base = ".";
	snprintf(dir, sizeof dir, "%s\\pchie-anchor-lock-%d", base, (int)getpid());
	_mkdir(dir);
#else
	const char *base = getenv("TMPDIR");
	if(!base || !*base) base = "/tmp";
	snprintf(dir, sizeof dir, "%s/pchie-anchor-lock-%d", base, (int)getpid());
	mkdir(dir, 0700);
#endif
	snprintf(path, sizeof path, "%s/claim.lock", dir);
	remove(path);
	char err[160] = {0};
	for(int cycle = 0; cycle < 3; ++cycle)
	{
		pchie_anchor_lock a = {0};
		a.fd = -1;
		check(pchie_anchor_lock_acquire(&a, path, err, sizeof err), "acquire succeeds");
		check(exists_p(path), "the lock file exists while held");
		pchie_anchor_lock b = {0};
		b.fd = -1;
		check(!pchie_anchor_lock_acquire(&b, path, err, sizeof err), "a second writer is refused while the lock is held");
		pchie_anchor_lock_release(&a);
		check(!exists_p(path), "release removes the lock file");
	}
	pchie_anchor_lock c = {0};
	c.fd = -1;
	check(pchie_anchor_lock_acquire(&c, path, err, sizeof err), "acquire succeeds after release");
	pchie_anchor_lock_release(&c);
	remove(path);
#ifdef _WIN32
	_rmdir(dir);
#else
	rmdir(dir);
#endif
	printf("test_anchor_lock_release: %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
	return fails ? 1 : 0;
}
