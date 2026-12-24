#define _POSIX_C_SOURCE 200809L
/* Bolt PCHIE (C port) - port of tests/pchie_ternary_test.cpp: packing round trips, strict parsing, quantizers,
 * reference math, and every SIMD kernel against the scalar reference, bit for bit. Same checks in the same order.
 * Original implementation: Cortana; architecture: Jaydee Wetwork. */
#include "pchie_c/ternary.h"
#include "test_rng.h"
#include <float.h>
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
static uint32_t bits(float f)
{
	uint32_t u;
	memcpy(&u, &f, 4);
	return u;
}

static int8_t *rand_trits(trng *r, size_t n, int zero_pct)
{
	int8_t *q = (int8_t *)malloc(n ? n : 1);
	for(size_t i = 0; i < n; ++i)
		q[i] = trng_int(r, 0, 99) < zero_pct ? 0 : (trng_int(r, 0, 1) ? 1 : -1);
	return q;
}
static pt_tensor make_tensor(const int8_t *q, uint64_t rows, uint64_t cols, pt_packing p, pt_scale_mode m, trng *r)
{
	pt_tensor t;
	pt_tensor_init(&t);
	t.packing = p;
	t.scale_mode = m;
	t.rows = rows;
	t.cols = cols;
	const uint64_t rb = pt_row_bytes_for(p, cols);
	t.codes_len = (size_t)(rows * rb);
	t.codes = (uint8_t *)calloc(t.codes_len ? t.codes_len : 1, 1);
	for(uint64_t i = 0; i < rows; ++i)
		pt_pack_row(q + i * cols, cols, p, t.codes + i * rb);
	t.scales_len = m == PT_PER_TENSOR ? 1 : (size_t)(rows * cols / PT_BLOCK);
	t.scales = (float *)malloc(t.scales_len * sizeof(float));
	for(size_t i = 0; i < t.scales_len; ++i)
		t.scales[i] = trng_uniform(r, 0.001f, 0.2f);
	return t;
}
static pt_act_row rand_act(trng *r, uint64_t n, float sigma)
{
	float *x = (float *)malloc((size_t)n * sizeof(float));
	for(uint64_t i = 0; i < n; ++i)
		x[i] = trng_normal(r, 0.0f, sigma);
	pt_act_row a;
	pt_act_init(&a);
	pt_quantize_activations(x, n, &a);
	free(x);
	return a;
}
static int64_t idot(const int8_t *q, uint64_t row, uint64_t cols, const pt_act_row *x)
{
	int64_t s = 0;
	for(uint64_t c = 0; c < cols; ++c)
		s += (int64_t)q[row * cols + c] * x->q[c];
	return s;
}
static int tiers_here(pt_tier out[4])
{
	int n = 0;
	const pt_tier all[4] = {PT_SCALAR, PT_SSSE3, PT_AVX2, PT_NEON};
	for(int i = 0; i < 4; ++i)
		if(pt_tier_supported(all[i])) out[n++] = all[i];
	return n;
}
static uint8_t *dup(const uint8_t *p, size_t n, size_t extra)
{
	uint8_t *c = (uint8_t *)calloc(n + extra + 1, 1);
	memcpy(c, p, n);
	return c;
}

