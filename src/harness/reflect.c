/* Bolt PCHIE (C port) - the reflective functions: avatar record, mirror, meditate,
 * contemplate. See reflect.h for the doctrine. Pure C11, no clocks, no randomness.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/reflect.h"
#include "pchie_c/sha256.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- starter vocabularies ---- */
static const char *const PART_VOCAB[] = {"head",      "face",     "body",      "arm_left",  "arm_right",
                                         "leg_left",  "leg_right", "hand_left", "hand_right", "foot_left",
                                         "foot_right", "eye_left", "eye_right", "hair"};
static const char *const GARMENT_VOCAB[] = {"shirt",   "tunic",  "trousers", "dress",    "robe",     "shoes",
                                            "boots",   "gloves", "hat",      "cloak",    "hoodie",   "overalls",
                                            "skirt",   "apron",  "cap",      "sandals",  "scarf",    "necklace",
                                            "glasses", "belt",   "backpack", "earrings", "bracelet", "watch"};

size_t pchie_avatar_part_vocab_count(void) { return sizeof PART_VOCAB / sizeof PART_VOCAB[0]; }
const char *pchie_avatar_part_vocab_name(size_t i) {
    return i < pchie_avatar_part_vocab_count() ? PART_VOCAB[i] : NULL;
}
int pchie_avatar_part_vocab_index(const char *name) {
    if (!name) return -1;
    for (size_t i = 0; i < pchie_avatar_part_vocab_count(); ++i)
        if (strcmp(PART_VOCAB[i], name) == 0) return (int)i;
    return -1;
}
size_t pchie_avatar_garment_vocab_count(void) { return sizeof GARMENT_VOCAB / sizeof GARMENT_VOCAB[0]; }
const char *pchie_avatar_garment_vocab_name(size_t i) {
    return i < pchie_avatar_garment_vocab_count() ? GARMENT_VOCAB[i] : NULL;
}
int pchie_avatar_garment_vocab_index(const char *name) {
    if (!name) return -1;
    for (size_t i = 0; i < pchie_avatar_garment_vocab_count(); ++i)
        if (strcmp(GARMENT_VOCAB[i], name) == 0) return (int)i;
    return -1;
}

/* The anthropomorphic floor: the parts a DECIDED record must carry. */
static const char *const FLOOR_PARTS[] = {"head", "face", "body", "arm_left", "arm_right", "leg_left", "leg_right"};

static bool field_ok(const char *s, size_t cap) { return s && strlen(s) < cap; }

