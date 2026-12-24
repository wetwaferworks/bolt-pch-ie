/* Bolt PCHIE (C port) - C1-R01 PCSC/1 source-capture archive.
 * See include/pchie_c/source_capture.h for the contract. MIT License. */
#include "pchie_c/source_capture.h"
#include "pchie_c/anchor.h" /* pchie_anchor_durable_write */
#include "pchie_c/chain.h"  /* pchie_bytebuf */
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_u16be(pchie_bytebuf *b, uint16_t v) {
    uint8_t t[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    pchie_bytes_put(b, t, 2);
}
static void put_u32be(pchie_bytebuf *b, uint32_t v) {
    uint8_t t[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    pchie_bytes_put(b, t, 4);
}
static void put_u64be(pchie_bytebuf *b, uint64_t v) {
    uint8_t t[8];
    for (int i = 0; i < 8; ++i) t[i] = (uint8_t)(v >> (56 - 8 * i));
    pchie_bytes_put(b, t, 8);
}
static uint32_t rd_u32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint64_t rd_u64be(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
    return v;
}

static bool read_whole(const char *path, uint8_t **out, size_t *n, size_t cap, const char **err) {
    FILE *f = fopen(path, "rb");
    if (!f) { if (err) *err = "source capture: cannot open an input file"; return false; }
    uint8_t *buf = (uint8_t *)malloc(cap + 1);
    if (!buf) { fclose(f); if (err) *err = "source capture: out of memory"; return false; }
    size_t got = fread(buf, 1, cap + 1, f);
    bool bad = ferror(f) != 0 || got > cap;
    fclose(f);
    if (bad) { free(buf); if (err) *err = "source capture: input exceeds the archive size bound"; return false; }
    *out = buf;
    *n = got;
    return true;
}

static int cmp_source_file(const void *a, const void *b) {
    const pchie_source_file *fa = (const pchie_source_file *)a, *fb = (const pchie_source_file *)b;
    return strcmp(fa->rel_path, fb->rel_path);
}
static bool rel_path_ok(const char *p) {
    if (!p || !p[0] || p[0] == '/' || strlen(p) > 1024) return false;
    if (strstr(p, "..") != NULL || strchr(p, '\\') != NULL) return false;
    for (const char *q = p; *q; ++q)
        if ((unsigned char)*q < 0x20) return false;
    return true;
}

static bool append_entry(pchie_bytebuf *arc, uint8_t kind, const char *rel,
                         const uint8_t *content, size_t n, const char **err) {
    /* Fix run 2026-12-22 (review L3): enforce the archive size bound on the
     * running total, not only after full assembly, so peak capture memory is
     * bounded by the cap. Entry framing is 1 + 4 + strlen(rel) + 8 + 32 + n. */
    const size_t add = 1 + 4 + strlen(rel) + 8 + 32 + n;
    if (arc->n + add > PCHIE_SOURCE_CAPTURE_MAX_BYTES) {
        if (err) *err = "source capture: archive exceeds the size bound";
        return false;
    }
    uint8_t h[32];
    pchie_sha256(content, n, h);
    uint8_t k = kind;
    pchie_bytes_put(arc, &k, 1);
    put_u32be(arc, (uint32_t)strlen(rel));
    pchie_bytes_put(arc, rel, strlen(rel));
    put_u64be(arc, (uint64_t)n);
    pchie_bytes_put(arc, h, 32);
    if (n) pchie_bytes_put(arc, content, n);
    if (arc->oom) { if (err) *err = "source capture: out of memory"; return false; }
    return true;
}

/* Assemble the canonical archive bytes from the inputs. Shared by write and
 * rebuild_digest so the two can never drift apart. */
static bool build_archive(const char *diff_abs_path, const pchie_source_file *untracked, size_t n_untracked,
                          pchie_bytebuf *arc, const char **err) {
    pchie_bytes_init(arc);
    if (n_untracked > PCHIE_SOURCE_CAPTURE_MAX_ENTRIES) {
        if (err) *err = "source capture: too many untracked files";
        return false;
    }
    pchie_source_file *sorted = NULL;
    if (n_untracked) {
        sorted = (pchie_source_file *)malloc(n_untracked * sizeof *sorted);
        if (!sorted) { if (err) *err = "source capture: out of memory"; return false; }
        memcpy(sorted, untracked, n_untracked * sizeof *sorted);
        qsort(sorted, n_untracked, sizeof *sorted, cmp_source_file);
        for (size_t i = 0; i < n_untracked; ++i) {
            if (!rel_path_ok(sorted[i].rel_path)) {
                free(sorted);
                if (err) *err = "source capture: bad untracked relative path";
                return false;
            }
            if (i && strcmp(sorted[i - 1].rel_path, sorted[i].rel_path) == 0) {
                free(sorted);
                if (err) *err = "source capture: duplicate untracked relative path";
                return false;
            }
        }
    }
    pchie_bytes_put(arc, "PCSC", 4);
    put_u16be(arc, 1);
    put_u32be(arc, (uint32_t)(n_untracked + 1));
    uint8_t *diff = NULL;
    size_t dn = 0;
    bool ok = read_whole(diff_abs_path, &diff, &dn, PCHIE_SOURCE_CAPTURE_MAX_BYTES, err) &&
              append_entry(arc, 0, "tracked.diff", diff, dn, err);
    free(diff);
    for (size_t i = 0; ok && i < n_untracked; ++i) {
        uint8_t *content = NULL;
        size_t cn = 0;
        ok = read_whole(sorted[i].abs_path, &content, &cn, PCHIE_SOURCE_CAPTURE_MAX_BYTES, err) &&
             append_entry(arc, 1, sorted[i].rel_path, content, cn, err);
        free(content);
    }
    free(sorted);
    if (ok && arc->n > PCHIE_SOURCE_CAPTURE_MAX_BYTES) {
        if (err) *err = "source capture: archive exceeds the size bound";
        ok = false;
    }
    if (!ok) pchie_bytes_free(arc);
    return ok;
}

bool pchie_source_capture_write(const char *out_path, const char *diff_abs_path,
                                const pchie_source_file *untracked, size_t n_untracked,
                                uint8_t digest_out[32], const char **err) {
    pchie_bytebuf arc;
    if (!build_archive(diff_abs_path, untracked, n_untracked, &arc, err)) return false;
    pchie_sha256(arc.p, arc.n, digest_out);
    const bool ok = pchie_anchor_durable_write(out_path, (const char *)arc.p, arc.n, err);
    pchie_bytes_free(&arc);
    return ok;
}

bool pchie_source_capture_rebuild_digest(const char *diff_abs_path,
                                         const pchie_source_file *untracked, size_t n_untracked,
                                         uint8_t digest_out[32], const char **err) {
    pchie_bytebuf arc;
    if (!build_archive(diff_abs_path, untracked, n_untracked, &arc, err)) return false;
    pchie_sha256(arc.p, arc.n, digest_out);
    pchie_bytes_free(&arc);
    return true;
}

bool pchie_source_capture_verify(const char *path, const uint8_t expected_digest[32], const char **err) {
    uint8_t *buf = NULL;
    size_t n = 0;
    if (!read_whole(path, &buf, &n, PCHIE_SOURCE_CAPTURE_MAX_BYTES, err)) return false;
    bool ok = true;
    if (expected_digest) {
        uint8_t d[32];
        pchie_sha256(buf, n, d);
        if (memcmp(d, expected_digest, 32) != 0) {
            if (err) *err = "source capture: archive digest does not match the committed digest";
            ok = false;
        }
    }
    if (ok && (n < 10 || memcmp(buf, "PCSC", 4) != 0 || ((buf[4] << 8) | buf[5]) != 1)) {
        if (err) *err = "source capture: not a PCSC/1 archive";
        ok = false;
    }
    if (ok) {
        const uint32_t count = rd_u32be(buf + 6);
        if (count < 1 || count > PCHIE_SOURCE_CAPTURE_MAX_ENTRIES + 1) {
            if (err) *err = "source capture: entry count out of range";
            ok = false;
        }
        size_t off = 10;
        char prev[1025] = "";
        for (uint32_t i = 0; ok && i < count; ++i) {
            if (off + 1 + 4 > n) { if (err) *err = "source capture: truncated entry header"; ok = false; break; }
            const uint8_t kind = buf[off];
            const uint32_t plen = rd_u32be(buf + off + 1);
            off += 5;
            if (plen < 1 || plen > 1024 || off + plen + 8 + 32 > n) {
                if (err) *err = "source capture: entry path out of bounds";
                ok = false;
                break;
            }
            char rel[1025];
            memcpy(rel, buf + off, plen);
            rel[plen] = 0;
            off += plen;
            if (i == 0 && (kind != 0 || strcmp(rel, "tracked.diff") != 0)) {
                if (err) *err = "source capture: the first entry is not the tracked diff";
                ok = false;
                break;
            }
            if (i > 0) {
                /* Order is a property of the untracked set alone: the first untracked
                 * entry follows the tracked diff and is never compared against it. */
                if (kind != 1 || (i > 1 && strcmp(prev, rel) >= 0)) {
                    if (err) *err = "source capture: untracked entries are not in canonical order";
                    ok = false;
                    break;
                }
            }
            const uint64_t clen = rd_u64be(buf + off);
            off += 8;
            const uint8_t *stored_hash = buf + off;
            off += 32;
            if (clen > n || off + (size_t)clen > n) {
                if (err) *err = "source capture: entry content out of bounds";
                ok = false;
                break;
            }
            uint8_t h[32];
            pchie_sha256(buf + off, (size_t)clen, h);
            if (memcmp(h, stored_hash, 32) != 0) {
                if (err) *err = "source capture: an entry's content hash does not recompute";
                ok = false;
                break;
            }
            off += (size_t)clen;
            snprintf(prev, sizeof prev, "%s", rel);
        }
        if (ok && off != n) {
            if (err) *err = "source capture: trailing bytes after the final entry";
            ok = false;
        }
    }
    free(buf);
    return ok;
}
