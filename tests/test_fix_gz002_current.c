/* GZ-002 fixture: malformed CURRENT records must fail closed.
 * The CURRENT reader used to copy raw bytes into a C string without
 * validating the byte sequence, so a record with an embedded NUL was
 * read and resolved as its pre-NUL prefix (Gizmo's reproduction:
 * visible_id=g1, read and resolve both succeed), and no length bound
 * applied anywhere. The on-disk format is exactly one generation id
 * and one trailing newline, the only thing the writer emits.
 * Cases: (1) embedded NUL: read and resolve must refuse; (2) a 300-byte
 * id: read must refuse (the canonical maximum is
 * PCHIE_GENERATION_ID_MAX_LEN); (3) trailing garbage after the id:
 * read must refuse; (4) a well-formed record for an existing
 * generation: read and resolve must still succeed. On the unmodified
 * code cases 1 to 3 are accepted by the reader and this fixture fails. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/run_close.h"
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

static void make_root(char *root, size_t cap, const char *gen_id)
{
	char tmpl[192];
	snprintf(tmpl, sizeof tmpl, "%s/pchie-fix-gz002-XXXXXX", tmp_root());
	if(!mkdtemp(tmpl))
	{
		snprintf(root, cap, "%s/pchie-fix-gz002-none", tmp_root());
		return;
	}
	snprintf(root, cap, "%s", tmpl);
	if(gen_id)
	{
		char gens[1200] = {0}, gen[1200] = {0};
		snprintf(gens, sizeof gens, "%s/generations", root);
		mkdir(gens, 0700);
		snprintf(gen, sizeof gen, "%s/%s", gens, gen_id);
		mkdir(gen, 0700);
	}
}

static void write_current(const char *root, const void *bytes, size_t n)
{
	char path[1200] = {0};
	snprintf(path, sizeof path, "%s/CURRENT", root);
	FILE *f = fopen(path, "wb");
	if(!f) return;
	fwrite(bytes, 1, n, f);
	fclose(f);
}

int main(void)
{
	char root[1200] = {0}, out[1200] = {0}, dir[1200] = {0};
	const char *err = NULL;
	/* Case 1: embedded NUL, generation g1 exists (Gizmo's reproduction). */
	make_root(root, sizeof root, "g1");
	static const char nul_rec[] = {'g', '1', '\0', 'j', 'u', 'n', 'k'};
	write_current(root, nul_rec, sizeof nul_rec);
	check(!pchie_bundle_read_current(root, out, sizeof out, &err), "embedded NUL: read_current refuses");
	check(!pchie_bundle_resolve_current(root, dir, sizeof dir, &err), "embedded NUL: resolve_current refuses");
	/* Case 2: overlong id (300 bytes plus the newline). */
	make_root(root, sizeof root, NULL);
	char big[320];
	memset(big, 'a', 300);
	big[300] = '\n';
	write_current(root, big, 301);
	check(!pchie_bundle_read_current(root, out, sizeof out, &err), "overlong id: read_current refuses");
	/* Case 3: trailing garbage after the id. */
	make_root(root, sizeof root, NULL);
	write_current(root, "g1\ng2\n", 6);
	check(!pchie_bundle_read_current(root, out, sizeof out, &err), "trailing garbage: read_current refuses");
	/* Case 4: well-formed record, existing generation: still accepted. */
	make_root(root, sizeof root, "gen-1");
	write_current(root, "gen-1\n", 6);
	check(pchie_bundle_read_current(root, out, sizeof out, &err) && strcmp(out, "gen-1") == 0,
		  "well-formed record: read_current accepts and returns the id");
	check(pchie_bundle_resolve_current(root, dir, sizeof dir, &err), "well-formed record: resolve_current accepts");
	printf("test_fix_gz002_current: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
}
