/* Tensor Pets live session tests (pet_session), run on a built-in STUB interpreter: no
 * engine, no real pack, no model. Tiny synthetic U8 and U4 .nq2 packs (the same writer as
 * test_u8_seat_guard) exercise the real seating path. Checked:
 *   - the U8 rule holds at the session (a U4 pack is refused, nothing seated);
 *   - a turn is remember(user) -> sample_pillar -> remember(being) -> state reads, all inside
 *     the journal, and the captured records recompute to the live head;
 *   - a refused line (too long, line breaks, empty) touches nothing;
 *   - a hemisphere refusal keeps the user's line and invents no pet line;
 *   - the shown state is a fixed text form with a hashable golden (needs: TODO marker);
 *   - the JSON Lines journal replays to the live head, and a one-character change fails;
 *   - a restart is a new sitting whose 0x74 records carry the previous sitting's final
 *     head; a tampered previous journal or sitting file refuses the link; a missing
 *     previous journal links but says it is unchecked, and seals a LINK_UNVERIFIED record
 *     saying so before the linked loads;
 *   - generation checkpoints (Dec 9, 2026): a torn generation (journal and pillars ahead
 *     of the commit) recovers the committed generation whole; a second live writer is
 *     refused; a torn journal append is trimmed while a tampered record is not rescued;
 *     an unreadable sitting file fails closed; a pre-checkpoint self loads as it used to,
 *     including its own torn-journal crash window.
 * Goldens are SHA-256 over the journal head and the canonical state text; they change
 * only when the record format or the turn sequence changes. (Dec 7, 2026: updated once
 * because the directed switch now verifies its pack and seals its outcome, code review C1.)
 * Optional: --write-pack PATH writes the synthetic U8 pack and exits (tool smoke test).
 * Co-implementation: JD and Master Chief. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/pet_session.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[PET-SESSION] %-74s %s\n", what, ok ? "PASS" : "FAIL");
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
static const char *PACK8 = "pet-session-u8.nq2", *PACK4 = "pet-session-u4.nq2", *SELF = "pet-session-self";

static void clean_dir(const char *dir)
{
	static const char *const files[] = {"personality.pchie",
										"preferences.pchie",
										"memory.pchie",
										"mood.pchie",
										"emotion.pchie",
										"sitting.pchie",
										"checkpoint.pchie",
										"writer.lock",
										"journal-sitting-0001.jsonl",
										"journal-sitting-0002.jsonl",
										"journal-sitting-0003.jsonl",
										"journal-sitting-0004.jsonl",
										"journal-sitting-0005.jsonl",
										"journal-sitting-0006.jsonl",
										"prev-gen/personality.pchie",
										"prev-gen/preferences.pchie",
										"prev-gen/memory.pchie",
										"prev-gen/mood.pchie",
										"prev-gen/emotion.pchie"};
	char p[256];
	for(size_t i = 0; i < sizeof files / sizeof files[0]; ++i)
	{
		snprintf(p, sizeof p, "%s/%s", dir, files[i]);
		remove(p);
	}
	snprintf(p, sizeof p, "%s/prev-gen", dir);
	rmdir(p); /* remove() cannot remove a folder on Windows */
}

static void clean_self(void) { clean_dir(SELF); }

/* Remove the retained generation folder, so a self looks like one saved before checkpoints. */
static void clean_prev_gen(const char *dir)
{
	static const char *const names[] = {"personality.pchie", "preferences.pchie", "memory.pchie", "mood.pchie",
										"emotion.pchie"};
	char p[256];
	for(size_t i = 0; i < sizeof names / sizeof names[0]; ++i)
	{
		snprintf(p, sizeof p, "%s/prev-gen/%s", dir, names[i]);
		remove(p);
	}
	snprintf(p, sizeof p, "%s/prev-gen", dir);
	rmdir(p); /* remove() cannot remove a folder on Windows */
}

static bool open_seated(pchie_pet_session *ps, stub_t **left, pchie_err *err)
{
	pchie_metacognate meta = {&meta_ops, NULL};
	if(!pchie_pet_session_open(ps, make_stub("left", left), make_stub("right", NULL), meta, 8, err)) return false;
	return pchie_pet_session_seat(ps, PACK8, NULL, NULL, err);
}

static void hex32(const uint8_t *h, char out[65]) { pchie_pet_hex(h, 32, out); }

static bool state_sha(const pchie_pet_state *st, char out[65])
{
	pchie_buf b;
	pchie_buf_init(&b);
	const bool ok = pchie_pet_state_canonical(st, &b);
	uint8_t d[32];
	pchie_sha256(b.data, b.len, d);
	hex32(d, out);
	pchie_buf_free(&b);
	return ok;
}

/* A golden: compare when known; print it either way so a format change is visible. */
static void golden(const char *name, const char *got, const char *want)
{
	printf("GOLDEN %-28s %s\n", name, got);
	char what[128];
	snprintf(what, sizeof what, "golden %s", name);
	check(want[0] && strcmp(got, want) == 0, what);
}

/* LINK_UNVERIFIED records naming sitting prev and head h, and whether the first one comes
 * before every 0x74 (linked load) record. */
