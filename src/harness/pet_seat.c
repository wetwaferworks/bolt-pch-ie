/* Bolt PCHIE (C port) - Tensor Pets seating helpers. See pchie_c/pet_seat.h.
 * Extracted from tools/pchie_pet.c (Cortana's pet tool) without changing what it journals.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _FILE_OFFSET_BITS 64
#include "pchie_c/pet_seat.h"
#include "pchie_c/sha256.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double pet_now_s(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}
void pchie_pet_rec_log_observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    pchie_pet_rec_log *log = ctx;
    if (!r) return;
    if (log->n == log->cap) {
        const size_t nc = log->cap ? log->cap * 2 : 64;
        pchie_pet_rec *p = realloc(log->v, nc * sizeof *p);
        if (!p) {
            log->oom = true;
            return;
        }
        log->v = p;
        log->cap = nc;
    }
    pchie_pet_rec *e = &log->v[log->n++];
    e->kind = r->kind;
    e->len = r->payload_len;
    e->payload = malloc(r->payload_len ? r->payload_len : 1);
    if (!e->payload) {
        log->oom = true;
        e->len = 0;
    }
    if (e->payload && r->payload_len) memcpy(e->payload, r->payload, r->payload_len);
    pchie_chain_head(c, e->head);
}

const char *pchie_pet_event_name(const pchie_pet_rec *e) {
    if (!e->len) return "empty";
    switch (e->payload[0]) {
    case 1: return "QUERY";
    case 2: return "FEED_VISION";
    case 3: return "FEED_TENSOR";
    case 4: return "CONSULT";
    case 5: return "SWAP";
    case 6: return "READING";
    case 7: return "ANSWER";
    case 8: return "FEED_TEXT";
    case 9: return "PILLAR_SAMPLE";
    case 10: return "BIRTHMARK";
    case 11: return "FEED_HEMI";
    case 12: return "LOAD_PACK";
    case 13: return "REPLACE";
    case 14: return "STATE_TABLE";
    case 15: return "STATE_TRANSITION";
    case 16: return "EMOTION_CONTRIB";
    case 17: return "INTERVENTION";
    case 18: return "SEAT_REFUSED";
    case 19: return "VERIFY_REUSED";
    case 20: return "READING_SHARED";
    case 21: return "LOAD_PACK_DONE";
    case 22: return "LINK_UNVERIFIED";
    case 0x70: return "PILLAR_PROPOSE";
    case 0x71: return "PILLAR_ACCEPT";
    case 0x72: return "PILLAR_AMEND";
    case 0x73: return "PILLAR_READ";
    case 0x74: return "PILLAR_LOAD";
    case 0x75: return "PILLAR_SAVE";
    default: return "other";
    }
}

void pchie_pet_hex(const uint8_t *b, size_t n, char *out) {
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        out[2 * i] = d[b[i] >> 4];
        out[2 * i + 1] = d[b[i] & 15];
    }
    out[2 * n] = '\0';
}

/* A short human line for each record: the readable parts of its payload. */
void pchie_pet_describe(const pchie_pet_rec *e, char *out, size_t cap) {
    const uint8_t *p = e->payload;
    const size_t n = e->len;
    out[0] = '\0';
    if (n < 1) return;
    const uint8_t tag = p[0];
    size_t i = 1;
    char h[65];
    if (tag == 11 && n >= 2) {
        const int side = p[i++];
        uint32_t l = 0;
        for (int k = 0; k < 4 && i < n; ++k) l = l << 8 | p[i++];
        const char *src = (const char *)p + i;
        i += l;
        if (i + 32 + 8 + 8 + 4 + 4 > n) return;
        pchie_pet_hex(p + i, 32, h);
        i += 32;
        uint64_t gen = 0, bytes = 0;
        uint32_t tensors = 0, bits = 0;
        for (int k = 0; k < 8; ++k) gen = gen << 8 | p[i++];
        for (int k = 0; k < 8; ++k) bytes = bytes << 8 | p[i++];
        for (int k = 0; k < 4; ++k) tensors = tensors << 8 | p[i++];
        for (int k = 0; k < 4; ++k) bits = bits << 8 | p[i++];
        uint64_t file_bytes = 0;
        if (i + 8 <= n)
            for (int k = 0; k < 8; ++k) file_bytes = file_bytes << 8 | p[i++];
        snprintf(out, cap,
                 "side=%s source=%.*s identity=%s generation=%016llx payload_bytes=%llu file_bytes=%llu tensors=%u bits=%u",
                 side ? "right" : "left", (int)l, src, h, (unsigned long long)gen, (unsigned long long)bytes,
                 (unsigned long long)file_bytes, tensors, bits);
    } else if (tag == 3) {
        uint32_t l = 0;
        for (int k = 0; k < 4 && i < n; ++k) l = l << 8 | p[i++];
        const char *src = (const char *)p + i;
        i += l;
        if (i + 32 + 8 > n) return;
        pchie_pet_hex(p + i, 32, h);
        i += 32;
        uint64_t cnt = 0;
        for (int k = 0; k < 8; ++k) cnt = cnt << 8 | p[i++];
        snprintf(out, cap, "source=%.*s data_digest=%s count=%llu", (int)l, src, h, (unsigned long long)cnt);
    } else if (tag == 18 && n >= 8) {
        const int seat = p[1], req = p[2], found = p[3];
        uint32_t l = 0;
        i = 4;
        for (int k = 0; k < 4; ++k) l = l << 8 | p[i++];
        if (i + l > n) return;
        snprintf(out, cap, "seat=%s required=U%d found=U%d pack=%.*s", seat == 0 ? "left" : seat == 1 ? "right" : "metacognate",
                 req, found, (int)l, (const char *)p + i);
    } else if (tag == 12 && n >= 6) {
        const int side = p[i++];
        uint32_t l = 0;
        for (int k = 0; k < 4; ++k) l = l << 8 | p[i++];
        snprintf(out, cap, "side=%s pack=%.*s", side ? "right" : "left", (int)l, (const char *)p + i);
    } else if (tag == 21 && n >= 7) {
        const int side = p[i++];
        const int bound = p[i++];
        uint32_t l = 0;
        for (int k = 0; k < 4; ++k) l = l << 8 | p[i++];
        if (l > n - i) return;
        snprintf(out, cap, "side=%s outcome=%s pack=%.*s", side ? "right" : "left", bound ? "bound" : "failed", (int)l,
                 (const char *)p + i);
    } else if (tag == 5 && n >= 2) {
        snprintf(out, cap, "side=%s", p[1] ? "right" : "left");
    } else if (tag == 9 && n >= 1 + 1 + 1 + 8 + 32 + 32) {
        const int side = p[1], kind = p[2];
        uint64_t swaps = 0;
        for (int k = 0; k < 8; ++k) swaps = swaps << 8 | p[3 + k];
        char h2[65];
        pchie_pet_hex(p + 11, 32, h);
        pchie_pet_hex(p + 43, 32, h2);
        snprintf(out, cap, "side=%s pillar=%d swaps=%llu sample_digest=%s reading_digest=%s", side ? "right" : "left",
                 kind, (unsigned long long)swaps, h, h2);
    } else if (tag >= 0x70 && tag <= 0x73 && n >= 6) {
        const int kind = p[1];
        i = 2;
        uint32_t kl = 0;
        for (int k = 0; k < 4; ++k) kl = kl << 8 | p[i++];
        if (i + kl > n) return;
        const char *key = (const char *)p + i;
        i += kl;
        if ((tag == 0x70 || tag == 0x72) && i + 4 <= n) {
            uint32_t vl = 0;
            for (int k = 0; k < 4; ++k) vl = vl << 8 | p[i++];
            if (i + vl > n) vl = (uint32_t)(n - i);
            snprintf(out, cap, "pillar=%d key=%.*s value=%.*s", kind, (int)kl, key, (int)vl, (const char *)p + i);
        } else {
            snprintf(out, cap, "pillar=%d key=%.*s", kind, (int)kl, key);
        }
    } else if ((tag == 0x74 || tag == 0x75) && n >= 10) {
        uint64_t cnt = 0;
        for (int k = 0; k < 8; ++k) cnt = cnt << 8 | p[2 + k];
        if (tag == 0x74 && n >= 42) {
            pchie_pet_hex(p + 10, 32, h);
            snprintf(out, cap, "pillar=%d entries=%llu prev_sitting_head=%s", p[1], (unsigned long long)cnt, h);
        } else {
            snprintf(out, cap, "pillar=%d entries=%llu", p[1], (unsigned long long)cnt);
        }
    }
}

