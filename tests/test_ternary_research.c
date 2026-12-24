/* Bolt PCHIE (C port) - port of tests/pchie_ternary_research_test.cpp: converter fits against brute force, the B3B
 * and TL3 packings, every research kernel against the shipping scalar reference bit for bit (random shapes and the
 * adversarial cases), and the integer softmax and RMSNorm bounds. Same checks in the same order.
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "pchie_c/ternary_research.h"
#include "test_rng.h"
#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void pchie_utf8_args(int *argc, char ***argv); /* pchie_c/common.h: UTF-8 arguments on Windows */

static int passes = 0, fails = 0;
#define CHECK(c, ...)                                                                                                  \
	do                                                                                                                 \
	{                                                                                                                  \
		if(c)                                                                                                          \
			++passes;                                                                                                  \
		else                                                                                                           \
		{                                                                                                              \
			++fails;                                                                                                   \
			printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
			printf(__VA_ARGS__);                                                                                       \
			printf("\n");                                                                                              \
		}                                                                                                              \
	} while(0)
static double dmax(double a, double b) { return a > b ? a : b; }

static int8_t *rand_trits(trng *r, size_t n, int zero_pct)
{
	int8_t *q = (int8_t *)malloc(n ? n : 1);
	for(size_t i = 0; i < n; ++i)
		q[i] = trng_int(r, 0, 99) < zero_pct ? 0 : (trng_int(r, 0, 1) ? 1 : -1);
	return q;
}
static pt_tensor make_i2r(const int8_t *q, uint64_t rows, uint64_t cols, pt_scale_mode m, trng *r, float lo, float hi)
{
	pt_tensor t;
	pt_tensor_init(&t);
	t.packing = PT_I2;
	t.scale_mode = m;
	t.rows = rows;
	t.cols = cols;
	t.codes_len = (size_t)(rows * cols / 4);
	t.codes = (uint8_t *)calloc(t.codes_len, 1);
	for(uint64_t i = 0; i < rows; ++i)
		pt_pack_row(q + i * cols, cols, PT_I2, t.codes + i * cols / 4);
	t.scales_len = m == PT_PER_TENSOR ? 1 : (size_t)(rows * cols / PT_BLOCK);
	t.scales = (float *)malloc(t.scales_len * sizeof(float));
	for(size_t i = 0; i < t.scales_len; ++i)
		t.scales[i] = trng_uniform(r, lo, hi);
	return t;
}
static pt_tensor make_i2(const int8_t *q, uint64_t rows, uint64_t cols, pt_scale_mode m, trng *r)
{
	return make_i2r(q, rows, cols, m, r, 0.001f, 0.2f);
}
static pt_act_row act_from(const float *x, uint64_t n)
{
	pt_act_row a;
	pt_act_init(&a);
	pt_quantize_activations(x, n, &a);
	return a;
}
static pt_act_row rand_act(trng *r, uint64_t n)
{
	float *x = (float *)malloc(n * sizeof(float));
	for(uint64_t i = 0; i < n; ++i)
		x[i] = trng_normal(r, 0.0f, 1.0f);
	pt_act_row a = act_from(x, n);
	free(x);
	return a;
}

static void
same(ptr_kernel k, pt_status s, pt_status sref, const float *y, const float *ref, size_t n, const char *what)
{
	if(!ptr_kernel_available(k)) return;
	CHECK(s == sref, "%s: %s status %s vs %s", what, ptr_kernel_name(k), pt_status_name(s), pt_status_name(sref));
	CHECK(memcmp(y, ref, n * 4) == 0, "%s: %s bits differ", what, ptr_kernel_name(k));
}

