/* nq2_test_pack.h - a tiny synthetic .nq2 pack for tests (NTSE's uniform container, format
 * version 3, one tensor of one 128-weight group), the same writer test_u8_seat_guard uses.
 * nq2_test_pack_write writes a valid pack; nq2_test_pack_damage flips one byte of the codes so
 * the header still parses but the generation chain no longer verifies.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef NQ2_TEST_PACK_H
#define NQ2_TEST_PACK_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline uint64_t nq2tp_fnv1a(uint64_t h, const void *data, size_t n) {
    const uint8_t *b = data;
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}
static inline uint64_t nq2tp_fnv_u32le(uint64_t h, uint32_t v) {
    const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    return nq2tp_fnv1a(h, b, 4);
}
static inline void nq2tp_w32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static inline void nq2tp_w64(uint8_t *p, uint64_t v) {
    nq2tp_w32(p, (uint32_t)v);
    nq2tp_w32(p + 4, (uint32_t)(v >> 32));
}
static inline uint64_t nq2tp_al256(uint64_t x) { return (x + 255) / 256 * 256; }

/* seed varies the code bytes, so two packs of the same width and size can differ in content. */
static inline bool nq2_test_pack_write(const char *path, int bits, unsigned seed, uint64_t *codes_offset) {
    static const char name[] = "w.weight";
    const uint32_t rows = 1, cols = 128;
    const size_t cbytes = (size_t)bits * 16, sbytes = 2;
    uint8_t codes[128], scales[2];
    for (size_t k = 0; k < cbytes; ++k) codes[k] = (uint8_t)(k * 7 + 3 + bits + seed);
    for (size_t k = 0; k < sbytes; ++k) scales[k] = (uint8_t)(0x30 + k);
    uint64_t gen = 1469598103934665603ull;
    gen = nq2tp_fnv1a(gen, "NQ2U", 4);
    gen = nq2tp_fnv_u32le(gen, (uint32_t)bits);
    gen = nq2tp_fnv_u32le(gen, 1);
    gen = nq2tp_fnv1a(gen, name, strlen(name));
    gen = nq2tp_fnv_u32le(gen, rows);
    gen = nq2tp_fnv_u32le(gen, cols);
    gen = nq2tp_fnv1a(gen, codes, cbytes);
    gen = nq2tp_fnv1a(gen, scales, sbytes);
    const uint64_t hdr = 4 + 12 + 16 + 4 + 8 + 8 + 4 + 24 + 8 + 2 + strlen(name) + 12 + 32;
    const uint64_t body = nq2tp_al256(hdr);
    const uint64_t coff = body, soff = nq2tp_al256(coff + cbytes), total = nq2tp_al256(soff + sbytes);
    uint8_t *img = calloc(1, (size_t)total);
    if (!img) return false;
    uint8_t *p = img;
    memcpy(p, "NQ2\0", 4);
    p += 4;
    nq2tp_w32(p, 3);
    nq2tp_w32(p + 4, 128);
    nq2tp_w32(p + 8, 1u << bits); /* version, block, entries */
    p += 12;
    nq2tp_w64(p, 128); /* total weights */
    nq2tp_w64(p + 8, 1); /* total groups */
    p += 16;
    nq2tp_w32(p, 1);
    p += 4;
    nq2tp_w64(p, 1); /* groups in tensor 0 */
    p += 8;
    nq2tp_w64(p, gen);
    p += 8;
    nq2tp_w32(p, 8); /* flags: uniform */
    p += 4;
    nq2tp_w32(p, (uint32_t)bits);
    nq2tp_w32(p + 4, (1u << bits) - 1);
    nq2tp_w32(p + 8, 1u << (bits - 1));
    nq2tp_w32(p + 12, 1);
    nq2tp_w32(p + 16, 256);
    nq2tp_w32(p + 20, 0); /* bits, qmax, off, sfmt, align, reserved */
    p += 24;
    nq2tp_w64(p, body);
    p += 8;
    const uint16_t L = (uint16_t)strlen(name);
    p[0] = (uint8_t)L;
    p[1] = (uint8_t)(L >> 8);
    p += 2;
    memcpy(p, name, L);
    p += L;
    nq2tp_w32(p, rows);
    nq2tp_w32(p + 4, cols);
    nq2tp_w32(p + 8, 1);
    p += 12;
    nq2tp_w64(p, coff);
    nq2tp_w64(p + 8, cbytes);
    nq2tp_w64(p + 16, soff);
    nq2tp_w64(p + 24, sbytes);
    memcpy(img + coff, codes, cbytes);
    memcpy(img + soff, scales, sbytes);
    if (codes_offset) *codes_offset = coff;
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(img);
        return false;
    }
    const bool ok = fwrite(img, 1, (size_t)total, f) == (size_t)total && fclose(f) == 0;
    free(img);
    return ok;
}

/* Flip one byte of the codes in place: same size, same header, wrong content. */
static inline bool nq2_test_pack_damage(const char *path, uint64_t offset) {
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    bool ok = fseek(f, (long)offset, SEEK_SET) == 0;
    int c = ok ? fgetc(f) : EOF;
    ok = ok && c != EOF && fseek(f, (long)offset, SEEK_SET) == 0 && fputc((c ^ 0x5a) & 0xff, f) != EOF;
    return fclose(f) == 0 && ok;
}
#endif
