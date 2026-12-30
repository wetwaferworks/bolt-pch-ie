/* E-006 fixture: pet journal torn-tail repair preserves before truncating.
 * The seating helpers below are copied from tests/test_pet_session.c (the
 * stub interpreter and synthetic pack writer) so this fixture drives the
 * real session load path. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/pet_session.h"
#include "pchie_c/sha256.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "pchie_c/posix_compat.h"

static const char *tmp_root(void)
{
	const char *t = getenv("TMPDIR");
	return t && *t ? t : "/tmp";
}

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[E-006] %-74s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

static uint64_t fnv1a(uint64_t h, const void *data, size_t n)
{
	const uint8_t *b = data;
	for(size_t i = 0; i < n; ++i)
	{
		h ^= b[i];
		h *= 1099511628211ull;
	}
	return h;
}
static uint64_t fnv_u32le(uint64_t h, uint32_t v)
{
	const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
	return fnv1a(h, b, 4);
}
static void w32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}
static void w64(uint8_t *p, uint64_t v)
{
	w32(p, (uint32_t)v);
	w32(p + 4, (uint32_t)(v >> 32));
}
static uint64_t al256(uint64_t x) { return (x + 255) / 256 * 256; }

/* One tensor, one group of 128 weights: codes are bits*16 bytes, scales 2 bytes. */
static bool write_pack(const char *path, int bits)
{
	static const char name[] = "w.weight";
	const uint32_t rows = 1, cols = 128;
	const size_t cbytes = (size_t)bits * 16, sbytes = 2;
	uint8_t codes[128], scales[2];
	for(size_t k = 0; k < cbytes; ++k)
		codes[k] = (uint8_t)(k * 7 + 3 + bits);
	for(size_t k = 0; k < sbytes; ++k)
		scales[k] = (uint8_t)(0x30 + k);
	uint64_t gen = 1469598103934665603ull;
	gen = fnv1a(gen, "NQ2U", 4);
	gen = fnv_u32le(gen, (uint32_t)bits);
	gen = fnv_u32le(gen, 1);
	gen = fnv1a(gen, name, strlen(name));
	gen = fnv_u32le(gen, rows);
	gen = fnv_u32le(gen, cols);
	gen = fnv1a(gen, codes, cbytes);
	gen = fnv1a(gen, scales, sbytes);
	const uint64_t hdr = 4 + 12 + 16 + 4 + 8 + 8 + 4 + 24 + 8 + 2 + strlen(name) + 12 + 32;
	const uint64_t body = al256(hdr);
	const uint64_t coff = body, soff = al256(coff + cbytes), total = al256(soff + sbytes);
	uint8_t *img = calloc(1, (size_t)total);
	if(!img) return false;
	uint8_t *p = img;
	memcpy(p, "NQ2\0", 4);
	p += 4;
	w32(p, 3);
	w32(p + 4, 128);
	w32(p + 8, 1u << bits); /* version, block, entries */
	p += 12;
	w64(p, 128);   /* total weights */
	w64(p + 8, 1); /* total groups */
	p += 16;
	w32(p, 1);
	p += 4;
	w64(p, 1); /* groups in tensor 0 */
	p += 8;
	w64(p, gen);
	p += 8;
	w32(p, 8); /* flags: uniform */
	p += 4;
	w32(p, (uint32_t)bits);
	w32(p + 4, (1u << bits) - 1);
	w32(p + 8, 1u << (bits - 1));
	w32(p + 12, 1);
	w32(p + 16, 256);
	w32(p + 20, 0); /* bits, qmax, off, sfmt, align, reserved */
	p += 24;
	w64(p, body);
	p += 8;
	const uint16_t L = (uint16_t)strlen(name);
	p[0] = (uint8_t)L;
	p[1] = (uint8_t)(L >> 8);
	p += 2;
	memcpy(p, name, L);
	p += L;
	w32(p, rows);
	w32(p + 4, cols);
	w32(p + 8, 1);
	p += 12;
	w64(p, coff);
	w64(p + 8, cbytes);
	w64(p + 16, soff);
	w64(p + 24, sbytes);
	memcpy(img + coff, codes, cbytes);
	memcpy(img + soff, scales, sbytes);
	FILE *f = fopen(path, "wb");
	if(!f)
	{
		free(img);
		return false;
	}
	const bool ok = fwrite(img, 1, (size_t)total, f) == (size_t)total && fclose(f) == 0;
	free(img);
	return ok;
}

/* ---- the stub interpreter: a deterministic reply from the sample bytes ---- */
typedef struct
{
	char label[16];
	int swaps;
	size_t refuse_over; /* refuse a sample longer than this (0: never), like a prompt cap */
} stub_t;
static bool stub_swap(void *self, pchie_err *err)
{
	(void)err;
	++((stub_t *)self)->swaps;
	return true;
}
static bool stub_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err)
{
	(void)self, (void)feed, (void)out;
	if(err) pchie_err_set(err, "stub: feeds are not used here");
	return false;
}
static bool
stub_interpret_sample(void *self, int pillar, const uint8_t *sample, size_t len, pchie_rec_reading *out, pchie_err *err)
{
	stub_t *st = self;
	if(st->refuse_over && len > st->refuse_over)
	{
		if(err) pchie_err_set(err, "stub: the sample (%zu bytes) is over the stub's room (%zu)", len, st->refuse_over);
		return false;
	}
	uint8_t d[32];
	char hx[65];
	pchie_sha256(sample, len, d);
	pchie_pet_hex(d, 8, hx);
	pchie_rec_reading_free(out);
	pchie_rec_reading_init(out);
	if(!pchie_buf_printf(&out->text, "stub-%s heard pillar %d (sample %s, %zu bytes, swap %d)", st->label, pillar, hx,
						 len, st->swaps))
		return false;
	pchie_sha256(out->text.data, out->text.len, out->digest);
	return true;
}
static const char *stub_name(const void *self) { return ((const stub_t *)self)->label; }
static void stub_destroy(void *self) { free(self); }
static bool stub_load_pack(void *self, const char *path, pchie_err *err)
{
	(void)self;
	FILE *f = fopen(path, "rb");
	if(!f)
	{
		if(err) pchie_err_set(err, "stub: cannot open %s", path);
		return false;
	}
	fclose(f);
	return true;
}
static const pchie_rec_interp_ops stub_ops = {stub_swap, stub_interpret, stub_interpret_sample,
											  stub_name, stub_destroy,	 stub_load_pack};
