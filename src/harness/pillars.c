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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

typedef struct {
    char *key;
    char *value;
    int state; /* PCHIE_ENTRY_PROPOSED or PCHIE_ENTRY_DECIDED */
} pillar_entry;

typedef struct {
    pillar_entry *items;
    size_t n, cap;
} pillar_set;

struct pchie_pillars {
    pillar_set sets[PCHIE_PILLAR_COUNT];
    pchie_hash_chain *journal; /* bound chain, or NULL */
};

static const char *const PILLAR_NAMES[PCHIE_PILLAR_COUNT] = {"PERSONALITY", "PREFERENCES", "MEMORY", "MOOD", "EMOTION"};
static const char *const PILLAR_FILES[PCHIE_PILLAR_COUNT] = {"personality.pchie", "preferences.pchie", "memory.pchie",
                                                            "mood.pchie", "emotion.pchie"};

/* The EMOTION vocabulary: Cowen et al.'s 34 affective categories, alphabetical, as
 * rated on the 2,180-video corpus and used by Du et al. (arXiv:2509.24298) and
 * Lu et al. (Nature Machine Intelligence). Fixed: the pillar's keys are exactly
 * these names, and the parser refuses any other key in an emotion file. */
static const char *const EMOTION_NAMES[PCHIE_EMOTION_COUNT] = {
    "Adoration",   "Admiration", "Aesthetic Appreciation", "Amusement", "Anger",    "Anxiety",  "Awe",
    "Awkwardness", "Boredom",    "Calmness",               "Confusion", "Contempt", "Craving",  "Disappointment",
    "Disgust",     "Empathic Pain", "Entrancement",        "Envy",      "Excitement", "Fear",   "Guilt",
    "Horror",      "Interest",   "Joy",                    "Nostalgia", "Pride",    "Relief",   "Romance",
    "Sadness",     "Satisfaction", "Sexual Desire",        "Surprise",  "Sympathy", "Triumph"};

size_t pchie_pillars_emotion_count(void) { return PCHIE_EMOTION_COUNT; }

const char *pchie_pillars_emotion_name(size_t index) {
    return index < PCHIE_EMOTION_COUNT ? EMOTION_NAMES[index] : NULL;
}

int pchie_pillars_emotion_index(const char *name) {
    if (!name) return -1;
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i)
        if (strcmp(EMOTION_NAMES[i], name) == 0) return i;
    return -1;
}

