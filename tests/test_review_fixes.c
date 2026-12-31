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
#include "pchie_c/pch_stack.h"
#include "pchie_c/htn.h"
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


static bool plan_has(const pchie_htn_plan *p, uint32_t id)
{
	for(size_t i = 0; i < p->n; ++i)
		if(p->v[i] && p->v[i]->id == id) return true;
	return false;
}

/* Fallback plans beyond the no-goal case: an unknown goal, and a goal whose
 * methods cannot apply in the start state. One action is named only by a method
 * whose precondition fails, so the fallback should leave that action out. */
static void fallback_tests(void)
{
	pchie_htn_domain d;
	pchie_htn_domain_init(&d);
	const pchie_htn_task_desc goal = {1, "Goal", false, NULL, 0, NULL, 0};
	const pchie_htn_task_desc open = {2, "Open", true, NULL, 0, NULL, 0};
	const pchie_htn_task_desc locked = {3, "Locked", true, NULL, 0, NULL, 0};
	const pchie_htn_task_desc side = {4, "Side", false, NULL, 0, NULL, 0};
	const uint32_t goal_body[] = {2};
	const uint32_t side_body[] = {2};
	const uint32_t locked_body[] = {3};
	const uint32_t need_ready[] = {10};
	const uint32_t need_key[] = {11};
	pchie_htn_method_desc mg = {0}, ms = {0}, ml = {0};
	mg.id = 1;
	mg.name = "GoalOpen";
	mg.head_task_id = 1;
	mg.subtasks = goal_body;
	mg.n_subtasks = 1;
	mg.require = need_ready;
	mg.n_require = 1;
	ms.id = 2;
	ms.name = "SideOpen";
	ms.head_task_id = 4;
	ms.subtasks = side_body;
	ms.n_subtasks = 1;
	ml.id = 3;
	ml.name = "GoalLocked";
	ml.head_task_id = 1;
	ml.subtasks = locked_body;
	ml.n_subtasks = 1;
	ml.require = need_key;
	ml.n_require = 1;
	check(pchie_htn_add_task(&d, &goal) && pchie_htn_add_task(&d, &open) && pchie_htn_add_task(&d, &locked) &&
			  pchie_htn_add_task(&d, &side) && pchie_htn_add_method(&d, &mg) && pchie_htn_add_method(&d, &ms) &&
			  pchie_htn_add_method(&d, &ml),
		  "fallback: the test domain is registered");
	float lg[10] = {0};
	lg[7] = 3.0f;
	const int32_t prompt[1] = {11};

	pchie_pch_stack su;
	pchie_pch_stack_init(&su, NULL);
	pchie_pch_set_goal(&su, 99);
	pchie_pch_result ru;
	pchie_pch_result_init(&ru);
	const bool oku = pchie_pch_run_unit_fixture(&su, &d, "", lg, 10, prompt, 1, NULL, &ru);
	check(oku && ru.ok && ru.fallback && ru.plan.n > 0 && ru.plan.n <= PCHIE_PCH_FALLBACK_STEPS,
		  "fallback: an unknown goal still yields a plan flagged as a fallback");

	pchie_pch_stack ss;
	pchie_pch_stack_init(&ss, NULL);
	pchie_pch_set_goal(&ss, 1);
	pchie_htn_state st;
	pchie_htn_state_init(&st, NULL, 0);
	check(pchie_pch_set_plan_state(&ss, &st), "fallback: an empty start state is set");
	pchie_pch_result rs;
	pchie_pch_result_init(&rs);
	const bool oks = pchie_pch_run_unit_fixture(&ss, &d, "", lg, 10, prompt, 1, NULL, &rs);
	check(oks && rs.ok && rs.fallback, "fallback: a goal with no applicable method yields a plan flagged as a fallback");

	/* The no-goal case and a normal plan, kept out of test_pch_stack so its golden output stays identical. */
	{
		pchie_htn_domain u;
		pchie_htn_domain_init(&u);
		const pchie_htn_task_desc g = {1, "Goal", false, NULL, 0, NULL, 0}, a = {2, "Utter", true, NULL, 0, NULL, 0};
		const uint32_t body[1] = {2};
		pchie_htn_method_desc mu = {0};
		mu.id = 1;
		mu.name = "DoUtter";
		mu.head_task_id = 1;
		mu.subtasks = body;
		mu.n_subtasks = 1;
		check(pchie_htn_add_task(&u, &g) && pchie_htn_add_task(&u, &a) && pchie_htn_add_method(&u, &mu),
			  "fallback: the unit domain is registered");
		pchie_pch_stack sp, sn;
		pchie_pch_stack_init(&sp, NULL);
		pchie_pch_stack_init(&sn, NULL);
		pchie_pch_set_goal(&sp, 1);
		pchie_pch_result rp, rn;
		pchie_pch_result_init(&rp);
		pchie_pch_result_init(&rn);
		check(pchie_pch_run_unit_fixture(&sp, &u, "", lg, 10, prompt, 1, NULL, &rp) && rp.ok && !rp.fallback,
			  "fallback: a plan from the primary planner is not flagged as a fallback");
		check(pchie_pch_run_unit_fixture(&sn, &u, "", lg, 10, prompt, 1, NULL, &rn) && rn.ok && rn.fallback && rn.plan.n > 0,
			  "fallback: the no-goal plan is flagged as a fallback");
		pchie_pch_result_free(&rp);
		pchie_pch_result_free(&rn);
		pchie_pch_stack_free(&sp);
		pchie_pch_stack_free(&sn);
		pchie_htn_domain_free(&u);
	}
	check(plan_has(&rs.plan, 2) && !plan_has(&rs.plan, 3),
		  "fallback: the fallback keeps the action that can run and leaves out the one that cannot");

	pchie_htn_state_free(&st);
	pchie_pch_result_free(&ru);
	pchie_pch_result_free(&rs);
	pchie_pch_stack_free(&su);
	pchie_pch_stack_free(&ss);
	pchie_htn_domain_free(&d);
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
	fallback_tests();
	engine_tests(argv[0]);
	printf("[REVIEW-FIXES] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