static void test_packing(void)
{
	trng r = trng_seed(1);
	const pt_packing ps[2] = {PT_I2, PT_B3};
	const uint64_t colsv[5] = {128, 256, 640, 2560, 6912};
	for(int pi = 0; pi < 2; ++pi)
		for(int ci = 0; ci < 5; ++ci)
		{
			const pt_packing p = ps[pi];
			const uint64_t cols = colsv[ci];
			int8_t *q = rand_trits(&r, cols, 34);
			uint8_t *buf = (uint8_t *)calloc((size_t)pt_row_bytes_for(p, cols), 1);
			int8_t *back = (int8_t *)malloc(cols);
			memset(back, 9, cols);
			CHECK(pt_pack_row(q, cols, p, buf) == PT_OK, "pack");
			CHECK(pt_unpack_row(buf, cols, p, back) == PT_OK && memcmp(back, q, cols) == 0, "round trip p=%d cols=%llu",
				  (int)p, (unsigned long long)cols);
			free(q);
			free(buf);
			free(back);
		}
	int bad = 0;
	for(int b = 0; b < 256; ++b)
	{
		uint8_t row[26];
		memset(row, 121, sizeof row);
		row[0] = (uint8_t)b;
		int8_t q[128];
		const pt_status s = pt_unpack_row(row, 128, PT_B3, q);
		if(b <= 242)
		{
			uint8_t again[26];
			if(s != PT_OK || pt_pack_row(q, 128, PT_B3, again) != PT_OK || again[0] != b) ++bad;
		}
		else if(s != PT_BAD_CODE)
			++bad;
	}
	CHECK(bad == 0, "B3 byte table: %d bad", bad);
	{
		int8_t q[128] = {0};
		uint8_t b[26] = {0};
		pt_pack_row(q, 128, PT_B3, b);
		CHECK(b[25] == 1 + 3 + 9 + 27 + 81, "padding encodes zeros (got %d)", b[25]);
		b[25] = (uint8_t)(1 + 3 + 9 + 27 * 2 + 81);
		CHECK(pt_unpack_row(b, 128, PT_B3, q) == PT_BAD_CODE, "non-zero padding rejected");
	}
	{
		int8_t q[128] = {0};
		uint8_t b[32];
		pt_pack_row(q, 128, PT_I2, b);
		int missed = 0;
		for(int j = 0; j < 32; ++j)
			for(int k = 0; k < 4; ++k)
			{
				uint8_t c[32];
				memcpy(c, b, 32);
				c[j] = (uint8_t)(c[j] | (3 << (2 * k)));
				int8_t o[128];
				if(pt_unpack_row(c, 128, PT_I2, o) != PT_BAD_CODE) ++missed;
				pt_tensor t;
				pt_tensor_init(&t);
				t.rows = 1;
				t.cols = 128;
				float one = 1.0f;
				t.codes = c;
				t.codes_len = 32;
				t.scales = &one;
				t.scales_len = 1;
				pt_view v;
				if(pt_view_of(&t, &v) != PT_BAD_CODE) ++missed;
			}
		CHECK(missed == 0, "code 3 rejected at every position (%d missed)", missed);
	}
	int8_t two[128] = {0};
	two[5] = 2;
	uint8_t sink[32];
	CHECK(pt_pack_row(two, 128, PT_I2, sink) == PT_BAD_CODE, "pack refuses a value outside {-1,0,1}");
	CHECK(pt_row_bytes_for(PT_I2, 100) == 0 && pt_row_bytes_for(PT_I2, 0) == 0, "width not a multiple of 128 refused");
}