/* Runs every kernel on the same trits and compares bits with the shipping scalar reference (consumes t and x). */
static void all_kernels_match(pt_tensor *t, pt_act_row *x, const char *what)
{
	pt_view v;
	pt_status st = pt_view_of(t, &v);
	CHECK(st == PT_OK, "%s: view_of %s", what, pt_status_name(st));
	const size_t n = (size_t)t->rows;
	float *ref = (float *)calloc(n, sizeof(float)), *y = (float *)calloc(n, sizeof(float));
	pt_status sref = ptr_matvec_i2(&v, x, PTR_K_I2SCALAR, ref, t->rows);
	const ptr_kernel ki[3] = {PTR_K_I2AVX2BIASED, PTR_K_I2AVX2SIGNED, PTR_K_I2AVX2ZEROSKIP};
	for(int i = 0; i < 3; ++i)
	{
		if(!ptr_kernel_available(ki[i])) continue;
		same(ki[i], ptr_matvec_i2(&v, x, ki[i], y, t->rows), sref, y, ref, n, what);
	}
	ptr_packed b3;
	ptr_packed_init(&b3);
	CHECK(ptr_pack_b3b(t, &b3) == PT_OK && ptr_validate(&b3) == PT_OK, "%s: b3b pack", what);
	ptr_b3b_act xb = {0, 0};
	CHECK(ptr_prepare_b3b(x, &xb) == PT_OK, "%s: b3b act", what);
	const ptr_kernel kb[2] = {PTR_K_B3BSCALAR, PTR_K_B3BAVX2};
	for(int i = 0; i < 2; ++i)
	{
		if(!ptr_kernel_available(kb[i])) continue;
		same(kb[i], ptr_matvec_b3b(&b3, x, &xb, kb[i], y, t->rows), sref, y, ref, n, what);
	}
	if(t->rows % PTR_TL3_TILE_ROWS == 0)
	{
		ptr_packed tl;
		ptr_packed_init(&tl);
		CHECK(ptr_pack_tl3(t, &tl) == PT_OK && ptr_validate(&tl) == PT_OK, "%s: tl3 pack", what);
		ptr_tl3_act xt;
		memset(&xt, 0, sizeof xt);
		CHECK(ptr_prepare_tl3(x, &xt) == PT_OK, "%s: tl3 act", what);
		const ptr_kernel kt[2] = {PTR_K_TL3SCALAR, PTR_K_TL3AVX2};
		for(int i = 0; i < 2; ++i)
		{
			if(!ptr_kernel_available(kt[i])) continue;
			same(kt[i], ptr_matvec_tl3(&tl, x, &xt, kt[i], y, t->rows), sref, y, ref, n, what);
		}
		ptr_packed_free(&tl);
		ptr_tl3_act_free(&xt);
	}
	ptr_packed_free(&b3);
	ptr_b3b_act_free(&xb);
	free(ref);
	free(y);
}
static void akm(pt_tensor t, pt_act_row x, const char *what)
{
	all_kernels_match(&t, &x, what);
	pt_tensor_free(&t);
	pt_act_free(&x);
}

static void test_helpers(void)
{
	CHECK(ptr_rshift_rne(5, 1) == 2 && ptr_rshift_rne(7, 1) == 4 && ptr_rshift_rne(-5, 1) == -2 &&
			  ptr_rshift_rne(-7, 1) == -4,
		  "rne ties");
	CHECK(ptr_rshift_rne(6, 2) == 2 && ptr_rshift_rne(-6, 2) == -2 && ptr_rshift_rne(9, 2) == 2, "rne quarters");
	bool ok = true;
	for(unsigned v = 0; v < 256; ++v)
		if(((v * 21846u) >> 16) != v / 3) ok = false;
	CHECK(ok, "mulhi divide-by-3 exact for 0..255");
}

