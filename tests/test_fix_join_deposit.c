#include "pchie_c/join.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#define N 64
#define ELEM 512
#define ROUNDS 200
static pchie_det_join j;
static unsigned char expected[N][ELEM];
static void fill_payload(int id, int round, unsigned char *buf)
{
	for(int k = 0; k < ELEM; ++k)
		buf[k] = (unsigned char)(id * 131 + round * 17 + k * 7);
}
typedef struct
{
	int tid;
	int round;
} ctx_t;
static void *depositor(void *p)
{
	ctx_t *c = (ctx_t *)p;
	for(int id = c->tid; id < N; id += 4)
	{
		unsigned char buf[ELEM];
		fill_payload(id, c->round, buf);
		pchie_det_join_deposit(&j, (uint64_t)id, buf);
	}
	return NULL;
}
static unsigned long hash_slot(int id)
{
	const unsigned char *s = (const unsigned char *)pchie_det_join_slot(&j, (size_t)id);
	unsigned long h = 1469598103934665603UL;
	for(int k = 0; k < ELEM; ++k)
	{
		h ^= s[k];
		h *= 1099511628211UL;
	}
	return h;
}
int main(void)
{
	int torn = 0, completed = 0;
	for(int round = 0; round < ROUNDS; ++round)
	{
		if(!pchie_det_join_init(&j, N, ELEM)) return 2;
		for(int id = 0; id < N; ++id)
			fill_payload(id, round, expected[id]);
		unsigned long exp_h[N];
		for(int id = 0; id < N; ++id)
		{
			unsigned long h = 1469598103934665603UL;
			for(int k = 0; k < ELEM; ++k)
			{
				h ^= expected[id][k];
				h *= 1099511628211UL;
			}
			exp_h[id] = h;
		}
		pthread_t th[4];
		ctx_t ctx[4];
		for(int t = 0; t < 4; ++t)
		{
			ctx[t].tid = t;
			ctx[t].round = round;
			pthread_create(&th[t], NULL, depositor, &ctx[t]);
		}
		/* poller (main / fifth thread) */
		while(!pchie_det_join_complete(&j))
		{
		}
		++completed;
		for(int id = 0; id < N; ++id)
			if(hash_slot(id) != exp_h[id])
			{
				++torn;
				break;
			}
		for(int t = 0; t < 4; ++t)
			pthread_join(th[t], NULL);
		pchie_det_join_free(&j);
	}
	printf("rounds=%d completed_polls=%d torn_rounds=%d\n", ROUNDS, completed, torn);
	return torn ? 1 : 0;
}
