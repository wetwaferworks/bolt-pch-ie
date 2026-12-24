/* Bolt PCHIE (C port) - writes a tiny but complete Gemma 4 GGUF for the runtime parity tests.
 *   make_g4_fixture OUT.gguf [--add-bos] [--mutate N]   (N = 1..22: loader variants; 21 is an unchanged valid control)
 *   make_g4_fixture OUT.gguf --hemi DIR   d_ple 128, plus a PTN1 ternary folder (manifest.tsv) in DIR for the
 *                                         seven tail slots of layer 3, for pchie_hemispheres --tail-from 3
 * 4 layers (sliding, global, sliding, global; the last two share the KV of the first two), d_model 256,
 * d_ff 512, d_ple 32, 2 query heads over 1 KV head, head 32 (sliding, 16 rotated dims) and 64 (global,
 * frequency factors including "off" entries), window 8, 384 embedding rows. The linear weights mix every
 * type the runtime reads (Q4_K, Q6_K, Q8_0, BF16) with deterministic pseudo-random contents. The
 * tokenizer has control, unknown, unused and user-defined specials, all 256 byte pieces, multi-byte
 * pieces, a duplicate piece and BPE merges, including one that would build a special.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/common.h"
#include "pchie_c/g4_kernels.h"
#include "pchie_c/sha256.h"
#include "pchie/pchie_ternary_convert.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int mut = 0; /* --mutate N: a loader variant; 21 is a valid control */
static uint64_t rng = 0x243F6A8885A308D3ull;
static uint64_t next64(void)
{ /* splitmix64 */
	uint64_t z = (rng += 0x9E3779B97F4A7C15ull);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}
static float unif(float lo, float hi)
{
	return lo + (hi - lo) * (float)((double)(next64() >> 11) / 9007199254740992.0);
}
static uint16_t f32_to_f16(float f)
{ /* round to nearest even, finite small values only */
	uint32_t u;
	memcpy(&u, &f, 4);
	const uint32_t sign = (u >> 16) & 0x8000u;
	int32_t e = (int32_t)((u >> 23) & 0xFF) - 127 + 15;
	uint32_t m = u & 0x7FFFFFu;
	if(e <= 0) return (uint16_t)sign;
	uint32_t h = ((uint32_t)e << 10) | (m >> 13);
	const uint32_t rest = m & 0x1FFFu;
	if(rest > 0x1000u || (rest == 0x1000u && (h & 1u))) h++;
	return (uint16_t)(sign | h);
}
static uint16_t f32_to_bf16(float f)
{
	uint32_t u;
	memcpy(&u, &f, 4);
	u += 0x7FFFu + ((u >> 16) & 1u);
	return (uint16_t)(u >> 16);
}

/* ---- the byte image */
static pchie_buf B;
static void put(const void *p, size_t n)
{
	if(!pchie_buf_append(&B, p, n))
	{
		fprintf(stderr, "out of memory\n");
		exit(1);
	}
}
static void put_u32(uint32_t v) { put(&v, 4); }
static void put_u64(uint64_t v) { put(&v, 8); }
static void put_str(const char *s, size_t n)
{
	put_u64(n);
	put(s, n);
}
static void put_cstr(const char *s) { put_str(s, strlen(s)); }
static void kv_f64(const char *k, double v)
{
	put_cstr(k);
	put_u32(12);
	put(&v, 8);
}
static void kv_u32(const char *k, uint32_t v)
{
	put_cstr(k);
	put_u32(4);
	put_u32(v);
}

/* ---- tensors */
typedef struct tensor
{
	char name[64];
	uint64_t ne0, ne1;
	int nd;
	uint32_t type;
	uint8_t *data;
	size_t bytes;
	int kind; /* 0 weight, 1 norm (around 1), 2 rope freqs, 3 output scale */
} tensor;
static tensor T[128];
static int NT = 0;

