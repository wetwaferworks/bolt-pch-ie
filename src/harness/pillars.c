/* Bolt PCHIE (C port) - the five pillars (personality, preferences, memory, mood,
 * emotion). See pillars.h for the doctrine: the self files belong to the metacognate
 * model, are proposed by the vendor and decided by the model, and every act on them
 * is journaled.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* fileno and fsync */
#endif
#include "pchie_c/pillars.h"
#include "pchie_c/sha256.h"
#include <errno.h>
#include <stdint.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif
#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

typedef struct
{
	char *key;
	char *value;
	int state; /* PCHIE_ENTRY_PROPOSED or PCHIE_ENTRY_DECIDED */
} pillar_entry;

typedef struct
{
	pillar_entry *items;
	size_t n, cap;
} pillar_set;

struct pchie_pillars
{
	pillar_set sets[PCHIE_PILLAR_COUNT];
	pchie_hash_chain *journal; /* bound chain, or NULL */
	unsigned mem_next; /* next memory id, or 0 when it must be counted again */
};

static const char *const PILLAR_NAMES[PCHIE_PILLAR_COUNT] = {"PERSONALITY", "PREFERENCES", "MEMORY", "MOOD", "EMOTION"};
static const char *const PILLAR_FILES[PCHIE_PILLAR_COUNT] = {"personality.pchie", "preferences.pchie", "memory.pchie",
															 "mood.pchie", "emotion.pchie"};

/* The EMOTION vocabulary: Cowen et al.'s 34 affective categories, alphabetical, as
 * rated on the 2,180-video corpus and used by Du et al. (arXiv:2509.24298) and
 * Lu et al. (Nature Machine Intelligence). Fixed: the pillar's keys are exactly
 * these names, and the parser refuses any other key in an emotion file. */
static const char *const EMOTION_NAMES[PCHIE_EMOTION_COUNT] = {
	"Adoration",	 "Admiration",	   "Aesthetic Appreciation",
	"Amusement",	 "Anger",		   "Anxiety",
	"Awe",			 "Awkwardness",	   "Boredom",
	"Calmness",		 "Confusion",	   "Contempt",
	"Craving",		 "Disappointment", "Disgust",
	"Empathic Pain", "Entrancement",   "Envy",
	"Excitement",	 "Fear",		   "Guilt",
	"Horror",		 "Interest",	   "Joy",
	"Nostalgia",	 "Pride",		   "Relief",
	"Romance",		 "Sadness",		   "Satisfaction",
	"Sexual Desire", "Surprise",	   "Sympathy",
	"Triumph"};

size_t pchie_pillars_emotion_count(void) { return PCHIE_EMOTION_COUNT; }

const char *pchie_pillars_emotion_name(size_t index)
{
	return index < PCHIE_EMOTION_COUNT ? EMOTION_NAMES[index] : NULL;
}

int pchie_pillars_emotion_index(const char *name)
{
	if(!name) return -1;
	for(int i = 0; i < PCHIE_EMOTION_COUNT; ++i)
		if(strcmp(EMOTION_NAMES[i], name) == 0) return i;
	return -1;
}

static char *xstrdup(const char *s)
{
	const size_t n = strlen(s) + 1;
	char *p = malloc(n);
	if(p) memcpy(p, s, n);
	return p;
}

pchie_pillars *pchie_pillars_new(void) { return calloc(1, sizeof(pchie_pillars)); }

void pchie_pillars_free(pchie_pillars *pp)
{
	if(!pp) return;
	for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
	{
		for(size_t i = 0; i < pp->sets[k].n; ++i)
		{
			free(pp->sets[k].items[i].key);
			free(pp->sets[k].items[i].value);
		}
		free(pp->sets[k].items);
	}
	free(pp);
}

void pchie_pillars_bind_journal(pchie_pillars *pp, pchie_hash_chain *chain) { pp->journal = chain; }

/* Seal a pillar event into the bound chain (if any): code | kind | lp(key) | lp(value).
 * Returns false when a chain is bound but the seal failed: a pillar act that cannot be
 * journaled must not silently succeed, or the self's history would have gaps. */
static bool journal_event(pchie_pillars *pp, uint8_t code, pchie_pillar_kind kind, const char *key, const char *value)
{
	if(!pp->journal) return true;
	pchie_bytebuf b;
	pchie_bytes_init(&b);
	pchie_bytes_put_u8(&b, code);
	pchie_bytes_put_u8(&b, (uint8_t)kind);
	if(key) pchie_bytes_put_lp(&b, key); /* same bytes as before; refuses a length a u32 cannot hold */
	if(value) pchie_bytes_put_lp(&b, value);
	if(b.oom)
	{
		pchie_bytes_free(&b);
		return false;
	}
	const pchie_chain_record rec = {PCHIE_REC_CUSTOM, b.p, b.n};
	const char *err = NULL;
	const bool ok = pchie_chain_append(pp->journal, &rec, &err);
	pchie_bytes_free(&b);
	return ok;
}

static pillar_entry *find_entry(pchie_pillars *pp, pchie_pillar_kind kind, const char *key)
{
	pillar_set *set = &pp->sets[kind];
	for(size_t i = 0; i < set->n; ++i)
		if(strcmp(set->items[i].key, key) == 0) return &set->items[i];
	return NULL;
}

static void note_memory_key(pchie_pillars *pp, pchie_pillar_kind kind, const char *key)
{
	if(kind != PCHIE_PILLAR_MEMORY || !pp->mem_next) return;
	unsigned num = 0;
	if(sscanf(key, "mem-%u", &num) == 1 && num >= pp->mem_next) pp->mem_next = num + 1;
}

