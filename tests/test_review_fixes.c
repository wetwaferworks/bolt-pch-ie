#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
/* Regression tests for the December 30, 2026 review fixes that had no test yet:
 *   - restored SHA-256 and FNV chains are marked restored, and a head of the wrong
 *     length is refused instead of padded or truncated;
 *   - pillar files: trailing data, duplicate keys and embedded NUL are refused, and a
 *     failed load leaves the pillars already in memory unchanged;
 *   - a one-shot engine call that hangs ends at its deadline instead of waiting forever.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/chain.h"
#include "pchie_c/glimmer_process.h"
#include "pchie_c/pillars.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static int g_fail = 0;
static void check(int ok, const char *what)
{
	printf("[REVIEW-FIXES] %-84s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

static void set_env(const char *name, const char *value)
{
#ifdef _WIN32
	_putenv_s(name, value ? value : "");
#else
	if(value) setenv(name, value, 1);
	else unsetenv(name);
#endif
}

static void chain_tests(void)
{
	pchie_hash_chain c;
	uint8_t head[32] = {0};
	for(int i = 0; i < 32; ++i)
		head[i] = (uint8_t)(i + 1);
	pchie_chain_init_sha256(&c);
	check(!pchie_chain_restored(&c), "a new SHA-256 chain is not marked restored");
	pchie_chain_restore_head(&c, head, 16, 3);
	check(!pchie_chain_restored(&c) && pchie_chain_length(&c) == 0, "a short SHA-256 head is refused, chain unchanged");
	pchie_chain_restore_head(&c, head, 32, 3);
	check(pchie_chain_restored(&c) && pchie_chain_length(&c) == 3, "a restored SHA-256 chain is marked restored");
	const char *err = NULL;
	check(pchie_chain_reset(&c, &err) && !pchie_chain_restored(&c), "reset clears the restored mark");
	pchie_chain_destroy(&c);

	pchie_chain_init_fnv(&c);
	check(!pchie_chain_restored(&c), "a new FNV chain is not marked restored");
	pchie_chain_restore_head(&c, head, 4, 2);
	check(!pchie_chain_restored(&c), "a short FNV head is refused");
	pchie_chain_restore_head(&c, head, 8, 2);
	check(pchie_chain_restored(&c) && pchie_chain_length(&c) == 2, "a restored FNV chain is marked restored");
	pchie_chain_destroy(&c);
}

static bool write_text(const char *path, const char *text, size_t len)
{
	FILE *f = fopen(path, "wb");
	if(!f) return false;
	const bool ok = fwrite(text, 1, len, f) == len;
	return fclose(f) == 0 && ok;
}

static char *read_text(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if(!f) return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *b = malloc((size_t)n + 1);
	if(b && fread(b, 1, (size_t)n, f) != (size_t)n)
	{
		free(b);
		b = NULL;
	}
	fclose(f);
	if(b)
	{
		b[n] = 0;
		*len = (size_t)n;
	}
	return b;
}

static void pillar_tests(const char *dir)
{
	char path[512];
	pchie_err err;
	pchie_err_clear(&err);
#ifdef _WIN32
	CreateDirectoryA(dir, NULL);
#else
	mkdir(dir, 0700);
#endif
	pchie_pillars *saved = pchie_pillars_new();
	check(saved && pchie_pillars_amend(saved, PCHIE_PILLAR_PERSONALITY, "name", "saved-name", &err) &&
			  pchie_pillars_amend(saved, PCHIE_PILLAR_MOOD, "valence", "0.25", &err) && pchie_pillars_save(saved, dir, &err),
		  "pillars: a set is saved");
	snprintf(path, sizeof path, "%s/personality.pchie", dir);
	size_t len = 0;
	char *good = read_text(path, &len);
	check(good != NULL, "pillars: the saved personality file can be read");
	if(!good) return;

	pchie_pillars *live = pchie_pillars_new();
	pchie_pillars_amend(live, PCHIE_PILLAR_PERSONALITY, "name", "live-name", &err);

	/* Trailing data after END. */
	char *bad = malloc(len + 16);
	memcpy(bad, good, len);
	memcpy(bad + len, "stray\n", 6);
	write_text(path, bad, len + 6);
	pchie_err_clear(&err);
	check(!pchie_pillars_load(live, dir, &err), "pillars: data after END is refused");
	const char *v = NULL;
	check(pchie_pillars_get(live, PCHIE_PILLAR_PERSONALITY, "name", &v, NULL) && v && strcmp(v, "live-name") == 0,
		  "pillars: a failed load leaves the pillars in memory unchanged");

	/* Embedded NUL. */
	memcpy(bad, good, len);
	bad[len / 2] = 0;
	write_text(path, bad, len);
	pchie_err_clear(&err);
	check(!pchie_pillars_load(live, dir, &err), "pillars: an embedded NUL byte is refused");

	write_text(path, good, len);
	pchie_err_clear(&err);
	check(pchie_pillars_load(live, dir, &err) &&
			  pchie_pillars_get(live, PCHIE_PILLAR_PERSONALITY, "name", &v, NULL) && v && strcmp(v, "saved-name") == 0,
		  "pillars: the intact files load again");
	/* Duplicate key: repeat the first entry before END. */
	{
		const char *endmark = strstr(good, "END\n");
		const char *entry = strstr(good, "E ");
		if(endmark && entry && entry < endmark)
		{
			const size_t elen = (size_t)(endmark - entry);
			char *dup = malloc(len + elen);
			const size_t head = (size_t)(endmark - good);
			memcpy(dup, good, head);
			memcpy(dup + head, entry, elen);
			memcpy(dup + head + elen, endmark, 4);
			write_text(path, dup, head + elen + 4);
			remove("review-fixes-pillars/pillars.manifest");
			pchie_err_clear(&err);
			check(!pchie_pillars_load(live, dir, &err) && strstr(err.msg, "duplicate") != NULL,
				  "pillars: a duplicate key is refused");
			free(dup);
			write_text(path, good, len);
		}
		else check(false, "pillars: a duplicate key is refused");
	}
	free(bad);
	free(good);
	pchie_pillars_free(saved);
	pchie_pillars_free(live);
}

