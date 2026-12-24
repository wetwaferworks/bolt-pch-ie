/* Bolt PCHIE (C port) - transparency anchoring library (records, Merkle log, HBS, fingerprint, ratchet files). */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include "pchie_c/sha256.h"
#include "pchie_c/stream_auth.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include "pchie_c/posix_compat.h"

static void buf_reset(pchie_buf *b) { if (b) b->len = 0; }
static const char *seterr(const char **err, const char *m) { if (err) *err = m; return m; }
static char *dup_str(const char *s) {
    if (!s) s = "";
    const size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

bool pchie_anchor_unhex(const char *s, uint8_t *out, size_t cap, size_t *n, const char **err) {
    if (!s) { seterr(err, "bad hex"); return false; }
    const size_t len = strlen(s);
    if (len % 2) { seterr(err, "bad hex"); return false; }
    const size_t need = len / 2;
    if (need > cap) { seterr(err, "bad hex"); return false; }
    for (size_t i = 0; i < need; ++i) {
        int hi, lo;
        char c = s[2 * i];
        if (c >= '0' && c <= '9') hi = c - '0';
        else if (c >= 'a' && c <= 'f') hi = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') hi = c - 'A' + 10;
        else { seterr(err, "bad hex"); return false; }
        c = s[2 * i + 1];
        if (c >= '0' && c <= '9') lo = c - '0';
        else if (c >= 'a' && c <= 'f') lo = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') lo = c - 'A' + 10;
        else { seterr(err, "bad hex"); return false; }
        out[i] = (uint8_t)(hi * 16 + lo);
    }
    if (n) *n = need;
    return true;
}
bool pchie_anchor_unhex32(const char *s, uint8_t out[32], const char **err) {
    size_t n = 0;
    if (!pchie_anchor_unhex(s, out, 32, &n, err)) return false;
    if (n != 32) { seterr(err, "bad hash length"); return false; }
    return true;
}

void pchie_anchor_sha(const uint8_t *p, size_t n, uint8_t out[32]) { pchie_sha256(p ? p : (const uint8_t *)"", n, out); }
void pchie_anchor_leaf_hash(const uint8_t *d, size_t n, uint8_t out[32]) {
    uint8_t *b = malloc(n + 1);
    if (!b) { memset(out, 0, 32); return; }
    b[0] = 0x00;
    if (n) memcpy(b + 1, d, n);
    pchie_sha256(b, n + 1, out);
    free(b);
}
void pchie_anchor_node_hash(const uint8_t l[32], const uint8_t r[32], uint8_t out[32]) {
    uint8_t b[65];
    b[0] = 0x01;
    memcpy(b + 1, l, 32);
    memcpy(b + 33, r, 32);
    pchie_sha256(b, 65, out);
}
static size_t split_k(size_t n) { size_t k = 1; while (k * 2 < n) k *= 2; return k; }
bool pchie_anchor_mth(const uint8_t (*L)[32], size_t nL, size_t a, size_t b, uint8_t out[32], const char **err) {
    if (a > b || b > nL) { seterr(err, "merkle range past the end of the log"); return false; }
    const size_t n = b - a;
    if (n == 0) { pchie_sha256((const uint8_t *)"", 0, out); return true; }
    if (n == 1) { memcpy(out, L[a], 32); return true; }
    const size_t k = split_k(n);
    uint8_t left[32], right[32];
    if (!pchie_anchor_mth(L, nL, a, a + k, left, err) || !pchie_anchor_mth(L, nL, a + k, b, right, err)) return false;
    pchie_anchor_node_hash(left, right, out);
    return true;
}
static bool path_inc(const uint8_t (*L)[32], size_t nL, size_t m, size_t a, size_t b, uint8_t (**out)[32], size_t *n_out, size_t *cap,
                     const char **err) {
    const size_t n = b - a;
    if (n <= 1) return true;
    const size_t k = split_k(n);
    if (m < k) {
        if (!path_inc(L, nL, m, a, a + k, out, n_out, cap, err)) return false;
        if (*n_out == *cap) {
            const size_t c = *cap ? *cap * 2 : 8;
            uint8_t (*p)[32] = realloc(*out, c * 32);
            if (!p) return false;
            *out = p;
            *cap = c;
        }
        if (!pchie_anchor_mth(L, nL, a + k, b, (*out)[(*n_out)++], err)) return false;
    } else {
        if (!path_inc(L, nL, m - k, a + k, b, out, n_out, cap, err)) return false;
        if (*n_out == *cap) {
            const size_t c = *cap ? *cap * 2 : 8;
            uint8_t (*p)[32] = realloc(*out, c * 32);
            if (!p) return false;
            *out = p;
            *cap = c;
        }
        if (!pchie_anchor_mth(L, nL, a, a + k, (*out)[(*n_out)++], err)) return false;
    }
    return true;
}
bool pchie_anchor_inclusion_proof(const uint8_t (*L)[32], size_t nL, size_t m, size_t n, uint8_t (**out)[32], size_t *n_out,
                                  const char **err) {
    if (n > nL || m >= n) { seterr(err, "inclusion proof: index or tree size past the end of the log"); return false; }
    *out = NULL;
    *n_out = 0;
    size_t cap = 0;
    if (!path_inc(L, nL, m, 0, n, out, n_out, &cap, err)) { free(*out); *out = NULL; *n_out = 0; return false; }
    return true;
}
static bool subproof(const uint8_t (*L)[32], size_t nL, size_t m, size_t a, size_t b, bool known, uint8_t (**out)[32], size_t *n_out,
                     size_t *cap, const char **err) {
    const size_t n = b - a;
    if (m == n) {
        if (!known) {
            if (*n_out == *cap) {
                const size_t c = *cap ? *cap * 2 : 8;
                uint8_t (*p)[32] = realloc(*out, c * 32);
                if (!p) return false;
                *out = p;
                *cap = c;
            }
            if (!pchie_anchor_mth(L, nL, a, b, (*out)[(*n_out)++], err)) return false;
        }
        return true;
    }
    const size_t k = split_k(n);
    if (m <= k) {
        if (!subproof(L, nL, m, a, a + k, known, out, n_out, cap, err)) return false;
        if (*n_out == *cap) {
            const size_t c = *cap ? *cap * 2 : 8;
            uint8_t (*p)[32] = realloc(*out, c * 32);
            if (!p) return false;
            *out = p;
            *cap = c;
        }
        if (!pchie_anchor_mth(L, nL, a + k, b, (*out)[(*n_out)++], err)) return false;
    } else {
        if (!subproof(L, nL, m - k, a + k, b, false, out, n_out, cap, err)) return false;
        if (*n_out == *cap) {
            const size_t c = *cap ? *cap * 2 : 8;
            uint8_t (*p)[32] = realloc(*out, c * 32);
            if (!p) return false;
            *out = p;
            *cap = c;
        }
        if (!pchie_anchor_mth(L, nL, a, a + k, (*out)[(*n_out)++], err)) return false;
    }
    return true;
}
bool pchie_anchor_consistency_proof(const uint8_t (*L)[32], size_t nL, size_t m, size_t n, uint8_t (**out)[32], size_t *n_out,
                                    const char **err) {
    if (n > nL || m > n) { seterr(err, "consistency proof: tree size past the end of the log"); return false; }
    *out = NULL;
    *n_out = 0;
    size_t cap = 0;
    if (m > 0 && m < n) {
        if (!subproof(L, nL, m, 0, n, true, out, n_out, &cap, err)) { free(*out); *out = NULL; *n_out = 0; return false; }
    }
    return true;
}
bool pchie_anchor_verify_inclusion(const uint8_t leaf[32], uint64_t index, uint64_t size, const uint8_t (*p)[32], size_t np,
                                   const uint8_t root[32]) {
    if (index >= size) return false;
    uint64_t fn = index, sn = size - 1;
    uint8_t r[32];
    memcpy(r, leaf, 32);
    for (size_t i = 0; i < np; ++i) {
        if (sn == 0) return false;
        if ((fn & 1) || fn == sn) {
            uint8_t t[32];
            pchie_anchor_node_hash(p[i], r, t);
            memcpy(r, t, 32);
            if (!(fn & 1))
                while (!(fn & 1) && fn != 0) { fn >>= 1; sn >>= 1; }
        } else {
            uint8_t t[32];
            pchie_anchor_node_hash(r, p[i], t);
            memcpy(r, t, 32);
        }
        fn >>= 1;
        sn >>= 1;
    }
    return sn == 0 && memcmp(r, root, 32) == 0;
}
bool pchie_anchor_verify_consistency(uint64_t first, const uint8_t first_hash[32], uint64_t second, const uint8_t second_hash[32],
                                     const uint8_t (*p_in)[32], size_t np) {
    if (first == second) return np == 0 && memcmp(first_hash, second_hash, 32) == 0;
    if (first == 0 || first > second || np == 0) return false;
    uint8_t *buf = NULL;
    const uint8_t (*p)[32] = p_in;
    size_t n = np;
    if ((first & (first - 1)) == 0) {
        buf = malloc((np + 1) * 32);
        if (!buf) return false;
        memcpy(buf, first_hash, 32);
        if (np) memcpy(buf + 32, p_in, np * 32);
        p = (const uint8_t (*)[32])buf;
        n = np + 1;
    }
    uint64_t fn = first - 1, sn = second - 1;
    while (fn & 1) { fn >>= 1; sn >>= 1; }
    uint8_t fr[32], sr[32];
    memcpy(fr, p[0], 32);
    memcpy(sr, p[0], 32);
    for (size_t i = 1; i < n; ++i) {
        const uint8_t *c = p[i];
        if (sn == 0) { free(buf); return false; }
        if ((fn & 1) || fn == sn) {
            uint8_t t[32];
            pchie_anchor_node_hash(c, fr, t);
            memcpy(fr, t, 32);
            pchie_anchor_node_hash(c, sr, t);
            memcpy(sr, t, 32);
            if (!(fn & 1))
                while (!(fn & 1) && fn != 0) { fn >>= 1; sn >>= 1; }
        } else {
            uint8_t t[32];
            pchie_anchor_node_hash(sr, c, t);
            memcpy(sr, t, 32);
        }
        fn >>= 1;
        sn >>= 1;
    }
    const bool ok = memcmp(fr, first_hash, 32) == 0 && memcmp(sr, second_hash, 32) == 0 && sn == 0;
    free(buf);
    return ok;
}

/* ---- HBS ---- */
static uint8_t hbs_coef(const uint8_t *S, int i) { return (uint8_t)((S[i / 2] >> (4 * (1 - (i % 2)))) & 0xF); }
static void put32(uint8_t *b, size_t *n, uint32_t v) {
    b[(*n)++] = (uint8_t)(v >> 24);
    b[(*n)++] = (uint8_t)(v >> 16);
    b[(*n)++] = (uint8_t)(v >> 8);
    b[(*n)++] = (uint8_t)v;
}
static void put16(uint8_t *b, size_t *n, uint16_t v) {
    b[(*n)++] = (uint8_t)(v >> 8);
    b[(*n)++] = (uint8_t)v;
}
static void hbs_qsum(const uint8_t Q[32], uint8_t S[34]) {
    memcpy(S, Q, 32);
    uint32_t sum = 0;
    for (int i = 0; i < 64; ++i) sum += 15 - hbs_coef(S, i);
    sum <<= 4;
    S[32] = (uint8_t)(sum >> 8);
    S[33] = (uint8_t)sum;
}
static void hbs_chain(const uint8_t I[16], uint32_t q, uint16_t i, uint8_t x[32], int from, int to) {
    uint8_t b[16 + 4 + 2 + 1 + 32];
    for (int j = from; j < to; ++j) {
        size_t n = 0;
        memcpy(b, I, 16);
        n = 16;
        put32(b, &n, q);
        put16(b, &n, i);
        b[n++] = (uint8_t)j;
        memcpy(b + n, x, 32);
        n += 32;
        pchie_sha256(b, n, x);
    }
}
static void hbs_msg_hash(const uint8_t I[16], uint32_t q, const uint8_t C[32], const uint8_t *msg, size_t mn, uint8_t out[32]) {
    uint8_t stack[16 + 4 + 2 + 32 + 256];
    uint8_t *b = stack;
    const size_t need = 16 + 4 + 2 + 32 + mn;
    if (need > sizeof stack) b = malloc(need);
    if (!b) { memset(out, 0, 32); return; }
    size_t n = 0;
    memcpy(b, I, 16);
    n = 16;
    put32(b, &n, q);
    put16(b, &n, 0x8181);
    memcpy(b + n, C, 32);
    n += 32;
    if (mn) memcpy(b + n, msg, mn);
    n += mn;
    pchie_sha256(b, n, out);
    if (b != stack) free(b);
}
static void hbs_ots_pub_from(const uint8_t I[16], uint32_t q, const uint8_t (*z)[32], uint8_t out[32]) {
    uint8_t b[16 + 4 + 2 + 32 * PCHIE_HBS_P];
    size_t n = 0;
    memcpy(b, I, 16);
    n = 16;
    put32(b, &n, q);
    put16(b, &n, 0x8080);
    for (int i = 0; i < PCHIE_HBS_P; ++i) { memcpy(b + n, z[i], 32); n += 32; }
    pchie_sha256(b, n, out);
}
static void hbs_leaf(const uint8_t I[16], uint32_t q, const uint8_t K[32], uint8_t out[32]) {
    uint8_t b[16 + 4 + 2 + 32];
    size_t n = 0;
    memcpy(b, I, 16);
    n = 16;
    put32(b, &n, PCHIE_HBS_LEAVES + q);
    put16(b, &n, 0x8282);
    memcpy(b + n, K, 32);
    n += 32;
    pchie_sha256(b, n, out);
}
static void hbs_inner(const uint8_t I[16], uint32_t r, const uint8_t l[32], const uint8_t rr[32], uint8_t out[32]) {
    uint8_t b[16 + 4 + 2 + 64];
    size_t n = 0;
    memcpy(b, I, 16);
    n = 16;
    put32(b, &n, r);
    put16(b, &n, 0x8383);
    memcpy(b + n, l, 32);
    n += 32;
    memcpy(b + n, rr, 32);
    n += 32;
    pchie_sha256(b, n, out);
}
static void hbs_x(const pchie_hbs_key *k, uint32_t q, uint16_t i, uint8_t out[32]) {
    uint8_t b[16 + 4 + 2 + 1 + 32];
    size_t n = 0;
    memcpy(b, k->I, 16);
    n = 16;
    put32(b, &n, q);
    put16(b, &n, i);
    b[n++] = 0xFF;
    memcpy(b + n, k->seed, 32);
    n += 32;
    pchie_sha256(b, n, out);
    pchie_wipe(b, sizeof b);
}
static void hbs_ots_pub(const pchie_hbs_key *k, uint32_t q, uint8_t out[32]) {
    uint8_t z[PCHIE_HBS_P][32];
    for (int i = 0; i < PCHIE_HBS_P; ++i) {
        hbs_x(k, q, (uint16_t)i, z[i]);
        hbs_chain(k->I, q, (uint16_t)i, z[i], 0, PCHIE_HBS_W);
    }
    hbs_ots_pub_from(k->I, q, z, out);
}
static bool hbs_build(pchie_hbs_key *k) {
    free(k->T);
    k->T = calloc(2 * PCHIE_HBS_LEAVES, 32);
    if (!k->T) return false;
    for (uint32_t q = 0; q < PCHIE_HBS_LEAVES; ++q) {
        uint8_t K[32];
        hbs_ots_pub(k, q, K);
        hbs_leaf(k->I, q, K, k->T[PCHIE_HBS_LEAVES + q]);
    }
    for (uint32_t r = PCHIE_HBS_LEAVES - 1; r >= 1; --r) hbs_inner(k->I, r, k->T[2 * r], k->T[2 * r + 1], k->T[r]);
    return true;
}
void pchie_hbs_key_wipe(pchie_hbs_key *k) {
    if (!k) return;
    pchie_wipe(k->seed, 32);
}
void pchie_hbs_key_free(pchie_hbs_key *k) {
    if (!k) return;
    pchie_hbs_key_wipe(k);
    free(k->T);
    memset(k, 0, sizeof *k);
}
bool pchie_hbs_key_generate(pchie_hbs_key *k, const char *label, const char **err) {
    memset(k, 0, sizeof *k);
    uint8_t ikm[64];
    if (!pchie_os_random_bytes(ikm, sizeof ikm)) { seterr(err, "no OS random generator for key generation"); return false; }
    uint8_t prk[32];
    pchie_hkdf_extract_sha256(NULL, 0, ikm, sizeof ikm, prk);
    uint8_t o[48];
    const char *e = "";
    const size_t ln = label ? strlen(label) : 0;
    if (!pchie_hkdf_expand_sha256(prk, 32, (const uint8_t *)(label ? label : ""), ln, o, 48, &e)) {
        pchie_wipe(ikm, sizeof ikm);
        pchie_wipe(prk, 32);
        seterr(err, e);
        return false;
    }
    memcpy(k->I, o, 16);
    memcpy(k->seed, o + 16, 32);
    k->next_q = 0;
    const bool ok = hbs_build(k);
    pchie_wipe(ikm, sizeof ikm);
    pchie_wipe(prk, 32);
    pchie_wipe(o, sizeof o);
    if (!ok) { seterr(err, "HBS key build failed"); pchie_hbs_key_free(k); return false; }
    return true;
}
bool pchie_hbs_key_from_seed(pchie_hbs_key *k, const uint8_t *I, size_t I_len, const uint8_t seed[32], uint32_t next_q,
                             const char **err) {
    memset(k, 0, sizeof *k);
    if (I_len != 16) { seterr(err, "bad I length"); return false; }
    memcpy(k->I, I, 16);
    memcpy(k->seed, seed, 32);
    k->next_q = next_q;
    if (!hbs_build(k)) { seterr(err, "HBS key build failed"); pchie_hbs_key_free(k); return false; }
    return true;
}
void pchie_hbs_pub(const pchie_hbs_key *k, uint8_t pub[48]) {
    memcpy(pub, k->I, 16);
    memcpy(pub + 16, k->T[1], 32);
}
bool pchie_hbs_sign(pchie_hbs_key *k, const uint8_t *msg, size_t n, uint8_t *sig, size_t *sig_len, const char **err) {
    if (k->next_q >= PCHIE_HBS_LEAVES) { seterr(err, "HBS key exhausted (1024 signatures)"); return false; }
    const uint32_t q = k->next_q++;
    uint8_t cb[32 + 4 + 1];
    size_t cn = 0;
    memcpy(cb, k->seed, 32);
    cn = 32;
    put32(cb, &cn, q);
    cb[cn++] = 'C';
    uint8_t C[32];
    pchie_sha256(cb, cn, C);
    pchie_wipe(cb, sizeof cb);
    uint8_t Q[32], S[34];
    hbs_msg_hash(k->I, q, C, msg, n, Q);
    hbs_qsum(Q, S);
    size_t o = 0;
    put32(sig, &o, q);
    memcpy(sig + o, C, 32);
    o += 32;
    for (int i = 0; i < PCHIE_HBS_P; ++i) {
        uint8_t x[32];
        hbs_x(k, q, (uint16_t)i, x);
        hbs_chain(k->I, q, (uint16_t)i, x, 0, hbs_coef(S, i));
        memcpy(sig + o, x, 32);
        o += 32;
    }
    for (uint32_t r = PCHIE_HBS_LEAVES + q; r > 1; r >>= 1) {
        memcpy(sig + o, k->T[r ^ 1], 32);
        o += 32;
    }
    if (sig_len) *sig_len = o;
    return true;
}
bool pchie_hbs_verify(const uint8_t pub[48], const uint8_t *msg, size_t n, const uint8_t *sig, size_t sig_len) {
    if (!pub || !sig || sig_len != PCHIE_HBS_SIG_LEN) return false;
    const uint8_t *I = pub;
    const uint8_t *root = pub + 16;
    const uint32_t q = ((uint32_t)sig[0] << 24) | ((uint32_t)sig[1] << 16) | ((uint32_t)sig[2] << 8) | sig[3];
    if (q >= PCHIE_HBS_LEAVES) return false;
    const uint8_t *C = sig + 4;
    uint8_t Q[32], S[34];
    hbs_msg_hash(I, q, C, msg, n, Q);
    hbs_qsum(Q, S);
    uint8_t z[PCHIE_HBS_P][32];
    for (int i = 0; i < PCHIE_HBS_P; ++i) {
        memcpy(z[i], sig + 36 + 32 * i, 32);
        hbs_chain(I, q, (uint16_t)i, z[i], hbs_coef(S, i), PCHIE_HBS_W);
    }
    uint8_t ots[32], node[32];
    hbs_ots_pub_from(I, q, z, ots);
    hbs_leaf(I, q, ots, node);
    uint32_t r = PCHIE_HBS_LEAVES + q;
    for (int l = 0; l < PCHIE_HBS_H; ++l, r >>= 1) {
        uint8_t sib[32], t[32];
        memcpy(sib, sig + 36 + 32 * (PCHIE_HBS_P + l), 32);
        if (r & 1) hbs_inner(I, r >> 1, sib, node, t);
        else hbs_inner(I, r >> 1, node, sib, t);
        memcpy(node, t, 32);
    }
    return memcmp(node, root, 32) == 0;
}

/* rest continues in anchor_records.c / this file below: records, fingerprint, files, keys, log */

void pchie_anchor_record_init(pchie_anchor_record *a) { memset(a, 0, sizeof *a); }
void pchie_anchor_record_free(pchie_anchor_record *a) {
    if (!a) return;
    free(a->run_id); free(a->label); free(a->weights_sha256); free(a->chain_head_sha256);
    free(a->prev_anchor_sha256); free(a->emitted_utc); free(a->chain_generation); free(a->epoch_id);
    free(a->receipt_sha256); free(a->receipt_sig_sha256);
    memset(a, 0, sizeof *a);
}
bool pchie_anchor_label_ok(const char *l) {
    return l && (!strcmp(l, "Official") || !strcmp(l, "Scratch") || !strcmp(l, "Provisional"));
}
bool pchie_anchor_canonical(const pchie_anchor_record *a, pchie_buf *out) {
    buf_reset(out);
    const char *rid = a->run_id ? a->run_id : "";
    const char *lab = a->label ? a->label : "";
    const char *w = a->weights_sha256 ? a->weights_sha256 : "";
    const char *h = a->chain_head_sha256 ? a->chain_head_sha256 : "";
    const char *p = a->prev_anchor_sha256 ? a->prev_anchor_sha256 : "";
    const char *t = a->emitted_utc ? a->emitted_utc : "";
    char nbuf[32];
    snprintf(nbuf, sizeof nbuf, "%llu", (unsigned long long)a->chain_length);
    /* C1-R05: a record carrying either receipt digest takes the v3 form. v1 and v2
     * records canonicalize exactly as before, so every established leaf is unchanged. */
    if ((a->receipt_sha256 && a->receipt_sha256[0]) || (a->receipt_sig_sha256 && a->receipt_sig_sha256[0])) {
        return pchie_buf_printf(out, "pchie.anchor.v3|run_id=%s|label=%s|weights_sha256=%s|chain_head_sha256=%s|chain_length=%s|chain_generation=%s|epoch_id=%s|receipt_sha256=%s|receipt_sig_sha256=%s|prev_anchor_sha256=%s|emitted_utc=%s",
                                rid, lab, w, h, nbuf, a->chain_generation ? a->chain_generation : "",
                                a->epoch_id ? a->epoch_id : "", a->receipt_sha256 ? a->receipt_sha256 : "",
                                a->receipt_sig_sha256 ? a->receipt_sig_sha256 : "", p, t);
    }
    if (!a->chain_generation || !a->chain_generation[0]) {
        return pchie_buf_printf(out, "pchie.anchor.v1|run_id=%s|label=%s|weights_sha256=%s|chain_head_sha256=%s|chain_length=%s|prev_anchor_sha256=%s|emitted_utc=%s",
                                rid, lab, w, h, nbuf, p, t);
    }
    return pchie_buf_printf(out, "pchie.anchor.v2|run_id=%s|label=%s|weights_sha256=%s|chain_head_sha256=%s|chain_length=%s|chain_generation=%s|epoch_id=%s|prev_anchor_sha256=%s|emitted_utc=%s",
                            rid, lab, w, h, nbuf, a->chain_generation, a->epoch_id ? a->epoch_id : "", p, t);
}
void pchie_anchor_record_hash(const pchie_anchor_record *a, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    (void)pchie_anchor_canonical(a, &b);
    pchie_sha256(b.data ? (const uint8_t *)b.data : (const uint8_t *)"", b.len, out);
    pchie_buf_free(&b);
}
static bool starts(const char *s, const char *p) { return s && p && !strncmp(s, p, strlen(p)); }
static bool hex64_ok(const char *s) {
    if (!s || strlen(s) != 64) return false;
    for (int i = 0; i < 64; ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}
bool pchie_anchor_record_parse(const char *line, pchie_anchor_record *out, const char **err) {
    pchie_anchor_record_init(out);
    const bool v3 = starts(line, "pchie.anchor.v3|");
    const bool v2 = starts(line, "pchie.anchor.v2|");
    if (!v3 && !v2 && !starts(line, "pchie.anchor.v1|")) { seterr(err, "not an anchor record"); return false; }
    const char *p = line + 16;
    while (*p) {
        const char *bar = strchr(p, '|');
        const size_t n = bar ? (size_t)(bar - p) : strlen(p);
        const char *eq = memchr(p, '=', n);
        if (!eq) { pchie_anchor_record_free(out); seterr(err, "bad field"); return false; }
        const size_t kn = (size_t)(eq - p);
        char key[64], val[1024];
        if (kn >= sizeof key || (n - kn - 1) >= sizeof val) { pchie_anchor_record_free(out); seterr(err, "bad field"); return false; }
        memcpy(key, p, kn); key[kn] = 0;
        memcpy(val, eq + 1, n - kn - 1); val[n - kn - 1] = 0;
        if (!strcmp(key, "run_id")) out->run_id = dup_str(val);
        else if (!strcmp(key, "label")) out->label = dup_str(val);
        else if (!strcmp(key, "weights_sha256")) out->weights_sha256 = dup_str(val);
        else if (!strcmp(key, "chain_head_sha256")) out->chain_head_sha256 = dup_str(val);
        else if (!strcmp(key, "chain_length")) out->chain_length = strtoull(val, NULL, 10);
        else if (!strcmp(key, "prev_anchor_sha256")) out->prev_anchor_sha256 = dup_str(val);
        else if (!strcmp(key, "emitted_utc")) out->emitted_utc = dup_str(val);
        else if ((v2 || v3) && !strcmp(key, "chain_generation")) out->chain_generation = dup_str(val);
        else if ((v2 || v3) && !strcmp(key, "epoch_id")) out->epoch_id = dup_str(val);
        else if (v3 && !strcmp(key, "receipt_sha256")) out->receipt_sha256 = dup_str(val);
        else if (v3 && !strcmp(key, "receipt_sig_sha256")) out->receipt_sig_sha256 = dup_str(val);
        else { pchie_anchor_record_free(out); seterr(err, "unknown field"); return false; }
        p += n;
        if (*p == '|') ++p;
    }
    if (v2 && (!out->chain_generation || !out->chain_generation[0] || !out->epoch_id || !out->epoch_id[0])) {
        pchie_anchor_record_free(out);
        seterr(err, "v2 anchor record needs chain_generation and epoch_id");
        return false;
    }
    if (v3) {
        /* C1-R05: v3 exists to bind the receipt. At least one receipt digest must be
         * present, each present digest must be a full SHA-256 hex, and the generation
         * pair follows the v2 discipline (both set or both empty). The canonical
         * round-trip below rejects anything else, including a v3 record whose fields
         * would canonicalize to v1 or v2. */
        const bool has_r = out->receipt_sha256 && out->receipt_sha256[0];
        const bool has_s = out->receipt_sig_sha256 && out->receipt_sig_sha256[0];
        const bool gen_set = out->chain_generation && out->chain_generation[0];
        const bool epoch_set = out->epoch_id && out->epoch_id[0];
        if ((!has_r && !has_s) || (has_r && !hex64_ok(out->receipt_sha256)) ||
            (has_s && !hex64_ok(out->receipt_sig_sha256)) || (gen_set != epoch_set)) {
            pchie_anchor_record_free(out);
            seterr(err, "v3 anchor record needs at least one well-formed receipt digest and a "
                        "consistent chain_generation/epoch_id pair");
            return false;
        }
    }
    pchie_buf c;
    pchie_buf_init(&c);
    (void)pchie_anchor_canonical(out, &c);
    const bool ok = c.data && !strcmp(pchie_buf_cstr(&c), line);
    pchie_buf_free(&c);
    if (!ok) { pchie_anchor_record_free(out); seterr(err, "non-canonical anchor record"); return false; }
    return true;
}

void pchie_sth_init(pchie_sth *s) { memset(s, 0, sizeof *s); }
void pchie_sth_free(pchie_sth *s) {
    if (!s) return;
    free(s->log_id); free(s->timestamp_utc); free(s->sig);
    memset(s, 0, sizeof *s);
}
bool pchie_sth_signed_text(const pchie_sth *s, pchie_buf *out) {
    buf_reset(out);
    char root[65], nbuf[32];
    pchie_hex(s->root, 32, root);
    snprintf(nbuf, sizeof nbuf, "%llu", (unsigned long long)s->tree_size);
    return pchie_buf_printf(out, "pchie.sth.v1|log_id=%s|tree_size=%s|root=%s|timestamp_utc=%s", s->log_id ? s->log_id : "",
                            nbuf, root, s->timestamp_utc ? s->timestamp_utc : "");
}
bool pchie_sth_line(const pchie_sth *s, pchie_buf *out) {
    if (!pchie_sth_signed_text(s, out)) return false;
    char hx[2 * PCHIE_HBS_SIG_LEN + 1];
    pchie_hex(s->sig, s->sig_len, hx);
    return pchie_buf_printf(out, "|sig=%s", hx);
}
bool pchie_sth_parse(const char *line, pchie_sth *out, const char **err) {
    pchie_sth_init(out);
    const char *psig = line ? strrchr(line, '|') : NULL;
    if (!psig || strncmp(psig, "|sig=", 5) != 0) { seterr(err, "bad sth"); return false; }
    /* rfind "|sig=" */
    const char *found = NULL;
    for (const char *q = line; (q = strstr(q, "|sig=")); ++q) found = q;
    if (!found) { seterr(err, "bad sth"); return false; }
    uint8_t sigbuf[PCHIE_HBS_SIG_LEN + 8];
    size_t sn = 0;
    if (!pchie_anchor_unhex(found + 5, sigbuf, sizeof sigbuf, &sn, err)) { seterr(err, "bad sth"); return false; }
    out->sig = malloc(sn ? sn : 1);
    if (!out->sig) return false;
    if (sn) memcpy(out->sig, sigbuf, sn);
    out->sig_len = sn;
    const size_t pre = (size_t)(found - line);
    char *head = malloc(pre + 1);
    if (!head) { pchie_sth_free(out); return false; }
    memcpy(head, line, pre);
    head[pre] = 0;
    char *save = NULL, *tok = strtok_r(head, "|", &save);
    if (!tok || strcmp(tok, "pchie.sth.v1") != 0) { free(head); pchie_sth_free(out); seterr(err, "bad sth tag"); return false; }
    while ((tok = strtok_r(NULL, "|", &save))) {
        char *eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = tok, *v = eq + 1;
        if (!strcmp(k, "log_id")) out->log_id = dup_str(v);
        else if (!strcmp(k, "tree_size")) out->tree_size = strtoull(v, NULL, 10);
        else if (!strcmp(k, "root")) {
            if (!pchie_anchor_unhex32(v, out->root, err)) { free(head); pchie_sth_free(out); return false; }
        } else if (!strcmp(k, "timestamp_utc")) out->timestamp_utc = dup_str(v);
    }
    free(head);
    pchie_buf got;
    pchie_buf_init(&got);
    (void)pchie_sth_line(out, &got);
    const bool ok = got.data && !strcmp(pchie_buf_cstr(&got), line);
    pchie_buf_free(&got);
    if (!ok) { pchie_sth_free(out); seterr(err, "non-canonical sth"); return false; }
    return true;
}
bool pchie_cosig_text(const char *witness, const pchie_sth *s, pchie_buf *out) {
    buf_reset(out);
    char root[65], nbuf[32];
    pchie_hex(s->root, 32, root);
    snprintf(nbuf, sizeof nbuf, "%llu", (unsigned long long)s->tree_size);
    return pchie_buf_printf(out, "pchie.cosig.v1|witness=%s|log_id=%s|tree_size=%s|root=%s", witness ? witness : "",
                            s->log_id ? s->log_id : "", nbuf, root);
}

static bool fingerprint_impl(const char *chain_head_hex, const uint8_t *prefix, size_t pn, const char *run_id, uint8_t version,
                             int iterations, char out[72], const char **err) {
    uint8_t head[32];
    if (!pchie_anchor_unhex32(chain_head_hex, head, err)) return false;
    const size_t rn = run_id ? strlen(run_id) : 0;
    uint8_t halves[64];
    for (uint8_t part = 1; part <= 2; ++part) {
        const size_t bn = 3 + 32 + pn + rn;
        uint8_t *b = malloc(bn);
        if (!b) return false;
        b[0] = 0x00;
        b[1] = version;
        b[2] = part;
        memcpy(b + 3, head, 32);
        if (pn) memcpy(b + 35, prefix, pn);
        if (rn) memcpy(b + 35 + pn, run_id, rn);
        uint8_t h[32];
        pchie_sha256(b, bn, h);
        free(b);
        for (int i = 0; i < iterations; ++i) {
            uint8_t c[64];
            memcpy(c, h, 32);
            memcpy(c + 32, head, 32);
            pchie_sha256(c, 64, h);
        }
        memcpy(halves + 32 * (part - 1), h, 32);
    }
    out[0] = 0;
    char *w = out;
    for (int g = 0; g < 12; ++g) {
        uint64_t v = 0;
        for (int j = 0; j < 5; ++j) v = (v << 8) | halves[g * 5 + j];
        if (g) *w++ = ' ';
        sprintf(w, "%05llu", (unsigned long long)(v % 100000));
        w += 5;
    }
    *w = 0;
    return true;
}
bool pchie_fingerprint(const char *chain_head_hex, const char *run_id, int iterations, char out[72]) {
    const char *err = "";
    if (iterations <= 0) iterations = PCHIE_FP_ITERS;
    return fingerprint_impl(chain_head_hex, NULL, 0, run_id, 0x01, iterations, out, &err);
}
bool pchie_fingerprint_for(const char *chain_head_hex, const char *run_id, const char *chain_generation, int iterations,
                           char out[72]) {
    const char *err = "";
    if (iterations <= 0) iterations = PCHIE_FP_ITERS;
    if (!chain_generation || !chain_generation[0]) return pchie_fingerprint(chain_head_hex, run_id, iterations, out);
    const uint32_t ln = (uint32_t)strlen(chain_generation);
    uint8_t *g = malloc(4 + ln);
    if (!g) return false;
    g[0] = (uint8_t)(ln >> 24);
    g[1] = (uint8_t)(ln >> 16);
    g[2] = (uint8_t)(ln >> 8);
    g[3] = (uint8_t)ln;
    memcpy(g + 4, chain_generation, ln);
    const bool ok = fingerprint_impl(chain_head_hex, g, 4 + ln, run_id, 0x02, iterations, out, &err);
    free(g);
    return ok;
}

static void strip_cr(char *line) {
    size_t n = strlen(line);
    if (n && line[n - 1] == '\r') line[n - 1] = 0;
}
bool pchie_rederive_visnav_chain(const char *path, uint8_t head[32], uint64_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    memset(head, 0, 32);
    *len = 0;
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&line, &cap, f)) >= 0) {
        if (n && line[n - 1] == '\n') line[n - 1] = 0;
        strip_cr(line);
        if (!line[0]) continue;
        uint8_t lh[32], b[64];
        pchie_sha256((const uint8_t *)line, strlen(line), lh);
        memcpy(b, head, 32);
        memcpy(b + 32, lh, 32);
        pchie_sha256(b, 64, head);
        ++*len;
    }
    free(line);
    fclose(f);
    return true;
}
void pchie_ratchet_epoch_id(uint32_t epoch, const uint8_t *commit, size_t n, char *out, size_t cap) {
    char hx[2 * 64 + 1];
    pchie_hex(commit, n, hx);
    snprintf(out, cap, "%u:%s", epoch, hx);
}
bool pchie_is_ratchet_chain_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char *line = NULL;
    size_t cap = 0;
    const ssize_t n = getline(&line, &cap, f);
    fclose(f);
    if (n < 0) { free(line); return false; }
    if (n && line[n - 1] == '\n') line[n - 1] = 0;
    strip_cr(line);
    const bool ok = !strcmp(line, PCHIE_RATCHET_FILE_TAG);
    free(line);
    return ok;
}
bool pchie_ratchet_file_generation_copy(const char *path, char *out, size_t cap) {
    out[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char *l = NULL;
    size_t c = 0;
    if (getline(&l, &c, f) < 0) { fclose(f); free(l); return false; }
    strip_cr(l);
    if (l[strlen(l) ? strlen(l) - 1 : 0] == '\n') l[strlen(l) - 1] = 0; /* already stripped nl in getline below */
    /* reline */
    fclose(f);
    f = fopen(path, "rb");
    free(l);
    l = NULL;
    c = 0;
    ssize_t n = getline(&l, &c, f);
    if (n < 0) { fclose(f); free(l); return false; }
    if (n && l[n - 1] == '\n') l[n - 1] = 0;
    strip_cr(l);
    if (strcmp(l, PCHIE_RATCHET_FILE_TAG) != 0) { fclose(f); free(l); return false; }
    n = getline(&l, &c, f);
    fclose(f);
    if (n < 0) { free(l); return false; }
    if (n && l[n - 1] == '\n') l[n - 1] = 0;
    strip_cr(l);
    const char *p = strstr(l, "|generation=");
    if (!p) { free(l); return false; }
    p += 12;
    const char *e = strchr(p, '|');
    const size_t gn = e ? (size_t)(e - p) : strlen(p);
    if (gn >= cap) { free(l); return false; }
    memcpy(out, p, gn);
    out[gn] = 0;
    free(l);
    return true;
}

static bool split_kv(const char *line, char *tag, size_t tcap, char ***keys, char ***vals, size_t *n, const char **err) {
    *keys = *vals = NULL;
    *n = 0;
    const char *bar = strchr(line, '|');
    size_t tn = bar ? (size_t)(bar - line) : strlen(line);
    if (tn >= tcap) { seterr(err, "bad field"); return false; }
    memcpy(tag, line, tn);
    tag[tn] = 0;
    const char *p = bar ? bar + 1 : line + tn;
    while (*p) {
        const char *b2 = strchr(p, '|');
        const size_t fl = b2 ? (size_t)(b2 - p) : strlen(p);
        const char *eq = memchr(p, '=', fl);
        if (!eq) { seterr(err, "bad field"); return false; }
        char *k = malloc((size_t)(eq - p) + 1);
        char *v = malloc(fl - (size_t)(eq - p));
        if (!k || !v) return false;
        memcpy(k, p, (size_t)(eq - p));
        k[eq - p] = 0;
        memcpy(v, eq + 1, fl - (size_t)(eq - p) - 1);
        v[fl - (size_t)(eq - p) - 1] = 0;
        char **nk = realloc(*keys, (*n + 1) * sizeof *nk);
        char **nv = realloc(*vals, (*n + 1) * sizeof *nv);
        if (!nk || !nv) return false;
        *keys = nk;
        *vals = nv;
        (*keys)[*n] = k;
        (*vals)[*n] = v;
        ++*n;
        p += fl;
        if (*p == '|') ++p;
    }
    return true;
}
static const char *kv_get(char **keys, char **vals, size_t n, const char *k) {
    for (size_t i = 0; i < n; ++i)
        if (!strcmp(keys[i], k)) return vals[i];
    return NULL;
}
static bool kv_has(char **keys, size_t n, const char *k) {
    for (size_t i = 0; i < n; ++i)
        if (!strcmp(keys[i], k)) return true;
    return false;
}
static void kv_free(char **keys, char **vals, size_t n) {
    for (size_t i = 0; i < n; ++i) { free(keys[i]); free(vals[i]); }
    free(keys);
    free(vals);
}

pchie_ratchet_file_result pchie_rederive_ratchet_chain(const char *path, const uint8_t *secret_salt, size_t salt_len) {
    pchie_ratchet_file_result R;
    memset(&R, 0, sizeof R);
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(R.error, sizeof R.error, "cannot read chain file"); return R; }
    char **L = NULL;
    size_t nL = 0, capL = 0;
    char *line = NULL;
    size_t cap = 0;
    ssize_t gn;
    while ((gn = getline(&line, &cap, f)) >= 0) {
        if (gn && line[gn - 1] == '\n') line[gn - 1] = 0;
        strip_cr(line);
        if (!line[0]) continue;
        if (nL == capL) {
            capL = capL ? capL * 2 : 16;
            char **p = realloc(L, capL * sizeof *p);
            if (!p) { fclose(f); free(line); return R; }
            L = p;
        }
        L[nL++] = dup_str(line);
    }
    free(line);
    fclose(f);
    if (!nL || strcmp(L[0], PCHIE_RATCHET_FILE_TAG) != 0) {
        snprintf(R.error, sizeof R.error, "not a ratcheted chain file (no pchie.ratchet.v2.chainfile header)");
        goto done;
    }
    if (nL < 2) { snprintf(R.error, sizeof R.error, "missing genesis line"); goto done; }
    char tag[32], **keys = NULL, **vals = NULL;
    size_t nk = 0;
    const char *err = "";
    if (!split_kv(L[1], tag, sizeof tag, &keys, &vals, &nk, &err)) {
        snprintf(R.error, sizeof R.error, "malformed chain file: %s", err);
        goto done;
    }
    if (strcmp(tag, "genesis") != 0) { snprintf(R.error, sizeof R.error, "line 2 is not genesis"); kv_free(keys, vals, nk); goto done; }
    const char *generation = kv_get(keys, vals, nk, "generation");
    if (!generation || !pchie_is_ratchet_generation(generation)) {
        snprintf(R.error, sizeof R.error, "unknown chain generation %s", generation ? generation : "");
        kv_free(keys, vals, nk);
        goto done;
    }
    pchie_ratchet_genesis gen;
    pchie_ratchet_genesis_init(&gen);
    gen.generation = generation;
    gen.run_id = kv_get(keys, vals, nk, "run_id");
    gen.harness_version = kv_get(keys, vals, nk, "harness");
    if (!gen.run_id || !gen.harness_version) {
        snprintf(R.error, sizeof R.error, "malformed chain file: missing genesis field");
        kv_free(keys, vals, nk);
        goto done;
    }
    const char *wh = kv_get(keys, vals, nk, "weights_sha256");
    if (!wh || !pchie_anchor_unhex32(wh, gen.weights_sha256, &err)) {
        snprintf(R.error, sizeof R.error, "malformed chain file: %s", err);
        kv_free(keys, vals, nk);
        goto done;
    }
    gen.weights_len = 32;
    if (!strcmp(generation, PCHIE_RATCHET_SALTED_GENERATION_ID)) {
        if (!secret_salt || !salt_len) {
            snprintf(R.error, sizeof R.error, "secret-salt genesis: the salt is required to re-derive this chain (recomputable chains need none)");
            kv_free(keys, vals, nk);
            goto done;
        }
        if (!pchie_ratchet_genesis_with_secret_salt(&gen, secret_salt, salt_len)) {
            snprintf(R.error, sizeof R.error, "malformed chain file: bad salt");
            kv_free(keys, vals, nk);
            goto done;
        }
        uint8_t sc[32];
        char sch[65];
        if (!pchie_ratchet_salt_commitment(&gen, sc)) { kv_free(keys, vals, nk); goto done; }
        pchie_hex(sc, 32, sch);
        const char *want = kv_get(keys, vals, nk, "salt_commitment");
        if (!kv_has(keys, nk, "salt_commitment") || strcmp(sch, want) != 0) {
            snprintf(R.error, sizeof R.error, "secret-salt genesis: the salt does not match the chain's salt commitment");
            pchie_wipe(gen.secret_salt, sizeof gen.secret_salt);
            kv_free(keys, vals, nk);
            goto done;
        }
    } else if (kv_has(keys, nk, "salt_commitment")) {
        snprintf(R.error, sizeof R.error, "salt commitment on a recomputable chain");
        kv_free(keys, vals, nk);
        goto done;
    }
    snprintf(R.generation, sizeof R.generation, "%s", gen.generation);
    snprintf(R.genesis_run_id, sizeof R.genesis_run_id, "%s", gen.run_id);
    snprintf(R.epoch_run_id, sizeof R.epoch_run_id, "%s", gen.run_id);
    pchie_hex(gen.weights_sha256, 32, R.weights_sha256);
    snprintf(R.harness, sizeof R.harness, "%s", gen.harness_version);
    uint8_t ck[32], head[32];
    if (!pchie_ratchet_genesis_state(&gen, ck, &err)) {
        snprintf(R.error, sizeof R.error, "malformed chain file: %s", err);
        pchie_wipe(gen.secret_salt, sizeof gen.secret_salt);
        kv_free(keys, vals, nk);
        goto done;
    }
    pchie_ratchet_genesis_head(ck, head);
    pchie_bytebuf gb;
    pchie_bytes_init(&gb);
    (void)pchie_ratchet_genesis_bytes(&gen, &gb, &err);
    uint8_t commit[32];
    pchie_sha256(gb.p, gb.n, commit);
    pchie_bytes_free(&gb);
    uint64_t num = 0;
    uint32_t epoch = 0;
    kv_free(keys, vals, nk);
    keys = vals = NULL;
    nk = 0;
    for (size_t i = 2; i < nL; ++i) {
        if (!split_kv(L[i], tag, sizeof tag, &keys, &vals, &nk, &err)) {
            snprintf(R.error, sizeof R.error, "malformed chain file: %s", err);
            goto wipe;
        }
        const char *ns = kv_get(keys, vals, nk, "n");
        if (!ns || strtoull(ns, NULL, 10) != num + 1) {
            snprintf(R.error, sizeof R.error, "line %zu: entry number %s where %llu was expected", i + 1, ns ? ns : "?",
                     (unsigned long long)(num + 1));
            kv_free(keys, vals, nk);
            goto wipe;
        }
        if (!strcmp(tag, "step")) {
            pchie_chain_record r;
            const char *ks = kv_get(keys, vals, nk, "kind");
            const char *ps = kv_get(keys, vals, nk, "payload");
            const char *ss = kv_get(keys, vals, nk, "seal");
            uint8_t payload[4096];
            size_t pn = 0;
            if (!ks || !ps || !ss || !pchie_anchor_unhex(ps, payload, sizeof payload, &pn, &err)) {
                snprintf(R.error, sizeof R.error, "malformed chain file: %s", err);
                kv_free(keys, vals, nk);
                goto wipe;
            }
            r.kind = (uint32_t)strtoul(ks, NULL, 10);
            r.payload = payload;
            r.payload_len = pn;
            uint8_t mk[32], s[32];
            pchie_ratchet_step_key(ck, mk);
            pchie_ratchet_seal(mk, head, num + 1, &r, s);
            char shx[65];
            pchie_hex(s, 32, shx);
            if (strcmp(shx, ss) != 0) {
                snprintf(R.error, sizeof R.error, "line %zu: seal of entry %llu does not re-derive", i + 1,
                         (unsigned long long)(num + 1));
                pchie_wipe(mk, 32);
                kv_free(keys, vals, nk);
                goto wipe;
            }
            uint8_t next[32];
            pchie_ratchet_advance(ck, s, next);
            pchie_wipe(mk, 32);
            pchie_wipe(ck, 32);
            memcpy(ck, next, 32);
            memcpy(head, s, 32);
        } else if (!strcmp(tag, "epoch")) {
            const uint32_t e = (uint32_t)strtoul(kv_get(keys, vals, nk, "epoch") ? kv_get(keys, vals, nk, "epoch") : "0", NULL, 10);
            const char *pl = kv_get(keys, vals, nk, "parent_length");
            const char *ph = kv_get(keys, vals, nk, "parent_head");
            char hh[65];
            pchie_hex(head, 32, hh);
            if (!pl || strtoull(pl, NULL, 10) != num || !ph || strcmp(ph, hh) != 0) {
                snprintf(R.error, sizeof R.error, "line %zu: epoch parent is not the current head (not one straight line)", i + 1);
                kv_free(keys, vals, nk);
                goto wipe;
            }
            if (e != epoch + 1) {
                snprintf(R.error, sizeof R.error, "line %zu: epoch %u where %u was expected", i + 1, e, epoch + 1);
                kv_free(keys, vals, nk);
                goto wipe;
            }
            uint8_t detail[32];
            const char *ds = kv_get(keys, vals, nk, "detail_sha256");
            if (!ds || !pchie_anchor_unhex32(ds, detail, &err)) {
                snprintf(R.error, sizeof R.error, "malformed chain file: %s", err);
                kv_free(keys, vals, nk);
                goto wipe;
            }
            uint8_t cmt[32];
            if (!pchie_ratchet_epoch_commitment(e, head, num, kv_get(keys, vals, nk, "event"), kv_get(keys, vals, nk, "run_id"),
                                                detail, 32, cmt, &err)) {
                snprintf(R.error, sizeof R.error, "malformed chain file: %s", err);
                kv_free(keys, vals, nk);
                goto wipe;
            }
            pchie_wipe(ck, 32);
            pchie_ratchet_reroot_state(head, cmt, ck);
            pchie_ratchet_reroot_head(ck, cmt, head);
            char hx[65];
            pchie_hex(head, 32, hx);
            const char *want = kv_get(keys, vals, nk, "head");
            if (!want || strcmp(hx, want) != 0) {
                snprintf(R.error, sizeof R.error, "line %zu: epoch head does not re-derive", i + 1);
                kv_free(keys, vals, nk);
                goto wipe;
            }
            epoch = e;
            memcpy(commit, cmt, 32);
            snprintf(R.epoch_run_id, sizeof R.epoch_run_id, "%s", kv_get(keys, vals, nk, "run_id"));
        } else {
            snprintf(R.error, sizeof R.error, "line %zu: unknown entry type %s", i + 1, tag);
            kv_free(keys, vals, nk);
            goto wipe;
        }
        kv_free(keys, vals, nk);
        keys = vals = NULL;
        nk = 0;
        ++num;
    }
    memcpy(R.head, head, 32);
    R.length = num;
    pchie_ratchet_epoch_id(epoch, commit, 32, R.epoch_id, sizeof R.epoch_id);
    R.ok = true;
wipe:
    pchie_wipe(ck, 32);
    pchie_wipe(gen.secret_salt, sizeof gen.secret_salt);
done:
    for (size_t i = 0; i < nL; ++i) free(L[i]);
    free(L);
    return R;
}

