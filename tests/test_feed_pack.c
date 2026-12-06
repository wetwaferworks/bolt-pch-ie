/* Pack feed + metacognate slot loading tests (JD's NanoTensor feed and the breed-cycle
 * entry point, Dec 5 2026). A small synthetic .nq2 pack is written byte by byte in
 * NTSE's uniform container format (v3, block 128, flag 8, U4), with its generation
 * chain folded by NTSE's own FNV scheme; the harness must stream it, verify it, feed
 * it, and load it into the METACOGNATE slot through the same interface. A pack with a
 * single flipped byte must be refused by both paths. The real Glimmer pack stream is
 * covered by test_nq2_stream.c. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/metacognate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[FEED-PACK] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

/* NTSE's FNV-1a (u_pack.h), digit-exact. */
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
#define TFNV0 1469598103934665603ull

/* ---- a two-tensor synthetic pack ---- */
typedef struct {
    const char *name;
    uint32_t rows, cols;
    uint8_t codes[128];
    uint8_t scales[8];
    uint64_t coff, soff;
} tdesc;
static tdesc T[2] = {
    {"a.weight", 2, 128, {0}, {0}, 0, 0},
    {"b.weight", 1, 256, {0}, {0}, 0, 0},
};
static uint64_t t_cbytes(const tdesc *t) { return (uint64_t)t->rows * ((t->cols + 127) / 128) * 64; }
static uint64_t t_sbytes(const tdesc *t) { return (uint64_t)t->rows * ((t->cols + 127) / 128) * 2; }
static uint64_t al256(uint64_t x) { return (x + 255) / 256 * 256; }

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

static uint64_t pack_generation(void) {
    uint64_t gen = TFNV0;
    gen = fnv1a(gen, "NQ2U", 4);
    gen = fnv_u32le(gen, 4); /* bits */
    gen = fnv_u32le(gen, 2); /* tensor count */
    for (int i = 0; i < 2; ++i) {
        gen = fnv1a(gen, T[i].name, strlen(T[i].name));
        gen = fnv_u32le(gen, T[i].rows);
        gen = fnv_u32le(gen, T[i].cols);
    }
    for (int i = 0; i < 2; ++i) {
        gen = fnv1a(gen, T[i].codes, (size_t)t_cbytes(&T[i]));
        gen = fnv1a(gen, T[i].scales, (size_t)t_sbytes(&T[i]));
    }
    return gen;
}

/* Serialize the pack; corrupt != 0 flips one codes byte after the generation is folded
 * over the true bytes, so the stored identity no longer matches the content. */
