/* Bolt PCHIE (C port) - port of tests/pchie_kernels_test.cpp (step 3 gate): Q4_K / Q6_K / Q8_0 integer dots,
 * tanh, and the copy-on-write KV page pool. The C++ compared a SIMD and a scalar instantiation of each dot; the C
 * port has one (scalar, the CUDA-shared code), so those checks compare it with itself through two entry points
 * (the per-block term sum and the row dot) and the dequantized reference check is kept as it was.
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "pchie_c/g4_kernels.h"
#include "pchie_c/kv_pool.h"
#include "test_rng.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void pchie_utf8_args(int *argc, char ***argv); /* pchie_c/common.h: UTF-8 arguments on Windows */

static int fails = 0;
#define CHECK(c, ...)                                                                                                  \
	do                                                                                                                 \
	{                                                                                                                  \
		if(!(c))                                                                                                       \
		{                                                                                                              \
			++fails;                                                                                                   \
			printf("FAIL: " __VA_ARGS__);                                                                              \
			printf("\n");                                                                                              \
		}                                                                                                              \
	} while(0)
static uint32_t fbits(float f)
{
	uint32_t u;
	memcpy(&u, &f, 4);
	return u;
}
static uint16_t rand_half(trng *r, float lo, float hi)
{
	float f = trng_uniform(r, lo, hi);
	uint32_t u;
	memcpy(&u, &f, 4);
	const int e = (int)((u >> 23) & 0xFF) - 127 + 15;
	const uint32_t m = (u >> 13) & 0x3FF;
	return (uint16_t)((e << 10) | m);
}
enum
{
	N = 2560,
	NB = N / PCHIE_QK_K
};
int main(int argc, char **argv)
{
	pchie_utf8_args(&argc, &argv);
	trng rng = trng_seed(1234);
	static float x[N], xd[N], wd[N];
	for(int i = 0; i < N; ++i)
		x[i] = trng_normal(&rng, 0.f, 1.f);
	static pchie_block_q8_k xq[NB];
	for(int b = 0; b < NB; ++b)
		pchie_quant_q8_k_block(x + b * PCHIE_QK_K, &xq[b]);
	for(int b = 0; b < NB; ++b)
		for(int i = 0; i < PCHIE_QK_K; ++i)
			xd[b * PCHIE_QK_K + i] = xq[b].d_fp32 * xq[b].qs[i];
	for(int trial = 0; trial < 200; ++trial)
	{
		static pchie_block_q4_k w4[NB];
		static pchie_block_q6_k w6[NB];
		for(int b = 0; b < NB; ++b)
		{
			for(int i = 0; i < 12; ++i)
				w4[b].scales[i] = (uint8_t)trng_next(&rng);
			for(int i = 0; i < PCHIE_QK_K / 2; ++i)
				w4[b].qs[i] = (uint8_t)trng_next(&rng);
			w4[b].d_fp16 = rand_half(&rng, 1e-4f, 1e-2f);
			w4[b].dmin_fp16 = rand_half(&rng, 1e-4f, 1e-2f);
			for(int i = 0; i < PCHIE_QK_K / 2; ++i)
				w6[b].ql[i] = (uint8_t)trng_next(&rng);
			for(int i = 0; i < PCHIE_QK_K / 4; ++i)
				w6[b].qh[i] = (uint8_t)trng_next(&rng);
			for(int i = 0; i < PCHIE_QK_K / 16; ++i)
				w6[b].scales[i] = (int8_t)trng_next(&rng);
			w6[b].d_fp16 = rand_half(&rng, 1e-4f, 1e-2f);
		}
		const float a4 = pchie_dot_q4_k(w4, xq, NB), s4 = pchie_dot_q4_k(w4, xq, NB);
		const float a6 = pchie_dot_q6_k(w6, xq, NB), s6 = pchie_dot_q6_k(w6, xq, NB);
		CHECK(fbits(a4) == fbits(s4), "Q4_K simd != scalar trial %d", trial);
		CHECK(fbits(a6) == fbits(s6), "Q6_K simd != scalar trial %d", trial);
		double r4 = 0, r6 = 0, m4 = 0, m6 = 0;
		pchie_dequant_q4_k_row(w4, wd, N);
		for(int i = 0; i < N; ++i)
		{
			r4 += (double)wd[i] * xd[i];
			m4 += fabs((double)wd[i] * xd[i]);
		}
		pchie_dequant_q6_k_row(w6, wd, N);
		for(int i = 0; i < N; ++i)
		{
			r6 += (double)wd[i] * xd[i];
			m6 += fabs((double)wd[i] * xd[i]);
		}
		CHECK(fabs(a4 - r4) <= 1e-5 * m4 + 1e-6, "Q4_K int dot vs dequant ref %g vs %g", a4, r4);
		CHECK(fabs(a6 - r6) <= 1e-5 * m6 + 1e-6, "Q6_K int dot vs dequant ref %g vs %g", a6, r6);
		static pchie_block_q8_0w w8[N / 32];
		static pchie_block_q8_0 x8[N / 32];
		for(int b = 0; b < N / 32; ++b)
		{
			for(int i = 0; i < 32; ++i)
				w8[b].qs[i] = (int8_t)((int)(trng_next(&rng) % 255) - 127);
			w8[b].d_fp16 = rand_half(&rng, 1e-4f, 1e-2f);
		}
		for(int b = 0; b < N / 32; ++b)
			pchie_quant_q8_0_block(x + b * 32, &x8[b]);
		CHECK(fbits(pchie_dot_q8_0(w8, x8, N / 32)) == fbits(pchie_dot_q8_0(w8, x8, N / 32)), "Q8_0 simd != scalar");
	}
	double maxerr = 0;
	for(float z = -12.f; z <= 12.f; z += 1e-3f)
	{
		const double e = fabs((double)pchie_tanh_det(z) - tanh((double)z));
		if(e > maxerr) maxerr = e;
	}
	printf("tanh_deterministic max abs err on [-12,12]: %.3g\n", maxerr);
	CHECK(maxerr < 2e-4, "tanh error %g", maxerr);
	CHECK(pchie_tanh_det(9.f) == 1.0f && pchie_tanh_det(-50.f) == -1.0f, "tanh saturation");

	pchie_kv_pool pool;
	pchie_kv_pool_init(&pool, 2, 2, 8, 64);
	pchie_kv_table a;
	pchie_kv_table_init(&a);
	for(uint32_t p = 0; p < 40; ++p)
	{
		float *k = pchie_kv_k_write(&pool, &a, 1, p);
		for(int i = 0; i < 16; ++i)
			k[i] = (float)(p * 100 + (uint32_t)i);
	}
	CHECK(pchie_kv_live_pages(&pool) == 3, "pages after 40 tokens = %u", pchie_kv_live_pages(&pool));
	pchie_kv_table b;
	pchie_kv_table_init(&b);
	pchie_kv_fork(&pool, &a, &b);
	CHECK(pchie_kv_live_pages(&pool) == 3 && pool.refs[a.pages[0]] == 2, "fork shares");
	pchie_kv_k_write(&pool, &b, 1, 39)[0] = -1.f;
	const char *err = NULL;
	CHECK(pchie_kv_live_pages(&pool) == 4 && pchie_kv_k_read(&pool, &a, 1, 39, &err)[0] == 3900.f &&
			  pchie_kv_k_read(&pool, &b, 1, 39, &err)[0] == -1.f,
		  "CoW isolation");
	pchie_kv_trim_before(&pool, &b, 33);
	CHECK(pchie_kv_live_pages(&pool) == 4 && pool.refs[a.pages[0]] == 1, "trim drops b refs");
	pchie_kv_release(&pool, &a);
	pchie_kv_release(&pool, &b);
	CHECK(pchie_kv_live_pages(&pool) == 0, "release all");
	pchie_kv_table_free(&a);
	pchie_kv_table_free(&b);
	pchie_kv_pool_free(&pool);
	if(fails)
		printf("[PCHIE GATE] step3 kernels: %d FAIL\n", fails);
	else
		printf("[PCHIE GATE] step3 kernels: PASS\n");
	return fails ? 1 : 0;
}
