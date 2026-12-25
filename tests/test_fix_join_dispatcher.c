#include "pchie_c/join.h"
#include <stdio.h>
static bool job(void *ctx, int i)
{
	(void)ctx;
	(void)i;
	return true;
}
int main(void)
{
	int fails = 0;
	pchie_join_dispatcher d = {0};
	if(pchie_join_dispatcher_init(&d, 0))
	{
		printf("FAIL init 0 workers should return false\n");
		++fails;
	}
	if(pchie_join_parallel_for(&d, 4, job, NULL))
	{
		printf("FAIL parallel_for on invalid dispatcher should return false\n");
		++fails;
	}
	pchie_join_dispatcher z = {0};
	if(pchie_join_parallel_for(&z, 4, job, NULL))
	{
		printf("FAIL parallel_for on zero-initialized dispatcher should return false\n");
		++fails;
	}
	pchie_join_dispatcher v = {0};
	if(!pchie_join_dispatcher_init(&v, 2))
	{
		printf("FAIL init 2 workers should return true\n");
		++fails;
	}
	if(!pchie_join_parallel_for(&v, 0, job, NULL))
	{
		printf("FAIL parallel_for count 0 on valid dispatcher should return true\n");
		++fails;
	}
	if(!pchie_join_parallel_for(&v, 4, job, NULL))
	{
		printf("FAIL parallel_for count 4 on valid dispatcher should return true\n");
		++fails;
	}
	if(!fails) printf("test_fix_join_dispatcher: PASS (invalid dispatcher false, valid count 0 true)\n");
	return fails ? 1 : 0;
}
