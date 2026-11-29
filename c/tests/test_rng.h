/* Bolt PCHIE (C port) - test-only random numbers. The C++ tests drew from std::mt19937 and the standard
 * distributions; the ported checks only rely on the properties, so a splitmix64 stream stands in. */
#ifndef PCHIE_C_TEST_RNG_H
#define PCHIE_C_TEST_RNG_H
#include <math.h>
#include <stdint.h>
typedef struct { uint64_t s; } trng;
static inline trng trng_seed(uint64_t s) { trng r; r.s = s * UINT64_C(0x9E3779B97F4A7C15) + 1; return r; }
static inline uint64_t trng_next(trng *r) {
    uint64_t z = (r->s += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}
static inline int trng_int(trng *r, int lo, int hi) { return lo + (int)(trng_next(r) % (uint64_t)(hi - lo + 1)); }
static inline double trng_u01(trng *r) { return (double)(trng_next(r) >> 11) * (1.0 / 9007199254740992.0); }
static inline float trng_uniform(trng *r, float lo, float hi) { return lo + (hi - lo) * (float)trng_u01(r); }
static inline float trng_normal(trng *r, float mean, float sigma) {
    double u, v, s;
    do {
        u = 2.0 * trng_u01(r) - 1.0;
        v = 2.0 * trng_u01(r) - 1.0;
        s = u * u + v * v;
    } while (s >= 1.0 || s == 0.0);
    return mean + sigma * (float)(u * sqrt(-2.0 * log(s) / s));
}
#endif
