/* Shared support for the acceptance-gate batteries (tests/test_gate*.c): the same stub
 * interpreter, synthetic pack writer and file helpers the pet session tests use, factored
 * once so each gate battery stays about its gate. Everything here is test scaffolding; no
 * product code. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef GATE_SUPPORT_H
#define GATE_SUPPORT_H
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/pet_session.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(__GNUC__)
#define GS_MAYBE_UNUSED __attribute__((unused))
#else
#define GS_MAYBE_UNUSED
#endif

/* ---- small utilities ---- */
GS_MAYBE_UNUSED static uint64_t gs_fnv1a(uint64_t h, const void *data, size_t n) {
    const uint8_t *b = data;
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}
GS_MAYBE_UNUSED static uint64_t gs_fnv_u32le(uint64_t h, uint32_t v) {
    const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    return gs_fnv1a(h, b, 4);
}
GS_MAYBE_UNUSED static void gs_w32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
GS_MAYBE_UNUSED static void gs_w64(uint8_t *p, uint64_t v) {
    gs_w32(p, (uint32_t)v);
    gs_w32(p + 4, (uint32_t)(v >> 32));
}
GS_MAYBE_UNUSED static uint64_t gs_al256(uint64_t x) { return (x + 255) / 256 * 256; }
GS_MAYBE_UNUSED static void gs_hex32(const uint8_t *h, char out[65]) { pchie_pet_hex(h, 32, out); }
GS_MAYBE_UNUSED static void gs_mkdir(const char *d) { (void)mkdir(d, 0700); }

/* Whole file into a malloc'd, NUL-terminated buffer (NULL on failure). */
GS_MAYBE_UNUSED static char *gs_read_all(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 1 << 16, n = 0;
    char *buf = malloc(cap);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    for (;;) {
        if (n + 1 >= cap) {
            cap *= 2;
            char *grown = realloc(buf, cap);
            if (!grown) {
                free(buf);
                fclose(f);
                return NULL;
            }
            buf = grown;
        }
        const size_t got = fread(buf + n, 1, cap - n - 1, f);
        n += got;
        if (got == 0) break;
    }
    fclose(f);
    buf[n] = '\0';
    if (len_out) *len_out = n;
    return buf;
}
GS_MAYBE_UNUSED static bool gs_write_all(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const bool ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}
GS_MAYBE_UNUSED static bool gs_copy_file(const char *from, const char *to) {
    size_t n = 0;
    char *buf = gs_read_all(from, &n);
    if (!buf) return false;
    const bool ok = gs_write_all(to, buf, n);
    free(buf);
    return ok;
}
GS_MAYBE_UNUSED static bool gs_file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}
/* Resident set size of this process, in KiB (0 when unreadable). */
GS_MAYBE_UNUSED static long gs_rss_kb(void) {
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[256];
    long kb = 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "VmRSS: %ld kB", &kb) == 1) break;
    }
    fclose(f);
    return kb;
}

/* ---- the synthetic pack: one tensor, one group of 128 weights (as test_pet_session) ---- */
typedef struct {
    uint64_t body;  /* offset where the aligned body starts (header + directory before it) */
    uint64_t coff, cbytes, soff, sbytes, total;
} gs_pack_layout;

/* seed varies the code bytes (and therefore the generation hash) without changing the
 * layout; two packs with the same name and bits have byte-identical sizes and offsets. */
