/* Fix fixture A-005: pchie_kv_cow_release must refuse b >= kv->max_blocks with
 * kv_fail before indexing ref_count. Before the fix, releasing a table holding
 * block 999 in a 4-block cache indexed ref_count out of bounds (ASan). */
#include "pchie_c/spine.h"
#include <stdio.h>

int main(void)
{
	pchie_kv_cow kv = {0};
	if(!pchie_kv_cow_init(&kv, 1, 1, 1, 4))
	{
		printf("FAIL setup\n");
		return 1;
	}
	pchie_u32s table = {0};
	if(!pchie_u32s_push(&table, 999))
	{
		printf("FAIL push setup\n");
		return 1;
	}
	const bool released = pchie_kv_cow_release(&kv, &table);
	const int ok = (!released && kv.failed);
	printf("%s A-005 (released %d, failed %d, err: %s)\n", ok ? "PASS" : "FAIL", released, kv.failed,
		   kv.err ? kv.err : "(null)");
	pchie_u32s_free(&table);
	pchie_kv_cow_free(&kv);
	return ok ? 0 : 1;
}
