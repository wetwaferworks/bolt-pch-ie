/* E-006 fixture: torn-tail truncation in pchie_anchor_recover preserves the
 * removed bytes before truncating (backup-first, the Stage 5 VSR CONF-2
 * shape), and refuses, leaving the journal byte-identical, when preservation
 * cannot be written.
 * Case 1: a torn final record recovers to COMPLETED; the live log is cut at
 * the torn segment; a preserved copy under <dir>/preserved/ holds the full
 * original log byte-for-byte (so the removed tail is present byte-for-byte).
 * Case 2: <dir>/preserved is a regular file, so no preserved copy can be
 * created; recovery refuses and anchors.log is byte-identical afterwards. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static void make_log(const char *dir)
{
	const char *err = NULL;
	if(!pchie_anchor_mkdir_p(dir)) exit(2);
	char p[1024] = {0};
	pathf(p, sizeof p, dir, "sth");
	if(!pchie_anchor_mkdir_p(p)) exit(2);
	pathf(p, sizeof p, dir, "log_id.txt");
	if(!pchie_anchor_spit(p, "e006-fixture\n", &err)) exit(2);
	pathf(p, sizeof p, dir, "keys");
	if(!pchie_anchor_keygen(p, "pchie.anchor.logkey.v1", &err)) exit(2);
	pathf(p, sizeof p, dir, "anchors.log");
	if(!pchie_anchor_spit(p, "", &err)) exit(2);
}

static void emit_record(const char *dir, const char *run_id)
{
	const char *err = NULL;
	pchie_anchor_log lg;
	if(!pchie_anchor_log_load(&lg, dir, &err)) exit(2);
	pchie_anchor_record a;
	pchie_anchor_record_init(&a);
	a.run_id = strdup(run_id);
	a.label = strdup("Scratch");
	a.weights_sha256 = strdup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
	a.chain_head_sha256 = strdup("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
	a.chain_length = 3;
	if(lg.n)
	{
		pchie_anchor_record prev;
		pchie_anchor_record_init(&prev);
		if(!pchie_anchor_record_parse(lg.recs[lg.n - 1], &prev, &err)) exit(2);
		uint8_t h[32];
		pchie_anchor_record_hash(&prev, h);
		char hx[65];
		pchie_hex(h, 32, hx);
		a.prev_anchor_sha256 = strdup(hx);
		pchie_anchor_record_free(&prev);
	}
	else
	{
		a.prev_anchor_sha256 = strdup("0000000000000000000000000000000000000000000000000000000000000000");
	}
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

static void add_torn_tail(const char *dir)
{
	char lp[1024] = {0};
	pathf(lp, sizeof lp, dir, "anchors.log");
	const char *err = NULL;
	const char *tail = "anchor|run_id=torn-partial-record-no-newline";
	if(!pchie_anchor_durable_append(lp, tail, strlen(tail), &err)) exit(2);
}

static char *slurp_path(const char *path, size_t *n_out)
{
	char *s = NULL;
	size_t n = 0;
	const char *err = NULL;
	if(!pchie_anchor_slurp(path, &s, &n, &err))
	{
		*n_out = 0;
		return NULL;
	}
	*n_out = n;
	return s;
}

#endif /* !_WIN32 */

int main(void)
{
#if defined(_WIN32)
	printf("test_fix_anchor_e006: NOT RUN (torn-tail truncation is POSIX-only in this tree)\n");
	return 0;
#else
	/* Case 1: preservation succeeds. */
	char dir1[192];
	snprintf(dir1, sizeof dir1, "%s/pchie-fix-e006-a-XXXXXX", tmp_root());
	if(!mkdtemp(dir1)) return 2;
	make_log(dir1);
	emit_record(dir1, "run-1");
	emit_record(dir1, "run-2");
	add_torn_tail(dir1);
	char lp[1024] = {0};
	pathf(lp, sizeof lp, dir1, "anchors.log");
	size_t orig_n = 0;
	char *orig = slurp_path(lp, &orig_n);
	check(orig != NULL, "case 1: original log staged with a torn tail");
	pchie_anchor_report rep = {0};
	const char *err = NULL;
	const bool recovered = pchie_anchor_recover(dir1, NULL, &rep, &err);
	check(recovered && rep.state == PCHIE_ANCHOR_STATE_COMPLETED, "case 1: recovery completes (same classification)");
	size_t now_n = 0;
	char *now = slurp_path(lp, &now_n);
	check(now && orig && now_n < orig_n && memcmp(now, orig, now_n) == 0 && now_n > 0 && now[now_n - 1] == '\n',
		  "case 1: live log is the original cut exactly at the torn segment");
	/* The preserved copy holds the full original, torn bytes included. */
	char pdir[1024] = {0};
	pathf(pdir, sizeof pdir, dir1, "preserved");
	DIR *dh = opendir(pdir);
	check(dh != NULL, "case 1: preserved-copies directory exists");
	int preserved_ok = 0;
	if(dh)
	{
		struct dirent *de;
		while((de = readdir(dh)) != NULL)
		{
			if(!strstr(de->d_name, ".preserved")) continue;
			char pp[1200] = {0};
			snprintf(pp, sizeof pp, "%s/%s", pdir, de->d_name);
			size_t pn = 0;
			char *pb = slurp_path(pp, &pn);
			if(pb && orig && pn == orig_n && memcmp(pb, orig, orig_n) == 0) preserved_ok = 1;
			free(pb);
		}
		closedir(dh);
	}
	check(preserved_ok, "case 1: preserved copy holds the full original byte-for-byte (removed tail included)");
	free(orig);
	free(now);

	/* Case 2: preservation cannot be written; recovery refuses, log untouched. */
	char dir2[192];
	snprintf(dir2, sizeof dir2, "%s/pchie-fix-e006-b-XXXXXX", tmp_root());
	if(!mkdtemp(dir2)) return 2;
	make_log(dir2);
	emit_record(dir2, "run-1");
	add_torn_tail(dir2);
	char block[1024] = {0};
	pathf(block, sizeof block, dir2, "preserved");
	if(!pchie_anchor_spit(block, "not a directory\n", &err)) return 2;
	char lp2[1024] = {0};
	pathf(lp2, sizeof lp2, dir2, "anchors.log");
	size_t before_n = 0;
	char *before = slurp_path(lp2, &before_n);
	pchie_anchor_report rep2 = {0};
	const bool refused = !pchie_anchor_recover(dir2, NULL, &rep2, &err);
	check(refused, "case 2: recovery refuses when preservation cannot be written");
	size_t after_n = 0;
	char *after = slurp_path(lp2, &after_n);
	check(before && after && after_n == before_n && memcmp(before, after, before_n) == 0,
		  "case 2: anchors.log is byte-identical after the refused recovery");
	free(before);
	free(after);
	printf("test_fix_anchor_e006: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
#endif
}
