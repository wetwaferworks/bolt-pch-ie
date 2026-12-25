/* C-003 fixture: the pet emotion probe's recorded bytes and probabilities
 * must come from deterministic arithmetic, not libm exp. Checks that the
 * probe's outputs agree with libm exp to 1e-12 over a sweep (so the
 * deterministic implementation is equivalent, not approximate), and that
 * the recorded bytes on the canonical reads are the pre-fix bytes. */
#include "pchie_c/pet_emotion_probe.h"
#include <math.h>
#include <stdio.h>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[FIX-C003] %-60s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}
static bool near(double a, double b, double tol)
{
	double d = a - b;
	if(d < 0) d = -d;
	return d < tol;
}

int main(void)
{
	double lp[PCHIE_EMOTION_COUNT];
	uint32_t tok[PCHIE_EMOTION_COUNT];
	pchie_pet_emotion_probe_result r = {0};
	bool sweep_ok = true;
	for(int step = 0; step <= 200; ++step)
	{
		const double p = 0.000001 + (1.0 - 0.000001) * (double)step / 200.0;
		for(size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c)
		{
			lp[c] = log(p);
			tok[c] = 1000 + (uint32_t)c;
		}
		if(!pchie_pet_emotion_probe(lp, tok, &r))
			sweep_ok = false;
		else if(!near(r.absolute_probability[0], p, 1e-12))
			sweep_ok = false;
		else if(r.absolute_byte[0] != (uint8_t)lround(255.0 * exp(lp[0])))
			sweep_ok = false;
	}
	check(sweep_ok, "probe exp agrees with libm to 1e-12, bytes identical, sweep");
	for(size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c)
	{
		lp[c] = log(0.001);
		tok[c] = 1000 + (uint32_t)c;
	}
	lp[0] = log(0.5);
	lp[1] = log(0.2);
	check(pchie_pet_emotion_probe(lp, tok, &r) && r.absolute_byte[0] == 128 && r.absolute_byte[1] == 51 &&
			  r.relative_affinity[0] == 255 && r.relative_affinity[1] == 102 && r.relative_affinity[2] == 1,
		  "canonical recorded bytes unchanged (128, 51, 255, 102, 1)");
	printf("[FIX-C003] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
