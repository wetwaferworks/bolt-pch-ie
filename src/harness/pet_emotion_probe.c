/* Bolt PCHIE (C port) - see pchie_c/pet_emotion_probe.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/pet_emotion_probe.h"
#include <math.h>
#include <string.h>

/* C-003: deterministic exp in double, built from + - * / and bit operations
 * only (the double analogue of pchie_exp_det, which is float and would move
 * the recorded bytes and the 1e-9 probability checks). Range reduction
 * x = k * ln2 + r with |r| <= ln2 / 2, a degree-14 Taylor polynomial, and
 * 2^k formed from its exponent bits. Agrees with libm exp to under 1e-12
 * absolute on the probe's domain (x <= 0); see tests/test_fix_core_c003.c. */
static double probe_exp_det(double x)
{
	if(x < -745.0) return 0.0; /* below the subnormal floor: exp is 0 */
	const int64_t k = (int64_t)(x * 1.44269504088896340736 - 0.5);
	const double r = x - (double)k * 0.69314718055994530942;
	double p = 1.0 / 87178291200.0; /* 1/14! */
	p = 1.0 / 6227020800.0 + r * p;
	p = 1.0 / 479001600.0 + r * p;
	p = 1.0 / 39916800.0 + r * p;
	p = 1.0 / 3628800.0 + r * p;
	p = 1.0 / 362880.0 + r * p;
	p = 1.0 / 40320.0 + r * p;
	p = 1.0 / 5040.0 + r * p;
	p = 1.0 / 720.0 + r * p;
	p = 1.0 / 120.0 + r * p;
	p = 1.0 / 24.0 + r * p;
	p = 1.0 / 6.0 + r * p;
	p = 0.5 + r * p;
	p = 1.0 + r * p;
	p = 1.0 + r * p;
	int64_t e = k + 1023;
	if(e < 1)
	{
		uint64_t bits = (uint64_t)(e + 512) << 52;
		double half;
		memcpy(&half, &bits, 8);
		bits = (uint64_t)(1023 - 512) << 52;
		double rest;
		memcpy(&rest, &bits, 8);
		return (p * half) * rest;
	}
	if(e > 2046) e = 2046;
	uint64_t bits = (uint64_t)e << 52;
	double scale;
	memcpy(&scale, &bits, 8);
	return p * scale;
}

bool pchie_pet_emotion_probe(const double logprob[PCHIE_EMOTION_COUNT],
							 const uint32_t token_id[PCHIE_EMOTION_COUNT],
							 pchie_pet_emotion_probe_result *out)
{
	if(!logprob || !token_id || !out) return false;
	/* Validate first, so a refused read leaves *out untouched. */
	for(size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c)
		if(isnan(logprob[c]) || logprob[c] > 0.0) return false;
	memset(out, 0, sizeof *out);
	out->top = -1;
	double max_lp = 0.0;
	for(size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c)
	{
		out->absolute_probability[c] = probe_exp_det(logprob[c]); /* exp(-INFINITY) is 0 */
		out->absolute_byte[c] = (uint8_t)lround(255.0 * out->absolute_probability[c]);
		if(logprob[c] > -INFINITY && (out->top < 0 || logprob[c] > max_lp))
		{
			max_lp = logprob[c];
			out->top = (int)c;
		}
	}
	/* Coverage: the distinct candidate tokens' mass, summed in category order; a token
	 * shared by colliding categories (proposal 4.1) is counted at its first category. */
	double coverage = 0.0;
	for(size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c)
	{
		bool seen = false;
		for(size_t k = 0; k < c; ++k)
			if(token_id[k] == token_id[c])
			{
				seen = true;
				break;
			}
		if(!seen) coverage += out->absolute_probability[c];
	}
	out->coverage = coverage;
	out->determined = out->top >= 0 && coverage >= PCHIE_PET_EMOTION_PROBE_MIN_COVERAGE &&
					  out->absolute_probability[out->top] >= PCHIE_PET_EMOTION_PROBE_MIN_TOP;
	if(out->determined)
		for(size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c)
			out->relative_affinity[c] = (uint8_t)lround(255.0 * probe_exp_det(logprob[c] - max_lp));
	return true;
}