void pchie_pet_json_str(FILE *f, const char *s, size_t n) {
    fputc('"', f);
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\r') fputs("\\r", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

bool pchie_pet_file_sha256(const char *path, uint8_t out[32], unsigned long long *bytes) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    pchie_sha256_ctx s;
    pchie_sha256_init(&s);
    const size_t B = 8u << 20;
    unsigned char *buf = malloc(B);
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t got;
    *bytes = 0;
    while ((got = fread(buf, 1, B, f)) > 0) {
        pchie_sha256_update(&s, buf, got);
        *bytes += got;
    }
    const bool ok = !ferror(f);
    fclose(f);
    free(buf);
    pchie_sha256_final(&s, out);
    return ok;
}

void pchie_pet_rec_log_free(pchie_pet_rec_log *log) {
    if (!log) return;
    for (size_t i = 0; i < log->n; ++i) free(log->v[i].payload);
    free(log->v);
    log->v = NULL;
    log->n = log->cap = 0;
    log->oom = false;
}

void pchie_pet_rec_log_recompute(const pchie_pet_rec_log *log, size_t from, const uint8_t start[32], uint8_t out[32]) {
    uint8_t h[32];
    memcpy(h, start, 32);
    for (size_t i = from; i < log->n; ++i) {
        const pchie_chain_record r = {log->v[i].kind, log->v[i].payload, log->v[i].len};
        uint8_t hdr[8];
        pchie_record_header(&r, hdr);
        pchie_sha256_ctx s;
        pchie_sha256_init(&s);
        pchie_sha256_update(&s, h, 32);
        pchie_sha256_update(&s, hdr, 8);
        if (r.payload_len) pchie_sha256_update(&s, r.payload, r.payload_len);
        pchie_sha256_final(&s, h);
    }
    memcpy(out, h, 32);
}

