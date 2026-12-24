/* Bolt PCHIE (C port) - P2 completed-experiment receipts (schema PCRC/1).
 * Implementation of include/pchie_c/receipt.h; the format is specified in
 * docs/Receipt-Schema-v1.md. Ed25519 is Monocypher 4.0.2 (third_party/monocypher/,
 * vendored byte-for-byte from the original PCH repository; see its UPSTREAM.md).
 * No existing format is changed and no established hash moves.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/receipt.h"
#include "pchie_c/anchor.h" /* ratchet chain file re-derivation */
#include "pchie_c/source_capture.h" /* C1-R01: PCSC/1 archive verification */
#include "pchie_c/common.h" /* pchie_hex */
#include "pchie_c/stream_auth.h" /* pchie_os_random_bytes */
#include "monocypher-ed25519.h"
#include "monocypher.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ---- small local helpers ---- */
static void put_u64be(uint8_t out[8], uint64_t v) { for (int i = 0; i < 8; ++i) out[i] = (uint8_t)(v >> (56 - 8 * i)); }
static void put_u32be(uint8_t out[4], uint32_t v) { for (int i = 0; i < 4; ++i) out[i] = (uint8_t)(v >> (24 - 8 * i)); }
static uint16_t rd_u16be(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t rd_u32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
/* Parse exactly nhex hex chars into out (nhex/2 bytes). False on bad input. */
static bool unhex_n(const char *hex, size_t nhex, uint8_t *out) {
    if (nhex % 2) return false;
    for (size_t i = 0; i < nhex / 2; ++i) {
        int hi = hexval((uint8_t)hex[2 * i]), lo = hexval((uint8_t)hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}
static bool read_whole_file(const char *path, uint8_t **out, size_t *n_out, size_t cap, const char **err) {
    FILE *f = fopen(path, "rb");
    if (!f) { if (err) *err = "cannot open file"; return false; }
    uint8_t *buf = (uint8_t *)malloc(cap + 1);
    if (!buf) { fclose(f); if (err) *err = "out of memory"; return false; }
    size_t n = fread(buf, 1, cap + 1, f);
    bool bad = ferror(f) != 0 || n > cap;
    fclose(f);
    if (bad) { free(buf); if (err) *err = "file too large or unreadable"; return false; }
    *out = buf;
    *n_out = n;
    return true;
}
static bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}
static void join_path(char *out, size_t cap, const char *dir, const char *name) {
    size_t dl = strlen(dir);
    const char *sep = (dl && dir[dl - 1] != '/') ? "/" : "";
    snprintf(out, cap, "%s%s%s", dir, sep, name);
}

/* ---- field registry (schema Section 1) ---- */
typedef struct { uint16_t tag; pchie_receipt_type type; const char *name; bool required; } rc_info;
static const rc_info RC_REGISTRY[] = {
    {PCHIE_RC_PROFILE, PCHIE_RT_STR, "PROFILE", true},
    {PCHIE_RC_RUN_ID, PCHIE_RT_STR, "RUN_ID", true},
    {PCHIE_RC_BRANCH_ID, PCHIE_RT_STR, "BRANCH_ID", true},
    {PCHIE_RC_MANIFEST_FULL_DIGEST, PCHIE_RT_SHA256, "MANIFEST_FULL_DIGEST", true},
    {PCHIE_RC_MANIFEST_CONFIG_DIGEST, PCHIE_RT_SHA256, "MANIFEST_CONFIG_DIGEST", true},
    {PCHIE_RC_JOURNAL_ID, PCHIE_RT_STR, "JOURNAL_ID", false},
    {PCHIE_RC_JOURNAL_GENESIS_HEAD, PCHIE_RT_SHA256, "JOURNAL_GENESIS_HEAD", false},
    {PCHIE_RC_TERMINAL_JOURNAL_HEAD, PCHIE_RT_SHA256, "TERMINAL_JOURNAL_HEAD", true},
    {PCHIE_RC_RECORD_COUNT, PCHIE_RT_U64, "RECORD_COUNT", true},
    {PCHIE_RC_COMPLETION_STATUS, PCHIE_RT_U32, "COMPLETION_STATUS", true},
    {PCHIE_RC_RESULT_DIGEST, PCHIE_RT_SHA256, "RESULT_DIGEST", true},
    {PCHIE_RC_RESULT_ID, PCHIE_RT_STR, "RESULT_ID", false},
    {PCHIE_RC_SIGNER_ROLE, PCHIE_RT_STR, "SIGNER_ROLE", true},
    {PCHIE_RC_KEY_ID, PCHIE_RT_STR, "KEY_ID", true},
    {PCHIE_RC_TRUST_POLICY_ID, PCHIE_RT_STR, "TRUST_POLICY_ID", true},
    {PCHIE_RC_SIGNED_UNIX_SECONDS, PCHIE_RT_U64, "SIGNED_UNIX_SECONDS", true},
    {PCHIE_RC_TRUST_POLICY_DIGEST, PCHIE_RT_SHA256, "TRUST_POLICY_DIGEST", false},
    {PCHIE_RC_CHAIN_MODE, PCHIE_RT_STR, "CHAIN_MODE", true},
};
static const rc_info *rc_find(uint16_t tag) {
    for (size_t i = 0; i < sizeof RC_REGISTRY / sizeof RC_REGISTRY[0]; ++i)
        if (RC_REGISTRY[i].tag == tag) return &RC_REGISTRY[i];
    return NULL;
}
static size_t rc_fixed_len(pchie_receipt_type t) {
    switch (t) {
        case PCHIE_RT_U64: return 8;
        case PCHIE_RT_U32: return 4;
        case PCHIE_RT_SHA256: return 32;
        default: return 0;
    }
}
static size_t rc_max_len(pchie_receipt_type t) {
    size_t fixed = rc_fixed_len(t);
    if (fixed) return fixed;
    return t == PCHIE_RT_STR ? PCHIE_RECEIPT_MAX_STR : PCHIE_RECEIPT_MAX_BYTES;
}

bool pchie_receipt_field_info(uint16_t tag, pchie_receipt_type *type, const char **name) {
    const rc_info *f = rc_find(tag);
    if (!f) return false;
    if (type) *type = f->type;
    if (name) *name = f->name;
    return true;
}
const char *pchie_receipt_field_name(uint16_t tag) {
    const rc_info *f = rc_find(tag);
    return f ? f->name : "?";
}

void pchie_receipt_init(pchie_receipt *r) { memset(r, 0, sizeof *r); }
void pchie_receipt_free(pchie_receipt *r) {
    for (size_t i = 0; i < r->n; ++i) free(r->fields[i].data);
    free(r->fields);
    memset(r, 0, sizeof *r);
}

const pchie_receipt_field *pchie_receipt_get(const pchie_receipt *r, uint16_t tag) {
    size_t lo = 0, hi = r->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (r->fields[mid].tag < tag) lo = mid + 1;
        else if (r->fields[mid].tag > tag) hi = mid;
        else return &r->fields[mid];
    }
    return NULL;
}

static bool rc_set_bytes(pchie_receipt *r, uint16_t tag, const void *data, size_t len, const char **err) {
    const rc_info *info = rc_find(tag);
    if (!info) { if (err) *err = "receipt: unknown field tag"; return false; }
    size_t fixed = rc_fixed_len(info->type);
    if (fixed && len != fixed) { if (err) *err = "receipt: fixed-size field with wrong length"; return false; }
    if (len > rc_max_len(info->type)) { if (err) *err = "receipt: field payload too large"; return false; }
    if (info->type == PCHIE_RT_STR && len && memchr(data, '\0', len)) { if (err) *err = "receipt: string field with embedded NUL"; return false; }
    if (r->n >= PCHIE_RECEIPT_MAX_FIELDS) { if (err) *err = "receipt: too many fields"; return false; }
    size_t pos = 0;
    while (pos < r->n && r->fields[pos].tag < tag) ++pos;
    if (pos < r->n && r->fields[pos].tag == tag) { if (err) *err = "receipt: duplicate field tag"; return false; }
    uint8_t *copy = NULL;
    if (len) {
        copy = (uint8_t *)malloc(len);
        if (!copy) { r->oom = true; if (err) *err = "receipt: out of memory"; return false; }
        memcpy(copy, data, len);
    }
    if (r->n == r->cap) {
        size_t ncap = r->cap ? r->cap * 2 : 16;
        pchie_receipt_field *nf = (pchie_receipt_field *)realloc(r->fields, ncap * sizeof *nf);
        if (!nf) { free(copy); r->oom = true; if (err) *err = "receipt: out of memory"; return false; }
        r->fields = nf; r->cap = ncap;
    }
    memmove(&r->fields[pos + 1], &r->fields[pos], (r->n - pos) * sizeof *r->fields);
    r->fields[pos].tag = tag;
    r->fields[pos].type = info->type;
    r->fields[pos].data = copy;
    r->fields[pos].len = len;
    ++r->n;
    return true;
}
bool pchie_receipt_set_str(pchie_receipt *r, uint16_t tag, const char *s, const char **err) {
    if (!s) { if (err) *err = "receipt: NULL string"; return false; }
    return rc_set_bytes(r, tag, s, strlen(s), err);
}
bool pchie_receipt_set_bytes(pchie_receipt *r, uint16_t tag, const void *data, size_t len, const char **err) {
    if (!data && len) { if (err) *err = "receipt: NULL bytes"; return false; }
    return rc_set_bytes(r, tag, data, len, err);
}
bool pchie_receipt_set_u64(pchie_receipt *r, uint16_t tag, uint64_t v, const char **err) {
    uint8_t b[8]; put_u64be(b, v);
    return rc_set_bytes(r, tag, b, 8, err);
}
bool pchie_receipt_set_u32(pchie_receipt *r, uint16_t tag, uint32_t v, const char **err) {
    uint8_t b[4]; put_u32be(b, v);
    return rc_set_bytes(r, tag, b, 4, err);
}
bool pchie_receipt_set_sha256(pchie_receipt *r, uint16_t tag, const uint8_t digest[32], const char **err) {
    return rc_set_bytes(r, tag, digest, 32, err);
}
bool pchie_receipt_get_u64(const pchie_receipt *r, uint16_t tag, uint64_t *out) {
    const pchie_receipt_field *f = pchie_receipt_get(r, tag);
    if (!f || f->type != PCHIE_RT_U64 || f->len != 8) return false;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | f->data[i];
    if (out) *out = v;
    return true;
}
bool pchie_receipt_get_u32(const pchie_receipt *r, uint16_t tag, uint32_t *out) {
    const pchie_receipt_field *f = pchie_receipt_get(r, tag);
    if (!f || f->type != PCHIE_RT_U32 || f->len != 4) return false;
    if (out) *out = rd_u32be(f->data);
    return true;
}
bool pchie_receipt_get_str(const pchie_receipt *r, uint16_t tag, const char **out, size_t *len) {
    const pchie_receipt_field *f = pchie_receipt_get(r, tag);
    if (!f || f->type != PCHIE_RT_STR) return false;
    if (out) *out = (const char *)f->data;
    if (len) *len = f->len;
    return true;
}
bool pchie_receipt_get_sha256(const pchie_receipt *r, uint16_t tag, uint8_t out[32]) {
    const pchie_receipt_field *f = pchie_receipt_get(r, tag);
    if (!f || f->type != PCHIE_RT_SHA256 || f->len != 32) return false;
    memcpy(out, f->data, 32);
    return true;
}

bool pchie_receipt_serialize(const pchie_receipt *r, pchie_bytebuf *out, const char **err) {
    if (r->n == 0 || r->n > PCHIE_RECEIPT_MAX_FIELDS) { if (err) *err = "receipt: no fields to serialize"; return false; }
    pchie_bytes_put(out, "PCRC", 4);
    uint8_t hdr[2];
    hdr[0] = (uint8_t)(PCHIE_RECEIPT_VERSION >> 8); hdr[1] = (uint8_t)PCHIE_RECEIPT_VERSION;
    pchie_bytes_put(out, hdr, 2);
    hdr[0] = (uint8_t)(r->n >> 8); hdr[1] = (uint8_t)r->n;
    pchie_bytes_put(out, hdr, 2);
    for (size_t i = 0; i < r->n; ++i) {
        const pchie_receipt_field *f = &r->fields[i];
        uint8_t th[6];
        th[0] = (uint8_t)(f->tag >> 8); th[1] = (uint8_t)f->tag;
        put_u32be(th + 2, (uint32_t)f->len);
        pchie_bytes_put(out, th, 6);
        if (f->len) pchie_bytes_put(out, f->data, f->len);
    }
    if (out->oom) { if (err) *err = "receipt: out of memory"; return false; }
    return true;
}

bool pchie_receipt_parse(const uint8_t *bytes, size_t n, pchie_receipt *out, const char **err) {
    pchie_receipt_init(out);
    if (n < 8) { if (err) *err = "receipt: shorter than the header"; return false; }
    if (memcmp(bytes, "PCRC", 4) != 0) { if (err) *err = "receipt: bad magic"; return false; }
    if (rd_u16be(bytes + 4) != PCHIE_RECEIPT_VERSION) { if (err) *err = "receipt: unsupported format version"; return false; }
    uint16_t count = rd_u16be(bytes + 6);
    if (count == 0 || count > PCHIE_RECEIPT_MAX_FIELDS) { if (err) *err = "receipt: field count out of bounds"; return false; }
    size_t pos = 8;
    uint16_t prev = 0;
    for (uint16_t i = 0; i < count; ++i) {
        if (n - pos < 6) { if (err) *err = "receipt: truncated field header"; goto fail; }
        uint16_t tag = rd_u16be(bytes + pos);
        uint32_t len = rd_u32be(bytes + pos + 2);
        pos += 6;
        if (tag <= prev && i > 0) { if (err) *err = "receipt: tags not strictly ascending"; goto fail; }
        prev = tag;
        const rc_info *info = rc_find(tag);
        if (!info) { if (err) *err = "receipt: unknown field tag"; goto fail; }
        if (len > rc_max_len(info->type)) { if (err) *err = "receipt: field payload too large"; goto fail; }
        size_t fixed = rc_fixed_len(info->type);
        if (fixed && len != fixed) { if (err) *err = "receipt: fixed-size field with wrong length"; goto fail; }
        if (n - pos < len) { if (err) *err = "receipt: truncated field payload"; goto fail; }
        if (!rc_set_bytes(out, tag, bytes + pos, len, err)) goto fail;
        pos += len;
    }
    if (pos != n) { if (err) *err = "receipt: trailing bytes after the last field"; goto fail; }
    return true;
fail:
    pchie_receipt_free(out);
    return false;
}

bool pchie_receipt_digest(const pchie_receipt *r, uint8_t out[32], const char **err) {
    pchie_bytebuf b; pchie_bytes_init(&b);
    if (!pchie_receipt_serialize(r, &b, err)) { pchie_bytes_free(&b); return false; }
    pchie_sha256(b.p, b.n, out);
    pchie_bytes_free(&b);
    return true;
}

bool pchie_receipt_check_complete(const pchie_receipt *r, const char **err) {
    for (size_t i = 0; i < sizeof RC_REGISTRY / sizeof RC_REGISTRY[0]; ++i) {
        if (!RC_REGISTRY[i].required) continue;
        if (!pchie_receipt_get(r, RC_REGISTRY[i].tag)) {
            if (err) *err = RC_REGISTRY[i].name;
            return false;
        }
    }
    bool jid = pchie_receipt_get(r, PCHIE_RC_JOURNAL_ID) != NULL;
    bool jgh = pchie_receipt_get(r, PCHIE_RC_JOURNAL_GENESIS_HEAD) != NULL;
    if (jid != jgh) { if (err) *err = "journal binding pair incomplete (JOURNAL_ID and JOURNAL_GENESIS_HEAD travel together)"; return false; }
    uint32_t status = 0;
    if (!pchie_receipt_get_u32(r, PCHIE_RC_COMPLETION_STATUS, &status) ||
        status < PCHIE_RC_STATUS_CLEAN || status > PCHIE_RC_STATUS_INCOMPLETE) {
        if (err) *err = "COMPLETION_STATUS out of range";
        return false;
    }
    const char *kid = NULL; size_t kid_len = 0;
    if (!pchie_receipt_get_str(r, PCHIE_RC_KEY_ID, &kid, &kid_len) || kid_len != 16) {
        if (err) *err = "KEY_ID is not 16 hex characters";
        return false;
    }
    for (size_t i = 0; i < 16; ++i) {
        char c = kid[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { if (err) *err = "KEY_ID is not lowercase hex"; return false; }
    }
    return true;
}

/* ---- signing payload (schema Section 2) ---- */
static void payload_lp(pchie_bytebuf *b, const pchie_receipt *r, uint16_t tag) {
    const pchie_receipt_field *f = pchie_receipt_get(r, tag);
    uint32_t len = f ? (uint32_t)f->len : 0;
    uint8_t lh[4]; put_u32be(lh, len);
    pchie_bytes_put(b, lh, 4);
    if (f && f->len) pchie_bytes_put(b, f->data, f->len);
}
static void payload_raw32(pchie_bytebuf *b, const pchie_receipt *r, uint16_t tag) {
    const pchie_receipt_field *f = pchie_receipt_get(r, tag);
    uint8_t zeros[32] = {0};
    if (f && f->len == 32) pchie_bytes_put(b, f->data, 32);
    else pchie_bytes_put(b, zeros, 32);
}
bool pchie_receipt_signing_payload(const pchie_receipt *r, pchie_bytebuf *out, const char **err) {
    static const uint8_t magic[16] = {'P', 'C', 'R', 'C', '-', 'S', 'I', 'G', '/', '1', 0, 0, 0, 0, 0, 0};
    pchie_bytes_put(out, magic, 16);
    uint8_t v[2];
    v[0] = 0; v[1] = 1; /* payload version */
    pchie_bytes_put(out, v, 2);
    v[0] = 0; v[1] = 1; /* algorithm 1 = Ed25519 */
    pchie_bytes_put(out, v, 2);
    payload_lp(out, r, PCHIE_RC_PROFILE);
    payload_lp(out, r, PCHIE_RC_RUN_ID);
    payload_lp(out, r, PCHIE_RC_BRANCH_ID);
    payload_raw32(out, r, PCHIE_RC_MANIFEST_FULL_DIGEST);
    payload_raw32(out, r, PCHIE_RC_TERMINAL_JOURNAL_HEAD);
    uint64_t count = 0; pchie_receipt_get_u64(r, PCHIE_RC_RECORD_COUNT, &count);
    uint8_t nb[8]; put_u64be(nb, count);
    pchie_bytes_put(out, nb, 8);
    uint32_t status = 0; pchie_receipt_get_u32(r, PCHIE_RC_COMPLETION_STATUS, &status);
    uint8_t sb[4]; put_u32be(sb, status);
    pchie_bytes_put(out, sb, 4);
    payload_raw32(out, r, PCHIE_RC_RESULT_DIGEST);
    payload_lp(out, r, PCHIE_RC_SIGNER_ROLE);
    payload_lp(out, r, PCHIE_RC_KEY_ID);
    /* C1 (C1-A04): when the receipt binds a trust-policy digest, the digest joins the signed
     * payload, appended after KEY_ID. Receipts without the field produce exactly the P2
     * payload, byte for byte; presence is self-describing because the payload is always
     * rebuilt from the parsed fields. */
    if (pchie_receipt_get(r, PCHIE_RC_TRUST_POLICY_DIGEST)) payload_raw32(out, r, PCHIE_RC_TRUST_POLICY_DIGEST);
    if (out->oom) { if (err) *err = "receipt: out of memory"; return false; }
    return true;
}

/* ---- Ed25519 keys (Monocypher) ---- */
void pchie_ed_key_id(const uint8_t pub[32], char out[17]) {
    uint8_t h[32];
    pchie_sha256(pub, 32, h);
    pchie_hex(h, 8, out); /* first 8 bytes = first 16 hex */
    out[16] = 0;
}
bool pchie_ed_key_from_seed(pchie_ed_key *k, const uint8_t seed[32]) {
    memset(k, 0, sizeof *k);
    memcpy(k->seed, seed, 32);
    crypto_ed25519_key_pair(k->secret, k->pub, (uint8_t *)seed); /* Monocypher's header omits const; the seed is not modified */
    pchie_ed_key_id(k->pub, k->key_id);
    return true;
}
bool pchie_ed_key_generate(pchie_ed_key *k, const char **err) {
    uint8_t seed[32];
    if (!pchie_os_random_bytes(seed, 32)) { if (err) *err = "keygen: OS randomness unavailable"; return false; }
    bool ok = pchie_ed_key_from_seed(k, seed);
    pchie_wipe(seed, sizeof seed);
    return ok;
}
void pchie_ed_key_free(pchie_ed_key *k) { pchie_wipe(k, sizeof *k); }
bool pchie_ed_sign(const pchie_ed_key *k, const uint8_t *msg, size_t n, uint8_t sig[64]) {
    crypto_ed25519_sign(sig, k->secret, msg, n);
    return true;
}
bool pchie_ed_verify(const uint8_t pub[32], const uint8_t *msg, size_t n, const uint8_t sig[64]) {
    return crypto_ed25519_check(sig, pub, msg, n) == 0;
}

/* Key file IO. Format (schema Section 4):
 *   pchie-ed25519-key/1        (secret)  or  pchie-ed25519-pub/1  (public only)
 *   role: <role>
 *   key_id: <16 hex>
 *   public: <64 hex>
 *   seed: <64 hex>             (secret file only)
 */
static bool write_text_excl(const char *path, const char *text, bool secret, const char **err) {
#ifndef _WIN32
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, secret ? 0600 : 0644);
    if (fd < 0) { if (err) *err = "key file: cannot create (exists or bad path)"; return false; }
    size_t n = strlen(text), off = 0;
    while (off < n) {
        ssize_t w = write(fd, text + off, n - off);
        if (w <= 0) { close(fd); if (err) *err = "key file: write failed"; return false; }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) { /* best effort on exotic filesystems */ }
    if (close(fd) != 0) { if (err) *err = "key file: close failed"; return false; }
    return true;
#else
    FILE *f = fopen(path, "wx");
    if (!f) { if (err) *err = "key file: cannot create (exists or bad path)"; return false; }
    bool ok = fputs(text, f) >= 0 && fclose(f) == 0;
    if (!ok && err) *err = "key file: write failed";
    return ok;
#endif
}
bool pchie_ed_key_write(const char *path, const pchie_ed_key *k, const char *role, const char **err) {
    char pub_hex[65], seed_hex[65], text[512];
    pchie_hex(k->pub, 32, pub_hex);
    pchie_hex(k->seed, 32, seed_hex);
    snprintf(text, sizeof text, "pchie-ed25519-key/1\nrole: %s\nkey_id: %s\npublic: %s\nseed: %s\n",
             role, k->key_id, pub_hex, seed_hex);
    bool ok = write_text_excl(path, text, true, err);
    pchie_wipe(seed_hex, sizeof seed_hex);
    pchie_wipe(text, sizeof text);
    return ok;
}
bool pchie_ed_pub_write(const char *path, const uint8_t pub[32], const char *role, const char **err) {
    char pub_hex[65], kid[17], text[384];
    pchie_hex(pub, 32, pub_hex);
    pchie_ed_key_id(pub, kid);
    snprintf(text, sizeof text, "pchie-ed25519-pub/1\nrole: %s\nkey_id: %s\npublic: %s\n", role, kid, pub_hex);
    return write_text_excl(path, text, false, err);
}
/* Extract the value of a "name: value" line; false when absent. */
static bool kv_line(const char *text, const char *name, char *out, size_t cap) {
    size_t nl = strlen(name);
    const char *p = text;
    while (p && *p) {
        if (strncmp(p, name, nl) == 0 && p[nl] == ':' && p[nl + 1] == ' ') {
            const char *v = p + nl + 2;
            const char *e = strchr(v, '\n');
            size_t n = e ? (size_t)(e - v) : strlen(v);
            if (n >= cap) return false;
            memcpy(out, v, n);
            out[n] = 0;
            return true;
        }
        p = strchr(p, '\n');
        if (p) ++p;
    }
    return false;
}
static bool read_key_file(const char *path, bool want_secret, pchie_ed_key *k, uint8_t pub_only[32],
                          char *role_out, size_t role_cap, const char **err) {
    uint8_t *raw = NULL; size_t n = 0;
    if (!read_whole_file(path, &raw, &n, 4096, err)) return false;
    char *text = (char *)raw;
    if (n == 4096) { free(raw); if (err) *err = "key file: too large"; return false; }
    text[n] = 0; /* buffer was allocated cap+1 */
    const char *magic = want_secret ? "pchie-ed25519-key/1\n" : "pchie-ed25519-pub/1\n";
    bool ok = false;
    char role[64] = "", kid[32] = "", pub_hex[80] = "", seed_hex[80] = "";
    uint8_t pub[32];
    if (strncmp(text, magic, strlen(magic)) != 0) { if (err) *err = "key file: bad header"; goto done; }
    if (!kv_line(text, "role", role, sizeof role) || !kv_line(text, "key_id", kid, sizeof kid) ||
        !kv_line(text, "public", pub_hex, sizeof pub_hex) || strlen(pub_hex) != 64 || !unhex_n(pub_hex, 64, pub)) {
        if (err) *err = "key file: malformed fields";
        goto done;
    }
    {
        char want_kid[17];
        pchie_ed_key_id(pub, want_kid);
        if (strcmp(kid, want_kid) != 0) { if (err) *err = "key file: key_id does not match the public key"; goto done; }
    }
    if (want_secret) {
        uint8_t seed[32];
        if (!kv_line(text, "seed", seed_hex, sizeof seed_hex) || strlen(seed_hex) != 64 || !unhex_n(seed_hex, 64, seed)) {
            if (err) *err = "key file: malformed seed";
            pchie_wipe(seed, sizeof seed);
            goto done;
        }
        pchie_ed_key_from_seed(k, seed);
        pchie_wipe(seed, sizeof seed);
        if (memcmp(k->pub, pub, 32) != 0) { if (err) *err = "key file: seed does not derive the stated public key"; goto done; }
    } else if (pub_only) {
        memcpy(pub_only, pub, 32);
    }
    if (role_out && role_cap) snprintf(role_out, role_cap, "%s", role);
    ok = true;
done:
    pchie_wipe(raw, n);
    free(raw);
    return ok;
}
bool pchie_ed_key_read(const char *path, pchie_ed_key *k, char *role_out, size_t role_cap, const char **err) {
    return read_key_file(path, true, k, NULL, role_out, role_cap, err);
}
bool pchie_ed_pub_read(const char *path, uint8_t pub[32], char *role_out, size_t role_cap, const char **err) {
    return read_key_file(path, false, NULL, pub, role_out, role_cap, err);
}

/* ---- trust policy (schema Section 4) ----
 * Grammar (one directive per line; blank lines and lines starting with '#'
 * are ignored; anything else unknown is a parse error):
 *   pchie-trust/1
 *   policy-id: <id>
 *   key: id=<16hex> role=<role> pub=<64hex> status=<active|revoked> [valid-from=<u64>] [valid-to=<u64>]
 *   require: profile=<profile> role=<role>
 */
void pchie_trust_policy_free(pchie_trust_policy *p) {
    free(p->keys);
    free(p->reqs);
    memset(p, 0, sizeof *p);
}
const pchie_trust_key *pchie_trust_find(const pchie_trust_policy *p, const char *key_id) {
    for (size_t i = 0; i < p->nkeys; ++i)
        if (strcmp(p->keys[i].key_id, key_id) == 0) return &p->keys[i];
    return NULL;
}
const char *pchie_trust_required_role(const pchie_trust_policy *p, const char *profile) {
    for (size_t i = 0; i < p->nreqs; ++i)
        if (strcmp(p->reqs[i].profile, profile) == 0) return p->reqs[i].role;
    return NULL;
}
static int cmp_trust_key_ptr(const void *a, const void *b) {
    return strcmp((*(const pchie_trust_key *const *)a)->key_id, (*(const pchie_trust_key *const *)b)->key_id);
}
static int cmp_trust_req_ptr(const void *a, const void *b) {
    return strcmp((*(const pchie_trust_require *const *)a)->profile, (*(const pchie_trust_require *const *)b)->profile);
}
bool pchie_trust_policy_digest(const pchie_trust_policy *p, uint8_t out[32]) {
    const pchie_trust_key **ks = NULL;
    const pchie_trust_require **rs = NULL;
    if (p->nkeys) {
        ks = (const pchie_trust_key **)malloc(p->nkeys * sizeof *ks);
        if (!ks) return false;
        for (size_t i = 0; i < p->nkeys; ++i) ks[i] = &p->keys[i];
        qsort(ks, p->nkeys, sizeof *ks, cmp_trust_key_ptr);
    }
    if (p->nreqs) {
        rs = (const pchie_trust_require **)malloc(p->nreqs * sizeof *rs);
        if (!rs) { free(ks); return false; }
        for (size_t i = 0; i < p->nreqs; ++i) rs[i] = &p->reqs[i];
        qsort(rs, p->nreqs, sizeof *rs, cmp_trust_req_ptr);
    }
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_str(&b, "pchie-trust-digest/1");
    pchie_bytes_put_lp(&b, p->policy_id);
    uint8_t nb[8];
    put_u32be(nb, (uint32_t)p->nkeys);
    pchie_bytes_put(&b, nb, 4);
    for (size_t i = 0; i < p->nkeys; ++i) {
        pchie_bytes_put_lp(&b, ks[i]->key_id);
        pchie_bytes_put_lp(&b, ks[i]->role);
        pchie_bytes_put(&b, ks[i]->pub, 32);
        pchie_bytes_put_u8(&b, ks[i]->revoked ? 1 : 0);
        put_u64be(nb, ks[i]->valid_from);
        pchie_bytes_put(&b, nb, 8);
        put_u64be(nb, ks[i]->valid_to);
        pchie_bytes_put(&b, nb, 8);
    }
    put_u32be(nb, (uint32_t)p->nreqs);
    pchie_bytes_put(&b, nb, 4);
    for (size_t i = 0; i < p->nreqs; ++i) {
        pchie_bytes_put_lp(&b, rs[i]->profile);
        pchie_bytes_put_lp(&b, rs[i]->role);
    }
    free(ks);
    free(rs);
    if (b.oom) {
        pchie_bytes_free(&b);
        return false;
    }
    pchie_sha256(b.p, b.n, out);
    pchie_bytes_free(&b);
    return true;
}
static bool tp_push_key(pchie_trust_policy *p, const pchie_trust_key *k) {
    if (p->nkeys == p->capkeys) {
        size_t nc = p->capkeys ? p->capkeys * 2 : 8;
        pchie_trust_key *nk = (pchie_trust_key *)realloc(p->keys, nc * sizeof *nk);
        if (!nk) return false;
        p->keys = nk; p->capkeys = nc;
    }
    p->keys[p->nkeys++] = *k;
    return true;
}
static bool tp_push_req(pchie_trust_policy *p, const pchie_trust_require *r) {
    if (p->nreqs == p->capreqs) {
        size_t nc = p->capreqs ? p->capreqs * 2 : 8;
        pchie_trust_require *nr = (pchie_trust_require *)realloc(p->reqs, nc * sizeof *nr);
        if (!nr) return false;
        p->reqs = nr; p->capreqs = nc;
    }
    p->reqs[p->nreqs++] = *r;
    return true;
}
/* Fetch token "name=value" from a space-separated token list line. */
static bool tok_val(const char *line, const char *name, char *out, size_t cap) {
    size_t nl = strlen(name);
    const char *p = line;
    while (p && *p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (strncmp(p, name, nl) == 0 && p[nl] == '=') {
            const char *v = p + nl + 1;
            size_t n = 0;
            while (v[n] && v[n] != ' ' && v[n] != '\t' && v[n] != '\r' && v[n] != '\n') ++n;
            if (n == 0 || n >= cap) return false;
            memcpy(out, v, n);
            out[n] = 0;
            return true;
        }
        while (*p && *p != ' ' && *p != '\t') ++p;
    }
    return false;
}
static bool parse_u64_strict(const char *s, uint64_t *out) {
    if (!s || !*s) return false;
    uint64_t v = 0;
    for (const char *p = s; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        /* Fix run 2026-12-22 (review L1): the old wrap check (nv < v) missed wraps
         * whose result still exceeds v; check before the multiply instead. */
        const uint64_t d = (uint64_t)(*p - '0');
        if (v > (UINT64_MAX - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}
bool pchie_trust_policy_parse(const char *text, pchie_trust_policy *out, const char **err) {
    memset(out, 0, sizeof *out);
    bool saw_header = false, saw_id = false;
    const char *p = text;
    char line[1024];
    while (p && *p) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n >= sizeof line) { if (err) *err = "trust policy: line too long"; goto fail; }
        memcpy(line, p, n);
        line[n] = 0;
        if (n && line[n - 1] == '\r') line[n - 1] = 0;
        p = e ? e + 1 : NULL;
        if (!line[0] || line[0] == '#') continue;
        if (!saw_header) {
            if (strcmp(line, "pchie-trust/1") != 0) { if (err) *err = "trust policy: bad header"; goto fail; }
            saw_header = true;
            continue;
        }
        if (strncmp(line, "policy-id: ", 11) == 0) {
            if (saw_id) { if (err) *err = "trust policy: duplicate policy-id"; goto fail; }
            if (strlen(line + 11) >= sizeof out->policy_id) { if (err) *err = "trust policy: policy-id too long"; goto fail; }
            memcpy(out->policy_id, line + 11, strlen(line + 11) + 1);
            saw_id = true;
            continue;
        }
        if (strncmp(line, "key: ", 5) == 0) {
            pchie_trust_key k;
            memset(&k, 0, sizeof k);
            char id[32] = "", role[32] = "", pub[80] = "", status[16] = "", vf[24] = "", vt[24] = "";
            if (!tok_val(line + 5, "id", id, sizeof id) || strlen(id) != 16 ||
                !tok_val(line + 5, "role", role, sizeof role) ||
                !tok_val(line + 5, "pub", pub, sizeof pub) || strlen(pub) != 64 || !unhex_n(pub, 64, k.pub) ||
                !tok_val(line + 5, "status", status, sizeof status)) {
                if (err) *err = "trust policy: malformed key line";
                goto fail;
            }
            for (size_t i = 0; i < 16; ++i) {
                char c = id[i];
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { if (err) *err = "trust policy: key id is not lowercase hex"; goto fail; }
            }
            {
                char want[17];
                pchie_ed_key_id(k.pub, want);
                if (strcmp(id, want) != 0) { if (err) *err = "trust policy: key id does not match its public key"; goto fail; }
            }
            if (strcmp(status, "active") == 0) k.revoked = false;
            else if (strcmp(status, "revoked") == 0) k.revoked = true;
            else { if (err) *err = "trust policy: key status must be active or revoked"; goto fail; }
            if (tok_val(line + 5, "valid-from", vf, sizeof vf) && !parse_u64_strict(vf, &k.valid_from)) {
                if (err) *err = "trust policy: bad valid-from";
                goto fail;
            }
            if (tok_val(line + 5, "valid-to", vt, sizeof vt) && !parse_u64_strict(vt, &k.valid_to)) {
                if (err) *err = "trust policy: bad valid-to";
                goto fail;
            }
            snprintf(k.key_id, sizeof k.key_id, "%s", id);
            snprintf(k.role, sizeof k.role, "%s", role);
            if (pchie_trust_find(out, k.key_id)) { if (err) *err = "trust policy: duplicate key id"; goto fail; }
            if (!tp_push_key(out, &k)) { if (err) *err = "trust policy: out of memory"; goto fail; }
            continue;
        }
        if (strncmp(line, "require: ", 9) == 0) {
            pchie_trust_require rq;
            memset(&rq, 0, sizeof rq);
            char profile[64] = "", role[32] = "";
            if (!tok_val(line + 9, "profile", profile, sizeof profile) ||
                !tok_val(line + 9, "role", role, sizeof role)) {
                if (err) *err = "trust policy: malformed require line";
                goto fail;
            }
            snprintf(rq.profile, sizeof rq.profile, "%s", profile);
            snprintf(rq.role, sizeof rq.role, "%s", role);
            if (pchie_trust_required_role(out, rq.profile)) { if (err) *err = "trust policy: duplicate require for a profile"; goto fail; }
            if (!tp_push_req(out, &rq)) { if (err) *err = "trust policy: out of memory"; goto fail; }
            continue;
        }
        if (err) *err = "trust policy: unknown line";
        goto fail;
    }
    if (!saw_header) { if (err) *err = "trust policy: empty"; goto fail; }
    if (!saw_id) { if (err) *err = "trust policy: missing policy-id"; goto fail; }
    return true;
fail:
    pchie_trust_policy_free(out);
    return false;
}
bool pchie_trust_policy_read_file(const char *path, pchie_trust_policy *out, const char **err) {
    uint8_t *raw = NULL; size_t n = 0;
    if (!read_whole_file(path, &raw, &n, 65536, err)) return false;
    char *text = (char *)raw;
    text[n] = 0;
    bool ok = pchie_trust_policy_parse(text, out, err);
    free(raw);
    return ok;
}

/* ---- journal analysis ---- */
/* Minimal reader for the chain file's own line format: a tag token followed by
 * |key=value fields. Mirrors the writer's format; the authoritative validation
 * is pchie_rederive_ratchet_chain, this reader only locates the genesis fields
 * and the kind-255 binding entry. */
#define JA_MAXKV 16
typedef struct { char tag[32]; char keys[JA_MAXKV][48]; char vals[JA_MAXKV][600]; size_t n; } ja_line;
static bool ja_parse_line(const char *line, ja_line *out) {
    memset(out, 0, sizeof *out);
    const char *bar = strchr(line, '|');
    size_t tl = bar ? (size_t)(bar - line) : strlen(line);
    if (tl >= sizeof out->tag) return false;
    memcpy(out->tag, line, tl);
    out->tag[tl] = 0;
    const char *p = bar ? bar + 1 : NULL;
    while (p && *p) {
        const char *nb = strchr(p, '|');
        size_t fl = nb ? (size_t)(nb - p) : strlen(p);
        const char *eq = memchr(p, '=', fl);
        if (!eq) return false;
        size_t kl = (size_t)(eq - p), vl = fl - kl - 1;
        if (out->n >= JA_MAXKV || kl >= 48 || vl >= 600) return false;
        memcpy(out->keys[out->n], p, kl);
        out->keys[out->n][kl] = 0;
        memcpy(out->vals[out->n], eq + 1, vl);
        out->vals[out->n][vl] = 0;
        ++out->n;
        p = nb ? nb + 1 : NULL;
    }
    return true;
}
static const char *ja_get(const ja_line *l, const char *key) {
    for (size_t i = 0; i < l->n; ++i)
        if (strcmp(l->keys[i], key) == 0) return l->vals[i];
    return NULL;
}
bool pchie_receipt_analyze_journal(const char *chainfile, const uint8_t *salt, size_t salt_len, bool have_salt,
                                   const uint8_t manifest_digest[32], pchie_journal_analysis *out, const char **err) {
    memset(out, 0, sizeof *out);
    FILE *f = fopen(chainfile, "rb");
    if (!f) { if (err) *err = "journal: cannot open chain file"; return false; }
    char **lines = NULL; size_t nl = 0, capl = 0;
    char *line = NULL; size_t cap = 0; ssize_t gn;
    while ((gn = getline(&line, &cap, f)) >= 0) {
        if (gn && line[gn - 1] == '\n') line[gn - 1] = 0;
        size_t L = strlen(line);
        if (L && line[L - 1] == '\r') line[L - 1] = 0;
        if (!line[0]) continue;
        if (nl == capl) {
            capl = capl ? capl * 2 : 32;
            char **np = (char **)realloc(lines, capl * sizeof *np);
            if (!np) { fclose(f); free(line); for (size_t i = 0; i < nl; ++i) free(lines[i]); free(lines); if (err) *err = "journal: out of memory"; return false; }
            lines = np;
        }
        lines[nl++] = strdup(line);
    }
    free(line);
    fclose(f);
    bool ok = false;
    if (nl < 2 || strcmp(lines[0], PCHIE_RATCHET_FILE_TAG) != 0) { if (err) *err = "journal: not a ratchet chain file"; goto done; }
    ja_line gen_line;
    if (!ja_parse_line(lines[1], &gen_line) || strcmp(gen_line.tag, "genesis") != 0) {
        if (err) *err = "journal: malformed genesis line";
        goto done;
    }
    const char *generation = ja_get(&gen_line, "generation");
    const char *run_id = ja_get(&gen_line, "run_id");
    const char *harness = ja_get(&gen_line, "harness");
    const char *wh = ja_get(&gen_line, "weights_sha256");
    if (!generation || !run_id || !harness || !wh || strlen(wh) != 64) { if (err) *err = "journal: genesis field missing"; goto done; }
    snprintf(out->generation, sizeof out->generation, "%s", generation);
    snprintf(out->genesis_run_id, sizeof out->genesis_run_id, "%s", run_id);
    pchie_ratchet_genesis gen;
    pchie_ratchet_genesis_init(&gen);
    gen.generation = generation;
    gen.run_id = run_id;
    gen.harness_version = harness;
    if (!unhex_n(wh, 64, gen.weights_sha256)) { if (err) *err = "journal: bad genesis weights hash"; goto done; }
    gen.weights_len = 32;
    if (strcmp(generation, PCHIE_RATCHET_SALTED_GENERATION_ID) == 0) {
        out->salted = true;
        if (!have_salt) {
            out->salt_missing = true;
            snprintf(out->error, sizeof out->error, "salted journal: the salt is required to re-derive this chain");
            ok = true; /* analysis ran; the verdict is UNVERIFIED, not a parse failure */
            goto done;
        }
        if (!pchie_ratchet_genesis_with_secret_salt(&gen, salt, salt_len)) { if (err) *err = "journal: bad salt"; goto done; }
        uint8_t sc[32]; char sch[65];
        if (!pchie_ratchet_salt_commitment(&gen, sc)) { if (err) *err = "journal: salt commitment failed"; goto done; }
        pchie_hex(sc, 32, sch);
        const char *want = ja_get(&gen_line, "salt_commitment");
        if (!want || strcmp(sch, want) != 0) {
            snprintf(out->error, sizeof out->error, "salted journal: the salt does not match the chain's salt commitment");
            pchie_wipe(gen.secret_salt, sizeof gen.secret_salt);
            ok = true;
            goto done;
        }
    }
    {
        uint8_t ck[32];
        const char *gerr = "";
        if (!pchie_ratchet_genesis_state(&gen, ck, &gerr)) {
            pchie_wipe(gen.secret_salt, sizeof gen.secret_salt);
            if (err) *err = "journal: genesis state failed";
            goto done;
        }
        pchie_ratchet_genesis_head(ck, out->genesis_head);
        out->have_genesis_head = true;
        pchie_wipe(ck, sizeof ck);
    }
    pchie_wipe(gen.secret_salt, sizeof gen.secret_salt);
    /* Kind-255 binding scan (payload hex compared against the manifest digest), plus the
     * C1 terminal-record scan: the last step entry, when it is a PCLOSE/1 commit record. */
    {
        char want_hex[65];
        pchie_hex(manifest_digest, 32, want_hex);
        char last_kind[16] = "", last_payload[600] = "";
        for (size_t i = 2; i < nl; ++i) {
            ja_line el;
            if (!ja_parse_line(lines[i], &el)) continue;
            if (strcmp(el.tag, "step") != 0) continue;
            const char *ks = ja_get(&el, "kind");
            const char *ps = ja_get(&el, "payload");
            if (ks && ps && strcmp(ks, "255") == 0 && strcmp(ps, want_hex) == 0) out->manifest_bound = true;
            if (ks && ps) {
                snprintf(last_kind, sizeof last_kind, "%s", ks);
                snprintf(last_payload, sizeof last_payload, "%s", ps);
            }
        }
        if (strcmp(last_kind, "8") == 0 && strlen(last_payload) == 232) {
            uint8_t pb[116];
            if (unhex_n(last_payload, 232, pb) && memcmp(pb, "PCLOSE/1", 8) == 0) {
                out->has_terminal = true;
                memcpy(out->terminal_pre_head, pb + 8, 32);
                uint64_t pl = 0;
                for (int i = 0; i < 8; ++i) pl = (pl << 8) | pb[40 + i];
                out->terminal_pre_length = pl;
                out->terminal_status = ((uint32_t)pb[48] << 24) | ((uint32_t)pb[49] << 16) |
                                        ((uint32_t)pb[50] << 8) | (uint32_t)pb[51];
                memcpy(out->terminal_manifest_digest, pb + 52, 32);
                memcpy(out->terminal_diff_digest, pb + 84, 32);
                out->terminal_diff_nonzero = false;
                for (int i = 0; i < 32; ++i)
                    if (out->terminal_diff_digest[i]) out->terminal_diff_nonzero = true;
            }
        }
    }
    /* Authoritative re-derivation. */
    {
        pchie_ratchet_file_result rr = pchie_rederive_ratchet_chain(chainfile, have_salt ? salt : NULL, have_salt ? salt_len : 0);
        if (!rr.ok) {
            snprintf(out->error, sizeof out->error, "%s", rr.error);
            ok = true; /* analysis ran; ok=false in the result carries the failure */
            goto done;
        }
        memcpy(out->final_head, rr.head, 32);
        out->length = rr.length;
        out->ok = true;
    }
    ok = true;
done:
    for (size_t i = 0; i < nl; ++i) free(lines[i]);
    free(lines);
    return ok;
}

/* ---- producer ---- */
static bool mf_get_str_copy(const pchie_manifest *m, uint16_t tag, char *out, size_t cap) {
    const char *s = NULL; size_t len = 0;
    if (!pchie_manifest_get_str(m, tag, &s, &len)) return false;
    if (len >= cap) return false;
    memcpy(out, s, len);
    out[len] = 0;
    return true;
}
static bool close_and_sign_impl(pchie_receipt *r, uint8_t sig[64], const pchie_manifest *m, const char *chainfile,
                                const uint8_t *salt, size_t salt_len, bool have_salt, const uint8_t result_digest[32],
                                const char *result_id, uint32_t completion_status, const pchie_ed_key *key,
                                const char *role, const char *trust_policy_id, const pchie_trust_policy *pol,
                                uint64_t signed_unix, const char **err) {
    pchie_receipt_init(r);
    if (completion_status < PCHIE_RC_STATUS_CLEAN || completion_status > PCHIE_RC_STATUS_INCOMPLETE) {
        if (err) *err = "receipt: completion status out of range";
        return false;
    }
    if (!pchie_manifest_check_complete(m, err)) {
        if (err && *err) { /* keep P1's field name visible */ }
        return false;
    }
    char chain_mode[64] = "", profile[128] = "", run_id[256] = "", branch[256] = "", journal_id[256] = "";
    if (!mf_get_str_copy(m, PCHIE_MF_CHAIN_MODE, chain_mode, sizeof chain_mode) ||
        !strstr(chain_mode, "ratchet")) {
        if (err) *err = "receipt: refusing to sign a completion over a non-ratchet (non-evidence) journal";
        return false;
    }
    if (!mf_get_str_copy(m, PCHIE_MF_PROFILE, profile, sizeof profile) ||
        !mf_get_str_copy(m, PCHIE_MF_RUN_ID, run_id, sizeof run_id) ||
        !mf_get_str_copy(m, PCHIE_MF_BRANCH_ID, branch, sizeof branch) ||
        !mf_get_str_copy(m, PCHIE_MF_JOURNAL_ID, journal_id, sizeof journal_id)) {
        if (err) *err = "receipt: manifest lacks profile, run, branch, or journal identity";
        return false;
    }
    uint8_t genesis_head[32];
    {
        const pchie_manifest_field *f = pchie_manifest_get(m, PCHIE_MF_JOURNAL_GENESIS_HEAD);
        if (!f || f->len != 32) { if (err) *err = "receipt: manifest is not journal-bound (no JOURNAL_GENESIS_HEAD)"; return false; }
        memcpy(genesis_head, f->data, 32);
    }
    /* Trust policy id: the argument wins; the manifest's, when present, must agree. */
    char policy_id[128];
    if (trust_policy_id && trust_policy_id[0]) snprintf(policy_id, sizeof policy_id, "%s", trust_policy_id);
    else policy_id[0] = 0;
    {
        char mpol[128] = "";
        if (mf_get_str_copy(m, PCHIE_MF_TRUST_POLICY_ID, mpol, sizeof mpol)) {
            if (policy_id[0] && strcmp(policy_id, mpol) != 0) {
                if (err) *err = "receipt: trust policy id disagrees with the manifest";
                return false;
            }
            if (!policy_id[0]) snprintf(policy_id, sizeof policy_id, "%s", mpol);
        }
    }
    if (!policy_id[0]) { if (err) *err = "receipt: no trust policy id"; return false; }
    /* C1 (C1-A04): when a parsed policy is supplied, bind its canonical digest. The digest
     * source must be the policy the receipt names; signing a digest computed from a different
     * policy than the id claims would be worse than binding none. */
    uint8_t policy_digest[32];
    bool have_policy_digest = false;
    if (pol) {
        if (strcmp(pol->policy_id, policy_id) != 0) {
            if (err) *err = "receipt: trust policy digest source carries a different policy id than the receipt";
            return false;
        }
        if (!pchie_trust_policy_digest(pol, policy_digest)) {
            if (err) *err = "receipt: out of memory computing the trust policy digest";
            return false;
        }
        have_policy_digest = true;
    }
    uint8_t full[32], config[32];
    if (!pchie_manifest_digest_full(m, full, err) || !pchie_manifest_digest_config(m, config, err)) return false;
    pchie_journal_analysis ja;
    if (!pchie_receipt_analyze_journal(chainfile, salt, salt_len, have_salt, full, &ja, err)) return false;
    if (ja.salt_missing) { if (err) *err = "receipt: salted journal, salt required to close"; return false; }
    if (!ja.ok) { if (err) *err = ja.error[0] ? ja.error : "receipt: journal does not re-derive"; return false; }
    if (!ja.have_genesis_head || memcmp(ja.genesis_head, genesis_head, 32) != 0) {
        if (err) *err = "receipt: journal genesis head disagrees with the manifest";
        return false;
    }
    if (!ja.manifest_bound) { if (err) *err = "receipt: journal carries no kind-255 manifest binding record"; return false; }
    bool ok = pchie_receipt_set_str(r, PCHIE_RC_PROFILE, profile, err) &&
              pchie_receipt_set_str(r, PCHIE_RC_RUN_ID, run_id, err) &&
              pchie_receipt_set_str(r, PCHIE_RC_BRANCH_ID, branch, err) &&
              pchie_receipt_set_sha256(r, PCHIE_RC_MANIFEST_FULL_DIGEST, full, err) &&
              pchie_receipt_set_sha256(r, PCHIE_RC_MANIFEST_CONFIG_DIGEST, config, err) &&
              pchie_receipt_set_str(r, PCHIE_RC_JOURNAL_ID, journal_id, err) &&
              pchie_receipt_set_sha256(r, PCHIE_RC_JOURNAL_GENESIS_HEAD, genesis_head, err) &&
              pchie_receipt_set_sha256(r, PCHIE_RC_TERMINAL_JOURNAL_HEAD, ja.final_head, err) &&
              pchie_receipt_set_u64(r, PCHIE_RC_RECORD_COUNT, ja.length, err) &&
              pchie_receipt_set_u32(r, PCHIE_RC_COMPLETION_STATUS, completion_status, err) &&
              pchie_receipt_set_sha256(r, PCHIE_RC_RESULT_DIGEST, result_digest, err) &&
              pchie_receipt_set_str(r, PCHIE_RC_SIGNER_ROLE, role, err) &&
              pchie_receipt_set_str(r, PCHIE_RC_KEY_ID, key->key_id, err) &&
              pchie_receipt_set_str(r, PCHIE_RC_TRUST_POLICY_ID, policy_id, err) &&
              pchie_receipt_set_u64(r, PCHIE_RC_SIGNED_UNIX_SECONDS, signed_unix, err) &&
              pchie_receipt_set_str(r, PCHIE_RC_CHAIN_MODE, chain_mode, err);
    if (ok && have_policy_digest) ok = pchie_receipt_set_sha256(r, PCHIE_RC_TRUST_POLICY_DIGEST, policy_digest, err);
    if (ok && result_id && result_id[0]) ok = pchie_receipt_set_str(r, PCHIE_RC_RESULT_ID, result_id, err);
    if (!ok) { pchie_receipt_free(r); return false; }
    pchie_bytebuf payload; pchie_bytes_init(&payload);
    if (!pchie_receipt_signing_payload(r, &payload, err)) { pchie_bytes_free(&payload); pchie_receipt_free(r); return false; }
    pchie_ed_sign(key, payload.p, payload.n, sig);
    pchie_bytes_free(&payload);
    return true;
}
bool pchie_receipt_close_and_sign(pchie_receipt *r, uint8_t sig[64], const pchie_manifest *m, const char *chainfile,
                                  const uint8_t *salt, size_t salt_len, bool have_salt, const uint8_t result_digest[32],
                                  const char *result_id, uint32_t completion_status, const pchie_ed_key *key,
                                  const char *role, const char *trust_policy_id, uint64_t signed_unix,
                                  const char **err) {
    return close_and_sign_impl(r, sig, m, chainfile, salt, salt_len, have_salt, result_digest, result_id,
                               completion_status, key, role, trust_policy_id, NULL, signed_unix, err);
}
bool pchie_receipt_close_and_sign2(pchie_receipt *r, uint8_t sig[64], const pchie_manifest *m, const char *chainfile,
                                   const uint8_t *salt, size_t salt_len, bool have_salt, const uint8_t result_digest[32],
                                   const char *result_id, uint32_t completion_status, const pchie_ed_key *key,
                                   const char *role, const pchie_trust_policy *pol, uint64_t signed_unix,
                                   const char **err) {
    if (!pol) {
        if (err) *err = "receipt: close_and_sign2 requires a parsed trust policy";
        return false;
    }
    return close_and_sign_impl(r, sig, m, chainfile, salt, salt_len, have_salt, result_digest, result_id,
                               completion_status, key, role, NULL, pol, signed_unix, err);
}

/* ---- verifier core ---- */
static void vfail(pchie_verify_result *out, const char *check, int code, const char *detail) {
    if (out->first_failed[0] == 0) {
        snprintf(out->first_failed, sizeof out->first_failed, "%s", check);
        out->exit_code = code;
        snprintf(out->detail, sizeof out->detail, "%s", detail);
    }
}
static bool verify_bundle_impl(const char *bundle_dir, const pchie_trust_policy *pol,
                               const pchie_trust_policy *current_pol, const char *profile,
                               const uint8_t *salt, size_t salt_len, bool have_salt, bool legacy_ok,
                               pchie_verify_result *out, const char **err) {
    (void)err; /* outcomes are reported through the result struct, not an error string */
    memset(out, 0, sizeof *out);
    out->structure = out->completeness = out->authorization = out->authenticity =
        out->inner_chain = out->replay = out->evaluation = PCHIE_VC_NA;
    out->historical_authorization = out->current_authorization = PCHIE_VC_NA;
    out->first_failed_record = -1;
    out->exit_code = 0;
    snprintf(out->verdict, sizeof out->verdict, "PASS");
    if (strcmp(profile, PCHIE_RECEIPT_PROFILE_BUNDLE) != 0 &&
        strcmp(profile, PCHIE_RECEIPT_PROFILE_CERTIFIED) != 0) {
        out->structure = PCHIE_VC_FAIL;
        snprintf(out->verdict, sizeof out->verdict, "FAIL");
        vfail(out, "structure", 5, "unsupported profile");
        return true;
    }
    char p_manifest[1200], p_receipt[1200], p_sig[1200], p_journal[1200], p_result[1200], p_diff[1200];
    char p_capture[1200];
    join_path(p_manifest, sizeof p_manifest, bundle_dir, "manifest.pcmf");
    join_path(p_receipt, sizeof p_receipt, bundle_dir, "receipt.pcrc");
    join_path(p_sig, sizeof p_sig, bundle_dir, "receipt.sig");
    join_path(p_journal, sizeof p_journal, bundle_dir, "journal.chainfile");
    join_path(p_result, sizeof p_result, bundle_dir, "result.bin");
    join_path(p_diff, sizeof p_diff, bundle_dir, "source-diff.patch");
    join_path(p_capture, sizeof p_capture, bundle_dir, "source-capture.bin");

    /* Manifest: structure, then completeness. */
    pchie_manifest m;
    pchie_manifest_init(&m);
    bool have_manifest = file_exists(p_manifest);
    if (!have_manifest) {
        out->structure = PCHIE_VC_NA;
        out->completeness = PCHIE_VC_FAIL;
        snprintf(out->verdict, sizeof out->verdict, "FAIL");
        vfail(out, "completeness", 4, "bundle has no manifest.pcmf");
        return true;
    }
    {
        const char *merr = "";
        if (!pchie_manifest_read_file(p_manifest, &m, &merr)) {
            out->structure = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "structure", 2, merr);
            pchie_manifest_free(&m);
            return true;
        }
        out->structure = PCHIE_VC_PASS;
        if (!pchie_manifest_check_complete(&m, &merr)) {
            out->completeness = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            char d[512];
            snprintf(d, sizeof d, "manifest incomplete: first missing or invalid field %s", merr);
            vfail(out, "completeness", 4, d);
            pchie_manifest_free(&m);
            return true;
        }
    }
    uint8_t full[32], config[32];
    {
        const char *derr = "";
        if (!pchie_manifest_digest_full(&m, full, &derr) || !pchie_manifest_digest_config(&m, config, &derr)) {
            out->structure = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "structure", 2, "manifest digest computation failed");
            pchie_manifest_free(&m);
            return true;
        }
    }
    pchie_hex(full, 32, out->manifest_full_digest);

    /* Receipt presence: the legacy fork. */
    if (!file_exists(p_receipt)) {
        if (legacy_ok) {
            out->completeness = PCHIE_VC_PASS;
            out->authenticity = PCHIE_VC_UNVERIFIED;
            snprintf(out->verdict, sizeof out->verdict, "LEGACY");
            snprintf(out->detail, sizeof out->detail,
                     "legacy input: manifest checked under its original schema; no receipt, authenticity UNVERIFIED, ineligible for signed claims");
            out->exit_code = 0;
            pchie_manifest_free(&m);
            return true;
        }
        out->completeness = PCHIE_VC_FAIL;
        snprintf(out->verdict, sizeof out->verdict, "FAIL");
        vfail(out, "completeness", 4, "bundle has no receipt.pcrc (signed claims require one; --legacy accepts it as legacy input)");
        pchie_manifest_free(&m);
        return true;
    }
    /* Receipt structure. */
    pchie_receipt r;
    pchie_receipt_init(&r);
    {
        uint8_t *raw = NULL; size_t n = 0; const char *rerr = "";
        if (!read_whole_file(p_receipt, &raw, &n, 262144, &rerr)) {
            out->structure = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "structure", 2, "receipt.pcrc unreadable");
            pchie_manifest_free(&m);
            return true;
        }
        if (!pchie_receipt_parse(raw, n, &r, &rerr)) {
            free(raw);
            out->structure = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "structure", 2, rerr);
            pchie_manifest_free(&m);
            return true;
        }
        free(raw);
    }
    uint8_t sig[64]; size_t sig_n = 0;
    {
        uint8_t *raw = NULL; const char *serr = "";
        if (!file_exists(p_sig)) {
            out->completeness = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "completeness", 4, "bundle has no receipt.sig sidecar");
            goto cleanup;
        }
        if (!read_whole_file(p_sig, &raw, &sig_n, 4096, &serr) || sig_n != 64) {
            free(raw);
            out->structure = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "structure", 2, "receipt.sig is not exactly 64 bytes");
            goto cleanup;
        }
        memcpy(sig, raw, 64);
        free(raw);
    }
    if (!file_exists(p_journal)) {
        out->completeness = PCHIE_VC_FAIL;
        snprintf(out->verdict, sizeof out->verdict, "FAIL");
        vfail(out, "completeness", 4, "bundle has no journal.chainfile");
        goto cleanup;
    }
    if (!file_exists(p_result)) {
        out->completeness = PCHIE_VC_FAIL;
        snprintf(out->verdict, sizeof out->verdict, "FAIL");
        vfail(out, "completeness", 4, "profile PCRC-BUNDLE/1 requires the result artifact result.bin");
        goto cleanup;
    }
    {
        const char *cerr = "";
        if (!pchie_receipt_check_complete(&r, &cerr)) {
            out->completeness = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            char d[512];
            snprintf(d, sizeof d, "receipt incomplete: %s", cerr);
            vfail(out, "completeness", 4, d);
            goto cleanup;
        }
        out->completeness = PCHIE_VC_PASS;
    }
    {
        const char *rp = NULL; size_t rl = 0;
        pchie_receipt_get_str(&r, PCHIE_RC_PROFILE, &rp, &rl);
        if (!rp || strlen(profile) != rl || memcmp(rp, profile, rl) != 0) {
            out->structure = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "structure", 2, "receipt profile does not match the required profile");
            goto cleanup;
        }
    }
    /* Authorization: key resolution under the trust policy. */
    {
        const char *kid = NULL, *role = NULL; size_t kl = 0, rl2 = 0;
        pchie_receipt_get_str(&r, PCHIE_RC_KEY_ID, &kid, &kl);
        pchie_receipt_get_str(&r, PCHIE_RC_SIGNER_ROLE, &role, &rl2);
        char kidz[17], rolez[32];
        snprintf(kidz, sizeof kidz, "%.*s", (int)kl, kid ? kid : "");
        snprintf(rolez, sizeof rolez, "%.*s", (int)rl2, role ? role : "");
        snprintf(out->key_id, sizeof out->key_id, "%s", kidz);
        snprintf(out->signer_role, sizeof out->signer_role, "%s", rolez);
        const pchie_trust_key *tk = pchie_trust_find(pol, kidz);
        const char *req_role = pchie_trust_required_role(pol, profile);
        uint64_t signed_at = 0;
        pchie_receipt_get_u64(&r, PCHIE_RC_SIGNED_UNIX_SECONDS, &signed_at);
        /* C1 (C1-A04): the timestamp is the signer's own claim. It is reported as such, never
         * as independently verified chronological evidence; the validity-window checks below
         * trust it because the format carries nothing stronger. */
        snprintf(out->timestamp_caveat, sizeof out->timestamp_caveat,
                 "SIGNED_UNIX_SECONDS (%llu) is signer-provided and is not independently verified chronological "
                 "evidence; the validity-window authorization check trusts the signer's value",
                 (unsigned long long)signed_at);
        const char *why = NULL;
        if (!tk) why = "signing key is not in the trust policy";
        else if (tk->revoked) why = "signing key is revoked";
        else if (strcmp(tk->role, rolez) != 0) why = "key role in the trust policy differs from the receipt's signer role";
        else if (!req_role) why = "trust policy does not authorize any role for this profile";
        else if (strcmp(req_role, rolez) != 0) why = "signer role is not the role the policy requires for this profile";
        else if (tk->valid_from && signed_at < tk->valid_from) why = "receipt signed before the key's validity window";
        else if (tk->valid_to && signed_at > tk->valid_to) why = "receipt signed after the key's validity window";
        /* C1 (C1-A04): a receipt that binds a trust-policy digest is authorized only against
         * the policy it was signed under. An altered policy that keeps the same policy id
         * (a swapped key, a changed role or window, a different requirement) recomputes to a
         * different digest and fails here. A receipt without the field predates binding; the
         * absence is reported in the result, not silently upgraded to a pass on this point. */
        const pchie_receipt_field *pdf = pchie_receipt_get(&r, PCHIE_RC_TRUST_POLICY_DIGEST);
        if (pdf && pdf->len == 32) pchie_hex(pdf->data, 32, out->trust_policy_digest);
        if (!why && pdf) {
            uint8_t want[32];
            if (pdf->len != 32 || !pchie_trust_policy_digest(pol, want) || memcmp(pdf->data, want, 32) != 0)
                why = "trust policy digest mismatch: the supplied policy is not the policy the receipt was signed "
                      "under (same policy id)";
        }
        /* C1-R03: for the certified research profile the trust-policy digest binding is
         * mandatory, not transitional. Without it there is no archived policy identity to
         * verify history against, so a receipt that predates binding cannot serve a
         * certified run, however valid its signature. The profile is read from the
         * manifest's PROFILE field, where completeness reads it too. Legacy receipts for
         * non-certified profiles keep the legacy path above. */
        if (!why && !pdf) {
            const char *mp = NULL;
            size_t mpl = 0;
            if (pchie_manifest_get_str(&m, PCHIE_MF_PROFILE, &mp, &mpl) &&
                mpl == strlen(PCHIE_RECEIPT_PROFILE_CERTIFIED) &&
                memcmp(mp, PCHIE_RECEIPT_PROFILE_CERTIFIED, mpl) == 0)
                why = "the certified research profile (KEEN-COMPAT-1) requires the receipt to bind a "
                      "trust-policy digest; this receipt predates binding (C1-R03)";
        }
        if (why) {
            out->authorization = PCHIE_VC_FAIL;
            out->historical_authorization = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "authorization", 3, why);
            goto cleanup;
        }
        out->authorization = PCHIE_VC_PASS;
        out->historical_authorization = PCHIE_VC_PASS;
        /* C1-R03: historical trust vs current authorization. The checks above judge the
         * receipt under the policy it was signed under (the archived policy, identified
         * by the bound digest). When the caller also supplies the CURRENT policy,
         * present-day authorization is judged under it alone: key presence, revocation,
         * role, and the validity window at signing time, WITHOUT the digest binding (the
         * bound digest names the archived policy by design and is never required to
         * match the current policy). A key revoked or removed under the current policy
         * fails present-day authorization even though its historical verification
         * stands; an archived policy cannot restore withdrawn authorization. */
        if (current_pol) {
            uint8_t da[32], db[32];
            const bool same_policy = pchie_trust_policy_digest(pol, da) &&
                                     pchie_trust_policy_digest(current_pol, db) &&
                                     memcmp(da, db, 32) == 0;
            const char *cwhy = NULL;
            if (!same_policy) {
                const pchie_trust_key *ctk = pchie_trust_find(current_pol, kidz);
                const char *creq = pchie_trust_required_role(current_pol, profile);
                if (!ctk) cwhy = "the signing key is not in the current trust policy";
                else if (ctk->revoked) cwhy = "the signing key is revoked under the current trust policy";
                else if (strcmp(ctk->role, rolez) != 0)
                    cwhy = "the key's role under the current trust policy differs from the receipt's signer role";
                else if (!creq) cwhy = "the current trust policy authorizes no role for this profile";
                else if (strcmp(creq, rolez) != 0)
                    cwhy = "the signer role is not the role the current trust policy requires for this profile";
                else if (ctk->valid_from && signed_at < ctk->valid_from)
                    cwhy = "the receipt was signed before the key's validity window under the current trust policy";
                else if (ctk->valid_to && signed_at > ctk->valid_to)
                    cwhy = "the receipt was signed after the key's validity window under the current trust policy";
            }
            if (cwhy) {
                char d[512];
                snprintf(d, sizeof d,
                         "present-day authorization refused: %s. Historical verification under the archived "
                         "policy stands; an archived policy cannot restore authorization a current policy "
                         "has withdrawn (C1-R03)",
                         cwhy);
                out->current_authorization = PCHIE_VC_FAIL;
                out->authorization = PCHIE_VC_FAIL;
                snprintf(out->verdict, sizeof out->verdict, "FAIL");
                vfail(out, "current_authorization", 3, d);
                goto cleanup;
            }
            out->current_authorization = PCHIE_VC_PASS;
        }
        /* Authenticity: digests, cross-field identity, then the signature. */
        uint8_t rf[32], rcfg[32];
        pchie_receipt_get_sha256(&r, PCHIE_RC_MANIFEST_FULL_DIGEST, rf);
        pchie_receipt_get_sha256(&r, PCHIE_RC_MANIFEST_CONFIG_DIGEST, rcfg);
        char abuf[160] = "";
        const char *awhy = NULL;
        if (memcmp(rf, full, 32) != 0) awhy = "receipt manifest full digest does not match the bundle manifest";
        else if (memcmp(rcfg, config, 32) != 0) awhy = "receipt manifest configuration digest does not match the bundle manifest";
        else {
            /* cross-field identity: receipt vs manifest, where the manifest carries the field */
            static const struct { uint16_t rc; uint16_t mf; const char *what; } X[] = {
                {PCHIE_RC_RUN_ID, PCHIE_MF_RUN_ID, "run id"}, {PCHIE_RC_BRANCH_ID, PCHIE_MF_BRANCH_ID, "branch id"},
                {PCHIE_RC_JOURNAL_ID, PCHIE_MF_JOURNAL_ID, "journal id"}, {PCHIE_RC_CHAIN_MODE, PCHIE_MF_CHAIN_MODE, "chain mode"},
                {PCHIE_RC_PROFILE, PCHIE_MF_PROFILE, "profile"},
            };
            for (size_t i = 0; i < sizeof X / sizeof X[0] && !awhy; ++i) {
                const char *a = NULL, *b = NULL; size_t an = 0, bn = 0;
                if (pchie_receipt_get_str(&r, X[i].rc, &a, &an) && pchie_manifest_get_str(&m, X[i].mf, &b, &bn) &&
                    (an != bn || memcmp(a, b, an) != 0)) {
                    snprintf(abuf, sizeof abuf, "receipt %s disagrees with the manifest", X[i].what);
                    awhy = abuf;
                }
            }
        }
        if (!awhy) {
            pchie_bytebuf payload; pchie_bytes_init(&payload);
            const char *perr = "";
            if (!pchie_receipt_signing_payload(&r, &payload, &perr) || !pchie_ed_verify(tk->pub, payload.p, payload.n, sig))
                awhy = "Ed25519 signature does not verify over the canonical payload";
            pchie_bytes_free(&payload);
        }
        if (awhy) {
            out->authenticity = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "authenticity", 2, awhy);
            goto cleanup;
        }
        out->authenticity = PCHIE_VC_PASS;
    }
    /* Journal: inner-chain coverage and replay. */
    {
        pchie_journal_analysis ja;
        const char *jerr = "";
        if (!pchie_receipt_analyze_journal(p_journal, salt, salt_len, have_salt, full, &ja, &jerr)) {
            out->structure = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "structure", 2, jerr);
            goto cleanup;
        }
        if (ja.salt_missing) {
            out->inner_chain = PCHIE_VC_UNVERIFIED;
            out->replay = PCHIE_VC_UNVERIFIED;
            snprintf(out->verdict, sizeof out->verdict, "UNVERIFIED");
            vfail(out, "inner_chain_coverage", 2, "salted journal: no salt supplied, coverage and replay UNVERIFIED");
            goto cleanup;
        }
        /* inner-chain coverage */
        {
            const pchie_manifest_field *gf = pchie_manifest_get(&m, PCHIE_MF_JOURNAL_GENESIS_HEAD);
            bool okc = gf && gf->len == 32 && ja.have_genesis_head && memcmp(gf->data, ja.genesis_head, 32) == 0 && ja.manifest_bound;
            uint8_t rgh[32];
            if (okc && pchie_receipt_get_sha256(&r, PCHIE_RC_JOURNAL_GENESIS_HEAD, rgh))
                okc = memcmp(rgh, ja.genesis_head, 32) == 0;
            if (!okc) {
                out->inner_chain = PCHIE_VC_FAIL;
                snprintf(out->verdict, sizeof out->verdict, "FAIL");
                vfail(out, "inner_chain_coverage", 2,
                      !ja.manifest_bound ? "journal carries no kind-255 record binding the manifest digest"
                                         : "journal genesis head disagrees with the manifest or the receipt");
                goto cleanup;
            }
            out->inner_chain = PCHIE_VC_PASS;
        }
        /* replay */
        if (!ja.ok) {
            out->replay = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            long rec = -1;
            const char *ep = strstr(ja.error, "entry ");
            if (ep) rec = strtol(ep + 6, NULL, 10);
            out->first_failed_record = rec;
            vfail(out, "replay", 2, ja.error);
            goto cleanup;
        }
        {
            uint8_t th[32];
            uint64_t cnt = 0;
            pchie_receipt_get_sha256(&r, PCHIE_RC_TERMINAL_JOURNAL_HEAD, th);
            pchie_receipt_get_u64(&r, PCHIE_RC_RECORD_COUNT, &cnt);
            out->record_count = cnt;
            pchie_hex(th, 32, out->terminal_head);
            if (memcmp(th, ja.final_head, 32) != 0 || cnt != ja.length) {
                out->replay = PCHIE_VC_FAIL;
                snprintf(out->verdict, sizeof out->verdict, "FAIL");
                vfail(out, "replay", 2, "journal re-derivation does not reach the receipt's terminal head and record count");
                goto cleanup;
            }
            out->replay = PCHIE_VC_PASS;
        }
        /* C1 close protocol: when the journal ends in a PCLOSE/1 commit record, the record's
         * own commitments must agree with the signed receipt and the bundle: the completion
         * status, the manifest digest, the pre-close length (the terminal record is the last
         * entry, so pre-length + 1 must equal the re-derived length), and the source-diff
         * digest against the bundle's source-diff.patch member, in both directions. A P2-era
         * journal has no terminal record and none of this applies. */
        if (ja.has_terminal) {
            uint32_t rc_status = 0;
            pchie_receipt_get_u32(&r, PCHIE_RC_COMPLETION_STATUS, &rc_status);
            if (ja.terminal_status != rc_status || memcmp(ja.terminal_manifest_digest, full, 32) != 0 ||
                ja.terminal_pre_length + 1 != ja.length) {
                out->replay = PCHIE_VC_FAIL;
                snprintf(out->verdict, sizeof out->verdict, "FAIL");
                vfail(out, "replay", 2,
                      "terminal close record disagrees with the receipt (status, manifest digest, or pre-close length)");
                goto cleanup;
            }
            if (file_exists(p_diff)) {
                uint8_t dh[32];
                uint64_t dsz = 0;
                const char *herr = "";
                if (!ja.terminal_diff_nonzero || !pchie_manifest_hash_file(p_diff, dh, &dsz, &herr) ||
                    memcmp(dh, ja.terminal_diff_digest, 32) != 0) {
                    out->evaluation = PCHIE_VC_FAIL;
                    snprintf(out->verdict, sizeof out->verdict, "FAIL");
                    vfail(out, "evaluation", 2,
                          "bundle source-diff.patch does not match the digest committed in the terminal close record");
                    goto cleanup;
                }
            } else if (ja.terminal_diff_nonzero) {
                out->evaluation = PCHIE_VC_FAIL;
                snprintf(out->verdict, sizeof out->verdict, "FAIL");
                vfail(out, "evaluation", 2,
                      "terminal close record commits to a source diff the bundle does not carry");
                goto cleanup;
            }
        } else if (file_exists(p_diff)) {
            out->evaluation = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "evaluation", 2,
                  "bundle carries a source-diff.patch but the journal has no terminal close record committing to it");
            goto cleanup;
        }
        /* C1-R01: the source capture, in both directions, against the manifest's committed
         * SOURCE_CAPTURE_SHA256 (the terminal close record commits to the manifest digest,
         * so the field is transitively signed, and the close protocol refused to close a
         * capture-committed run whose capture did not re-verify). A bundle carrying a
         * capture the manifest does not commit to fails, as does a manifest committing to
         * a capture the bundle does not carry; a carried capture must hash to the
         * committed digest and be internally consistent under PCSC/1. */
        {
            const pchie_manifest_field *capf = pchie_manifest_get(&m, PCHIE_MF_SOURCE_CAPTURE_SHA256);
            const bool have_cap = file_exists(p_capture);
            if (have_cap && !capf) {
                out->evaluation = PCHIE_VC_FAIL;
                snprintf(out->verdict, sizeof out->verdict, "FAIL");
                vfail(out, "evaluation", 2,
                      "bundle carries a source-capture.bin the manifest does not commit to (C1-R01)");
                goto cleanup;
            }
            if (capf && !have_cap) {
                out->evaluation = PCHIE_VC_FAIL;
                snprintf(out->verdict, sizeof out->verdict, "FAIL");
                vfail(out, "evaluation", 2,
                      "the manifest commits to a source capture the bundle does not carry (C1-R01)");
                goto cleanup;
            }
            if (capf && have_cap) {
                const char *cerr = "";
                if (capf->len != 32 || !pchie_source_capture_verify(p_capture, capf->data, &cerr)) {
                    out->evaluation = PCHIE_VC_FAIL;
                    snprintf(out->verdict, sizeof out->verdict, "FAIL");
                    vfail(out, "evaluation", 2,
                          cerr && cerr[0] ? cerr
                                          : "bundle source-capture.bin does not verify against the manifest (C1-R01)");
                    goto cleanup;
                }
            }
        }
    }
    /* Evaluation: result digest against the artifact in the bundle. */
    if (out->evaluation == PCHIE_VC_NA) {
        uint8_t rd[32];
        pchie_receipt_get_sha256(&r, PCHIE_RC_RESULT_DIGEST, rd);
        const char *herr = "";
        uint8_t got[32]; uint64_t sz = 0;
        if (!pchie_manifest_hash_file(p_result, got, &sz, &herr) || memcmp(got, rd, 32) != 0) {
            out->evaluation = PCHIE_VC_FAIL;
            snprintf(out->verdict, sizeof out->verdict, "FAIL");
            vfail(out, "evaluation", 2, "result digest does not match the bundle's result artifact");
            goto cleanup;
        }
        out->evaluation = PCHIE_VC_PASS;
    }
    {
        uint8_t rd32[32]; const char *derr = "";
        if (pchie_receipt_digest(&r, rd32, &derr)) pchie_hex(rd32, 32, out->receipt_digest);
        snprintf(out->detail, sizeof out->detail, "all required checks passed");
    }