static void fill_weight(tensor *t)
{
	const size_t n = (size_t)t->ne0 * t->ne1;
	switch(t->type)
	{
	case 0:
	{
		float *f = (float *)(void *)t->data;
		for(size_t i = 0; i < n; ++i)
		{
			if(t->kind == 1)
				f[i] = unif(0.75f, 1.25f);
			else if(t->kind == 3)
				f[i] = unif(0.6f, 0.95f);
			else if(t->kind == 2)
				f[i] = (mut == 10 && i == 2) ? 0.0f : (i % 4 == 3) ? 1e30f : unif(1.0f, 4.0f);
			else
				f[i] = unif(-0.1f, 0.1f);
		}
		break;
	}
	case 30:
	{
		uint16_t *h = (uint16_t *)(void *)t->data;
		for(size_t i = 0; i < n; ++i)
			h[i] = f32_to_bf16(unif(-0.12f, 0.12f));
		break;
	}
	case 8:
	{
		pchie_block_q8_0w *b = (pchie_block_q8_0w *)(void *)t->data;
		for(size_t k = 0; k < n / 32; ++k)
		{
			b[k].d_fp16 = f32_to_f16(unif(0.0004f, 0.0012f));
			for(int i = 0; i < 32; ++i)
				b[k].qs[i] = (int8_t)((int)(next64() % 255) - 127);
		}
		break;
	}
	case 12:
	{
		pchie_block_q4_k *b = (pchie_block_q4_k *)(void *)t->data;
		for(size_t k = 0; k < n / 256; ++k)
		{
			b[k].d_fp16 = f32_to_f16(unif(0.0005f, 0.0015f));
			b[k].dmin_fp16 = f32_to_f16(unif(0.0002f, 0.0010f));
			for(int i = 0; i < 12; ++i)
				b[k].scales[i] = (uint8_t)next64();
			for(int i = 0; i < 128; ++i)
				b[k].qs[i] = (uint8_t)next64();
		}
		break;
	}
	case 14:
	{
		pchie_block_q6_k *b = (pchie_block_q6_k *)(void *)t->data;
		for(size_t k = 0; k < n / 256; ++k)
		{
			for(int i = 0; i < 128; ++i)
				b[k].ql[i] = (uint8_t)next64();
			for(int i = 0; i < 64; ++i)
				b[k].qh[i] = (uint8_t)next64();
			for(int i = 0; i < 16; ++i)
				b[k].scales[i] = (int8_t)((int)(next64() % 33) - 16);
			b[k].d_fp16 = f32_to_f16(unif(0.0002f, 0.0006f));
		}
		break;
	}
	}
}
static void add(const char *name, uint64_t ne0, uint64_t ne1, int nd, uint32_t type, int kind)
{
	tensor *t = &T[NT++];
	snprintf(t->name, sizeof t->name, "%s", name);
	t->ne0 = ne0;
	t->ne1 = ne1;
	t->nd = nd;
	t->type = type;
	t->kind = kind;
	const size_t n = (size_t)ne0 * ne1;
	switch(type)
	{
	case 0:
		t->bytes = n * 4;
		break;
	case 30:
		t->bytes = n * 2;
		break;
	case 8:
		t->bytes = n / 32 * 34;
		break;
	case 12:
		t->bytes = n / 256 * 144;
		break;
	case 14:
		t->bytes = n / 256 * 210;
		break;
	}
	t->data = (uint8_t *)calloc(t->bytes, 1);
	if(!t->data) exit(1);
	fill_weight(t);
}

/* ---- vocabulary */
typedef struct tok
{
	char s[24];
	size_t n;
	int type;
} tok;
static tok V[512];
static int NV = 0;
static void vt(const char *s, size_t n, int type)
{
	memcpy(V[NV].s, s, n);
	V[NV].n = n;
	V[NV].type = type;
	NV++;
}
static void vs(const char *s, int type) { vt(s, strlen(s), type); }

/* PTN1 ternary weights for the seven hemisphere tail slots of layer 3 (rows x cols as in the GGUF). */
static bool write_ternary(const char *dir, int D, int FF, int P, int QO)
{
	static const char *const hf[] = {"self_attn.q_proj", "self_attn.o_proj",	 "mlp.gate_proj",		"mlp.up_proj",
									 "mlp.down_proj",	 "per_layer_input_gate", "per_layer_projection"};
	const int rows[] = {QO, D, FF, FF, D, P, D}, cols[] = {D, QO, D, D, FF, D, P};
	char path[4096];
	snprintf(path, sizeof path, "%s/manifest.tsv", dir);
	FILE *m = fopen(path, "wb");
	if(!m)
	{
		fprintf(stderr, "cannot write %s\n", path);
		return false;
	}
	fputs("name\tsha256\tfile\n", m);
	bool ok = true;
	for(int s = 0; ok && s < 7; ++s)
	{
		const size_t R = (size_t)rows[s], C = (size_t)cols[s];
		uint8_t *packed = (uint8_t *)calloc(R * C / 4, 1);
		float *scales = (float *)malloc(sizeof(float) * R * (C / 128));
		int8_t *codes = (int8_t *)malloc(C);
		if(!packed || !scales || !codes) return false;
		for(size_t r = 0; r < R; ++r)
		{
			for(size_t c = 0; c < C; ++c)
				codes[c] = (int8_t)((int)(next64() % 3) - 1);
			ternary_pack_row_i2(codes, C, packed + r * (C / 4));
		}
		for(size_t j = 0; j < R * (C / 128); ++j)
			scales[j] = unif(0.005f, 0.05f);
		ternary_packed_tensor t = {R, C, packed, R * C / 4, scales, R * (C / 128)};
		uint8_t *raw = NULL;
		size_t n = 0;
		char e[256];
		ok = ternary_serialize_ptn1(&t, &raw, &n, e, sizeof e);
		if(!ok) fprintf(stderr, "%s\n", e);
		uint8_t sh[32];
		char hx[65], fn[32];
		if(ok)
		{
			pchie_sha256(raw, n, sh);
			pchie_hex(sh, 32, hx);
			snprintf(fn, sizeof fn, "l3-%d.ptn", s);
			snprintf(path, sizeof path, "%s/%s", dir, fn);
			FILE *p = fopen(path, "wb");
			ok = p && fwrite(raw, 1, n, p) == n;
			if(p) ok = (fclose(p) == 0) && ok;
			fprintf(m, "model.language_model.layers.3.%s.weight\t%s\t%s\n", hf[s], hx, fn);
		}
		free(raw);
		free(packed);
		free(scales);
		free(codes);
	}
	ok = (fclose(m) == 0) && ok;
	if(ok) printf("wrote the layer-3 ternary folder %s\n", dir);
	return ok;
}

