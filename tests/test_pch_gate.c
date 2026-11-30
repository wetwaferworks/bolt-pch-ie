/* Port of pchie_pch_gate_test.cpp (PchGate, reference reject set = StrictStandInGate's). */
#include "pchie_c/gate.h"
#include "pchie_c/search.h"
#include <stdio.h>
static int g_fail = 0;
static void check(bool ok, const char *what) { printf("[PCH-GATE] %-72s %s\n", what, ok ? "PASS" : "FAIL"); if (!ok) ++g_fail; fflush(stdout); }
#define PROP(...) pchie_proposal_from((const int32_t[]){__VA_ARGS__}, sizeof((const int32_t[]){__VA_ARGS__}) / sizeof(int32_t))
#define kRef pchie_default_strict_standin_reject_ids
static void test_default_uses_reference_reject_set(void) {
    pchie_reject_gate g; pchie_reject_gate_init_default(&g);
    check(pchie_reject_gate_is_bypass(&g) == false, "default PchGate IsBypass()==false");
    bool all = g.n_reject == PCHIE_DEFAULT_REJECT_COUNT;
    for (int i = 0; i < PCHIE_DEFAULT_REJECT_COUNT; ++i) all = all && pchie_reject_gate_has(&g, kRef[i]);
    check(all, "default PchGate reject set equals DefaultStrictStandInRejectIds (12 ids)");
    check(!pchie_reject_gate_has(&g, 1) && !pchie_reject_gate_has(&g, 106), "eos=1 and <turn|>=106 stay excluded from PchGate reject set");
    pchie_reject_gate_free(&g);
}
static void test_pass_shape_and_membership(void) {
    pchie_reject_gate g; pchie_reject_gate_init_default(&g);
    check(pchie_accept_all_pass(NULL, 0) == true, "AcceptAllGate::Pass({}) == true (control)");
    check(pchie_pch_gate_pass(&g, pchie_proposal_from(NULL, 0)) == true, "PchGate::Pass({}) == true (empty path / root)");
    for (int i = 0; i < PCHIE_DEFAULT_REJECT_COUNT; ++i) {
        char buf[96]; snprintf(buf, sizeof buf, "PchGate::Pass({%d}) == false (reference reject-set member)", (int)kRef[i]);
        check(pchie_pch_gate_pass(&g, pchie_proposal_from(&kRef[i], 1)) == false, buf);
    }
    check(pchie_pch_gate_pass(&g, PROP(1003)) == true, "Pass({1003}) == true (not in reject set)");
    check(pchie_pch_gate_pass(&g, PROP(63937)) == false, "Pass({63937}) == false (Data control)");
    check(pchie_pch_gate_pass(&g, PROP(1003, 63937, 496)) == false, "Pass(path) false if any token is rejected");
    check(pchie_pch_gate_pass(&g, PROP(1003, 496, 2364)) == true, "Pass(path) true if no token is rejected");
    pchie_reject_gate_free(&g);
}
static void test_reject_count_deterministic(void) {
    pchie_reject_gate g, g2; pchie_reject_gate_init_default(&g);
    check(pchie_reject_gate_count(&g) == 0, "RejectCount starts at 0");
    (void)pchie_pch_gate_pass(&g, PROP(1003));
    check(pchie_reject_gate_count(&g) == 0, "RejectCount unchanged on Pass==true");
    (void)pchie_pch_gate_pass(&g, PROP(63937));
    check(pchie_reject_gate_count(&g) == 1, "RejectCount == 1 after first reject");
    check(pchie_reject_gate_last_token(&g) == 63937, "LastRejectToken records first offending id");
    (void)pchie_pch_gate_pass(&g, PROP(818, 1003));
    check(pchie_reject_gate_count(&g) == 2, "RejectCount increments on each Pass==false");
    check(pchie_reject_gate_last_token(&g) == 818, "LastRejectToken is first hit in path order");
    pchie_reject_gate_init_default(&g2);
    (void)pchie_pch_gate_pass(&g2, PROP(1003)); (void)pchie_pch_gate_pass(&g2, PROP(63937)); (void)pchie_pch_gate_pass(&g2, PROP(818, 1003));
    check(pchie_reject_gate_count(&g2) == pchie_reject_gate_count(&g), "RejectCount deterministic across identical Pass sequences");
    pchie_reject_gate_free(&g); pchie_reject_gate_free(&g2);
}
static void test_reject_set_hash_matches_standin_reference(void) {
    pchie_reject_gate a, b, ref, c, d;
    const int32_t cs[] = {0, 2, 3}, ds[] = {3, 2, 0, 0, -1};
    pchie_reject_gate_init_default(&a); pchie_reject_gate_init_default(&b);
    pchie_reject_gate_init(&ref, kRef, PCHIE_DEFAULT_REJECT_COUNT); pchie_reject_gate_init(&c, cs, 3); pchie_reject_gate_init(&d, ds, 5);
    check(a.reject_set_hash != 0, "RejectSetHash is nonzero for the reference set");
    check(a.reject_set_hash == b.reject_set_hash, "RejectSetHash equal for identical default sets");
    check(a.reject_set_hash == ref.reject_set_hash, "PchGate RejectSetHash matches StrictStandInGate on the reference set");
    check(a.reject_set_hash != c.reject_set_hash, "RejectSetHash changes when the set changes");
    check(c.reject_set_hash == d.reject_set_hash, "RejectSetHash ignores order, dupes, negatives");
    const uint64_t h0 = a.reject_set_hash;
    (void)pchie_pch_gate_pass(&a, PROP(63937)); (void)pchie_pch_gate_pass(&a, PROP(818));
    check(pchie_reject_gate_count(&a) >= 2, "precondition: RejectCount advanced");
    check(a.reject_set_hash == h0, "reject_count does not feed RejectSetHash");
    pchie_reject_gate_free(&a); pchie_reject_gate_free(&b); pchie_reject_gate_free(&ref); pchie_reject_gate_free(&c); pchie_reject_gate_free(&d);
}
static void test_empty_bypass_negative_control(void) {
    pchie_reject_gate bypass, strict; pchie_reject_gate_init(&bypass, NULL, 0); pchie_reject_gate_init_default(&strict);
    check(pchie_reject_gate_is_bypass(&bypass) == true, "empty reject set IsBypass()==true");
    check(pchie_reject_gate_is_bypass(&strict) == false, "default (reference) set IsBypass()==false");
    const bool run_ok = !pchie_reject_gate_is_bypass(&bypass);
    check(run_ok == false, "bypassed (empty) reject set fails the run (negative control)");
    pchie_reject_gate_free(&bypass); pchie_reject_gate_free(&strict);
}
static void test_gate_multiplies_leaf_value(void) {
    pchie_reject_gate g; pchie_reject_gate_init_default(&g);
    pchie_leaf_context ctx = pchie_leaf_context_default();
    ctx.depth = 1; ctx.sum_log_prob = -0.5; ctx.entropy = 0.0;
    ctx.gate_pass = pchie_pch_gate_pass(&g, PROP(1003));
    check(pchie_leaf_eval(0.7, 0.0, &ctx) > 0.0, "EvalLeaf > 0 when PchGate passes a clean path");
    ctx.gate_pass = pchie_pch_gate_pass(&g, PROP(63937));
    check(pchie_leaf_eval(0.7, 0.0, &ctx) == 0.0, "EvalLeaf == 0 when PchGate rejects (G = 0)");
    pchie_reject_gate_free(&g);
}
int main(void) {
    printf("[PCH] PchGate failing tests (reference reject set = StrictStandInGate)\n");
    test_default_uses_reference_reject_set();
    test_pass_shape_and_membership();
    test_reject_count_deterministic();
    test_reject_set_hash_matches_standin_reference();
    test_empty_bypass_negative_control();
    test_gate_multiplies_leaf_value();
    printf("[PCH] PchGate %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