static void test_quantizers(void)
{
	float W[128] = {0};
	W[0] = 0.2f;
	W[1] = -0.6f;
	W[2] = 1.0f;
	W[3] = -1.0f;
	pt_tensor t;
	pt_tensor_init(&t);
	CHECK(pt_quantize_absmean(W, 1, 128, PT_PER_TENSOR, PT_I2, &t, NULL) == PT_OK, "absmean ok");
	const double g = (0.2 + 0.6 + 1.0 + 1.0) / 128.0;
	double gs = 0;
	for(int i = 0; i < 128; ++i)
		gs += fabs((double)W[i]);
	CHECK(bits(t.scales[0]) == bits((float)(gs / 128.0)), "gamma = mean|W| (%.9g vs %.9g)", t.scales[0], g);
	int8_t q[128];
	pt_unpack_row(t.codes, 128, PT_I2, q);
	CHECK(q[0] == 1 && q[1] == -1 && q[2] == 1 && q[3] == -1 && q[4] == 0, "absmean codes");
	float T[128] = {0};
	T[0] = 254.0f;
	T[1] = 1.0f;
	T[2] = -1.0f;
	CHECK(pt_quantize_absmean(T, 1, 128, PT_PER_TENSOR, PT_I2, &t, NULL) == PT_OK && t.scales[0] == 2.0f,
		  "tie case gamma 2");
	pt_unpack_row(t.codes, 128, PT_I2, q);
	CHECK(q[0] == 1 && q[1] == 0 && q[2] == 0, "exact +-half rounds to 0 (%d %d %d)", q[0], q[1], q[2]);
	float Z[256] = {0};
	CHECK(pt_quantize_absmean(Z, 2, 128, PT_PER_BLOCK, PT_B3, &t, NULL) == PT_OK && t.scales_len == 2 &&
			  t.scales[0] == 0.0f,
		  "all zero ok");
	W[7] = NAN;
	CHECK(pt_quantize_absmean(W, 1, 128, PT_PER_TENSOR, PT_I2, &t, NULL) == PT_NON_FINITE && t.rows == 0,
		  "NaN weight refused");
	W[7] = INFINITY;
	CHECK(pt_quantize_absmean(W, 1, 128, PT_PER_TENSOR, PT_I2, &t, NULL) == PT_NON_FINITE, "inf weight refused");
	CHECK(pt_quantize_absmean(W, 1, 100, PT_PER_TENSOR, PT_I2, &t, NULL) == PT_BAD_ARGUMENT, "bad width refused");
	pt_limits small = pt_default_limits();
	small.max_rows = 4;
	float big[128 * 8];
	for(int i = 0; i < 128 * 8; ++i)
		big[i] = 0.1f;
	CHECK(pt_quantize_absmean(big, 8, 128, PT_PER_TENSOR, PT_I2, &t, &small) == PT_TOO_LARGE, "row limit");
	float B[256];
	for(int i = 0; i < 128; ++i)
	{
		B[i] = 1.0f;
		B[128 + i] = -3.0f;
	}
	CHECK(pt_quantize_absmean(B, 1, 256, PT_PER_BLOCK, PT_I2, &t, NULL) == PT_OK && t.scales[0] == 1.0f &&
			  t.scales[1] == 3.0f,
		  "per-block gammas");
	pt_tensor_free(&t);

	pt_act_row a;
	pt_act_init(&a);
	float x[256] = {0};
	x[0] = 2.0f;
	x[1] = -1.0f;
	x[2] = 1.0f / 127.0f * 2.0f * 0.5f;
	x[200] = -2.0f;
	CHECK(pt_quantize_activations(x, 256, &a) == PT_OK, "act ok");
	CHECK(a.q[0] == 127 && a.q[200] == -127 && a.q[1] == -64, "act values (%d %d %d)", a.q[0], a.q[200], a.q[1]);
	CHECK(bits(a.scale) == bits(2.0f / 127.0f), "act scale");
	int32_t b0 = 0, b1 = 0;
	for(int i = 0; i < 128; ++i)
	{
		b0 += a.q[i];
		b1 += a.q[128 + i];
	}
	CHECK(a.bsum[0] == b0 && a.bsum[1] == b1, "block sums");
	x[9] = NAN;
	CHECK(pt_quantize_activations(x, 256, &a) == PT_NON_FINITE && a.scale == 0.0f, "NaN activation -> safe zero row");
	bool allz = true;
	for(uint64_t i = 0; i < a.q_len; ++i)
		allz = allz && a.q[i] == 0;
	CHECK(allz, "row zeroed");
	float zx[128] = {0};
	CHECK(pt_quantize_activations(zx, 128, &a) == PT_OK && a.scale == 0.0f, "zero row");
	CHECK(pt_quantize_activations(zx, 127, &a) == PT_BAD_ARGUMENT, "bad length");
	pt_act_free(&a);
}

