/* Fix fixture B-003 (kv part): kv_read must guard its two *err writes so the public
 * read wrappers are safe with err = NULL. Before the fix, an out-of-range read with
 * err = NULL wrote through a null pointer and crashed. */
#include "pchie_c/kv_pool.h"
#include <stdio.h>

int main(void)
{
	pchie_kv_pool p = {0};
	pchie_kv_table t = {0};
	if(!pchie_kv_pool_init(&p, 2, 1, 4, 4))
	{
		printf("FAIL setup\n");
		return 1;
	}
	pchie_kv_table_init(&t);
	const float *k = pchie_kv_k_read(&p, &t, 9, 0, NULL);
	const float *v = pchie_kv_v_read(&p, &t, 9, 0, NULL);
	const int ok = (!k && !v);
	printf("%s B-003 kv part (NULL err, out-of-range layer, no crash)\n", ok ? "PASS" : "FAIL");
	pchie_kv_table_free(&t);
	pchie_kv_pool_free(&p);
	return ok ? 0 : 1;
}
