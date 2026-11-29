/* Bolt PCHIE (C port) - fuzz driver for MJHEMI2 sample sets (pchie_hemi_set_parse). C port of
 * fuzz/pchie_hemi_set_fuzz.cpp: pchie_hemi_set_fuzz <iterations> <seed> mutates valid sets (bit
 * flips, edge bytes, truncation, extension, and mutations resealed past the SHA-256) with the
 * same MT19937-64 stream as the C++ driver, so a run with the same seed sees the same inputs
 * and reports the same parsed count. Build with -DPCHIE_LIBFUZZER -fsanitize=fuzzer for libFuzzer.
 * Every input that parses must re-encode to the same bytes and give a sane tally.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/hemi_set.h"
#include "pchie_c/sha256.h"
#include "mt64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int exercise(const uint8_t *data, size_t len) {
    pchie_hemi_set s;
    pchie_hemi_set_init(&s, NULL);
    pchie_err err = {{0}};
    if (!pchie_hemi_set_parse(data, len, &s, &err)) {
        if (!err.msg[0] || s.n != 0) abort();
        pchie_hemi_set_free(&s);
        return 0;
    }
    pchie_buf again;
    pchie_buf_init(&again);
    if (!pchie_hemi_set_encode(&s, &again)) abort();
    if (again.len != len || memcmp(again.data, data, len) != 0) abort();
    pchie_buf_free(&again);
    const pchie_hemi_tally t = pchie_hemi_set_tally(&s);
    if (t.steps != s.n || t.cleared + t.not_yet > t.steps || pchie_hemi_tally_judged(&t) > t.steps ||
        pchie_hemi_tally_judge_bp(&t) > 10000)
        abort();
    for (size_t i = 0; i < s.n; ++i) {
        const uint32_t a = pchie_hemi_pick(s.r[i].watcher_probs, s.h.n_actions, 0xFFFFu);
        if (a >= s.h.n_actions) abort();
    }
    pchie_hemi_set_free(&s);
    return 1;
}

#if defined(PCHIE_LIBFUZZER)
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    exercise(data, size);
    return 0;
}
#else
static pchie_buf seed_set(uint32_t n, uint8_t features, uint8_t actions, pchie_hemi_purpose purpose) {
    pchie_hemi_header h;
    pchie_hemi_header_default(&h);
    h.round = 3;
    h.pass = 1;
    h.purpose = (uint8_t)purpose;
    h.world = PCHIE_WORLD_GRID_MAZE;
    h.n_features = features;
    h.n_actions = actions;
    h.seed = 42;
    pchie_hemi_set s;
    pchie_hemi_set_init(&s, &h);
    pchie_err err = {{0}};
    for (uint32_t i = 0; i < n; ++i) {
        pchie_hemi_record r;
        pchie_hemi_record_default(&r);
        r.episode = i / 4;
        r.step = (uint16_t)(i % 4);
        for (uint32_t f = 0; f < features; ++f) r.features[f] = (int8_t)(i * 3 + f);
        float lg[PCHIE_HEMI_MAX_ACTIONS];
        for (uint32_t a = 0; a < actions; ++a) lg[a] = (float)((i * 7 + a * 5) % 11);
        pchie_hemi_to_q16(lg, actions, (1u << actions) - 1u, r.actor_probs);
        for (uint32_t a = 0; a < actions; ++a) lg[a] = (float)((i * 3 + a * 2) % 7);
        pchie_hemi_to_q16(lg, actions, (1u << actions) - 1u, r.watcher_probs);
        r.actor_move = (uint8_t)pchie_hemi_pick(r.actor_probs, actions, (1u << actions) - 1u);
        r.verdict = pchie_hemi_judge(r.watcher_probs, actions, (1u << actions) - 1u, r.actor_move);
        r.grade = (uint8_t)(1 + i % 3);
        if (!pchie_hemi_set_add(&s, &r, &err)) abort();
    }
    pchie_buf out;
    pchie_buf_init(&out);
    if (!pchie_hemi_set_encode(&s, &out)) abort();
    pchie_hemi_set_free(&s);
    return out;
}

int main(int argc, char **argv) {
    const long iterations = argc > 1 ? atol(argv[1]) : 100000;
    const unsigned seed = argc > 2 ? (unsigned)atoi(argv[2]) : 1u;
    mt64 rng;
    mt64_seed(&rng, seed);
    pchie_buf seeds[4] = {seed_set(12, 8, 6, PCHIE_PURPOSE_LESSON), seed_set(1, 1, 2, PCHIE_PURPOSE_LESSON),
                          seed_set(5, 64, 16, PCHIE_PURPOSE_HOLDOUT), seed_set(0, 8, 6, PCHIE_PURPOSE_LESSON)};
    long parsed = 0;
    for (int i = 0; i < 4; ++i)
        if (!exercise(seeds[i].data, seeds[i].len)) {
            printf("a seed does not parse\n");
            return 1;
        }
    pchie_buf b;
    pchie_buf_init(&b);
    for (long it = 0; it < iterations; ++it) {
        const pchie_buf *src = &seeds[mt64_next(&rng) % 4];
        b.len = 0;
        if (!pchie_buf_append(&b, src->data, src->len)) abort();
        const int kind = (int)(mt64_next(&rng) % 6);
        const int edits = 1 + (int)(mt64_next(&rng) % 4);
        for (int e = 0; e < edits && b.len != 0; ++e) {
            const size_t at = (size_t)(mt64_next(&rng) % b.len);
            if (kind == 0) b.data[at] ^= (uint8_t)(1u << (mt64_next(&rng) % 8));
            else if (kind == 1) {
                static const uint8_t edge[] = {0, 1, 2, 3, 4, 5, 16, 17, 64, 65, 0x7F, 0x80, 0xFF};
                b.data[at] = edge[mt64_next(&rng) % sizeof edge];
            } else if (kind == 2) b.len = (size_t)(mt64_next(&rng) % (b.len + 1));
            else if (kind == 3) {
                /* C++: b.insert(b.end(), size_t(1 + rng() % 40), uint8_t(rng())), whose two draws come in an
                 * unspecified order. Two values are drawn either way and an extended set fails its
                 * SHA-256 trailer, so the stream and the parsed count do not depend on the order. */
                const uint8_t v = (uint8_t)mt64_next(&rng);
                const size_t count = (size_t)(1 + mt64_next(&rng) % 40);
                for (size_t k = 0; k < count; ++k)
                    if (!pchie_buf_append(&b, &v, 1)) abort();
            } else b.data[at] = (uint8_t)mt64_next(&rng);
        }
        if (kind >= 4 && b.len >= PCHIE_HEMI_TRAILER_BYTES) { /* reseal, so the field checks are what refuses it */
            pchie_sha256_ctx s;
            pchie_sha256_init(&s);
            pchie_sha256_update(&s, b.data, b.len - PCHIE_HEMI_TRAILER_BYTES);
            pchie_sha256_final(&s, b.data + b.len - PCHIE_HEMI_TRAILER_BYTES);
        }
        parsed += exercise(b.data, b.len);
    }
    pchie_buf_free(&b);
    for (int i = 0; i < 4; ++i) pchie_buf_free(&seeds[i]);
    printf("pchie_hemi_set_fuzz: %ld inputs, %ld parsed, no crash, no invariant broken\n", iterations, parsed);
    return 0;
}
#endif
