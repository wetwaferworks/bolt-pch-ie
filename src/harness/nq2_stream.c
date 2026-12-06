/* Bolt PCHIE (C port) - .nq2 pack streaming reader. See nq2_stream.h for the design.
 * The container layout mirrors NTSE's uniform pack format (main/tools/plusone/u_pack.h
 * in the NTSE repo): all header fields little-endian.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "pchie_c/nq2_stream.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* NTSE's FNV-1a (u_pack.h): note the seed is NTSE's own constant, kept digit-exact. */
#define NQ2_FNV0 1469598103934665603ull
#define NQ2_FNV_PRIME 1099511628211ull
static uint64_t fnv1a(uint64_t h, const void *data, size_t n) {
    const uint8_t *b = data;
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= NQ2_FNV_PRIME;
    }
    return h;
}
static uint64_t fnv_u32le(uint64_t h, uint32_t v) {
    const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    return fnv1a(h, b, 4);
}

struct pchie_nq2_pack {
    FILE *f;
    int bits;
    uint32_t count;
    uint64_t generation, total_weights, total_groups, body;
    uint64_t file_bytes; /* the whole file: header, directory, padding and tensor bytes */
    pchie_nq2_tensor *tensors;
};

/* Cursor reader over the header bytes. */
typedef struct {
    const uint8_t *p;
    size_t len, pos;
    bool bad;
} cursor;
static uint32_t cur_u32(cursor *c) {
    if (c->pos + 4 > c->len) {
        c->bad = true;
        return 0;
    }
    const uint8_t *b = c->p + c->pos;
    c->pos += 4;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static uint64_t cur_u64(cursor *c) {
    const uint64_t lo = cur_u32(c), hi = cur_u32(c);
    return lo | (hi << 32);
}
static uint16_t cur_u16(cursor *c) {
    if (c->pos + 2 > c->len) {
        c->bad = true;
        return 0;
    }
    const uint8_t *b = c->p + c->pos;
    c->pos += 2;
    return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

bool pchie_nq2_open(const char *path, pchie_nq2_pack **out, pchie_err *err) {
    *out = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) pchie_err_set(err, "nq2_stream: cannot open pack");
        return false;
    }
    pchie_nq2_pack *p = calloc(1, sizeof *p);
    if (!p) {
        fclose(f);
        if (err) pchie_err_set(err, "nq2_stream: out of memory");
        return false;
    }
    p->f = f;

    /* The header is small (a fixed 84-byte prologue, one u64 per tensor, then one
     * variable-length record per tensor). Read the prologue first to learn the tensor
     * count, then read the whole header region in one go (bounded at 64 MiB). */
    uint8_t pro[84];
    bool ok = fread(pro, 1, sizeof pro, f) == sizeof pro;
    cursor c = {pro, sizeof pro, 0, false};
    uint32_t ver = 0, blk = 0, ent = 0, n = 0, flags = 0, bits = 0, qmax = 0, off = 0, sfmt = 0, al = 0, rsv = 0;
    if (ok) {
        if (memcmp(pro, "NQ2\0", 4) != 0) ok = false;
        c.pos = 4;
        ver = cur_u32(&c);
        blk = cur_u32(&c);
        ent = cur_u32(&c);
        p->total_weights = cur_u64(&c);
        p->total_groups = cur_u64(&c);
        n = cur_u32(&c);
        ok = ok && !c.bad && ver == 3 && blk == 128 && n >= 1 && n <= 100000;
    }
    uint8_t *hdr = NULL;
    if (ok) {
        const size_t hdr_len = sizeof pro + (size_t)n * 8 + 44 + (size_t)n * (2 + 128 + 44);
        hdr = malloc(hdr_len);
        if (!hdr) ok = false;
        if (ok) {
            /* Re-read from the start into the big buffer, parsing with a fresh cursor. */
            if (fseeko(f, 0, SEEK_SET) != 0) ok = false;
        }
        size_t want = hdr_len;
        size_t got = 0;
        if (ok) {
            /* The per-tensor records are shorter than the bound when names are short;
             * read what the file actually has by parsing incrementally instead. */
            got = fread(hdr, 1, want, f);
            if (got < sizeof pro + (size_t)n * 8 + 44) ok = false;
        }
        if (ok) {
            cursor h = {hdr, got, 4, false};
            (void)cur_u32(&h); /* ver */
            (void)cur_u32(&h); /* blk */
            (void)cur_u32(&h); /* ent */
            (void)cur_u64(&h); /* total weights */
            (void)cur_u64(&h); /* total groups */
            (void)cur_u32(&h); /* n */
            for (uint32_t i = 0; i < n; ++i) (void)cur_u64(&h); /* per-tensor group totals */
            p->generation = cur_u64(&h);
            flags = cur_u32(&h);
            bits = cur_u32(&h);
            qmax = cur_u32(&h);
            off = cur_u32(&h);
            sfmt = cur_u32(&h);
            al = cur_u32(&h);
            rsv = cur_u32(&h);
            p->body = cur_u64(&h);
            (void)qmax;
            (void)off;
            (void)al;
            (void)rsv;
            ok = !h.bad && flags == 8 && sfmt == 1 && (bits == 4 || bits == 6 || bits == 8) &&
                 ent == (1u << bits);
            p->bits = (int)bits;
            p->count = n;
            if (ok) {
                p->tensors = calloc(n, sizeof *p->tensors);
                if (!p->tensors) ok = false;
            }
            for (uint32_t i = 0; ok && i < n; ++i) {
                pchie_nq2_tensor *t = &p->tensors[i];
                const uint16_t L = cur_u16(&h);
                if (h.bad || L >= sizeof t->name || h.pos + L > h.len) {
                    ok = false;
                    break;
                }
                memcpy(t->name, h.p + h.pos, L);
                t->name[L] = '\0';
                h.pos += L;
                t->rows = cur_u32(&h);
                t->cols = cur_u32(&h);
                t->ngr = cur_u32(&h);
                t->coff = cur_u64(&h);
                t->cbytes = cur_u64(&h);
                t->soff = cur_u64(&h);
                t->sbytes = cur_u64(&h);
                if (h.bad) ok = false;
            }
            if (ok && p->body < h.pos) ok = false; /* body must start after the directory */
            if (ok) {
                /* Defense in depth: every tensor's byte ranges must lie inside the file,
                 * at or after the body offset, checked wrap-safely, so a corrupt
                 * directory cannot point the stream back into the header or past the
                 * end of the pack. (stream_range seeks before every read, so leaving
                 * the cursor at the end here is harmless.) */
                if (fseeko(f, 0, SEEK_END) != 0) ok = false;
                const off_t fsz = ok ? ftello(f) : -1;
                if (fsz < 0) ok = false;
                if (ok) p->file_bytes = (uint64_t)fsz;
                for (uint32_t i = 0; ok && i < n; ++i) {
                    const pchie_nq2_tensor *t = &p->tensors[i];
                    const uint64_t sz = (uint64_t)fsz;
                    if (t->coff < p->body || t->soff < p->body || t->coff > sz || t->soff > sz ||
                        t->cbytes > sz - t->coff || t->sbytes > sz - t->soff)
                        ok = false;
                }
            }
        }
        (void)want;
    }
    free(hdr);
    if (!ok) {
        if (err) pchie_err_set(err, "nq2_stream: not a valid uniform .nq2 pack (v3, block 128, flag 8)");
        pchie_nq2_close(p);
        return false;
    }
    *out = p;
    return true;
}

