/* Bolt PCHIE (C port) - search spine gate: tree/stepping, CoW KV, rounding, Q4 dot, thread invariance.
 * Port of tests/pchie_spine_test.cpp; same output lines (FAIL lines carry this file's name and line). */
#include "pchie_c/gguf.h"
#include "pchie_c/join.h"
#include "pchie_c/spine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
#define CHECK(c)                                                                                                       \
	do                                                                                                                 \
	{                                                                                                                  \
		if(!(c))                                                                                                       \
		{                                                                                                              \
			printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);                                                        \
			++g_fail;                                                                                                  \
		}                                                                                                              \
	} while(0)

static void gen(pchie_vtree *t, pchie_kv_cow *kv, uint64_t tick, uint64_t salt)
{
	const pchie_token_record *p = &t->nodes[t->cursor_node_id];
	pchie_u32s tb = {0};
	CHECK(pchie_kv_cow_clone(kv, &p->kv_block_table, &tb));
	CHECK(pchie_kv_cow_prepare_write(kv, &tb, p->seq_pos + 1) != NULL);
	uint64_t rng = p->step_seed ^ salt;
	const uint32_t tok = (uint32_t)(pchie_splitmix64_next(&rng) % 32000);
	const uint64_t d = pchie_splitmix64_next(&rng);
	pchie_vtree_append_generated(t, tick, tok, rng, d, &tb);
	pchie_u32s_free(&tb);
}

static void test_archie_scenario(void)
{
	pchie_vtree tree;
	pchie_vtree_init(&tree);
	pchie_kv_cow kv;
	CHECK(pchie_kv_cow_init(&kv, 32, 8, 128, 256));
	const uint64_t seed = 0xC0FFEE123456789ULL;
	pchie_vtree_init_root(&tree, 1000, 1, seed);
	pchie_kv_cow_prepare_write(&kv, &tree.nodes[0].kv_block_table, 0);
	for(int s = 1; s <= 5; ++s)
		gen(&tree, &kv, 1000 + (uint64_t)s * 8, 0);
	const uint32_t main_head = tree.cursor_node_id;
	const uint32_t fa = pchie_vtree_fork_at(&tree, 1024);
	CHECK(fa == 1);
	for(int s = 1; s <= 2; ++s)
		gen(&tree, &kv, 1024 + (uint64_t)s * 8, (uint64_t)fa << 32);
	const uint32_t fork_head = tree.cursor_node_id;
	pchie_vtree_step_back(&tree);
	pchie_vtree_step_back(&tree);
	CHECK(tree.active_fork_id == fa);
	CHECK(tree.nodes[tree.cursor_node_id].handshake_tick == 1024);
	pchie_vtree_step_forward(&tree);
	pchie_vtree_step_forward(&tree);
	CHECK(tree.cursor_node_id == fork_head);
	pchie_vtree_return_to_mainline(&tree);
	CHECK(tree.cursor_node_id == main_head);
	printf("[PCHIE GATE] archie-scenario nodes=%zu forks=%zu mainline_head=0x%016llX tree=0x%016llX\n", tree.n_nodes,
		   tree.n_forks, (unsigned long long)tree.nodes[tree.cursor_node_id].model_state_hash,
		   (unsigned long long)pchie_vtree_digest(&tree));
	pchie_vtree_free(&tree);
	pchie_kv_cow_free(&kv);
}

static void test_kv_release(void)
{
	pchie_kv_cow kv;
	CHECK(pchie_kv_cow_init(&kv, 1, 1, 8, 8));
	pchie_u32s a = {0}, b = {0}, c = {0}, d = {0};
	for(uint32_t p = 0; p < 20; ++p)
		pchie_kv_cow_prepare_write(&kv, &a, p);
	CHECK(a.n == 2 && a.v[0] == 0 && a.v[1] == 1);
	pchie_kv_cow_clone(&kv, &a, &b);
	pchie_kv_cow_prepare_write(&kv, &b, 20);
	CHECK(b.v[1] == 2 && pchie_kv_cow_ref(&kv, 0) == 2 && pchie_kv_cow_ref(&kv, 1) == 1);
	pchie_kv_cow_release(&kv, &a);
	CHECK(pchie_kv_cow_free_blocks(&kv) == 6 && pchie_kv_cow_ref(&kv, 0) == 1);
	pchie_kv_cow_prepare_write(&kv, &c, 0);
	CHECK(c.v[0] == 1);
	pchie_kv_cow_release(&kv, &b);
	pchie_kv_cow_release(&kv, &c);
	CHECK(pchie_kv_cow_free_blocks(&kv) == 8);
	pchie_kv_cow_prepare_write(&kv, &d, 0);
	CHECK(d.v[0] == 0);
	CHECK(!kv.failed);
	pchie_u32s_free(&a);
	pchie_u32s_free(&b);
	pchie_u32s_free(&c);
	pchie_u32s_free(&d);
	pchie_kv_cow_free(&kv);
}

