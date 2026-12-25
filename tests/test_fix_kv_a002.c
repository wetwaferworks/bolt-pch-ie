/* Fix fixture A-002: pchie_kv_page_checksum must validate its page id at entry and
 * return the documented sentinel PCHIE_KV_PAGE_CHECKSUM_INVALID for an invalid page.
 * Before the fix, page -1 read before the arena (ASan SEGV on READ at kv_pool.c).
 * In-tree callers (tests/test_kv_ownership.c, test_chain_restore.c,
 * test_kv_fault_injection.c, tests/g4_dump.c) only call this with t->pages[i] >= 0
 * from live tables, so no existing caller can receive the sentinel for a valid page. */
#include "pchie_c/kv_pool.h"
#include <stdio.h>

int main(void)
{
	pchie_kv_pool p = {0};
	if(!pchie_kv_pool_init(&p, 2, 1, 4, 4))
	{
		printf("FAIL setup\n");
		return 1;
	}
	const uint64_t neg = pchie_kv_page_checksum(&p, -1);
	const uint64_t past = pchie_kv_page_checksum(&p, 4);
	const int ok = (neg == PCHIE_KV_PAGE_CHECKSUM_INVALID) && (past == PCHIE_KV_PAGE_CHECKSUM_INVALID);
	printf("%s A-002 (sentinel %llu)\n", ok ? "PASS" : "FAIL", (unsigned long long)PCHIE_KV_PAGE_CHECKSUM_INVALID);
	pchie_kv_pool_free(&p);
	return ok ? 0 : 1;
}