static bool write_pack(const char *path, int corrupt, uint64_t *gen_out) {
    for (int i = 0; i < 2; ++i) {
        for (uint64_t k = 0; k < t_cbytes(&T[i]); ++k) T[i].codes[k] = (uint8_t)(k * 7 + 3 + i * 41);
        for (uint64_t k = 0; k < t_sbytes(&T[i]); ++k) T[i].scales[k] = (uint8_t)(0x30 + k + i);
    }
    const uint64_t gen = pack_generation();
    *gen_out = gen;
    uint64_t hdr = 4 + 12 + 16 + 4 + 8 * 2 + 8 + 4 + 24 + 8;
    for (int i = 0; i < 2; ++i) hdr += 2 + strlen(T[i].name) + 12 + 32;
    const uint64_t body = al256(hdr);
    uint64_t pos = body;
    for (int i = 0; i < 2; ++i) {
        T[i].coff = pos;
        pos = al256(pos + t_cbytes(&T[i]));
        T[i].soff = pos;
        pos = al256(pos + t_sbytes(&T[i]));
    }
    const uint64_t total = pos;
    /* corrupt == 2: point tensor 0's scales into the header's zero padding (offset 220,
     * body is 256). The pack stays fully self-consistent (the generation chain folds the
     * arrays, not the positions), so only the reader's range validation can refuse it. */
    if (corrupt == 2) T[0].soff = 220;
    uint8_t *img = calloc(1, (size_t)total);
    if (!img) return false;
    uint8_t *p = img;
    memcpy(p, "NQ2\0", 4);
    p += 4;
    w32(p, 3);
    w32(p + 4, 128);
    w32(p + 8, 16); /* version, block, entries = 1<<4 */
    p += 12;
    w64(p, 512); /* total weights: 2*128 + 1*256 */
    w64(p + 8, 4); /* total groups */
    p += 16;
    w32(p, 2);
    p += 4;
    for (int i = 0; i < 2; ++i) {
        w64(p, (uint64_t)T[i].rows * ((T[i].cols + 127) / 128));
        p += 8;
    }
    w64(p, gen);
    p += 8;
    w32(p, 8); /* flags: uniform */
    p += 4;
    w32(p, 4);
    w32(p + 4, 15);
    w32(p + 8, 8);
    w32(p + 12, 1);
    w32(p + 16, 256);
    w32(p + 20, 0); /* bits, qmax, off, sfmt, align, reserved */
    p += 24;
    w64(p, body);
    p += 8;
    for (int i = 0; i < 2; ++i) {
        const uint16_t L = (uint16_t)strlen(T[i].name);
        p[0] = (uint8_t)L;
        p[1] = (uint8_t)(L >> 8);
        p += 2;
        memcpy(p, T[i].name, L);
        p += L;
        w32(p, T[i].rows);
        w32(p + 4, T[i].cols);
        w32(p + 8, (T[i].cols + 127) / 128);
        p += 12;
        w64(p, T[i].coff);
        w64(p + 8, t_cbytes(&T[i]));
        w64(p + 16, T[i].soff);
        w64(p + 24, t_sbytes(&T[i]));
        p += 32;
    }
    for (int i = 0; i < 2; ++i) {
        memcpy(img + T[i].coff, T[i].codes, (size_t)t_cbytes(&T[i]));
        memcpy(img + T[i].soff, T[i].scales, (size_t)t_sbytes(&T[i]));
    }
    if (corrupt == 1) img[T[0].coff] ^= 0xFF; /* content no longer matches the identity */
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(img);
        return false;
    }
    const bool ok = fwrite(img, 1, (size_t)total, f) == (size_t)total && fclose(f) == 0;
    free(img);
    return ok;
}

/* ---- a second, UNLIKE synthetic pack: U6, different tensor names and dims ----
 * Stands in for the other architecture's pack (the Nemotron side of the seating):
 * nothing about it matches pack A except the container format itself. */
typedef struct {
    const char *name;
    uint32_t rows, cols;
    uint8_t codes[384];
    uint8_t scales[16];
    uint64_t coff, soff;
} tdesc_b;
static tdesc_b TB[2] = {
    {"n.core.weight", 1, 128, {0}, {0}, 0, 0},
    {"n.gate.weight", 3, 128, {0}, {0}, 0, 0},
};
static uint64_t tb_cbytes(const tdesc_b *t) { return (uint64_t)t->rows * ((t->cols + 127) / 128) * 96; } /* U6: 96/group */
static uint64_t tb_sbytes(const tdesc_b *t) { return (uint64_t)t->rows * ((t->cols + 127) / 128) * 2; }

static uint64_t pack_b_generation(void) {
    uint64_t gen = TFNV0;
    gen = fnv1a(gen, "NQ2U", 4);
    gen = fnv_u32le(gen, 6); /* bits */
    gen = fnv_u32le(gen, 2); /* tensor count */
    for (int i = 0; i < 2; ++i) {
        gen = fnv1a(gen, TB[i].name, strlen(TB[i].name));
        gen = fnv_u32le(gen, TB[i].rows);
        gen = fnv_u32le(gen, TB[i].cols);
    }
    for (int i = 0; i < 2; ++i) {
        gen = fnv1a(gen, TB[i].codes, (size_t)tb_cbytes(&TB[i]));
        gen = fnv1a(gen, TB[i].scales, (size_t)tb_sbytes(&TB[i]));
    }
    return gen;
}