void pchie_nq2_close(pchie_nq2_pack *p) {
    if (!p) return;
    if (p->f) fclose(p->f);
    free(p->tensors);
    free(p);
}

int pchie_nq2_bits(const pchie_nq2_pack *p) { return p->bits; }
uint32_t pchie_nq2_count(const pchie_nq2_pack *p) { return p->count; }
uint64_t pchie_nq2_generation(const pchie_nq2_pack *p) { return p->generation; }
uint64_t pchie_nq2_total_weights(const pchie_nq2_pack *p) { return p->total_weights; }
uint64_t pchie_nq2_body_offset(const pchie_nq2_pack *p) { return p->body; }
uint64_t pchie_nq2_file_bytes(const pchie_nq2_pack *p) { return p->file_bytes; }
const pchie_nq2_tensor *pchie_nq2_tensor_at(const pchie_nq2_pack *p, uint32_t i) {
    return i < p->count ? &p->tensors[i] : NULL;
}

#define NQ2_CHUNK 65536

/* Stream one byte range of the pack to the sink, folding it into *fnv and *gen. */
static bool stream_range(pchie_nq2_pack *p, uint32_t tensor, int part, uint64_t offset, uint64_t bytes,
                         pchie_nq2_sink sink, void *ctx, uint64_t *fnv, uint64_t *gen, uint64_t *total,
                         pchie_err *err) {
    uint8_t buf[NQ2_CHUNK];
    if (fseeko(p->f, (off_t)offset, SEEK_SET) != 0) {
        if (err) pchie_err_set(err, "nq2_stream: seek failed");
        return false;
    }
    uint64_t left = bytes, at = 0;
    while (left > 0) {
        const size_t want = left > sizeof buf ? sizeof buf : (size_t)left;
        if (fread(buf, 1, want, p->f) != want) {
            if (err) pchie_err_set(err, "nq2_stream: short read (pack truncated)");
            return false;
        }
        *fnv = fnv1a(*fnv, buf, want);
        *gen = fnv1a(*gen, buf, want);
        if (sink && !sink(ctx, tensor, part, at, buf, want)) {
            if (err) pchie_err_set(err, "nq2_stream: sink refused the stream");
            return false;
        }
        at += want;
        left -= want;
        *total += want;
    }
    return true;
}

