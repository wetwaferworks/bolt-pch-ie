/* Hemisphere mode seating tests (pet_seat), on built-in STUB interpreters: no engine,
 * no model. Tiny synthetic U8 .nq2 packs (the test_pet_session writer, with a salt so
 * two packs are two different models) exercise the real seating paths. Checked:
 *   - the historical seating (and an explicit UNSPEC) journals byte for byte what it
 *     always journaled: Gizmo's modes change nothing until a mode is selected;
 *   - an explicitly selected twin / independent / stub mode seats exactly as the
 *     historical path does, plus ONE last record: the mode line, whose sealed digest is
 *     the line's own SHA-256, and the captured records recompute to the live head;
 *   - recombinant is refused on the one-pack path, and the recombinant path refuses
 *     two paths to the same bytes BEFORE sealing anything;
 *   - a true recombinant seating seats each parent in its own hemisphere, reports
 *     each seat's own file, and seals the recombinant mode line.
 * Co-implementation: JD and Elfie. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/pet_seat.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[PET-MODES] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static uint64_t fnv1a(uint64_t h, const void *data, size_t n) {
    const uint8_t *b = data;
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}
static uint64_t fnv_u32le(uint64_t h, uint32_t v) {
    const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    return fnv1a(h, b, 4);
}
static void w32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static void w64(uint8_t *p, uint64_t v) {
    w32(p, (uint32_t)v);
    w32(p + 4, (uint32_t)(v >> 32));
}
static uint64_t al256(uint64_t x) { return (x + 255) / 256 * 256; }

/* One tensor, one group of 128 weights; the salt makes a different model of the pack. */
static bool write_pack(const char *path, int bits, int salt) {
    static const char name[] = "w.weight";
    const uint32_t rows = 1, cols = 128;
    const size_t cbytes = (size_t)bits * 16, sbytes = 2;
    uint8_t codes[128], scales[2];
    for (size_t k = 0; k < cbytes; ++k) codes[k] = (uint8_t)(k * 7 + 3 + bits + salt * 29);
    for (size_t k = 0; k < sbytes; ++k) scales[k] = (uint8_t)(0x30 + k + salt);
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
    if (!img) return false;
    uint8_t *p = img;
    memcpy(p, "NQ2\0", 4);
    p += 4;
    w32(p, 3);
    w32(p + 4, 128);
    w32(p + 8, 1u << bits);
    p += 12;
    w64(p, 128);
    w64(p + 8, 1);
    p += 16;
    w32(p, 1);
    p += 4;
    w64(p, 1);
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
    w32(p + 20, 0);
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
    if (!f) {
        free(img);
        return false;
    }
    const bool ok = fwrite(img, 1, (size_t)total, f) == (size_t)total && fclose(f) == 0;
    free(img);
    return ok;
}

static bool copy_file(const char *from, const char *to) {
    FILE *a = fopen(from, "rb"), *b = a ? fopen(to, "wb") : NULL;
    bool ok = a && b;
    char buf[4096];
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof buf, a)) > 0) ok = fwrite(buf, 1, n, b) == n;
    if (a) fclose(a);
    if (b) ok = fclose(b) == 0 && ok;
    return ok;
}

/* ---- the stub interpreter (the same shape as test_pet_session's) ---- */
typedef struct {
    char label[16];
    int swaps;
} stub_t;
static bool stub_swap(void *self, pchie_err *err) {
    (void)err;
    ++((stub_t *)self)->swaps;
    return true;
}
static bool stub_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    (void)self, (void)feed, (void)out;
    if (err) pchie_err_set(err, "stub: feeds are not used here");
    return false;
}
static bool stub_interpret_sample(void *self, int pillar, const uint8_t *sample, size_t len, pchie_rec_reading *out,
                                  pchie_err *err) {
    stub_t *st = self;
    (void)err;
    uint8_t d[32];
    char hx[65];
    pchie_sha256(sample, len, d);
    pchie_pet_hex(d, 8, hx);
    pchie_rec_reading_free(out);
    pchie_rec_reading_init(out);
    if (!pchie_buf_printf(&out->text, "stub-%s heard pillar %d (sample %s, %zu bytes, swap %d)", st->label, pillar, hx, len,
                          st->swaps))
        return false;
    pchie_sha256(out->text.data, out->text.len, out->digest);
    return true;
}
static const char *stub_name(const void *self) { return ((const stub_t *)self)->label; }
static void stub_destroy(void *self) { free(self); }
static bool stub_load_pack(void *self, const char *path, pchie_err *err) {
    (void)self;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) pchie_err_set(err, "stub: cannot open %s", path);
        return false;
    }
    fclose(f);
    return true;
}
static const pchie_rec_interp_ops stub_ops = {stub_swap, stub_interpret, stub_interpret_sample, stub_name, stub_destroy,
                                              stub_load_pack};
