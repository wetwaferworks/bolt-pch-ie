/* Speaker-tag tests (pet_session + glimmer_process), for the tag ratified in bolt on
 * Dec 11, 2026 (Gizmo's Morning Technical Disposition item B10, authorized by JD):
 * the canonical own-turn tag is "being: " (7 bytes); the historical tag is "pet: "
 * (5 bytes). Checked:
 *   - the classification (pchie_glimmer_entry_is_own) accepts both tags as own turns,
 *     with the body just past the tag, and nothing else — near-miss prefixes, the
 *     truncated web-era form, user lines and untagged text are not own turns;
 *   - a live turn (stub interpreter, real seating path, as in test_pet_session)
 *     remembers its reply under the canonical tag, byte for byte, in the pillar and
 *     in the sealed journal record; no new entry carries the historical tag or a
 *     truncated one;
 *   - a journal sealed BEFORE the ratification (tests/fixtures/
 *     historical-speaker-tag-journal.jsonl, written by the pre-ratification
 *     test_pet_session on Dec 11, 2026; its own-turn entries carry "pet: ") still
 *     verifies with the tree's own verifier, to the very head the old code sealed,
 *     and its historical entries still classify as own turns. Sealed records are
 *     never rewritten; this test would fail if they had been.
 * Co-implementation: JD and Elfie (Crew B1). MIT License, (c) 2026 Jaydee Wetwork /
 * Wet Wafer Works. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/glimmer_process.h"
#include "pchie_c/pet_session.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[SPEAKER-TAG] %-74s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

/* ---- pack writer and stub interpreter: the same machinery as test_pet_session ---- */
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