static void test_format(void)
{
	trng r = trng_seed(7);
	const pt_packing ps[2] = {PT_I2, PT_B3};
	const pt_scale_mode ms[2] = {PT_PER_TENSOR, PT_PER_BLOCK};
	for(int pi = 0; pi < 2; ++pi)
		for(int mi = 0; mi < 2; ++mi)
		{
			const pt_packing p = ps[pi];
			const pt_scale_mode m = ms[mi];
			const uint64_t rows = 5, cols = 384;
			int8_t *q = rand_trits(&r, rows * cols, 34);
			pt_tensor t = make_tensor(q, rows, cols, p, m, &r);
			size_t n_buf = 0;
			uint8_t *buf = pt_serialize(&t, &n_buf);
			pt_view v;
			CHECK(pt_parse(buf, n_buf, NULL, &v) == PT_OK, "parse round trip p=%d m=%d", (int)p, (int)m);
			CHECK(v.rows == rows && v.cols == cols && memcmp(v.codes, t.codes, t.codes_len) == 0, "view matches");
			int trunc_ok = 0;
			for(size_t n = 0; n < n_buf; ++n)
			{
				pt_view w;
				if(pt_parse(buf, n, NULL, &w) == PT_OK) ++trunc_ok;
			}
			CHECK(trunc_ok == 0, "truncations accepted: %d", trunc_ok);
			uint8_t *longer = dup(buf, n_buf, 1);
			pt_view w;
			CHECK(pt_parse(longer, n_buf + 1, NULL, &w) != PT_OK, "trailing byte refused");
			free(longer);
			int accepted = 0;
			uint8_t *c = dup(buf, n_buf, 0);
			for(size_t i = 0; i < 96; ++i)
				for(int bit = 0; bit < 8; ++bit)
				{
					memcpy(c, buf, n_buf);
					c[i] ^= (uint8_t)(1 << bit);
					if(i >= 64 && i < 72) continue;
					pt_view z;
					if(pt_parse(c, n_buf, NULL, &z) == PT_OK) ++accepted;
				}
			CHECK(accepted == 0, "header bit flips accepted: %d", accepted);
			int missed = 0;
			for(size_t i = 96; i < n_buf; i += 7)
			{
				memcpy(c, buf, n_buf);
				c[i] ^= 0x10;
				pt_view z;
				if(pt_parse(c, n_buf, NULL, &z) == PT_OK) ++missed;
			}
			CHECK(missed == 0, "payload changes accepted: %d", missed);
			memcpy(c, buf, n_buf);
			c[64] ^= 1;
			CHECK(pt_parse(c, n_buf, NULL, &w) == PT_BAD_CHECKSUM, "checksum flip");
			free(c);
			pt_limits tiny = pt_default_limits();
			tiny.max_bytes = n_buf - 1;
			CHECK(pt_parse(buf, n_buf, &tiny, &w) == PT_TOO_LARGE, "byte ceiling");
			pt_limits fewrows = pt_default_limits();
			fewrows.max_rows = 4;
			CHECK(pt_parse(buf, n_buf, &fewrows, &w) == PT_TOO_LARGE, "row ceiling");
			free(buf);
			free(q);
			pt_tensor_free(&t);
		}
	trng r2 = trng_seed(3);
	int8_t *q = rand_trits(&r2, 128, 34);
	const float bads[5] = {NAN, INFINITY, -1.0f, FLT_TRUE_MIN, 1e-39f};
	for(int i = 0; i < 5; ++i)
	{
		pt_tensor t = make_tensor(q, 1, 128, PT_I2, PT_PER_TENSOR, &r2);
		t.scales[0] = bads[i];
		size_t n = 0;
		uint8_t *buf = pt_serialize(&t, &n);
		pt_view v;
		CHECK(pt_parse(buf, n, NULL, &v) == PT_BAD_SCALE, "bad scale %g refused", (double)bads[i]);
		free(buf);
		pt_tensor_free(&t);
	}
	pt_tensor t = make_tensor(q, 1, 128, PT_I2, PT_PER_TENSOR, &r2);
	t.codes[3] |= 0xC0;
	size_t n = 0;
	uint8_t *buf = pt_serialize(&t, &n);
	pt_view v;
	CHECK(pt_parse(buf, n, NULL, &v) == PT_BAD_CODE && v.rows == 0, "code 3 refused at parse");
	CHECK(pt_parse(NULL, 100, NULL, &v) == PT_BAD_ARGUMENT, "null buffer");
	free(buf);
	pt_tensor_free(&t);
	free(q);
}