static void test_converter(void)
{
	trng r = trng_seed(7);
	for(int trial = 0; trial < 200; ++trial)
	{
		float w[8], scratch[8];
		int8_t q[8];
		float g;
		for(int i = 0; i < 8; ++i)
			w[i] = trng_normal(&r, 0.0f, 1.0f);
		CHECK(ptr_ternarize_group(w, 8, PTR_FIT_LEAST_SQUARES, PTR_ROUND_HALF_EVEN, 0, 0, scratch, q, &g) == PT_OK,
			  "ls ok");
		double e_ls = 0;
		for(int i = 0; i < 8; ++i)
		{
			const double d = w[i] - (double)g * q[i];
			e_ls += d * d;
		}
		double best = 1e300;
		for(int code = 0; code < 6561; ++code)
		{
			int c = code;
			int8_t qq[8];
			double sw = 0;
			int nz = 0;
			for(int i = 0; i < 8; ++i)
			{
				qq[i] = (int8_t)(c % 3 - 1);
				c /= 3;
				sw += qq[i] * (double)w[i];
				nz += qq[i] != 0;
			}
			const double a = nz ? sw / nz : 0.0;
			double e = 0;
			for(int i = 0; i < 8; ++i)
			{
				const double d = w[i] - a * qq[i];
				e += d * d;
			}
			if(e < best) best = e;
		}
		CHECK(e_ls <= best * (1 + 1e-6) + 1e-12, "least squares optimal (%g vs %g)", e_ls, best);
	}
	{
		float w[2] = {0.5f, -1.5f};
		int8_t q[2];
		float g;
		ptr_ternarize_group(w, 2, PTR_FIT_ABSMEAN, PTR_ROUND_HALF_EVEN, 0, 0, NULL, q, &g);
		CHECK(g == 1.0f && q[0] == 0 && q[1] == -1, "half-even tie to 0");
		ptr_ternarize_group(w, 2, PTR_FIT_ABSMEAN, PTR_ROUND_HALF_AWAY, 0, 0, NULL, q, &g);
		CHECK(q[0] == 1 && q[1] == -1, "half-away tie to 1");
	}
	{
		const size_t n = 20000;
		float *w = (float *)malloc(n * sizeof(float));
		for(size_t i = 0; i < n; ++i)
			w[i] = 0.25f;
		w[0] = 1.75f;
		int8_t *q1 = (int8_t *)malloc(n), *q2 = (int8_t *)malloc(n);
		float g1, g2;
		ptr_ternarize_group(w, n, PTR_FIT_ABSMEAN, PTR_ROUND_STOCHASTIC, 42, 0, NULL, q1, &g1);
		ptr_ternarize_group(w, n, PTR_FIT_ABSMEAN, PTR_ROUND_STOCHASTIC, 42, 0, NULL, q2, &g2);
		CHECK(memcmp(q1, q2, n) == 0 && g1 == g2, "stochastic deterministic for a seed");
		double m = 0;
		for(size_t i = 1; i < n; ++i)
			m += q1[i] * (double)g1;
		m /= (double)(n - 1);
		CHECK(fabs(m - 0.25) < 0.01, "stochastic unbiased (%g)", m);
		free(w);
		free(q1);
		free(q2);
	}
	{
		float w[4] = {1e-40f, -2e-40f, 0.0f, 3e-41f};
		int8_t q[4] = {9, 9, 9, 9};
		float g = 1;
		CHECK(ptr_ternarize_group(w, 4, PTR_FIT_ABSMEAN, PTR_ROUND_HALF_EVEN, 0, 0, NULL, q, &g) == PT_OK &&
				  g == 0.0f && q[0] == 0 && q[1] == 0 && q[3] == 0,
			  "subnormal gamma flushed");
	}
	{
		float w[4] = {FLT_MAX, -FLT_MAX, 1.0f, 0.0f};
		int8_t q[4];
		float g;
		CHECK(ptr_ternarize_group(w, 4, PTR_FIT_ABSMEAN, PTR_ROUND_HALF_EVEN, 0, 0, NULL, q, &g) == PT_OK &&
				  isfinite(g) && q[0] == 1 && q[1] == -1 && q[2] == 0,
			  "huge weights");
	}
	{
		float w[3] = {1.0f, NAN, 2.0f};
		int8_t q[3] = {5, 5, 5};
		float g = 3;
		CHECK(ptr_ternarize_group(w, 3, PTR_FIT_ABSMEAN, PTR_ROUND_HALF_EVEN, 0, 0, NULL, q, &g) == PT_NON_FINITE &&
				  g == 0.0f && q[0] == 0 && q[2] == 0,
			  "NaN refused, safe state");
	}
	{
		int8_t q[2];
		float g;
		float w[2] = {1, 2};
		CHECK(ptr_ternarize_group(w, 2, PTR_FIT_LEAST_SQUARES, PTR_ROUND_HALF_EVEN, 0, 0, NULL, q, &g) ==
				  PT_BAD_ARGUMENT,
			  "ls needs scratch");
		CHECK(ptr_ternarize_group(w, 0, PTR_FIT_ABSMEAN, PTR_ROUND_HALF_EVEN, 0, 0, NULL, q, &g) == PT_BAD_ARGUMENT,
			  "n = 0");
	}
}

static ptr_packed pcopy(const ptr_packed *s)
{
	ptr_packed d = *s;
	d.codes = (uint8_t *)malloc(s->codes_len ? s->codes_len : 1);
	memcpy(d.codes, s->codes, s->codes_len);
	d.scales = (float *)malloc((s->scales_len ? s->scales_len : 1) * sizeof(float));
	memcpy(d.scales, s->scales, s->scales_len * sizeof(float));
	return d;
}