static bool write_pack_b(const char *path, int corrupt, uint64_t *gen_out) {
    for (int i = 0; i < 2; ++i) {
        for (uint64_t k = 0; k < tb_cbytes(&TB[i]); ++k) TB[i].codes[k] = (uint8_t)(k * 11 + 5 + i * 97);
        for (uint64_t k = 0; k < tb_sbytes(&TB[i]); ++k) TB[i].scales[k] = (uint8_t)(0x40 + k + i * 3);
    }
    const uint64_t gen = pack_b_generation();
    *gen_out = gen;
    uint64_t hdr = 4 + 12 + 16 + 4 + 8 * 2 + 8 + 4 + 24 + 8;
    for (int i = 0; i < 2; ++i) hdr += 2 + strlen(TB[i].name) + 12 + 32;
    const uint64_t body = al256(hdr);
    uint64_t pos = body;
    for (int i = 0; i < 2; ++i) {
        TB[i].coff = pos;
        pos = al256(pos + tb_cbytes(&TB[i]));
        TB[i].soff = pos;
        pos = al256(pos + tb_sbytes(&TB[i]));
    }
    const uint64_t total = pos;
    uint8_t *img = calloc(1, (size_t)total);
    if (!img) return false;
    uint8_t *p = img;
    memcpy(p, "NQ2\0", 4);
    p += 4;
    w32(p, 3);
    w32(p + 4, 128);
    w32(p + 8, 64); /* version, block, entries = 1<<6 */
    p += 12;
    w64(p, 512); /* total weights: 1*128 + 3*128 */
    w64(p + 8, 4); /* total groups */
    p += 16;
    w32(p, 2);
    p += 4;
    for (int i = 0; i < 2; ++i) {
        w64(p, (uint64_t)TB[i].rows * ((TB[i].cols + 127) / 128));
        p += 8;
    }
    w64(p, gen);
    p += 8;
    w32(p, 8); /* flags: uniform */
    p += 4;
    w32(p, 6);
    w32(p + 4, 63);
    w32(p + 8, 32);
    w32(p + 12, 1);
    w32(p + 16, 256);
    w32(p + 20, 0); /* bits, qmax, off, sfmt, align, reserved */
    p += 24;
    w64(p, body);
    p += 8;
    for (int i = 0; i < 2; ++i) {
        const uint16_t L = (uint16_t)strlen(TB[i].name);
        p[0] = (uint8_t)L;
        p[1] = (uint8_t)(L >> 8);
        p += 2;
        memcpy(p, TB[i].name, L);
        p += L;
        w32(p, TB[i].rows);
        w32(p + 4, TB[i].cols);
        w32(p + 8, (TB[i].cols + 127) / 128);
        p += 12;
        w64(p, TB[i].coff);
        w64(p + 8, tb_cbytes(&TB[i]));
        w64(p + 16, TB[i].soff);
        w64(p + 24, tb_sbytes(&TB[i]));
        p += 32;
    }
    for (int i = 0; i < 2; ++i) {
        memcpy(img + TB[i].coff, TB[i].codes, (size_t)tb_cbytes(&TB[i]));
        memcpy(img + TB[i].soff, TB[i].scales, (size_t)tb_sbytes(&TB[i]));
    }
    if (corrupt == 1) img[TB[0].coff] ^= 0xFF;
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(img);
        return false;
    }
    const bool ok = fwrite(img, 1, (size_t)total, f) == (size_t)total && fclose(f) == 0;
    free(img);
    return ok;
}

/* ---- minimal stub models (this test is about the feed, not the loop) ---- */
static bool m_swap(void *self, pchie_err *err) {
    (void)self;
    (void)err;
    return true;
}
static bool m_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    (void)self;
    (void)err;
    return pchie_rec_reading_from_feed(out, feed, "stub");
}
static const char *m_name(const void *self) {
    (void)self;
    return "stub";
}
static const pchie_rec_interp_ops m_iops = {m_swap, m_interpret, NULL, m_name, NULL, NULL};
static bool m_compose(void *self, const char *q, const pchie_rec_reading *l, const pchie_rec_reading *r,
                      pchie_buf *a, pchie_err *err) {
    (void)self;
    (void)l;
    (void)r;
    (void)err;
    return pchie_buf_printf(a, "A=%s", q);
}
static const pchie_metacognate_ops m_rops = {m_compose, m_name, NULL};