static size_t
count_unverified_links(const pchie_pet_session *ps, uint64_t prev, const uint8_t h[32], bool *before_loads)
{
	size_t n = 0;
	bool seen_load = false;
	*before_loads = false;
	for(size_t i = 0; i < ps->log.n; ++i)
	{
		const pchie_pet_rec *r = &ps->log.v[i];
		if(r->kind != PCHIE_REC_CUSTOM || r->len < 1) continue;
		if(r->payload[0] == 0x74) seen_load = true;
		if(r->payload[0] != PCHIE_META_EV_LINK_UNVERIFIED || r->len < 1 + 8 + 32) continue;
		uint64_t sit = 0;
		for(int k = 0; k < 8; ++k)
			sit = sit << 8 | r->payload[1 + k];
		if(sit == prev && memcmp(r->payload + 9, h, 32) == 0)
		{
			if(n == 0) *before_loads = !seen_load;
			++n;
		}
	}
	return n;
}
static size_t count_linked_loads(const pchie_pet_session *ps, const uint8_t prev[32])
{
	size_t n = 0;
	for(size_t i = 0; i < ps->log.n; ++i)
	{
		const pchie_pet_rec *r = &ps->log.v[i];
		if(r->kind == PCHIE_REC_CUSTOM && r->len == 42 && r->payload[0] == 0x74 &&
		   memcmp(r->payload + 10, prev, 32) == 0)
			++n;
	}
	return n;
}

static bool copy_file(const char *from, const char *to)
{
	FILE *a = fopen(from, "rb"), *b = a ? fopen(to, "wb") : NULL;
	bool ok = a && b;
	char buf[4096];
	size_t n;
	while(ok && (n = fread(buf, 1, sizeof buf, a)) > 0)
		ok = fwrite(buf, 1, n, b) == n;
	if(a) fclose(a);
	if(b) ok = fclose(b) == 0 && ok;
	return ok;
}
/* Flip one hex digit inside the first payload_hex of a journal file, in place. */
static bool tamper_journal(const char *path)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	static char buf[1 << 20];
	const size_t n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[n] = '\0';
	char *p = strstr(buf, "\"payload_hex\":\"");
	if(!p || !p[15] || p[15] == '"') return false;
	p[15] = p[15] == '0' ? '1' : '0';
	f = fopen(path, "wb");
	if(!f) return false;
	const bool ok = fwrite(buf, 1, n, f) == n;
	return fclose(f) == 0 && ok;
}

static void dir_path(char *out, size_t cap, const char *dir, const char *name)
{
	snprintf(out, cap, "%s/%s", dir, name);
}

static bool file_ends_with_newline(const char *path)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	bool ok = fseek(f, 0, SEEK_END) == 0;
	const long size = ok ? ftell(f) : 0;
	ok = ok && size > 0 && fseek(f, size - 1, SEEK_SET) == 0 && fgetc(f) == '\n';
	fclose(f);
	return ok;
}

/* Append bytes with no trailing newline: the shape of a torn journal append. */
static bool append_fragment(const char *path, const char *text)
{
	FILE *f = fopen(path, "ab");
	if(!f) return false;
	const bool ok = fputs(text, f) >= 0;
	return fclose(f) == 0 && ok;
}

/* Goldens, harvested from the first run of this sequence (Dec 6, 2026).
 * Updated once, Dec 11, 2026: the own-turn speaker tag was ratified as "being: "
 * (disposition B10), so every MEMORY payload carrying a reply changed bytes, and
 * every head and state digest over them moved. The pre-ratification values are
 * preserved in tests/test_speaker_tag.c, whose historical fixture journal replays
 * to the old G_MEM_END_HEAD (ed4951...) exactly.
 * Updated again, Dec 11, 2026 (B13): a refresh now stages the pillar files as
 * part of the commit it makes, so a folder sitting's journal seals the five
 * PILLAR_SAVE records of that staging (before, only a turn saved the pillars,
 * and a refresh committed a state its pillar files did not hold). The two
 * folder goldens moved; the in-memory goldens above did not. The values they
 * replace are c612eb72... (sitting 1 head) and e336fe85... (sitting 2 state). */
#define G_TURN1_HEAD "7fcf3a42c331e0b62afbad4134a86479efe8ebd937e6553fa983e45f2e8166fa"
#define G_TURN1_STATE "57bdefd6e08b24fdf99ae751555a409e7c7861fe5d6ff5dc65cb030bcd3428ab"
#define G_MEM_END_HEAD "a41d15159dd486a7058fe0bba513aa9349c9f85fae6eb1b6effa046bcfbc0926"
#define G_SIT1_HEAD "1c31e84b5747c6327fc5b3699fb5af0b84ea4b15a7d0164a6037aff464a38eaf"
#define G_SIT2_STATE "de11bd2a8cb239405c0e515e3795457f9e2acf9ec6cb7279e2d1e92c901dd21f"


/* Test output goes to a private temporary folder, not the working directory, so a run
 * leaves the source tree clean. */
static bool enter_scratch_dir(const char *name)
{
	char dir[1024];
#ifdef _WIN32
	const char *base = getenv("TEMP");
	if(!base || !*base) base = ".";
	const int n = snprintf(dir, sizeof dir, "%s\\%s-%lu", base, name, (unsigned long)GetCurrentProcessId());
	if(n <= 0 || (size_t)n >= sizeof dir) return false;
	CreateDirectoryA(dir, NULL);
	return SetCurrentDirectoryA(dir) != 0;
#else
	const char *base = getenv("TMPDIR");
	if(!base || !*base) base = "/tmp";
	const int n = snprintf(dir, sizeof dir, "%s/%s-%lu", base, name, (unsigned long)getpid());
	if(n <= 0 || (size_t)n >= sizeof dir) return false;
	mkdir(dir, 0700);
	return chdir(dir) == 0;
#endif
}

