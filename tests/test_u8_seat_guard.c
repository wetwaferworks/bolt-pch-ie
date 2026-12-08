/* U8-only seat tests (JD's ruling, Dec 6, 2026: the Tensor Pets pet runs on Glimmer U8 packs
 * only, in both hemispheres and the metacognate seat, never U4: a U4 pack lets one pack
 * dominate the weights from the first load).
 *
 * Tiny synthetic .nq2 packs are written at U4, U6 and U8 (NTSE's uniform container, one
 * tensor). Two layers are checked:
 *   1. the harness seat policy (pchie_metacognate_system_require_pack_bits(sys, 8)): a U4 or
 *      U6 pack is refused by the left seat, the right seat, the metacognate seat and a directed
 *      switch, with a plain message, and nothing is journaled or seated; a U8 pack is taken;
 *   2. the Glimmer adapter on its own, with no policy set: its load_pack refuses U4 and U6 and
 *      binds only U8.
 * The adapter is never asked to run its engine here. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/glimmer_process.h"
#include "pchie_c/metacognate.h"
#include "nq2_test_pack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[U8-SEAT] %-78s %s\n", what, ok ? "PASS" : "FAIL");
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

/* One tensor, one group of 128 weights: codes are bits*16 bytes, scales 2 bytes. */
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
    w32(p + 8, 1u << bits); /* version, block, entries */
    p += 12;
    w64(p, 128); /* total weights */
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
    if (!f) {
        free(img);
        return false;
    }
    const bool ok = fwrite(img, 1, (size_t)total, f) == (size_t)total && fclose(f) == 0;
    free(img);
    return ok;
}

static bool meta_compose(void *self, const char *query, const pchie_rec_reading *l, const pchie_rec_reading *r,
                         pchie_buf *answer, pchie_err *err) {
    (void)self, (void)query, (void)r, (void)err;
    return pchie_buf_append(answer, l->text.data, l->text.len);
}
static const char *meta_name(const void *self) {
    (void)self;
    return "test-metacognate";
}
static const pchie_metacognate_ops meta_ops = {meta_compose, meta_name, NULL};

static bool has(const pchie_err *e, const char *needle) { return strstr(e->msg, needle) != NULL; }

