/* Bolt PCHIE (C port) - MT19937-64, the generator std::mt19937_64 names (same constants, same
 * seeding, same output sequence), so the C fuzz drivers replay the C++ drivers' inputs exactly. */
#ifndef PCHIE_C_MT64_H
#define PCHIE_C_MT64_H
#include <stdint.h>

typedef struct mt64 { uint64_t mt[312]; int i; } mt64;

static void mt64_seed(mt64 *g, uint64_t seed) {
    g->mt[0] = seed;
    for (int i = 1; i < 312; ++i) g->mt[i] = 6364136223846793005ULL * (g->mt[i - 1] ^ (g->mt[i - 1] >> 62)) + (uint64_t)i;
    g->i = 312;
}

static uint64_t mt64_next(mt64 *g) {
    if (g->i >= 312) {
        for (int k = 0; k < 312; ++k) {
            const uint64_t y = (g->mt[k] & 0xFFFFFFFF80000000ULL) | (g->mt[(k + 1) % 312] & 0x7FFFFFFFULL);
            g->mt[k] = g->mt[(k + 156) % 312] ^ (y >> 1) ^ ((y & 1) ? 0xB5026F5AA96619E9ULL : 0);
        }
        g->i = 0;
    }
    uint64_t x = g->mt[g->i++];
    x ^= (x >> 29) & 0x5555555555555555ULL;
    x ^= (x << 17) & 0x71D67FFFEDA60000ULL;
    x ^= (x << 37) & 0xFFF7EEE000000000ULL;
    x ^= x >> 43;
    return x;
}
#endif