bool pchie_pet_rec_log_matches(const pchie_pet_rec_log *log, const pchie_metacognate_system *sys) {
    static const uint8_t zero[32] = {0};
    uint8_t h[32], head[32];
    if (log->oom) return false;
    pchie_pet_rec_log_recompute(log, 0, zero, h);
    pchie_metacognate_system_journal_head(sys, head);
    return memcmp(h, head, 32) == 0 && log->n == pchie_metacognate_system_journal_length(sys);
}

bool pchie_pet_write_jsonl(FILE *f, const pchie_pet_rec_log *log) {
    char desc[2048];
    for (size_t i = 0; i < log->n; ++i) {
        char rh[65];
        pchie_pet_hex(log->v[i].head, 32, rh);
        char *ph = malloc(log->v[i].len * 2 + 1);
        if (!ph) return false;
        pchie_pet_hex(log->v[i].payload, log->v[i].len, ph);
        pchie_pet_describe(&log->v[i], desc, sizeof desc);
        fprintf(f, "{\"seq\":%zu,\"kind\":%u,\"event\":\"%s\",\"head\":\"%s\",\"what\":", i + 1, log->v[i].kind,
                pchie_pet_event_name(&log->v[i]), rh);
        pchie_pet_json_str(f, desc, strlen(desc));
        fprintf(f, ",\"payload_hex\":\"%s\"}\n", ph);
        free(ph);
    }
    return !ferror(f);
}

static void print_seat(FILE *progress, const pchie_metacognate_pack_identity *id, double dt) {
    if (!progress) return;
    fprintf(progress,
            "  verified: generation %016llx, %llu tensor bytes + %llu header/directory/padding = %llu byte file, %u tensors, U%d (%.1f s)\n",
            (unsigned long long)id->generation, (unsigned long long)id->total_bytes,
            (unsigned long long)(id->file_bytes - id->total_bytes), (unsigned long long)id->file_bytes, id->tensors, id->bits,
            dt);
}

static bool step_failed(pchie_err *err, const char *step, const pchie_err *inner) {
    if (err) {
        char msg[PCHIE_ERR_CAP];
        snprintf(msg, sizeof msg, "%s", inner && inner->msg[0] ? inner->msg : "failed");
        pchie_err_set(err, "%s: %s", step, msg);
    }
    return false;
}

