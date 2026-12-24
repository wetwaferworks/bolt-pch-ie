/* Bolt PCHIE (C port) - P1 minimal offline manifest checker.
 *
 * The P1 check path for a run manifest (docs/Run-Manifest-Schema-v1.md): strict
 * parse, completeness, both digests, and artifact identity recomputation. This is
 * deliberately NOT the P2 verifier: it checks structure and identity only, makes
 * no authenticity claim, and knows nothing about signatures or trust policy. P2's
 * pchie_verify adds those and should reuse this parser.
 *
 *   pchie_manifest_check MANIFEST.bin [--model FILE] [--fixture FILE]
 *                                     [--tree-hash HEX64] [--dump]
 *
 * Exit codes: 0 = every requested check passed; 2 = parse error; 3 = incomplete
 * manifest; 4 = artifact hash mismatch; 5 = code identity mismatch; 6 = I/O or
 * usage error. The first failed check is the one reported.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/run_manifest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void hex32(const uint8_t d[32], char out[65]) {
    static const char *H = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) { out[2 * i] = H[d[i] >> 4]; out[2 * i + 1] = H[d[i] & 15]; }
    out[64] = '\0';
}
static bool parse_hex32(const char *s, uint8_t out[32]) {
    if (strlen(s) != 64) return false;
    for (int i = 0; i < 32; ++i) {
        int v = 0;
        for (int k = 0; k < 2; ++k) {
            char c = s[2 * i + k];
            int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            v = v * 16 + d;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

static void dump_manifest(const pchie_manifest *m) {
    for (size_t i = 0; i < m->n; ++i) {
        const pchie_manifest_field *f = &m->fields[i];
        printf("  0x%04x %-26s ", f->tag, pchie_manifest_field_name(f->tag));
        switch (f->type) {
            case PCHIE_MT_STR: printf("\"%.*s\"\n", (int)f->len, (const char *)f->data); break;
            case PCHIE_MT_SHA256: { char h[65]; hex32(f->data, h); printf("sha256:%s\n", h); } break;
            case PCHIE_MT_U64: { uint64_t v = 0; for (int k = 0; k < 8; ++k) v = (v << 8) | f->data[k]; printf("u64:%llu\n", (unsigned long long)v); } break;
            case PCHIE_MT_U32: { uint32_t v = 0; for (int k = 0; k < 4; ++k) v = (v << 8) | f->data[k]; printf("u32:%lu\n", (unsigned long)v); } break;
            case PCHIE_MT_U8: printf("u8:%u\n", f->data[0]); break;
            default: printf("bytes[%zu]\n", f->len); break;
        }
    }
}

int main(int argc, char **argv) {
    const char *path = NULL, *model = NULL, *fixture = NULL, *tree_hex = NULL;
    bool dump = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) model = argv[++i];
        else if (strcmp(argv[i], "--fixture") == 0 && i + 1 < argc) fixture = argv[++i];
        else if (strcmp(argv[i], "--tree-hash") == 0 && i + 1 < argc) tree_hex = argv[++i];
        else if (strcmp(argv[i], "--dump") == 0) dump = true;
        else if (!path) path = argv[i];
        else { fprintf(stderr, "usage: pchie_manifest_check MANIFEST [--model FILE] [--fixture FILE] [--tree-hash HEX64] [--dump]\n"); return 6; }
    }
    if (!path) {
        fprintf(stderr, "usage: pchie_manifest_check MANIFEST [--model FILE] [--fixture FILE] [--tree-hash HEX64] [--dump]\n");
        return 6;
    }
    pchie_manifest m;
    const char *err = NULL;
    if (!pchie_manifest_read_file(path, &m, &err)) {
        printf("manifest_check: PARSE FAIL: %s\n", err ? err : "unknown");
        return 2;
    }
    if (!pchie_manifest_check_complete(&m, &err)) {
        printf("manifest_check: INCOMPLETE: %s\n", err ? err : "unknown");
        pchie_manifest_free(&m);
        return 3;
    }
    uint8_t df[32], dc[32];
    pchie_manifest_digest_full(&m, df, NULL);
    pchie_manifest_digest_config(&m, dc, NULL);
    char hf[65], hc[65];
    hex32(df, hf); hex32(dc, hc);
    printf("manifest_check: structure OK, complete, %zu fields\n", m.n);
    printf("manifest_check: full digest   %s\n", hf);
    printf("manifest_check: config digest %s\n", hc);
    if (dump) dump_manifest(&m);
    if (model) {
        if (!pchie_manifest_verify_file(&m, PCHIE_MF_MODEL_SHA256, model, &err)) {
            printf("manifest_check: MODEL MISMATCH: %s\n", err ? err : "unknown");
            pchie_manifest_free(&m);
            return 4;
        }
        printf("manifest_check: model identity matches %s\n", model);
    }
    if (fixture) {
        if (!pchie_manifest_verify_file(&m, PCHIE_MF_FIXTURE_SHA256, fixture, &err)) {
            printf("manifest_check: FIXTURE MISMATCH: %s\n", err ? err : "unknown");
            pchie_manifest_free(&m);
            return 4;
        }
        printf("manifest_check: fixture identity matches %s\n", fixture);
    }
    if (tree_hex) {
        uint8_t want[32];
        if (!parse_hex32(tree_hex, want)) {
            fprintf(stderr, "manifest_check: --tree-hash is not 64 hex characters\n");
            pchie_manifest_free(&m);
            return 6;
        }
        if (!pchie_manifest_field_equals(&m, PCHIE_MF_CODE_TREE_SHA256, want)) {
            printf("manifest_check: CODE IDENTITY MISMATCH: manifest tree hash differs from the supplied tree hash\n");
            pchie_manifest_free(&m);
            return 5;
        }
        printf("manifest_check: code identity matches the supplied tree hash\n");
    }
    printf("manifest_check: PASS (structural and identity checks only; authenticity is P2)\n");
    pchie_manifest_free(&m);
    return 0;
}