static void test_packings(void)
{
	trng r = trng_seed(11);
	const uint64_t colsv[3] = {128, 256, 640};
	for(int ci = 0; ci < 3; ++ci)
	{
		const uint64_t cols = colsv[ci], rows = 64;
		int8_t *q = rand_trits(&r, (size_t)(rows * cols), 34);
		pt_tensor t = make_i2(q, rows, cols, PT_PER_BLOCK, &r);
		ptr_packed b3, tl;
		ptr_packed_init(&b3);
		ptr_packed_init(&tl);
		CHECK(ptr_pack_b3b(&t, &b3) == PT_OK && ptr_validate(&b3) == PT_OK, "b3b pack %llu", (unsigned long long)cols);
		CHECK(ptr_pack_tl3(&t, &tl) == PT_OK && ptr_validate(&tl) == PT_OK, "tl3 pack %llu", (unsigned long long)cols);
		CHECK(b3.codes_len == rows * cols / 128 * 26, "b3b size");
		CHECK(tl.codes_len == rows / 32 * cols / 128 * 860, "tl3 size");
		int8_t *u = (int8_t *)malloc(cols), *u2 = (int8_t *)malloc(cols);
		bool ok_b = true, ok_t = true, ok_sb = true, ok_si = true;
		for(uint64_t row = 0; row < rows; ++row)
		{
			const int8_t *want = q + row * cols;
			if(ptr_unpack_row(&b3, row, u) != PT_OK || memcmp(u, want, (size_t)cols)) ok_b = false;
			if(ptr_unpack_row(&tl, row, u) != PT_OK || memcmp(u, want, (size_t)cols)) ok_t = false;
			if(ptr_kernel_available(PTR_K_B3BAVX2))
			{
				memset(u2, 7, cols);
				if(ptr_decode_row_b3b_avx2(&b3, row, u2) != PT_OK || memcmp(u2, want, (size_t)cols)) ok_sb = false;
				pt_view v;
				pt_view_of(&t, &v);
				memset(u2, 7, cols);
				if(ptr_decode_row_i2_avx2(&v, row, u2) != PT_OK || memcmp(u2, want, (size_t)cols)) ok_si = false;
			}
		}
		CHECK(ok_b, "b3b round trip");
		CHECK(ok_t, "tl3 round trip");
		CHECK(ok_sb, "b3b AVX2 decode");
		CHECK(ok_si, "i2 AVX2 decode");
		{
			ptr_packed bad = pcopy(&b3);
			bad.codes[3] = 243;
			CHECK(ptr_validate(&bad) == PT_BAD_CODE, "b3b byte 243");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&b3);
			bad.codes[24] = 0;
			CHECK(ptr_validate(&bad) == PT_BAD_CODE, "b3b pad weight non-zero");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&b3);
			bad.codes[25] = (uint8_t)(bad.codes[25] + 81);
			CHECK(ptr_validate(&bad) == PT_BAD_CODE, "b3b pad weight +1");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&b3);
			bad.codes_len--;
			CHECK(ptr_validate(&bad) == PT_BAD_ARGUMENT, "b3b short");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&b3);
			bad.scales[0] = -1.0f;
			CHECK(ptr_validate(&bad) == PT_BAD_SCALE, "b3b negative scale");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&b3);
			bad.scales[0] = 1e-40f;
			CHECK(ptr_validate(&bad) == PT_BAD_SCALE, "b3b subnormal scale (review 2026-11-16)");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&tl);
			bad.codes[0] = (uint8_t)((bad.codes[0] & 0xF0) | 14);
			CHECK(ptr_validate(&bad) == PT_BAD_CODE, "tl3 index 14");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&tl);
			bad.codes[0] = (uint8_t)((bad.codes[0] & 0xF0) | 13);
			bad.codes[16] |= 1;
			CHECK(ptr_validate(&bad) == PT_BAD_CODE, "tl3 negative zero");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&tl);
			const size_t off = (size_t)(42 * 20);
			bad.codes[off] = (uint8_t)((bad.codes[off] & 0xF0) | 0);
			CHECK(ptr_validate(&bad) == PT_BAD_CODE, "tl3 pad weight non-zero");
			ptr_packed_free(&bad);
		}
		{
			ptr_packed bad = pcopy(&tl);
			bad.rows = 48;
			CHECK(ptr_validate(&bad) != PT_OK, "tl3 rows not tile multiple");
			ptr_packed_free(&bad);
		}
		free(u);
		free(u2);
		free(q);
		pt_tensor_free(&t);
		ptr_packed_free(&b3);
		ptr_packed_free(&tl);
	}
	{
		trng r2 = trng_seed(3);
		int8_t *q = rand_trits(&r2, 40 * 128, 34);
		pt_tensor t = make_i2(q, 40, 128, PT_PER_TENSOR, &r2);
		ptr_packed tl;
		ptr_packed_init(&tl);
		CHECK(ptr_pack_tl3(&t, &tl) == PT_BAD_ARGUMENT, "tl3 refuses 40 rows");
		free(q);
		pt_tensor_free(&t);
	}
}