static bool seat_one_pack(pchie_metacognate_system *sys, const char *pack, FILE *progress,
                          const pchie_pet_seat_opts *opts, pchie_pet_seating *out, pchie_err *err) {
    if (!sys || !pack || !out) {
        if (err) pchie_err_set(err, "pet seat: a system, a pack and an output are required");
        return false;
    }
    memset(out, 0, sizeof *out);
    pchie_err e;
    pchie_err_clear(&e);
    /* 1. the seating records: each seat reads the pack header first (the caller's width rule),
     * then the harness streams and verifies the pack itself. */
    static const int sides[2] = {PCHIE_IV_LEFT, PCHIE_IV_RIGHT};
    static const char *const side_names[2] = {"left hemisphere", "right hemisphere"};
    const pchie_metacognate_pack_identity *seat_id[2] = {NULL, NULL};
    for (int k = 0; k < 2; ++k) {
        if (progress) {
            fprintf(progress, "seating %s in the %s (harness stream + verify)...\n", pack, side_names[k]);
            fflush(progress);
        }
        const double t = pet_now_s();
        if (!pchie_metacognate_system_load_hemisphere_pack(sys, sides[k], pack, &e))
            return step_failed(err, "load_hemisphere_pack", &e);
        out->seconds_seat[k] = pet_now_s() - t;
        seat_id[k] = pchie_metacognate_system_hemisphere_pack(sys, sides[k]);
        print_seat(progress, seat_id[k], out->seconds_seat[k]);
    }
    if (progress) {
        fprintf(progress, "seating %s in the metacognate seat (harness stream + verify)...\n", pack);
        fflush(progress);
    }
    double t = pet_now_s();
    if (!pchie_metacognate_system_load_metacognate_pack(sys, pack, &e)) return step_failed(err, "load_metacognate_pack", &e);
    out->seconds_seat[2] = pet_now_s() - t;
    const pchie_metacognate_pack_identity *meta_id = pchie_metacognate_system_metacognate_pack(sys);
    print_seat(progress, meta_id, out->seconds_seat[2]);
    out->left = seat_id[0];
    out->right = seat_id[1];
    out->meta = meta_id;

    /* 2. the file's SHA-256, sealed through the existing tensor-feed seam */
    t = pet_now_s();
    if (opts && opts->cached_sha) {
        memcpy(out->file_sha256, opts->cached_sha, 32);
        out->file_bytes = seat_id[0]->file_bytes;
        out->sha_from_cache = true;
    } else if (!pchie_pet_file_sha256(pack, out->file_sha256, &out->file_bytes)) {
        if (err) pchie_err_set(err, "could not hash %s", pack);
        return false;
    }
    out->seconds_sha = pet_now_s() - t;
    if (out->file_bytes != seat_id[0]->file_bytes || out->file_bytes != seat_id[1]->file_bytes ||
        out->file_bytes != meta_id->file_bytes) {
        if (err)
            pchie_err_set(err, "the file read here is %llu bytes but the seats recorded %llu, %llu and %llu; refusing to go on",
                          out->file_bytes, (unsigned long long)seat_id[0]->file_bytes,
                          (unsigned long long)seat_id[1]->file_bytes, (unsigned long long)meta_id->file_bytes);
        return false;
    }
    pchie_pet_hex(out->file_sha256, 32, out->file_hex);
    /* One pack in all three seats: each seat's own file is this file. */
    memcpy(out->right_file_sha256, out->file_sha256, 32);
    out->right_file_bytes = out->file_bytes;
    memcpy(out->meta_file_sha256, out->file_sha256, 32);
    out->meta_file_bytes = out->file_bytes;
    out->mode = PCHIE_PET_HEMI_MODE_UNSPEC;
    char source[1400];
    if (out->sha_from_cache)
        snprintf(source, sizeof source,
                 "pack file sha256 %s (%llu bytes) %s, from the verify cache %s (file unchanged: same size, modification time and pack header)",
                 out->file_hex, out->file_bytes, pack, opts->cache_path ? opts->cache_path : "(unnamed)");
    else
        snprintf(source, sizeof source, "pack file sha256 %s (%llu bytes) %s", out->file_hex, out->file_bytes, pack);
    if (!pchie_metacognate_system_feed_tensor(sys, source, out->file_sha256, 32, &e)) return step_failed(err, "feed_tensor", &e);
    if (progress)
        fprintf(progress, "  file sha256 %s (%.1f s%s)\n", out->file_hex, out->seconds_sha, out->sha_from_cache ? ", from the verify cache" : "");

    /* 3. direct each live interpreter to bind this pack */
    for (int k = 0; k < 2; ++k)
        if (!pchie_metacognate_system_switch_hemisphere_pack(sys, sides[k], pack, &e))
            return step_failed(err, "switch_hemisphere_pack", &e);
    return true;
}