bool pchie_avatar_record_validate(const pchie_avatar_record *rec, int state, pchie_err *err) {
    if (!rec) {
        if (err) pchie_err_set(err, "avatar: no record");
        return false;
    }
    if (state != PCHIE_ENTRY_PROPOSED && state != PCHIE_ENTRY_DECIDED) {
        if (err) pchie_err_set(err, "avatar: bad record state");
        return false;
    }
    if (!rec->form[0] || !field_ok(rec->form, PCHIE_AVATAR_FORM_CAP) ||
        !field_ok(rec->description, PCHIE_AVATAR_DESC_CAP)) {
        if (err) pchie_err_set(err, "avatar: the form needs a name and fields within their bounds");
        return false;
    }
    if (rec->n_parts == 0 || rec->n_parts > PCHIE_AVATAR_MAX_PARTS) {
        if (err) pchie_err_set(err, "avatar: a record needs between 1 and %d parts", PCHIE_AVATAR_MAX_PARTS);
        return false;
    }
    if (rec->n_garments > PCHIE_AVATAR_MAX_GARMENTS) {
        if (err) pchie_err_set(err, "avatar: too many garments");
        return false;
    }
    for (size_t i = 0; i < rec->n_parts; ++i) {
        const pchie_avatar_part *p = &rec->parts[i];
        if (pchie_avatar_part_vocab_index(p->name) < 0) {
            if (err) pchie_err_set(err, "avatar: part '%s' is not in the starter part vocabulary", p->name);
            return false;
        }
        if (!field_ok(p->proportion, PCHIE_AVATAR_PROPORTION_CAP) ||
            !field_ok(p->features, PCHIE_AVATAR_FEATURES_CAP) || !field_ok(p->description, PCHIE_AVATAR_DESC_CAP)) {
            if (err) pchie_err_set(err, "avatar: part '%s' has a field outside its bounds", p->name);
            return false;
        }
        for (size_t j = 0; j < i; ++j)
            if (strcmp(rec->parts[j].name, p->name) == 0) {
                if (err) pchie_err_set(err, "avatar: duplicate part '%s'", p->name);
                return false;
            }
    }
    for (size_t i = 0; i < rec->n_garments; ++i) {
        const pchie_avatar_garment *g = &rec->garments[i];
        if (!g->name[0] || !field_ok(g->name, PCHIE_AVATAR_GARMENT_CAP) ||
            !field_ok(g->description, PCHIE_AVATAR_DESC_CAP)) {
            if (err) pchie_err_set(err, "avatar: a garment needs a name and fields within their bounds");
            return false;
        }
    }
    if (state == PCHIE_ENTRY_DECIDED) {
        for (size_t f = 0; f < sizeof FLOOR_PARTS / sizeof FLOOR_PARTS[0]; ++f) {
            bool found = false;
            for (size_t i = 0; i < rec->n_parts; ++i)
                if (strcmp(rec->parts[i].name, FLOOR_PARTS[f]) == 0) found = true;
            if (!found) {
                if (err)
                    pchie_err_set(err, "avatar: a decided form needs its '%s' (the anthropomorphic floor)",
                                  FLOOR_PARTS[f]);
                return false;
            }
        }
        if (rec->n_garments == 0) {
            if (err) pchie_err_set(err, "avatar: a decided avatar is dressed; this record wears no garments");
            return false;
        }
    }
    return true;
}

/* ---- canonical serialization (the avatar.pchie body, shared by digest/save/load) ---- */
static bool serialize_record(const pchie_avatar_record *rec, int state, pchie_buf *out) {
    if (!pchie_buf_printf(out, "STATE %s\n", state == PCHIE_ENTRY_DECIDED ? "DECIDED" : "PROPOSED")) return false;
    if (!pchie_buf_printf(out, "FORM %zu %zu\n", strlen(rec->form), strlen(rec->description))) return false;
    if (!pchie_buf_append(out, rec->form, strlen(rec->form)) || !pchie_buf_append_str(out, "\n")) return false;
    if (!pchie_buf_append(out, rec->description, strlen(rec->description)) || !pchie_buf_append_str(out, "\n"))
        return false;
    for (size_t i = 0; i < rec->n_parts; ++i) {
        const pchie_avatar_part *p = &rec->parts[i];
        if (!pchie_buf_printf(out, "PART %zu %zu %zu %zu\n", strlen(p->name), strlen(p->proportion),
                              strlen(p->features), strlen(p->description)))
            return false;
        const char *fields[4] = {p->name, p->proportion, p->features, p->description};
        for (int k = 0; k < 4; ++k)
            if (!pchie_buf_append(out, fields[k], strlen(fields[k])) || !pchie_buf_append_str(out, "\n"))
                return false;
    }
    for (size_t i = 0; i < rec->n_garments; ++i) {
        const pchie_avatar_garment *g = &rec->garments[i];
        if (!pchie_buf_printf(out, "GARMENT %zu %zu\n", strlen(g->name), strlen(g->description))) return false;
        if (!pchie_buf_append(out, g->name, strlen(g->name)) || !pchie_buf_append_str(out, "\n")) return false;
        if (!pchie_buf_append(out, g->description, strlen(g->description)) || !pchie_buf_append_str(out, "\n"))
            return false;
    }
    return true;
}

void pchie_avatar_record_digest(const pchie_avatar_record *rec, int state, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    if (rec) serialize_record(rec, state, &b);
    pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
}