static bool set_entry(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, int state, pchie_err *err)
{
	if(!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !key || !value)
	{
		if(err) pchie_err_set(err, "pillars: bad kind, key, or value");
		return false;
	}
	pillar_entry *e = find_entry(pp, kind, key);
	if(e)
	{
		char *v = xstrdup(value);
		if(!v)
		{
			if(err) pchie_err_set(err, "pillars: out of memory");
			return false;
		}
		free(e->value);
		e->value = v;
		e->state = state;
		note_memory_key(pp, kind, key);
		return true;
	}
	pillar_set *set = &pp->sets[kind];
	if(set->n == set->cap)
	{
		const size_t cap = set->cap ? set->cap * 2 : 16;
		pillar_entry *items = realloc(set->items, cap * sizeof *items);
		if(!items)
		{
			if(err) pchie_err_set(err, "pillars: out of memory");
			return false;
		}
		set->items = items;
		set->cap = cap;
	}
	char *k = xstrdup(key), *v = xstrdup(value);
	if(!k || !v)
	{
		free(k);
		free(v);
		if(err) pchie_err_set(err, "pillars: out of memory");
		return false;
	}
	set->items[set->n++] = (pillar_entry){k, v, state};
	note_memory_key(pp, kind, key);
	return true;
}

/* Mutation order (P3, Dec 5, 2026 review): the journal seal goes FIRST, the in-memory
 * mutation SECOND. A pillar act that cannot be sealed must leave the pillar exactly as
 * it was; sealing first is what guarantees that, because a failed seal returns before
 * any state moves. The residual divergence runs the other way and is an allocation
 * corner only: if the seal succeeds and the mutation then fails (out of memory inside
 * set_entry), the journal holds an act the state does not. That corner is accepted and
 * stated here rather than hidden. The fault-injection test in tests/test_pillars.c pins
 * the seal-failure direction against a chain whose appends refuse. */
bool pchie_pillars_propose(
	pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, pchie_err *err)
{
	if(!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !key || !value)
	{
		if(err) pchie_err_set(err, "pillars: bad kind, key, or value");
		return false;
	}
	if(!journal_event(pp, PCHIE_PILLAR_EV_PROPOSE, kind, key, value))
	{
		if(err) pchie_err_set(err, "pillars: journal seal failed");
		return false;
	}
	return set_entry(pp, kind, key, value, PCHIE_ENTRY_PROPOSED, err);
}

bool pchie_pillars_accept(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, pchie_err *err)
{
	pillar_entry *e = pp ? find_entry(pp, kind, key) : NULL;
	if(!e)
	{
		if(err) pchie_err_set(err, "pillars: no such entry to accept");
		return false;
	}
	if(!journal_event(pp, PCHIE_PILLAR_EV_ACCEPT, kind, key, NULL))
	{
		if(err) pchie_err_set(err, "pillars: journal seal failed");
		return false;
	}
	e->state = PCHIE_ENTRY_DECIDED;
	return true;
}

bool pchie_pillars_amend(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, pchie_err *err)
{
	if(!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !key || !value)
	{
		if(err) pchie_err_set(err, "pillars: bad kind, key, or value");
		return false;
	}
	if(!journal_event(pp, PCHIE_PILLAR_EV_AMEND, kind, key, value))
	{
		if(err) pchie_err_set(err, "pillars: journal seal failed");
		return false;
	}
	if(!set_entry(pp, kind, key, value, PCHIE_ENTRY_DECIDED, err)) return false;
	return true;
}

bool pchie_pillars_get(
	pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char **value_out, int *state_out)
{
	if(!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !key) return false;
	pillar_entry *e = find_entry(pp, kind, key);
	if(!e) return false;
	if(!journal_event(pp, PCHIE_PILLAR_EV_READ, kind, key, NULL)) return false;
	if(value_out) *value_out = e->value;
	if(state_out) *state_out = e->state;
	return true;
}

size_t pchie_pillars_count(const pchie_pillars *pp, pchie_pillar_kind kind)
{
	if(!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT) return 0;
	return pp->sets[kind].n;
}

bool pchie_pillars_mood_set(pchie_pillars *pp, const char *axis, int value, pchie_err *err)
{
	if(value < -100 || value > 100)
	{
		if(err) pchie_err_set(err, "pillars: mood axis value out of range [-100, 100]");
		return false;
	}
	char buf[16];
	snprintf(buf, sizeof buf, "%d", value);
	return pchie_pillars_amend(pp, PCHIE_PILLAR_MOOD, axis, buf, err);
}

bool pchie_pillars_mood_get(pchie_pillars *pp, const char *axis, int *value_out)
{
	const char *v = NULL;
	if(!pchie_pillars_get(pp, PCHIE_PILLAR_MOOD, axis, &v, NULL)) return false;
	char *end = NULL;
	const long n = strtol(v, &end, 10);
	if(!end || *end != '\0') return false;
	if(n < -100 || n > 100) return false; /* an axis outside the range is not a mood */
	if(value_out) *value_out = (int)n;
	return true;
}

/* Parse a stored EMOTION value: canonical decimal only (digits, no sign, no leading
 * zero unless the value is exactly "0"), in [0, 255]. Anything else is refused: an
 * emotion file that does not speak the canonical form is not an emotion file. */
static bool parse_emotion_value(const char *v, uint8_t *out)
{
	if(!v || !*v) return false;
	if(v[0] == '0' && v[1] != '\0') return false; /* leading zero: not canonical */
	unsigned n = 0;
	for(const char *p = v; *p; ++p)
	{
		if(*p < '0' || *p > '9') return false;
		n = n * 10 + (unsigned)(*p - '0');
		if(n > 255) return false;
	}
	if(out) *out = (uint8_t)n;
	return true;
}