bool pchie_pet_seat_all(pchie_metacognate_system *sys, const char *pack, FILE *progress, pchie_pet_seating *out,
                        pchie_err *err) {
    return seat_one_pack(sys, pack, progress, NULL, out, err);
}

bool pchie_pet_seat_all_ex(pchie_metacognate_system *sys, const char *pack, FILE *progress,
                           const pchie_pet_seat_opts *opts, pchie_pet_seating *out, pchie_err *err) {
    return seat_one_pack(sys, pack, progress, opts, out, err);
}

/* The mode record rides the tensor-feed seam, the one generic seal the harness offers
 * this layer: the source is the mode line itself and the sealed data is that same line,
 * so the record's digest is the line's SHA-256 and anyone holding the journal can
 * recompute it. (A dedicated mode event, in the pattern of note_shared_reading, belongs
 * to the harness proper and is reported as the seam's limit, not worked around here.) */
static bool seal_mode_record(pchie_metacognate_system *sys, const char *line, pchie_err *err) {
    pchie_err e;
    pchie_err_clear(&e);
    if (!pchie_metacognate_system_feed_tensor(sys, line, line, strlen(line), &e))
        return step_failed(err, "seal the hemisphere mode record", &e);
    return true;
}

bool pchie_pet_seat_all_mode(pchie_metacognate_system *sys, const char *pack, pchie_pet_hemi_mode mode,
                             const pchie_pet_seat_opts *opts, FILE *progress, pchie_pet_seating *out, pchie_err *err) {
    if (mode == PCHIE_PET_HEMI_MODE_RECOMBINANT) {
        if (err)
            pchie_err_set(err, "recombinant seating needs distinct parent packs; call pchie_pet_seat_recombinant");
        return false;
    }
    if (!seat_one_pack(sys, pack, progress, opts, out, err)) return false;
    if (mode == PCHIE_PET_HEMI_MODE_UNSPEC) return true;
    const char *coupling = mode == PCHIE_PET_HEMI_MODE_TWIN
                               ? "the right hemisphere takes the left's reading"
                               : mode == PCHIE_PET_HEMI_MODE_STUB
                                     ? "scripted placeholder interpreters; the pack is verified and bound, and no model reads it"
                                     : "each hemisphere reads for itself";
    char line[4096];
    const int w = snprintf(line, sizeof line, "hemisphere mode %s: one pack in all three seats, %s; pack %s",
                           pchie_pet_hemi_mode_name(mode), coupling, pack);
    if (w < 0 || (size_t)w >= sizeof line) {
        if (err)
            pchie_err_set(err, "the hemisphere mode record for %s does not fit one line; the seating stands, the record does not",
                          pack);
        return false;
    }
    if (!seal_mode_record(sys, line, err)) return false;
    out->mode = (int)mode;
    return true;
}