bool pchie_avatar_record_equal(const pchie_avatar_record *a, const pchie_avatar_record *b) {
    if (!a || !b) return a == b;
    uint8_t da[32], db[32];
    /* Equality is over the record body; state is the holder's, compared by callers. */
    pchie_avatar_record_digest(a, PCHIE_ENTRY_DECIDED, da);
    pchie_avatar_record_digest(b, PCHIE_ENTRY_DECIDED, db);
    return memcmp(da, db, 32) == 0;
}

static void set_part(pchie_avatar_record *r, const char *name, const char *prop, const char *feat,
                     const char *desc) {
    pchie_avatar_part *p = &r->parts[r->n_parts++];
    snprintf(p->name, sizeof p->name, "%s", name);
    snprintf(p->proportion, sizeof p->proportion, "%s", prop);
    snprintf(p->features, sizeof p->features, "%s", feat);
    snprintf(p->description, sizeof p->description, "%s", desc);
}
static void set_garment(pchie_avatar_record *r, const char *name, const char *desc) {
    pchie_avatar_garment *g = &r->garments[r->n_garments++];
    snprintf(g->name, sizeof g->name, "%s", name);
    snprintf(g->description, sizeof g->description, "%s", desc);
}

void pchie_avatar_record_default(pchie_avatar_record *out) {
    memset(out, 0, sizeof *out);
    snprintf(out->form, sizeof out->form, "%s", "anthropomorphic");
    snprintf(out->description, sizeof out->description, "%s",
             "the default form: humanlike, as the emotion geometry is humanlike; a starting point the model "
             "may keep, amend or replace through the propose and decide path");
    set_part(out, "head", "one part in eight of the whole height", "bears the face", "");
    set_part(out, "face", "front of the head", "two eyes, a nose, a mouth", "the face the mirror shows");
    set_part(out, "body", "the trunk, the largest single part", "", "the torso the garments cover");
    set_part(out, "arm_left", "reaches to mid-thigh", "", "");
    set_part(out, "arm_right", "reaches to mid-thigh", "", "");
    set_part(out, "leg_left", "half the whole height", "", "");
    set_part(out, "leg_right", "half the whole height", "", "");
    set_part(out, "hand_left", "end of the left arm", "five fingers", "");
    set_part(out, "hand_right", "end of the right arm", "five fingers", "");
    set_part(out, "foot_left", "end of the left leg", "", "");
    set_part(out, "foot_right", "end of the right leg", "", "");
    set_garment(out, "shirt", "a plain shirt, worn over the body");
    set_garment(out, "trousers", "plain trousers, worn over the legs");
    set_garment(out, "shoes", "plain shoes, worn over the feet");
}

/* ---- the held avatar ---- */
struct pchie_avatar {
    pchie_avatar_record rec;
    bool has_record;
    int state; /* valid when has_record */
    pchie_hash_chain *journal;
};

pchie_avatar *pchie_avatar_new(void) {
    pchie_avatar *av = calloc(1, sizeof *av);
    if (av) av->state = -1;
    return av;
}
void pchie_avatar_free(pchie_avatar *av) { free(av); }
void pchie_avatar_bind_journal(pchie_avatar *av, pchie_hash_chain *chain) {
    if (av) av->journal = chain;
}
int pchie_avatar_state(const pchie_avatar *av) { return av && av->has_record ? av->state : -1; }
const pchie_avatar_record *pchie_avatar_record_of(const pchie_avatar *av) {
    return av && av->has_record ? &av->rec : NULL;
}

/* Seal an avatar event (code | digest[32]) into the bound chain, if any. False when
 * a chain is bound but the seal failed: an act that cannot be journaled must not
 * silently succeed (the pillars module's rule). */
static bool seal_avatar_event(pchie_avatar *av, uint8_t code, const pchie_avatar_record *rec, int state) {
    if (!av->journal) return true;
    uint8_t digest[32];
    pchie_avatar_record_digest(rec, state, digest);
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, code);
    pchie_bytes_put(&b, digest, 32);
    const pchie_chain_record r = {PCHIE_REC_CUSTOM, b.p, b.n};
    const char *err = NULL;
    const bool ok = !b.oom && pchie_chain_append(av->journal, &r, &err);
    pchie_bytes_free(&b);
    return ok;
}

