/* D-006 fixture (anchor part): lock release must not unlink a claim it did
 * not acquire. Sequence from the register: acquire a claim, quarantine it
 * by hand (rename aside, as recovery does), acquire a second claim at the
 * same path, release the FIRST handle, and require the second claim file to
 * still exist and a third acquire to still be refused. Releasing the second
 * handle then removes its own claim and a fresh acquire succeeds.
 * POSIX identity is device+inode; the Windows nonce form is BLOCKED on this
 * bench (no Windows host) and is covered by code inspection only. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static int exists_p(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0;
}

int main(void)
{
	char dir[192];
	snprintf(dir, sizeof dir, "%s/pchie-fix-d006-XXXXXX", tmp_root());
	if(!mkdtemp(dir)) return 2;
	char path[1024] = {0}, quarantine[1024] = {0};
	snprintf(path, sizeof path, "%s/claim.lock", dir);
	snprintf(quarantine, sizeof quarantine, "%s/claim.lock.quarantine", dir);
	char err[160] = {0};
	pchie_anchor_lock first = {0}, second = {0}, third = {0};
	first.fd = -1;
	second.fd = -1;
	third.fd = -1;
	check(pchie_anchor_lock_acquire(&first, path, err, sizeof err), "first acquire succeeds");
	check(rename(path, quarantine) == 0, "first claim quarantined by hand");
	check(pchie_anchor_lock_acquire(&second, path, err, sizeof err), "second acquire at the same path succeeds");
	pchie_anchor_lock_release(&first);
	check(exists_p(path), "releasing the first handle leaves the second claim file in place");
	check(!pchie_anchor_lock_acquire(&third, path, err, sizeof err),
		  "third acquire is still refused (second claim lives)");
	pchie_anchor_lock_release(&second);
	check(!exists_p(path), "releasing the second handle removes its own claim");
	check(pchie_anchor_lock_acquire(&third, path, err, sizeof err), "acquire succeeds after the rightful release");
	pchie_anchor_lock_release(&third);
	unlink(quarantine);
	rmdir(dir);
	printf("test_fix_anchor_d006: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
}