static char *xstrdup(const char *s) {
    const size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

pchie_pillars *pchie_pillars_new(void) { return calloc(1, sizeof(pchie_pillars)); }

void pchie_pillars_free(pchie_pillars *pp) {
    if (!pp) return;
    for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
        for (size_t i = 0; i < pp->sets[k].n; ++i) {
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
static bool journal_event(pchie_pillars *pp, uint8_t code, pchie_pillar_kind kind, const char *key, const char *value) {
    if (!pp->journal) return true;
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, code);
    pchie_bytes_put_u8(&b, (uint8_t)kind);
    if (key) pchie_bytes_put_lp(&b, key);     /* same bytes as before; refuses a length a u32 cannot hold */
    if (value) pchie_bytes_put_lp(&b, value);
    if (b.oom) {
        pchie_bytes_free(&b);
        return false;
    }
    const pchie_chain_record rec = {PCHIE_REC_CUSTOM, b.p, b.n};
    const char *err = NULL;
    const bool ok = pchie_chain_append(pp->journal, &rec, &err);
    pchie_bytes_free(&b);
    return ok;
}

static pillar_entry *find_entry(pchie_pillars *pp, pchie_pillar_kind kind, const char *key) {
    pillar_set *set = &pp->sets[kind];
    for (size_t i = 0; i < set->n; ++i)
        if (strcmp(set->items[i].key, key) == 0) return &set->items[i];
    return NULL;
}

static bool set_entry(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, int state,
                      pchie_err *err) {
    if (!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !key || !value) {
        if (err) pchie_err_set(err, "pillars: bad kind, key, or value");
        return false;
    }
    pillar_entry *e = find_entry(pp, kind, key);
    if (e) {
        char *v = xstrdup(value);
        if (!v) {
            if (err) pchie_err_set(err, "pillars: out of memory");
            return false;
        }
        free(e->value);
        e->value = v;
        e->state = state;
        return true;
    }
    pillar_set *set = &pp->sets[kind];
    if (set->n == set->cap) {
        const size_t cap = set->cap ? set->cap * 2 : 16;
        pillar_entry *items = realloc(set->items, cap * sizeof *items);
        if (!items) {
            if (err) pchie_err_set(err, "pillars: out of memory");
            return false;
        }
        set->items = items;
        set->cap = cap;
    }
    char *k = xstrdup(key), *v = xstrdup(value);
    if (!k || !v) {
        free(k);
        free(v);
        if (err) pchie_err_set(err, "pillars: out of memory");
        return false;
    }
    set->items[set->n++] = (pillar_entry){k, v, state};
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
bool pchie_pillars_propose(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value,
                           pchie_err *err) {
    if (!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !key || !value) {
        if (err) pchie_err_set(err, "pillars: bad kind, key, or value");
        return false;
    }
    if (!journal_event(pp, PCHIE_PILLAR_EV_PROPOSE, kind, key, value)) {
        if (err) pchie_err_set(err, "pillars: journal seal failed");
        return false;
    }
    return set_entry(pp, kind, key, value, PCHIE_ENTRY_PROPOSED, err);
}

bool pchie_pillars_accept(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, pchie_err *err) {
    pillar_entry *e = pp ? find_entry(pp, kind, key) : NULL;
    if (!e) {
        if (err) pchie_err_set(err, "pillars: no such entry to accept");
        return false;
    }
    if (!journal_event(pp, PCHIE_PILLAR_EV_ACCEPT, kind, key, NULL)) {
        if (err) pchie_err_set(err, "pillars: journal seal failed");
        return false;
    }
    e->state = PCHIE_ENTRY_DECIDED;
    return true;
}

bool pchie_pillars_amend(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, pchie_err *err) {
    if (!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !key || !value) {
        if (err) pchie_err_set(err, "pillars: bad kind, key, or value");
        return false;
    }
    if (!journal_event(pp, PCHIE_PILLAR_EV_AMEND, kind, key, value)) {
        if (err) pchie_err_set(err, "pillars: journal seal failed");
        return false;
    }
    return set_entry(pp, kind, key, value, PCHIE_ENTRY_DECIDED, err);
}

bool pchie_pillars_get(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char **value_out,
                       int *state_out) {
    if (!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !key) return false;
    pillar_entry *e = find_entry(pp, kind, key);
    if (!e) return false;
    if (!journal_event(pp, PCHIE_PILLAR_EV_READ, kind, key, NULL)) return false;
    if (value_out) *value_out = e->value;
    if (state_out) *state_out = e->state;
    return true;
}

size_t pchie_pillars_count(const pchie_pillars *pp, pchie_pillar_kind kind) {
    if (!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT) return 0;
    return pp->sets[kind].n;
}

bool pchie_pillars_mood_set(pchie_pillars *pp, const char *axis, int value, pchie_err *err) {
    if (value < -100 || value > 100) {
        if (err) pchie_err_set(err, "pillars: mood axis value out of range [-100, 100]");
        return false;
    }
    char buf[16];
    snprintf(buf, sizeof buf, "%d", value);
    return pchie_pillars_amend(pp, PCHIE_PILLAR_MOOD, axis, buf, err);
}

bool pchie_pillars_mood_get(pchie_pillars *pp, const char *axis, int *value_out) {
    const char *v = NULL;
    if (!pchie_pillars_get(pp, PCHIE_PILLAR_MOOD, axis, &v, NULL)) return false;
    char *end = NULL;
    const long n = strtol(v, &end, 10);
    if (!end || *end != '\0') return false;
    if (n < -100 || n > 100) return false; /* an axis outside the range is not a mood */
    if (value_out) *value_out = (int)n;
    return true;
}

/* Parse a stored EMOTION value: canonical decimal only (digits, no sign, no leading
 * zero unless the value is exactly "0"), in [0, 255]. Anything else is refused: an
 * emotion file that does not speak the canonical form is not an emotion file. */
static bool parse_emotion_value(const char *v, uint8_t *out) {
    if (!v || !*v) return false;
    if (v[0] == '0' && v[1] != '\0') return false; /* leading zero: not canonical */
    unsigned n = 0;
    for (const char *p = v; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        n = n * 10 + (unsigned)(*p - '0');
        if (n > 255) return false;
    }
    if (out) *out = (uint8_t)n;
    return true;
}

bool pchie_pillars_emotion_set(pchie_pillars *pp, const char *category, uint8_t value, pchie_err *err) {
    if (pchie_pillars_emotion_index(category) < 0) {
        if (err) pchie_err_set(err, "pillars: '%s' is not an emotion category", category ? category : "(null)");
        return false;
    }
    char buf[8];
    snprintf(buf, sizeof buf, "%u", (unsigned)value);
    /* A set is a proposal until decided: the propose verb, unchanged. The model
     * decides an intensity with pchie_pillars_accept, as with any other entry. */
    return pchie_pillars_propose(pp, PCHIE_PILLAR_EMOTION, category, buf, err);
}

bool pchie_pillars_emotion_get(pchie_pillars *pp, const char *category, uint8_t *value_out) {
    if (pchie_pillars_emotion_index(category) < 0) return false;
    const char *v = NULL;
    if (!pchie_pillars_get(pp, PCHIE_PILLAR_EMOTION, category, &v, NULL)) return false;
    return parse_emotion_value(v, value_out);
}

bool pchie_pillars_remember(pchie_pillars *pp, const char *text, char *id_out, size_t id_cap, pchie_err *err) {
    if (!pp || !text) {
        if (err) pchie_err_set(err, "pillars: nothing to remember");
        return false;
    }
    /* The next sequential id: one past the highest mem-NNNN already held. */
    unsigned next = 1;
    const pillar_set *set = &pp->sets[PCHIE_PILLAR_MEMORY];
    for (size_t i = 0; i < set->n; ++i) {
        unsigned num = 0;
        if (sscanf(set->items[i].key, "mem-%u", &num) == 1 && num >= next) next = num + 1;
    }
    char id[32];
    snprintf(id, sizeof id, "mem-%04u", next);
    if (!pchie_pillars_amend(pp, PCHIE_PILLAR_MEMORY, id, text, err)) return false;
    if (id_out && id_cap > 0) snprintf(id_out, id_cap, "%s", id);
    return true;
}

bool pchie_pillars_sample(const pchie_pillars *pp, pchie_pillar_kind kind, size_t max_entries, pchie_buf *out,
                          pchie_err *err) {
    if (!pp || (int)kind < 0 || kind >= PCHIE_PILLAR_COUNT || !out) {
        if (err) pchie_err_set(err, "pillars: bad sample request");
        return false;
    }
    const pillar_set *set = &pp->sets[kind];
    const size_t n = set->n < max_entries ? set->n : max_entries;
    for (size_t i = 0; i < n; ++i) {
        const pillar_entry *e = &set->items[i];
        uint8_t tmp[4];
        const uint32_t kl = (uint32_t)strlen(e->key), vl = (uint32_t)strlen(e->value);
        for (int k = 0; k < 4; ++k) tmp[k] = (uint8_t)(kl >> (24 - 8 * k));
        if (!pchie_buf_append(out, tmp, 4) || !pchie_buf_append(out, e->key, kl)) return false;
        for (int k = 0; k < 4; ++k) tmp[k] = (uint8_t)(vl >> (24 - 8 * k));
        if (!pchie_buf_append(out, tmp, 4) || !pchie_buf_append(out, e->value, vl)) return false;
    }
    return true;
}

/* Canonical serialization of one pillar (also the on-disk format, plus the header). */
static bool serialize(const pchie_pillars *pp, pchie_pillar_kind kind, bool with_header, pchie_buf *out) {
    if (with_header) {
        if (!pchie_buf_append_str(out, "PCHIE-PILLAR 1\nKIND ")) return false;
        if (!pchie_buf_append_str(out, PILLAR_NAMES[kind])) return false;
        if (!pchie_buf_append_str(out, "\n")) return false;
    }
    const pillar_set *set = &pp->sets[kind];
    for (size_t i = 0; i < set->n; ++i) {
        const pillar_entry *e = &set->items[i];
        if (!pchie_buf_printf(out, "E %s %zu %zu\n", e->state == PCHIE_ENTRY_DECIDED ? "DECIDED" : "PROPOSED",
                              strlen(e->key), strlen(e->value)))
            return false;
        if (!pchie_buf_append(out, e->key, strlen(e->key))) return false;
        if (!pchie_buf_append_str(out, "\n")) return false;
        if (!pchie_buf_append(out, e->value, strlen(e->value))) return false;
        if (!pchie_buf_append_str(out, "\n")) return false;
    }
    if (with_header && !pchie_buf_append_str(out, "END\n")) return false;
    return true;
}

void pchie_pillars_digest(const pchie_pillars *pp, pchie_pillar_kind kind, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    serialize(pp, kind, true, &b);
    pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
}

/* Write a file and push it to the disk before returning, so a rename that follows cannot
 * reach the disk ahead of the data (code review M9, Dec 7, 2026). */
static bool write_file_durable(const char *path, const pchie_buf *b) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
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
static void sync_parent_folder(const char *path) {
#if !defined(_WIN32)
    char dir[1088];
    const char *slash = strrchr(path, '/');
    if (!slash) {
        dir[0] = '.';
        dir[1] = 0;
    } else {
        const size_t n = (size_t)(slash - path);
        if (n == 0 || n >= sizeof dir) {
            if (n != 0) return;
            dir[0] = '/';
            dir[1] = 0;
        } else {
            memcpy(dir, path, n);
            dir[n] = 0;
        }
    }
    const int fd = open(dir, O_RDONLY);
    if (fd >= 0) {
        if (fsync(fd) != 0) { /* best effort */ }
        close(fd);
    }
#else
    (void)path;
#endif
}

/* Write via a sibling temp file pushed to the disk, then rename over the target and sync the
 * folder: a crash or power loss mid-save leaves either the old pillar file or the new one,
 * never a torn file. This is per file: a crash between two pillar files can still leave some
 * pillars from the new save and some from the old one. */
static bool write_file_atomic(const char *path, const pchie_buf *b) {
    char tmp[1088];
    const int n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof tmp) return false;
    if (!write_file_durable(tmp, b)) {
        remove(tmp);
        return false;
    }
#if defined(_WIN32)
    /* Windows rename() refuses to replace an existing file; MoveFileEx does it in one step. */
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
#else
    if (rename(tmp, path) != 0) {
#endif
        remove(tmp);
        return false;
    }
    sync_parent_folder(path);
    return true;
}

/* Read a whole file. NULL with *missing true: there is no such file. NULL with *missing
 * false: the file is there but could not be read (permissions, a folder in its place, an
 * I/O error, or no memory), which a caller must not mistake for an empty pillar
 * (code review M4, Dec 7, 2026). */
static uint8_t *read_file(const char *path, size_t *len_out, bool *missing) {
    *missing = false;
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        *missing = errno == ENOENT;
        return NULL;
    }
    size_t cap = 4096, n = 0;
    uint8_t *buf = malloc(cap);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    for (;;) {
        if (n == cap) {
            cap *= 2;
            uint8_t *grown = realloc(buf, cap);
            if (!grown) {
                free(buf);
                fclose(f);
                return NULL;
            }
            buf = grown;
        }
        const size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (got == 0) break;
    }
    const bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) {
        free(buf);
        return NULL;
    }
    *len_out = n;
    return buf;
}

