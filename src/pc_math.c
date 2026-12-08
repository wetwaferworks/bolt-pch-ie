/* Bolt PCHIE (C port) - deterministic libm. See pchie_c/pc_math.h. Pure C11, no platform libm, no FMA.
 * Original determinism analysis: Cortana. Architecture: Jaydee Wetwork. MIT License, (c) 2026 Wet Wafer Works. */
#include "pchie_c/pc_math.h"
#include <math.h> /* sqrt only: correctly rounded by IEEE-754 on every platform */
#include <stdint.h>
#include <string.h>

static double u2d(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint64_t d2u(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static int is_nan(double x) { const uint64_t u = d2u(x); return (u & 0x7ff0000000000000ULL) == 0x7ff0000000000000ULL && (u & 0x000fffffffffffffULL); }
static int is_inf(double x) { return (d2u(x) & 0x7fffffffffffffffULL) == 0x7ff0000000000000ULL; }

/* ---- exact exponent/mantissa split (no libm) ---- */
double pc_frexp(double x, int *e) {
    uint64_t u = d2u(x);
    const int ex = (int)((u >> 52) & 0x7ff);
    if (ex == 0x7ff || x == 0.0) { *e = 0; return x; }
    if (ex == 0) { /* subnormal: scale up by 2^54 */
        x *= 18014398509481984.0;
        u = d2u(x);
        *e = (int)((u >> 52) & 0x7ff) - 1022 - 54;
    } else {
        *e = ex - 1022;
    }
    u = (d2u(x) & ~0x7ff0000000000000ULL) | 0x3fe0000000000000ULL; /* force exponent to 2^-1 */
    return u2d(u);
}
double pc_ldexp(double x, int e) {
    if (x == 0.0 || is_inf(x) || is_nan(x)) return x;
    int ee;
    double m = pc_frexp(x, &ee);
    ee += e;
    if (ee > 1025) return x < 0 ? u2d(0xfff0000000000000ULL) : u2d(0x7ff0000000000000ULL);
    if (ee < -1074 - 1) return x < 0 ? -0.0 : 0.0;
    /* Multiply by 2^ee in safe steps so every product is representable. */
    while (ee > 1000) { m *= 0x1p1000; ee -= 1000; }
    while (ee < -1000) { m *= 0x1p-1000; ee += 1000; }
    uint64_t pe = (uint64_t)(ee + 1023) << 52;
    return m * u2d(pe);
}
float pc_frexpf(float x, int *e) {
    uint32_t u = f2u(x);
    const int ex = (int)((u >> 23) & 0xff);
    if (ex == 0xff || x == 0.0f) { *e = 0; return x; }
    if (ex == 0) { x *= 16777216.0f; u = f2u(x); *e = (int)((u >> 23) & 0xff) - 126 - 24; }
    else { *e = ex - 126; }
    u = (f2u(x) & ~0x7f800000u) | 0x3f000000u;
    return u2f(u);
}
float pc_ldexpf(float x, int e) { return (float)pc_ldexp((double)x, e); }

/* ---- exp ---- */
double pc_exp(double x) {
    if (is_nan(x)) return x;
    if (x > 0x1.62e42fefa39efp+9) return u2d(0x7ff0000000000000ULL); /* > ~709.78 -> +inf */
    if (x < -0x1.74910d52d3051p+9) return 0.0;                        /* < ~-745 -> 0 */
    const double LN2HI = 0x1.62e42fee00000p-1, LN2LO = 0x1.a39ef35793c76p-33, INVLN2 = 0x1.71547652b82fep+0;
    const double k = (double)(long long)(x * INVLN2 + (x >= 0 ? 0.5 : -0.5));
    const double r = (x - k * LN2HI) - k * LN2LO; /* |r| <= ln2/2 */
    /* Taylor, fixed Horner order, through r^14/14! (|err| < 1 ulp on |r| <= ln2/2). */
    const double p = 1.0 + r * (0x1p+0 + r * (0x1p-1 + r * (0x1.5555555555555p-3 + r * (0x1.5555555555555p-5 +
                     r * (0x1.1111111111111p-7 + r * (0x1.6c16c16c16c17p-10 + r * (0x1.a01a01a01a01ap-13 +
                     r * (0x1.a01a01a01a01ap-16 + r * (0x1.71de3a556c734p-19 + r * (0x1.27e4fb7789f5dp-22 +
                     r * (0x1.ae64567f544e4p-26 + r * (0x1.1eed8eff8d898p-29 + r * (0x1.6124613a86d0ap-33 +
                     r * 0x1.93974a8c07c9ep-37)))))))))))));
    return pc_ldexp(p, (int)k);
}

/* ---- log ---- */
double pc_log(double x) {
    if (is_nan(x) || (x > 0 && is_inf(x))) return x;
    if (x < 0.0) return u2d(0x7ff8000000000000ULL); /* nan */
    if (x == 0.0) return u2d(0xfff0000000000000ULL); /* -inf */
    const double LN2HI = 0x1.62e42fee00000p-1, LN2LO = 0x1.a39ef35793c76p-33;
    int e;
    double m = pc_frexp(x, &e); /* m in [0.5,1) */
    if (m < 0x1.6a09e667f3bcdp-1) { m += m; --e; } /* bring m into [sqrt2/2, sqrt2) */
    const double f = (m - 1.0) / (m + 1.0), f2 = f * f; /* |f| <= 0.1716 */
    const double s = 2.0 * f * (1.0 + f2 * (0x1.5555555555555p-2 + f2 * (0x1.999999999999ap-3 +
                     f2 * (0x1.2492492492492p-3 + f2 * (0x1.c71c71c71c71cp-4 + f2 * (0x1.745d1745d1746p-4 +
                     f2 * (0x1.3b13b13b13b14p-4 + f2 * (0x1.1111111111111p-4 + f2 * (0x1.e1e1e1e1e1e1ep-5 +
                     f2 * 0x1.af286bca1af28p-5)))))))));
    return (e * LN2HI + s) + e * LN2LO;
}

/* ---- cos ---- */
double pc_cos(double x) {
    if (is_nan(x) || is_inf(x)) return u2d(0x7ff8000000000000ULL);
    if (x < 0) x = -x; /* cos is even */
    const double M_2_PI_ = 0x1.45f306dc9c883p-1; /* 2/pi */
    /* Cody-Waite 3-part pi/2. */
    const double P1 = 0x1.921fb544p+0, P2 = 0x1.0b4611a600000p-34, P3 = 0x1.3198a2e037073p-69;
    const double n = (double)(long long)(x * M_2_PI_ + 0.5);
    const double r = ((x - n * P1) - n * P2) - n * P3; /* |r| <= pi/4 */
    const int q = (int)((long long)(x * M_2_PI_ + 0.5) & 3);
    const double r2 = r * r;
    /* cos poly (through r^12) and sin poly (through r^13), fixed order. */
    const double c = 1.0 + r2 * (-0x1p-1 + r2 * (0x1.5555555555555p-5 + r2 * (-0x1.6c16c16c16c17p-10 +
                     r2 * (0x1.a01a01a01a01ap-16 + r2 * (-0x1.27e4fb7789f5dp-22 + r2 * (0x1.1eed8eff8d898p-29 +
                     r2 * (-0x1.93974a8c07c9ep-37 + r2 * 0x1.ae7f3e733b82p-45)))))));
    const double s = r * (1.0 + r2 * (-0x1.5555555555555p-3 + r2 * (0x1.1111111111111p-7 +
                     r2 * (-0x1.a01a01a01a01ap-13 + r2 * (0x1.71de3a556c734p-19 + r2 * (-0x1.ae64567f544e4p-26 +
                     r2 * (0x1.6124613a86d0ap-33 + r2 * (-0x1.ae7f3e733b82p-41 + r2 * 0x1.952c77030ad4bp-49))))))));
    switch (q) {
        case 0: return c;
        case 1: return -s;
        case 2: return -c;
        default: return s;
    }
}

/* ---- sin ---- the same Cody-Waite reduction and polynomials as pc_cos, with the quadrant
 * shifted by one: sin(x) = cos(x - pi/2). sin is odd. */
double pc_sin(double x) {
    if (is_nan(x) || is_inf(x)) return u2d(0x7ff8000000000000ULL);
    double sign = 1.0;
    if (x < 0) {
        x = -x;
        sign = -1.0;
    }
    const double M_2_PI_ = 0x1.45f306dc9c883p-1; /* 2/pi */
    const double P1 = 0x1.921fb544p+0, P2 = 0x1.0b4611a600000p-34, P3 = 0x1.3198a2e037073p-69;
    const double n = (double)(long long)(x * M_2_PI_ + 0.5);
    const double r = ((x - n * P1) - n * P2) - n * P3; /* |r| <= pi/4 */
    const int q = (int)((long long)(x * M_2_PI_ + 0.5) & 3);
    const double r2 = r * r;
    const double c = 1.0 + r2 * (-0x1p-1 + r2 * (0x1.5555555555555p-5 + r2 * (-0x1.6c16c16c16c17p-10 +
                     r2 * (0x1.a01a01a01a01ap-16 + r2 * (-0x1.27e4fb7789f5dp-22 + r2 * (0x1.1eed8eff8d898p-29 +
                     r2 * (-0x1.93974a8c07c9ep-37 + r2 * 0x1.ae7f3e733b82p-45)))))));
    const double s = r * (1.0 + r2 * (-0x1.5555555555555p-3 + r2 * (0x1.1111111111111p-7 +
                     r2 * (-0x1.a01a01a01a01ap-13 + r2 * (0x1.71de3a556c734p-19 + r2 * (-0x1.ae64567f544e4p-26 +
                     r2 * (0x1.6124613a86d0ap-33 + r2 * (-0x1.ae7f3e733b82p-41 + r2 * 0x1.952c77030ad4bp-49))))))));
    double v;
    switch (q) {
        case 0: v = s; break;
        case 1: v = c; break;
        case 2: v = -s; break;
        default: v = -c; break;
    }
    return sign * v;
}

/* ---- sqrtf ---- IEEE-754 requires sqrt to be correctly rounded, and a double has more than
 * twice float's precision plus two bits, so rounding the double root to float is the correctly
 * rounded float root: the same bits as a correct sqrtf, on every platform. */
float pc_sqrtf(float x) { return (float)sqrt((double)x); }

/* ---- pow ---- */
double pc_pow(double x, double y) {
    if (y == 0.0) return 1.0;
    if (is_nan(x) || is_nan(y)) return u2d(0x7ff8000000000000ULL);
    if (x == 1.0) return 1.0;
    /* Integer exponent: deterministic binary exponentiation (used by Adam bias correction pow(beta,t)). */
    const long long iy = (long long)y;
    if ((double)iy == y && iy <= 1024 && iy >= -1024 && x > 0.0) {
        long long n = iy < 0 ? -iy : iy;
        double base = x, acc = 1.0;
        while (n) { if (n & 1) acc *= base; n >>= 1; if (n) base *= base; }
        return iy < 0 ? 1.0 / acc : acc;
    }
    if (x <= 0.0) return u2d(0x7ff8000000000000ULL); /* the paths here never ask for x<=0 with fractional y */
    return pc_exp(y * pc_log(x));
}

/* ---- tanhf ---- */
float pc_tanhf(float x) {
    const double xd = (double)x;
    double a = xd < 0 ? -xd : xd;
    double t;
    if (a > 9.0) t = 1.0; /* |tanh|-1 < 2^-24 beyond here */
    else { const double e = pc_exp(a + a); t = (e - 1.0) / (e + 1.0); }
    return (float)(xd < 0 ? -t : t);
}