cleanup:
    pchie_receipt_free(&r);
    pchie_manifest_free(&m);
    return true;
}

static void derive_levels(pchie_verify_result *out);

bool pchie_verify_bundle(const char *bundle_dir, const pchie_trust_policy *pol, const char *profile,
                         const uint8_t *salt, size_t salt_len, bool have_salt, bool legacy_ok,
                         pchie_verify_result *out, const char **err) {
    const bool ok = verify_bundle_impl(bundle_dir, pol, NULL, profile, salt, salt_len, have_salt, legacy_ok, out, err);
    derive_levels(out);
    return ok;
}

bool pchie_verify_bundle2(const char *bundle_dir, const pchie_trust_policy *pol,
                          const pchie_trust_policy *current_pol, const char *profile,
                          const uint8_t *salt, size_t salt_len, bool have_salt, bool legacy_ok,
                          pchie_verify_result *out, const char **err) {
    const bool ok = verify_bundle_impl(bundle_dir, pol, current_pol, profile, salt, salt_len, have_salt,
                                       legacy_ok, out, err);
    derive_levels(out);
    return ok;
}

static void derive_levels(pchie_verify_result *out) {
    /* C1 (C1-A03): the four verification levels, derived from the seven checks and reported as
     * separate accomplishments. The mapping is conservative: a level is PASS only when every
     * check it rests on passed, FAIL when any of them failed, and UNVERIFIED otherwise.
     * Reproducibility and scientific validity are UNVERIFIED by construction: this tool
     * verifies a record, it does not re-execute the experiment (reproducibility requires an
     * independent rerun under the manifest's declared configuration and seed banks), and no
     * signature or chain check can establish that reported conclusions are supported by the
     * results (that judgment belongs to the scientific evaluator and reviewers). Reporting
     * either as PASS because the cryptography verified would conflate the layers. */
    if (strcmp(out->verdict, "LEGACY") == 0) out->level_authenticity = PCHIE_VC_UNVERIFIED;
    else if (out->authorization == PCHIE_VC_PASS && out->authenticity == PCHIE_VC_PASS)
        out->level_authenticity = PCHIE_VC_PASS;
    else if (out->authorization == PCHIE_VC_FAIL || out->authenticity == PCHIE_VC_FAIL)
        out->level_authenticity = PCHIE_VC_FAIL;
    else out->level_authenticity = PCHIE_VC_UNVERIFIED;
    {
        const pchie_vcheck parts[5] = {out->structure, out->completeness, out->inner_chain, out->replay,
                                       out->evaluation};
        int any_fail = 0, all_pass = 1;
        for (size_t i = 0; i < 5; ++i) {
            if (parts[i] == PCHIE_VC_FAIL) any_fail = 1;
            if (parts[i] != PCHIE_VC_PASS) all_pass = 0;
        }
        out->level_integrity = any_fail ? PCHIE_VC_FAIL : all_pass ? PCHIE_VC_PASS : PCHIE_VC_UNVERIFIED;
    }
    out->level_reproducibility = PCHIE_VC_UNVERIFIED;
    out->level_scientific = PCHIE_VC_UNVERIFIED;
}