/* Full path of this program. A relative argv[0] such as build/test_pet_session stops
 * working once the test moves into its scratch folder. */
static void absolute_self(const char *argv0, char *out, size_t n)
{
#ifdef _WIN32
	if(!GetFullPathNameA(argv0, (DWORD)n, out, NULL))
#else
	char *resolved = realpath(argv0, NULL);
	if(resolved)
	{
		snprintf(out, n, "%s", resolved);
		free(resolved);
	}
	else
#endif
		snprintf(out, n, "%s", argv0);
}

/* ---- crash-injection recovery (Dec 30, 2026 review, P1 items 2 and 3) ----
 * The child modes run this same program again with an injection point set, so the
 * parent sees exactly what a power loss or a failed checkpoint leaves on disk. */
static void set_env(const char *name, const char *value)
{
#ifdef _WIN32
	_putenv_s(name, value ? value : "");
#else
	if(value) setenv(name, value, 1);
	else unsetenv(name);
#endif
}

static int run_child(const char *exe, const char *mode, const char *dir, const char *crash, const char *fail)
{
	set_env("PCHIE_PET_CRASH_AT", crash);
	set_env("PCHIE_PET_FAIL_AT", fail);
	char cmd[2048];
#ifdef _WIN32
	snprintf(cmd, sizeof cmd, "\"\"%s\" %s \"%s\"\"", exe, mode, dir);
#else
	snprintf(cmd, sizeof cmd, "'%s' %s '%s'", exe, mode, dir);
#endif
	const int rc = system(cmd);
	set_env("PCHIE_PET_CRASH_AT", NULL);
	set_env("PCHIE_PET_FAIL_AT", NULL);
#ifdef _WIN32
	return rc;
#else
	return rc == -1 ? -1 : (rc >> 8) & 0xff;
#endif
}

static int child_mode(const char *mode, const char *dir)
{
	pchie_err err;
	pchie_err_clear(&err);
	static pchie_pet_session c;
	if(!write_pack(PACK8, 8) || !open_seated(&c, NULL, &err)) return 3;
	if(strcmp(mode, "--child-open") == 0)
	{
		/* Opens the next sitting; with PCHIE_PET_CRASH_AT=after-sitting it stops between
		 * the sitting record and the checkpoint. */
		return pchie_pet_session_load_self(&c, dir, NULL, &err) ? 0 : 4;
	}
	if(strcmp(mode, "--child-fail-save") == 0)
	{
		/* A turn whose checkpoint write fails, then a second turn, then a crash after
		 * that turn saved its pillars but before its checkpoint. */
		if(!pchie_pet_session_load_self(&c, dir, NULL, &err)) return 4;
		const bool first = pchie_pet_session_turn(&c, PCHIE_IV_LEFT, "first turn, checkpoint fails", NULL, &err);
		set_env("PCHIE_PET_FAIL_AT", NULL);
		if(first) return 5; /* the injected failure did not happen */
		set_env("PCHIE_PET_CRASH_AT", "after-pillars");
		pchie_pet_session_turn(&c, PCHIE_IV_RIGHT, "second turn, crash before checkpoint", NULL, &err);
		return 6; /* the crash did not happen */
	}
	return 2;
}