static pchie_rec_interpreter make_stub(const char *label, stub_t **keep)
{
	stub_t *st = calloc(1, sizeof *st);
	if(st) snprintf(st->label, sizeof st->label, "%s", label);
	if(keep) *keep = st;
	return (pchie_rec_interpreter){&stub_ops, st};
}
static bool meta_compose(void *self,
						 const char *query,
						 const pchie_rec_reading *l,
						 const pchie_rec_reading *r,
						 pchie_buf *answer,
						 pchie_err *err)
{
	(void)self, (void)query, (void)r, (void)err;
	return pchie_buf_append(answer, l->text.data, l->text.len);
}
static const char *meta_name(const void *self)
{
	(void)self;
	return "stub-metacognate";
}
static const pchie_metacognate_ops meta_ops = {meta_compose, meta_name, NULL};

/* ---- helpers ---- */
static const char *PACK8 = "pet-session-u8.nq2";

static bool open_seated(pchie_pet_session *ps, stub_t **left, pchie_err *err)
{
	pchie_metacognate meta = {&meta_ops, NULL};
	if(!pchie_pet_session_open(ps, make_stub("left", left), make_stub("right", NULL), meta, 8, err)) return false;
	return pchie_pet_session_seat(ps, PACK8, NULL, NULL, err);
}

static uint8_t *read_all(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	if(!f) return NULL;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *b = malloc((size_t)sz + 1);
	*n = fread(b, 1, (size_t)sz, f);
	fclose(f);
	return b;
}

/* True when a .preserved sidecar in dir holds exactly the want bytes, and a
 * .record.txt sibling exists beside it. */
static bool preserved_matches(const char *dir, const uint8_t *want, size_t want_n)
{
	DIR *d = opendir(dir);
	if(!d) return false;
	bool found = false, recorded = false;
	struct dirent *e;
	while((e = readdir(d)) != NULL)
	{
		if(!strstr(e->d_name, ".preserved")) continue;
		char p[600] = {0};
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		size_t n = 0;
		uint8_t *b = read_all(p, &n);
		if(b && n == want_n && memcmp(b, want, n) == 0) found = true;
		free(b);
		char rp[700] = {0};
		snprintf(rp, sizeof rp, "%s.record.txt", p);
		FILE *rf = fopen(rp, "rb");
		if(rf)
		{
			recorded = true;
			fclose(rf);
		}
	}
	closedir(d);
	return found && recorded;
}

static bool run_sitting(const char *self, const char *pack, bool expect_load)
{
	(void)pack;
	static pchie_pet_session ps;
	pchie_err err = {0};
	if(!open_seated(&ps, NULL, &err)) return false;
	bool ok = pchie_pet_session_load_self(&ps, self, "a test persona", &err);
	if(ok && expect_load) ok = pchie_pet_session_turn(&ps, PCHIE_IV_LEFT, "delta memory", NULL, &err);
	pchie_pet_session_close(&ps);
	return ok == expect_load;
}

int main(void)
{
	char dir[192];
	snprintf(dir, sizeof dir, "%s/lifecycle-e006-XXXXXX", tmp_root());
	if(!mkdtemp(dir)) return 1;
	char pack[512] = {0}, self[512] = {0}, journal[600] = {0};
	snprintf(pack, sizeof pack, "%s/pack.nq2", dir);
	snprintf(self, sizeof self, "%s/self", dir);
	mkdir(self, 0700);
	check(chdir(dir) == 0 && write_pack(PACK8, 8), "synthetic U8 pack written");
	/* open_seated uses the PACK8 path from the copied helpers; point it at ours. */
	(void)pack;
	check(run_sitting(self, pack, true), "sitting 1 opens, talks, closes");
	snprintf(journal, sizeof journal, "%s/journal-sitting-0001.jsonl", self);
	size_t orig_n = 0;
	uint8_t *orig = read_all(journal, &orig_n);
	check(orig && orig_n > 0, "journal snapshot taken");
	/* Torn append: fragment with no trailing newline. */
	const char *frag = "{\"seq\":999,\"kind\":1,\"head\":\"abc";
	FILE *f = fopen(journal, "ab");
	fwrite(frag, 1, strlen(frag), f);
	fclose(f);
	size_t torn_n = 0;
	uint8_t *torn = read_all(journal, &torn_n);
	check(torn && torn_n == orig_n + strlen(frag), "torn journal staged (original plus fragment)");
	check(run_sitting(self, pack, true), "sitting 2 opens past the fragment (repair ran)");
	size_t after_n = 0;
	uint8_t *after = read_all(journal, &after_n);
	check(after && after_n == orig_n && memcmp(after, orig, orig_n) == 0,
		  "journal after repair is byte-identical to the pre-tear journal");
	check(preserved_matches(self, torn, torn_n),
		  "the full torn original is preserved byte-for-byte in a .preserved sidecar with a record file");
	free(orig);
	free(torn);
	free(after);
	printf("test_fix_lifecycle_e006: %s\n", g_fail ? "FAIL" : "PASS");
	return g_fail ? 1 : 0;
}
