/* Maturity round fixture (N-001): pchie_nemo_forward on a model that was
 * never loaded must refuse cleanly. Before the fix, forward ran two memsets
 * on the NULL residual and ple buffers of a zero-initialized model before
 * any validation ran; in a plain build glibc tolerates memset(NULL, 0, 0)
 * and the call returned false later through begin_token validation, but
 * under UBSan with -fno-sanitize-recover=all the null argument to a
 * never-null parameter aborts the process. After the fix, forward checks
 * the loaded state first and returns false with an error recorded.
 * Exit 0 means the refusal happened with an error message recorded. The
 * discriminating evidence for this fixture is the UBSan no-recover build;
 * in a plain build the case is benign before and after. */
#include "pchie_c/nemo_model.h"

#include <stdio.h>

int main(void)
{
	pchie_nemo_model m = {0};
	pchie_g4_branch b = {0};
	pchie_err err = {0};
	const bool ok = pchie_nemo_forward(&m, &b, 0, &err);
	printf("[FIX-N001] forward on unloaded model refused: %s\n", !ok ? "PASS" : "FAIL");
	printf("[FIX-N001] error recorded: %s (%s)\n", err.msg[0] ? "PASS" : "FAIL", err.msg);
	return (!ok && err.msg[0]) ? 0 : 1;
}