int main(int argc, char **argv)
{
	pchie_utf8_args(&argc, &argv);
	if(argc < 2)
	{
		fprintf(stderr, "usage: make_g4_fixture OUT.gguf [--add-bos]\n");
		return 2;
	}
	bool add_bos = false;
	const char *hemi = NULL;
	for(int i = 2; i < argc; ++i)
	{
		if(strcmp(argv[i], "--add-bos") == 0)
			add_bos = true;
		else if(strcmp(argv[i], "--mutate") == 0 && i + 1 < argc)
			mut = atoi(argv[++i]);
		else if(strcmp(argv[i], "--hemi") == 0 && i + 1 < argc)
			hemi = argv[++i];
	}
	enum
	{
		NL = 4,
		D = 256,
		FF = 512,
		HQ = 2,
		HKV = 1,
		HDG = 64,
		HDS = 32
	};
	const int P = hemi ? 128 : 32;
	const uint64_t NV_ROWS = mut == 20 ? 300 : 384;
	const int swa[NL] = {1, 0, 1, 0};
	/* vocabulary: specials, bytes, pieces */
	vs("<pad>", 3);
	vs("<eos>", 3);
	vs("<bos>", 3);
	vs("<unk>", 2);
	vs("<|turn>", 3);
	vs("<turn|>", 3);
	vs("<mask>", 4);
	vs("<unused0>", 5);
	vs("[x]", 4);
	for(int b = 0; b < 256; ++b)
	{
		char s[8];
		snprintf(s, sizeof s, "<0x%02X>", b);
		vs(s, 6);
	}
	static const char *pieces[] = {"\xE2\x96\x81",
								   "a",
								   "e",
								   "i",
								   "o",
								   "u",
								   "t",
								   "h",
								   "n",
								   "s",
								   "r",
								   "l",
								   "y",
								   "k",
								   "w",
								   "x",
								   "d",
								   "N",
								   "S",
								   "E",
								   "W",
								   "P",
								   "U",
								   "\n",
								   ":",
								   ".",
								   ",",
								   "he",
								   "th",
								   "\xE2\x96\x81t",
								   "\xE2\x96\x81th",
								   "\xE2\x96\x81the",
								   "er",
								   "in",
								   "\xE2\x96\x81"
								   "a",
								   "or",
								   "ou",
								   "No",
								   "Nor",
								   "Nort",
								   "North",
								   "So",
								   "Sou",
								   "Sout",
								   "South",
								   "Ea",
								   "Eas",
								   "East",
								   "We",
								   "Wes",
								   "West",
								   "Pi",
								   "Pic",
								   "Pick",
								   "Picku",
								   "Pickup",
								   "Us",
								   "Use",
								   "\xE2\x96\x81North",
								   "\xE2\x96\x81South",
								   "us",
								   "use",
								   "user",
								   "mo",
								   "mod",
								   "mode",
								   "model",
								   "\xE2\x96\x81k",
								   "\xE2\x96\x81ke",
								   "\xE2\x96\x81key",
								   "ke",
								   "key",
								   "\xC3\xA9",
								   "\xE2\x96\x81\xC3\xA9",
								   "\xE2\x82\xAC",
								   "\xF0\x9F\x98\x80",
								   "sk",
								   "sky",
								   "\xE2\x96\x81sky",
								   "bl",
								   "blu",
								   "blue",
								   "\xE2\x96\x81"
								   "blue",
								   "a"};
	for(size_t i = 0; i < sizeof pieces / sizeof pieces[0]; ++i)
		vs(pieces[i], 1);
	static const char *merges[] = {"h e",
								   "t h",
								   "\xE2\x96\x81 t",
								   "\xE2\x96\x81t h",
								   "\xE2\x96\x81th e",
								   "e r",
								   "i n",
								   "\xE2\x96\x81 a",
								   "o r",
								   "o u",
								   "N o",
								   "No r",
								   "Nor t",
								   "Nort h",
								   "S o",
								   "So u",
								   "Sou t",
								   "Sout h",
								   "E a",
								   "Ea s",
								   "Eas t",
								   "W e",
								   "We s",
								   "Wes t",
								   "P i",
								   "Pi c",
								   "Pic k",
								   "Pick u",
								   "Picku p",
								   "U s",
								   "Us e",
								   "\xE2\x96\x81 North",
								   "\xE2\x96\x81 South",
								   "u s",
								   "us e",
								   "use r",
								   "m o",
								   "mo d",
								   "mod e",
								   "mode l",
								   "\xE2\x96\x81 k",
								   "\xE2\x96\x81k e",
								   "\xE2\x96\x81ke y",
								   "k e",
								   "ke y",
								   "\xE2\x96\x81 \xC3\xA9",
								   "s k",
								   "sk y",
								   "\xE2\x96\x81 sky",
								   "b l",
								   "bl u",
								   "blu e",
								   "\xE2\x96\x81 blue",
								   "< m",
								   "<m a",
								   "<ma s",
								   "<mas k",
								   "<mask >",
								   "x y",
								   "e r"};
	const size_t n_merges = sizeof merges / sizeof merges[0];

	/* tensors */
	add("token_embd.weight", D, NV_ROWS, 2, mut == 16 ? 30 : 8, 0);
	add("per_layer_token_embd.weight", NL * P, NV_ROWS, 2, 8, 0);
	add("per_layer_model_proj.weight", D, NL * P, 2, 30, 0);
	add("per_layer_proj_norm.weight", P, 1, 1, 0, 1);
	add("output_norm.weight", D, 1, 1, 0, 1);
	add("rope_freqs.weight", HDG / 2, 1, 1, 0, 2);
	char nm[64];
	for(int l = 0; l < NL; ++l)
	{
		const int hd = swa[l] ? HDS : HDG;
#define W(s, a, b, ty) (snprintf(nm, sizeof nm, "blk.%d.%s.weight", l, s), add(nm, a, b, 2, ty, 0))
#define NRM(s, a, kind) (snprintf(nm, sizeof nm, "blk.%d.%s.weight", l, s), add(nm, a, 1, 1, 0, kind))
		W("attn_q", D, (mut == 7 && l == 1) ? 96 : HQ * hd, l % 2 ? 14 : 12);
		W("attn_output", HQ * hd, D, (l == 0 || l == 3) ? 8 : 30);
		if(l < 2)
		{
			W("attn_k", D, HKV * hd, l ? 8 : 14);
			W("attn_v", D, HKV * hd, l ? 30 : 8);
		}
		W("ffn_gate", D, FF, (mut == 6 && l == 0) ? 1 : 12);
		if(!(mut == 5 && l == 2)) W("ffn_up", D, FF, 14);
		W("ffn_down", FF, D, l == 3 ? 8 : (l % 2 ? 14 : 12));
		W("inp_gate", D, P, l % 2 ? 12 : 8);
		W("proj", P, D, l % 2 ? 8 : 30);
		NRM("attn_norm", D, 1);
		NRM("attn_q_norm", hd, 1);
		if(l < 2) NRM("attn_k_norm", hd, 1);
		NRM("post_attention_norm", D, 1);
		NRM("ffn_norm", D, 1);
		NRM("post_ffw_norm", D, 1);
		NRM("post_norm", D, 1);
		NRM("layer_output_scale", 1, 3);
#undef W
#undef NRM
	}

	/* header + metadata */
	pchie_buf_init(&B);
	put(mut == 2 ? "GGUX" : "GGUF", 4);
	put_u32(mut == 3 ? 2 : 3);
	put_u64((uint64_t)NT);
	const uint64_t nk = 1 + 19 + 1 + 3 + 3 + (add_bos ? 1 : 0) + 1 - (mut == 15 || mut == 19 ? 1 : 0);
	put_u64(nk);
	put_cstr("general.architecture");
	put_u32(8);
	put_cstr(mut == 1 ? "gemma3" : "gemma4");
	kv_u32("gemma4.block_count", NL);
	kv_u32("gemma4.embedding_length", D);
	kv_u32("gemma4.feed_forward_length", FF);
	kv_u32("gemma4.embedding_length_per_layer_input", P);
	kv_u32("gemma4.attention.head_count", mut == 12 ? 3 : HQ);
	kv_u32("gemma4.attention.head_count_kv", mut == 12 ? 2 : HKV);
	kv_u32("gemma4.attention.key_length", HDG);
	kv_u32("gemma4.attention.key_length_swa", HDS);
	kv_u32("gemma4.attention.value_length", mut == 13 ? 32 : HDG);
	kv_u32("gemma4.attention.value_length_swa", HDS);
	kv_u32("gemma4.rope.dimension_count", HDG);
	kv_u32("gemma4.rope.dimension_count_swa", 16);
	kv_u32("gemma4.attention.sliding_window", mut == 22 ? 0 : 8);
	kv_u32("gemma4.attention.shared_kv_layers", mut == 11 ? 4 : 2);
	put_cstr("gemma4.attention.layer_norm_rms_epsilon");
	put_u32(6);
	{
		const float e = mut == 8 ? 0.0f : 1e-6f;
		put(&e, 4);
	}
	if(mut != 19) kv_f64("gemma4.rope.freq_base", 1000000.0);
	kv_f64("gemma4.rope.freq_base_swa", 10000.0);
	kv_f64("gemma4.final_logit_softcapping", 30.0);
	put_cstr("gemma4.attention.sliding_window_pattern");
	put_u32(9);
	put_u32(7); /* bool array */
	put_u64(mut == 9 ? NL - 1 : NL);
	for(int l = 0; l < (mut == 9 ? NL - 1 : NL); ++l)
	{
		const uint8_t v = (uint8_t)swa[l];
		put(&v, 1);
	}
	kv_u32("general.alignment", mut == 17 ? 3 : 32);
	put_cstr("tokenizer.ggml.tokens");
	put_u32(9);
	put_u32(8);
	put_u64((uint64_t)NV);
	for(int i = 0; i < NV; ++i)
		put_str(V[i].s, V[i].n);
	put_cstr("tokenizer.ggml.token_type");
	put_u32(9);
	put_u32(5);
	put_u64((uint64_t)NV);
	for(int i = 0; i < NV; ++i)
		put_u32((uint32_t)V[i].type);
	if(mut != 15)
	{
		put_cstr("tokenizer.ggml.merges");
		put_u32(9);
		put_u32(8);
		put_u64(n_merges);
		for(size_t i = 0; i < n_merges; ++i)
			put_cstr(merges[i]);
	}
	kv_u32("tokenizer.ggml.bos_token_id", mut == 14 ? 999 : 2);
	kv_u32("tokenizer.ggml.eos_token_id", 1);
	kv_u32("tokenizer.ggml.unknown_token_id", 3);
	if(add_bos)
	{
		put_cstr("tokenizer.ggml.add_bos_token");
		put_u32(7);
		const uint8_t one = 1;
		put(&one, 1);
	}
	kv_u32("tokenizer.ggml.padding_token_id", 0);
	/* tensor directory */
	uint64_t off = 0;
	for(int i = 0; i < NT; ++i)
	{
		put_cstr(T[i].name);
		put_u32((uint32_t)T[i].nd);
		put_u64(T[i].ne0);
		if(T[i].nd == 2) put_u64(T[i].ne1);
		put_u32(T[i].type);
		put_u64(off + (mut == 18 && i == 5 ? 4 : 0));
		off += (T[i].bytes + 31) / 32 * 32;
	}
	while(B.len % 32)
		put("", 1);
	for(int i = 0; i < NT; ++i)
	{
		put(T[i].data, T[i].bytes);
		while(B.len % 32)
			put("", 1);
		free(T[i].data);
	}
	if(mut == 4) B.len -= 100;
	FILE *f = fopen(argv[1], "wb");
	if(!f || fwrite(B.data, 1, B.len, f) != B.len || fclose(f) != 0)
	{
		fprintf(stderr, "cannot write %s\n", argv[1]);
		return 1;
	}
	printf("wrote %s: %zu bytes, %d tensors, %d tokens, %zu merges%s\n", argv[1], B.len, NT, NV, n_merges,
		   add_bos ? ", add_bos" : "");
	pchie_buf_free(&B);
	if(hemi && !write_ternary(hemi, D, FF, P, HQ * HDG)) return 1;
	return 0;
}