bool pchie_ratchet_file_writer_open(pchie_ratchet_file_writer *w, const char *path, pchie_hash_chain *c, const char **err) {
    memset(w, 0, sizeof *w);
    w->c = c;
    w->f = fopen(path, "wb");
    if (!w->f) { seterr(err, "cannot write chain file"); return false; }
    const pchie_ratchet_genesis *g = &c->genesis;
    char wh[65];
    pchie_hex(g->weights_sha256, g->weights_len ? g->weights_len : 32, wh);
    fprintf(w->f, "%s\ngenesis|generation=%s|run_id=%s|weights_sha256=%s|harness=%s", PCHIE_RATCHET_FILE_TAG,
            c->generation[0] ? c->generation : (g->generation ? g->generation : PCHIE_RATCHET_GENERATION_ID),
            c->run_id, wh, c->harness_version);
    if (g->salt_len) {
        uint8_t sc[32];
        char sch[65];
        if (!pchie_ratchet_salt_commitment(g, sc)) { fclose(w->f); w->f = NULL; return false; }
        pchie_hex(sc, 32, sch);
        fprintf(w->f, "|salt_commitment=%s", sch);
    }
    fputc('\n', w->f);
    return true;
}
bool pchie_ratchet_file_writer_copy_entries(pchie_ratchet_file_writer *w, const char *parent_path, const char **err) {
    FILE *in = fopen(parent_path, "rb");
    if (!in) { seterr(err, "cannot read parent"); return false; }
    char *l = NULL;
    size_t cap = 0;
    int i = 0;
    ssize_t n;
    while ((n = getline(&l, &cap, in)) >= 0) {
        if (n && l[n - 1] == '\n') l[n - 1] = 0;
        strip_cr(l);
        if (i++ >= 2 && l[0]) fprintf(w->f, "%s\n", l);
    }
    free(l);
    fclose(in);
    return true;
}
bool pchie_ratchet_file_writer_append(pchie_ratchet_file_writer *w, const pchie_chain_record *r, const char **err) {
    if (!pchie_chain_append(w->c, r, err)) return false;
    uint8_t h[32];
    pchie_chain_head(w->c, h);
    char hx[65], *pay = malloc(r->payload_len * 2 + 1);
    if (!pay) return false;
    pchie_hex(h, 32, hx);
    pchie_hex(r->payload, r->payload_len, pay);
    fprintf(w->f, "step|n=%zu|kind=%u|payload=%s|seal=%s\n", pchie_chain_length(w->c), r->kind, pay, hx);
    free(pay);
    return true;
}
bool pchie_ratchet_file_writer_reroot(pchie_ratchet_file_writer *w, const char *event, const char *run_id, const uint8_t *detail,
                                      size_t detail_len, const char **err) {
    uint8_t ph[32];
    pchie_chain_head(w->c, ph);
    const size_t pl = pchie_chain_length(w->c);
    if (!pchie_chain_reroot(w->c, event, run_id, detail, detail_len, err)) return false;
    uint8_t nh[32];
    pchie_chain_head(w->c, nh);
    char phx[65], nhx[65], dhx[2 * 64 + 1];
    pchie_hex(ph, 32, phx);
    pchie_hex(nh, 32, nhx);
    pchie_hex(detail, detail_len, dhx);
    fprintf(w->f, "epoch|n=%zu|epoch=%u|parent_length=%zu|parent_head=%s|event=%s|run_id=%s|detail_sha256=%s|head=%s\n",
            pchie_chain_length(w->c), w->c->epoch, pl, phx, event, run_id, dhx, nhx);
    return true;
}
void pchie_ratchet_file_writer_close(pchie_ratchet_file_writer *w) {
    if (w && w->f) { fclose(w->f); w->f = NULL; }
}