static void test_reference_math(void)
{
	trng r = trng_seed(11);
	const pt_packing ps[2] = {PT_I2, PT_B3};
	const pt_scale_mode ms[2] = {PT_PER_TENSOR, PT_PER_BLOCK};
	for(int mi = 0; mi < 2; ++mi)
		for(int pi = 0; pi < 2; ++pi)
		{
			const pt_scale_mode m = ms[mi];
			const pt_packing p = ps[pi];
			const uint64_t rows = 9, cols = 1280;
			int8_t *q = rand_trits(&r, rows * cols, 34);
			pt_tensor t = make_tensor(q, rows, cols, p, m, &r);
			pt_view v;
			pt_view_of(&t, &v);
			pt_act_row x = rand_act(&r, cols, 1.0f);
			int bad = 0;
			for(uint64_t row = 0; row < rows; ++row)
			{
				const float got = pt_dot_row_reference(&v, row, &x);
				float want;
				if(m == PT_PER_TENSOR)
					want = ((float)(int32_t)idot(q, row, cols, &x) * t.scales[0]) * x.scale;
				else
				{
					float acc = 0.0f;
					for(uint64_t b = 0; b < cols / 128; ++b)
					{
						int32_t s = 0;
						for(uint64_t c = b * 128; c < b * 128 + 128; ++c)
							s += q[row * cols + c] * x.q[c];
						const float pr = (float)s * t.scales[row * (cols / 128) + b];
						acc = acc + pr;
					}
					want = acc * x.scale;
				}
				if(bits(got) != bits(want)) ++bad;
			}
			CHECK(bad == 0, "reference == independent math (m=%d p=%d): %d rows differ", (int)m, (int)p, bad);
			free(q);
			pt_tensor_free(&t);
			pt_act_free(&x);
		}
	const uint64_t rows = 32, cols = 2048;
	float *W = (float *)malloc(rows * cols * sizeof(float));
	for(uint64_t i = 0; i < rows * cols; ++i)
		W[i] = trng_normal(&r, 0.0f, 0.02f);
	pt_tensor t;
	pt_tensor_init(&t);
	pt_quantize_absmean(W, rows, cols, PT_PER_BLOCK, PT_I2, &t, NULL);
	pt_view v;
	pt_view_of(&t, &v);
	float *xf = (float *)malloc(cols * sizeof(float));
	for(uint64_t i = 0; i < cols; ++i)
		xf[i] = trng_normal(&r, 0.0f, 1.0f);
	pt_act_row x;
	pt_act_init(&x);
	pt_quantize_activations(xf, cols, &x);
	double num = 0, den = 0;
	int8_t *qq = (int8_t *)malloc(cols);
	for(uint64_t row = 0; row < rows; ++row)
	{
		pt_unpack_row(t.codes + row * cols / 4, cols, PT_I2, qq);
		double exact = 0;
		for(uint64_t c = 0; c < cols; ++c)
			exact += (double)qq[c] * t.scales[row * 16 + c / 128] * xf[c];
		const double got = pt_dot_row_reference(&v, row, &x);
		num += (got - exact) * (got - exact);
		den += exact * exact;
	}
	CHECK(sqrt(num / den) < 0.02, "int8 activation error small vs dequantized ternary (rel %.4g)", sqrt(num / den));
	free(qq);
	free(W);
	free(xf);
	pt_tensor_free(&t);
	pt_act_free(&x);
}

