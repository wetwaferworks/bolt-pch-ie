/* Fix fixture A-001: kv_write must refuse layer >= p->layers, exactly as kv_read does.
 * Before the fix, pchie_kv_k_write with layer 7 on a 2-layer, 1-page pool returned a
 * pointer 2560 bytes past the 1024-byte arena and writing through it was an ASan
 * heap-buffer-overflow. After the fix both write functions return NULL with p->err set. */
#include "pchie_c/kv_pool.h"
#include <stdio.h>

int main(void)
{
	pchie_kv_pool p = {0};
	pchie_kv_table t = {0};
	if(!pchie_kv_pool_init(&p, 2, 1, 4, 1))
	{
		printf("FAIL setup\n");
		return 1;
	}
	pchie_kv_table_init(&t);
	float *k = pchie_kv_k_write(&p, &t, 7, 0);
	if(!k)
	{
		printf("k_write layer 7 refused, err: %s\n", p.err ? p.err : "(null)");
	}
	else
	{
		printf("DEFECT k_write layer 7 returned non-NULL\n");
		k[0] = 1.0f; /* ASan heap-buffer-overflow on the unfixed code */
	}
	float *v = pchie_kv_v_write(&p, &t, 2, 0);
	printf("%s A-001\n", (!k && !v && p.err) ? "PASS" : "FAIL");
	pchie_kv_table_free(&t);
	pchie_kv_pool_free(&p);
	return (!k && !v && p.err) ? 0 : 1;
}