static int child_mode(const char *mode)
{
	if(strcmp(mode, "--hang") == 0)
	{
#ifdef _WIN32
		Sleep(60000);
#else
		sleep(60);
#endif
		return 0;
	}
	if(strcmp(mode, "--close-sleep") == 0)
	{
		fputs("closed", stdout);
		fflush(stdout);
#ifdef _WIN32
		fclose(stdout);
		Sleep(60000);
#else
		fclose(stdout);
		sleep(60);
#endif
		return 0;
	}
	if(strcmp(mode, "--spew") == 0)
	{
		char line[256];
		memset(line, 'x', sizeof line);
		for(int i = 0; i < 300000; ++i)
			fwrite(line, 1, sizeof line, stdout);
		return 0;
	}
	if(strcmp(mode, "--lines") == 0)
	{
		printf("hello engine\n");
		return 0;
	}
	return 2;
}

static void engine_tests(const char *exe)
{
	pchie_buf out;
	pchie_err err;
	set_env("PCHIE_GLIMMER_TIMEOUT_MS", "1500");
	{
		const char *argv[] = {exe, "--hang", NULL};
		pchie_buf_init(&out);
		pchie_err_clear(&err);
		const int rc = pchie_run_capture(argv, &out, &err);
		check(rc == -1 && strstr(err.msg, "deadline") != NULL, "engine: a hung one-shot engine ends at the deadline");
		pchie_buf_free(&out);
	}
	set_env("PCHIE_GLIMMER_TIMEOUT_MS", NULL);
	{
		const char *argv[] = {exe, "--lines", NULL};
		pchie_buf_init(&out);
		pchie_err_clear(&err);
		const int rc = pchie_run_capture(argv, &out, &err);
		const char *s = pchie_buf_cstr(&out);
		check(rc == 0 && s && strstr(s, "hello engine") != NULL, "engine: a normal one-shot run still captures its output");
		pchie_buf_free(&out);
	}
	{
		const char *argv[] = {exe, "--spew", NULL};
		pchie_buf_init(&out);
		pchie_err_clear(&err);
		const int rc = pchie_run_capture(argv, &out, &err);
		check(rc == -1 && strstr(err.msg, "limit") != NULL, "engine: the spew child is stopped at the output limit");
		pchie_buf_free(&out);
	}
	{
		const char *argv[] = {exe, "--close-sleep", NULL};
		pchie_buf_init(&out);
		pchie_err_clear(&err);
		set_env("PCHIE_GLIMMER_TIMEOUT_MS", "1500");
		const int rc = pchie_run_capture(argv, &out, &err);
		check(rc == -1 && strstr(err.msg, "deadline") != NULL,
			  "engine: a child that closes its output and keeps running ends at the deadline");
		pchie_buf_free(&out);
		set_env("PCHIE_GLIMMER_TIMEOUT_MS", NULL);
	}
}


/* Test output goes to a private temporary folder, not the working directory. */
static bool enter_scratch_dir(void)
{
	char dir[1024];
#ifdef _WIN32
	const char *base = getenv("TEMP");
	if(!base || !*base) base = ".";
	snprintf(dir, sizeof dir, "%s\\pchie-test-review-fixes-%lu", base, (unsigned long)GetCurrentProcessId());
	CreateDirectoryA(dir, NULL);
	return SetCurrentDirectoryA(dir) != 0;
#else
	const char *base = getenv("TMPDIR");
	if(!base || !*base) base = "/tmp";
	snprintf(dir, sizeof dir, "%s/pchie-test-review-fixes-%lu", base, (unsigned long)getpid());
	mkdir(dir, 0700);
	return chdir(dir) == 0;
#endif
}
static bool copy_file(const char *src, const char *dst)
{
	size_t n = 0;
	char *b = read_text(src, &n);
	if(!b) return false;
	const bool ok = write_text(dst, b, n);
	free(b);
	return ok;
}