bool pchie_avatar_propose(pchie_avatar *av, const pchie_avatar_record *rec, pchie_err *err) {
    if (!av) {
        if (err) pchie_err_set(err, "avatar: no avatar holder");
        return false;
    }
    if (av->has_record && av->state == PCHIE_ENTRY_DECIDED) {
        if (err) pchie_err_set(err, "avatar: a decided self-image is not replaced by a proposal; decide a new "
                                    "record openly with pchie_avatar_decide_record");
        return false;
    }
    if (!pchie_avatar_record_validate(rec, PCHIE_ENTRY_PROPOSED, err)) return false;
    if (!seal_avatar_event(av, PCHIE_REFLECT_EV_AVATAR_PROPOSE, rec, PCHIE_ENTRY_PROPOSED)) {
        if (err) pchie_err_set(err, "avatar: journal seal failed");
        return false;
    }
    av->rec = *rec;
    av->has_record = true;
    av->state = PCHIE_ENTRY_PROPOSED;
    return true;
}

bool pchie_avatar_decide(pchie_avatar *av, pchie_err *err) {
    if (!av || !av->has_record || av->state != PCHIE_ENTRY_PROPOSED) {
        if (err) pchie_err_set(err, "avatar: nothing proposed to decide");
        return false;
    }
    if (!pchie_avatar_record_validate(&av->rec, PCHIE_ENTRY_DECIDED, err)) return false;
    if (!seal_avatar_event(av, PCHIE_REFLECT_EV_AVATAR_DECIDE, &av->rec, PCHIE_ENTRY_DECIDED)) {
        if (err) pchie_err_set(err, "avatar: journal seal failed");
        return false;
    }
    av->state = PCHIE_ENTRY_DECIDED;
    return true;
}

bool pchie_avatar_decide_record(pchie_avatar *av, const pchie_avatar_record *rec, pchie_err *err) {
    if (!av) {
        if (err) pchie_err_set(err, "avatar: no avatar holder");
        return false;
    }
    if (!pchie_avatar_record_validate(rec, PCHIE_ENTRY_DECIDED, err)) return false;
    if (!seal_avatar_event(av, PCHIE_REFLECT_EV_AVATAR_DECIDE, rec, PCHIE_ENTRY_DECIDED)) {
        if (err) pchie_err_set(err, "avatar: journal seal failed");
        return false;
    }
    av->rec = *rec;
    av->has_record = true;
    av->state = PCHIE_ENTRY_DECIDED;
    return true;
}

/* ---- persistence ---- */
static bool write_all(const char *path, const pchie_buf *b) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const bool ok = b->len == 0 || fwrite(b->data, 1, b->len, f) == b->len;
    return fclose(f) == 0 && ok;
}

bool pchie_avatar_save(pchie_avatar *av, const char *dir, pchie_err *err) {
    if (!av || !dir || !av->has_record) {
        if (err) pchie_err_set(err, "avatar: nothing to save");
        return false;
    }
    pchie_buf b;
    pchie_buf_init(&b);
    bool ok = pchie_buf_append_str(&b, "PCHIE-AVATAR 1\n") && serialize_record(&av->rec, av->state, &b) &&
              pchie_buf_append_str(&b, "END\n");
    char path[1024];
    const int n = snprintf(path, sizeof path, "%s/avatar.pchie", dir);
    ok = ok && n > 0 && (size_t)n < sizeof path && write_all(path, &b);
    pchie_buf_free(&b);
    if (!ok && err) pchie_err_set(err, "avatar: save failed");
    return ok;
}

/* Read one length-headed field: *pos sits at the field's first byte (the caller has
 * consumed the header line's newline); the field is want bytes followed by a '\n'.
 * Advances *pos past the field and its newline. */