static pchie_rec_interpreter make_stub(const char *label) {
    stub_t *st = calloc(1, sizeof *st);
    if (st) snprintf(st->label, sizeof st->label, "%s", label);
    return (pchie_rec_interpreter){&stub_ops, st};
}
static bool meta_compose(void *self, const char *query, const pchie_rec_reading *l, const pchie_rec_reading *r,
                         pchie_buf *answer, pchie_err *err) {
    (void)self, (void)query, (void)r, (void)err;
    return pchie_buf_append(answer, l->text.data, l->text.len);
}
static const char *meta_name(const void *self) {
    (void)self;
    return "stub-metacognate";
}
static const pchie_metacognate_ops meta_ops = {meta_compose, meta_name, NULL};

/* ---- a system under test: static, because the journal observer points into it ---- */
typedef struct {
    pchie_metacognate_system sys;
    pchie_pet_rec_log log;
} fixture;
static bool fixture_open(fixture *f, pchie_err *err) {
    memset(f, 0, sizeof *f);
    pchie_metacognate meta = {&meta_ops, NULL};
    if (!pchie_metacognate_system_init(&f->sys, make_stub("left"), make_stub("right"), meta, err)) return false;
    f->sys.journal.observer = pchie_pet_rec_log_observe;
    f->sys.journal.observer_ctx = &f->log;
    return pchie_metacognate_system_require_pack_bits(&f->sys, 8, err);
}
static void fixture_close(fixture *f) {
    pchie_metacognate_system_destroy(&f->sys);
    pchie_pet_rec_log_free(&f->log);
}
static bool logs_equal(const pchie_pet_rec_log *a, const pchie_pet_rec_log *b, size_t n) {
    if (a->n < n || b->n < n) return false;
    for (size_t i = 0; i < n; ++i)
        if (a->v[i].kind != b->v[i].kind || a->v[i].len != b->v[i].len ||
            (a->v[i].len && memcmp(a->v[i].payload, b->v[i].payload, a->v[i].len)))
            return false;
    return true;
}
static bool log_describes(const pchie_pet_rec_log *log, size_t i, const char *needle) {
    char desc[4096];
    if (i >= log->n) return false;
    pchie_pet_describe(&log->v[i], desc, sizeof desc);
    return strstr(desc, needle) != NULL;
}

static const char *PA = "pet-modes-a.nq2", *PB = "pet-modes-b.nq2", *PA2 = "pet-modes-a-copy.nq2";

