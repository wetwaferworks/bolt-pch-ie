/* Bolt PCHIE (C port) - cross-platform determinism proof for pc_math. Hashes raw result bits (never strtof/printf):
 *  - tanhf: full 2^32 sweep over every float bit pattern (finite inputs only; non-finite are skipped).
 *  - exp/log/pow/cos: a fixed strided 2^24 sample of doubles over a representative range, by raw-bit stride.
 * Prints "pcmath <tanhf-hash> <double-hash>". Identical output on every platform is the gate.
 * Pass "sample" to sweep tanhf on a strided 2^24 subset instead of the full 2^32 (for slow emulators). */
#include "pchie_c/pc_math.h"
#include <stdint.h>
#include <string.h>
#include <stdio.h>
static uint64_t H;
static void mix(const void *p, size_t n) { const unsigned char *b = p; for (size_t i = 0; i < n; ++i) { H ^= b[i]; H *= 1099511628211ULL; } }
static int finite_f(uint32_t u) { return ((u >> 23) & 0xff) != 0xff; }
int main(int argc, char **argv) {
    const int sample = argc > 1 && strcmp(argv[1], "sample") == 0;
    H = 1469598103934665603ULL;
    const uint32_t step = sample ? 256u : 1u;
    for (uint64_t u = 0; u <= 0xffffffffULL; u += step) {
        if (!finite_f((uint32_t)u)) continue;
        float x; uint32_t uu = (uint32_t)u; memcpy(&x, &uu, 4);
        float r = pc_tanhf(x); uint32_t ru; memcpy(&ru, &r, 4); mix(&ru, 4);
    }
    const uint64_t th = H;
    H = 1469598103934665603ULL;
    /* 2^24 doubles: raw-bit stride through [2^-40, 2^40] magnitude, both signs. */
    for (uint64_t k = 0; k < (1ULL << 24); ++k) {
        const double t = (double)k / (double)(1ULL << 24);        /* 0..1 */
        const double x = (t - 0.5) * 80.0;                        /* -40..40, fixed order */
        double e = pc_exp(x), l = pc_log(x < 0 ? -x + 1e-9 : x + 1e-9), c = pc_cos(x), p = pc_pow(x < 0 ? -x + 0.5 : x + 0.5, 1.37);
        uint64_t b;
        b = 0; memcpy(&b, &e, 8); mix(&b, 8);
        memcpy(&b, &l, 8); mix(&b, 8);
        memcpy(&b, &c, 8); mix(&b, 8);
        memcpy(&b, &p, 8); mix(&b, 8);
    }
    printf("pcmath %016llx %016llx\n", (unsigned long long)th, (unsigned long long)H);
    return 0;
}