static void pillar_crash_tests(const char *dir)
{
	char live[2048], prev[2048], man[2048];
	pchie_err err;
	pchie_err_clear(&err);
#ifdef _WIN32
	CreateDirectoryA(dir, NULL);
#else
	mkdir(dir, 0700);
#endif
	pchie_pillars *a = pchie_pillars_new();
	check(a && pchie_pillars_amend(a, PCHIE_PILLAR_PERSONALITY, "name", "generation-one", &err) &&
			  pchie_pillars_save(a, dir, &err),
		  "pillars: generation one is saved");
	check(pchie_pillars_amend(a, PCHIE_PILLAR_PERSONALITY, "name", "generation-two", &err) && pchie_pillars_save(a, dir, &err),
		  "pillars: generation two is saved");
	/* A crash after the next save retained generation two and replaced one pillar,
	 * but before the manifest named the new generation. */
	snprintf(prev, sizeof prev, "%s/pillars-prev", dir);
#ifdef _WIN32
	CreateDirectoryA(prev, NULL);
#else
	mkdir(prev, 0700);
#endif
	const char *names[] = {"personality.pchie", "preferences.pchie", "memory.pchie", "mood.pchie", "emotion.pchie"};
	for(int i = 0; i < 5; ++i)
	{
		char src[4096], dst[4096];
		snprintf(src, sizeof src, "%s/%s", dir, names[i]);
		snprintf(dst, sizeof dst, "%s/%s", prev, names[i]);
		FILE *probe = fopen(src, "rb");
		if(probe)
		{
			fclose(probe);
			copy_file(src, dst);
		}
	}
	snprintf(live, sizeof live, "%s/personality.pchie", dir);
	snprintf(prev, sizeof prev, "%s/pillars-prev/personality.pchie", dir);
	/* Put generation one into the live personality, leaving the other files at generation two. */
	pchie_pillars *one = pchie_pillars_new();
	char other[2048];
	snprintf(other, sizeof other, "%s-one", dir);
#ifdef _WIN32
	CreateDirectoryA(other, NULL);
#else
	mkdir(other, 0700);
#endif
	pchie_pillars_amend(one, PCHIE_PILLAR_PERSONALITY, "name", "generation-one", &err);
	pchie_pillars_save(one, other, &err);
	char onesrc[4096];
	snprintf(onesrc, sizeof onesrc, "%s/personality.pchie", other);
	copy_file(onesrc, live);
	pchie_pillars *loaded = pchie_pillars_new();
	pchie_err_clear(&err);
	const bool ok = pchie_pillars_load(loaded, dir, &err);
	const char *v = NULL;
	check(ok && pchie_pillars_get(loaded, PCHIE_PILLAR_PERSONALITY, "name", &v, NULL) && v &&
			  strcmp(v, "generation-two") == 0,
		  "pillars: a crash between pillar files rolls back to the committed generation");
	snprintf(man, sizeof man, "%s/pillars.manifest", dir);
	check(fopen(man, "rb") != NULL, "pillars: the committed manifest is still present after rollback");
	pchie_pillars_free(a);
	pchie_pillars_free(one);
	pchie_pillars_free(loaded);
}

int main(int argc, char **argv)
{
	if(argc == 2 && strncmp(argv[1], "--", 2) == 0) return child_mode(argv[1]);
	check(enter_scratch_dir(), "test output goes to a private temporary folder");
	chain_tests();
	{
		pchie_hash_chain c, loaded;
		uint8_t head[32] = {0};
		pchie_chain_init_sha256(&c);
		pchie_chain_restore_head(&c, head, 32, 4);
		check(pchie_chain_save_restored(&c, "restored.mark"), "restored mark is written beside the chain");
		pchie_chain_init_sha256(&loaded);
		pchie_chain_restore_head(&loaded, head, 32, 4);
		const char *rerr = NULL; pchie_chain_reset(&loaded, &rerr);
		/* Reload by restoring the saved head marks it restored already; clear and reload the mark
		 * the way a reader that only copies head and length would. */
		pchie_chain_restore_head(&loaded, head, 32, 4);
		loaded.restored = false;
		check(pchie_chain_load_restored(&loaded, "restored.mark") && pchie_chain_restored(&loaded),
			  "the restored mark survives a reload of the same head and length");
		pchie_chain_destroy(&c);
		pchie_chain_destroy(&loaded);
	}
	pillar_tests("review-fixes-pillars");
	pillar_crash_tests("review-fixes-crash");
	engine_tests(argv[0]);
	printf("[REVIEW-FIXES] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