static void recovery_tests(const char *exe)
{
	pchie_err err;
	const char *dir = "pet-session-recovery";
	{
		clean_dir(dir);
		static pchie_pet_session s1;
		pchie_err_clear(&err);
		check(open_seated(&s1, NULL, &err) && pchie_pet_session_load_self(&s1, dir, "a test persona", &err) &&
				  pchie_pet_session_turn(&s1, PCHIE_IV_LEFT, "sitting one", NULL, &err),
			  "recovery: sitting 1 opens, talks and is saved");
		pchie_pet_session_close(&s1);
		const int rc = run_child(exe, "--child-open", dir, "after-sitting", NULL);
		check(rc == 86, "recovery: the child stops right after writing the new sitting record");
		static pchie_pet_session s2;
		pchie_err_clear(&err);
		const bool opened = open_seated(&s2, NULL, &err) && pchie_pet_session_load_self(&s2, dir, NULL, &err);
		if(!opened) printf("    reopen error: %s\n", err.msg);
		check(opened, "recovery: a crash while opening a new sitting leaves the self openable");
		check(opened && pchie_pet_session_shown(&s2)->sitting >= 2, "recovery: the reopened self starts a new sitting");
		check(opened && pchie_pet_session_turn(&s2, PCHIE_IV_LEFT, "after the crash", NULL, &err),
			  "recovery: the reopened self can talk and save");
		pchie_pet_session_close(&s2);
	}
	{
		const char *dir2 = "pet-session-recovery2";
		clean_dir(dir2);
		static pchie_pet_session t1;
		pchie_err_clear(&err);
		check(open_seated(&t1, NULL, &err) && pchie_pet_session_load_self(&t1, dir2, "a test persona", &err) &&
				  pchie_pet_session_turn(&t1, PCHIE_IV_LEFT, "committed turn", NULL, &err),
			  "recovery: a committed sitting is saved");
		pchie_pet_session_close(&t1);
		const int rc = run_child(exe, "--child-fail-save", dir2, NULL, "checkpoint");
		check(rc == 86, "recovery: the child fails one checkpoint, retries, and stops before the next checkpoint");
		static pchie_pet_session t2;
		pchie_err_clear(&err);
		const bool opened = open_seated(&t2, NULL, &err) && pchie_pet_session_load_self(&t2, dir2, NULL, &err);
		if(!opened) printf("    reopen error: %s\n", err.msg);
		check(opened, "recovery: a retry after a failed save keeps the last committed recovery copy");
		pchie_pet_session_close(&t2);
	}
}
int main(int argc, char **argv)
{
	if(argc == 3 && strncmp(argv[1], "--child-", 8) == 0) return child_mode(argv[1], argv[2]);
	if(argc == 3 && strcmp(argv[1], "--write-pack") == 0) return write_pack(argv[2], 8) ? 0 : 1;
	/* Remember where this program is before moving to the scratch folder, so the
	 * crash-injection children can be started again by full path. */
	char self[1200];
	absolute_self(argv[0], self, sizeof self);
	check(enter_scratch_dir("pchie-test-pet-session"), "test output goes to a private temporary folder");
	check(write_pack(PACK8, 8) && write_pack(PACK4, 4), "synthetic U8 and U4 packs written");
	pchie_err err;
	pchie_err_clear(&err);
	char hx[65], sx[65];

	/* ---- an in-memory self ---- */
	static pchie_pet_session a;
	stub_t *aleft = NULL;
	pchie_metacognate meta = {&meta_ops, NULL};
	check(pchie_pet_session_open(&a, make_stub("left", &aleft), make_stub("right", NULL), meta, 8, &err),
		  "session opens with the U8 rule");
	check(!pchie_pet_session_seat(&a, PACK4, NULL, NULL, &err) && strstr(err.msg, "U8") && !a.seated,
		  "a U4 pack is refused at the session; nothing is seated");
	pchie_err_clear(&err);
	check(pchie_pet_session_seat(&a, PACK8, NULL, NULL, &err) && a.seated, "the U8 pack seats in all three seats");
	check(pchie_pet_session_load_self(&a, NULL, NULL, &err), "the self comes home (no folder)");
	const pchie_pet_state *st = pchie_pet_session_shown(&a);
	check(st->sitting == 1 && !st->linked && st->memory_entries == 0, "sitting 1, not linked, no memories");
	check(st->has_valence && st->has_arousal && st->valence == 0 && st->arousal == 0 && !st->valence_decided &&
			  !st->arousal_decided,
		  "mood is neutral and only PROPOSED on each axis");
	size_t set = 0;
	for(size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
		set += st->has_emotion[i];
	check(set == 0, "no emotion is invented");

	pchie_buf reply;
	pchie_buf_init(&reply);
	check(pchie_pet_session_turn(&a, PCHIE_IV_LEFT, "hello pet", &reply, &err), "turn 1 runs");
	const char *rtext = pchie_buf_cstr(&reply);
	check(rtext && strncmp(rtext, "stub-left heard pillar 2 (sample ", 33) == 0,
		  "the reply is the left stub's reading of the MEMORY sample");
	check(st->memory_entries == 2, "turn 1 remembers the user line and the pet line");
	check(pchie_pet_session_verify(&a), "the captured records recompute to the live head");
	hex32(st->head, hx);
	golden("turn1 head", hx, G_TURN1_HEAD);
	state_sha(st, sx);
	golden("turn1 state", sx, G_TURN1_STATE);
	{
		pchie_buf c;
		pchie_buf_init(&c);
		pchie_pet_state_canonical(st, &c);
		check(strstr(pchie_buf_cstr(&c), "needs " PCHIE_PET_NEEDS_TODO "\n") != NULL,
			  "needs are a TODO marker, not a value");
		pchie_buf_free(&c);
	}

	pchie_buf_free(&reply);
	pchie_buf_init(&reply);
	check(pchie_pet_session_turn(&a, PCHIE_IV_LEFT, "do you remember me?", &reply, &err) && st->memory_entries == 4,
		  "turn 2 runs and remembers both lines");
	check(aleft->swaps == 2, "one swap per turn on the left side");

	const size_t len0 = st->records, mem0 = st->memory_entries;
	char longline[PCHIE_PET_LINE_CAP + 2];
	memset(longline, 'a', sizeof longline - 1);
	longline[sizeof longline - 1] = '\0';
	check(!pchie_pet_session_turn(&a, PCHIE_IV_LEFT, longline, NULL, &err) && strstr(err.msg, "240"),
		  "a 241-byte line is refused");
	check(!pchie_pet_session_turn(&a, PCHIE_IV_LEFT, "two\nlines", NULL, &err), "a line break is refused");
	check(!pchie_pet_session_turn(&a, PCHIE_IV_LEFT, "", NULL, &err), "an empty line is refused");
	check(pchie_metacognate_system_journal_length(&a.sys) == len0 &&
			  pchie_pillars_count(a.pp, PCHIE_PILLAR_MEMORY) == mem0,
		  "refused lines touch neither the journal nor MEMORY");

	aleft->refuse_over = 16;
	check(!pchie_pet_session_turn(&a, PCHIE_IV_LEFT, "this one is too much for the stub", NULL, &err) &&
			  strstr(err.msg, "room"),
		  "a hemisphere refusal comes back as an error");
	check(st->memory_entries == mem0 + 1 && pchie_pet_session_verify(&a),
		  "the user line stays sealed and no pet line is invented");
	aleft->refuse_over = 0;

	uint8_t emo[PCHIE_EMOTION_COUNT] = {0};
	emo[0] = 7;
	check(pchie_metacognate_system_update_emotion(&a.sys, emo, &err) && pchie_pet_session_refresh(&a, &err),
		  "an emotion vector written through the harness API");
	check(st->has_emotion[0] && st->emotion[0] == 7 && st->has_emotion[PCHIE_EMOTION_COUNT - 1],
		  "the state shows the emotion the seat wrote, as written");
	hex32(st->head, hx);
	golden("in-memory end head", hx, G_MEM_END_HEAD);

	check(pchie_pet_session_write_journal(&a, "pet-session-a.jsonl", &err), "the journal is written as JSON Lines");
	uint8_t rh[32];
	size_t rn = 0;
	check(pchie_pet_journal_verify_file("pet-session-a.jsonl", rh, &rn, &err) && rn == st->records &&
			  memcmp(rh, st->head, 32) == 0,
		  "the JSON Lines journal replays to the live head");
	check(copy_file("pet-session-a.jsonl", "pet-session-a-bad.jsonl") && tamper_journal("pet-session-a-bad.jsonl") &&
			  !pchie_pet_journal_verify_file("pet-session-a-bad.jsonl", rh, &rn, &err),
		  "a one-digit change in a payload fails the replay");
	pchie_pet_session_close(&a);
	pchie_buf_free(&reply);

	/* ---- a self in a folder, across sittings ---- */
	clean_self();
	static pchie_pet_session b;
	pchie_err_clear(&err);
	check(open_seated(&b, NULL, &err) && pchie_pet_session_load_self(&b, SELF, "a test persona", &err),
		  "sitting 1 opens in a folder");
	check(pchie_pet_session_turn(&b, PCHIE_IV_LEFT, "remember the purple post", NULL, &err), "sitting 1 turn");
	uint8_t sit1[32];
	memcpy(sit1, pchie_pet_session_shown(&b)->head, 32);
	hex32(sit1, hx);
	golden("sitting 1 final head", hx, G_SIT1_HEAD);
	pchie_pet_session_close(&b);

	static pchie_pet_session c;
	check(open_seated(&c, NULL, &err) && pchie_pet_session_load_self(&c, SELF, NULL, &err),
		  "sitting 2 opens from the folder");
	st = pchie_pet_session_shown(&c);
	check(st->sitting == 2 && st->linked && st->prev_verified && memcmp(st->prev_head, sit1, 32) == 0,
		  "sitting 2 is linked to sitting 1's head, and its journal file checked out");
	check(count_linked_loads(&c, sit1) == PCHIE_PILLAR_COUNT, "all five 0x74 records carry sitting 1's head");
	bool before = false;
	check(count_unverified_links(&c, 1, sit1, &before) == 0, "a checked link seals no unverified-link record");
	check(st->memory_entries == 2, "the memories came home");
	check(pchie_pet_session_turn(&c, PCHIE_IV_LEFT, "what did I ask you to remember?", NULL, &err), "sitting 2 turn");
	state_sha(st, sx);
	golden("sitting 2 state", sx, G_SIT2_STATE);
	pchie_pet_session_close(&c);

	char jp[256], sp[256], keep[256];
	snprintf(jp, sizeof jp, "%s/journal-sitting-0002.jsonl", SELF);
	snprintf(sp, sizeof sp, "%s/sitting.pchie", SELF);
	snprintf(keep, sizeof keep, "%s/journal-sitting-0002.keep", SELF);
	check(copy_file(jp, keep) && tamper_journal(jp), "sitting 2's journal file is changed on disk");
	static pchie_pet_session d;
	check(open_seated(&d, NULL, &err) && !pchie_pet_session_load_self(&d, SELF, NULL, &err),
		  "a changed previous journal refuses the link");
	pchie_pet_session_close(&d);
	check(copy_file(keep, jp), "sitting 2's journal file restored");
	remove(keep);

	char sk[256];
	snprintf(sk, sizeof sk, "%s/sitting.keep", SELF);
	FILE *f = NULL;
	check(copy_file(sp, sk) && (f = fopen(sp, "ab")) != NULL && fputs("extra\n", f) >= 0 && fclose(f) == 0,
		  "sitting.pchie is changed on disk");
	static pchie_pet_session d2;
	pchie_err_clear(&err);
	check(open_seated(&d2, NULL, &err) && !pchie_pet_session_load_self(&d2, SELF, NULL, &err) &&
			  strstr(err.msg, "canonical"),
		  "a non-canonical sitting file refuses the link");
	pchie_pet_session_close(&d2);
	check(copy_file(sk, sp), "sitting.pchie restored");
	remove(sk);

	remove(jp);
	static pchie_pet_session e;
	pchie_err_clear(&err);
	check(open_seated(&e, NULL, &err) && pchie_pet_session_load_self(&e, SELF, NULL, &err),
		  "sitting 3 opens with the old journal missing");
	st = pchie_pet_session_shown(&e);
	check(st->sitting == 3 && st->linked && !st->prev_verified, "sitting 3 links but says the link is unchecked");
	{
		/* Code review H2 (Dec 7, 2026): the unchecked link is sealed in the chain, not only shown. */
		bool before = false;
		check(count_unverified_links(&e, 2, st->prev_head, &before) == 1 && before,
			  "sitting 3 seals one LINK_UNVERIFIED record (sitting 2, its claimed head) before the linked loads");
		check(pchie_pet_session_verify(&e),
			  "sitting 3's journal, unverified-link record included, recomputes to its head");
	}
	check(st->memory_entries == 4, "all four memories came home");
	pchie_pet_session_close(&e);

	/* ---- generation checkpoints (code review H1, H2, M1; roadmap section 6, Dec 9, 2026):
	 * a torn generation recovers whole instead of bricking the load, one live writer owns a
	 * self, a torn journal append is trimmed but a tampered record is not rescued, an
	 * unreadable file fails closed, and a pre-checkpoint (legacy) self still loads, torn
	 * journal and all. ---- */
	{
		const char *SELF2 = "pet-session-self2";
		char p1[256], p2[256], p3[256], p4[256];
		clean_dir(SELF2);
		static pchie_pet_session t1;
		pchie_err_clear(&err);
		check(open_seated(&t1, NULL, &err) && pchie_pet_session_load_self(&t1, SELF2, "a test persona", &err),
			  "checkpoint: sitting 1 opens in a second folder");
		check(pchie_pet_session_turn(&t1, PCHIE_IV_LEFT, "alpha memory", NULL, &err), "checkpoint: sitting 1 turn");
		uint8_t head1[32];
		memcpy(head1, pchie_pet_session_shown(&t1)->head, 32);
		pchie_pet_session_close(&t1);
		dir_path(p1, sizeof p1, SELF2, "checkpoint.pchie");
		FILE *cf = fopen(p1, "rb");
		check(cf != NULL, "checkpoint: a commit manifest exists after sitting 1");
		if(cf) fclose(cf);

		static pchie_pet_session t2;
		pchie_err_clear(&err);
		check(open_seated(&t2, NULL, &err) && pchie_pet_session_load_self(&t2, SELF2, NULL, &err),
			  "checkpoint: sitting 2 opens");
		st = pchie_pet_session_shown(&t2);
		check(st->sitting == 2 && st->linked && st->prev_verified && memcmp(st->prev_head, head1, 32) == 0,
			  "checkpoint: sitting 2 links to sitting 1 through the checkpoint");
		uint8_t head0[32];
		memcpy(head0, st->head, 32);
		/* Keep this moment's committed files; after the turn, putting them back stages the
		 * torn state: journal and pillars ahead of the commit, exactly a crash mid-refresh. */
		dir_path(p1, sizeof p1, SELF2, "checkpoint.pchie");
		dir_path(p2, sizeof p2, SELF2, "checkpoint.keep");
		dir_path(p3, sizeof p3, SELF2, "sitting.pchie");
		dir_path(p4, sizeof p4, SELF2, "sitting.keep");
		check(copy_file(p1, p2) && copy_file(p3, p4), "checkpoint: the committed files are set aside");
		check(pchie_pet_session_turn(&t2, PCHIE_IV_LEFT, "beta memory", NULL, &err), "checkpoint: sitting 2 turn");
		uint8_t head2[32];
		memcpy(head2, pchie_pet_session_shown(&t2)->head, 32);
		const size_t recs2 = pchie_pet_session_shown(&t2)->records;
		pchie_pet_session_close(&t2);
		dir_path(p1, sizeof p1, SELF2, "journal-sitting-0002.jsonl");
		check(pchie_pet_journal_verify_file(p1, rh, &rn, &err) && rn == recs2 && memcmp(rh, head2, 32) == 0,
			  "checkpoint: the incrementally appended journal replays whole to sitting 2's head");
		dir_path(p1, sizeof p1, SELF2, "checkpoint.pchie");
		dir_path(p3, sizeof p3, SELF2, "sitting.pchie");
		check(copy_file(p2, p1) && copy_file(p4, p3),
			  "checkpoint: the commit is rolled back behind the journal and pillars");
		remove(p2);
		remove(p4);

		static pchie_pet_session t3;
		pchie_err_clear(&err);
		check(open_seated(&t3, NULL, &err) && pchie_pet_session_load_self(&t3, SELF2, NULL, &err),
			  "torn generation: the next sitting opens instead of refusing a complete journal");
		st = pchie_pet_session_shown(&t3);
		check(st->sitting == 3 && st->linked && st->prev_verified && memcmp(st->prev_head, head0, 32) == 0,
			  "torn generation: the link adopts the committed prefix of the journal");
		check(st->memory_entries == 2,
			  "torn generation: the pillars rolled back with the commit (the torn turn is gone)");
		check(pchie_pet_session_turn(&t3, PCHIE_IV_LEFT, "gamma memory", NULL, &err),
			  "torn generation: the recovered self can talk");
		pchie_pet_session_close(&t3);
		static pchie_pet_session t4;
		pchie_err_clear(&err);
		check(open_seated(&t4, NULL, &err) && pchie_pet_session_load_self(&t4, SELF2, NULL, &err) &&
				  pchie_pet_session_shown(&t4)->memory_entries == 4,
			  "torn generation: the sitting after recovery holds the kept memories");
		pchie_pet_session_close(&t4);

		/* One live writer per self (H2). */
		static pchie_pet_session w1, w2, w3;
		pchie_err_clear(&err);
		check(open_seated(&w1, NULL, &err) && pchie_pet_session_load_self(&w1, SELF2, NULL, &err),
			  "writer lock: the first writer comes home");
		check(open_seated(&w2, NULL, &err), "writer lock: a second session opens and seats");
		pchie_err_clear(&err);
		check(!pchie_pet_session_load_self(&w2, SELF2, NULL, &err) && strstr(err.msg, "owns"),
			  "writer lock: a second live writer is refused, by name");
		pchie_pet_session_close(&w2);
		check(pchie_pet_session_turn(&w1, PCHIE_IV_LEFT, "still mine", NULL, &err),
			  "writer lock: the owner keeps talking");
		pchie_pet_session_close(&w1);
		pchie_err_clear(&err);
		check(open_seated(&w3, NULL, &err) && pchie_pet_session_load_self(&w3, SELF2, NULL, &err),
			  "writer lock: once the owner closes, the self can come home again");
		pchie_pet_session_close(&w3);
	}
	{
		const char *SELF3 = "pet-session-self3";
		char p1[256];
		clean_dir(SELF3);
		static pchie_pet_session u1;
		pchie_err_clear(&err);
		check(open_seated(&u1, NULL, &err) && pchie_pet_session_load_self(&u1, SELF3, "a test persona", &err) &&
				  pchie_pet_session_turn(&u1, PCHIE_IV_LEFT, "delta memory", NULL, &err),
			  "torn append: sitting 1 opens, talks, closes");
		pchie_pet_session_close(&u1);
		dir_path(p1, sizeof p1, SELF3, "journal-sitting-0001.jsonl");
		check(append_fragment(p1, "{\"seq\":999,\"kind\":1,\"head\":\"abc"),
			  "torn append: a fragment is staged at the journal's tail");
		static pchie_pet_session u2;
		pchie_err_clear(&err);
		check(open_seated(&u2, NULL, &err) && pchie_pet_session_load_self(&u2, SELF3, NULL, &err),
			  "torn append: the next sitting opens past the fragment");
		st = pchie_pet_session_shown(&u2);
		check(st->sitting == 2 && st->prev_verified, "torn append: the committed records still verify as the link");
		check(file_ends_with_newline(p1), "torn append: the fragment was trimmed, the journal ends at a record");
		pchie_pet_session_close(&u2);
		dir_path(p1, sizeof p1, SELF3, "journal-sitting-0002.jsonl");
		check(tamper_journal(p1), "torn append: a complete record of sitting 2 is tampered with instead");
		static pchie_pet_session u3;
		pchie_err_clear(&err);
		check(open_seated(&u3, NULL, &err) && !pchie_pet_session_load_self(&u3, SELF3, NULL, &err),
			  "torn append: a tampered complete record still refuses the link (no rescue)");
		pchie_pet_session_close(&u3);
	}
	{
		const char *SELF4 = "pet-session-self4";
		char p1[256], p2[256];
		clean_dir(SELF4);
		static pchie_pet_session v1;
		pchie_err_clear(&err);
		check(open_seated(&v1, NULL, &err) && pchie_pet_session_load_self(&v1, SELF4, "a test persona", &err) &&
				  pchie_pet_session_turn(&v1, PCHIE_IV_LEFT, "epsilon memory", NULL, &err),
			  "fail closed: sitting 1 opens, talks, closes");
		pchie_pet_session_close(&v1);
		dir_path(p1, sizeof p1, SELF4, "sitting.pchie");
		chmod(p1, 0);
		FILE *probe = fopen(p1, "rb");
		if(probe)
		{
			fclose(probe);
			chmod(p1, 0600);
			printf("[PET-SESSION] %-74s SKIP (this user reads through mode 0)\n",
				   "fail closed: an unreadable sitting file is not 'missing'");
		}
		else
		{
			static pchie_pet_session v2;
			pchie_err_clear(&err);
			check(open_seated(&v2, NULL, &err) && !pchie_pet_session_load_self(&v2, SELF4, NULL, &err),
				  "fail closed: an unreadable sitting file is not 'missing' (no fresh start over a live self)");
			pchie_pet_session_close(&v2);
			chmod(p1, 0600);
		}
		static pchie_pet_session v3;
		pchie_err_clear(&err);
		check(open_seated(&v3, NULL, &err) && pchie_pet_session_load_self(&v3, SELF4, NULL, &err) &&
				  pchie_pet_session_shown(&v3)->sitting == 2 && pchie_pet_session_shown(&v3)->linked,
			  "fail closed: with the file readable again the self links as sitting 2, untouched");
		pchie_pet_session_close(&v3);

		/* A self saved before checkpoints existed: no manifest, the sitting record alone,
		 * and no retained generation (prev-gen/ arrived with the checkpoint). */
		dir_path(p1, sizeof p1, SELF4, "checkpoint.pchie");
		remove(p1);
		clean_prev_gen(SELF4);
		static pchie_pet_session v4;
		pchie_err_clear(&err);
		check(open_seated(&v4, NULL, &err) && pchie_pet_session_load_self(&v4, SELF4, NULL, &err),
			  "legacy: a self with no checkpoint loads by its sitting record");
		st = pchie_pet_session_shown(&v4);
		check(st->sitting == 3 && st->linked && st->prev_verified, "legacy: sitting 3 links and verifies the old way");
		pchie_pet_session_close(&v4);

		/* The old code's own crash window, staged on a legacy self: the journal ahead of
		 * its sitting record, the state that used to brick the load. */
		dir_path(p1, sizeof p1, SELF4, "checkpoint.pchie");
		remove(p1); /* sitting 3's refresh wrote one; a legacy self has none */
		clean_prev_gen(SELF4);
		static pchie_pet_session v5;
		pchie_err_clear(&err);
		check(open_seated(&v5, NULL, &err) && pchie_pet_session_load_self(&v5, SELF4, NULL, &err),
			  "legacy torn: sitting 4 opens without a checkpoint");
		uint8_t head4[32];
		memcpy(head4, pchie_pet_session_shown(&v5)->head, 32);
		dir_path(p1, sizeof p1, SELF4, "sitting.pchie");
		dir_path(p2, sizeof p2, SELF4, "sitting.keep");
		check(copy_file(p1, p2), "legacy torn: sitting 4's committed record is set aside");
		check(pchie_pet_session_turn(&v5, PCHIE_IV_LEFT, "zeta memory", NULL, &err), "legacy torn: sitting 4 turn");
		pchie_pet_session_close(&v5);
		dir_path(p1, sizeof p1, SELF4, "checkpoint.pchie");
		remove(p1);
		clean_prev_gen(SELF4);
		dir_path(p1, sizeof p1, SELF4, "sitting.pchie");
		check(copy_file(p2, p1), "legacy torn: the sitting record is rolled back behind the journal");
		remove(p2);
		static pchie_pet_session v6;
		pchie_err_clear(&err);
		check(open_seated(&v6, NULL, &err) && pchie_pet_session_load_self(&v6, SELF4, NULL, &err),
			  "legacy torn: sitting 5 opens instead of refusing a complete journal");
		st = pchie_pet_session_shown(&v6);
		check(st->sitting == 5 && st->linked && st->prev_verified && memcmp(st->prev_head, head4, 32) == 0,
			  "legacy torn: the link adopts the sitting record's head from the journal's prefix");
		pchie_pet_session_close(&v6);
	}

	/* ---- a trusted verify cache: the seats reuse the verification and the file is not hashed again ---- */
	{
		static pchie_pet_session g1, g2;
		pchie_metacognate meta1 = {&meta_ops, NULL}, meta2 = {&meta_ops, NULL};
		pchie_pet_seating s1, s2;
		pchie_err_clear(&err);
		bool ok = pchie_pet_session_open(&g1, make_stub("left", NULL), make_stub("right", NULL), meta1, 8, &err);
		pchie_metacognate_system_reuse_verification(&g1.sys, true);
		ok = ok && pchie_pet_session_seat(&g1, PACK8, NULL, &s1, &err);
		const pchie_pet_rec *r;
		size_t reused1 = 0;
		for(size_t i = 0; ok && i < g1.log.n; ++i)
			reused1 += g1.log.v[i].kind == PCHIE_REC_CUSTOM && g1.log.v[i].payload[0] == PCHIE_META_EV_VERIFY_REUSED;
		/* Five verified seatings: the two hemisphere seats, the metacognate seat and the two
		 * directed switches (which verify before they bind); the first streams, four reuse it. */
		check(ok && !s1.sha_from_cache && reused1 == 4,
			  "first sitting: verified once, reused by the other four seatings (4 VERIFY_REUSED)");
		pchie_pack_verify_memo memo = *pchie_metacognate_system_verify_memo(&g1.sys);
		pchie_pet_session_close(&g1);

		ok = pchie_pet_session_open(&g2, make_stub("left", NULL), make_stub("right", NULL), meta2, 8, &err) &&
			 pchie_metacognate_system_trust_verified(&g2.sys, &memo, &err);
		const pchie_pet_seat_opts so = {s1.file_sha256, "pet-session-self/pack-verified.txt"};
		ok = ok && pchie_pet_session_seat_ex(&g2, PACK8, NULL, &so, &s2, &err);
		size_t reused2 = 0, from_cache = 0;
		for(size_t i = 0; ok && i < g2.log.n; ++i)
		{
			r = &g2.log.v[i];
			reused2 += r->kind == PCHIE_REC_CUSTOM && r->payload[0] == PCHIE_META_EV_VERIFY_REUSED;
			for(size_t k = 0; r->kind == PCHIE_REC_CUSTOM && r->len > 24 && k + 24 < r->len; ++k)
				if(!memcmp(r->payload + k, "from the verify cache ", 22))
				{
					++from_cache;
					break;
				}
		}
		check(ok && s2.sha_from_cache && strcmp(s2.file_hex, s1.file_hex) == 0 && s2.file_bytes == s1.file_bytes,
			  "trusted cache: the file hash comes from the cache and equals the first sitting's");
		check(reused2 == 5 && from_cache == 1,
			  "trusted cache: all five seatings reuse the verification; the sealed source says it came from the cache");
		check(pchie_pet_session_verify(&g2), "the cached-seating journal recomputes to its head");
		pchie_pet_session_close(&g2);
	}

	if(g_fail) printf("last error: %s\n", err.msg);
	recovery_tests(self);
	printf("[PET-SESSION] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
