/* C-005 fixture (POSIX side): pchie_manifest_nonce still produces distinct
 * 16-byte nonces on this platform after the Windows OS-randomness routing.
 * The Windows BCrypt path itself is BLOCKED on this bench (no Windows run);
 * it is verified by code inspection against pchie_os_random_bytes. */
#include "pchie_c/run_manifest.h"
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[FIX-C005] %-60s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

int main(void)
{
	uint8_t a[16] = {0};
	uint8_t b[16] = {0};
	pchie_manifest_nonce(a);
	pchie_manifest_nonce(b);
	check(memcmp(a, b, 16) != 0, "two consecutive nonces differ");
	bool any_a = false;
	for(int i = 0; i < 16; ++i)
		any_a = any_a || a[i] != 0;
	check(any_a, "nonce is not all zero");
	printf("[FIX-C005] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