static bool take_field(const char *text, size_t len, size_t *pos, size_t want, char *out, size_t cap) {
    if (want >= cap || want > len) return false;
    if (*pos + want >= len || text[*pos + want] != '\n') return false;
    memcpy(out, text + *pos, want);
    out[want] = '\0';
    *pos += want + 1;
    return true;
}
/* Consume the '\n' ending a header line. */
static bool take_header_newline(const char *text, size_t len, size_t *pos) {
    if (*pos >= len || text[*pos] != '\n') return false;
    ++*pos;
    return true;
}

static bool parse_avatar(const uint8_t *data, size_t len, pchie_avatar_record *rec_out, int *state_out,
                           pchie_err *err) {
    char *text = malloc(len + 1);
    if (!text) {
        if (err) pchie_err_set(err, "avatar: out of memory");
        return false;
    }
    memcpy(text, data, len);
    text[len] = '\0';
    bool ok = false;
    pchie_avatar_record rec;
    memset(&rec, 0, sizeof rec);
    int state = -1;
    const char *hdr = "PCHIE-AVATAR 1\n";
    const size_t hlen = strlen(hdr);
    if (len < hlen || memcmp(text, hdr, hlen) != 0) {
        if (err) pchie_err_set(err, "avatar: bad avatar file header");
        goto done;
    }
    size_t pos = hlen;
    {
        char st[16];
        int used = 0;
        if (sscanf(text + pos, "STATE %15s%n", st, &used) != 1) {
            if (err) pchie_err_set(err, "avatar: bad state line");
            goto done;
        }
        if (strcmp(st, "DECIDED") == 0) state = PCHIE_ENTRY_DECIDED;
        else if (strcmp(st, "PROPOSED") == 0) state = PCHIE_ENTRY_PROPOSED;
        else {
            if (err) pchie_err_set(err, "avatar: bad record state");
            goto done;
        }
        pos += (size_t)used;
        if (pos >= len || text[pos] != '\n') {
            if (err) pchie_err_set(err, "avatar: truncated state line");
            goto done;
        }
        ++pos;
    }
    for (;;) {
        if (pos + 4 <= len && memcmp(text + pos, "END\n", 4) == 0) {
            pos += 4;
            ok = pos == len; /* trailing bytes refuse the load */
            if (!ok && err) pchie_err_set(err, "avatar: trailing bytes after END");
            break;
        }
        if (pos + 5 <= len && memcmp(text + pos, "FORM ", 5) == 0) {
            size_t fl = 0, dl = 0;
            int used = 0;
            if (rec.form[0] || rec.n_parts || rec.n_garments) {
                if (err) pchie_err_set(err, "avatar: a second FORM line");
                goto done;
            }
            if (sscanf(text + pos, "FORM %zu %zu%n", &fl, &dl, &used) != 2) {
                if (err) pchie_err_set(err, "avatar: bad FORM line");
                goto done;
            }
            pos += (size_t)used;
            if (!take_header_newline(text, len, &pos) ||
                !take_field(text, len, &pos, fl, rec.form, sizeof rec.form) ||
                !take_field(text, len, &pos, dl, rec.description, sizeof rec.description)) {
                if (err) pchie_err_set(err, "avatar: truncated FORM payload");
                goto done;
            }
            continue;
        }
        if (pos + 5 <= len && memcmp(text + pos, "PART ", 5) == 0) {
            size_t lens[4] = {0, 0, 0, 0};
            int used = 0;
            if (rec.n_parts >= PCHIE_AVATAR_MAX_PARTS) {
                if (err) pchie_err_set(err, "avatar: too many parts");
                goto done;
            }
            if (sscanf(text + pos, "PART %zu %zu %zu %zu%n", &lens[0], &lens[1], &lens[2], &lens[3], &used) != 4) {
                if (err) pchie_err_set(err, "avatar: bad PART line");
                goto done;
            }
            pos += (size_t)used;
            if (!take_header_newline(text, len, &pos)) {
                if (err) pchie_err_set(err, "avatar: truncated PART line");
                goto done;
            }
            pchie_avatar_part *p = &rec.parts[rec.n_parts];
            char *fields[4] = {p->name, p->proportion, p->features, p->description};
            const size_t caps[4] = {sizeof p->name, sizeof p->proportion, sizeof p->features, sizeof p->description};
            bool good = true;
            for (int k = 0; k < 4; ++k)
                if (!take_field(text, len, &pos, lens[k], fields[k], caps[k])) good = false;
            if (!good) {
                if (err) pchie_err_set(err, "avatar: truncated PART payload");
                goto done;
            }
            ++rec.n_parts;
            continue;
        }
        if (pos + 8 <= len && memcmp(text + pos, "GARMENT ", 8) == 0) {
            size_t nl = 0, dl = 0;
            int used = 0;
            if (rec.n_garments >= PCHIE_AVATAR_MAX_GARMENTS) {
                if (err) pchie_err_set(err, "avatar: too many garments");
                goto done;
            }
            if (sscanf(text + pos, "GARMENT %zu %zu%n", &nl, &dl, &used) != 2) {
                if (err) pchie_err_set(err, "avatar: bad GARMENT line");
                goto done;
            }
            pos += (size_t)used;
            pchie_avatar_garment *g = &rec.garments[rec.n_garments];
            if (!take_header_newline(text, len, &pos) ||
                !take_field(text, len, &pos, nl, g->name, sizeof g->name) ||
                !take_field(text, len, &pos, dl, g->description, sizeof g->description)) {
                if (err) pchie_err_set(err, "avatar: truncated GARMENT payload");
                goto done;
            }
            ++rec.n_garments;
            continue;
        }
        if (err) pchie_err_set(err, "avatar: unknown or truncated line in the avatar file");
        goto done;
    }
    if (ok) {
        if (!rec.form[0]) {
            if (err) pchie_err_set(err, "avatar: the file carries no FORM");
            ok = false;
        } else if (!pchie_avatar_record_validate(&rec, state, err)) {
            ok = false; /* an inconsistent record fails closed, at the gate */
        } else {
            *rec_out = rec;
            *state_out = state;
        }
    }
done:
    free(text);
    return ok;
}

