/* Fix fixture A-011: pchie_kv_pool_init must refuse max_pages > INT32_MAX at entry,
 * before allocation. Reproduction against the unfixed code was NOT RUN on this bench:
 * the unfixed code would first attempt calloc/malloc of tens of gigabytes
 * (page_floats * max_pages floats plus per-page arrays) on a bench shared with the
 * Stage 5A campaign, so the before evidence is the code reading in the register
 * (the int32_t free-list fill cast at kv_pool.c truncates the count). After the fix
 * this call returns false immediately with no large allocation attempted. */
#include "pchie_c/kv_pool.h"
#include <limits.h>
#include <stdio.h>

int main(void)
{
	pchie_kv_pool p = {0};
	const bool ok = !pchie_kv_pool_init(&p, 1, 1, 1, (uint32_t)INT32_MAX + 1u);
	printf("%s A-011 (err: %s)\n", ok ? "PASS" : "FAIL", p.err ? p.err : "(null)");
	if(ok) pchie_kv_pool_free(&p);
	return ok ? 0 : 1;
}