static void test_kernels_random(void)
{
	trng r = trng_seed(5);
	const uint64_t widths[] = {128, 256, 384, 2560, 4096, 6912, 16384};
	const pt_scale_mode ms[2] = {PT_PER_TENSOR, PT_PER_BLOCK};
	const int zps[3] = {0, 34, 90};
	for(int wi = 0; wi < 7; ++wi)
		for(int mi = 0; mi < 2; ++mi)
			for(int zi = 0; zi < 3; ++zi)
			{
				const uint64_t cols = widths[wi];
				const uint64_t rows = cols >= 6912 ? 32 : 64;
				int8_t *q = rand_trits(&r, (size_t)(rows * cols), zps[zi]);
				pt_tensor t = make_i2(q, rows, cols, ms[mi], &r);
				pt_act_row x = rand_act(&r, cols);
				char what[96];
				snprintf(what, sizeof what, "random %llu mode %d zeros %d%%", (unsigned long long)cols, (int)ms[mi],
						 zps[zi]);
				akm(t, x, what);
				free(q);
			}
	{
		int8_t *q = rand_trits(&r, 5 * 256, 34);
		pt_tensor t = make_i2(q, 5, 256, PT_PER_BLOCK, &r);
		akm(t, rand_act(&r, 256), "5 rows");
		free(q);
	}
}

