/* Crew ERR fixture (B-001, B-002, B-003): every fixed err-taking function is
 * called with err = NULL on a failing input path. Before the fixes each call
 * writes through the NULL err pointer and crashes (ASan / SEGV); after the
 * fixes each call must return false (or true, for the ncm_bind success case)
 * without crashing. Usage: test_fix_err_null [case] ... with no argument all
 * cases run in order; with an argument only that case runs, so a crashing
 * case can be isolated in its own process. Exit 0 means every run case
 * returned the expected value. */
#include "pchie_c/harness.h"
#include "pchie_c/mirror_sim.h"
#include "pchie_c/pch_stack.h"
#include "pchie_c/research.h"
#include "pchie_c/retry.h"
#include "pchie_c/rl.h"
#include "pchie_c/rl_layers.h"
#include "pchie_c/stageb.h"
#include "pchie_c/stream_auth.h"
#include "pchie_c/trace.h"

#include <stdio.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[FIX-ERR] %-60s %s\n", what, ok ? "PASS" : "FAIL");
	fflush(stdout);
	if(!ok) ++g_fail;
}

static void small_domain(pchie_htn_domain *d)
{
	pchie_htn_domain_init(d);
	const pchie_htn_task_desc g = {1, "Greet", false, NULL, 0, NULL, 0};
	const pchie_htn_task_desc s = {2, "Say", true, NULL, 0, NULL, 0};
	(void)pchie_htn_add_task(d, &g);
	(void)pchie_htn_add_task(d, &s);
}

static bool case_ncm_bind_fail(void)
{
	pchie_htn_domain d = {0};
	small_domain(&d);
	pchie_ncm_binder b = {0};
	pchie_ncm_binder_init(&b);
	pchie_ncm_concept c = {0};
	const int32_t tok[1] = {7};
	(void)pchie_ncm_concept_make(&c, 7, "x", tok, 0, 1.0); /* n_tokens 0: span length failure */
	const bool ok = pchie_ncm_bind(&b, &d, &c, 1, NULL, 0, NULL);
	pchie_ncm_concept_free(&c);
	pchie_ncm_binder_free(&b);
	pchie_htn_domain_free(&d);
	return !ok;
}

static bool case_ncm_bind_ok(void)
{
	pchie_htn_domain d = {0};
	small_domain(&d);
	pchie_ncm_binder b = {0};
	pchie_ncm_binder_init(&b);
	pchie_ncm_concept c = {0};
	const int32_t tok[3] = {11, 22, 33};
	(void)pchie_ncm_concept_make(&c, 7, "hello", tok, 3, 1.5);
	const bool ok = pchie_ncm_bind(&b, &d, &c, 1, NULL, 0, NULL);
	pchie_ncm_concept_free(&c);
	pchie_ncm_binder_free(&b);
	pchie_htn_domain_free(&d);
	return ok;
}

static bool case_schedule_check(void)
{
	const pchie_tesla_schedule s = {0, 2};
	return !pchie_tesla_schedule_check(s, NULL);
}

static bool case_keychain_init(void)
{
	pchie_tesla_keychain c = {0};
	const uint8_t seed[4] = {1, 2, 3, 4};
	const pchie_tesla_schedule sch = {8, 2};
	return !pchie_tesla_keychain_init(&c, seed, sizeof seed, 4, sch, NULL);
}

static bool case_sender_init_short_seed(void) /* B-003 transitive: sender_init forwards err to keychain_init */
{
	pchie_tesla_sender s = {0};
	const uint8_t seed[4] = {1, 2, 3, 4};
	const pchie_tesla_schedule sch = {8, 2};
	return !pchie_tesla_sender_init(&s, seed, sizeof seed, 4, sch, NULL);
}

static bool case_sender_emit(void)
{
	pchie_tesla_sender s = {0};
	s.finished = true;
	pchie_tesla_step step = {0};
	return !pchie_tesla_sender_emit(&s, 0, NULL, 0, NULL, 0, &step, NULL);
}

static bool case_sender_finish(void)
{
	pchie_tesla_sender s = {0};
	s.finished = true;
	return !pchie_tesla_sender_finish(&s, NULL);
}

static bool case_queue_disclosure(void) /* B-003: reached through sender_finish's trailing disclosure loop */
{
	pchie_tesla_sender s = {0};
	s.next_step = 1;
	s.last_interval = 0;
	s.closed_through = 0; /* == last_interval, so finish goes straight to the trailing loop */
	s.sch.d = 2;
	s.chain.n = 0; /* disclosure index 0 is out of range for an empty chain */
	return !pchie_tesla_sender_finish(&s, NULL);
}

static bool case_joined_checkpoint(void)
{
	pchie_joined_stepback j = {0};
	pchie_mcts m = {0};
	return !pchie_joined_checkpoint(&j, 0, &m, NULL, NULL, NULL);
}

static bool case_joined_step_back(void)
{
	pchie_joined_stepback j = {0};
	pchie_mcts m = {0};
	pchie_g4_branch out = {0};
	pchie_hash_chain chain = {0};
	return !pchie_joined_step_back(&j, 0, &m, &out, &chain, NULL);
}

