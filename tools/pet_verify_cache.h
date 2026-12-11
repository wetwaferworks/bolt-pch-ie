/* pet_verify_cache.h - the pet's verify cache (one plain-text file in the self folder), shared by
 * tools/pchie_pet.c and tests/test_pet_verify_cache.c. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PET_VERIFY_CACHE_H
#define PET_VERIFY_CACHE_H
#include "pchie_c/metacognate.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <direct.h>
static void pvc_mkdir(const char *d) { _mkdir(d); }
#else
#include <sys/stat.h>
static void pvc_mkdir(const char *d) { mkdir(d, 0700); }
#endif
/* ---- the verify cache: one plain-text file in the self folder ----
 * It remembers a pack that was streamed and verified, plus its file SHA-256, keyed by the
 * path, the size and the modification time in nanoseconds (mtime_ns). A later sitting reuses
 * it only while all three still match AND the pack's header still carries the verified
 * identity, and trust (pchie_metacognate_system_trust_verified) re-streams the body and
 * requires the recorded body digest to match; the journal records each reuse
 * (VERIFY_REUSED). A cache written before Dec 7, 2026 has a whole-second "mtime"
 * line instead, is not read, and the pack is verified in full once. A cache written before
 * the body digest was recorded (Dec 11, 2026) likewise lacks the body_sha256 line, is not
 * read, and the pack is verified in full once and the cache rewritten. --reverify ignores it. */
static bool cache_hex(const char *s, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned v = 0;
        if (sscanf(s + 2 * i, "%2x", &v) != 1) return false;
        out[i] = (uint8_t)v;
    }
    return true;
}
static bool cache_read(const char *file, pchie_pack_verify_memo *m, uint8_t fsha[32], char *when, size_t wl) {
    FILE *f = fopen(file, "rb");
    if (!f) return false;
    char line[1400], dig[80] = "", body[80] = "", sha[80] = "";
    memset(m, 0, sizeof *m);
    unsigned long long fb = 0, mt = 0, gen = 0, tb = 0;
    unsigned tens = 0;
    int bits = 0, got = 0;
    when[0] = '\0';
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "path ", 5)) {
            /* A path longer than the memo holds would be cut short and then match a different
             * file: such a cache is not used at all. */
            const int pn = snprintf(m->path, sizeof m->path, "%s", line + 5);
            if (pn < 0 || (size_t)pn >= sizeof m->path) {
                fclose(f);
                return false;
            }
            ++got;
        }
        else if (sscanf(line, "file_bytes %llu", &fb) == 1) ++got;
        else if (sscanf(line, "mtime_ns %llu", &mt) == 1) ++got;
        else if (sscanf(line, "generation %llx", &gen) == 1) ++got;
        else if (sscanf(line, "tensor_bytes %llu", &tb) == 1) ++got;
        else if (sscanf(line, "tensors %u", &tens) == 1) ++got;
        else if (sscanf(line, "bits %d", &bits) == 1) ++got;
        else if (sscanf(line, "identity %64s", dig) == 1) ++got;
        else if (sscanf(line, "body_sha256 %64s", body) == 1) ++got;
        else if (sscanf(line, "file_sha256 %64s", sha) == 1) ++got;
        else if (!strncmp(line, "verified ", 9)) {
            /* Display only (never a key): a date longer than the caller's buffer is cut short. */
            const int wn = snprintf(when, wl, "%s", line + 9);
            if (wn < 0) when[0] = '\0';
        }
    }
    fclose(f);
    if (got != 10 || strlen(dig) != 64 || strlen(body) != 64 || strlen(sha) != 64 || !cache_hex(dig, m->digest, 32) ||
        !cache_hex(body, m->body_digest, 32) || !cache_hex(sha, fsha, 32))
        return false;
    m->file_bytes = fb;
    m->mtime_ns = mt;
    m->generation = gen;
    m->total_bytes = tb;
    m->tensors = tens;
    m->bits = bits;
    m->valid = true;
    m->how = 2;
    /* Sealed in the journal (VERIFY_REUSED), so no date: the time the cache was written is
     * shown to the person (when) but is not part of the record (code review M2). */
    snprintf(m->where, sizeof m->where, "the verify cache %s", file);
    return true;
}
static bool cache_write(const char *file, const pchie_pack_verify_memo *m, const char *fhex) {
    char dh[65], bh[65];
    static const char d[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        dh[2 * i] = d[m->digest[i] >> 4];
        dh[2 * i + 1] = d[m->digest[i] & 15];
        bh[2 * i] = d[m->body_digest[i] >> 4];
        bh[2 * i + 1] = d[m->body_digest[i] & 15];
    }
    dh[64] = '\0';
    bh[64] = '\0';
    char when[64];
    time_t now = time(NULL);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S local time", localtime(&now));
    FILE *f = fopen(file, "wb");
    if (!f) {   /* a fresh self: its folder does not exist yet on the first sitting */
        char dir[1200]; snprintf(dir, sizeof dir, "%s", file);
        char *s1 = strrchr(dir, '/'), *s2 = strrchr(dir, '\\'); char *cut = s1 > s2 ? s1 : s2;
        if (cut) { *cut = '\0'; pvc_mkdir(dir); f = fopen(file, "wb"); }
    }
    if (!f) return false;
    fprintf(f, "Tensor Pets verify cache: this pack was streamed and verified end to end, and its file hashed.\n");
    fprintf(f, "path %s\nfile_bytes %llu\nmtime_ns %llu\ngeneration %016llx\ntensor_bytes %llu\ntensors %u\nbits %d\nidentity %s\nbody_sha256 %s\nfile_sha256 %s\nverified %s\n",
            m->path, (unsigned long long)m->file_bytes, (unsigned long long)m->mtime_ns, (unsigned long long)m->generation,
            (unsigned long long)m->total_bytes, m->tensors, m->bits, dh, bh, fhex, when);
    return fclose(f) == 0;
}
#endif