GS_MAYBE_UNUSED static bool gs_write_pack(const char *path, int bits, const char *name, uint32_t seed,
                                          gs_pack_layout *lay) {
    const uint32_t rows = 1, cols = 128;
    const size_t cbytes = (size_t)bits * 16, sbytes = 2;
    if (cbytes > 128) return false;
    uint8_t codes[128], scales[2];
    for (size_t k = 0; k < cbytes; ++k) codes[k] = (uint8_t)(k * 7 + seed + (uint32_t)bits);
    for (size_t k = 0; k < sbytes; ++k) scales[k] = (uint8_t)(0x30 + k + seed);
    uint64_t gen = 1469598103934665603ull;
    gen = gs_fnv1a(gen, "NQ2U", 4);
    gen = gs_fnv_u32le(gen, (uint32_t)bits);
    gen = gs_fnv_u32le(gen, 1);
    gen = gs_fnv1a(gen, name, strlen(name));
    gen = gs_fnv_u32le(gen, rows);
    gen = gs_fnv_u32le(gen, cols);
    gen = gs_fnv1a(gen, codes, cbytes);
    gen = gs_fnv1a(gen, scales, sbytes);
    const uint64_t hdr = 4 + 12 + 16 + 4 + 8 + 8 + 4 + 24 + 8 + 2 + strlen(name) + 12 + 32;
    const uint64_t body = gs_al256(hdr);
    const uint64_t coff = body, soff = gs_al256(coff + cbytes), total = gs_al256(soff + sbytes);
    uint8_t *img = calloc(1, (size_t)total);
    if (!img) return false;
    uint8_t *p = img;
    memcpy(p, "NQ2\0", 4);
    p += 4;
    gs_w32(p, 3);
    gs_w32(p + 4, 128);
    gs_w32(p + 8, 1u << bits); /* version, block, entries */
    p += 12;
    gs_w64(p, 128); /* total weights */
    gs_w64(p + 8, 1); /* total groups */
    p += 16;
    gs_w32(p, 1);
    p += 4;
    gs_w64(p, 1); /* groups in tensor 0 */
    p += 8;
    gs_w64(p, gen);
    p += 8;
    gs_w32(p, 8); /* flags: uniform */
    p += 4;
    gs_w32(p, (uint32_t)bits);
    gs_w32(p + 4, (1u << bits) - 1);
    gs_w32(p + 8, 1u << (bits - 1));
    gs_w32(p + 12, 1);
    gs_w32(p + 16, 256);
    gs_w32(p + 20, 0); /* bits, qmax, off, sfmt, align, reserved */
    p += 24;
    gs_w64(p, body);
    p += 8;
    const uint16_t L = (uint16_t)strlen(name);
    p[0] = (uint8_t)L;
    p[1] = (uint8_t)(L >> 8);
    p += 2;
    memcpy(p, name, L);
    p += L;
    gs_w32(p, rows);
    gs_w32(p + 4, cols);
    gs_w32(p + 8, 1);
    p += 12;
    gs_w64(p, coff);
    gs_w64(p + 8, cbytes);
    gs_w64(p + 16, soff);
    gs_w64(p + 24, sbytes);
    memcpy(img + coff, codes, cbytes);
    memcpy(img + soff, scales, sbytes);
    const bool ok = gs_write_all(path, img, (size_t)total);
    if (lay) {
        lay->body = body;
        lay->coff = coff;
        lay->cbytes = cbytes;
        lay->soff = soff;
        lay->sbytes = sbytes;
        lay->total = total;
    }
    free(img);
    return ok;
}

/* ---- the stub interpreter: a deterministic reply from the sample bytes ---- */
typedef struct {
    char label[16];
    int swaps;
    size_t refuse_over; /* refuse a sample longer than this (0: never), like a prompt cap */
} gs_stub_t;
GS_MAYBE_UNUSED static bool gs_stub_swap(void *self, pchie_err *err) {
    (void)err;
    ++((gs_stub_t *)self)->swaps;
    return true;
}
GS_MAYBE_UNUSED static bool gs_stub_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out,
                                              pchie_err *err) {
    (void)self, (void)feed, (void)out;
    if (err) pchie_err_set(err, "stub: feeds are not used here");
    return false;
}
GS_MAYBE_UNUSED static bool gs_stub_interpret_sample(void *self, int pillar, const uint8_t *sample, size_t len,
                                                     pchie_rec_reading *out, pchie_err *err) {
    gs_stub_t *st = self;
    if (st->refuse_over && len > st->refuse_over) {
        if (err) pchie_err_set(err, "stub: the sample (%zu bytes) is over the stub's room (%zu)", len, st->refuse_over);
        return false;
    }
    uint8_t d[32];
    char hx[65];
    pchie_sha256(sample, len, d);
    pchie_pet_hex(d, 8, hx);
    pchie_rec_reading_free(out);
    pchie_rec_reading_init(out);
    if (!pchie_buf_printf(&out->text, "stub-%s heard pillar %d (sample %s, %zu bytes, swap %d)", st->label, pillar, hx,
                          len, st->swaps))
        return false;
    pchie_sha256(out->text.data, out->text.len, out->digest);
    return true;
}
GS_MAYBE_UNUSED static const char *gs_stub_name(const void *self) { return ((const gs_stub_t *)self)->label; }
GS_MAYBE_UNUSED static void gs_stub_destroy(void *self) { free(self); }
GS_MAYBE_UNUSED static bool gs_stub_load_pack(void *self, const char *path, pchie_err *err) {
    (void)self;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) pchie_err_set(err, "stub: cannot open %s", path);
        return false;
    }
    fclose(f);
    return true;
}
GS_MAYBE_UNUSED static const pchie_rec_interp_ops gs_stub_ops = {gs_stub_swap, gs_stub_interpret,
                                                                 gs_stub_interpret_sample, gs_stub_name,
                                                                 gs_stub_destroy, gs_stub_load_pack};