static void test_rounding(void)
{
	const float in[] = {0.5f, 1.5f, 2.5f, -0.5f, -1.5f, -2.5f, 2.4999998f, 2.5000002f, -126.5f, 126.5f, 0.0f, -0.0f};
	const int out[] = {0, 2, 2, 0, -2, -2, 2, 3, -126, 126, 0, 0};
	for(size_t i = 0; i < sizeof(out) / sizeof(out[0]); ++i)
		CHECK(pchie_round_half_even(in[i]) == out[i]);
}

enum
{
	ROWS = 256,
	KQ = 1024,
	NB = KQ / 32
};
typedef struct
{
	const pchie_block_q4_0 *w;
	const pchie_block_q8_0 *xq;
	float *y;
} mv_job;
static bool mv_row(void *ctx, int r)
{
	mv_job *j = ctx;
	j->y[r] = pchie_dot_q4_0_q8_0(&j->w[(size_t)r * NB], j->xq, NB);
	return true;
}
static uint64_t matvec_hash(int threads)
{
	static pchie_block_q4_0 w[ROWS * NB];
	static float x[KQ], y[ROWS];
	static pchie_block_q8_0 xq[NB];
	uint64_t s = 42;
	for(size_t i = 0; i < (size_t)ROWS * NB; ++i)
	{
		w[i].d_fp16 = (uint16_t)(0x2000 + (pchie_splitmix64_next(&s) & 0x0FFF));
		for(int q = 0; q < 16; ++q)
			w[i].qs[q] = (uint8_t)pchie_splitmix64_next(&s);
	}
	for(int i = 0; i < KQ; ++i)
		x[i] = (float)((int64_t)(pchie_splitmix64_next(&s) % 20001) - 10000) / 4096.0f;
	pchie_quantize_row_q8_0(x, xq, KQ);
	mv_job j = {w, xq, y};
	pchie_join_dispatcher d;
	CHECK(pchie_join_dispatcher_init(&d, threads) && pchie_join_parallel_for(&d, ROWS, mv_row, &j));
	uint64_t h = PCHIE_FNV_OFFSET;
	for(int i = 0; i < ROWS; ++i)
	{
		uint32_t u;
		memcpy(&u, &y[i], 4);
		h = pchie_hash_mix64(h, u);
	}
	return h;
}

int main(void)
{
	test_archie_scenario();
	test_kv_release();
	test_rounding();

	const uint64_t m1 = matvec_hash(1), m2 = matvec_hash(2), m16 = matvec_hash(16);
	printf("[PCHIE GATE] q4xq8 matvec 1t=0x%016llX 2t=0x%016llX 16t=0x%016llX\n", (unsigned long long)m1,
		   (unsigned long long)m2, (unsigned long long)m16);
	CHECK(m1 == m2 && m2 == m16);

	enum
	{
		N = 64
	};
	const uint64_t SEED = 0xB017C41E5EEDULL;
	static pchie_rollout_result r[N];
	const uint32_t ths[3] = {1u, 2u, 16u};
	uint64_t ref = 0;
	for(int run = 1; run <= 3; ++run)
	{
		for(int k = 0; k < 3; ++k)
		{
			const uint32_t th = ths[k];
			bool ok = pchie_run_rollouts(N, th, SEED, r);
			for(int i = 0; i < N; ++i)
				ok = ok && r[i].kv_fully_released && r[i].nodes == 1 + 64 + 3 * 24 && r[i].forks == 4;
			CHECK(ok);
			const uint64_t h = pchie_combine_rollout_digests(r, N);
			printf("[PCHIE GATE] rollouts N=%u run=%d threads=%2u digest=0x%016llX\n", (unsigned)N, run, th,
				   (unsigned long long)h);
			if(ref == 0) ref = h;
			CHECK(h == ref);
		}
	}
	printf(g_fail ? "STEP1 GATE: FAIL (%d)\n" : "STEP1 GATE: PASS\n", g_fail);
	return g_fail ? 1 : 0;
}