static bool write_pack(const char *path, int bits) {
    static const char name[] = "w.weight";
    const uint32_t rows = 1, cols = 128;
    const size_t cbytes = (size_t)bits * 16, sbytes = 2;
    uint8_t codes[128], scales[2];
    for (size_t k = 0; k < cbytes; ++k) codes[k] = (uint8_t)(k * 7 + 3 + bits);
    for (size_t k = 0; k < sbytes; ++k) scales[k] = (uint8_t)(0x30 + k);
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
    w32(p, 8);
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
    if (!pchie_buf_printf(&out->text, "stub-%s heard pillar %d (sample %s, %zu bytes, swap %d)", st->label, pillar, hx,
                          len, st->swaps))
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

/* ---- helpers ---- */
static uint32_t rd_u32be(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
/* The values of a pillar sample, in order (framing: u32be key len | key | u32be value len | value). */
static size_t sample_values(const uint8_t *s, size_t len, const char **vals, uint32_t *vlens, size_t cap) {
    size_t n = 0, i = 0;
    while (i + 4 <= len && n < cap) {
        const uint32_t kl = rd_u32be(s + i);
        i += 4;
        if (kl > len - i) break;
        i += kl;
        if (i + 4 > len) break;
        const uint32_t vl = rd_u32be(s + i);
        i += 4;
        if (vl > len - i) break;
        vals[n] = (const char *)s + i;
        vlens[n] = vl;
        ++n;
        i += vl;
    }
    return n;
}
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* The head the pre-ratification code sealed over the fixture journal (also the
 * G_MEM_END_HEAD golden of the pre-ratification test_pet_session). */
#define HISTORICAL_HEAD "ed49512963969b5d2ed6092b75b5113d8c37b811d43a6847f8422d51389bc12d"
#define HISTORICAL_RECORDS 101

int main(void) {
    pchie_err err;
    pchie_err_clear(&err);

    /* ---- the classification ---- */
    {
        const char *body = NULL;
        check(pchie_glimmer_entry_is_own("being: a reply", &body) && body && strcmp(body, "a reply") == 0,
              "canonical tag: own turn, body past the 7-byte tag");
        check(pchie_glimmer_entry_is_own("pet: a reply", &body) && body && strcmp(body, "a reply") == 0,
              "historical tag: own turn, body past the 5-byte tag");
        check(pchie_glimmer_entry_is_own("being: ", &body) && body && body[0] == '\0',
              "canonical tag with an empty body is still an own turn");
        check(pchie_glimmer_entry_is_own("pet: ", &body) && body && body[0] == '\0',
              "historical tag with an empty body is still an own turn");
        body = "untouched";
        check(!pchie_glimmer_entry_is_own("user: hello", &body) && !strcmp(body, "untouched"),
              "a user line is not an own turn and body is untouched");
        check(!pchie_glimmer_entry_is_own("being:hello", NULL), "canonical tag without the space is not the tag");
        check(!pchie_glimmer_entry_is_own("pet:hello", NULL), "historical tag without the space is not the tag");
        check(!pchie_glimmer_entry_is_own("beinghello", NULL), "the truncated form is not an own turn");
        check(!pchie_glimmer_entry_is_own("beings: hello", NULL), "a near-miss prefix is not an own turn");
        check(!pchie_glimmer_entry_is_own("", NULL) && !pchie_glimmer_entry_is_own(NULL, NULL),
              "empty and NULL entries are not own turns");
    }

    /* ---- a live turn writes the canonical tag, byte for byte ---- */
    check(write_pack("speaker-tag-u8.nq2", 8), "synthetic U8 pack written");
    {
        static pchie_pet_session a;
        pchie_metacognate meta = {&meta_ops, NULL};
        check(pchie_pet_session_open(&a, make_stub("left"), make_stub("right"), meta, 8, &err), "session opens");
        check(pchie_pet_session_seat(&a, "speaker-tag-u8.nq2", NULL, NULL, &err), "the U8 pack seats");
        check(pchie_pet_session_load_self(&a, NULL, NULL, &err), "the self comes home (no folder)");
        pchie_buf reply;
        pchie_buf_init(&reply);
        check(pchie_pet_session_turn(&a, PCHIE_IV_LEFT, "hello being", &reply, &err), "the turn runs");
        const char *rtext = pchie_buf_cstr(&reply);
        check(rtext && strncmp(rtext, "stub-left heard pillar 2 (sample ", 33) == 0, "the reply is the stub's reading");

        char want[512];
        snprintf(want, sizeof want, "being: %s", rtext ? rtext : "");
        pchie_buf sample;
        pchie_buf_init(&sample);
        check(pchie_pillars_sample(a.pp, PCHIE_PILLAR_MEMORY, (size_t)-1, &sample, &err), "MEMORY samples");
        const char *vals[8];
        uint32_t vlens[8];
        const size_t nv = sample_values((const uint8_t *)sample.data, sample.len, vals, vlens, 8);
        check(nv == 2, "two MEMORY entries after one turn");
        check(nv >= 1 && vlens[0] == strlen("user: hello being") && memcmp(vals[0], "user: hello being", vlens[0]) == 0,
              "the user line keeps its user: tag");
        check(nv >= 2 && vlens[1] == strlen(want) && memcmp(vals[1], want, vlens[1]) == 0,
              "the own-turn entry is exactly \"being: \" + the reply, byte for byte");
        bool old_or_truncated = false;
        for (size_t i = 0; i < nv; ++i) {
            if (vlens[i] >= 5 && memcmp(vals[i], "pet: ", 5) == 0) old_or_truncated = true;
            if (vlens[i] >= 5 && memcmp(vals[i], "being", 5) == 0 &&
                !(vlens[i] >= 7 && memcmp(vals[i], "being: ", 7) == 0))
                old_or_truncated = true;
        }
        check(!old_or_truncated, "no new entry carries the historical tag or a truncated one");
        pchie_buf_free(&sample);

        /* The same bytes in the sealed record: the last 0x72 MEMORY record of the log. */
        bool sealed_ok = false, sealed_seen = false;
        for (size_t i = 0; i < a.log.n; ++i) {
            const pchie_pet_rec *r = &a.log.v[i];
            if (r->kind != PCHIE_REC_CUSTOM || r->len < 2 || r->payload[0] != 0x72 || r->payload[1] != PCHIE_PILLAR_MEMORY)
                continue;
            const uint8_t *p = r->payload + 2;
            const uint8_t *end = r->payload + r->len;
            if (p + 4 > end) continue;
            const uint32_t kl = rd_u32be(p);
            p += 4 + kl;
            if (p + 4 > end) continue;
            const uint32_t vl = rd_u32be(p);
            p += 4;
            if (p + vl > end) continue;
            sealed_seen = true;
            sealed_ok = vl == strlen(want) && memcmp(p, want, vl) == 0;
        }
        check(sealed_seen && sealed_ok, "the sealed 0x72 record carries exactly the canonical-tagged entry");

        check(pchie_pet_session_write_journal(&a, "speaker-tag-journal.jsonl", &err), "the new journal is written");
        uint8_t rh[32];
        size_t rn = 0;
        check(pchie_pet_journal_verify_file("speaker-tag-journal.jsonl", rh, &rn, &err) && rn == a.log.n,
              "the new journal verifies with the tree's own verifier");
        pchie_pet_session_close(&a);
        pchie_buf_free(&reply);
    }

    /* ---- the historical journal: sealed before the ratification, still whole ---- */
    {
        const char *path = "tests/fixtures/historical-speaker-tag-journal.jsonl";
        FILE *probe = fopen(path, "rb");
        if (!probe) {
            path = "../tests/fixtures/historical-speaker-tag-journal.jsonl";
            probe = fopen(path, "rb");
        }
        check(probe != NULL, "the historical journal fixture is present");
        if (probe) fclose(probe);
        uint8_t head[32];
        size_t records = 0;
        pchie_err_clear(&err);
        check(pchie_pet_journal_verify_file(path, head, &records, &err) && records == HISTORICAL_RECORDS,
              "the pre-ratification journal still verifies, all 101 records");
        char hx[65];
        pchie_pet_hex(head, 32, hx);
        check(strcmp(hx, HISTORICAL_HEAD) == 0, "and replays to the very head the old code sealed");

        /* Its own-turn entries carry the historical tag and still classify as own. */
        FILE *f = fopen(path, "rb");
        static char line[1 << 16];
        size_t own = 0, user = 0;
        bool bodies_ok = true;
        while (f && fgets(line, sizeof line, f)) {
            const char *ph = strstr(line, "\"payload_hex\":\"");
            if (!ph) continue;
            ph += strlen("\"payload_hex\":\"");
            static uint8_t payload[8192];
            size_t n = 0;
            while (ph[0] && ph[1] && hexval(ph[0]) >= 0 && hexval(ph[1]) >= 0 && n < sizeof payload) {
                payload[n++] = (uint8_t)(hexval(ph[0]) * 16 + hexval(ph[1]));
                ph += 2;
            }
            if (n < 2 || payload[0] != 0x72 || payload[1] != PCHIE_PILLAR_MEMORY) continue;
            const uint8_t *p = payload + 2;
            const uint8_t *end = payload + n;
            if (p + 4 > end) continue;
            const uint32_t kl = rd_u32be(p);
            p += 4 + kl;
            if (p + 4 > end) continue;
            const uint32_t vl = rd_u32be(p);
            p += 4;
            if (p + vl > end || vl >= 1024) continue;
            char value[1024];
            memcpy(value, p, vl);
            value[vl] = '\0';
            const char *body = NULL;
            if (pchie_glimmer_entry_is_own(value, &body)) {
                ++own;
                if (!body || strncmp(value, "pet: ", 5) != 0 || body != value + 5) bodies_ok = false;
            } else if (strncmp(value, "user: ", 6) == 0) {
                ++user;
            }
        }
        if (f) fclose(f);
        check(own >= 2 && bodies_ok, "the historical entries classify as own turns under their pet: tag");
        check(user >= 2, "the historical user lines are there and are not own turns");
    }

    if (g_fail) printf("last error: %s\n", err.msg);
    printf("[SPEAKER-TAG] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
