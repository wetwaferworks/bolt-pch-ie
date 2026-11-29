/* Port of pchie_crypto_util_test.cpp: constant-time compare, HMAC and HKDF. */
#include "pchie_c/chain.h"
#include "test_chain_common.h"
#include <stdlib.h>
static int passes = 0, failures = 0;
static void check(bool ok, const char *name) { printf("[CRYPTO] %-80s %s\n", name, ok ? "PASS" : "FAIL"); ok ? ++passes : ++failures; }
static bool hexeq(const uint8_t *b, size_t n, const char *want) { char s[2 * 64 + 1]; hx(b, n, s); return strcmp(s, want) == 0; }
int main(void) {
    uint8_t a[32], first[32], last[32];
    for (int i = 0; i < 32; ++i) a[i] = (uint8_t)(i * 7 + 1);
    memcpy(first, a, 32); first[0] ^= 1;
    memcpy(last, a, 32); last[31] ^= 0x80;
    check(pchie_ct_equal(a, 32, a, 32) && pchie_ct_equal(NULL, 0, NULL, 0), "ct_equal: equal inputs (and two empty ones) compare equal");
    check(!pchie_ct_equal(a, 32, first, 32), "ct_equal: a difference in the first byte is caught");
    check(!pchie_ct_equal(a, 32, last, 32), "ct_equal: a difference in the last byte is caught");
    check(!pchie_ct_equal(a, 32, a, 31) && !pchie_ct_equal(a, 31, a, 32) && !pchie_ct_equal(a, 32, NULL, 0), "ct_equal: different lengths never compare equal");
    uint8_t k1[20], h[32];
    memset(k1, 0x0b, 20);
    pchie_hmac_sha256(k1, 20, (const uint8_t *)"Hi There", 8, h);
    check(hexeq(h, 32, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"), "hmac: RFC 4231 test case 1");
    uint8_t k6[131];
    memset(k6, 0xaa, 131);
    const char *tc6 = "Test Using Larger Than Block-Size Key - Hash Key First";
    pchie_hmac_sha256(k6, 131, (const uint8_t *)tc6, strlen(tc6), h);
    check(hexeq(h, 32, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"), "hmac: RFC 4231 test case 6 (key longer than a block)");
    uint8_t ikm[22], salt[13], info[10], prk[32];
    memset(ikm, 0x0b, 22);
    for (int i = 0; i < 13; ++i) salt[i] = (uint8_t)i;
    for (int i = 0; i < 10; ++i) info[i] = (uint8_t)(0xf0 + i);
    pchie_hkdf_extract_sha256(salt, 13, ikm, 22, prk);
    uint8_t okm42[42];
    const char *err = NULL;
    check(pchie_hkdf_expand_sha256(prk, 32, info, 10, okm42, 42, &err) &&
              hexeq(okm42, 42, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865"),
          "hkdf: RFC 5869 test case 1");
    uint8_t *full = (uint8_t *)malloc(8161), part[100];
    if (!full) return 2;
    check(pchie_hkdf_expand_sha256(prk, 32, info, 10, full, 8160, &err), "hkdf: the RFC maximum of 255 * 32 = 8160 bytes is allowed");
    check(!pchie_hkdf_expand_sha256(prk, 32, info, 10, full, 8161, &err), "hkdf: 8161 bytes is refused instead of wrapping the block counter");
    pchie_hkdf_expand_sha256(prk, 32, info, 10, full, 8160, &err);
    pchie_hkdf_expand_sha256(prk, 32, info, 10, part, 100, &err);
    check(memcmp(full, part, 100) == 0, "hkdf: a shorter output is a prefix of the longer one");
    free(full);
    printf("CRYPTO-UTIL: %d passed, %d failed\n", passes, failures);
    return failures ? 1 : 0;
}