static bool case_ncm_span_propose(void)
{
	pchie_nemo_model m = {0};
	pchie_ncm_list out = {0};
	return !pchie_ncm_span_propose(&m, NULL, NULL, 0, 0, 1, 0, &out, NULL);
}

static bool case_side_log_append(void)
{
	pchie_side_log l = {0};
	pchie_side_log_init(&l, "/no-such-dir-fix-err/research.log");
	return !pchie_side_log_append(&l, "{\"x\":1", 6, NULL);
}

static bool case_mirror_preview(void) { return !pchie_mirror_preview_request(NULL); }

static bool case_frozen_dyn(void)
{
	pchie_frozen_dyn out = {0};
	pchie_frozen_dyn_init(&out);
	const char *text = "frozen_dynamics.v1|0";
	const bool ok = !pchie_frozen_dyn_from_canonical(text, strlen(text), "0000wrong-pin", &out, NULL);
	pchie_frozen_dyn_free(&out);
	return ok;
}

static bool case_may_step_back(void) { return !pchie_may_step_back(PCHIE_CHAIN_OFFICIAL, NULL); }

static bool case_tokenize_untrusted(void)
{
	const pchie_untrusted_request rq = {"abc", true, false};
	int32_t *v = NULL;
	size_t n = 0;
	return !pchie_rl_tokenize_untrusted(&rq, &v, &n, NULL);
}

static bool case_parse_label_json(void)
{
	pchie_label out = {0};
	const char *text = "{}";
	const bool ok = !pchie_parse_label_json(text, strlen(text), &out, NULL);
	pchie_label_free(&out);
	return ok;
}

static bool case_rh_prime(void) /* zeroed model: tokenizes to no ids, so the empty prompt path returns false */
{
	pchie_retry_harness h = {0};
	pchie_rh_init(&h);
	pchie_nemo_model m = {0};
	pchie_trace_l1_task t = {0};
	const bool ok = !pchie_rh_prime(&h, &m, &t, NULL);
	pchie_rh_free(&h, &m);
	return ok;
}

static bool case_rh_rank(void)
{
	pchie_retry_harness h = {0};
	pchie_rh_init(&h);
	pchie_nemo_model m = {0};
	pchie_retry_candidate out[2] = {0};
	size_t n_out = 0;
	const bool ok = !pchie_rh_rank(&h, &m, NULL, 0, out, &n_out, NULL);
	pchie_rh_free(&h, &m);
	return ok;
}

static bool case_sb_attempt_model(void)
{
	pchie_nemo_model m = {0};
	pchie_sb_grid g = {0};
	pchie_sb_grid_init(&g);
	pchie_sb_attempt out = {0};
	return !pchie_sb_attempt_model(&m, &g, 999, &out, NULL); /* bad door */
}

static bool case_trace_l1_run(void) /* zeroed model: no logits, so the no logits path returns false */
{
	pchie_nemo_model m = {0};
	pchie_trace_l1_task t = {0};
	pchie_trace_l1_result r = {0};
	return !pchie_trace_l1_run(&m, &t, &r, NULL);
}

static bool case_trace_key_write(void)
{
	return !pchie_trace_l1_key_write_readable("/no-such-dir-fix-err/key.txt", NULL);
}

typedef bool (*case_fn)(void);
typedef struct
{
	const char *name;
	case_fn fn;
} case_def;

static const case_def k_cases[] = {
	{"ncm_bind_fail", case_ncm_bind_fail},
	{"ncm_bind_ok", case_ncm_bind_ok},
	{"schedule_check", case_schedule_check},
	{"keychain_init", case_keychain_init},
	{"sender_init_short_seed", case_sender_init_short_seed},
	{"sender_emit", case_sender_emit},
	{"sender_finish", case_sender_finish},
	{"queue_disclosure", case_queue_disclosure},
	{"joined_checkpoint", case_joined_checkpoint},
	{"joined_step_back", case_joined_step_back},
	{"ncm_span_propose", case_ncm_span_propose},
	{"side_log_append", case_side_log_append},
	{"mirror_preview", case_mirror_preview},
	{"frozen_dyn", case_frozen_dyn},
	{"may_step_back", case_may_step_back},
	{"tokenize_untrusted", case_tokenize_untrusted},
	{"parse_label_json", case_parse_label_json},
	{"rh_prime", case_rh_prime},
	{"rh_rank", case_rh_rank},
	{"sb_attempt_model", case_sb_attempt_model},
	{"trace_l1_run", case_trace_l1_run},
	{"trace_key_write", case_trace_key_write},
};

int main(int argc, char **argv)
{
	const size_t n_cases = sizeof k_cases / sizeof k_cases[0];
	if(argc > 1)
	{
		for(size_t i = 0; i < n_cases; ++i)
			if(strcmp(argv[1], k_cases[i].name) == 0)
			{
				check(k_cases[i].fn(), k_cases[i].name);
				return g_fail ? 1 : 0;
			}
		fprintf(stderr, "unknown case %s\n", argv[1]);
		return 2;
	}
	for(size_t i = 0; i < n_cases; ++i)
		check(k_cases[i].fn(), k_cases[i].name);
	printf("[FIX-ERR] %s\n", g_fail ? "FAILURES PRESENT" : "ALL PASS");
	return g_fail ? 1 : 0;
}