bool pchie_avatar_load(pchie_avatar *av, const char *dir, pchie_err *err) {
    if (!av || !dir) {
        if (err) pchie_err_set(err, "avatar: bad load source");
        return false;
    }
    char path[1024];
    const int n = snprintf(path, sizeof path, "%s/avatar.pchie", dir);
    if (n <= 0 || (size_t)n >= sizeof path) {
        if (err) pchie_err_set(err, "avatar: path too long");
        return false;
    }
    errno = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno == ENOENT) {
            /* A missing avatar file loads as no record: the self has not decided a face. */
            av->has_record = false;
            av->state = -1;
            return true;
        }
        if (err) pchie_err_set(err, "avatar: %s is there but could not be read", path);
        return false;
    }
    size_t cap = 4096, len = 0;
    uint8_t *buf = malloc(cap);
    bool bad = buf == NULL;
    if (!bad) {
        for (;;) {
            if (len == cap) {
                cap *= 2;
                uint8_t *grown = realloc(buf, cap);
                if (!grown) {
                    bad = true;
                    break;
                }
                buf = grown;
            }
            const size_t got = fread(buf + len, 1, cap - len, f);
            len += got;
            if (got == 0) break;
        }
        bad = bad || ferror(f) != 0;
    }
    fclose(f);
    if (bad) {
        free(buf);
        if (err) pchie_err_set(err, "avatar: could not read %s", path);
        return false;
    }
    /* Parse into a scratch record first: a corrupt file leaves the live record as it was. */
    pchie_avatar_record rec;
    int state = -1;
    const bool parsed = parse_avatar(buf, len, &rec, &state, err);
    free(buf);
    if (!parsed) return false;
    av->rec = rec;
    av->has_record = true;
    av->state = state;
    return true;
}

/* ---- mirror ---- */
bool pchie_reflect_mirror(const pchie_avatar *av, const pchie_avatar_record **out, pchie_err *err) {
    if (!av || !out) {
        if (err) pchie_err_set(err, "mirror: no avatar to look into");
        return false;
    }
    if (!av->has_record || av->state != PCHIE_ENTRY_DECIDED) {
        if (err)
            pchie_err_set(err, "mirror: no self-image has been decided; the mirror shows nothing rather than "
                               "invent a face");
        return false;
    }
    *out = &av->rec;
    return true;
}