bool pchie_nq2_stream_all(pchie_nq2_pack *p, pchie_nq2_sink sink, void *ctx, uint64_t *codes_fnv,
                          uint64_t *scales_fnv, pchie_nq2_receipt *receipt, pchie_err *err) {
    /* The generation chain's prologue: "NQ2U" | bits | count | per-tensor name/rows/cols,
     * exactly the order NTSE's converter folded them. */
    uint64_t gen = NQ2_FNV0;
    gen = fnv1a(gen, "NQ2U", 4);
    gen = fnv_u32le(gen, (uint32_t)p->bits);
    gen = fnv_u32le(gen, p->count);
    for (uint32_t i = 0; i < p->count; ++i) {
        const pchie_nq2_tensor *t = &p->tensors[i];
        gen = fnv1a(gen, t->name, strlen(t->name));
        gen = fnv_u32le(gen, t->rows);
        gen = fnv_u32le(gen, t->cols);
    }
    uint64_t total = 0;
    uint32_t done = 0;
    for (uint32_t i = 0; i < p->count; ++i) {
        const pchie_nq2_tensor *t = &p->tensors[i];
        uint64_t cf = NQ2_FNV0, sf = NQ2_FNV0;
        if (!stream_range(p, i, PCHIE_NQ2_PART_CODES, t->coff, t->cbytes, sink, ctx, &cf, &gen, &total, err))
            return false;
        if (!stream_range(p, i, PCHIE_NQ2_PART_SCALES, t->soff, t->sbytes, sink, ctx, &sf, &gen, &total, err))
            return false;
        if (codes_fnv) codes_fnv[i] = cf;
        if (scales_fnv) scales_fnv[i] = sf;
        ++done;
    }
    if (receipt) {
        receipt->total_bytes = total;
        receipt->generation_recomputed = gen;
        receipt->generation_ok = gen == p->generation;
        receipt->tensors_done = done;
    }
    return true;
}

bool pchie_nq2_manifest_check(const char *manifest_path, const pchie_nq2_pack *p, const uint64_t *codes_fnv,
                              const uint64_t *scales_fnv, uint64_t generation_recomputed, bool *ok, char *detail,
                              size_t detail_cap, pchie_err *err) {
    *ok = false;
    if (detail && detail_cap) detail[0] = '\0';
    FILE *f = fopen(manifest_path, "rb");
    if (!f) {
        if (err) pchie_err_set(err, "nq2_stream: cannot open manifest");
        return false;
    }
    uint64_t mgen = 0;
    long mbits = -1, mcount = -1;
    bool bad = false;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        unsigned long long v = 0;
        if (sscanf(line, "generation %llx", &v) == 1) {
            mgen = (uint64_t)v;
        } else if (sscanf(line, "bits %ld", &mbits) == 1) {
        } else if (sscanf(line, "tensors %ld", &mcount) == 1) {
        } else if (strncmp(line, "tensor ", 7) == 0) {
            long idx = -1;
            char name[128];
            unsigned long long cf = 0, sf = 0;
            long rows = 0, cols = 0;
            /* tensor <i> <name> <rows> <cols> codes_fnv=<hex> scales_fnv=<hex> */
            const int got = sscanf(line, "tensor %ld %127s %ld %ld codes_fnv=%llx scales_fnv=%llx", &idx, name, &rows,
                                   &cols, &cf, &sf);
            if (got != 6 || idx < 0 || (uint32_t)idx >= p->count) {
                bad = true;
                if (detail && detail_cap) snprintf(detail, detail_cap, "manifest tensor line unparseable or out of range: %s", line);
                break;
            }
            const pchie_nq2_tensor *t = &p->tensors[idx];
            if (strcmp(t->name, name) != 0 || t->rows != (uint32_t)rows || t->cols != (uint32_t)cols) {
                bad = true;
                if (detail && detail_cap) snprintf(detail, detail_cap, "tensor %ld directory mismatch (manifest %s %ldx%ld)", idx, name, rows, cols);
                break;
            }
            if (codes_fnv && codes_fnv[idx] != (uint64_t)cf) {
                bad = true;
                if (detail && detail_cap) snprintf(detail, detail_cap, "tensor %ld codes_fnv mismatch", idx);
                break;
            }
            if (scales_fnv && scales_fnv[idx] != (uint64_t)sf) {
                bad = true;
                if (detail && detail_cap) snprintf(detail, detail_cap, "tensor %ld scales_fnv mismatch", idx);
                break;
            }
        }
    }
    fclose(f);
    if (bad) return true; /* parsed; verdict is *ok == false with detail set */
    if (mgen != generation_recomputed || mgen != p->generation) {
        if (detail && detail_cap) snprintf(detail, detail_cap, "generation mismatch: manifest %016llx, recomputed %016llx, header %016llx",
                                           (unsigned long long)mgen, (unsigned long long)generation_recomputed,
                                           (unsigned long long)p->generation);
        return true;
    }
    if (mbits != p->bits || mcount != (long)p->count) {
        if (detail && detail_cap) snprintf(detail, detail_cap, "manifest bits/tensors mismatch");
        return true;
    }
    *ok = true;
    return true;
}
