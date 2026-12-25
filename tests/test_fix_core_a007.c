/* A-007 fixture: pchie_puct_priors_from_logits must refuse non-finite or
 * non-positive temperature and non-finite selected logits, returning 0 with
 * no undefined float-to-uint32 conversion. */
#include "pchie_c/search.h"
#include <math.h>
#include <stdio.h>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[FIX-A007] %-60s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

int main(void)
{
	float lg[4] = {1.0f, 0.5f, 0.0f, -1.0f};
	pchie_puct_edge out[4] = {{0, 0, 0, 0.0}};
	check(pchie_puct_priors_from_logits(lg, 4, 2, 0.0f, 42, out) == 0, "temp == 0 refused");
	check(pchie_puct_priors_from_logits(lg, 4, 2, NAN, 42, out) == 0, "temp == NaN refused");
	check(pchie_puct_priors_from_logits(lg, 4, 2, -1.0f, 42, out) == 0, "temp < 0 refused");
	check(pchie_puct_priors_from_logits(lg, 4, 2, INFINITY, 42, out) == 0, "temp == inf refused");
	float bad[4] = {1.0f, NAN, 0.0f, -1.0f};
	check(pchie_puct_priors_from_logits(bad, 4, 4, 1.0f, 42, out) == 0, "NaN logit refused");
	float badinf[4] = {INFINITY, 0.5f, 0.0f, -1.0f};
	check(pchie_puct_priors_from_logits(badinf, 4, 2, 1.0f, 42, out) == 0, "inf logit refused");
	check(pchie_puct_priors_from_logits(lg, 4, 2, 1.0f, 42, out) == 2, "valid input still returns K");
	check(pchie_puct_priors_from_logits(NULL, 4, 2, 1.0f, 42, out) == 0, "NULL logits refused");
	check(pchie_puct_priors_from_logits(lg, 4, 2, 1.0f, 42, NULL) == 0, "NULL out refused");
	printf("[FIX-A007] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