/* Test-only atomic pool: the real pchie_thread_pool through the dispatcher (workers claim indices with fetch_add). */
static void test_kernels(void)
{
	trng r = trng_seed(2026);
	pt_tier tiers[4];
	const int nt = tiers_here(tiers);
	printf("tiers on this machine:");
	for(int i = 0; i < nt; ++i)
		printf(" %s", pt_tier_name(tiers[i]));
	printf("\n");
	int bad = 0, total = 0;
	const uint64_t colsv[6] = {128, 256, 384, 2560, 6912, 16384};
	const pt_scale_mode ms[2] = {PT_PER_TENSOR, PT_PER_BLOCK};
	for(int ci = 0; ci < 6; ++ci)
		for(int mi = 0; mi < 2; ++mi)
			for(int pattern = 0; pattern < 6; ++pattern)
			{
				const uint64_t cols = colsv[ci], rows = 7;
				const size_t n = (size_t)(rows * cols);
				int8_t *q;
				if(pattern == 0)
					q = rand_trits(&r, n, 34);
				else if(pattern == 5)
					q = rand_trits(&r, n, 90);
				else
				{
					q = (int8_t *)malloc(n);
					for(size_t i = 0; i < n; ++i)
						q[i] = pattern == 1 ? 1 : pattern == 2 ? -1 : pattern == 3 ? 0 : ((i & 1) ? 1 : -1);
				}
				pt_tensor t = make_tensor(q, rows, cols, PT_I2, ms[mi], &r);
				pt_view v;
				pt_view_of(&t, &v);
				pt_act_row x = rand_act(&r, cols, 1.0f);
				if(pattern == 1 || pattern == 2)
				{
					for(uint64_t i = 0; i < x.q_len; ++i)
						x.q[i] = 127;
					for(uint64_t i = 0; i < x.bsum_len; ++i)
						x.bsum[i] = 127 * 128;
				}
				if(pattern == 4)
				{
					for(uint64_t i = 0; i < x.q_len; ++i)
						x.q[i] = (i & 1) ? -127 : 127;
					for(uint64_t i = 0; i < x.bsum_len; ++i)
						x.bsum[i] = 0;
				}
				for(uint64_t row = 0; row < rows; ++row)
				{
					const float ref = pt_dot_row_reference(&v, row, &x);
					for(int ti = 0; ti < nt; ++ti)
					{
						++total;
						if(bits(pt_dot_row(&v, row, &x, tiers[ti])) != bits(ref))
						{
							++bad;
							if(bad < 5)
								printf("  mismatch tier %s cols %llu pattern %d\n", pt_tier_name(tiers[ti]),
									   (unsigned long long)cols, pattern);
						}
					}
				}
				free(q);
				pt_tensor_free(&t);
				pt_act_free(&x);
			}
	CHECK(bad == 0, "every kernel == reference bit for bit (%d of %d differ)", bad, total);
	{
		const uint64_t cols = PT_HARD_MAX_COLS;
		int8_t *q = (int8_t *)malloc(cols);
		memset(q, 1, cols);
		pt_tensor t;
		pt_tensor_init(&t);
		t.rows = 1;
		t.cols = cols;
		t.codes_len = cols / 4;
		t.codes = (uint8_t *)malloc(t.codes_len);
		pt_pack_row(q, cols, PT_I2, t.codes);
		t.scales_len = 1;
		t.scales = (float *)malloc(sizeof(float));
		t.scales[0] = 1.0f;
		pt_view v;
		CHECK(pt_view_of(&t, &v) == PT_OK, "max width view");
		pt_act_row x;
		pt_act_init(&x);
		x.n = cols;
		x.q_len = cols;
		x.bsum_len = cols / 128;
		x.q = (int8_t *)malloc(cols);
		memset(x.q, 127, cols);
		x.bsum = (int32_t *)malloc(x.bsum_len * sizeof(int32_t));
		for(uint64_t i = 0; i < x.bsum_len; ++i)
			x.bsum[i] = 127 * 128;
		x.scale = 1.0f;
		const float want = (float)((int32_t)127 * (int32_t)cols);
		int okc = 0;
		for(int ti = 0; ti < nt; ++ti)
			okc += bits(pt_dot_row(&v, 0, &x, tiers[ti])) == bits(want);
		CHECK(okc == nt && bits(pt_dot_row_reference(&v, 0, &x)) == bits(want), "max width exact on every tier");
		free(q);
		pt_tensor_free(&t);
		pt_act_free(&x);
	}
	{
		const uint64_t rows = 333, cols = 2560;
		int8_t *q = rand_trits(&r, rows * cols, 34);
		pt_tensor t = make_tensor(q, rows, cols, PT_I2, PT_PER_BLOCK, &r);
		pt_view v;
		pt_view_of(&t, &v);
		pt_act_row x = rand_act(&r, cols, 1.0f);
		float *y0 = (float *)calloc(rows, sizeof(float)), *y = (float *)calloc(rows, sizeof(float));
		CHECK(pt_matvec(&v, &x, y0, rows, PT_SCALAR, NULL) == PT_OK, "matvec serial");
		int diff = 0;
		const int ths[4] = {1, 2, 4, 12};
		for(int ti = 0; ti < nt; ++ti)
			for(int hi = 0; hi < 4; ++hi)
			{
				pchie_thread_pool *pool = pchie_thread_pool_new(ths[hi]);
				pchie_dispatcher d = pchie_pool_dispatcher(pool);
				for(uint64_t i = 0; i < rows; ++i)
					y[i] = -1.0f;
				pt_matvec(&v, &x, y, rows, tiers[ti], &d);
				for(uint64_t i = 0; i < rows; ++i)
					diff += bits(y[i]) != bits(y0[i]);
				pchie_thread_pool_free(pool);
			}
		CHECK(diff == 0, "matvec identical across tiers and thread counts (%d diffs)", diff);
		float *yb = (float *)malloc((rows + 1) * sizeof(float));
		for(uint64_t i = 0; i <= rows; ++i)
			yb[i] = 5.0f;
		CHECK(pt_matvec(&v, &x, yb, rows + 1, PT_SCALAR, NULL) == PT_BAD_ARGUMENT && yb[0] == 0.0f,
			  "shape mismatch -> zeros");
		pt_tensor b3;
		pt_tensor_init(&b3);
		CHECK(pt_transcode(&t, PT_B3, &b3) == PT_OK, "transcode to B3");
		pt_tensor back;
		pt_tensor_init(&back);
		CHECK(pt_transcode(&b3, PT_I2, &back) == PT_OK && back.codes_len == t.codes_len &&
				  memcmp(back.codes, t.codes, t.codes_len) == 0,
			  "B3 -> I2 round trip");
		pt_view vb;
		pt_view_of(&b3, &vb);
		float *yb3 = (float *)calloc(rows, sizeof(float));
		pt_matvec(&vb, &x, yb3, rows, pt_detect_tier(), NULL);
		int d3 = 0;
		for(uint64_t i = 0; i < rows; ++i)
			d3 += bits(yb3[i]) != bits(y0[i]);
		CHECK(d3 == 0, "B3 reference == I2 (%d diffs)", d3);
		printf("bytes per weight: I2 %.3f, B3 %.3f\n", (double)t.codes_len * 8 / (double)(rows * cols),
			   (double)b3.codes_len * 8 / (double)(rows * cols));
		free(q);
		free(y0);
		free(y);
		free(yb);
		free(yb3);
		pt_tensor_free(&t);
		pt_tensor_free(&b3);
		pt_tensor_free(&back);
		pt_act_free(&x);
	}
}