/* ---- path / file helpers ---- */
bool pchie_anchor_mkdir_p(const char *path) {
    if (!path || !path[0]) return false;
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return false;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return false;
    return true;
}
bool pchie_anchor_slurp(const char *path, char **out, size_t *n, const char **err) {
    *out = NULL;
    if (n) *n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) { seterr(err, "cannot read"); return false; }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    const long sz = ftell(f);
    if (sz < 0) { fclose(f); return false; }
    rewind(f);
    char *b = malloc((size_t)sz + 1);
    if (!b) { fclose(f); return false; }
    const size_t got = fread(b, 1, (size_t)sz, f);
    fclose(f);
    b[got] = 0;
    *out = b;
    if (n) *n = got;
    return true;
}
bool pchie_anchor_spit(const char *path, const char *data, const char **err) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    char *slash = strrchr(tmp, '/');
    if (slash) {
        *slash = 0;
        if (tmp[0] && !pchie_anchor_mkdir_p(tmp)) { seterr(err, "cannot mkdir"); return false; }
    }
    return pchie_anchor_durable_write(path, data ? data : "", data ? strlen(data) : 0, err);
}
char *pchie_anchor_trim_dup(const char *s) {
    if (!s) return dup_str("");
    const size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
    while (*p == 0 ? 0 : 0) {}
    size_t m = strlen(p);
    while (m && (p[m - 1] == '\n' || p[m - 1] == '\r' || p[m - 1] == ' ')) p[--m] = 0;
    return p;
}
bool pchie_anchor_now_utc(char out[32]) {
    time_t t = time(NULL);
    struct tm g;
    if (!gmtime_r(&t, &g)) return false;
    strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &g);
    return true;
}
bool pchie_witness_id_ok(const char *id) {
    if (!id || !id[0] || strlen(id) > 64 || id[0] == '.' || id[0] == '-') return false;
    for (const char *p = id; *p; ++p) {
        const char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
            return false;
    }
    return strstr(id, "..") == NULL;
}
const char *pchie_require_witness_id(const char *id, const char **err) {
    if (!pchie_witness_id_ok(id)) {
        seterr(err, "bad witness id (letters, digits, '-', '_', '.'; at most 64; no leading '.' or '-')");
        return NULL;
    }
    return id;
}