bool pchie_pet_seat_recombinant(pchie_metacognate_system *sys, const char *left_pack, const char *right_pack,
                                const char *meta_pack, const pchie_pet_seat_opts *opts, FILE *progress,
                                pchie_pet_seating *out, pchie_err *err) {
    if (!sys || !left_pack || !right_pack || !meta_pack || !out) {
        if (err) pchie_err_set(err, "pet seat recombinant: a system, three packs and an output are required");
        return false;
    }
    if (opts && opts->cached_sha) {
        if (err)
            pchie_err_set(err, "the verify-cache shortcut trusts one pack; recombinant seating verifies each parent itself");
        return false;
    }
    memset(out, 0, sizeof *out);
    pchie_err e;
    pchie_err_clear(&e);

    /* Before anything is sealed: the two parents must be different models. */
    uint8_t fsha[3][32];
    unsigned long long fbytes[3] = {0, 0, 0};
    const char *const fpath[3] = {left_pack, right_pack, meta_pack};
    static const char *const seat_names[3] = {"left hemisphere", "right hemisphere", "metacognate seat"};
    const double t_hash = pet_now_s();
    for (int k = 0; k < 3; ++k)
        if (!pchie_pet_file_sha256(fpath[k], fsha[k], &fbytes[k])) {
            if (err) pchie_err_set(err, "could not hash %s", fpath[k]);
            return false;
        }
    out->seconds_sha = pet_now_s() - t_hash;
    if (!memcmp(fsha[0], fsha[1], 32)) {
        char hex[65];
        pchie_pet_hex(fsha[0], 32, hex);
        if (err)
            pchie_err_set(err, "recombinant seating needs distinct parent packs, but %s and %s are the same bytes (sha256 %s)",
                          left_pack, right_pack, hex);
        return false;
    }

    /* 1. each pack in its own seat (the caller's width rule applies, as for one pack) */
    static const int sides[2] = {PCHIE_IV_LEFT, PCHIE_IV_RIGHT};
    const pchie_metacognate_pack_identity *seat_id[2] = {NULL, NULL};
    for (int k = 0; k < 2; ++k) {
        if (progress) {
            fprintf(progress, "seating %s in the %s (harness stream + verify)...\n", fpath[k], seat_names[k]);
            fflush(progress);
        }
        const double t = pet_now_s();
        if (!pchie_metacognate_system_load_hemisphere_pack(sys, sides[k], fpath[k], &e))
            return step_failed(err, "load_hemisphere_pack", &e);
        out->seconds_seat[k] = pet_now_s() - t;
        seat_id[k] = pchie_metacognate_system_hemisphere_pack(sys, sides[k]);
        print_seat(progress, seat_id[k], out->seconds_seat[k]);
    }
    if (progress) {
        fprintf(progress, "seating %s in the %s (harness stream + verify)...\n", meta_pack, seat_names[2]);
        fflush(progress);
    }
    double t = pet_now_s();
    if (!pchie_metacognate_system_load_metacognate_pack(sys, meta_pack, &e)) return step_failed(err, "load_metacognate_pack", &e);
    out->seconds_seat[2] = pet_now_s() - t;
    const pchie_metacognate_pack_identity *meta_id = pchie_metacognate_system_metacognate_pack(sys);
    print_seat(progress, meta_id, out->seconds_seat[2]);
    out->left = seat_id[0];
    out->right = seat_id[1];
    out->meta = meta_id;

    /* 2. each file read here must be the file its seat recorded */
    if (fbytes[0] != seat_id[0]->file_bytes || fbytes[1] != seat_id[1]->file_bytes || fbytes[2] != meta_id->file_bytes) {
        if (err)
            pchie_err_set(err, "the files read here are %llu, %llu and %llu bytes but the seats recorded %llu, %llu and %llu; refusing to go on",
                          fbytes[0], fbytes[1], fbytes[2], (unsigned long long)seat_id[0]->file_bytes,
                          (unsigned long long)seat_id[1]->file_bytes, (unsigned long long)meta_id->file_bytes);
        return false;
    }
    memcpy(out->file_sha256, fsha[0], 32);
    out->file_bytes = fbytes[0];
    pchie_pet_hex(out->file_sha256, 32, out->file_hex);
    memcpy(out->right_file_sha256, fsha[1], 32);
    out->right_file_bytes = fbytes[1];
    memcpy(out->meta_file_sha256, fsha[2], 32);
    out->meta_file_bytes = fbytes[2];

    /* 3. seal each file's hash for its own seat, in seat order */
    for (int k = 0; k < 3; ++k) {
        char hex[65], source[1400];
        pchie_pet_hex(fsha[k], 32, hex);
        snprintf(source, sizeof source, "pack file sha256 %s (%llu bytes) %s (%s)", hex, fbytes[k], fpath[k], seat_names[k]);
        if (!pchie_metacognate_system_feed_tensor(sys, source, fsha[k], 32, &e)) return step_failed(err, "feed_tensor", &e);
        if (progress) fprintf(progress, "  file sha256 %s (%s)\n", hex, seat_names[k]);
    }

    /* 4. direct each live interpreter to bind its own parent pack */
    for (int k = 0; k < 2; ++k)
        if (!pchie_metacognate_system_switch_hemisphere_pack(sys, sides[k], fpath[k], &e))
            return step_failed(err, "switch_hemisphere_pack", &e);

    /* 5. the mode record, last */
    char line[4096];
    const int w = snprintf(line, sizeof line,
                           "hemisphere mode recombinant: distinct parent packs under metacognate integration, each hemisphere reads for itself; left pack %s; right pack %s; metacognate pack %s",
                           left_pack, right_pack, meta_pack);
    if (w < 0 || (size_t)w >= sizeof line) {
        if (err)
            pchie_err_set(err, "the hemisphere mode record does not fit one line; the seating stands, the record does not");
        return false;
    }
    if (!seal_mode_record(sys, line, err)) return false;
    out->mode = PCHIE_PET_HEMI_MODE_RECOMBINANT;
    return true;
}