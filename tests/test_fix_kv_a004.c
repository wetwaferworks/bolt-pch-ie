/* Fix fixture A-004: pchie_kv_cow_clone must validate every parent block id against
 * kv->max_blocks before incrementing any ref count (fail with no mutation), and on
 * copy failure decrement exactly the references taken.
 * Before the fix: (1) the fault-injected copy failure below left the taken reference
 * in place (leak, ref stayed 2); (2) cloning a table holding block 999 in a 4-block
 * cache wrote outside ref_count (ASan heap-buffer-overflow).
 * Fault injection follows the tree's own kit (tests/test_kv_ownership.c): realloc is
 * wrapped and a countdown fails the next call, which is the u32s copy's push. */
#include "pchie_c/spine.h"
#include <stdio.h>
#include <stdlib.h>

void *__real_realloc(void *, size_t);
static int countdown;
void *__wrap_realloc(void *p, size_t n)
{
	if(countdown && --countdown == 0) return NULL;
	return __real_realloc(p, n);
}

int main(void)
{
	pchie_kv_cow kv = {0};
	if(!pchie_kv_cow_init(&kv, 1, 1, 1, 4))
	{
		printf("FAIL setup\n");
		return 1;
	}
	int fails = 0;
	/* Part 1: copy failure must roll the taken references back. */
	pchie_u32s table = {0};
	if(!pchie_kv_cow_prepare_write(&kv, &table, 0))
	{
		printf("FAIL write setup\n");
		return 1;
	}
	const uint32_t blk = table.v[0];
	const uint32_t before = pchie_kv_cow_ref(&kv, blk);
	pchie_u32s out = {0};
	countdown = 1;
	const bool cloned = pchie_kv_cow_clone(&kv, &table, &out);
	countdown = 0;
	const uint32_t after = pchie_kv_cow_ref(&kv, blk);
	printf("copy-failure clone: returned %d, ref %u -> %u [%s]\n", cloned, before, after,
		   (!cloned && after == before) ? "PASS" : "FAIL");
	if(cloned || after != before) ++fails;
	fflush(stdout); /* keep this evidence if part 2 aborts under ASan on unfixed code */
	pchie_u32s_free(&out);
	/* Part 2: an out-of-range block id must be refused with no mutation. */
	pchie_u32s bad = {0};
	if(!pchie_u32s_push(&bad, 999))
	{
		printf("FAIL push setup\n");
		return 1;
	}
	pchie_u32s out2 = {0};
	const bool bad_cloned = pchie_kv_cow_clone(&kv, &bad, &out2);
	printf("out-of-range clone: returned %d, failed %d [%s]\n", bad_cloned, kv.failed,
		   (!bad_cloned && kv.failed) ? "PASS" : "FAIL");
	if(bad_cloned || !kv.failed) ++fails;
	pchie_u32s_free(&out2);
	pchie_u32s_free(&bad);
	pchie_u32s_free(&table);
	pchie_kv_cow_free(&kv);
	printf("%s A-004\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
}