static void test_kernels_adversarial(void)
{
	trng r = trng_seed(9);
	const uint64_t rows = 32, cols = 4096;
	const int poss[3] = {0, 63, 127};
	for(int pi = 0; pi < 3; ++pi)
	{
		const int pos = poss[pi];
		float *xf = (float *)malloc(cols * sizeof(float));
		for(uint64_t i = 0; i < cols; ++i)
			xf[i] = trng_normal(&r, 0.0f, 0.01f);
		for(uint64_t b = 0; b < cols / 128; ++b)
			xf[b * 128 + (uint64_t)pos] = (b % 2 ? -1.0f : 1.0f) * 1000.0f;
		int8_t *q = rand_trits(&r, (size_t)(rows * cols), 34);
		char what[64];
		snprintf(what, sizeof what, "outlier at %d", pos);
		akm(make_i2(q, rows, cols, PT_PER_BLOCK, &r), act_from(xf, cols), what);
		akm(make_i2(q, rows, cols, PT_PER_TENSOR, &r), act_from(xf, cols), what);
		free(xf);
		free(q);
	}
	{
		const size_t n = (size_t)(rows * cols);
		int8_t *q = (int8_t *)malloc(n);
		for(size_t i = 0; i < n; ++i)
			q[i] = (i % 2) ? -1 : 1;
		float *c = (float *)malloc(cols * sizeof(float)), *alt = (float *)malloc(cols * sizeof(float));
		for(size_t i = 0; i < cols; ++i)
		{
			c[i] = 1.0f;
			alt[i] = (i % 2) ? -1.0f : 1.0f;
		}
		const pt_scale_mode ms[2] = {PT_PER_TENSOR, PT_PER_BLOCK};
		for(int mi = 0; mi < 2; ++mi)
		{
			pt_tensor t = make_i2(q, rows, cols, ms[mi], &r);
			pt_act_row x1 = act_from(c, cols), x2 = act_from(alt, cols);
			all_kernels_match(&t, &x1, "alternating vs constant");
			all_kernels_match(&t, &x2, "alternating vs alternating");
			pt_tensor_free(&t);
			pt_act_free(&x1);
			pt_act_free(&x2);
		}
		pt_tensor t = make_i2(q, rows, cols, PT_PER_TENSOR, &r);
		pt_view v;
		pt_view_of(&t, &v);
		pt_act_row xa = act_from(alt, cols);
		float y[32];
		ptr_matvec_i2(&v, &xa, PTR_K_I2SCALAR, y, rows);
		const float expect = ((float)(int32_t)(127 * cols) * t.scales[0]) * xa.scale;
		CHECK(y[0] == expect, "maximal sum exact (%g vs %g)", (double)y[0], (double)expect);
		pt_tensor_free(&t);
		pt_act_free(&xa);
		free(q);
		free(c);
		free(alt);
	}
	for(int s = 1; s >= -1; s -= 2)
	{
		const size_t n = (size_t)(rows * cols);
		int8_t *q = (int8_t *)malloc(n);
		memset(q, (int8_t)s, n);
		float *xf = (float *)malloc(cols * sizeof(float));
		for(uint64_t i = 0; i < cols; ++i)
			xf[i] = 5.0f;
		akm(make_i2(q, rows, cols, PT_PER_BLOCK, &r), act_from(xf, cols), s > 0 ? "all +1" : "all -1");
		free(q);
		free(xf);
	}
	{
		int8_t *q = rand_trits(&r, (size_t)(rows * cols), 34);
		pt_tensor t = make_i2(q, rows, cols, PT_PER_BLOCK, &r);
		for(size_t i = 0; i < t.scales_len; ++i)
			t.scales[i] = (i % 3 == 0) ? FLT_MIN : (i % 3 == 1 ? 1e30f : 1.0f);
		pt_act_row x = rand_act(&r, cols);
		all_kernels_match(&t, &x, "mixed extreme gammas");
		for(size_t i = 0; i < t.scales_len; ++i)
			t.scales[i] = FLT_MIN;
		all_kernels_match(&t, &x, "all FLT_MIN gammas");
		for(size_t i = 0; i < t.scales_len; ++i)
			t.scales[i] = 3e38f;
		float *xf = (float *)malloc(cols * sizeof(float));
		for(uint64_t i = 0; i < cols; ++i)
			xf[i] = 1e30f;
		pt_act_row xb = act_from(xf, cols);
		all_kernels_match(&t, &xb, "overflowing gammas");
		pt_view v;
		pt_view_of(&t, &v);
		float y[32];
		for(int i = 0; i < 32; ++i)
			y[i] = 1.0f;
		const pt_status st = ptr_matvec_i2(&v, &xb, PTR_K_I2SCALAR, y, rows);
		bool zeros = true;
		for(int i = 0; i < 32; ++i)
			if(y[i] != 0.0f) zeros = false;
		CHECK(st == PT_NON_FINITE && zeros, "overflow reported and zeroed (%s)", pt_status_name(st));
		free(q);
		free(xf);
		pt_tensor_free(&t);
		pt_act_free(&x);
		pt_act_free(&xb);
	}
	{
		int8_t *q = rand_trits(&r, (size_t)(rows * cols), 34);
		for(uint64_t row = 0; row < rows; ++row)
			for(uint64_t b = 0; b < cols / 128; b += 2)
				memset(q + row * cols + b * 128, 0, 128);
		akm(make_i2(q, rows, cols, PT_PER_BLOCK, &r), rand_act(&r, cols), "half the blocks zero");
		free(q);
	}
	{
		int8_t *q = rand_trits(&r, (size_t)(rows * 256), 34);
		pt_tensor t = make_i2(q, rows, 256, PT_PER_BLOCK, &r);
		pt_view v;
		pt_view_of(&t, &v);
		pt_act_row x = rand_act(&r, 512);
		float y[32];
		for(int i = 0; i < 32; ++i)
			y[i] = 1.0f;
		CHECK(ptr_matvec_i2(&v, &x, PTR_K_I2SCALAR, y, rows) == PT_BAD_ARGUMENT && y[0] == 0.0f, "i2 mismatch");
		ptr_packed b3;
		ptr_packed_init(&b3);
		ptr_pack_b3b(&t, &b3);
		ptr_b3b_act xb = {0, 0};
		ptr_prepare_b3b(&x, &xb);
		for(int i = 0; i < 32; ++i)
			y[i] = 1.0f;
		CHECK(ptr_matvec_b3b(&b3, &x, &xb, PTR_K_B3BSCALAR, y, rows) == PT_BAD_ARGUMENT && y[0] == 0.0f,
			  "b3b mismatch");
		ptr_packed tl;
		ptr_packed_init(&tl);
		ptr_pack_tl3(&t, &tl);
		ptr_tl3_act xt;
		memset(&xt, 0, sizeof xt);
		ptr_prepare_tl3(&x, &xt);
		for(int i = 0; i < 32; ++i)
			y[i] = 1.0f;
		CHECK(ptr_matvec_tl3(&tl, &x, &xt, PTR_K_TL3SCALAR, y, rows) == PT_BAD_ARGUMENT && y[0] == 0.0f,
			  "tl3 mismatch");
		free(q);
		pt_tensor_free(&t);
		pt_act_free(&x);
		ptr_packed_free(&b3);
		ptr_b3b_act_free(&xb);
		ptr_packed_free(&tl);
		ptr_tl3_act_free(&xt);
	}
}

static int64_t sum_u32(const uint32_t *p, size_t n)
{
	int64_t s = 0;
	for(size_t i = 0; i < n; ++i)
		s += p[i];
	return s;
}

