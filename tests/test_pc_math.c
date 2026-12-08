/* pc_sin and pc_sqrtf (code review H3, Dec 7, 2026): the RoPE table and RMSNorm now take their
 * sin, cos, pow and square root from pc_math instead of the platform libm.
 *   - pc_sin is odd, exact at 0, within 2 ulp of the platform sin on a sweep of [-4096, 4096]
 *     (the RoPE range: positions times frequencies), and agrees with pc_cos (sin^2 + cos^2 ~ 1);
 *   - pc_sqrtf gives the same bits as the platform sqrtf on a sweep of float bit patterns
 *     (both are correctly rounded), so routing RMSNorm through it changes no output;
 *   - a fixed sweep of pc_sin hashes to a golden, so a change on any platform shows.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/pc_math.h"
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[PCMATH] %-80s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static int64_t ord(double d) {
    int64_t i;
    memcpy(&i, &d, 8);
    return i < 0 ? INT64_MIN - i : i;
}
static uint64_t ulps(double a, double b) {
    const int64_t x = ord(a), y = ord(b);
    return x > y ? (uint64_t)(x - y) : (uint64_t)(y - x);
}
int main(void) {
    check(pc_sin(0.0) == 0.0, "pc_sin(0) is 0");
    check(isnan(pc_sin(NAN)) && isnan(pc_sin(INFINITY)), "pc_sin of NaN or inf is NaN");
    uint64_t worst = 0, odd_bad = 0, pyth_bad = 0, sqrt_bad = 0;
    uint64_t h = 1469598103934665603ull;
    const int N = 1 << 20;
    for (int k = 0; k <= N; ++k) {
        const double x = ((double)k / (double)N - 0.5) * 8192.0;
        const double s = pc_sin(x), c = pc_cos(x);
        if (fabs(s) > 1e-300) {
            const uint64_t u = ulps(s, sin(x));
            if (u > worst) worst = u;
        }
        if (pc_sin(-x) != -s) ++odd_bad;
        if (fabs(s * s + c * c - 1.0) > 1e-15) ++pyth_bad;
        uint64_t b;
        memcpy(&b, &s, 8);
        for (int i = 0; i < 8; ++i) {
            h ^= (uint8_t)(b >> (8 * i));
            h *= 1099511628211ull;
        }
    }
    char lab[128];
    snprintf(lab, sizeof lab, "pc_sin is within 2 ulp of the platform sin on [-4096, 4096] (worst %llu)", (unsigned long long)worst);
    check(worst <= 2, lab);
    check(odd_bad == 0, "pc_sin(-x) == -pc_sin(x) exactly");
    check(pyth_bad == 0, "pc_sin^2 + pc_cos^2 is 1 within 1e-15");
    for (uint32_t u = 0; u < 0x7f800000u; u += 4099u) {
        float f;
        memcpy(&f, &u, 4);
        const float a = pc_sqrtf(f), b = sqrtf(f);
        if (memcmp(&a, &b, 4) != 0) ++sqrt_bad;
    }
    check(sqrt_bad == 0, "pc_sqrtf gives the platform sqrtf's bits on a sweep of every float magnitude");
    printf("[PCMATH] pc_sin sweep hash %016llx\n", (unsigned long long)h);
    check(h == 0x5762afcc506317e3ull, "the pc_sin sweep hash is the golden (the same bits on every platform)");
    printf("[PCMATH] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