bool pchie_pillars_emotion_set(pchie_pillars *pp, const char *category, uint8_t value, pchie_err *err)
{
	if(pchie_pillars_emotion_index(category) < 0)
	{
		if(err) pchie_err_set(err, "pillars: '%s' is not an emotion category", category ? category : "(null)");
		return false;
	}
	char buf[8];
	snprintf(buf, sizeof buf, "%u", (unsigned)value);
	/* A set is a proposal until decided: the propose verb, unchanged. The model
	 * decides an intensity with pchie_pillars_accept, as with any other entry. */
	return pchie_pillars_propose(pp, PCHIE_PILLAR_EMOTION, category, buf, err);
}

bool pchie_pillars_emotion_get(pchie_pillars *pp, const char *category, uint8_t *value_out)
{
	if(pchie_pillars_emotion_index(category) < 0) return false;
	const char *v = NULL;
	if(!pchie_pillars_get(pp, PCHIE_PILLAR_EMOTION, category, &v, NULL)) return false;
	return parse_emotion_value(v, value_out);
}

bool pchie_pillars_remember(pchie_pillars *pp, const char *text, char *id_out, size_t id_cap, pchie_err *err)
{
	if(!pp || !text)
	{
		if(err) pchie_err_set(err, "pillars: nothing to remember");
		return false;
	}
	/* The next sequential id: one past the highest mem-NNNN already held. */
	unsigned next = 1;
	if(pp->mem_next) next = pp->mem_next;
	else
	{
		const pillar_set *set = &pp->sets[PCHIE_PILLAR_MEMORY];
		for(size_t i = 0; i < set->n; ++i)
		{
			unsigned num = 0;
			if(sscanf(set->items[i].key, "mem-%u", &num) == 1 && num >= next) next = num + 1;
		}
	}
	pp->mem_next = next; /* advanced by the insert itself, so a failed amend keeps this id */
	char id[32];
	snprintf(id, sizeof id, "mem-%04u", next);
	if(!pchie_pillars_amend(pp, PCHIE_PILLAR_MEMORY, id, text, err)) return false;
	if(id_out && id_cap > 0) snprintf(id_out, id_cap, "%s", id);
	return true;
}

bool pchie_pillars_sample(
	const pchie_pillars *pp, pchie_pillar_kind kind, size_t max_entries, pchie_buf *out, pchie_err *err)
{
	if(!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !out)
	{
		if(err) pchie_err_set(err, "pillars: bad sample request");
		return false;
	}
	const pillar_set *set = &pp->sets[kind];
	const size_t n = set->n < max_entries ? set->n : max_entries;
	for(size_t i = 0; i < n; ++i)
	{
		const pillar_entry *e = &set->items[i];
		uint8_t tmp[4];
		const uint32_t kl = (uint32_t)strlen(e->key), vl = (uint32_t)strlen(e->value);
		for(int k = 0; k < 4; ++k)
			tmp[k] = (uint8_t)(kl >> (24 - 8 * k));
		if(!pchie_buf_append(out, tmp, 4) || !pchie_buf_append(out, e->key, kl)) return false;
		for(int k = 0; k < 4; ++k)
			tmp[k] = (uint8_t)(vl >> (24 - 8 * k));
		if(!pchie_buf_append(out, tmp, 4) || !pchie_buf_append(out, e->value, vl)) return false;
	}
	return true;
}

/* Canonical serialization of one pillar (also the on-disk format, plus the header). */
static bool serialize(const pchie_pillars *pp, pchie_pillar_kind kind, bool with_header, pchie_buf *out)
{
	if(with_header)
	{
		if(!pchie_buf_append_str(out, "PCHIE-PILLAR 1\nKIND ")) return false;
		if(!pchie_buf_append_str(out, PILLAR_NAMES[kind])) return false;
		if(!pchie_buf_append_str(out, "\n")) return false;
	}
	const pillar_set *set = &pp->sets[kind];
	for(size_t i = 0; i < set->n; ++i)
	{
		const pillar_entry *e = &set->items[i];
		if(!pchie_buf_printf(out, "E %s %zu %zu\n", e->state == PCHIE_ENTRY_DECIDED ? "DECIDED" : "PROPOSED",
							 strlen(e->key), strlen(e->value)))
			return false;
		if(!pchie_buf_append(out, e->key, strlen(e->key))) return false;
		if(!pchie_buf_append_str(out, "\n")) return false;
		if(!pchie_buf_append(out, e->value, strlen(e->value))) return false;
		if(!pchie_buf_append_str(out, "\n")) return false;
	}
	if(with_header && !pchie_buf_append_str(out, "END\n")) return false;
	return true;
}

void pchie_pillars_digest(const pchie_pillars *pp, pchie_pillar_kind kind, uint8_t out[32])
{
	pchie_buf b;
	pchie_buf_init(&b);
	serialize(pp, kind, true, &b);
	pchie_sha256(b.data, b.len, out);
	pchie_buf_free(&b);
}

/* Write a file and push it to the disk before returning, so a rename that follows cannot
 * reach the disk ahead of the data (code review M9, Dec 7, 2026). */
static bool write_file_durable(const char *path, const pchie_buf *b)
{
	FILE *f = fopen(path, "wb");
	if(!f) return false;
	bool ok = b->len == 0 || fwrite(b->data, 1, b->len, f) == b->len;
	ok = fflush(f) == 0 && ok;
#if defined(_WIN32)
	ok = ok && _commit(_fileno(f)) == 0;
#else
	ok = ok && fsync(fileno(f)) == 0;
#endif
	return fclose(f) == 0 && ok;
}

/* Push a folder's entries (here, a finished rename) to the disk. Best effort: some file
 * systems cannot sync a folder. Windows has no such step; MOVEFILE_WRITE_THROUGH covers it. */
