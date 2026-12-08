/* Port of the chain sections of pchie_hash_chain_test.cpp (FNV / SHA chains, tamper, verifier, restore_head).
 * The two ForkSnapshotStore sections (fork/rollback round trip, 10k fork no-leak) need KVPagePool and
 * ForkSnapshotStore, which are not ported; they are listed as not yet ported in the inventory. */
#include "pchie_c/chain.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) { printf("[HASH-CHAIN] %-72s %s\n", what, ok ? "PASS" : "FAIL"); if (!ok) ++g_fail; }
typedef struct { pchie_chain_record r; uint8_t buf[64]; } srec;
static srec rec(uint32_t k, const char *s) {
    srec o; memset(&o, 0, sizeof o); o.r.kind = k;
    o.r.payload_len = strlen(s); memcpy(o.buf, s, o.r.payload_len);
    return o;
}
static void fix(srec *o) { o->r.payload = o->buf; }
static void flip_one_bit(srec *o, size_t bit) { if (bit / 8 < o->r.payload_len) o->buf[bit / 8] ^= (uint8_t)(1u << (bit % 8)); }
static bool same_head(const pchie_hash_chain *a, const pchie_hash_chain *b) {
    uint8_t x[32], y[32]; size_t n = pchie_chain_head(a, x), m = pchie_chain_head(b, y);
    return n == m && memcmp(x, y, n) == 0;
}
static void append3(pchie_hash_chain *c, srec *a, srec *b, srec *d) {
    pchie_chain_reset(c, NULL); fix(a); fix(b); pchie_chain_append(c, &a->r, NULL); pchie_chain_append(c, &b->r, NULL);
    if (d) { fix(d); pchie_chain_append(c, &d->r, NULL); }
}
static void test_fnv_chain_append_changes_head(void) {
    pchie_hash_chain c; pchie_chain_init_fnv(&c); pchie_chain_reset(&c, NULL);
    const uint64_t h0 = pchie_chain_fnv_head_u64(&c);
    check(h0 == UINT64_C(14695981039346656037), "FNV reset head == FNV_OFFSET");
    srec r = rec(PCHIE_REC_MODEL, "weights-v1"); fix(&r); pchie_chain_append(&c, &r.r, NULL);
    check(pchie_chain_length(&c) == 1, "FNV length == 1 after one append");
    check(pchie_chain_fnv_head_u64(&c) != h0, "FNV append changes head");
    uint8_t h[32]; check(pchie_chain_head(&c, h) == 8, "FNV head is 8 bytes");
}
static void test_fnv_deterministic_and_tamper(void) {
    pchie_hash_chain a, b, t, scratch; pchie_chain_init_fnv(&a); pchie_chain_init_fnv(&b); pchie_chain_init_fnv(&t); pchie_chain_init_fnv(&scratch);
    srec r0 = rec(PCHIE_REC_CONFIG, "cfg"), r1 = rec(PCHIE_REC_PROMPT, "hello"), r2 = rec(PCHIE_REC_COMMIT, "node=7");
    append3(&a, &r0, &r1, &r2); append3(&b, &r0, &r1, &r2);
    check(same_head(&a, &b), "FNV identical records => identical head (deterministic)");
    srec tampered = r1; flip_one_bit(&tampered, 0);
    append3(&t, &r0, &tampered, &r2);
    check(!same_head(&t, &a), "FNV single-bit payload flip breaks chain head");
    uint8_t ah[32]; const size_t an = pchie_chain_head(&a, ah);
    pchie_chain_record good[3] = {r0.r, r1.r, r2.r}, bad[3] = {r0.r, tampered.r, r2.r};
    pchie_chain_verify_result ok = pchie_chain_verify(&scratch, good, 3, ah, an);
    check(ok.ok, "ChainVerifier accepts honest FNV log");
    pchie_chain_verify_result badv = pchie_chain_verify(&scratch, bad, 3, ah, an);
    check(!badv.ok, "ChainVerifier rejects tampered FNV log");
    check(badv.first_bad_index == (size_t)-1, "ChainVerifier does not claim record zero without reference prefixes");
}
static void test_sha256_known_vector_and_chain(void) {
    const char *empty_hex = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    uint8_t dig[PCHIE_SHA256_BYTES]; pchie_sha256(NULL, 0, dig);
    check(sizeof dig == 32, "SHA-256 digest is 32 bytes");
    char got[65]; static const char *hex = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) { got[2 * i] = hex[dig[i] >> 4]; got[2 * i + 1] = hex[dig[i] & 15]; } got[64] = 0;
    check(strcmp(got, empty_hex) == 0, "SHA-256(\"\") matches FIPS empty digest");
    pchie_hash_chain a, b, t, scratch; pchie_chain_init_sha256(&a); pchie_chain_init_sha256(&b); pchie_chain_init_sha256(&t); pchie_chain_init_sha256(&scratch);
    srec r0 = rec(PCHIE_REC_MODEL, "m"), r1 = rec(PCHIE_REC_GATE_VERDICT, "G=1");
    append3(&a, &r0, &r1, NULL); append3(&b, &r0, &r1, NULL);
    uint8_t ah[32], zero[32] = {0}; const size_t an = pchie_chain_head(&a, ah);
    check(same_head(&a, &b) && an == 32, "SHA chain deterministic 32-byte head");
    check(memcmp(ah, zero, 32) != 0, "SHA chain head is not all zeros after append");
    srec tampered = r1; flip_one_bit(&tampered, 3);
    append3(&t, &r0, &tampered, NULL);
    check(!same_head(&t, &a), "SHA single-bit flip breaks chain head");
    pchie_chain_record good[2] = {r0.r, r1.r}, bad[2] = {r0.r, tampered.r};
    check(pchie_chain_verify(&scratch, good, 2, ah, an).ok, "ChainVerifier accepts honest SHA log");
    check(!pchie_chain_verify(&scratch, bad, 2, ah, an).ok, "ChainVerifier rejects tampered SHA log");
}
static void test_fnv_vs_sha_disagreement_is_expected(void) {
    srec r = rec(PCHIE_REC_CUSTOM, "same-payload"); fix(&r);
    pchie_hash_chain f, s; pchie_chain_init_fnv(&f); pchie_chain_init_sha256(&s);
    pchie_chain_append(&f, &r.r, NULL); pchie_chain_append(&s, &r.r, NULL);
    uint8_t fh[32], sh[32]; const size_t fn = pchie_chain_head(&f, fh); pchie_chain_head(&s, sh);
    const bool collide8 = fn == 8 && memcmp(fh, sh, 8) == 0;
    check(!collide8, "FNV head != first 8 bytes of SHA head (no accidental agreement)");
    if (collide8) printf("[HASH-CHAIN] ALERT: FNV vs SHA disagreement FAILED - possible collision, report it immediately\n");
}
static void test_chain_restore_head(void) {
    pchie_hash_chain c; pchie_chain_init_fnv(&c);
    srec a = rec(PCHIE_REC_PROMPT, "a"), b = rec(PCHIE_REC_PROMPT, "b"), d = rec(PCHIE_REC_PROMPT, "c");
    append3(&c, &a, &b, NULL);
    uint8_t head[32], now[32]; const size_t hn = pchie_chain_head(&c, head); const size_t len = pchie_chain_length(&c);
    fix(&d); pchie_chain_append(&c, &d.r, NULL);
    pchie_chain_head(&c, now); check(memcmp(now, head, hn) != 0, "FNV head moved after third append");
    pchie_chain_restore_head(&c, head, hn, len);
    pchie_chain_head(&c, now); check(memcmp(now, head, hn) == 0 && pchie_chain_length(&c) == len, "FNV restore_head returns prior head/length");
}
/* Code review M6 (Dec 7, 2026): a record whose payload a 32-bit header length cannot hold is
 * refused before anything is read or hashed, so no record is sealed under a wrapped length. */
static void test_oversized_payload_refused(void) {
#if SIZE_MAX > UINT32_MAX
    pchie_hash_chain c;
    pchie_chain_init_sha256(&c);
    uint8_t before[32], after[32];
    pchie_chain_head(&c, before);
    const uint8_t tiny = 0;
    pchie_chain_record r = {0};
    r.kind = 1;
    r.payload = &tiny; /* never read: the length check comes first */
    r.payload_len = (size_t)UINT32_MAX + 1u;
    const char *err = NULL;
    check(!pchie_chain_append(&c, &r, &err) && err && strstr(err, "32-bit"), "a payload of 4 GiB or more is refused with a plain message");
    pchie_chain_head(&c, after);
    check(pchie_chain_length(&c) == 0 && memcmp(before, after, 32) == 0, "the refused record leaves the chain unchanged");
#else
    check(true, "a payload of 4 GiB or more cannot be expressed on this platform");
#endif
}
int main(void) {
    test_oversized_payload_refused();
    test_fnv_chain_append_changes_head();
    test_fnv_deterministic_and_tamper();
    test_sha256_known_vector_and_chain();
    test_fnv_vs_sha_disagreement_is_expected();
    test_chain_restore_head();
    printf("[HASH-CHAIN] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
