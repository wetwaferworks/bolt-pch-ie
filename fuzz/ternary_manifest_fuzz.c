/* Bolt PCHIE (C port) - fuzz driver for the ternary folder's manifest.tsv
 * (pchie_ternary_folder_parse). C port of fuzz/pchie_ternary_manifest_fuzz.cpp:
 * pchie_ternary_manifest_fuzz <iterations> <seed> mutates real-looking manifests (bytes, tabs,
 * newlines, path characters, hex digits, truncation, repeats) with the same MT19937-64 stream as
 * the C++ driver. Build with -DPCHIE_LIBFUZZER -fsanitize=fuzzer for libFuzzer.
 * Anything accepted must name only plain files inside the folder, each with a 64-digit
 * lowercase SHA-256, and a refusal must leave nothing behind.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/ternary_folder.h"
#include "mt64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int exercise(const uint8_t *data, size_t len) {
    pchie_ternary_folder tf;
    pchie_ternary_folder_init(&tf);
    pchie_err err = {{0}};
    if (!pchie_ternary_folder_parse(&tf, data, len, &err)) {
        if (!err.msg[0] || tf.n != 0 || tf.manifest_sha256[0]) abort();
        pchie_ternary_folder_free(&tf);
        return 0;
    }
    if (tf.n == 0 || strlen(tf.manifest_sha256) != 64) abort();
    for (size_t i = 0; i < tf.n; ++i) {
        const char *f = tf.by_name[i].file;
        if (!tf.by_name[i].name[0] || !f[0] || strchr(f, '/') || strchr(f, '\\') || strchr(f, ':') || strstr(f, ".."))
            abort();
        for (const unsigned char *c = (const unsigned char *)f; *c; ++c)
            if (*c < 0x20 || *c == 0x7F) abort();
        const char *h = tf.by_name[i].sha256;
        if (strlen(h) != 64 || strspn(h, "0123456789abcdef") != 64) abort();
    }
    pchie_ternary_folder_free(&tf);
    return 1;
}

#if defined(PCHIE_LIBFUZZER)
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    exercise(data, size);
    return 0;
}
#else
static void seed_manifest(pchie_buf *m, int rows) {
    pchie_buf_init(m);
    pchie_buf_append_str(m, "index\tname\tsource_type\trows\tcols\tsha256\tfile\n");
    for (int i = 0; i < rows; ++i) {
        char sha[65];
        for (int k = 0; k < 64; ++k) sha[k] = "0123456789abcdef"[(i * 7 + k * 3) % 16];
        sha[64] = 0;
        pchie_buf_printf(m, "%04d\tmodel.language_model.layers.%d.mlp.down_proj.weight\tBF16\t2560\t10240\t%s\t%04d_model.language_model.layers.%d.mlp.down_proj.weight.ptn\n",
                         i, 38 + i, sha, i, 38 + i);
    }
}

/* std::string edits on a pchie_buf (len bytes, NULs allowed). */
static void buf_insert(pchie_buf *b, size_t at, const uint8_t *p, size_t n) {
    if (!pchie_buf_reserve(b, b->len + n + 1)) abort();
    memmove(b->data + at + n, b->data + at, b->len - at);
    memcpy(b->data + at, p, n);
    b->len += n;
}

int main(int argc, char **argv) {
    const long iterations = argc > 1 ? atol(argv[1]) : 100000;
    const unsigned seed = argc > 2 ? (unsigned)atoi(argv[2]) : 1u;
    mt64 rng;
    mt64_seed(&rng, seed);
    pchie_buf seeds[3];
    seed_manifest(&seeds[0], 1);
    seed_manifest(&seeds[1], 4);
    seed_manifest(&seeds[2], 28);
    for (int i = 0; i < 3; ++i)
        if (!exercise(seeds[i].data, seeds[i].len)) {
            printf("a seed does not parse\n");
            return 1;
        }
    static const uint8_t interesting[] = {'\t', '\n', '\r', '/', '\\', ':', '.', '"', '*', '?', '|', '<',
                                          '>',  '\0', 'a',  'f', 'g',  'A', '0', '9', ' ', 0x7f, 0xff};
    long parsed = 0;
    pchie_buf b, tmp;
    pchie_buf_init(&b);
    pchie_buf_init(&tmp);
    for (long it = 0; it < iterations; ++it) {
        const pchie_buf *src = &seeds[mt64_next(&rng) % 3];
        b.len = 0;
        if (!pchie_buf_append(&b, src->data, src->len)) abort();
        const int edits = 1 + (int)(mt64_next(&rng) % 6);
        for (int e = 0; e < edits && b.len != 0; ++e) {
            const size_t at = (size_t)(mt64_next(&rng) % b.len);
            switch ((int)(mt64_next(&rng) % 7)) {
            case 0:
                b.data[at] = (uint8_t)(b.data[at] ^ (uint8_t)(1u << (mt64_next(&rng) % 8)));
                break;
            case 1:
                b.data[at] = interesting[mt64_next(&rng) % sizeof interesting];
                break;
            case 2: {
                const uint8_t c = interesting[mt64_next(&rng) % sizeof interesting];
                buf_insert(&b, at, &c, 1);
                break;
            }
            case 3: {
                size_t n = (size_t)(1 + mt64_next(&rng) % 8);
                if (n > b.len - at) n = b.len - at;
                memmove(b.data + at, b.data + at + n, b.len - at - n);
                b.len -= n;
                break;
            }
            case 4:
                b.len = (size_t)(mt64_next(&rng) % (b.len + 1));
                break;
            case 5: {
                size_t n = (size_t)(1 + mt64_next(&rng) % 200);
                if (n > b.len - at) n = b.len - at;
                const size_t where = (size_t)(mt64_next(&rng) % b.len);
                tmp.len = 0;
                if (!pchie_buf_append(&tmp, b.data + at, n)) abort();
                buf_insert(&b, where, tmp.data, n);
                break;
            }
            default:
                buf_insert(&b, at, (const uint8_t *)"../", 3);
                break;
            }
        }
        parsed += exercise(b.data, b.len);
    }
    pchie_buf_free(&b);
    pchie_buf_free(&tmp);
    for (int i = 0; i < 3; ++i) pchie_buf_free(&seeds[i]);
    printf("pchie_ternary_manifest_fuzz: %ld inputs, %ld accepted, no crash, no invariant broken\n", iterations, parsed);
    return 0;
}
#endif