static bool sync_parent_folder(const char *path)
{
#if !defined(_WIN32)
	char dir[1088];
	const char *slash = strrchr(path, '/');
	if(!slash)
	{
		dir[0] = '.';
		dir[1] = 0;
	}
	else
	{
		const size_t n = (size_t)(slash - path);
		if(n == 0 || n >= sizeof dir)
		{
			if(n != 0) return false;
			dir[0] = '/';
			dir[1] = 0;
		}
		else
		{
			memcpy(dir, path, n);
			dir[n] = 0;
		}
	}
	const int fd = open(dir, O_RDONLY);
	if(fd < 0) return false;
	/* E-003: the sync result is reported, not swallowed in a best-effort
	 * branch; the caller (write_file_atomic) returns bool and propagates. */
	bool ok = fsync(fd) == 0;
	close(fd);
	return ok;
#else
	(void)path;
	return true;
#endif
}

/* Write via a sibling temp file pushed to the disk, then rename over the target and sync the
 * folder: a crash or power loss mid-save leaves either the old pillar file or the new one,
 * never a torn file. This is per file: a crash between two pillar files can still leave some
 * pillars from the new save and some from the old one. */
static bool write_file_atomic(const char *path, const pchie_buf *b)
{
	/* A unique sibling temp file, created exclusively, so two writers of the same
	 * pillar never share one temp file (the pet session's writer lock only covers
	 * sessions). */
	char tmp[1088];
	static unsigned seq = 0;
#ifdef _WIN32
	const unsigned long pid = (unsigned long)_getpid();
#else
	const unsigned long pid = (unsigned long)getpid();
#endif
	const int n = snprintf(tmp, sizeof tmp, "%s.tmp-%lu-%u", path, pid, ++seq);
	if(n <= 0 || (size_t)n >= sizeof tmp) return false;
	{
		const int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
		if(fd < 0) return false;
		close(fd);
	}
	if(!write_file_durable(tmp, b))
	{
		remove(tmp);
		return false;
	}
#if defined(_WIN32)
	/* Windows rename() refuses to replace an existing file; MoveFileEx does it in one step. */
	if(!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
	{
#else
	if(rename(tmp, path) != 0)
	{
#endif
		remove(tmp);
		return false;
	}
	/* E-003: propagate a failed folder sync as a failed atomic write. */
	return sync_parent_folder(path);
}

/* Read a whole file. NULL with *missing true: there is no such file. NULL with *missing
 * false: the file is there but could not be read (permissions, a folder in its place, an
 * I/O error, or no memory), which a caller must not mistake for an empty pillar
 * (code review M4, Dec 7, 2026). */
static uint8_t *read_file(const char *path, size_t *len_out, bool *missing)
{
	*missing = false;
	errno = 0;
	FILE *f = fopen(path, "rb");
	if(!f)
	{
		*missing = errno == ENOENT;
		return NULL;
	}
	size_t cap = 4096, n = 0;
	uint8_t *buf = malloc(cap);
	if(!buf)
	{
		fclose(f);
		return NULL;
	}
	for(;;)
	{
		if(n > PCHIE_PILLAR_FILE_MAX)
		{
			/* A damaged or oversized file is refused instead of read whole into memory. */
			free(buf);
			fclose(f);
			return NULL;
		}
		if(n == cap)
		{
			cap *= 2;
			uint8_t *grown = realloc(buf, cap);
			if(!grown)
			{
				free(buf);
				fclose(f);
				return NULL;
			}
			buf = grown;
		}
		const size_t got = fread(buf + n, 1, cap - n, f);
		n += got;
		if(got == 0) break;
	}
	const bool bad = ferror(f) != 0;
	fclose(f);
	if(bad)
	{
		free(buf);
		return NULL;
	}
	*len_out = n;
	return buf;
}

/* Parse one pillar file's bytes into its set (the set is cleared first). */
static bool parse_pillar(pchie_pillars *pp, pchie_pillar_kind kind, const uint8_t *data, size_t len, pillar_set *into,
						 pchie_err *err)
{
	/* Parse into a private set; the caller swaps it in only when the whole load
	 * succeeds, so a failed load leaves the live pillars as they were. */
	pillar_set scratch = {0};
	pillar_set *set = &scratch;
	/* Work on a NUL-terminated copy so line scans are safe; entry payloads are taken by
	 * length from the buffer, not by string scans. */
	char *text = malloc(len + 1);
	if(!text)
	{
		if(err) pchie_err_set(err, "pillars: out of memory");
		return false;
	}
	memcpy(text, data, len);
	text[len] = '\0';
	size_t pos = 0;
	bool ok = false;
	char expect[64];
	snprintf(expect, sizeof expect, "PCHIE-PILLAR 1\nKIND %s\n", PILLAR_NAMES[kind]);
	const size_t elen = strlen(expect);
	if(len < elen || memcmp(text, expect, elen) != 0)
	{
		if(err) pchie_err_set(err, "pillars: bad pillar file header");
		goto done;
	}
	pos = elen;
	for(;;)
	{
		if(pos + 4 <= len && memcmp(text + pos, "END\n", 4) == 0)
		{
			if(pos + 4 != len)
			{
				if(err) pchie_err_set(err, "pillars: data after END");
				break;
			}
			ok = true;
			break;
		}
		char state[16];
		size_t kl = 0, vl = 0;
		int used = 0;
		if(sscanf(text + pos, "E %15s %zu %zu%n", state, &kl, &vl, &used) != 3)
		{
			if(err) pchie_err_set(err, "pillars: bad entry header");
			goto done;
		}
		int st;
		if(strcmp(state, "DECIDED") == 0)
			st = PCHIE_ENTRY_DECIDED;
		else if(strcmp(state, "PROPOSED") == 0)
			st = PCHIE_ENTRY_PROPOSED;
		else
		{
			if(err) pchie_err_set(err, "pillars: bad entry state");
			goto done;
		}
		pos += (size_t)used;
		if(pos >= len || text[pos] != '\n')
		{
			if(err) pchie_err_set(err, "pillars: truncated entry");
			goto done;
		}
		++pos;
		/* Overflow-safe bounds: kl/vl come from the file, so each must first fit the
		 * remaining bytes on its own before any sum involving them is trusted. */
		if(kl > len || vl > len || kl + 1 + vl + 1 > len - pos || text[pos + kl] != '\n' ||
		   text[pos + kl + 1 + vl] != '\n')
		{
			if(err) pchie_err_set(err, "pillars: truncated entry payload");
			goto done;
		}
		char *key = malloc(kl + 1), *value = malloc(vl + 1);
		if(!key || !value)
		{
			free(key);
			free(value);
			if(err) pchie_err_set(err, "pillars: out of memory");
			goto done;
		}
		memcpy(key, text + pos, kl);
		key[kl] = '\0';
		memcpy(value, text + pos + kl + 1, vl);
		value[vl] = '\0';
		pos += kl + 1 + vl + 1;
		if(memchr(key, '\0', kl) || memchr(value, '\0', vl))
		{
			/* An embedded NUL would shorten the stored string without changing the file. */
			if(err) pchie_err_set(err, "pillars: an entry contains a NUL byte");
			free(key);
			free(value);
			goto done;
		}
		/* EMOTION is a closed vocabulary carrying U8 values: an entry naming any
		 * other key, or a value outside the canonical [0, 255] decimal form,
		 * refuses the whole load, fail closed (the mood range law, at the gate). */
		if(kind == PCHIE_PILLAR_EMOTION && (pchie_pillars_emotion_index(key) < 0 || !parse_emotion_value(value, NULL)))
		{
			if(err)
				pchie_err_set(err,
							  "pillars: emotion entry '%s' is not one of the 34 categories, or its value "
							  "is not a canonical U8",
							  key);
			free(key);
			free(value);
			goto done;
		}
		/* Insert without journaling: loading is its own journaled act (one record). */
		pillar_entry *e = NULL;
		for(size_t i = 0; i < set->n; ++i)
			if(strcmp(set->items[i].key, key) == 0) e = &set->items[i];
		if(e)
		{
			if(err) pchie_err_set(err, "pillars: duplicate key '%s'", key);
			free(key);
			free(value);
			goto done;
		}
		else
		{
			if(set->n == set->cap)
			{
				const size_t cap2 = set->cap ? set->cap * 2 : 16;
				pillar_entry *items = realloc(set->items, cap2 * sizeof *items);
				if(!items)
				{
					free(key);
					free(value);
					if(err) pchie_err_set(err, "pillars: out of memory");
					goto done;
				}
				set->items = items;
				set->cap = cap2;
			}
			set->items[set->n++] = (pillar_entry){key, value, st};
		}
	}
done:
	free(text);
	if(ok)
	{
		/* into == NULL: the result replaces pp's own set (the emotion verifier's scratch). */
		pillar_set *dst = into ? into : &pp->sets[kind];
		if(!into)
			for(size_t i = 0; i < dst->n; ++i)
			{
				free(dst->items[i].key);
				free(dst->items[i].value);
			}
		if(!into) free(dst->items);
		*dst = scratch;
	}
	else
	{
		for(size_t i = 0; i < scratch.n; ++i)
		{
			free(scratch.items[i].key);
			free(scratch.items[i].value);
		}
		free(scratch.items);
	}
	return ok;
}

static bool pillar_path(char *out, size_t cap, const char *dir, pchie_pillar_kind kind)
{
	const int n = snprintf(out, cap, "%s/%s", dir, PILLAR_FILES[kind]);
	return n > 0 && (size_t)n < cap;
}

/* ---- the pillar generation manifest (Dec 30, 2026 review, M9) ----
 * Each pillar file is replaced atomically, but the five are replaced one after
 * another, so a crash in between can leave some from the new save and some from
 * the old. pillars.manifest names the digest of the generation a save committed
 * and is written last. Before a save replaces anything, the generation on disk
 * is retained in pillars-prev/ unless that folder already holds the committed
 * generation and the live files do not (an earlier save that did not finish).
 * A load that finds the live files different from the manifest rolls them back
 * from pillars-prev/. Folders saved before manifests existed have none and load
 * as they always did. The pet session keeps its own checkpoint and prev-gen/. */
static const char MANIFEST_FILE[] = "pillars.manifest";
static const char PREV_DIR[] = "pillars-prev";

static bool join2(char *out, size_t cap, const char *dir, const char *name)
{
	const int n = snprintf(out, cap, "%s/%s", dir, name);
	return n > 0 && (size_t)n < cap;
}

/* SHA-256 over the five pillar files of dir, each framed by its byte length; a
 * missing file hashes as a sentinel length. */
static bool dir_digest(const char *dir, uint8_t out[32])
{
	pchie_sha256_ctx c;
	pchie_sha256_init(&c);
	for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
	{
		char path[1200];
		if(!pillar_path(path, sizeof path, dir, (pchie_pillar_kind)k)) return false;
		size_t len = 0;
		bool missing = false;
		uint8_t *data = read_file(path, &len, &missing);
		uint8_t frame[8];
		if(!data && !missing) return false;
		const uint64_t v = data ? (uint64_t)len : UINT64_MAX;
		for(int i = 0; i < 8; ++i)
			frame[i] = (uint8_t)(v >> (56 - 8 * i));
		pchie_sha256_update(&c, frame, 8);
		if(data) pchie_sha256_update(&c, data, len);
		free(data);
	}
	pchie_sha256_final(&c, out);
	return true;
}

static void hex64(const uint8_t *h, char out[65])
{
	static const char d[] = "0123456789abcdef";
	for(int i = 0; i < 32; ++i)
	{
		out[2 * i] = d[h[i] >> 4];
		out[2 * i + 1] = d[h[i] & 15];
	}
	out[64] = 0;
}

/* Reads pillars.manifest: 1 present, 0 missing, -1 present but not canonical. */
static int read_manifest(const char *dir, uint64_t *generation, uint8_t digest[32])
{
	char path[1200];
	if(!join2(path, sizeof path, dir, MANIFEST_FILE)) return -1;
	size_t len = 0;
	bool missing = false;
	uint8_t *data = read_file(path, &len, &missing);
	if(!data) return missing ? 0 : -1;
	char *text = malloc(len + 1);
	if(!text)
	{
		free(data);
		return -1;
	}
	memcpy(text, data, len);
	text[len] = 0;
	free(data);
	unsigned long long g = 0;
	char hx[80] = {0};
	int used = 0;
	bool ok = sscanf(text, "PCHIE-PILLARS 1\ngeneration %llu\ndigest %64[0-9a-f]\nEND\n%n", &g, hx, &used) == 2 &&
			  (size_t)used == len && strlen(hx) == 64 && g >= 1;
	for(int i = 0; ok && i < 32; ++i)
	{
		unsigned v = 0;
		ok = sscanf(hx + 2 * i, "%2x", &v) == 1;
		digest[i] = (uint8_t)v;
	}
	free(text);
	if(!ok) return -1;
	*generation = g;
	return 1;
}

static bool copy_durable(const char *from, const char *to)
{
	size_t len = 0;
	bool missing = false;
	uint8_t *data = read_file(from, &len, &missing);
	if(!data) return false;
	pchie_buf b = {0};
	const bool ok = pchie_buf_append(&b, data, len) && write_file_atomic(to, &b);
	pchie_buf_free(&b);
	free(data);
	return ok;
}

/* Retain the committed generation in pillars-prev/ before a save replaces it. */
static bool retain_generation(const char *dir, pchie_err *err)
{
	uint64_t gen = 0;
	uint8_t committed[32], live[32], kept[32];
	const int m = read_manifest(dir, &gen, committed);
	if(m < 0)
	{
		if(err) pchie_err_set(err, "pillars: %s is not a canonical pillar manifest; refusing to save over it", MANIFEST_FILE);
		return false;
	}
	char prev[1088];
	if(!join2(prev, sizeof prev, dir, PREV_DIR))
	{
		if(err) pchie_err_set(err, "pillars: path too long");
		return false;
	}
	if(m == 1)
	{
		char sub[1088];
		if(!dir_digest(dir, live) || !join2(sub, sizeof sub, prev, "x"))
		{
			if(err) pchie_err_set(err, "pillars: cannot read the pillar files");
			return false;
		}
		if(memcmp(live, committed, 32) != 0 && dir_digest(prev, kept) && memcmp(kept, committed, 32) == 0)
			return true; /* the live files are an unfinished save; pillars-prev/ still holds the committed one */
	}
#ifdef _WIN32
	(void)_mkdir(prev);
#else
	(void)mkdir(prev, 0700);
#endif
	for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
	{
		char src[1200], dst[1200];
		if(!pillar_path(src, sizeof src, dir, (pchie_pillar_kind)k) ||
		   !pillar_path(dst, sizeof dst, prev, (pchie_pillar_kind)k))
		{
			if(err) pchie_err_set(err, "pillars: path too long");
			return false;
		}
		size_t len = 0;
		bool missing = false;
		uint8_t *data = read_file(src, &len, &missing);
		if(!data && missing)
		{
			remove(dst);
			continue;
		}
		free(data);
		if(!data || !copy_durable(src, dst))
		{
			if(err) pchie_err_set(err, "pillars: could not retain %s in %s", src, prev);
			return false;
		}
	}
	return true;
}

static bool write_manifest(const char *dir, pchie_err *err)
{
	uint64_t gen = 0;
	uint8_t old[32], digest[32];
	const int m = read_manifest(dir, &gen, old);
	if(m < 0) gen = 0;
	if(!dir_digest(dir, digest))
	{
		if(err) pchie_err_set(err, "pillars: cannot read back the saved pillar files");
		return false;
	}
	char hx[65], text[256], path[1200];
	hex64(digest, hx);
	snprintf(text, sizeof text, "PCHIE-PILLARS 1\ngeneration %llu\ndigest %s\nEND\n", (unsigned long long)gen + 1, hx);
	pchie_buf b = {0};
	const bool ok = join2(path, sizeof path, dir, MANIFEST_FILE) && pchie_buf_append_str(&b, text) &&
					write_file_atomic(path, &b);
	pchie_buf_free(&b);
	if(!ok && err) pchie_err_set(err, "pillars: could not write %s", MANIFEST_FILE);
	return ok;
}

/* Roll the live files back to the committed generation kept in pillars-prev/. */
static bool rollback_generation(const char *dir, const uint8_t committed[32], pchie_err *err)
{
	char prev[1088];
	uint8_t kept[32];
	if(!join2(prev, sizeof prev, dir, PREV_DIR) || !dir_digest(prev, kept) || memcmp(kept, committed, 32) != 0)
	{
		if(err)
			pchie_err_set(err, "pillars: the pillar files match neither %s nor the retained generation in %s; "
							   "refusing to load a mixed generation",
						  MANIFEST_FILE, PREV_DIR);
		return false;
	}
	for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
	{
		char src[1200], dst[1200];
		pillar_path(src, sizeof src, prev, (pchie_pillar_kind)k);
		pillar_path(dst, sizeof dst, dir, (pchie_pillar_kind)k);
		size_t len = 0;
		bool missing = false;
		uint8_t *data = read_file(src, &len, &missing);
		if(!data && missing)
		{
			remove(dst);
			continue;
		}
		free(data);
		if(!data || !copy_durable(src, dst))
		{
			if(err) pchie_err_set(err, "pillars: could not restore %s from %s", dst, prev);
			return false;
		}
	}
	return true;
}

bool pchie_pillars_save(pchie_pillars *pp, const char *dir, pchie_err *err)
{
	if(!pp || !dir)
	{
		if(err) pchie_err_set(err, "pillars: bad save target");
		return false;
	}
	if(!retain_generation(dir, err)) return false;
	for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
	{
		pchie_buf b;
		pchie_buf_init(&b);
		char path[1024];
		const bool ok = serialize(pp, (pchie_pillar_kind)k, true, &b) &&
						pillar_path(path, sizeof path, dir, (pchie_pillar_kind)k) && write_file_atomic(path, &b);
		pchie_buf_free(&b);
		if(!ok)
		{
			if(err) pchie_err_set(err, "pillars: save failed");
			return false;
		}
		if(pp->journal)
		{
			pchie_bytebuf jb;
			pchie_bytes_init(&jb);
			pchie_bytes_put_u8(&jb, PCHIE_PILLAR_EV_SAVE);
			pchie_bytes_put_u8(&jb, (uint8_t)k);
			pchie_bytes_put_u64be(&jb, (uint64_t)pp->sets[k].n);
			const pchie_chain_record rec = {PCHIE_REC_CUSTOM, jb.p, jb.n};
			const char *e2 = NULL;
			/* The file is written, but a save the journal cannot record is a gap in the
			 * self's history: fail the act, as every other pillar act does (code review M3). */
			const bool sealed = !jb.oom && pchie_chain_append(pp->journal, &rec, &e2);
			pchie_bytes_free(&jb);
			if(!sealed)
			{
				if(err)
					pchie_err_set(err, "pillars: the save record could not be sealed (%s)", e2 ? e2 : "out of memory");
				return false;
			}
		}
	}
	return write_manifest(dir, err);
}

/* A linked load record: u8 kind | u64be entry count | previous sitting head[32]. Unlike the
 * plain load's record, a seal failure here fails the load: the link is the point. */
static bool seal_load(pchie_pillars *pp, pchie_pillar_kind kind, const uint8_t link[32], pchie_err *err)
{
	pchie_bytebuf jb;
	pchie_bytes_init(&jb);
	pchie_bytes_put_u8(&jb, PCHIE_PILLAR_EV_LOAD);
	pchie_bytes_put_u8(&jb, (uint8_t)kind);
	pchie_bytes_put_u64be(&jb, (uint64_t)pp->sets[kind].n);
	pchie_bytes_put(&jb, link, 32);
	const pchie_chain_record rec = {PCHIE_REC_CUSTOM, jb.p, jb.n};
	const char *e2 = NULL;
	const bool ok = !jb.oom && pchie_chain_append(pp->journal, &rec, &e2);
	pchie_bytes_free(&jb);
	if(!ok && err)
		pchie_err_set(err, "pillars: the linked load record could not be sealed (%s)", e2 ? e2 : "out of memory");
	return ok;
}
/* link == NULL: the plain load (a missing file loads empty and seals nothing). link != NULL:
 * every pillar seals its 0x74 record, missing or not, and each record carries the
 * previous sitting's head after the entry count. */
static void set_free(pillar_set *set)
{
	for(size_t i = 0; i < set->n; ++i)
	{
		free(set->items[i].key);
		free(set->items[i].value);
	}
	free(set->items);
	memset(set, 0, sizeof *set);
}

/* The load is transactional: every pillar file is read and parsed into a private
 * set first, and the live pillars are replaced only when all five parsed. The
 * journal records are sealed after the swap, so a refused load seals nothing. */
static bool load_impl(pchie_pillars *pp, const char *dir, const uint8_t *link, bool manifest, pchie_err *err)
{
	if(!pp || !dir)
	{
		if(err) pchie_err_set(err, "pillars: bad load source");
		return false;
	}
	if(manifest)
	{
		uint64_t gen = 0;
		uint8_t committed[32], live[32];
		const int m = read_manifest(dir, &gen, committed);
		if(m < 0)
		{
			if(err) pchie_err_set(err, "pillars: %s is not a canonical pillar manifest; refusing to load", MANIFEST_FILE);
			return false;
		}
		if(m == 1)
		{
			if(!dir_digest(dir, live))
			{
				if(err) pchie_err_set(err, "pillars: cannot read the pillar files");
				return false;
			}
			if(memcmp(live, committed, 32) != 0 && !rollback_generation(dir, committed, err)) return false;
		}
	}
	pillar_set staged[PCHIE_PILLAR_COUNT] = {{0}};
	bool existed[PCHIE_PILLAR_COUNT] = {false};
	bool ok = true;
	for(int k = 0; ok && k < PCHIE_PILLAR_COUNT; ++k)
	{
		char path[1024];
		if(!pillar_path(path, sizeof path, dir, (pchie_pillar_kind)k))
		{
			if(err) pchie_err_set(err, "pillars: path too long");
			ok = false;
			break;
		}
		size_t len = 0;
		bool missing = false;
		uint8_t *data = read_file(path, &len, &missing);
		if(!data && !missing)
		{
			if(err)
				pchie_err_set(err,
							  "pillars: %s is there but could not be read, or is larger than %lu bytes; refusing to "
							  "load it as an empty pillar",
							  path, (unsigned long)PCHIE_PILLAR_FILE_MAX);
			ok = false;
			break;
		}
		if(!data) continue; /* a missing pillar file loads as an empty pillar */
		existed[k] = true;
		ok = parse_pillar(pp, (pchie_pillar_kind)k, data, len, &staged[k], err);
		free(data);
	}
	if(!ok)
	{
		for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
			set_free(&staged[k]);
		return false;
	}
	for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
	{
		set_free(&pp->sets[k]);
		pp->sets[k] = staged[k];
	}
	pp->mem_next = 0; /* a load replaces the memory set */
	for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
	{
		if(link)
		{
			if(!seal_load(pp, (pchie_pillar_kind)k, link, err)) return false;
		}
		else if(pp->journal && existed[k]) /* a missing file seals nothing on a plain load */
		{
			pchie_bytebuf jb;
			pchie_bytes_init(&jb);
			pchie_bytes_put_u8(&jb, PCHIE_PILLAR_EV_LOAD);
			pchie_bytes_put_u8(&jb, (uint8_t)k);
			pchie_bytes_put_u64be(&jb, (uint64_t)pp->sets[k].n);
			const pchie_chain_record rec = {PCHIE_REC_CUSTOM, jb.p, jb.n};
			const char *e2 = NULL;
			const bool sealed = !jb.oom && pchie_chain_append(pp->journal, &rec, &e2);
			pchie_bytes_free(&jb);
			if(!sealed)
			{
				if(err)
					pchie_err_set(err, "pillars: the load record could not be sealed (%s)", e2 ? e2 : "out of memory");
				return false;
			}
		}
	}
	return true;
}

bool pchie_pillars_load(pchie_pillars *pp, const char *dir, pchie_err *err)
{
	return load_impl(pp, dir, NULL, true, err);
}

/* For a caller that keeps its own commit record over the same folder (the pet
 * session's checkpoint and prev-gen/): the files on disk are taken as they stand,
 * because that caller has already rolled them back to its committed generation,
 * which may be older than the last pillar save the manifest names. */
bool pchie_pillars_load_as_is(pchie_pillars *pp, const char *dir, pchie_err *err)
{
	return load_impl(pp, dir, NULL, false, err);
}

bool pchie_pillars_load_linked_as_is(pchie_pillars *pp, const char *dir, const uint8_t prev_head[32], pchie_err *err)
{
	if(!prev_head)
	{
		if(err) pchie_err_set(err, "pillars: a linked load needs the previous sitting's head");
		return false;
	}
	if(!pp || !pp->journal)
	{
		if(err) pchie_err_set(err, "pillars: a linked load needs a bound journal (the link is a journal record)");
		return false;
	}
	return load_impl(pp, dir, prev_head, false, err);
}

bool pchie_pillars_load_linked(pchie_pillars *pp, const char *dir, const uint8_t prev_head[32], pchie_err *err)
{
	if(!prev_head)
	{
		if(err) pchie_err_set(err, "pillars: a linked load needs the previous sitting's head");
		return false;
	}
	if(!pp || !pp->journal)
	{
		if(err) pchie_err_set(err, "pillars: a linked load needs a bound journal (the link is a journal record)");
		return false;
	}
	return load_impl(pp, dir, prev_head, true, err);
}

bool pchie_pillars_emotion_file_verify(const pchie_pillars *pp, const char *dir, pchie_err *err)
{
	if(!pp || !dir)
	{
		if(err) pchie_err_set(err, "pillars: bad emotion verify target");
		return false;
	}
	char path[1024];
	if(!pillar_path(path, sizeof path, dir, PCHIE_PILLAR_EMOTION))
	{
		if(err) pchie_err_set(err, "pillars: path too long");
		return false;
	}
	size_t len = 0;
	bool missing = false;
	uint8_t *data = read_file(path, &len, &missing);
	if(!data && !missing)
	{
		if(err) pchie_err_set(err, "pillars: the emotion file %s is there but could not be read", path);
		return false;
	}
	if(!data)
	{
		/* A missing emotion file is the persisted record of an untouched emotion
		 * pillar: it verifies only against a live pillar that is likewise empty. */
		if(pp->sets[PCHIE_PILLAR_EMOTION].n == 0) return true;
		if(err) pchie_err_set(err, "pillars: emotion file is missing but the live emotion pillar is not empty");
		return false;
	}
	/* Parse the file into a scratch pillar with no journal bound (verification is a
	 * read, not an act), fail-closed at the gate exactly as a load is, then compare
	 * canonical digests: the same identity the module states for journals and tests.
	 * A value-level tamper that keeps the format canonical parses cleanly and is
	 * caught here, by the digest, which is the point of verifying. */
	pchie_pillars *scratch = pchie_pillars_new();
	if(!scratch)
	{
		free(data);
		if(err) pchie_err_set(err, "pillars: out of memory");
		return false;
	}
	const bool parsed = parse_pillar(scratch, PCHIE_PILLAR_EMOTION, data, len, NULL, err);
	free(data);
	if(!parsed)
	{
		pchie_pillars_free(scratch);
		return false;
	}
	uint8_t live[32], filed[32];
	pchie_pillars_digest(pp, PCHIE_PILLAR_EMOTION, live);
	pchie_pillars_digest(scratch, PCHIE_PILLAR_EMOTION, filed);
	pchie_pillars_free(scratch);
	if(memcmp(live, filed, 32) != 0)
	{
		if(err) pchie_err_set(err, "pillars: emotion file does not match the live emotion pillar (digest mismatch)");
		return false;
	}
	return true;
}