static void test_edge_scales(void)
{
	trng r = trng_seed(21);
	const size_t N = 32 * 256;
	float *W = (float *)malloc(N * sizeof(float));
	for(size_t i = 0; i < N; ++i)
		W[i] = trng_normal(&r, 0.0f, 1.0f) * 1e-41f;
	pt_tensor t;
	pt_tensor_init(&t);
	CHECK(pt_quantize_absmean(W, 32, 256, PT_PER_BLOCK, PT_I2, &t, NULL) == PT_OK, "tiny weights quantize");
	bool zero = true;
	for(size_t i = 0; i < t.scales_len; ++i)
		if(t.scales[i] != 0.0f) zero = false;
	int8_t q[256];
	bool codes0 = true;
	for(uint64_t i = 0; i < t.rows; ++i)
	{
		pt_unpack_row(t.codes + i * pt_tensor_row_bytes(&t), 256, PT_I2, q);
		for(int k = 0; k < 256; ++k)
			if(q[k]) codes0 = false;
	}
	CHECK(zero && codes0, "subnormal gammas flushed to exact zero groups");
	for(size_t i = 0; i < N; ++i)
		W[i] = trng_normal(&r, 0.0f, 1.0f) * (i < 256 ? 1e-41f : 0.02f);
	CHECK(pt_quantize_absmean(W, 32, 256, PT_PER_BLOCK, PT_I2, &t, NULL) == PT_OK && t.scales[0] == 0.0f &&
			  t.scales[1] == 0.0f && t.scales[2] > 0.0f,
		  "only the tiny blocks flush");
	pt_tensor_free(&t);
	int8_t *qq = rand_trits(&r, N, 34);
	pt_tier tiers[4];
	const int nt = tiers_here(tiers);
	const pt_scale_mode ms[2] = {PT_PER_TENSOR, PT_PER_BLOCK};
	for(int mi = 0; mi < 2; ++mi)
	{
		pt_tensor h = make_tensor(qq, 32, 256, PT_I2, ms[mi], &r);
		for(size_t i = 0; i < h.scales_len; ++i)
			h.scales[i] = 3e38f;
		pt_view v;
		CHECK(pt_view_of(&h, &v) == PT_OK, "huge finite scales are valid");
		float xf[256];
		for(int i = 0; i < 256; ++i)
			xf[i] = 1.0f;
		pt_act_row x;
		pt_act_init(&x);
		pt_quantize_activations(xf, 256, &x);
		for(int ti = 0; ti < nt; ++ti)
		{
			float y[32];
			for(int i = 0; i < 32; ++i)
				y[i] = 1.0f;
			const pt_status st = pt_matvec(&v, &x, y, 32, tiers[ti], NULL);
			bool zeros = true;
			for(int i = 0; i < 32; ++i)
				if(y[i] != 0.0f) zeros = false;
			CHECK(st == PT_NON_FINITE && zeros, "overflow reported and zeroed, tier %s mode %d",
				  pt_tier_name(tiers[ti]), (int)ms[mi]);
		}
		for(size_t i = 0; i < h.scales_len; ++i)
			h.scales[i] = 1e30f;
		pt_view_of(&h, &v);
		float y[32];
		CHECK(pt_matvec(&v, &x, y, 32, PT_SCALAR, NULL) == PT_OK && isfinite(y[0]), "1e30 scales ok");
		pt_tensor_free(&h);
		pt_act_free(&x);
	}
	free(W);
	free(qq);
}

static void set_tier_env(const char *v)
{
#if defined(_WIN32)
	_putenv_s("PCHIE_TERNARY_TIER", v);
#else
	if(*v)
		setenv("PCHIE_TERNARY_TIER", v, 1);
	else
		unsetenv("PCHIE_TERNARY_TIER");
#endif
}

static void test_dispatch(void)
{
	const pt_tier best = pt_detect_tier();
	printf("detected tier: %s\n", pt_tier_name(best));
	CHECK(pt_tier_supported(best), "detected tier is supported");
	set_tier_env("scalar");
	CHECK(pt_detect_tier() == PT_SCALAR, "override lowers to scalar");
	set_tier_env("neon");
	const pt_tier t2 = pt_detect_tier();
	CHECK(pt_tier_supported(t2), "override to an unsupported tier is ignored (%s)", pt_tier_name(t2));
	set_tier_env("");
}

int main(int argc, char **argv)
{
	pchie_utf8_args(&argc, &argv);
	test_packing();
	test_quantizers();
	test_format();
	test_reference_math();
	test_kernels();
	test_edge_scales();
	test_dispatch();
	printf("pchie_ternary_test: %d PASS / %d FAIL\n", passes, fails);
	return fails == 0 ? 0 : 1;
}
