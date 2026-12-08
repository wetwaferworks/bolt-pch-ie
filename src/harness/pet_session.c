/* Bolt PCHIE (C port) - the Tensor Pets live session. See pchie_c/pet_session.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _FILE_OFFSET_BITS 64
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/pet_session.h"
#include "pchie_c/sha256.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#endif

static const char DEFAULT_PERSONA[] = "You are a small, friendly Tensor Pet. Reply in one short sentence.";
static const char SITTING_FILE[] = "sitting.pchie";

/* ---- small file helpers ---- */
static bool path_join(char *out, size_t cap, const char *dir, const char *name) {
    const int n = snprintf(out, cap, "%s/%s", dir, name);
    return n > 0 && (size_t)n < cap;
}

static void make_dir(const char *d) {
#if defined(_WIN32)
    (void)_mkdir(d);
#else
    (void)mkdir(d, 0700);
#endif
}

static bool replace_file(const char *tmp, const char *path) {
#if defined(_WIN32)
    /* Windows rename() will not replace an existing file. */
    return MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(tmp, path) == 0;
#endif
}

/* Whole small file into a NUL-terminated buffer; NULL if missing or over cap. */
static char *read_small(const char *path, size_t cap, size_t *len_out, bool *missing) {
    *missing = false;
    FILE *f = fopen(path, "rb");
    if (!f) {
        *missing = true;
        return NULL;
    }
    char *buf = malloc(cap + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, cap + 1, f);
    const bool bad = ferror(f) || n > cap;
    fclose(f);
    if (bad) {
        free(buf);
        return NULL;
    }
    buf[n] = '\0';
    *len_out = n;
    return buf;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
/* Lower-case hex only, exactly 2n characters. */
static bool parse_hex(const char *s, size_t nbytes, uint8_t *out) {
    for (size_t i = 0; i < nbytes; ++i) {
        const int hi = hexval(s[2 * i]), lo = hi < 0 ? -1 : hexval(s[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return true;
}

static void sitting_text(char *out, size_t cap, uint64_t sitting, const uint8_t head[32], size_t records) {
    char hx[65];
    pchie_pet_hex(head, 32, hx);
    snprintf(out, cap, "PCHIE-SITTING 1\nsitting %llu\nhead %s\nrecords %llu\nEND\n", (unsigned long long)sitting, hx,
             (unsigned long long)records);
}

/* sitting.pchie: present or not; when present it must be byte-for-byte canonical. */
static bool read_sitting(const char *dir, bool *present, uint64_t *sitting, uint8_t head[32], size_t *records,
                         pchie_err *err) {
    char path[1100];
    *present = false;
    if (!path_join(path, sizeof path, dir, SITTING_FILE)) {
        if (err) pchie_err_set(err, "pet session: self folder path too long");
        return false;
    }
    size_t len = 0;
    bool missing = false;
    char *buf = read_small(path, 512, &len, &missing);
    if (!buf) {
        if (missing) return true;
        if (err) pchie_err_set(err, "pet session: %s could not be read", path);
        return false;
    }
    unsigned long long sn = 0, rc = 0;
    char hx[65] = {0};
    const bool parsed = sscanf(buf, "PCHIE-SITTING 1 sitting %llu head %64s records %llu", &sn, hx, &rc) == 3 &&
                        strlen(hx) == 64 && parse_hex(hx, 32, head) && sn >= 1;
    bool canonical = false;
    if (parsed) {
        char again[256];
        sitting_text(again, sizeof again, sn, head, (size_t)rc);
        canonical = strlen(again) == len && memcmp(again, buf, len) == 0;
    }
    free(buf);
    if (!canonical) {
        if (err) pchie_err_set(err, "pet session: %s is not a canonical sitting record; refusing to link to it", path);
        return false;
    }
    *present = true;
    *sitting = sn;
    *records = (size_t)rc;
    return true;
}

static bool write_atomic_text(const char *path, const char *text, pchie_err *err) {
    char tmp[1200];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        if (err) pchie_err_set(err, "pet session: path too long");
        return false;
    }
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        if (err) pchie_err_set(err, "pet session: cannot write %s", tmp);
        return false;
    }
    const size_t n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (ok) ok = replace_file(tmp, path);
    if (!ok && err) pchie_err_set(err, "pet session: could not replace %s", path);
    return ok;
}

static bool journal_path(const pchie_pet_session *ps, uint64_t sitting, char *out, size_t cap) {
    char name[64];
    snprintf(name, sizeof name, "journal-sitting-%04llu.jsonl", (unsigned long long)sitting);
    return path_join(out, cap, ps->self_dir, name);
}

/* ---- replaying a journal file ---- */
static const char *find_last(const char *hay, const char *end, const char *needle) {
    const size_t nl = strlen(needle);
    const char *last = NULL;
    for (const char *p = hay; p + nl <= end; ++p)
        if (memcmp(p, needle, nl) == 0) last = p;
    return last;
}

bool pchie_pet_journal_verify_file(const char *path, uint8_t head_out[32], size_t *records_out, pchie_err *err) {
    size_t len = 0;
    bool missing = false;
    char *buf = read_small(path, (size_t)256 << 20, &len, &missing);
    if (!buf) {
        if (err) pchie_err_set(err, "journal replay: cannot read %s", path ? path : "(null)");
        return false;
    }
    uint8_t h[32] = {0};
    size_t n = 0;
    bool ok = true;
    char *line = buf;
    while (ok && *line) {
        char *eol = strchr(line, '\n');
        char *end = eol ? eol : line + strlen(line);
        if (end == line) {
            line = eol ? eol + 1 : end;
            continue;
        }
        const char *k = strstr(line, "\"kind\":");
        const char *hd = strstr(line, "\"head\":\"");
        const char *ph = find_last(line, end, "\"payload_hex\":\"");
        ok = k && hd && ph && k < end && hd < end;
        unsigned long kind = 0;
        uint8_t claimed[32];
        if (ok) {
            char *ke = NULL;
            kind = strtoul(k + 7, &ke, 10);
            ok = ke != k + 7 && hd + 8 + 64 <= end && parse_hex(hd + 8, 32, claimed);
        }
        const char *hx = ok ? ph + 15 : NULL;
        const char *q = ok ? memchr(hx, '"', (size_t)(end - hx)) : NULL;
        ok = ok && q && ((size_t)(q - hx)) % 2 == 0;
        uint8_t *payload = NULL;
        size_t plen = 0;
        if (ok) {
            plen = (size_t)(q - hx) / 2;
            payload = malloc(plen ? plen : 1);
            ok = payload && parse_hex(hx, plen, payload);
        }
        if (ok) {
            const pchie_chain_record r = {(uint32_t)kind, payload, plen};
            uint8_t hdr[8];
            pchie_record_header(&r, hdr);
            pchie_sha256_ctx s;
            pchie_sha256_init(&s);
            pchie_sha256_update(&s, h, 32);
            pchie_sha256_update(&s, hdr, 8);
            if (plen) pchie_sha256_update(&s, payload, plen);
            pchie_sha256_final(&s, h);
            ++n;
            if (memcmp(h, claimed, 32) != 0) {
                if (err) pchie_err_set(err, "journal replay: record %zu of %s does not reach the head it states", n, path);
                free(payload);
                free(buf);
                return false;
            }
        }
        free(payload);
        if (!ok) {
            if (err) pchie_err_set(err, "journal replay: line %zu of %s is not a journal record", n + 1, path);
            break;
        }
        line = eol ? eol + 1 : end;
    }
    free(buf);
    if (!ok) return false;
    if (head_out) memcpy(head_out, h, 32);
    if (records_out) *records_out = n;
    return true;
}

/* ---- the session ---- */
bool pchie_pet_session_open(pchie_pet_session *ps, pchie_rec_interpreter left, pchie_rec_interpreter right,
                            pchie_metacognate meta, int required_bits, pchie_err *err) {
    if (!ps) {
        if (err) pchie_err_set(err, "pet session: no session");
        return false;
    }
    memset(ps, 0, sizeof *ps);
    if (!pchie_metacognate_system_init(&ps->sys, left, right, meta, err)) return false;
    if (!pchie_metacognate_system_require_pack_bits(&ps->sys, required_bits, err)) {
        pchie_metacognate_system_destroy(&ps->sys);
        return false;
    }
    /* The session must not move in memory after this: the observer keeps a pointer. */
    ps->sys.journal.observer = pchie_pet_rec_log_observe;
    ps->sys.journal.observer_ctx = &ps->log;
    ps->open = true;
    return true;
}

bool pchie_pet_session_seat(pchie_pet_session *ps, const char *pack, FILE *progress, pchie_pet_seating *out,
                            pchie_err *err) {
    return pchie_pet_session_seat_ex(ps, pack, progress, NULL, out, err);
}

bool pchie_pet_session_seat_ex(pchie_pet_session *ps, const char *pack, FILE *progress, const pchie_pet_seat_opts *opts,
                               pchie_pet_seating *out, pchie_err *err) {
    if (!ps || !ps->open || ps->seated) {
        if (err) pchie_err_set(err, "pet session: seat once, on an open session");
        return false;
    }
    pchie_pet_seating local;
    if (!pchie_pet_seat_all_ex(&ps->sys, pack, progress, opts, out ? out : &local, err)) return false;
    ps->seated = true;
    return true;
}

static bool read_state(pchie_pet_session *ps) {
    pchie_pet_state *st = &ps->shown;
    memset(st, 0, sizeof *st);
    st->sitting = ps->sitting;
    st->linked = ps->linked;
    st->prev_verified = ps->prev_verified;
    memcpy(st->prev_head, ps->prev_head, 32);
    const char *sv = NULL;
    int state = 0;
    /* Each read of a present entry is a journaled pillar act (0x73), inside the record. */
    if (pchie_pillars_get(ps->pp, PCHIE_PILLAR_MOOD, "valence", &sv, &state)) {
        st->has_valence = true;
        st->valence = atoi(sv);
        st->valence_decided = state == PCHIE_ENTRY_DECIDED;
    }
    if (pchie_pillars_get(ps->pp, PCHIE_PILLAR_MOOD, "arousal", &sv, &state)) {
        st->has_arousal = true;
        st->arousal = atoi(sv);
        st->arousal_decided = state == PCHIE_ENTRY_DECIDED;
    }
    for (size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
        st->has_emotion[i] = pchie_pillars_emotion_get(ps->pp, pchie_pillars_emotion_name(i), &st->emotion[i]);
    st->memory_entries = pchie_pillars_count(ps->pp, PCHIE_PILLAR_MEMORY);
    pchie_metacognate_system_journal_head(&ps->sys, st->head);
    st->records = pchie_metacognate_system_journal_length(&ps->sys);
    return true;
}

bool pchie_pet_session_write_journal(const pchie_pet_session *ps, const char *path, pchie_err *err) {
    char tmp[1200];
    if (!ps || !path || snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        if (err) pchie_err_set(err, "pet session: bad journal path");
        return false;
    }
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        if (err) pchie_err_set(err, "pet session: cannot write %s", tmp);
        return false;
    }
    bool ok = pchie_pet_write_jsonl(f, &ps->log);
    ok = fclose(f) == 0 && ok;
    if (ok) ok = replace_file(tmp, path);
    if (!ok && err) pchie_err_set(err, "pet session: could not write the journal %s", path);
    return ok;
}

bool pchie_pet_session_refresh(pchie_pet_session *ps, pchie_err *err) {
    if (!ps || !ps->open || !ps->self_home) {
        if (err) pchie_err_set(err, "pet session: the self is not home");
        return false;
    }
    read_state(ps);
    if (!ps->self_dir[0]) return true;
    /* The journal file first, then the sitting record that points at it. */
    char jp[1100], sp[1100], text[256];
    if (!journal_path(ps, ps->sitting, jp, sizeof jp) || !path_join(sp, sizeof sp, ps->self_dir, SITTING_FILE)) {
        if (err) pchie_err_set(err, "pet session: self folder path too long");
        return false;
    }
    if (!pchie_pet_session_write_journal(ps, jp, err)) return false;
    sitting_text(text, sizeof text, ps->sitting, ps->shown.head, ps->shown.records);
    return write_atomic_text(sp, text, err);
}

bool pchie_pet_session_load_self(pchie_pet_session *ps, const char *self_dir, const char *persona, pchie_err *err) {
    if (!ps || !ps->open || ps->self_home) {
        if (err) pchie_err_set(err, "pet session: bring the self home once, on an open session");
        return false;
    }
    if (self_dir && *self_dir) {
        if (strlen(self_dir) >= sizeof ps->self_dir - 64) {
            if (err) pchie_err_set(err, "pet session: self folder path too long");
            return false;
        }
        snprintf(ps->self_dir, sizeof ps->self_dir, "%s", self_dir);
        make_dir(ps->self_dir);
    }
    ps->pp = pchie_pillars_new();
    if (!ps->pp) {
        if (err) pchie_err_set(err, "pet session: out of memory");
        return false;
    }
    pchie_metacognate_system_attach_pillars(&ps->sys, ps->pp);
    ps->sitting = 1;
    if (ps->self_dir[0]) {
        bool present = false;
        uint64_t prev = 0;
        size_t prev_records = 0;
        uint8_t head[32];
        if (!read_sitting(ps->self_dir, &present, &prev, head, &prev_records, err)) return false;
        if (present) {
            char jp[1100];
            if (!journal_path(ps, prev, jp, sizeof jp)) {
                if (err) pchie_err_set(err, "pet session: self folder path too long");
                return false;
            }
            errno = 0;
            FILE *probe = fopen(jp, "rb");
            if (!probe && errno != ENOENT) {
                /* There but unreadable is not "missing": refuse rather than link unchecked. */
                if (err) pchie_err_set(err, "pet session: cannot read %s, so the link to sitting %llu cannot be checked; refusing to link",
                                       jp, (unsigned long long)prev);
                return false;
            }
            if (!probe) {
                /* The previous journal is missing: the link can only be asserted. Say so in
                 * the chain itself, before the linked load names the claimed head (code review
                 * H2, Dec 7, 2026), so the link is never trusted silently. */
                if (!pchie_metacognate_system_note_unverified_link(&ps->sys, prev, head,
                                                                   "the previous sitting's journal file is missing, so this link is not replayed",
                                                                   err))
                    return false;
            } else {
                fclose(probe);
                uint8_t replay[32];
                size_t n = 0;
                if (!pchie_pet_journal_verify_file(jp, replay, &n, err)) return false;
                if (n != prev_records || memcmp(replay, head, 32) != 0) {
                    if (err)
                        pchie_err_set(err, "pet session: %s replays to %zu records and a different head than %s names; refusing to link",
                                      jp, n, SITTING_FILE);
                    return false;
                }
                ps->prev_verified = true;
            }
            if (!pchie_pillars_load_linked(ps->pp, ps->self_dir, head, err)) return false;
            memcpy(ps->prev_head, head, 32);
            ps->linked = true;
            ps->sitting = prev + 1;
        } else if (!pchie_pillars_load(ps->pp, ps->self_dir, err)) {
            return false; /* a corrupt pillar fails closed; a missing one loads empty */
        }
    }
    const char *v = NULL;
    const char *voice = persona && *persona ? persona : DEFAULT_PERSONA;
    if (!pchie_pillars_get(ps->pp, PCHIE_PILLAR_PERSONALITY, "voice", &v, NULL)) {
        if (!pchie_pillars_propose(ps->pp, PCHIE_PILLAR_PERSONALITY, "voice", voice, err) ||
            !pchie_pillars_accept(ps->pp, PCHIE_PILLAR_PERSONALITY, "voice", err))
            return false;
    }
    /* Neutral and only PROPOSED, axis by axis: nothing has decided the pet's mood. */
    int mv = 0;
    if (!pchie_pillars_mood_get(ps->pp, "valence", &mv) && !pchie_pillars_propose(ps->pp, PCHIE_PILLAR_MOOD, "valence", "0", err))
        return false;
    if (!pchie_pillars_mood_get(ps->pp, "arousal", &mv) && !pchie_pillars_propose(ps->pp, PCHIE_PILLAR_MOOD, "arousal", "0", err))
        return false;
    ps->self_home = true;
    return pchie_pet_session_refresh(ps, err);
}

bool pchie_pet_session_turn(pchie_pet_session *ps, int side, const char *line, pchie_buf *reply, pchie_err *err) {
    if (!ps || !ps->open || !ps->self_home) {
        if (err) pchie_err_set(err, "pet session: the self is not home");
        return false;
    }
    const size_t n = line ? strlen(line) : 0;
    if (n == 0 || n > PCHIE_PET_LINE_CAP) {
        if (err) pchie_err_set(err, "pet session: say 1 to %d bytes in one line", PCHIE_PET_LINE_CAP);
        return false;
    }
    for (size_t i = 0; i < n; ++i)
        if ((unsigned char)line[i] < 0x20 || line[i] == 0x7f) {
            if (err) pchie_err_set(err, "pet session: a line may not hold line breaks or other control characters");
            return false;
        }
    char told[PCHIE_PET_LINE_CAP + 8];
    snprintf(told, sizeof told, "user: %s", line);
    if (!pchie_pillars_remember(ps->pp, told, NULL, 0, err)) return false;
    pchie_rec_reading rd;
    pchie_rec_reading_init(&rd);
    if (!pchie_metacognate_system_sample_pillar(&ps->sys, side, PCHIE_PILLAR_MEMORY, (size_t)-1, &rd, err)) {
        /* What was said stays said: keep the files in step with the sealed record. */
        pchie_rec_reading_free(&rd);
        pchie_err keep;
        pchie_err_clear(&keep);
        (void)pchie_pet_session_refresh(ps, &keep);
        return false;
    }
    const char *text = pchie_buf_cstr(&rd.text);
    if (!text) text = "";
    const size_t tl = strlen(text);
    char *said = malloc(tl + 6);
    bool ok = said != NULL;
    if (ok) {
        memcpy(said, "pet: ", 5);
        memcpy(said + 5, text, tl + 1);
        ok = pchie_pillars_remember(ps->pp, said, NULL, 0, err);
    } else if (err) {
        pchie_err_set(err, "pet session: out of memory");
    }
    free(said);
    if (ok && reply) ok = pchie_buf_append(reply, text, tl);
    pchie_rec_reading_free(&rd);
    if (!ok) return false;
    if (ps->self_dir[0] && !pchie_pillars_save(ps->pp, ps->self_dir, err)) return false;
    ++ps->turns;
    return pchie_pet_session_refresh(ps, err);
}

const pchie_pet_state *pchie_pet_session_shown(const pchie_pet_session *ps) { return ps ? &ps->shown : NULL; }

bool pchie_pet_session_verify(const pchie_pet_session *ps) { return ps && ps->open && pchie_pet_rec_log_matches(&ps->log, &ps->sys); }

void pchie_pet_session_close(pchie_pet_session *ps) {
    if (!ps || !ps->open) return;
    pchie_metacognate_system_destroy(&ps->sys);
    pchie_pillars_free(ps->pp);
    pchie_pet_rec_log_free(&ps->log);
    ps->pp = NULL;
    ps->open = ps->seated = ps->self_home = false;
}

/* ---- showing the state ---- */
static const char *entry_state(bool has, bool decided) { return !has ? "unset" : decided ? "DECIDED" : "PROPOSED"; }

bool pchie_pet_state_canonical(const pchie_pet_state *st, pchie_buf *out) {
    char hx[65], ph[65];
    pchie_pet_hex(st->head, 32, hx);
    pchie_pet_hex(st->prev_head, 32, ph);
    bool ok = pchie_buf_printf(out, "PET-STATE 1\nsitting %llu\nlinked %s %s verified %s\n",
                               (unsigned long long)st->sitting, st->linked ? "yes" : "no", st->linked ? ph : "-",
                               st->prev_verified ? "yes" : "no");
    if (st->has_valence) ok = ok && pchie_buf_printf(out, "mood valence %d %s\n", st->valence, entry_state(true, st->valence_decided));
    else ok = ok && pchie_buf_append_str(out, "mood valence unset\n");
    if (st->has_arousal) ok = ok && pchie_buf_printf(out, "mood arousal %d %s\n", st->arousal, entry_state(true, st->arousal_decided));
    else ok = ok && pchie_buf_append_str(out, "mood arousal unset\n");
    size_t set = 0;
    for (size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
        if (st->has_emotion[i]) {
            ++set;
            ok = ok && pchie_buf_printf(out, "emotion %s %u\n", pchie_pillars_emotion_name(i), (unsigned)st->emotion[i]);
        }
    if (!set) ok = ok && pchie_buf_append_str(out, "emotion none set\n");
    ok = ok && pchie_buf_printf(out, "memory %zu\nneeds %s\njournal %zu %s\n", st->memory_entries, PCHIE_PET_NEEDS_TODO,
                                st->records, hx);
    return ok;
}

void pchie_pet_state_print(const pchie_pet_state *st, FILE *f) {
    char hx[65];
    pchie_pet_hex(st->head, 32, hx);
    fprintf(f, "  ---- state, read from the seat's pillars (sitting %llu) ----\n", (unsigned long long)st->sitting);
    if (!st->has_valence && !st->has_arousal) fprintf(f, "  mood     unset\n");
    else if (st->valence == 0 && st->arousal == 0 && !st->valence_decided && !st->arousal_decided)
        fprintf(f, "  mood     Neutral, undecided (valence 0 and arousal 0, proposed, not decided)\n");
    else
        fprintf(f, "  mood     valence %d (%s), arousal %d (%s)\n", st->valence, entry_state(st->has_valence, st->valence_decided),
                st->arousal, entry_state(st->has_arousal, st->arousal_decided));
    size_t set = 0;
    for (size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
        if (st->has_emotion[i]) {
            if (!set) fprintf(f, "  emotion ");
            fprintf(f, " %s %u;", pchie_pillars_emotion_name(i), (unsigned)st->emotion[i]);
            ++set;
        }
    if (set) fprintf(f, "\n");
    else fprintf(f, "  emotion  all %d categories not set (nothing derives them yet)\n", PCHIE_EMOTION_COUNT);
    fprintf(f, "  needs    %s\n", PCHIE_PET_NEEDS_TODO);
    fprintf(f, "  memory   %zu entries\n", st->memory_entries);
    if (st->linked) {
        char ph[65];
        pchie_pet_hex(st->prev_head, 32, ph);
        fprintf(f, "  linked   to sitting %llu, head %.16s... (%s)\n", (unsigned long long)(st->sitting - 1), ph,
                st->prev_verified ? "its journal file recomputes to it" : "its journal file is missing, so the link is unchecked and sealed as unverified");
    }
    fprintf(f, "  journal  %zu records, head %s\n", st->records, hx);
}