GS_MAYBE_UNUSED static pchie_rec_interpreter gs_make_stub(const char *label, gs_stub_t **keep) {
    gs_stub_t *st = calloc(1, sizeof *st);
    if (st) snprintf(st->label, sizeof st->label, "%s", label);
    if (keep) *keep = st;
    return (pchie_rec_interpreter){&gs_stub_ops, st};
}
GS_MAYBE_UNUSED static bool gs_meta_compose(void *self, const char *query, const pchie_rec_reading *l,
                                            const pchie_rec_reading *r, pchie_buf *answer, pchie_err *err) {
    (void)self, (void)query, (void)r, (void)err;
    return pchie_buf_append(answer, l->text.data, l->text.len);
}
GS_MAYBE_UNUSED static const char *gs_meta_name(const void *self) {
    (void)self;
    return "stub-metacognate";
}
GS_MAYBE_UNUSED static const pchie_metacognate_ops gs_meta_ops = {gs_meta_compose, gs_meta_name, NULL};

/* Remove every file a self folder can hold (pillars, sitting record, verify cache,
 * journals and stray temp files), so a battery starts from a fresh self.
 * B13 extension (Dec 11, 2026): the list also names the commit checkpoint, the
 * writer lock and the retained previous generation, which the persistence format
 * gained after this helper was first written; a "fresh self" must not inherit them. */
GS_MAYBE_UNUSED static void gs_clean_self(const char *dir) {
    static const char *const names[] = {"personality.pchie", "preferences.pchie", "memory.pchie", "mood.pchie",
                                        "emotion.pchie",     "sitting.pchie",     "pack-verified.txt",
                                        "checkpoint.pchie",  "writer.lock",
                                        "sitting.pchie.tmp", "memory.pchie.tmp"};
    char p[1024];
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        snprintf(p, sizeof p, "%s/%s", dir, names[i]);
        remove(p);
    }
    static const char *const pillars[] = {"personality.pchie", "preferences.pchie", "memory.pchie", "mood.pchie",
                                          "emotion.pchie"};
    for (size_t i = 0; i < sizeof pillars / sizeof pillars[0]; ++i) {
        snprintf(p, sizeof p, "%s/prev-gen/%s", dir, pillars[i]);
        remove(p);
    }
    for (int s = 1; s <= 8; ++s) {
        snprintf(p, sizeof p, "%s/journal-sitting-%04d.jsonl", dir, s);
        remove(p);
        snprintf(p, sizeof p, "%s/journal-sitting-%04d.jsonl.tmp", dir, s);
        remove(p);
    }
}

/* Open a session on the stubs (U8 rule) and seat the pack in all three seats. */
GS_MAYBE_UNUSED static bool gs_open_seated(pchie_pet_session *ps, const char *pack, pchie_err *err) {
    pchie_metacognate meta = {&gs_meta_ops, NULL};
    if (!pchie_pet_session_open(ps, gs_make_stub("left", NULL), gs_make_stub("right", NULL), meta, 8, err))
        return false;
    return pchie_pet_session_seat(ps, pack, NULL, NULL, err);
}

#endif /* GATE_SUPPORT_H */