/* kvfile / lines used by keys */
static bool read_lines(const char *path, char ***out, size_t *n) {
    *out = NULL;
    *n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return true; /* missing: empty */
    char *line = NULL;
    size_t cap = 0;
    ssize_t gn;
    size_t capv = 0;
    while ((gn = getline(&line, &cap, f)) >= 0) {
        if (gn && line[gn - 1] == '\n') line[gn - 1] = 0;
        strip_cr(line);
        if (!line[0]) continue;
        if (*n == capv) {
            capv = capv ? capv * 2 : 8;
            char **p = realloc(*out, capv * sizeof *p);
            if (!p) { fclose(f); free(line); return false; }
            *out = p;
        }
        (*out)[(*n)++] = dup_str(line);
    }
    free(line);
    fclose(f);
    return true;
}

bool pchie_anchor_keygen(const char *dir, const char *label, const char **err) {
    if (!pchie_anchor_mkdir_p(dir)) { seterr(err, "cannot mkdir"); return false; }
    pchie_hbs_key k;
    if (!pchie_hbs_key_generate(&k, label, err)) return false;
    char kp[1024], pp[1024];
    snprintf(kp, sizeof kp, "%s/signing.key", dir);
    snprintf(pp, sizeof pp, "%s/public.key", dir);
    if (!pchie_anchor_save_key(kp, &k, err)) { pchie_hbs_key_free(&k); return false; }
    uint8_t pub[48];
    char hx[97];
    pchie_hbs_pub(&k, pub);
    pchie_hex(pub, 48, hx);
    char line[128];
    snprintf(line, sizeof line, "%s\n", hx);
    const bool ok = pchie_anchor_spit(pp, line, err);
    pchie_hbs_key_free(&k);
    return ok;
}
bool pchie_anchor_load_key(const char *path, pchie_hbs_key *k, const char **err) {
    char **lines = NULL;
    size_t n = 0;
    if (!read_lines(path, &lines, &n)) return false;
    const char *Is = NULL, *seed = NULL, *nq = NULL;
    for (size_t i = 0; i < n; ++i) {
        if (lines[i][0] == '#') continue;
        char *eq = strchr(lines[i], '=');
        if (!eq) continue;
        *eq = 0;
        if (!strcmp(lines[i], "I")) Is = eq + 1;
        else if (!strcmp(lines[i], "seed")) seed = eq + 1;
        else if (!strcmp(lines[i], "next_q")) nq = eq + 1;
    }
    uint8_t I[32], sd[32];
    size_t In = 0;
    if (!Is || !seed || !nq || !pchie_anchor_unhex(Is, I, sizeof I, &In, err) || !pchie_anchor_unhex32(seed, sd, err)) {
        for (size_t i = 0; i < n; ++i) { pchie_wipe(lines[i], strlen(lines[i])); free(lines[i]); }
        free(lines);
        return false;
    }
    const bool ok = pchie_hbs_key_from_seed(k, I, In, sd, (uint32_t)strtoul(nq, NULL, 10), err);
    pchie_wipe(sd, 32);
    for (size_t i = 0; i < n; ++i) { pchie_wipe(lines[i], strlen(lines[i])); free(lines[i]); }
    free(lines);
    return ok;
}
bool pchie_anchor_save_key(const char *path, const pchie_hbs_key *k, const char **err) {
    char Ihx[33], shx[65];
    pchie_hex(k->I, 16, Ihx);
    pchie_hex(k->seed, 32, shx);
    char *text = NULL;
    if (asprintf(&text,
                 "# SECRET scratch signing key (PCHIE-HBS, RFC8554-modeled). Keep it on the machine that holds the log.\nI=%s\nseed=%s\nnext_q=%u\n",
                 Ihx, shx, k->next_q) < 0)
        return false;
    const bool ok = pchie_anchor_spit(path, text, err);
    pchie_wipe(text, strlen(text));
    free(text);
    pchie_wipe(shx, sizeof shx);
    return ok;
}
bool pchie_anchor_sign_persist(const char *key_path, const char *text, uint8_t *sig, size_t *sig_len, const char **err) {
    char lockp[1088];
    snprintf(lockp, sizeof lockp, "%s.lock", key_path);
    pchie_anchor_lock lk;
    char lerr[160];
    if (!pchie_anchor_lock_acquire(&lk, lockp, lerr, sizeof lerr)) {
        seterr(err, (lerr[0] && strstr(lerr, "anchor busy")) ? PCHIE_ANCHOR_BUSY : "cannot open signing-key lock");
        return false;
    }
    pchie_hbs_key k;
    memset(&k, 0, sizeof k);
    if (!pchie_anchor_load_key(key_path, &k, err)) { pchie_anchor_lock_release(&lk); return false; }
    if (k.next_q >= PCHIE_HBS_LEAVES) {
        pchie_hbs_key_free(&k);
        pchie_anchor_lock_release(&lk);
        seterr(err, "signing key exhausted: every one-time leaf has been used");
        return false;
    }
    /* P2 (register claim P2-ANCHOR-DEADBUILD): the advanced key persisted here
     * carries only I, the seed, and next_q (pchie_anchor_save_key serializes
     * exactly those), so the second full HBS tree build the old code performed
     * for it was dead work: roughly a million SHA-256 evaluations inside the
     * signing lock on every emit, doubling the critical section the anchor
     * log lock is held across in pchie_anchor_make_sth's caller. A shallow
     * copy with T NULL persists identically; pchie_hbs_key_free handles the
     * NULL tree. The signing key k keeps its own full tree for the signature
     * below. */
    pchie_hbs_key adv = k;
    adv.T = NULL;
    adv.next_q = k.next_q + 1;
    const bool saved = pchie_anchor_save_key(key_path, &adv, err);
    pchie_hbs_key_free(&adv);
    if (!saved) { pchie_hbs_key_free(&k); pchie_anchor_lock_release(&lk); return false; }
    const bool ok = pchie_hbs_sign(&k, (const uint8_t *)text, strlen(text), sig, sig_len, err);
    pchie_hbs_key_free(&k);
    pchie_anchor_lock_release(&lk);
    return ok;
}

