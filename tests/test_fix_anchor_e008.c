/* E-008 fixture: anchor verify must not trust sth_latest.txt alone.
 * A log is built with 5 records and STHs at sizes 1..5. The honest log
 * verifies PASS and reports the largest verified STH size (5). Then
 * sth_latest.txt is replaced by the genuine, validly signed size-3 STH:
 * verify must not pass silently; it must FAIL with the rollback named. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include <fcntl.h>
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

static void pathf(char *out, size_t cap, const char *dir, const char *rel) { snprintf(out, cap, "%s/%s", dir, rel); }

typedef struct
{
	int rc;
	char *text;
} Out;

static Out run_verify(const char *dir)
{
	char tmpl[192];
	snprintf(tmpl, sizeof tmpl, "%s/pchie-fix-e008-XXXXXX", tmp_root());
	int tfd = mkstemp(tmpl);
	if(tfd < 0)
	{
		Out o = {2, NULL};
		return o;
	}
	fflush(stdout);
	fflush(stderr);
	int old_out = dup(STDOUT_FILENO), old_err = dup(STDERR_FILENO);
	dup2(tfd, STDOUT_FILENO);
	dup2(tfd, STDERR_FILENO);
	char *args[] = {(char *)"pchie_anchor", (char *)"verify", (char *)dir, (char *)"--anchor-index", (char *)"0", NULL};
	const int rc = pchie_anchor_main(5, args);
	fflush(stdout);
	fflush(stderr);
	dup2(old_out, STDOUT_FILENO);
	dup2(old_err, STDERR_FILENO);
	close(old_out);
	close(old_err);
	off_t sz = lseek(tfd, 0, SEEK_END);
	if(sz < 0) sz = 0;
	lseek(tfd, 0, SEEK_SET);
	char *buf = malloc((size_t)sz + 1);
	size_t got = 0;
	while(got < (size_t)sz)
	{
		ssize_t r = read(tfd, buf + got, (size_t)sz - got);
		if(r <= 0) break;
		got += (size_t)r;
	}
	buf[got] = 0;
	close(tfd);
	unlink(tmpl);
	Out o = {rc, buf};
	return o;
}

static void make_log(const char *dir)
{
	const char *err = NULL;
	if(!pchie_anchor_mkdir_p(dir)) exit(2);
	char p[1024] = {0};
	pathf(p, sizeof p, dir, "sth");
	if(!pchie_anchor_mkdir_p(p)) exit(2);
	pathf(p, sizeof p, dir, "log_id.txt");
	if(!pchie_anchor_spit(p, "e008-fixture\n", &err)) exit(2);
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

int main(void)
{
	char dir[192];
	snprintf(dir, sizeof dir, "%s/pchie-fix-e008-log-XXXXXX", tmp_root());
	if(!mkdtemp(dir)) return 2;
	make_log(dir);
	for(int i = 1; i <= 5; ++i)
	{
		char run[32] = {0};
		snprintf(run, sizeof run, "run-%d", i);
		emit_record(dir, run);
	}
	Out honest = run_verify(dir);
	check(honest.rc == 0, "honest log: verify passes");
	check(honest.text && strstr(honest.text, "largest verified STH size=5"),
		  "honest log: largest verified STH size reported");
	check(honest.text && strstr(honest.text, "PASS sth_latest_matches_sth_file"),
		  "honest log: sth_latest matches its per-size STH file");
	free(honest.text);
	/* Roll sth_latest back to the genuine size-3 STH. */
	char s3[1024] = {0}, latest[1024] = {0};
	pathf(s3, sizeof s3, dir, "sth/sth_3.txt");
	pathf(latest, sizeof latest, dir, "sth_latest.txt");
	char *s = NULL;
	size_t n = 0;
	const char *err = NULL;
	if(!pchie_anchor_slurp(s3, &s, &n, &err)) return 2;
	if(!pchie_anchor_spit(latest, s, &err)) return 2;
	free(s);
	Out rolled = run_verify(dir);
	check(rolled.rc != 0, "rolled-back sth_latest: verify does not pass");
	check(rolled.text && strstr(rolled.text, "ROLLED BACK"),
		  "rolled-back sth_latest: the rollback is named in the output");
	free(rolled.text);
	printf("test_fix_anchor_e008: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
}
