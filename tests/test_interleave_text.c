/* Interleaved text sampler tests (JD, Dec 5 2026): the interleaving law applied to
 * reading. Split/rebuild round-trips are byte-exact; each hemisphere stream is exactly
 * its alternating subset; the two streams are disjoint and their interleaved union is
 * the original text, which exists whole only at the rebuild (the metacognate's seat). */
#include "pchie_c/interleave_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[INTERLEAVE-TEXT] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

static void roundtrip(const char *label, const uint8_t *text, size_t len) {
    pchie_it_stream left, right;
    pchie_it_stream_init(&left, 0);
    pchie_it_stream_init(&right, 1);
    pchie_err err;
    char msg[160];

    snprintf(msg, sizeof msg, "%s: split succeeds", label);
    check(pchie_it_split(text, len, &left, &right, &err), msg);

    /* Each stream is exactly its alternating subset of the original bytes. */
    bool lok = left.len == (len + 1) / 2, rok = right.len == len / 2;
    for (size_t i = 0; lok && i < left.len; ++i) lok = left.bytes[i] == text[2 * i];
    for (size_t i = 0; rok && i < right.len; ++i) rok = right.bytes[i] == text[2 * i + 1];
    snprintf(msg, sizeof msg, "%s: left stream is exactly positions 1,3,5,...", label);
    check(lok, msg);
    snprintf(msg, sizeof msg, "%s: right stream is exactly positions 2,4,6,...", label);
    check(rok, msg);

    /* Disjointness by construction: the streams draw from disjoint position sets, so
     * their lengths sum to the original and neither alone is the text (for len >= 2). */
    snprintf(msg, sizeof msg, "%s: stream lengths sum to the full length", label);
    check(left.len + right.len == len, msg);
    if (len >= 2) {
        snprintf(msg, sizeof msg, "%s: neither stream alone equals the full text", label);
        check(!(left.len == len && memcmp(left.bytes, text, len) == 0) &&
                  !(right.len == len && memcmp(right.bytes, text, len) == 0),
              msg);
    }

    uint8_t *back = malloc(len ? len : 1);
    size_t back_len = 0;
    snprintf(msg, sizeof msg, "%s: rebuild is byte-exact", label);
    check(back && pchie_it_rebuild(&left, &right, back, &back_len, &err) && back_len == len &&
              (len == 0 || memcmp(back, text, len) == 0),
          msg);
    free(back);

    /* Determinism: a second split produces identical streams and digests. */
    pchie_it_stream l2, r2;
    pchie_it_stream_init(&l2, 0);
    pchie_it_stream_init(&r2, 1);
    uint8_t d1[32], d2[32], d3[32], d4[32];
    pchie_it_stream_digest(&left, d1);
    pchie_it_stream_digest(&right, d2);
    bool again = pchie_it_split(text, len, &l2, &r2, &err);
    pchie_it_stream_digest(&l2, d3);
    pchie_it_stream_digest(&r2, d4);
    snprintf(msg, sizeof msg, "%s: split is deterministic (digests identical)", label);
    check(again && memcmp(d1, d3, 32) == 0 && memcmp(d2, d4, 32) == 0, msg);
    pchie_it_stream_free(&l2);
    pchie_it_stream_free(&r2);

    pchie_it_stream_free(&left);
    pchie_it_stream_free(&right);
}

int main(void) {
    static const char empty[] = "";
    static const char single[] = "x";
    static const char two[] = "ab";
    static const char hello[] = "Hello, hemispheres!";
    static const char punct[] = "a b\tc\nd... e!? f,g;h'i\"j\\k";
    static const char utf8[] = "caf\xc3\xa9 \xe2\x80\x94 na\xc3\xafve \xf0\x9f\xa7\x9d"; /* byte-level split */
    static const char odd[] = "1234567";
    roundtrip("empty", (const uint8_t *)empty, 0);
    roundtrip("single char", (const uint8_t *)single, sizeof single - 1);
    roundtrip("two chars", (const uint8_t *)two, sizeof two - 1);
    roundtrip("sentence", (const uint8_t *)hello, sizeof hello - 1);
    roundtrip("whitespace and punctuation", (const uint8_t *)punct, sizeof punct - 1);
    roundtrip("utf-8 bytes", (const uint8_t *)utf8, sizeof utf8 - 1);
    roundtrip("odd length digits", (const uint8_t *)odd, sizeof odd - 1);

    /* A long deterministic pseudo-text (fixed pattern, no randomness): 10,000 bytes. */
    uint8_t *big = malloc(10000);
    for (size_t i = 0; i < 10000; ++i) big[i] = (uint8_t)(' ' + (i * 31 + i / 7) % 95);
    roundtrip("10000-byte pattern", big, 10000);
    free(big);

    /* Mismatched streams are refused at the rebuild: lengths 3 and 1 cannot interleave. */
    pchie_it_stream l, r;
    pchie_it_stream_init(&l, 0);
    pchie_it_stream_init(&r, 1);
    pchie_err err;
    bool ok = pchie_it_split((const uint8_t *)"abcdef", 6, &l, &r, &err);
    r.len = 1; /* corrupt the pairing by hand */
    uint8_t out[8];
    size_t out_len = 0;
    check(ok && !pchie_it_rebuild(&l, &r, out, &out_len, &err), "rebuild refuses mismatched stream lengths");
    pchie_it_stream_free(&l);
    pchie_it_stream_free(&r);

    printf("[INTERLEAVE-TEXT] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