bool pchie_anchor_log_load(pchie_anchor_log *lg, const char *dir, const char **err) {
    memset(lg, 0, sizeof *lg);
    lg->dir = dup_str(dir);
    char idp[1024];
    snprintf(idp, sizeof idp, "%s/log_id.txt", dir);
    char *id = NULL;
    size_t n = 0;
    if (!pchie_anchor_slurp(idp, &id, &n, err)) return false;
    lg->log_id = pchie_anchor_trim_dup(id);
    free(id);
    char lp[1024];
    snprintf(lp, sizeof lp, "%s/anchors.log", dir);
    char **lines = NULL;
    size_t nl = 0;
    if (!read_lines(lp, &lines, &nl)) return false;
    lg->recs = lines;
    lg->n = nl;
    lg->cap = nl;
    if (nl) {
        lg->L = malloc(nl * 32);
        if (!lg->L) return false;
        for (size_t i = 0; i < nl; ++i) pchie_anchor_leaf_hash((const uint8_t *)lines[i], strlen(lines[i]), lg->L[i]);
    }
    return true;
}
void pchie_anchor_log_free(pchie_anchor_log *lg) {
    if (!lg) return;
    free(lg->dir);
    free(lg->log_id);
    for (size_t i = 0; i < lg->n; ++i) free(lg->recs[i]);
    free(lg->recs);
    free(lg->L);
    memset(lg, 0, sizeof *lg);
}
bool pchie_anchor_log_pub(const pchie_anchor_log *lg, uint8_t pub[48], const char **err) {
    char p[1024];
    snprintf(p, sizeof p, "%s/keys/public.key", lg->dir);
    char *s = NULL;
    size_t n = 0;
    if (!pchie_anchor_slurp(p, &s, &n, err)) return false;
    char *t = pchie_anchor_trim_dup(s);
    free(s);
    size_t pn = 0;
    const bool ok = pchie_anchor_unhex(t, pub, 48, &pn, err) && pn == 48;
    free(t);
    return ok;
}
bool pchie_anchor_log_root(const pchie_anchor_log *lg, size_t n, uint8_t out[32], const char **err) {
    return pchie_anchor_mth(lg->L, lg->n, 0, n, out, err);
}
bool pchie_anchor_log_sth(const pchie_anchor_log *lg, size_t n, pchie_sth *out, const char **err) {
    char p[1024];
    snprintf(p, sizeof p, "%s/sth/sth_%zu.txt", lg->dir, n);
    char *s = NULL, *t;
    size_t m = 0;
    if (!pchie_anchor_slurp(p, &s, &m, err)) return false;
    t = pchie_anchor_trim_dup(s);
    free(s);
    const bool ok = pchie_sth_parse(t, out, err);
    free(t);
    return ok;
}
bool pchie_anchor_make_sth(const pchie_anchor_log *lg, size_t n, pchie_sth *out, const char **err) {
    pchie_sth_init(out);
    out->log_id = dup_str(lg->log_id);
    out->tree_size = n;
    if (!pchie_anchor_log_root(lg, n, out->root, err)) { pchie_sth_free(out); return false; }
    char ts[32];
    pchie_anchor_now_utc(ts);
    out->timestamp_utc = dup_str(ts);
    pchie_buf st;
    pchie_buf_init(&st);
    if (!pchie_sth_signed_text(out, &st)) { pchie_buf_free(&st); pchie_sth_free(out); return false; }
    char kp[1024];
    snprintf(kp, sizeof kp, "%s/keys/signing.key", lg->dir);
    uint8_t sig[PCHIE_HBS_SIG_LEN];
    size_t sl = 0;
    if (!pchie_anchor_sign_persist(kp, pchie_buf_cstr(&st), sig, &sl, err)) {
        pchie_buf_free(&st);
        pchie_sth_free(out);
        return false;
    }
    pchie_buf_free(&st);
    out->sig = malloc(sl);
    if (!out->sig) { pchie_sth_free(out); return false; }
    memcpy(out->sig, sig, sl);
    out->sig_len = sl;
    pchie_buf line;
    pchie_buf_init(&line);
    (void)pchie_sth_line(out, &line);
    pchie_buf_printf(&line, "\n");
    char sp[1024], lp[1024];
    snprintf(sp, sizeof sp, "%s/sth/sth_%zu.txt", lg->dir, n);
    snprintf(lp, sizeof lp, "%s/sth_latest.txt", lg->dir);
    const bool ok = pchie_anchor_spit(sp, pchie_buf_cstr(&line), err) && pchie_anchor_spit(lp, pchie_buf_cstr(&line), err);
    pchie_buf_free(&line);
    if (!ok) { pchie_sth_free(out); return false; }
    return true;
}
