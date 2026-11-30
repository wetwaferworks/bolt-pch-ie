#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
/* SCRATCH unit tests for pchie_anchor. Port of anchoring/tests/anchor_unit.cpp (7227c05). */
#include "pchie_c/anchor.h"
#include "pchie_c/common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int fails = 0, passes = 0;
#define CHECK(c, msg) do { if (c) ++passes; else { ++fails; printf("FAIL %s\n", msg); } } while (0)

int main(void) {
    uint8_t h[32];
    char hx[65];
    pchie_sha256((const uint8_t *)"abc", 3, h);
    pchie_hex(h, 32, hx);
    CHECK(!strcmp(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256 abc");
    {
        uint8_t key[20];
        memset(key, 0x0b, 20);
        uint8_t mac[32];
        pchie_hmac_sha256(key, 20, (const uint8_t *)"Hi There", 8, mac);
        pchie_hex(mac, 32, hx);
        CHECK(!strcmp(hx, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"), "hmac rfc4231 tc1");
    }
    {
        uint8_t ikm[22], salt[13], info[10], prk[32], okm[42];
        memset(ikm, 0x0b, 22);
        const char *err = "";
        (void)pchie_anchor_unhex("000102030405060708090a0b0c", salt, sizeof salt, NULL, &err);
        (void)pchie_anchor_unhex("f0f1f2f3f4f5f6f7f8f9", info, sizeof info, NULL, &err);
        pchie_hkdf_extract_sha256(salt, 13, ikm, 22, prk);
        pchie_hex(prk, 32, hx);
        CHECK(!strcmp(hx, "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5"), "hkdf prk tc1");
        (void)pchie_hkdf_expand_sha256(prk, 32, info, 10, okm, 42, &err);
        char ohx[85];
        pchie_hex(okm, 42, ohx);
        CHECK(!strcmp(ohx, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865"), "hkdf okm tc1");
    }
    uint8_t L[70][32];
    for (int i = 0; i < 70; ++i) {
        char leaf[32];
        snprintf(leaf, sizeof leaf, "leaf%d", i);
        pchie_anchor_leaf_hash((const uint8_t *)leaf, strlen(leaf), L[i]);
    }
    int inc_ok = 0, inc_bad = 0, con_ok = 0, con_bad = 0, tot_i = 0, tot_c = 0;
    const char *err = "";
    for (size_t n = 1; n <= 70; ++n) {
        uint8_t root[32];
        (void)pchie_anchor_mth(L, 70, 0, n, root, &err);
        /* RFC 9162 s2.1.2 stack algorithm agrees with MTH */
        {
            uint8_t st[80][32];
            size_t ns = 0;
            for (size_t i = 0; i < n; ++i) {
                memcpy(st[ns++], L[i], 32);
                size_t mc = 0;
                while ((i >> mc) & 1) ++mc;
                for (size_t k = 0; k < mc; ++k) {
                    uint8_t r[32], l[32], t[32];
                    memcpy(r, st[--ns], 32);
                    memcpy(l, st[--ns], 32);
                    pchie_anchor_node_hash(l, r, t);
                    memcpy(st[ns++], t, 32);
                }
            }
            while (ns > 1) {
                uint8_t r[32], l[32], t[32];
                memcpy(r, st[--ns], 32);
                memcpy(l, st[--ns], 32);
                pchie_anchor_node_hash(l, r, t);
                memcpy(st[ns++], t, 32);
            }
            char msg[32];
            snprintf(msg, sizeof msg, "stack root n=%zu", n);
            CHECK(memcmp(st[0], root, 32) == 0, msg);
        }
        for (size_t m = 0; m < n; ++m) {
            uint8_t (*p)[32] = NULL;
            size_t np = 0;
            (void)pchie_anchor_inclusion_proof(L, 70, m, n, &p, &np, &err);
            ++tot_i;
            inc_ok += pchie_anchor_verify_inclusion(L[m], m, n, p, np, root);
            uint8_t bad[32];
            memcpy(bad, L[m], 32);
            bad[0] ^= 1;
            inc_bad += !pchie_anchor_verify_inclusion(bad, m, n, p, np, root);
            free(p);
        }
        for (size_t m = 1; m < n; ++m) {
            uint8_t (*p)[32] = NULL;
            size_t np = 0;
            (void)pchie_anchor_consistency_proof(L, 70, m, n, &p, &np, &err);
            ++tot_c;
            uint8_t first[32];
            (void)pchie_anchor_mth(L, 70, 0, m, first, &err);
            con_ok += pchie_anchor_verify_consistency(m, first, n, root, p, np);
            uint8_t badr[32];
            memcpy(badr, root, 32);
            badr[5] ^= 1;
            const bool rej1 = !pchie_anchor_verify_consistency(m, first, n, badr, p, np);
            const bool rej2 = !pchie_anchor_verify_consistency(m, first, n, root, p, np ? np - 1 : 0);
            con_bad += rej1 && rej2;
            free(p);
        }
    }
    char ibuf[80], cbuf[80];
    snprintf(ibuf, sizeof ibuf, "inclusion all/neg %d/%d", inc_ok, tot_i);
    snprintf(cbuf, sizeof cbuf, "consistency all/neg %d/%d", con_ok, tot_c);
    CHECK(inc_ok == tot_i && inc_bad == tot_i, ibuf);
    CHECK(con_ok == tot_c && con_bad == tot_c, cbuf);
    {
        uint8_t (*p37)[32] = NULL, (*p47)[32] = NULL, (*p67)[32] = NULL, (*i07)[32] = NULL, (*i67)[32] = NULL;
        size_t n37 = 0, n47 = 0, n67 = 0, ni07 = 0, ni67 = 0;
        (void)pchie_anchor_consistency_proof(L, 70, 3, 7, &p37, &n37, &err);
        (void)pchie_anchor_consistency_proof(L, 70, 4, 7, &p47, &n47, &err);
        (void)pchie_anchor_consistency_proof(L, 70, 6, 7, &p67, &n67, &err);
        (void)pchie_anchor_inclusion_proof(L, 70, 0, 7, &i07, &ni07, &err);
        (void)pchie_anchor_inclusion_proof(L, 70, 6, 7, &i67, &ni67, &err);
        CHECK(n37 == 4 && n47 == 1 && n67 == 3, "rfc9162 example proof sizes");
        CHECK(ni07 == 3 && ni67 == 2, "rfc9162 example inclusion sizes");
        free(p37); free(p47); free(p67); free(i07); free(i67);
    }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pchie_hbs_key k;
    if (!pchie_hbs_key_generate(&k, "unit", &err)) { printf("FAIL hbs generate\n"); return 1; }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const double kg = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    uint8_t pub[48], s1[PCHIE_HBS_SIG_LEN], s2[PCHIE_HBS_SIG_LEN];
    size_t sl1 = 0, sl2 = 0;
    pchie_hbs_pub(&k, pub);
    if (!pchie_hbs_sign(&k, (const uint8_t *)"tree head 1", 11, s1, &sl1, &err) ||
        !pchie_hbs_sign(&k, (const uint8_t *)"tree head 2", 11, s2, &sl2, &err)) { printf("FAIL hbs sign\n"); return 1; }
    CHECK(pchie_hbs_verify(pub, (const uint8_t *)"tree head 1", 11, s1, sl1) &&
              pchie_hbs_verify(pub, (const uint8_t *)"tree head 2", 11, s2, sl2),
          "hbs verify");
    CHECK(!pchie_hbs_verify(pub, (const uint8_t *)"tree head 1x", 12, s1, sl1), "hbs wrong msg rejected");
    {
        uint8_t t[PCHIE_HBS_SIG_LEN];
        memcpy(t, s1, sl1);
        t[100] ^= 1;
        CHECK(!pchie_hbs_verify(pub, (const uint8_t *)"tree head 1", 11, t, sl1), "hbs tampered sig rejected");
    }
    {
        pchie_hbs_key k2;
        if (!pchie_hbs_key_generate(&k2, "other", &err)) { printf("FAIL hbs other generate\n"); return 1; }
        uint8_t pub2[48];
        pchie_hbs_pub(&k2, pub2);
        CHECK(!pchie_hbs_verify(pub2, (const uint8_t *)"tree head 1", 11, s1, sl1), "hbs wrong key rejected");
        pchie_hbs_key_free(&k2);
    }
    CHECK(k.next_q == 2, "hbs state advances");
    {
        pchie_hbs_key r;
        if (!pchie_hbs_key_from_seed(&r, k.I, 16, k.seed, 2, &err)) { printf("FAIL hbs rebuild\n"); return 1; }
        uint8_t pubr[48];
        pchie_hbs_pub(&r, pubr);
        CHECK(memcmp(pubr, pub, 48) == 0, "hbs deterministic rebuild from seed");
        pchie_hbs_key_free(&r);
    }
    const char *hh = "c21d6b8a6de19054000000000000000000000000000000000000000000000000";
    char f1[72], f2[72], f3[72], f4[72], alt[80];
    snprintf(alt, sizeof alt, "d%s", hh + 1);
    (void)pchie_fingerprint(hh, "runA", PCHIE_FP_ITERS, f1);
    (void)pchie_fingerprint(hh, "runA", PCHIE_FP_ITERS, f2);
    (void)pchie_fingerprint(hh, "runB", PCHIE_FP_ITERS, f3);
    (void)pchie_fingerprint(alt, "runA", PCHIE_FP_ITERS, f4);
    CHECK(!strcmp(f1, f2) && strcmp(f1, f3) != 0 && strcmp(f1, f4) != 0 && strlen(f1) == 71,
          "fingerprint deterministic/sensitive/60 digits in 12 groups");
    pchie_anchor_record a;
    pchie_anchor_record_init(&a);
    a.run_id = strdup("r1");
    a.label = strdup("Scratch");
    a.weights_sha256 = strdup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    a.chain_head_sha256 = strdup("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    a.chain_length = 3;
    a.prev_anchor_sha256 = strdup("0000000000000000000000000000000000000000000000000000000000000000");
    a.emitted_utc = strdup("2026-11-13T00:00:00Z");
    pchie_buf can, can2;
    pchie_buf_init(&can);
    (void)pchie_anchor_canonical(&a, &can);
    pchie_anchor_record b;
    if (!pchie_anchor_record_parse(pchie_buf_cstr(&can), &b, &err)) { printf("FAIL parse\n"); return 1; }
    pchie_buf_init(&can2);
    (void)pchie_anchor_canonical(&b, &can2);
    CHECK(!strcmp(pchie_buf_cstr(&can), pchie_buf_cstr(&can2)), "anchor round-trip");
    bool threw = false;
    pchie_anchor_record c;
    pchie_buf bad;
    pchie_buf_init(&bad);
    pchie_buf_append(&bad, can.data, can.len);
    pchie_buf_append_str(&bad, "|x=1");
    if (!pchie_anchor_record_parse(pchie_buf_cstr(&bad), &c, &err)) threw = true;
    else pchie_anchor_record_free(&c);
    CHECK(threw, "non-canonical anchor rejected");
    printf("keygen_s=%.6f sig_bytes=%zu fp_sample=%s\n", kg, sl1, f1);
    {
        uint8_t (*p5)[32] = NULL, (*p33)[32] = NULL, (*c29)[32] = NULL, (*c32)[32] = NULL, (*i23)[32] = NULL;
        size_t n5 = 0, n33 = 0, nc29 = 0, nc32 = 0, ni23 = 0;
        int refused = 0;
        if (!pchie_anchor_mth(L, 3, 0, 5, h, &err)) ++refused;
        if (!pchie_anchor_mth(L, 3, 2, 1, h, &err)) ++refused;
        if (!pchie_anchor_inclusion_proof(L, 3, 0, 5, &p5, &n5, &err)) ++refused;
        if (!pchie_anchor_inclusion_proof(L, 3, 3, 3, &p33, &n33, &err)) ++refused;
        if (!pchie_anchor_consistency_proof(L, 3, 2, 9, &c29, &nc29, &err)) ++refused;
        if (!pchie_anchor_consistency_proof(L, 3, 3, 2, &c32, &nc32, &err)) ++refused;
        char rmsg[64];
        snprintf(rmsg, sizeof rmsg, "merkle helpers refuse out-of-range trees (%d/6)", refused);
        CHECK(refused == 6, rmsg);
        (void)pchie_anchor_inclusion_proof(L, 3, 2, 3, &i23, &ni23, &err);
        uint8_t (*ce)[32] = NULL;
        size_t nce = 0;
        (void)pchie_anchor_consistency_proof(L, 3, 3, 3, &ce, &nce, &err);
        uint8_t r3a[32], r3b[32];
        (void)pchie_anchor_mth(L, 3, 0, 3, r3a, &err);
        (void)pchie_anchor_mth(L, 70, 0, 3, r3b, &err);
        CHECK(ni23 == 1 && nce == 0 && memcmp(r3a, r3b, 32) == 0, "merkle helpers unchanged in range");
        free(p5); free(p33); free(c29); free(c32); free(i23); free(ce);
    }
    pchie_hbs_key_free(&k);
    pchie_anchor_record_free(&a);
    pchie_anchor_record_free(&b);
    pchie_buf_free(&can);
    pchie_buf_free(&can2);
    pchie_buf_free(&bad);
    printf("%s %d passed, %d failed\n", fails ? "UNIT FAIL" : "UNIT PASS", passes, fails);
    return fails ? 1 : 0;
}
