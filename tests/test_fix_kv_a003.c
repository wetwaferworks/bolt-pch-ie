/* Fix fixture A-003: pchie_kv_page_of must return -1 when the page-table index is
 * out of range. Before the fix, an empty table loaded through a null pointer
 * (UBSan: load of null pointer of type int32_t at kv_pool.c). */
#include "pchie_c/kv_pool.h"
#include <stdio.h>

int main(void)
{
	pchie_kv_table t = {0};
	pchie_kv_table_init(&t);
	const int32_t empty = pchie_kv_page_of(&t, 0);
	pchie_kv_pool p = {0};
	if(!pchie_kv_pool_init(&p, 2, 1, 4, 4))
	{
		printf("FAIL setup\n");
		return 1;
	}
	if(!pchie_kv_k_write(&p, &t, 0, 0))
	{
		printf("FAIL write setup\n");
		return 1;
	}
	const int32_t live = pchie_kv_page_of(&t, 0);
	const int32_t past = pchie_kv_page_of(&t, 16);
	const int ok = (empty == -1) && (live >= 0) && (past == -1);
	printf("%s A-003 (empty %d, live %d, past %d)\n", ok ? "PASS" : "FAIL", empty, live, past);
	pchie_kv_table_free(&t);
	pchie_kv_pool_free(&p);
	return ok ? 0 : 1;
}
