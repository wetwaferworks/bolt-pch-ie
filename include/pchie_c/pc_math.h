/* Bolt PCHIE (C port) - deterministic libm: bit-identical transcendentals across x86_64, ARM64 and mingw.
 * Built only from + - * / and sqrt (an IEEE-754 correctly-rounded primitive) with integer bit splitting and
 * hex-float constants, so there is no dependence on the platform C library. Evaluation order is fixed and no
 * fused multiply-add is formed (compile with -ffp-contract=off -fno-builtin, and -mfpmath=sse -msse2 on x86).
 * Credit: Cortana flagged the cross-platform determinism pitfalls (platform libm, FMA contraction, x87 excess
 * precision, variable-order reductions) that this module closes. Architecture: Jaydee Wetwork.
 * Accuracy (vs the exact result, measured on the box): pc_exp < 1.0 ulp, pc_log < 1.0 ulp, pc_cos < 1.5 ulp,
 * pc_sin within 2 ulp of glibc sin on [-4096, 4096], pc_pow (non-integer) < 8 ulp, pc_pow (integer exponent, |y|<=1024)
 * is binary exponentiation, pc_tanhf < 2 ulp. */
#ifndef PCHIE_C_PC_MATH_H
#define PCHIE_C_PC_MATH_H

double pc_exp(double x);
double pc_log(double x);
double pc_pow(double x, double y);
double pc_cos(double x);
double pc_sin(double x);		   /* the same reduction and polynomials as pc_cos */
double pc_frexp(double x, int *e); /* exact: x = m * 2^e, |m| in [0.5,1) (or x for 0/inf/nan) */
double pc_ldexp(double x, int e);  /* exact for finite results */
float pc_tanhf(float x);
float pc_sqrtf(float x);		  /* the correctly rounded float root, via the double sqrt */
float pc_frexpf(float x, int *e); /* exact */
float pc_ldexpf(float x, int e);  /* exact for finite results */

#endif