int main(void) {
    pchie_err err;
    pchie_err_clear(&err);
    check(write_pack(PA, 8, 0) && write_pack(PB, 8, 1) && copy_file(PA, PA2),
          "two distinct synthetic U8 packs written, plus a byte copy of the first");

    /* ---- the historical seating is untouched, and UNSPEC is the historical seating ---- */
    static fixture f_legacy, f_unspec;
    pchie_pet_seating s_legacy, s_unspec;
    check(fixture_open(&f_legacy, &err) && pchie_pet_seat_all(&f_legacy.sys, PA, NULL, &s_legacy, &err),
          "the historical one-pack seating runs");
    check(fixture_open(&f_unspec, &err) &&
              pchie_pet_seat_all_mode(&f_unspec.sys, PA, PCHIE_PET_HEMI_MODE_UNSPEC, NULL, NULL, &s_unspec, &err),
          "an explicit UNSPEC seating runs");
    check(f_legacy.log.n == f_unspec.log.n && logs_equal(&f_legacy.log, &f_unspec.log, f_legacy.log.n) &&
              s_unspec.mode == PCHIE_PET_HEMI_MODE_UNSPEC,
          "UNSPEC journals byte for byte what the historical seating journals");
    check(!memcmp(s_legacy.right_file_sha256, s_legacy.file_sha256, 32) &&
              !memcmp(s_legacy.meta_file_sha256, s_legacy.file_sha256, 32) &&
              s_legacy.right_file_bytes == s_legacy.file_bytes && s_legacy.meta_file_bytes == s_legacy.file_bytes,
          "one pack in all three seats: each seat's own file is that file");
    const uint64_t gen_a = s_legacy.left->generation;
    const size_t legacy_n = f_legacy.log.n;

    /* ---- an explicit mode adds exactly one record: the mode line, last ---- */
    static fixture f_twin;
    pchie_pet_seating s_twin;
    check(fixture_open(&f_twin, &err) &&
              pchie_pet_seat_all_mode(&f_twin.sys, PA, PCHIE_PET_HEMI_MODE_TWIN, NULL, NULL, &s_twin, &err),
          "an explicit twin seating runs");
    check(f_twin.log.n == legacy_n + 1 && logs_equal(&f_legacy.log, &f_twin.log, legacy_n),
          "twin seats exactly as the historical path, plus one record");
    check(log_describes(&f_twin.log, legacy_n, "hemisphere mode twin: one pack in all three seats") &&
              log_describes(&f_twin.log, legacy_n, "the right hemisphere takes the left's reading"),
          "the last record is the twin mode line");
    check(pchie_pet_rec_log_matches(&f_twin.log, &f_twin.sys) && s_twin.mode == PCHIE_PET_HEMI_MODE_TWIN,
          "the mode record is inside the chain the head recomputes");

    static fixture f_ind, f_stub;
    pchie_pet_seating s_ind, s_stub;
    check(fixture_open(&f_ind, &err) &&
              pchie_pet_seat_all_mode(&f_ind.sys, PA, PCHIE_PET_HEMI_MODE_INDEPENDENT, NULL, NULL, &s_ind, &err) &&
              log_describes(&f_ind.log, f_ind.log.n - 1, "hemisphere mode independent") &&
              log_describes(&f_ind.log, f_ind.log.n - 1, "each hemisphere reads for itself"),
          "independent seals its own mode line");
    check(fixture_open(&f_stub, &err) &&
              pchie_pet_seat_all_mode(&f_stub.sys, PA, PCHIE_PET_HEMI_MODE_STUB, NULL, NULL, &s_stub, &err) &&
              log_describes(&f_stub.log, f_stub.log.n - 1, "hemisphere mode stub"),
          "stub seals its own mode line");

    /* ---- recombinant refuses to be claimed with one pack, or with one model twice ---- */
    static fixture f_refuse;
    check(fixture_open(&f_refuse, &err), "the refusal fixture opens");
    const size_t before = pchie_metacognate_system_journal_length(&f_refuse.sys);
    pchie_pet_seating s_x;
    check(!pchie_pet_seat_all_mode(&f_refuse.sys, PA, PCHIE_PET_HEMI_MODE_RECOMBINANT, NULL, NULL, &s_x, &err) &&
              strstr(err.msg, "distinct parent packs") &&
              pchie_metacognate_system_journal_length(&f_refuse.sys) == before,
          "the one-pack path refuses recombinant, sealing nothing");
    pchie_err_clear(&err);
    check(!pchie_pet_seat_recombinant(&f_refuse.sys, PA, PA2, PA, NULL, NULL, &s_x, &err) &&
              strstr(err.msg, "distinct parent packs") &&
              pchie_metacognate_system_journal_length(&f_refuse.sys) == before,
          "two paths to the same bytes are refused before anything is sealed");
    pchie_err_clear(&err);
    uint8_t dummy_sha[32] = {0};
    const pchie_pet_seat_opts cached = {dummy_sha, "nowhere/pack-verified.txt"};
    check(!pchie_pet_seat_recombinant(&f_refuse.sys, PA, PB, PA, &cached, NULL, &s_x, &err) &&
              strstr(err.msg, "verify-cache") && pchie_metacognate_system_journal_length(&f_refuse.sys) == before,
          "the one-pack verify-cache shortcut is refused for recombinant seating");

    /* ---- a true recombinant seating ---- */
    static fixture f_b, f_rec;
    pchie_pet_seating s_b, s_rec;
    check(fixture_open(&f_b, &err) && pchie_pet_seat_all(&f_b.sys, PB, NULL, &s_b, &err), "pack B seats alone");
    const uint64_t gen_b = s_b.left->generation;
    check(gen_a != gen_b, "the two synthetic packs are two different models");
    check(fixture_open(&f_rec, &err) && pchie_pet_seat_recombinant(&f_rec.sys, PA, PB, PA, NULL, NULL, &s_rec, &err),
          "recombinant seating runs (left A, right B, metacognate A)");
    check(s_rec.left->generation == gen_a && s_rec.right->generation == gen_b && s_rec.meta->generation == gen_a,
          "each seat holds its own parent");
    check(s_rec.mode == PCHIE_PET_HEMI_MODE_RECOMBINANT && s_rec.right_file_bytes == s_b.file_bytes &&
              memcmp(s_rec.right_file_sha256, s_rec.file_sha256, 32) != 0,
          "the seating reports the right seat's own file, and it is not the left's");
    bool mode_seen = false;
    for (size_t i = 0; i < f_rec.log.n; ++i) {
        char desc[4096];
        pchie_pet_describe(&f_rec.log.v[i], desc, sizeof desc);
        if (strstr(desc, "hemisphere mode recombinant")) mode_seen = true;
    }
    check(mode_seen && log_describes(&f_rec.log, f_rec.log.n - 1, "hemisphere mode recombinant"),
          "the recombinant mode line is sealed, and it is the last record");
    check(pchie_pet_rec_log_matches(&f_rec.log, &f_rec.sys), "the recombinant journal recomputes to its head");

    fixture_close(&f_legacy);
    fixture_close(&f_unspec);
    fixture_close(&f_twin);
    fixture_close(&f_ind);
    fixture_close(&f_stub);
    fixture_close(&f_refuse);
    fixture_close(&f_b);
    fixture_close(&f_rec);
    remove(PA);
    remove(PB);
    remove(PA2);
    if (g_fail) printf("last error: %s\n", err.msg);
    printf("[PET-MODES] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