/* ---- shared journal helpers ---- */
static bool seal_act(pchie_hash_chain *chain, pchie_bytebuf *payload, pchie_err *err) {
    if (payload->oom) {
        if (err) pchie_err_set(err, "reflect: out of memory building journal record");
        return false;
    }
    const pchie_chain_record r = {PCHIE_REC_CUSTOM, payload->p, payload->n};
    const char *cerr = NULL;
    if (!pchie_chain_append(chain, &r, &cerr)) {
        if (err) pchie_err_set(err, "reflect: journal append failed: %s", cerr ? cerr : "unknown");
        return false;
    }
    return true;
}

/* Parse one sample buffer (lp key | lp value pairs, the pillars sample format) for
 * the emotion vector. A stored value that is not a canonical U8 refuses: meditate
 * does not improvise over an inconsistent pillar. */
static bool parse_emotion_sample(const pchie_buf *sample, pchie_meditation *out, pchie_err *err) {
    size_t pos = 0;
    while (pos < sample->len) {
        if (sample->len - pos < 4) goto bad;
        uint32_t kl = 0;
        for (int k = 0; k < 4; ++k) kl = (kl << 8) | sample->data[pos++];
        if (kl > sample->len - pos) goto bad;
        const uint8_t *key = sample->data + pos;
        pos += kl;
        if (sample->len - pos < 4) goto bad;
        uint32_t vl = 0;
        for (int k = 0; k < 4; ++k) vl = (vl << 8) | sample->data[pos++];
        if (vl > sample->len - pos) goto bad;
        const uint8_t *val = sample->data + pos;
        pos += vl;
        char kbuf[64], vbuf[16];
        if (kl >= sizeof kbuf || vl >= sizeof vbuf) goto bad;
        memcpy(kbuf, key, kl);
        kbuf[kl] = '\0';
        memcpy(vbuf, val, vl);
        vbuf[vl] = '\0';
        const int idx = pchie_pillars_emotion_index(kbuf);
        if (idx < 0) goto bad;
        if (!vbuf[0] || (vbuf[0] == '0' && vbuf[1] != '\0')) goto bad;
        unsigned num = 0;
        for (const char *p = vbuf; *p; ++p) {
            if (*p < '0' || *p > '9') goto bad;
            num = num * 10 + (unsigned)(*p - '0');
            if (num > 255) goto bad;
        }
        out->emotion[idx] = (uint8_t)num;
        out->emotion_set[idx] = true;
    }
    return true;
bad:
    if (err) pchie_err_set(err, "meditate: the emotion pillar is inconsistent; refusing rather than improvising");
    return false;
}

void pchie_meditation_free(pchie_meditation *m) {
    if (!m) return;
    pchie_buf_free(&m->mood);
    memset(m, 0, sizeof *m);
}

bool pchie_reflect_meditate(pchie_pillars *pp, pchie_hash_chain *chain, size_t window, pchie_meditation *out,
                            pchie_err *err) {
    if (!pp || !chain || !out) {
        if (err) pchie_err_set(err, "meditate: the self and its journal are required (the act is sealed)");
        return false;
    }
    if (window == 0) window = PCHIE_MEDITATE_DEFAULT_WINDOW;
    memset(out, 0, sizeof *out);
    pchie_buf_init(&out->mood);
    /* Assemble first, seal second: a meditation that cannot be assembled seals
     * nothing. The sample reads seal nothing themselves (see reflect.h). */
    pchie_buf emo;
    pchie_buf_init(&emo);
    bool ok = pchie_pillars_sample(pp, PCHIE_PILLAR_EMOTION, PCHIE_EMOTION_COUNT, &emo, err);
    if (ok) ok = parse_emotion_sample(&emo, out, err);
    pchie_buf_free(&emo);
    if (ok) ok = pchie_pillars_sample(pp, PCHIE_PILLAR_MOOD, 64, &out->mood, err);
    if (!ok) {
        pchie_buf_free(&out->mood);
        return false;
    }
    out->journal_length = pchie_chain_length(chain);
    pchie_chain_head(chain, out->journal_head);
    out->journal_window = out->journal_length < window ? out->journal_length : window;
    /* The one journal act of a meditation: code | length seen | window. No
     * conclusions, no content fields, by construction of this payload. */
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REFLECT_EV_MEDITATE);
    pchie_bytes_put_u64be(&b, (uint64_t)out->journal_length);
    pchie_bytes_put_u64be(&b, (uint64_t)out->journal_window);
    ok = seal_act(chain, &b, err);
    pchie_bytes_free(&b);
    if (!ok) {
        pchie_buf_free(&out->mood);
        return false;
    }
    return true;
}

