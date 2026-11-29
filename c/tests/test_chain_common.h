/* Shared helpers for the ported chain tests (hex, sha of a string, the rec(i) record and the test genesis). */
#ifndef PCHIE_TEST_CHAIN_COMMON_H
#define PCHIE_TEST_CHAIN_COMMON_H
#include "pchie_c/chain.h"
#include <stdio.h>
#include <string.h>
static inline void hx(const uint8_t *b, size_t n, char *out) {
    static const char *d = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) { out[2 * i] = d[b[i] >> 4]; out[2 * i + 1] = d[b[i] & 15]; }
    out[2 * n] = 0;
}
static inline void sha_str(const char *s, uint8_t out[32]) { pchie_sha256((const uint8_t *)s, strlen(s), out); }
typedef struct { pchie_chain_record r; uint8_t buf[512]; } test_rec;
static inline const pchie_chain_record *rec(test_rec *t, int i) {
    t->r.kind = (uint32_t)(i % 12);
    for (int j = 0; j <= i; ++j) t->buf[j] = (uint8_t)(i * 31 + j);
    t->r.payload = t->buf;
    t->r.payload_len = (size_t)i + 1;
    return &t->r;
}
static inline pchie_ratchet_genesis genesis_run(const char *run) {
    pchie_ratchet_genesis g;
    pchie_ratchet_genesis_init(&g);
    sha_str("weights", g.weights_sha256);
    g.weights_len = 32;
    g.run_id = run;
    g.harness_version = "bolt-pchie test harness";
    return g;
}
static inline pchie_ratchet_genesis genesis(void) { return genesis_run("ratchet-test-run"); }
#endif