int main(void) {
    char dir[] = "/tmp/pchie-feedpack-XXXXXX";
    check(mkdtemp(dir) != NULL, "temp dir created");
    char good[1200], bad[1200], ovl[1200];
    snprintf(good, sizeof good, "%s/child-u4.nq2", dir);
    snprintf(bad, sizeof bad, "%s/corrupt-u4.nq2", dir);
    snprintf(ovl, sizeof ovl, "%s/overlap-u4.nq2", dir);
    uint64_t gen = 0;
    check(write_pack(good, 0, &gen), "synthetic child pack written");
    check(write_pack(bad, 1, &gen), "corrupted variant written");
    check(write_pack(ovl, 2, &gen), "header-pointing variant written");

    pchie_err err;
    pchie_metacognate_system sys;
    pchie_rec_interpreter li = {&m_iops, NULL}, ri = {&m_iops, NULL};
    pchie_metacognate rec = {&m_rops, NULL};
    check(pchie_metacognate_system_init(&sys, li, ri, rec, &err), "system builds");
    check(!pchie_metacognate_system_metacognate_pack(&sys)->loaded, "metacognate slot starts unpopulated");

    const size_t j0 = pchie_metacognate_system_journal_length(&sys);
    check(pchie_metacognate_system_feed_pack(&sys, good, &err), "feed: the pack streams in through the feed interface");
    check(pchie_metacognate_system_journal_length(&sys) == j0 + 1, "feed: the pack feed is journaled (one record)");
    check(!pchie_metacognate_system_metacognate_pack(&sys)->loaded, "feed: a plain feed does not populate the slot");

    /* The breed-cycle entry point: the child pack takes the metacognate seat. */
    check(pchie_metacognate_system_load_metacognate_pack(&sys, good, &err),
          "breed path: child pack loads into the metacognate slot");
    const pchie_metacognate_pack_identity *id = pchie_metacognate_system_metacognate_pack(&sys);
    check(id->loaded && id->generation == gen && id->tensors == 2 && id->bits == 4 &&
              id->total_bytes == t_cbytes(&T[0]) + t_sbytes(&T[0]) + t_cbytes(&T[1]) + t_sbytes(&T[1]),
          "breed path: the slot carries the child pack's verified identity");
    check(pchie_metacognate_system_journal_length(&sys) == j0 + 2, "breed path: the load is journaled like any feed");

    /* An unverified pack is refused by both paths and changes nothing. */
    check(!pchie_metacognate_system_feed_pack(&sys, bad, &err), "refusal: corrupted pack is not fed");
    check(!pchie_metacognate_system_load_metacognate_pack(&sys, bad, &err), "refusal: corrupted pack does not take the seat");
    check(pchie_metacognate_system_metacognate_pack(&sys)->generation == gen &&
              pchie_metacognate_system_journal_length(&sys) == j0 + 2,
          "refusal: slot identity and journal untouched by the refused load");

    /* The birthmark (Dec 5, 2026): the seated child's lineage hash is sealed into the
     * journal as its own event; a malformed hash is refused and leaves no trace. The
     * hash below is a real one, issued by nq2_birthmark for the bench partial breed. */
    {
        const char *lh = "1e103c848eaa0e8f694cf952b9eafb0ad38a0d394e4654ba3aa10fd3e3a46b3c";
        const size_t jb = pchie_metacognate_system_journal_length(&sys);
        check(pchie_metacognate_system_seal_birthmark(&sys, lh), "birthmark: a 64-hex lineage hash seals");
        check(pchie_metacognate_system_journal_length(&sys) == jb + 1, "birthmark: the seal adds exactly one journal entry");
        check(!pchie_metacognate_system_seal_birthmark(&sys, "not-a-hash"), "birthmark: a short non-hex mark is refused");
        check(!pchie_metacognate_system_seal_birthmark(&sys, "1e103c848eaa0e8f694cf952b9eafb0ad38a0d394e4654ba3aa10fd3e3a46b3"),
              "birthmark: a 63-char mark is refused");
        check(!pchie_metacognate_system_seal_birthmark(&sys, NULL), "birthmark: a NULL mark is refused");
        check(pchie_metacognate_system_journal_length(&sys) == jb + 1, "birthmark: refused marks leave the journal unchanged");
    }

    /* Review regression (Dec 5, 2026): a directory that points a tensor's bytes back
     * into the header is refused at open by range validation, even though the pack is
     * otherwise self-consistent. */
    {
        pchie_nq2_pack *pk = NULL;
        check(!pchie_nq2_open(ovl, &pk, &err), "refusal: tensor ranges inside the header are refused at open");
        check(!pchie_metacognate_system_feed_pack(&sys, ovl, &err), "refusal: the header-pointing pack is not fed");
    }

    /* Two UNLIKE packs, one per hemisphere (Dec 6, 2026): the U4 child pack in the
     * left seat, a U6 pack of different names and dims in the right. Each slot records
     * its own pack's verified identity, the journal seals one side-tagged record per
     * load, and the metacognate slot is not involved. */
    char goodB[1200], badB[1200];
    snprintf(goodB, sizeof goodB, "%s/nemotron-u6.nq2", dir);
    snprintf(badB, sizeof badB, "%s/nemotron-corrupt-u6.nq2", dir);
    uint64_t genB = 0;
    check(write_pack_b(goodB, 0, &genB), "unlike packs: synthetic U6 pack written (different bits, dims, names)");
    check(write_pack_b(badB, 1, &genB), "unlike packs: corrupted U6 variant written");
    check(genB != gen, "unlike packs: the two packs carry different generations");

    const size_t j2 = pchie_metacognate_system_journal_length(&sys);
    check(!pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT)->loaded &&
              !pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_RIGHT)->loaded,
          "hemisphere packs: both slots start unpopulated");
    check(pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_LEFT, good, &err),
          "hemisphere packs: U4 pack loads into the LEFT hemisphere");
    check(pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_RIGHT, goodB, &err),
          "hemisphere packs: U6 pack loads into the RIGHT hemisphere");
    const pchie_metacognate_pack_identity *hl = pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT);
    const pchie_metacognate_pack_identity *hr = pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_RIGHT);
    check(hl->loaded && hl->generation == gen && hl->bits == 4 && hl->tensors == 2 &&
              hl->total_bytes == t_cbytes(&T[0]) + t_sbytes(&T[0]) + t_cbytes(&T[1]) + t_sbytes(&T[1]),
          "hemisphere packs: the left slot carries the U4 pack's verified identity");
    check(hr->loaded && hr->generation == genB && hr->bits == 6 && hr->tensors == 2 &&
              hr->total_bytes == tb_cbytes(&TB[0]) + tb_sbytes(&TB[0]) + tb_cbytes(&TB[1]) + tb_sbytes(&TB[1]),
          "hemisphere packs: the right slot carries the U6 pack's verified identity");
    check(pchie_metacognate_system_journal_length(&sys) == j2 + 2,
          "hemisphere packs: each load seals exactly one side-tagged record");
    check(pchie_metacognate_system_metacognate_pack(&sys)->generation == gen,
          "hemisphere packs: the metacognate slot is untouched by hemisphere loads");
    check(pchie_metacognate_system_hemisphere_pack(&sys, 2) == NULL &&
              !pchie_metacognate_system_load_hemisphere_pack(&sys, 2, good, &err),
          "hemisphere packs: a bad side is refused");
    check(!pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_LEFT, badB, &err),
          "refusal: a corrupted pack does not take a hemisphere seat");
    check(pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT)->generation == gen &&
              pchie_metacognate_system_journal_length(&sys) == j2 + 2,
          "refusal: the refused hemisphere load leaves identity and journal untouched");

    /* A consultation runs with the unlike packs seated: the query loop only ever
     * sees readings, so the packs' different bits, dims, and tensor names cannot
     * cross into it. */
    {
        pchie_iv_params prm;
        pchie_iv_params_defaults(&prm, 24, 18);
        pchie_iv_stream ls, rs;
        pchie_iv_stream_init(&ls, PCHIE_IV_LEFT);
        pchie_iv_stream_init(&rs, PCHIE_IV_RIGHT);
        check(pchie_iv_generate(&prm, &ls, &rs, &err), "unlike packs: vision streams generated");
        check(pchie_metacognate_system_feed_vision(&sys, &ls, &rs, &err), "unlike packs: vision fed");
        pchie_buf ans;
        pchie_buf_init(&ans);
        check(pchie_metacognate_system_answer(&sys, "both seats filled?", &ans, &err) &&
                  strcmp(pchie_buf_cstr(&ans), "A=both seats filled?") == 0,
              "unlike packs: a consultation runs with a U4 pack left and a U6 pack right");
        pchie_buf_free(&ans);
        pchie_iv_stream_free(&ls);
        pchie_iv_stream_free(&rs);
    }

    pchie_metacognate_system_destroy(&sys);
    remove(good);
    remove(bad);
    remove(ovl);
    remove(goodB);
    remove(badB);
    printf("[FEED-PACK] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