int main(void) {
    const char *p4 = "u8seat-u4.nq2", *p6 = "u8seat-u6.nq2", *p8 = "u8seat-u8.nq2";
    check(write_pack(p4, 4) && write_pack(p6, 6) && write_pack(p8, 8), "synthetic U4, U6 and U8 packs written");

    static pchie_glimmer_process left, right;
    pchie_err err;
    pchie_err_clear(&err);
    check(pchie_glimmer_process_init(&left, "no-engine", "no-ckpt", "persona", "left", 1, 4, 4, &err) &&
              pchie_glimmer_process_init(&right, "no-engine", "no-ckpt", "persona", "right", 1, 4, 4, &err),
          "adapters set up (the engine is never run)");
    pchie_metacognate meta = {&meta_ops, NULL};
    static pchie_metacognate_system sys;
    check(pchie_metacognate_system_init(&sys, pchie_glimmer_process_interpreter(&left),
                                        pchie_glimmer_process_interpreter(&right), meta, &err),
          "harness set up");

    /* ---- layer 1: the harness seat policy ---- */
    check(!pchie_metacognate_system_require_pack_bits(&sys, 5, &err), "policy: an odd width (5) is not a valid rule");
    check(pchie_metacognate_system_require_pack_bits(&sys, 8, &err), "policy: U8 only is set");
    /* the guard function itself: nonzero codes, plain messages */
    pchie_err_clear(&err);
    check(pchie_metacognate_system_check_seat_pack(&sys, PCHIE_SEAT_LEFT, p8, &err) == PCHIE_SEAT_OK, "guard: a U8 pack is allowed (0)");
    check(pchie_metacognate_system_check_seat_pack(&sys, PCHIE_SEAT_RIGHT, p4, &err) == PCHIE_SEAT_ERR_WIDTH, "guard: a U4 pack returns PCHIE_SEAT_ERR_WIDTH");
    check(pchie_metacognate_system_check_seat_pack(&sys, PCHIE_SEAT_METACOGNATE, "no-such-pack.nq2", &err) == PCHIE_SEAT_ERR_UNREADABLE,
          "guard: an unreadable file returns PCHIE_SEAT_ERR_UNREADABLE");
    check(pchie_metacognate_system_check_seat_pack(&sys, 7, p8, &err) == PCHIE_SEAT_ERR_BAD_SEAT, "guard: a bad seat returns PCHIE_SEAT_ERR_BAD_SEAT");
    check(pchie_metacognate_system_journal_length(&sys) == 2, "guard: the two refusals above are the only records");
    const size_t j0 = pchie_metacognate_system_journal_length(&sys);
    const int sides[2] = {PCHIE_IV_LEFT, PCHIE_IV_RIGHT};
    const char *names[2] = {"left hemisphere", "right hemisphere"};
    for (int k = 0; k < 2; ++k) {
        pchie_err_clear(&err);
        check(!pchie_metacognate_system_load_hemisphere_pack(&sys, sides[k], p4, &err) && has(&err, "takes U8 packs only") &&
                  has(&err, names[k]) && has(&err, "is a U4 pack"),
              k == 0 ? "left seat refuses a U4 pack with a clear message" : "right seat refuses a U4 pack with a clear message");
        pchie_err_clear(&err);
        check(!pchie_metacognate_system_load_hemisphere_pack(&sys, sides[k], p6, &err) && has(&err, "is a U6 pack"),
              k == 0 ? "left seat refuses a U6 pack" : "right seat refuses a U6 pack");
        check(!pchie_metacognate_system_hemisphere_pack(&sys, sides[k])->loaded, "a refused pack leaves the seat empty");
    }
    pchie_err_clear(&err);
    check(!pchie_metacognate_system_load_metacognate_pack(&sys, p4, &err) && has(&err, "metacognate seat takes U8 packs only") &&
              has(&err, "is a U4 pack"),
          "metacognate seat refuses a U4 pack with a clear message");
    check(!pchie_metacognate_system_load_metacognate_pack(&sys, p6, &err), "metacognate seat refuses a U6 pack");
    check(!pchie_metacognate_system_metacognate_pack(&sys)->loaded, "a refused pack leaves the metacognate seat empty");
    pchie_err_clear(&err);
    check(!pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_LEFT, p4, &err) && has(&err, "takes U8 packs only"),
          "a directed switch to a U4 pack is refused");
    check(left.pack[0] == '\0' && right.pack[0] == '\0', "no adapter was bound to a refused pack");
    /* refusals so far: left U4, U6; right U4, U6; metacognate U4, U6; one directed switch = 7, each sealed */
    check(pchie_metacognate_system_journal_length(&sys) == j0 + 7, "every refusal is journaled as exactly one record, and nothing else");

    check(pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_LEFT, p8, &err) &&
              pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_RIGHT, p8, &err),
          "both hemispheres take the U8 pack");
    check(pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT)->bits == 8 &&
              pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_RIGHT)->bits == 8,
          "both hemisphere seats record U8");
    check(pchie_metacognate_system_load_metacognate_pack(&sys, p8, &err) &&
              pchie_metacognate_system_metacognate_pack(&sys)->bits == 8,
          "the metacognate seat takes the U8 pack and records U8");
    {
        FILE *pf = fopen(p8, "rb");
        long long fsz = -1;
        if (pf) {
            fseek(pf, 0, SEEK_END);
            fsz = ftell(pf);
            fclose(pf);
        }
        const pchie_metacognate_pack_identity *hl = pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT);
        check(fsz > 0 && (long long)hl->file_bytes == fsz && (long long)pchie_metacognate_system_metacognate_pack(&sys)->file_bytes == fsz,
              "seats record the true size of the file on disk");
        check(hl->file_bytes > hl->total_bytes && hl->total_bytes == 128 * 8 / 8 + 2,
              "file size is larger than the streamed tensor bytes (header and padding are not streamed)");
    }
    check(pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_LEFT, p8, &err) &&
              pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_RIGHT, p8, &err) &&
              strcmp(left.pack, p8) == 0 && strcmp(right.pack, p8) == 0,
          "both adapters bind the U8 pack when directed");
    /* A failed directed load leaves the adapter and the harness on the pack they had
     * (code review C2, Dec 7, 2026). With the width rule lifted, the harness verifies a U4
     * pack and directs it, the Glimmer adapter refuses it, and nothing moves. */
    {
        const char *p8b = "u8seat-u8-second.nq2";
        check(nq2_test_pack_write(p8b, 8, 1, NULL), "a second U8 pack with different content is written");
        snprintf(left.mirror, sizeof left.mirror, "%s", "mirror-of-the-first-pack.nq2");
        const pchie_metacognate_pack_identity before = *pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT);
        pchie_err_clear(&err);
        check(pchie_metacognate_system_require_pack_bits(&sys, 0, &err) &&
                  !pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_LEFT, p4, &err) && has(&err, "U8 packs only"),
              "a directed switch the adapter refuses fails with the adapter's message");
        check(strcmp(left.pack, p8) == 0 && strcmp(left.mirror, "mirror-of-the-first-pack.nq2") == 0,
              "after the refusal the adapter still holds the U8 pack (and its mirror)");
        check(memcmp(&before, pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT), sizeof before) == 0,
              "after the refusal the harness still records the U8 pack for the left side");
        check(pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_LEFT, p8b, &err) && strcmp(left.pack, p8b) == 0,
              "a switch to a different U8 pack binds it");
        check(left.mirror[0] == '\0', "the old pack's mirror is dropped when the pack changes");
        check(pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT)->generation != before.generation,
              "the harness records the new pack's identity after the switch");
        check(pchie_metacognate_system_require_pack_bits(&sys, 8, &err), "the U8 rule is set again");
        remove(p8b);
    }
    check(pchie_metacognate_system_require_pack_bits(&sys, 0, &err) &&
              pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_LEFT, p4, &err),
          "with the policy lifted the harness itself still takes any width (other tests rely on it)");

    /* ---- layer 2: the adapter alone refuses U4 and U6 whatever the harness policy says ---- */
    static pchie_glimmer_process solo;
    check(pchie_glimmer_process_init(&solo, "no-engine", "no-ckpt", "persona", "solo", 1, 4, 4, &err), "a lone adapter set up");
    const pchie_rec_interpreter si = pchie_glimmer_process_interpreter(&solo);
    pchie_err_clear(&err);
    check(!si.ops->load_pack(si.self, p4, &err) && has(&err, "U4 pack") && has(&err, "U8 packs only"),
          "adapter alone: load_pack refuses a U4 pack with a clear message");
    check(!si.ops->load_pack(si.self, p6, &err) && has(&err, "U6 pack"), "adapter alone: load_pack refuses a U6 pack");
    check(solo.pack[0] == '\0' && solo.resets == 0, "adapter alone: nothing bound, no reset counted after refusals");
    check(si.ops->load_pack(si.self, p8, &err) && strcmp(solo.pack, p8) == 0 && solo.resets == 1,
          "adapter alone: a U8 pack binds and counts one reset");

    pchie_metacognate_system_destroy(&sys);
    pchie_glimmer_process_free(&solo);
    remove(p4);
    remove(p6);
    remove(p8);
    printf("[U8-SEAT] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}