/* A-008 fixture: NULL string arguments return each function's existing
 * failure value instead of crashing, matching the guarding siblings. */
#include "pchie_c/chain.h"
#include "pchie_c/gguf.h"
#include "pchie_c/minijson.h"
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[FIX-A008] %-60s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

int main(void)
{
	pchie_bytebuf b = {0};
	pchie_bytes_put_str(&b, NULL);
	check(b.n == 0 && !b.oom, "pchie_bytes_put_str(NULL) is a no-op");
	pchie_bytes_put_lp(&b, NULL);
	check(b.n == 0, "pchie_bytes_put_lp(NULL) writes nothing");
	pchie_bytes_free(&b);
	check(!pchie_is_ratchet_generation(NULL), "pchie_is_ratchet_generation(NULL) is false");
	pchie_hash_chain scratch = {0};
	pchie_chain_verify_result vr = pchie_chain_verify(&scratch, NULL, 0, NULL, 32);
	check(!vr.ok, "pchie_chain_verify(NULL head, len > 0) fails cleanly");
	pchie_gguf g = {0};
	check(pchie_gguf_key_find(&g, NULL) == NULL, "pchie_gguf_key_find(NULL) is NULL");
	check(pchie_gguf_find(&g, NULL) == NULL, "pchie_gguf_find(NULL) is NULL");
	mj_value v = {0};
	check(mj_get(&v, NULL) == NULL, "mj_get(NULL key) is NULL");
	printf("[FIX-A008] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
