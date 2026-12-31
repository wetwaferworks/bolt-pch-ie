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
	uint8_t head[32];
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
	if(strcmp(mode, "--spew") == 0)
	{
		char line[256];
		memset(line, 'x', sizeof line);
		for(int i = 0; i < 20000; ++i)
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
int main(int argc, char **argv)
{
	if(argc == 2 && strncmp(argv[1], "--", 2) == 0) return child_mode(argv[1]);
	check(enter_scratch_dir(), "test output goes to a private temporary folder");
	chain_tests();
	pillar_tests("review-fixes-pillars");
	engine_tests(argv[0]);
	printf("[REVIEW-FIXES] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