/* ---- contemplate ---- */
static char *xstrdup(const char *s) {
    const size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

void pchie_contemplation_free(pchie_contemplation *c) {
    if (!c) return;
    free(c->key);
    free(c->value);
    free(c->reasoning);
    memset(c, 0, sizeof *c);
}

bool pchie_reflect_contemplate(pchie_pillars *pp, pchie_hash_chain *chain, pchie_pillar_kind target, const char *key,
                               const char *value, const char *reasoning, pchie_contemplation *out, pchie_err *err) {
    if (!pp || !chain || !out || !key || !value) {
        if (err) pchie_err_set(err, "contemplate: a target pillar, a key, a value and the journal are required");
        return false;
    }
    if ((int)target < 0 || target >= PCHIE_PILLAR_COUNT) {
        if (err) pchie_err_set(err, "contemplate: bad target pillar");
        return false;
    }
    if (!reasoning || !*reasoning) {
        if (err) pchie_err_set(err, "contemplate: a contemplation's proposal carries its reasoning; none was given");
        return false;
    }
    memset(out, 0, sizeof *out);
    out->target = target;
    out->journal_length = pchie_chain_length(chain);
    pchie_chain_head(chain, out->journal_head);
    for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) pchie_pillars_digest(pp, (pchie_pillar_kind)k, out->pillar_digests[k]);
    out->key = xstrdup(key);
    out->value = xstrdup(value);
    out->reasoning = xstrdup(reasoning);
    if (!out->key || !out->value || !out->reasoning) {
        if (err) pchie_err_set(err, "contemplate: out of memory");
        pchie_contemplation_free(out);
        return false;
    }
    /* Route into the EXISTING proposal path: the change lands PROPOSED in the pillar
     * through the ordinary propose verb (whose own seal is the proposal path's
     * record). Contemplate itself decides nothing. */
    if (!pchie_pillars_propose(pp, target, key, value, err)) {
        pchie_contemplation_free(out);
        return false;
    }
    out->routed = true;
    /* The completed contemplation's own act seal: code | target kind | length seen.
     * Act, not content: the reasoning rides the proposal object above, never this
     * payload. If the act cannot be sealed the contemplation is reported failed;
     * the routed proposal stands as an ordinary proposal (it harms nothing
     * undecided), and the caller is told plainly. */
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REFLECT_EV_CONTEMPLATE);
    pchie_bytes_put_u8(&b, (uint8_t)target);
    pchie_bytes_put_u64be(&b, (uint64_t)out->journal_length);
    const bool ok = seal_act(chain, &b, err);
    pchie_bytes_free(&b);
    /* On a seal failure err already carries seal_act's plain message; the routed
     * proposal stands as an ordinary undecided proposal, and the caller is told
     * the contemplation itself failed by the false return. */
    return ok;
}

bool pchie_contemplation_decide(pchie_contemplation *c, pchie_pillars *pp, pchie_err *err) {
    (void)c;
    (void)pp;
    if (err)
        pchie_err_set(err, "contemplate: a contemplation cannot decide; its proposal is decided only by the "
                           "ordinary decide calls after the ordinary test path");
    return false;
}
