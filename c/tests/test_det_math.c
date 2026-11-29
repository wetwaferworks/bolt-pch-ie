/* Bolt PCHIE (C port) - port of tests/pchie_det_math_test.cpp: deterministic exp and rounding on NaN, inf and
 * out-of-range input. The C port has one rounding routine (pchie_round_half_even) where the C++ had two
 * (det_round_half_even, round_half_even_f32) that the original test proved identical; both names map to it.
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "pchie_c/g4_kernels.h"
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
void pchie_utf8_args(int *argc, char ***argv); /* pchie_c/common.h: UTF-8 arguments on Windows */

#define det_round_half_even pchie_round_half_even
#define round_half_even_f32 pchie_round_half_even
#define exp_deterministic pchie_exp_det
static int passes = 0, fails = 0;
static void check(bool ok, const char *name) {
    printf("[DETMATH] %-92s %s\n", name, ok ? "PASS" : "FAIL");
    if (ok) ++passes; else ++fails;
}
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float from_bits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static int32_t old_round(float x) {
    const float fl = floorf(x); const float diff = x - fl; int32_t r = (int32_t)fl;
    if (diff > 0.5f) r += 1; else if (diff == 0.5f && (r & 1)) r += 1; return r;
}

int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    printf("[DETMATH] deterministic exp and rounding on NaN, inf and out-of-range input\n");
    const float nan = NAN, inf = INFINITY;
    check(isnan(exp_deterministic(nan)), "exp_deterministic(NaN) is NaN (no cast of NaN to int)");
    check(exp_deterministic(-inf) == 0.0f, "exp_deterministic(-inf) is 0");
    check(exp_deterministic(inf) == exp_deterministic(88.0f), "exp_deterministic(+inf) saturates like 88");
    check(det_round_half_even(nan) == 0 && round_half_even_f32(nan) == 0, "rounding NaN gives 0 on both routines");
    check(det_round_half_even(3e9f) == INT32_MAX && round_half_even_f32(3e9f) == INT32_MAX, "rounding 3e9 saturates to INT32_MAX (it gave INT32_MIN before)");
    check(det_round_half_even(-3e9f) == INT32_MIN && round_half_even_f32(-3e9f) == INT32_MIN, "rounding -3e9 saturates to INT32_MIN");
    check(det_round_half_even(inf) == INT32_MAX && det_round_half_even(-inf) == INT32_MIN, "rounding +-inf saturates");
    check(det_round_half_even(-2147483648.0f) == INT32_MIN, "rounding -2^31 (exactly representable) is INT32_MIN");
    check(det_round_half_even(2.5f) == 2 && det_round_half_even(3.5f) == 4 && det_round_half_even(-2.5f) == -2, "half-even ties unchanged");
    uint64_t n_round = 0, n_exp = 0, bad_round = 0, bad_exp = 0, bad_pair = 0;
    for (uint64_t u = 0; u <= UINT64_C(0xFFFFFFFF); u += 4093) {
        const float x = from_bits((uint32_t)u);
        if (!isfinite(x)) continue;
        if (x > -2147483648.0f && x < 2147483648.0f) {
            ++n_round;
            const int32_t want = old_round(x);
            if (det_round_half_even(x) != want || round_half_even_f32(x) != want) ++bad_round;
        }
        if (det_round_half_even(x) != round_half_even_f32(x)) ++bad_pair;
        ++n_exp;
        const float e = exp_deterministic(x);
        if (isnan(e)) ++bad_exp;
    }
    char lab[200];
    snprintf(lab, sizeof lab, "rounding is bit-identical to before on %llu in-range values", (unsigned long long)n_round);
    check(bad_round == 0, lab);
    check(bad_pair == 0, "det_round_half_even and round_half_even_f32 agree on every finite value swept");
    snprintf(lab, sizeof lab, "exp_deterministic never returns NaN for %llu finite values", (unsigned long long)n_exp);
    check(bad_exp == 0, lab);
    check(bits(exp_deterministic(0.0f)) == bits(1.0f), "exp_deterministic(0) == 1 exactly");
    printf("[DETMATH] %d PASS / %d FAIL\n", passes, fails);
    return fails ? 1 : 0;
}
