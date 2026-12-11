/* Emotion probe derivation tests (pet_emotion_probe): the pure function behind
 * docs/EMOTION-FROM-OUTPUT-PROPOSAL.md section 3, with Gizmo's modifications
 * (Dec 9, 2026). Checked:
 *   - a healthy read is determined, and the three measurements are what their
 *     definitions say: relative affinity on the relative scale, absolute
 *     probability exp(lp), coverage the mass on the distinct candidate tokens;
 *   - the case the modification exists for: a read where EVERY category carries
 *     almost no probability comes back UNDETERMINED with no 255 anywhere, while
 *     the thin evidence itself is still reported;
 *   - coverage counts a shared (colliding) token once, and the strongest
 *     candidate has its own evidence floor;
 *   - input that is not a log-probability read (above 0, NaN) is refused, and a
 *     read with no candidate present is undetermined, not an error.
 * Co-implementation: JD and Elfie. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/pet_emotion_probe.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[EMOTION-PROBE] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static bool near(double a, double b) {
    double d = a - b;
    if (d < 0) d = -d;
    return d < 1e-9;
}
static void fill(double lp[PCHIE_EMOTION_COUNT], uint32_t tok[PCHIE_EMOTION_COUNT], double p0) {
    for (size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c) {
        lp[c] = log(p0);
        tok[c] = 1000 + (uint32_t)c;
    }
}

int main(void) {
    double lp[PCHIE_EMOTION_COUNT];
    uint32_t tok[PCHIE_EMOTION_COUNT];
    pchie_pet_emotion_probe_result r;

    /* ---- a healthy read: the three measurements, separately ---- */
    fill(lp, tok, 0.001);
    lp[0] = log(0.5);
    lp[1] = log(0.2);
    check(pchie_pet_emotion_probe(lp, tok, &r), "a healthy read derives");
    check(r.determined && r.top == 0, "the healthy read is determined, strongest first");
    check(near(r.coverage, 0.5 + 0.2 + 32 * 0.001), "coverage is the mass on the distinct candidates");
    check(near(r.absolute_probability[0], 0.5) && near(r.absolute_probability[1], 0.2) &&
              near(r.absolute_probability[2], 0.001),
          "absolute probability is exp(lp), per category");
    check(r.absolute_byte[0] == 128 && r.absolute_byte[1] == 51, "the absolute byte is round(255 * p)");
    check(r.relative_affinity[0] == 255 && r.relative_affinity[1] == 102 && r.relative_affinity[2] == 1,
          "relative affinity is the relative scale: strongest 255, 0.4 of it 102, 1/500 of it 1");

    /* ---- Gizmo's case: almost no probability anywhere ---- */
    fill(lp, tok, 1e-6);
    check(pchie_pet_emotion_probe(lp, tok, &r), "the thin read still derives");
    bool any_affinity = false;
    for (size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c) any_affinity = any_affinity || r.relative_affinity[c] != 0;
    check(!r.determined && !any_affinity, "all categories near zero: UNDETERMINED, and no 255 anywhere");
    check(near(r.absolute_probability[0], 1e-6) && near(r.coverage, 34e-6),
          "the thin evidence is still reported, as evidence");

    /* ---- coverage counts a colliding token once ---- */
    for (size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c) {
        lp[c] = -INFINITY;
        tok[c] = 1000 + (uint32_t)c;
    }
    tok[0] = tok[1] = 42; /* two categories, one first token (proposal 4.1) */
    lp[0] = lp[1] = log(0.04);
    check(pchie_pet_emotion_probe(lp, tok, &r) && near(r.coverage, 0.04) && !r.determined,
          "a shared token's mass counts once: coverage 0.04, under the floor, undetermined");

    /* ---- the strongest candidate has its own floor ---- */
    fill(lp, tok, 0.002);
    lp[0] = log(0.009);
    check(pchie_pet_emotion_probe(lp, tok, &r) && r.coverage >= PCHIE_PET_EMOTION_PROBE_MIN_COVERAGE && !r.determined,
          "coverage is ample but the strongest candidate is 0.009: undetermined");

    /* ---- refusal and absence ---- */
    fill(lp, tok, 0.01);
    lp[3] = 0.25; /* not a log-probability */
    check(!pchie_pet_emotion_probe(lp, tok, &r), "a log-probability above 0 is refused");
    lp[3] = NAN;
    check(!pchie_pet_emotion_probe(lp, tok, &r), "a NaN log-probability is refused");
    for (size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c) lp[c] = -INFINITY;
    check(pchie_pet_emotion_probe(lp, tok, &r) && !r.determined && r.top == -1 && r.coverage == 0.0,
          "no candidate present: undetermined, top -1, coverage 0");

    printf("[EMOTION-PROBE] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