static void test_softmax(void)
{
	const double limit[3] = {1.4e-3, 3.0e-5, 8.0e-5};
	const ptr_exp2 ms[3] = {PTR_EXP2_TABLE256, PTR_EXP2_TABLE64LERP, PTR_EXP2_POLY3};
	for(int mi = 0; mi < 3; ++mi)
	{
		const ptr_exp2 m = ms[mi];
		double worst = 0;
		bool mono = true;
		uint32_t prev = 0;
		for(uint32_t f = 0; f < 65536; ++f)
		{
			const uint32_t v = ptr_exp2_frac_q30(f, m);
			const double e = fabs((double)v / 1073741824.0 / exp2((double)f / 65536.0) - 1.0);
			worst = dmax(worst, e);
			if(m != PTR_EXP2_TABLE256 && v < prev) mono = false;
			prev = v;
		}
		CHECK(worst < limit[(int)m], "%s max rel error %g", ptr_exp2_name(m), worst);
		CHECK(mono, "%s monotone", ptr_exp2_name(m));
	}
	trng r = trng_seed(13);
	const size_t ns[4] = {1, 7, 128, 4096};
	for(int ni = 0; ni < 4; ++ni)
	{
		const size_t n = ns[ni];
		int32_t *z = (int32_t *)malloc(n * sizeof(int32_t));
		for(size_t i = 0; i < n; ++i)
			z[i] = (int32_t)lround((double)trng_normal(&r, 0.0f, 4.0f) * 65536.0);
		uint32_t *p = (uint32_t *)malloc(n * sizeof(uint32_t));
		for(int mi = 0; mi < 3; ++mi)
		{
			CHECK(ptr_softmax_q16(z, n, ms[mi], p) == PT_OK, "softmax ok");
			const int64_t s = sum_u32(p, n);
			CHECK(llabs(s - 65536) <= (int64_t)(n / 2 + 1), "softmax sum %lld n %zu", (long long)s, n);
		}
		free(z);
		free(p);
	}
	{
		int32_t z[4] = {INT32_MAX, INT32_MIN, 0, INT32_MAX};
		uint32_t p[4];
		CHECK(ptr_softmax_q16(z, 4, PTR_EXP2_POLY3, p) == PT_OK && p[0] == 32768 && p[3] == 32768 && p[1] == 0 &&
				  p[2] == 0,
			  "softmax int32 extremes");
	}
	{
		int32_t z[1000];
		uint32_t p[1000];
		for(int i = 0; i < 1000; ++i)
			z[i] = 12345;
		ptr_softmax_q16(z, 1000, PTR_EXP2_TABLE64LERP, p);
		bool eq = true;
		for(int i = 0; i < 1000; ++i)
			if(p[i] != p[0]) eq = false;
		CHECK(eq && (p[0] == 66 || p[0] == 65), "softmax uniform");
	}
	{
		const size_t n = 4096;
		int32_t *z = (int32_t *)malloc(n * sizeof(int32_t));
		trng r2 = trng_seed(19);
		for(size_t i = 0; i < n; ++i)
			z[i] = (int32_t)lround((double)trng_normal(&r2, 0.0f, 3.0f) * 65536.0);
		uint32_t *p = (uint32_t *)malloc(n * sizeof(uint32_t));
		const int obs[3] = {8, 24, 30};
		for(int oi = 0; oi < 3; ++oi)
		{
			const int ob = obs[oi];
			CHECK(ptr_softmax_fixed(z, n, PTR_EXP2_TABLE64LERP, ob, p) == PT_OK, "softmax Q%d", ob);
			const int64_t s = sum_u32(p, n);
			CHECK(llabs(s - ((int64_t)1 << ob)) <= (int64_t)(n / 2 + 1), "softmax Q%d sum", ob);
		}
		CHECK(ptr_softmax_fixed(z, n, PTR_EXP2_POLY3, 31, p) == PT_BAD_ARGUMENT && p[0] == 0, "out_bits 31 refused");
		CHECK(ptr_softmax_fixed(z, n, PTR_EXP2_POLY3, 7, p) == PT_BAD_ARGUMENT, "out_bits 7 refused");
		free(z);
		free(p);
	}
	{
		uint32_t p[2] = {1, 1};
		int32_t z[2] = {0, 0};
		CHECK(ptr_softmax_q16(NULL, 2, PTR_EXP2_POLY3, p) == PT_BAD_ARGUMENT && p[0] == 0, "softmax null");
		CHECK(ptr_softmax_q16(z, 0, PTR_EXP2_POLY3, p) == PT_BAD_ARGUMENT, "softmax n = 0");
	}
}