/* Parse one pillar file's bytes into its set (the set is cleared first). */
static bool parse_pillar(pchie_pillars *pp, pchie_pillar_kind kind, const uint8_t *data, size_t len, pchie_err *err) {
    pillar_set *set = &pp->sets[kind];
    for (size_t i = 0; i < set->n; ++i) {
        free(set->items[i].key);
        free(set->items[i].value);
    }
    set->n = 0;
    /* Work on a NUL-terminated copy so line scans are safe; entry payloads are taken by
     * length from the buffer, not by string scans. */
    char *text = malloc(len + 1);
    if (!text) {
        if (err) pchie_err_set(err, "pillars: out of memory");
        return false;
    }
    memcpy(text, data, len);
    text[len] = '\0';
    size_t pos = 0;
    bool ok = false;
    char expect[64];
    snprintf(expect, sizeof expect, "PCHIE-PILLAR 1\nKIND %s\n", PILLAR_NAMES[kind]);
    const size_t elen = strlen(expect);
    if (len < elen || memcmp(text, expect, elen) != 0) {
        if (err) pchie_err_set(err, "pillars: bad pillar file header");
        goto done;
    }
    pos = elen;
    for (;;) {
        if (pos + 4 <= len && memcmp(text + pos, "END\n", 4) == 0) {
            ok = true;
            break;
        }
        char state[16];
        size_t kl = 0, vl = 0;
        int used = 0;
        if (sscanf(text + pos, "E %15s %zu %zu%n", state, &kl, &vl, &used) != 3) {
            if (err) pchie_err_set(err, "pillars: bad entry header");
            goto done;
        }
        int st;
        if (strcmp(state, "DECIDED") == 0) st = PCHIE_ENTRY_DECIDED;
        else if (strcmp(state, "PROPOSED") == 0) st = PCHIE_ENTRY_PROPOSED;
        else {
            if (err) pchie_err_set(err, "pillars: bad entry state");
            goto done;
        }
        pos += (size_t)used;
        if (pos >= len || text[pos] != '\n') {
            if (err) pchie_err_set(err, "pillars: truncated entry");
            goto done;
        }
        ++pos;
        /* Overflow-safe bounds: kl/vl come from the file, so each must first fit the
         * remaining bytes on its own before any sum involving them is trusted. */
        if (kl > len || vl > len || kl + 1 + vl + 1 > len - pos || text[pos + kl] != '\n' ||
            text[pos + kl + 1 + vl] != '\n') {
            if (err) pchie_err_set(err, "pillars: truncated entry payload");
            goto done;
        }
        char *key = malloc(kl + 1), *value = malloc(vl + 1);
        if (!key || !value) {
            free(key);
            free(value);
            if (err) pchie_err_set(err, "pillars: out of memory");
            goto done;
        }
        memcpy(key, text + pos, kl);
        key[kl] = '\0';
        memcpy(value, text + pos + kl + 1, vl);
        value[vl] = '\0';
        pos += kl + 1 + vl + 1;
        /* EMOTION is a closed vocabulary carrying U8 values: an entry naming any
         * other key, or a value outside the canonical [0, 255] decimal form,
         * refuses the whole load, fail closed (the mood range law, at the gate). */
        if (kind == PCHIE_PILLAR_EMOTION &&
            (pchie_pillars_emotion_index(key) < 0 || !parse_emotion_value(value, NULL))) {
            if (err)
                pchie_err_set(err, "pillars: emotion entry '%s' is not one of the 34 categories, or its value "
                                   "is not a canonical U8",
                              key);
            free(key);
            free(value);
            goto done;
        }
        /* Insert without journaling: loading is its own journaled act (one record). */
        pillar_entry *e = NULL;
        for (size_t i = 0; i < set->n; ++i)
            if (strcmp(set->items[i].key, key) == 0) e = &set->items[i];
        if (e) {
            free(e->value);
            e->value = value;
            e->state = st;
            free(key);
        } else {
            if (set->n == set->cap) {
                const size_t cap2 = set->cap ? set->cap * 2 : 16;
                pillar_entry *items = realloc(set->items, cap2 * sizeof *items);
                if (!items) {
                    free(key);
                    free(value);
                    if (err) pchie_err_set(err, "pillars: out of memory");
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
    return ok;
}

static bool pillar_path(char *out, size_t cap, const char *dir, pchie_pillar_kind kind) {
    const int n = snprintf(out, cap, "%s/%s", dir, PILLAR_FILES[kind]);
    return n > 0 && (size_t)n < cap;
}

bool pchie_pillars_save(pchie_pillars *pp, const char *dir, pchie_err *err) {
    if (!pp || !dir) {
        if (err) pchie_err_set(err, "pillars: bad save target");
        return false;
    }
    for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
        pchie_buf b;
        pchie_buf_init(&b);
        char path[1024];
        const bool ok = serialize(pp, (pchie_pillar_kind)k, true, &b) && pillar_path(path, sizeof path, dir, (pchie_pillar_kind)k) &&
                        write_file_atomic(path, &b);
        pchie_buf_free(&b);
        if (!ok) {
            if (err) pchie_err_set(err, "pillars: save failed");
            return false;
        }
        if (pp->journal) {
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
            if (!sealed) {
                if (err) pchie_err_set(err, "pillars: the save record could not be sealed (%s)", e2 ? e2 : "out of memory");
                return false;
            }
        }
    }
    return true;
}

/* A linked load record: u8 kind | u64be entry count | previous sitting head[32]. Unlike the
 * plain load's record, a seal failure here fails the load: the link is the point. */
static bool seal_load(pchie_pillars *pp, pchie_pillar_kind kind, const uint8_t link[32], pchie_err *err) {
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
    if (!ok && err) pchie_err_set(err, "pillars: the linked load record could not be sealed (%s)", e2 ? e2 : "out of memory");
    return ok;
}
/* link == NULL: the plain load (a missing file loads empty and seals nothing). link != NULL:
 * every pillar seals its 0x74 record, missing or not, and each record carries the
 * previous sitting's head after the entry count. */
static bool load_impl(pchie_pillars *pp, const char *dir, const uint8_t *link, pchie_err *err) {
    if (!pp || !dir) {
        if (err) pchie_err_set(err, "pillars: bad load source");
        return false;
    }
    for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
        char path[1024];
        if (!pillar_path(path, sizeof path, dir, (pchie_pillar_kind)k)) {
            if (err) pchie_err_set(err, "pillars: path too long");
            return false;
        }
        size_t len = 0;
        bool missing = false;
        uint8_t *data = read_file(path, &len, &missing);
        if (!data && !missing) {
            if (err) pchie_err_set(err, "pillars: %s is there but could not be read; refusing to load it as an empty pillar", path);
            return false;
        }
        if (!data) {
            /* A missing pillar file loads as an empty pillar. */
            for (size_t i = 0; i < pp->sets[k].n; ++i) {
                free(pp->sets[k].items[i].key);
                free(pp->sets[k].items[i].value);
            }
            pp->sets[k].n = 0;
            if (link && !seal_load(pp, (pchie_pillar_kind)k, link, err)) return false;
            continue;
        }
        const bool ok = parse_pillar(pp, (pchie_pillar_kind)k, data, len, err);
        free(data);
        if (!ok) return false;
        if (link) {
            if (!seal_load(pp, (pchie_pillar_kind)k, link, err)) return false;
        } else if (pp->journal) {
            pchie_bytebuf jb;
            pchie_bytes_init(&jb);
            pchie_bytes_put_u8(&jb, PCHIE_PILLAR_EV_LOAD);
            pchie_bytes_put_u8(&jb, (uint8_t)k);
            pchie_bytes_put_u64be(&jb, (uint64_t)pp->sets[k].n);
            const pchie_chain_record rec = {PCHIE_REC_CUSTOM, jb.p, jb.n};
            const char *e2 = NULL;
            const bool sealed = !jb.oom && pchie_chain_append(pp->journal, &rec, &e2);
            pchie_bytes_free(&jb);
            if (!sealed) {
                if (err) pchie_err_set(err, "pillars: the load record could not be sealed (%s)", e2 ? e2 : "out of memory");
                return false;
            }
        }
    }
    return true;
}

bool pchie_pillars_load(pchie_pillars *pp, const char *dir, pchie_err *err) { return load_impl(pp, dir, NULL, err); }

bool pchie_pillars_load_linked(pchie_pillars *pp, const char *dir, const uint8_t prev_head[32], pchie_err *err) {
    if (!prev_head) {
        if (err) pchie_err_set(err, "pillars: a linked load needs the previous sitting's head");
        return false;
    }
    if (!pp || !pp->journal) {
        if (err) pchie_err_set(err, "pillars: a linked load needs a bound journal (the link is a journal record)");
        return false;
    }
    return load_impl(pp, dir, prev_head, err);
}

bool pchie_pillars_emotion_file_verify(const pchie_pillars *pp, const char *dir, pchie_err *err) {
    if (!pp || !dir) {
        if (err) pchie_err_set(err, "pillars: bad emotion verify target");
        return false;
    }
    char path[1024];
    if (!pillar_path(path, sizeof path, dir, PCHIE_PILLAR_EMOTION)) {
        if (err) pchie_err_set(err, "pillars: path too long");
        return false;
    }
    size_t len = 0;
    bool missing = false;
    uint8_t *data = read_file(path, &len, &missing);
    if (!data && !missing) {
        if (err) pchie_err_set(err, "pillars: the emotion file %s is there but could not be read", path);
        return false;
    }
    if (!data) {
        /* A missing emotion file is the persisted record of an untouched emotion
         * pillar: it verifies only against a live pillar that is likewise empty. */
        if (pp->sets[PCHIE_PILLAR_EMOTION].n == 0) return true;
        if (err) pchie_err_set(err, "pillars: emotion file is missing but the live emotion pillar is not empty");
        return false;
    }
    /* Parse the file into a scratch pillar with no journal bound (verification is a
     * read, not an act), fail-closed at the gate exactly as a load is, then compare
     * canonical digests: the same identity the module states for journals and tests.
     * A value-level tamper that keeps the format canonical parses cleanly and is
     * caught here, by the digest, which is the point of verifying. */
    pchie_pillars *scratch = pchie_pillars_new();
    if (!scratch) {
        free(data);
        if (err) pchie_err_set(err, "pillars: out of memory");
        return false;
    }
    const bool parsed = parse_pillar(scratch, PCHIE_PILLAR_EMOTION, data, len, err);
    free(data);
    if (!parsed) {
        pchie_pillars_free(scratch);
        return false;
    }
    uint8_t live[32], filed[32];
    pchie_pillars_digest(pp, PCHIE_PILLAR_EMOTION, live);
    pchie_pillars_digest(scratch, PCHIE_PILLAR_EMOTION, filed);
    pchie_pillars_free(scratch);
    if (memcmp(live, filed, 32) != 0) {
        if (err) pchie_err_set(err, "pillars: emotion file does not match the live emotion pillar (digest mismatch)");
        return false;
    }
    return true;
}
