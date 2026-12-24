/* Port of pchie_strict_standin_gate_test.cpp (StrictStandInGate: a TEST STAND-IN, not the PCH gate). */
#include "pchie_c/gate.h"
#include <stdio.h>
static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[STRICT] %-72s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}
#define PASS(g, ...)                                                                                                   \
	pchie_reject_gate_pass((g), (const int32_t[]){__VA_ARGS__},                                                        \
						   sizeof((const int32_t[]){__VA_ARGS__}) / sizeof(int32_t))
static void test_pass_shape_and_membership(void)
{
	pchie_reject_gate g;
	pchie_reject_gate_init_default(&g);
	check(pchie_accept_all_pass(NULL, 0) == true, "AcceptAllGate::Pass({}) == true (control)");
	check(pchie_reject_gate_pass(&g, NULL, 0) == true, "StrictStandInGate::Pass({}) == true (empty path / root)");
	for(int i = 0; i < PCHIE_DEFAULT_REJECT_COUNT; ++i)
	{
		const int32_t id = pchie_default_strict_standin_reject_ids[i];
		char buf[96];
		snprintf(buf, sizeof buf, "Pass({%d}) == false (reject-set member)", id);
		check(pchie_reject_gate_pass(&g, &id, 1) == false, buf);
	}
	check(PASS(&g, 1003) == true, "Pass({1003}) == true (not in reject set)");
	check(PASS(&g, 63937) == false, "Pass({63937}) == false (Data control)");
	check(PASS(&g, 1003, 63937, 496) == false, "Pass(path) false if any token is rejected");
	check(PASS(&g, 1003, 496, 2364) == true, "Pass(path) true if no token is rejected");
	pchie_reject_gate_free(&g);
}
static void test_reject_count_deterministic(void)
{
	pchie_reject_gate g, g2;
	pchie_reject_gate_init_default(&g);
	check(pchie_reject_gate_count(&g) == 0, "RejectCount starts at 0");
	(void)PASS(&g, 1003);
	check(pchie_reject_gate_count(&g) == 0, "RejectCount unchanged on Pass==true");
	(void)PASS(&g, 63937);
	check(pchie_reject_gate_count(&g) == 1, "RejectCount == 1 after first reject");
	check(pchie_reject_gate_last_token(&g) == 63937, "LastRejectToken records first offending id");
	(void)PASS(&g, 818, 1003);
	check(pchie_reject_gate_count(&g) == 2, "RejectCount increments on each Pass==false");
	check(pchie_reject_gate_last_token(&g) == 818, "LastRejectToken is first hit in path order");
	pchie_reject_gate_init_default(&g2);
	(void)PASS(&g2, 1003);
	(void)PASS(&g2, 63937);
	(void)PASS(&g2, 818, 1003);
	check(pchie_reject_gate_count(&g2) == pchie_reject_gate_count(&g),
		  "RejectCount deterministic across identical Pass sequences");
	pchie_reject_gate_free(&g);
	pchie_reject_gate_free(&g2);
}
static void test_reject_set_hash(void)
{
	pchie_reject_gate a, b, c, d;
	pchie_reject_gate_init_default(&a);
	pchie_reject_gate_init_default(&b);
	const int32_t cs[] = {0, 2, 3}, ds[] = {3, 2, 0, 0, -1};
	pchie_reject_gate_init(&c, cs, 3);
	pchie_reject_gate_init(&d, ds, 5);
	check(a.reject_set_hash != 0, "RejectSetHash is nonzero for a nonempty set");
	check(a.reject_set_hash == b.reject_set_hash, "RejectSetHash equal for identical sets");
	check(a.reject_set_hash != c.reject_set_hash, "RejectSetHash changes when the set changes");
	check(c.reject_set_hash == d.reject_set_hash, "RejectSetHash ignores order, dupes, negatives");
	const uint64_t h0 = a.reject_set_hash;
	(void)PASS(&a, 63937);
	(void)PASS(&a, 818);
	check(pchie_reject_gate_count(&a) >= 2, "precondition: RejectCount advanced");
	check(a.reject_set_hash == h0, "reject_count does not feed RejectSetHash / run-hash inputs");
	pchie_reject_gate_free(&a);
	pchie_reject_gate_free(&b);
	pchie_reject_gate_free(&c);
	pchie_reject_gate_free(&d);
}
static void test_empty_bypass_negative_control(void)
{
	pchie_reject_gate bypass, strict;
	pchie_reject_gate_init(&bypass, NULL, 0);
	pchie_reject_gate_init_default(&strict);
	check(pchie_reject_gate_is_bypass(&bypass) == true, "empty reject set IsBypass()==true (strict-stand-in-bypass)");
	check(pchie_reject_gate_is_bypass(&strict) == false, "nonempty reject set IsBypass()==false");
	const bool run_ok = !pchie_reject_gate_is_bypass(&bypass);
	check(run_ok == false, "bypassed (empty) reject set fails the run (negative control)");
	pchie_reject_gate_free(&bypass);
	pchie_reject_gate_free(&strict);
}
static void test_default_set_contents(void)
{
	pchie_reject_gate g;
	pchie_reject_gate_init_default(&g);
	bool all = true;
	const int32_t want[] = {0, 2, 3, 4, 46, 48, 50, 100, 105, 818, 63411, 63937};
	for(int i = 0; i < 12; ++i)
		all = all && pchie_reject_gate_has(&g, want[i]);
	check(all && g.n_reject == 12, "DefaultStrictStandInRejectIds has A+B (12 ids)");
	check(!pchie_reject_gate_has(&g, 1) && !pchie_reject_gate_has(&g, 106),
		  "eos=1 and <turn|>=106 excluded from reject set");
	pchie_reject_gate_free(&g);
}
int main(void)
{
	test_default_set_contents();
	test_pass_shape_and_membership();
	test_reject_count_deterministic();
	test_reject_set_hash();
	test_empty_bypass_negative_control();
	printf("[PCHIE GATE] strict stand-in: %s (%d failed)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