static void test_rmsnorm(void)
{
	double worst[4] = {0, 0, 0, 0};
	for(uint64_t u = UINT64_C(1) << 30; u < (UINT64_C(1) << 32); u += 4099)
		for(int s = 0; s < 3; ++s)
		{
			const double e =
				fabs((double)ptr_rsqrt_q30((uint32_t)u, s) / 1073741824.0 * sqrt((double)u / 1073741824.0) - 1.0);
			worst[s] = dmax(worst[s], e);
		}
	CHECK(worst[0] < 1.0e-2 && worst[1] < 1.0e-4 && worst[2] < 2.0e-8, "rsqrt steps %g %g %g", worst[0], worst[1],
		  worst[2]);
	{
		const size_t n = PTR_MAX_NORM;
		int16_t *x = (int16_t *)malloc(n * sizeof(int16_t));
		int32_t *y = (int32_t *)malloc(n * sizeof(int32_t));
		for(size_t i = 0; i < n; ++i)
			x[i] = 32767;
		CHECK(ptr_rmsnorm_q16(x, n, 1, y) == PT_OK, "max row ok");
		CHECK(abs(y[0] - 65536) <= 2, "max row normalizes to 1.0 (%d)", y[0]);
		memset(x, 0, n * sizeof(int16_t));
		x[5] = -32767;
		CHECK(ptr_rmsnorm_q16(x, n, 1, y) == PT_OK, "spike ok");
		const double want = -32767.0 / sqrt(32767.0 * 32767.0 / (double)n + 1.0 / 256.0) * 65536.0;
		CHECK(fabs(y[5] - want) <= fabs(want) * 1e-7 + 1, "spike value %d vs %g", y[5], want);
		memset(x, 0, n * sizeof(int16_t));
		CHECK(ptr_rmsnorm_q16(x, n, 1, y) == PT_OK && y[0] == 0, "zero row");
		free(x);
		free(y);
	}
	{
		int16_t x[3] = {1, INT16_MIN, 2};
		int32_t y[3] = {9, 9, 9};
		CHECK(ptr_rmsnorm_q16(x, 3, 256, y) == PT_BAD_ARGUMENT && y[0] == 0 && y[2] == 0, "-32768 refused, zeroed");
		CHECK(ptr_rmsnorm_q16(x, 0, 256, y) == PT_BAD_ARGUMENT, "n = 0");
		CHECK(ptr_rmsnorm_q16(x, 1, 0, y) == PT_BAD_ARGUMENT, "eps = 0");
		CHECK(ptr_rmsnorm_q16(x, PTR_MAX_NORM + 1, 256, y) == PT_BAD_ARGUMENT, "n too large");
	}
	trng r = trng_seed(17);
	double worst_rel = 0;
	int bad = 0;
	for(int trial = 0; trial < 50; ++trial)
	{
		const size_t n = 2560;
		const double sigma = exp2((double)(trial % 14));
		int16_t x[2560];
		int32_t y[2560];
		for(size_t i = 0; i < n; ++i)
		{
			double v = round((double)trng_normal(&r, 0.0f, 1.0f) * sigma);
			if(v > 32767.0) v = 32767.0;
			if(v < -32767.0) v = -32767.0;
			x[i] = (int16_t)v;
		}
		ptr_rmsnorm_q16(x, n, 1, y);
		double ss = 0;
		for(size_t i = 0; i < n; ++i)
			ss += (double)x[i] * x[i];
		const double rs = 1.0 / sqrt(ss / (double)n + 1.0 / 256.0);
		for(size_t i = 0; i < n; ++i)
		{
			const double want = (double)x[i] * rs * 65536.0;
			const double err = fabs(y[i] - want);
			if(err > 1.0 + 5e-8 * fabs(want)) ++bad;
			if(fabs(want) > 65536) worst_rel = dmax(worst_rel, err / fabs(want));
		}
	}
	CHECK(bad == 0, "rmsnorm vs double: %d outside 1 unit + 5e-8 relative (worst rel above 1.0: %g)", bad, worst_rel);
}

int main(int argc, char **argv)
{
	pchie_utf8_args(&argc, &argv);
	printf("AVX2 kernels %s\n", ptr_kernel_available(PTR_K_I2AVX2SIGNED) ? "available" : "not available (scalar only)");
	test_helpers();
	test_converter();
	test_packings();
	test_kernels_random();
	test_kernels_adversarial();
	test_softmax();
	test_rmsnorm();
	printf("%d passed, %d failed\n", passes, fails);
	return fails ? 1 : 0;
}
