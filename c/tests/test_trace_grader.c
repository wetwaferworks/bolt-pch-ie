/* Bolt PCHIE (C port) - Trace sim grader, the specified component rules only. Port of
 * tests/pchie_trace_grader_test.cpp (7227c05), same output. Labeled unit fixtures; never a golden. */
#include "pchie_c/trace.h"
#include <stdio.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[TRACE-GRADER] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}

static void test_dividor_math(void) {
    int a = 0, b = 0, c = 0, d = 0, e = 0, f = 0, g = 0, h = 0;
    check(pchie_dividor_evaluate(0, &a) && a == 0, "Dividor: 0 -> 0");
    check(pchie_dividor_evaluate(1, &b) && b == 0, "Dividor: 1 halves rounding down to 0");
    check(pchie_dividor_evaluate(2, &c) && c == 1, "Dividor: 2 -> 1");
    check(pchie_dividor_evaluate(3, &d) && d == 1, "Dividor: 3 halves rounding down to 1");
    check(pchie_dividor_evaluate(5, &e) && e == 2, "Dividor: 5 halves rounding down to 2");
    check(pchie_dividor_evaluate(64, &f) && f == 32, "Dividor: 64 -> 32");
    check(pchie_dividor_evaluate(0, &g) && pchie_dividor_evaluate(0, &h) && g == h, "Dividor: deterministic (compiler-keyword stable)");
}

static void test_multiplexor_rules(void) {
    check(pchie_mux_control_powered(0) == false, "Multiplexor: control 0 is not powered");
    check(pchie_mux_control_powered(1) == true, "Multiplexor: control > 0 is powered");
    check(pchie_mux_control_powered(64) == true, "Multiplexor: control 64 is powered");
    int p = 0, q = 0, r = 0, s2 = 0, t1 = 0, t2 = 0;
    check(pchie_mux_evaluate(7, 11, 0, &p) && p == 7, "Multiplexor: unpowered east selects south (in1)");
    check(pchie_mux_evaluate(7, 11, 1, &q) && q == 11, "Multiplexor: powered east selects west (in2)");
    check(pchie_mux_evaluate(0, 64, 0, &r) && r == 0, "Multiplexor: unpowered, in1=0");
    check(pchie_mux_evaluate(0, 64, 5, &s2) && s2 == 64, "Multiplexor: powered, in2=64");
    check(pchie_mux_evaluate(3, 9, 1, &t1) && pchie_mux_evaluate(3, 9, 1, &t2) && t1 == t2,
          "Multiplexor: deterministic (compiler-keyword stable)");
}

static void test_grader_fixtures_and_negative(void) {
    pchie_trace_probe div_ok = pchie_trace_probe_init();
    div_ok.component = "dividor";
    div_ok.south = 5;
    div_ok.expected_north = 2;
    const pchie_trace_grade a = pchie_trace_grade_probe(&div_ok);
    check(a.pass && a.observed == 2 && a.expected == 2, "grader: Dividor fixture 5 -> 2 PASSES");
    pchie_trace_probe div_wrong = pchie_trace_probe_init();
    div_wrong.component = "dividor";
    div_wrong.south = 5;
    div_wrong.expected_north = 3;
    const pchie_trace_grade b = pchie_trace_grade_probe(&div_wrong);
    check(!b.pass && b.observed == 2 && b.expected == 3, "grader: deliberately wrong Dividor expected is FAIL (negative control)");
    pchie_trace_probe mux_ok = pchie_trace_probe_init();
    mux_ok.component = "multiplexor";
    mux_ok.south = 7;
    mux_ok.west = 11;
    mux_ok.east = 1;
    mux_ok.expected_north = 11;
    const pchie_trace_grade c = pchie_trace_grade_probe(&mux_ok);
    check(c.pass && c.observed == 11, "grader: Multiplexor powered fixture selects in2 and PASSES");
    pchie_trace_probe mux_wrong_build = mux_ok;
    mux_wrong_build.component = "dividor";
    const pchie_trace_grade d = pchie_trace_grade_probe(&mux_wrong_build);
    check(!d.pass && d.observed == 3, "grader: wrong component (Dividor used as a mux) is FAIL (negative control)");
    const pchie_trace_grade a2 = pchie_trace_grade_probe(&div_ok);
    check(a.pass == a2.pass && a.observed == a2.observed, "grader: fixture verdicts are deterministic");
}

int main(void) {
    printf("[TRACE-GRADER] Trace sim grader (specified Multiplexor/Dividor rules; unit fixtures only)\n");
    test_dividor_math();
    test_multiplexor_rules();
    test_grader_fixtures_and_negative();
    printf("[TRACE-GRADER] Trace grader %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
