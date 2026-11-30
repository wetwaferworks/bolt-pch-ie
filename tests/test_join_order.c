/* Port of pchie_join_order_test.cpp: deterministic fold by stable work identity. Differences: the 200 shuffles
 * use MT19937-64 with a Fisher-Yates shuffle (std::shuffle's draw pattern is library-specific; only the checks'
 * outcomes matter), and the two racing std::threads run as the two items of a 2-worker JoinJobDispatcher. */
#include "pchie_c/join.h"
#include "pchie_c/sha256.h"
#include "../fuzz/mt64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0, g_pass = 0;
static void check(bool ok, const char *what) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what); ok ? ++g_pass : ++g_fail; }
static float work_value(uint64_t i) {
    const float mag[4] = {1e8f, 1.0f, -1e8f, 3.14159f};
    return mag[i % 4] * (1.0f + (float)(i % 7) * 0.001f) + (float)i * 1e-3f;
}
static bool fold_sum(const pchie_det_join *j, float *out, char *err, size_t cap) {
    if (!pchie_det_join_fold_ready(j, err, cap)) return false;
    float acc = 0.0f, v;
    for (size_t i = 0; i < j->count; ++i) { memcpy(&v, pchie_det_join_slot(j, i), 4); acc = acc + v; }
    *out = acc;
    return true;
}
static void fold_hash(const pchie_det_join *j, char hex[65]) {
    pchie_sha256_ctx s; uint8_t d[32]; char e[64];
    pchie_sha256_init(&s);
    if (pchie_det_join_fold_ready(j, e, sizeof e))
        for (size_t i = 0; i < j->count; ++i) {
            uint8_t b[12]; const uint64_t id = i;
            memcpy(b, &id, 8); memcpy(b + 8, pchie_det_join_slot(j, i), 4);
            pchie_sha256_update(&s, b, 12);
        }
    pchie_sha256_final(&s, d);
    static const char *x = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) { hex[2 * i] = x[d[i] >> 4]; hex[2 * i + 1] = x[d[i] & 15]; }
    hex[64] = 0;
}
typedef struct { pchie_det_join *j; } dep_ctx;
static bool deposit_item(void *c, int i) { const float v = work_value((uint64_t)i); pchie_det_join_deposit(((dep_ctx *)c)->j, (uint64_t)i, &v); return true; }
static bool race_oor(void *c, int i) {
    const float v = i == 0 ? 1.f : 2.f;
    for (int k = 0; k < 2000; ++k) pchie_det_join_deposit(((dep_ctx *)c)->j, (uint64_t)((i == 0 ? 100 : 200) + k), &v);
    return true;
}
int main(void) {
    printf("Join-order invariant (deterministic fold by stable work identity)\n");
    const size_t N = 257;
    char err[64];
    pchie_det_join ref; pchie_det_join_init(&ref, N, sizeof(float));
    for (uint64_t i = 0; i < N; ++i) { const float v = work_value(i); pchie_det_join_deposit(&ref, i, &v); }
    float ref_sum = 0;
    check(fold_sum(&ref, &ref_sum, err, sizeof err), "reference in-order fold succeeds");
    char ref_hash[65], h[65];
    fold_hash(&ref, ref_hash);
    uint32_t u; memcpy(&u, &ref_sum, 4);
    printf("  reference fold sum bits=0x%08X sha256=%s\n", u, ref_hash);

    mt64 rng; mt64_seed(&rng, 0x5EED1234ULL);
    bool all_same = true, naive_differs = false;
    uint64_t order[257];
    for (int trial = 0; trial < 200; ++trial) {
        for (uint64_t i = 0; i < N; ++i) order[i] = i;
        for (size_t i = N - 1; i > 0; --i) { const size_t k = (size_t)(mt64_next(&rng) % (i + 1)); const uint64_t t = order[i]; order[i] = order[k]; order[k] = t; }
        pchie_det_join j; pchie_det_join_init(&j, N, sizeof(float));
        float naive = 0.0f;
        for (size_t q = 0; q < N; ++q) { const float v = work_value(order[q]); pchie_det_join_deposit(&j, order[q], &v); naive = naive + v; }
        float s = 0;
        fold_sum(&j, &s, err, sizeof err); fold_hash(&j, h);
        if (memcmp(&s, &ref_sum, 4) != 0 || strcmp(h, ref_hash) != 0) all_same = false;
        if (memcmp(&naive, &ref_sum, 4) != 0) naive_differs = true;
        pchie_det_join_free(&j);
    }
    check(all_same, "200 shuffled arrival orders fold bit-identical (sum and sha256)");
    check(naive_differs, "control: a naive arrival-order float sum DOES differ for some order (test is sensitive)");

    bool threads_same = true;
    for (int w = 1; w <= 16; ++w) {
        pchie_det_join j; pchie_det_join_init(&j, N, sizeof(float));
        pchie_join_dispatcher d; pchie_join_dispatcher_init(&d, w);
        dep_ctx c = {&j};
        pchie_join_parallel_for(&d, (int)N, deposit_item, &c);
        float s = 0;
        fold_hash(&j, h);
        if (!fold_sum(&j, &s, err, sizeof err) || memcmp(&s, &ref_sum, 4) != 0 || strcmp(h, ref_hash) != 0) threads_same = false;
        pchie_det_join_free(&j);
    }
    check(threads_same, "1..16 JoinJobDispatcher workers fold bit-identical to the reference");
    {
        pchie_det_join j; pchie_det_join_init(&j, 4, sizeof(float));
        const float a = 1.f, b = 2.f, c = 4.f;
        pchie_det_join_deposit(&j, 0, &a); pchie_det_join_deposit(&j, 1, &b); pchie_det_join_deposit(&j, 3, &c);
        float s = 0; char e[64] = "";
        check(!fold_sum(&j, &s, e, sizeof e) && strstr(e, "missing") != NULL, "missing work id fails closed");
        pchie_det_join_free(&j);
    }
    {
        pchie_det_join j; pchie_det_join_init(&j, 2, sizeof(float));
        const float a = 1.f, b = 5.f, c = 2.f;
        pchie_det_join_deposit(&j, 0, &a);
        const bool dup = pchie_det_join_deposit(&j, 0, &b);
        pchie_det_join_deposit(&j, 1, &c);
        float s = 0; char e[64] = "";
        check(!dup && !fold_sum(&j, &s, e, sizeof e) && strstr(e, "duplicate") != NULL, "duplicate work id refused and fold fails closed");
        pchie_det_join_free(&j);
    }
    {
        pchie_det_join j; pchie_det_join_init(&j, 2, sizeof(float));
        const float a = 1.f;
        check(!pchie_det_join_deposit(&j, 2, &a), "out-of-range work id refused");
        pchie_det_join_free(&j);
    }
    {
        pchie_det_join j; pchie_det_join_init(&j, 4, sizeof(float));
        pchie_join_dispatcher d; pchie_join_dispatcher_init(&d, 2);
        dep_ctx c = {&j};
        pchie_join_parallel_for(&d, 2, race_oor, &c);
        float s = 0; char e[64] = "";
        check(!pchie_det_join_complete(&j) && !fold_sum(&j, &s, e, sizeof e) && strcmp(e, "work id out of range") == 0, "racing out-of-range deposits fail closed without a shared error string");
        pchie_det_join_free(&j);
    }
    {
        pchie_det_join j; pchie_det_join_init(&j, 1, sizeof(float));
        int wins = 0; const float a = 1.f, b = 2.f;
        if (pchie_det_join_deposit(&j, 0, &a)) ++wins;
        if (pchie_det_join_deposit(&j, 0, &b)) ++wins;
        float s = 0; char e[64] = "";
        check(wins == 1 && !fold_sum(&j, &s, e, sizeof e) && strcmp(e, "duplicate work id") == 0, "duplicate claim is detected by the atomic slot owner");
        pchie_det_join_free(&j);
    }
    pchie_det_join_free(&ref);
    printf("JOIN-ORDER: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
