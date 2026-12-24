/* Bolt PCHIE (C port) - P1 run manifest battery (PCH Upgrade Packet, Section 4
 * package P1; schema in docs/Run-Manifest-Schema-v1.md).
 *
 * Positive: a complete manifest is produced for a model-backed run description,
 * serializes canonically, round-trips, writes and reads back, verifies its
 * artifacts, and binds to a ratchet journal in both directions (the manifest
 * names the journal genesis head; the journal's first bound record is the
 * manifest full digest, and the journal replays to its head under
 * pchie_chain_verify from the captured records alone).
 *
 * Determinism: two manifests with identical deterministic fields and different
 * instance fields (run id, nonce, start time, host) share a configuration
 * digest and differ in full digest; one manifest serializes to identical bytes
 * twice.
 *
 * Negative, each required to be DETECTED: a tampered identity field (artifact
 * hash no longer matches the file), a swapped fixture (fixture field checked
 * against the wrong file), a mismatched code identity (tree hash compared
 * against a foreign digest), a corrupted length, a trailing byte, an unknown
 * tag, out-of-order and duplicate tags, a missing required field, and a
 * stochastic profile missing its noise fields.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/run_manifest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0, g_fail = 0;
static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (ok) ++g_pass; else ++g_fail;
}

static const char *MODEL_PATH = "test_run_manifest_model.bin";
static const char *FIXTURE_PATH = "test_run_manifest_fixture.bin";
static const char *MANIFEST_PATH = "test_run_manifest_out.pcmf";

static bool write_file(const char *path, const char *content) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    size_t n = strlen(content);
    bool ok = fwrite(content, 1, n, f) == n;
    fclose(f);
    return ok;
}

/* Fill every field a complete BASE manifest needs, around the given artifacts. */
static bool build_manifest(pchie_manifest *m, const uint8_t model_hash[32], uint64_t model_size,
                           const uint8_t fixture_hash[32], const uint8_t genesis_head[32],
                           const char *run_id, const uint8_t nonce[16], uint64_t start_s, const char *host) {
    const char *err = NULL;
    pchie_manifest_init(m);
    return pchie_manifest_fill_build_identity(m, &err) &&
           pchie_manifest_fill_platform(m, "cpu-test", 4, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_PROFILE, "BASE", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_RUN_ID, run_id, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_BRANCH_ID, "main", &err) &&
           pchie_manifest_set_u64(m, PCHIE_MF_EPOCH, 0, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_PRODUCER_ID, "test_run_manifest", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_MODEL_ID, "model-a.bin", &err) &&
           pchie_manifest_set_sha256(m, PCHIE_MF_MODEL_SHA256, model_hash, &err) &&
           pchie_manifest_set_u64(m, PCHIE_MF_MODEL_BYTES, model_size, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_FIXTURE_ID, "fixture-b.bin", &err) &&
           pchie_manifest_set_sha256(m, PCHIE_MF_FIXTURE_SHA256, fixture_hash, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_OBSERVATION_SCHEMA, "test-schema", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_QUANTIZATION, "none", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_LOADER_VERSION, "test loader 1", &err) &&
           pchie_manifest_set_u64(m, PCHIE_MF_SEED_AGENT, 12345, &err) &&
           pchie_manifest_set_u64(m, PCHIE_MF_SEED_ENVIRONMENT, 67890, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_RNG_SCHEDULE,
                                  "agent stream consumed by the sampler; environment stream declared, not consumed", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_SAMPLING_ALGORITHM, "greedy", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_NOISE_TYPE, "NONE", &err) &&
           pchie_manifest_set_bytes(m, PCHIE_MF_CONFIG_CANONICAL, "alpha=1\nbeta=two\n", 16, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_CHAIN_MODE, "journal: ratchet v2 (test chain)", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_JOURNAL_ID, "test-journal", &err) &&
           pchie_manifest_set_sha256(m, PCHIE_MF_JOURNAL_GENESIS_HEAD, genesis_head, &err) &&
           pchie_manifest_set_bytes(m, PCHIE_MF_INSTANCE_NONCE, nonce, 16, &err) &&
           pchie_manifest_set_u64(m, PCHIE_MF_START_UNIX_SECONDS, start_s, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_HOST_ID, host, &err);
}

/* Capture appended records through the chain observer (the dream provenance
 * pattern: the audit trusts the captured records and the head, nothing else). */
typedef struct { uint32_t kind; uint8_t payload[64]; size_t len; } captured;
static captured g_cap[8];
static size_t g_cap_n;
static void capture(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)ctx; (void)c;
    if (!r || g_cap_n >= 8 || r->payload_len > 64) return;
    g_cap[g_cap_n].kind = r->kind;
    g_cap[g_cap_n].len = r->payload_len;
    memcpy(g_cap[g_cap_n].payload, r->payload, r->payload_len);
    ++g_cap_n;
}

static long find_bytes(const uint8_t *hay, size_t hn, const uint8_t *needle, size_t nn) {
    if (nn > hn) return -1;
    for (size_t i = 0; i + nn <= hn; ++i)
        if (memcmp(hay + i, needle, nn) == 0) return (long)i;
    return -1;
}

int main(void) {
    const char *err = NULL;
    check(write_file(MODEL_PATH, "model-a weights, deterministic test content\n"), "setup: model artifact written");
    check(write_file(FIXTURE_PATH, "fixture-b content, different from the model\n"), "setup: fixture artifact written");
    uint8_t model_hash[32], fixture_hash[32];
    uint64_t model_size = 0;
    check(pchie_manifest_hash_file(MODEL_PATH, model_hash, &model_size, &err), "setup: model artifact hashed");
    check(pchie_manifest_hash_file(FIXTURE_PATH, fixture_hash, NULL, &err), "setup: fixture artifact hashed");

    /* The journal first: a ratchet chain whose genesis binds the model hash, so
     * the manifest can name its genesis head (binding direction 1). */
    pchie_ratchet_genesis gen;
    pchie_ratchet_genesis_init(&gen);
    memcpy(gen.weights_sha256, model_hash, 32);
    gen.weights_len = 32;
    gen.run_id = "run-manifest-test-1";
    gen.harness_version = PCHIE_HARNESS_VERSION_STR;
    pchie_hash_chain chain;
    check(pchie_chain_init_ratchet(&chain, &gen, &err), "journal: ratchet chain initialized");
    uint8_t genesis_head[32];
    pchie_chain_head(&chain, genesis_head);
    chain.observer = capture;
    chain.observer_ctx = NULL;

    static const uint8_t nonce1[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    static const uint8_t nonce2[16] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0};
    pchie_manifest m;
    check(build_manifest(&m, model_hash, model_size, fixture_hash, genesis_head,
                         "run-manifest-test-1", nonce1, 1766500000ull, "test-host"),
          "positive: complete manifest built");
    check(pchie_manifest_check_complete(&m, &err), "positive: manifest is complete under the P1 bar");

    uint8_t full1[32], conf1[32];
    check(pchie_manifest_digest_full(&m, full1, &err), "positive: full digest computed");
    check(pchie_manifest_digest_config(&m, conf1, &err), "positive: configuration digest computed");
    check(memcmp(full1, conf1, 32) != 0, "positive: full and configuration digests are domain separated");

    /* Binding direction 2: the journal's first bound record is the manifest digest. */
    check(pchie_manifest_bind_to_chain(&m, &chain, &err), "binding: manifest digest appended to the journal");
    check(g_cap_n == 1 && g_cap[0].kind == PCHIE_REC_CUSTOM && g_cap[0].len == 32 &&
              memcmp(g_cap[0].payload, full1, 32) == 0,
          "binding: first journal record carries the manifest full digest");
    {
        pchie_chain_record recs[1];
        recs[0].kind = g_cap[0].kind; recs[0].payload = g_cap[0].payload; recs[0].payload_len = g_cap[0].len;
        pchie_hash_chain scratch;
        pchie_chain_init_ratchet(&scratch, &gen, NULL);
        uint8_t head[32];
        pchie_chain_head(&chain, head);
        pchie_chain_verify_result vr = pchie_chain_verify(&scratch, recs, 1, head, 32);
        check(vr.ok, "binding: captured journal replays to the live head");
        pchie_chain_destroy(&scratch);
    }
    {
        const pchie_manifest_field *gh = pchie_manifest_get(&m, PCHIE_MF_JOURNAL_GENESIS_HEAD);
        check(gh && gh->len == 32 && memcmp(gh->data, genesis_head, 32) == 0,
              "binding: manifest names the journal genesis head");
    }

    /* Canonical serialization and round-trip. */
    pchie_bytebuf s1, s2;
    pchie_bytes_init(&s1); pchie_bytes_init(&s2);
    check(pchie_manifest_serialize(&m, &s1, &err) && pchie_manifest_serialize(&m, &s2, &err),
          "positive: serialization succeeds");
    check(s1.n == s2.n && memcmp(s1.p, s2.p, s1.n) == 0, "determinism: one manifest, one serialization, twice");
    pchie_manifest back;
    check(pchie_manifest_parse(s1.p, s1.n, &back, &err), "positive: serialized manifest parses");
    uint8_t full_back[32], conf_back[32];
    pchie_manifest_digest_full(&back, full_back, NULL);
    pchie_manifest_digest_config(&back, conf_back, NULL);
    check(memcmp(full_back, full1, 32) == 0 && memcmp(conf_back, conf1, 32) == 0,
          "positive: round-trip preserves both digests");
    pchie_manifest_free(&back);

    /* File form. */
    check(pchie_manifest_write_file(&m, MANIFEST_PATH, &err), "positive: manifest written to its bundle file");
    pchie_manifest from_file;
    check(pchie_manifest_read_file(MANIFEST_PATH, &from_file, &err), "positive: manifest read back from file");
    uint8_t full_file[32];
    pchie_manifest_digest_full(&from_file, full_file, NULL);
    check(memcmp(full_file, full1, 32) == 0, "positive: file form preserves the full digest");
    pchie_manifest_free(&from_file);

    /* Artifact verification. */
    check(pchie_manifest_verify_file(&m, PCHIE_MF_MODEL_SHA256, MODEL_PATH, &err),
          "positive: model identity verifies against the model file");
    check(pchie_manifest_verify_file(&m, PCHIE_MF_FIXTURE_SHA256, FIXTURE_PATH, &err),
          "positive: fixture identity verifies against the fixture file");

    /* Determinism across instances. */
    pchie_manifest m2;
    check(build_manifest(&m2, model_hash, model_size, fixture_hash, genesis_head,
                         "run-manifest-test-2", nonce2, 1766599999ull, "other-host"),
          "determinism: second instance manifest built");
    uint8_t full2[32], conf2[32];
    pchie_manifest_digest_full(&m2, full2, NULL);
    pchie_manifest_digest_config(&m2, conf2, NULL);
    check(memcmp(conf2, conf1, 32) == 0, "determinism: same configuration, same configuration digest");
    check(memcmp(full2, full1, 32) != 0, "determinism: different instance fields, different full digest");
    pchie_manifest_free(&m2);

    /* Negative: tampered identity field. Flip one byte of the model hash inside
     * the serialized form; structure still parses, identity must not verify. */
    {
        pchie_bytebuf t; pchie_bytes_init(&t);
        pchie_manifest_serialize(&m, &t, NULL);
        long at = find_bytes(t.p, t.n, model_hash, 32);
        check(at >= 0, "negative setup: model hash located in the serialized form");
        t.p[at] ^= 0xFF;
        pchie_manifest tm;
        bool parsed = pchie_manifest_parse(t.p, t.n, &tm, &err);
        check(parsed, "negative: tampered manifest still parses (structure is not identity)");
        check(parsed && !pchie_manifest_verify_file(&tm, PCHIE_MF_MODEL_SHA256, MODEL_PATH, &err),
              "negative: tampered model identity is detected against the file");
        if (parsed) pchie_manifest_free(&tm);
        pchie_bytes_free(&t);
    }
    /* Negative: swapped fixture. */
    check(!pchie_manifest_verify_file(&m, PCHIE_MF_FIXTURE_SHA256, MODEL_PATH, &err),
          "negative: swapped fixture is detected (fixture field against the model file)");
    /* Negative: mismatched code identity. */
    {
        uint8_t zero[32] = {0};
        check(!pchie_manifest_field_equals(&m, PCHIE_MF_CODE_TREE_SHA256, zero),
              "negative: mismatched code identity is detected");
        const pchie_manifest_field *ct = pchie_manifest_get(&m, PCHIE_MF_CODE_TREE_SHA256);
        check(ct && pchie_manifest_field_equals(&m, PCHIE_MF_CODE_TREE_SHA256, ct->data),
              "positive: the manifest's own code identity matches itself");
    }
    /* Negative: structural corruption. */
    {
        pchie_bytebuf t; pchie_bytes_init(&t);
        pchie_manifest_serialize(&m, &t, NULL);
        pchie_manifest junk;
        check(!pchie_manifest_parse(t.p, t.n - 1, &junk, &err), "negative: truncated manifest rejected");
        pchie_bytes_put_u8(&t, 0);
        check(!pchie_manifest_parse(t.p, t.n, &junk, &err), "negative: trailing byte rejected");
        pchie_bytes_free(&t);
    }
    {
        /* hand-built: out-of-order tags, then duplicate tags, then an unknown tag */
        uint8_t buf[64];
        pchie_manifest junk;
        memcpy(buf, "PCMF\0\1\0\2", 8);
        buf[8] = 0; buf[9] = 3; buf[10] = 0; buf[11] = 0; buf[12] = 0; buf[13] = 4; memcpy(buf + 14, "main", 4);
        buf[18] = 0; buf[19] = 1; buf[20] = 0; buf[21] = 0; buf[22] = 0; buf[23] = 4; memcpy(buf + 24, "BASE", 4);
        check(!pchie_manifest_parse(buf, 28, &junk, &err), "negative: out-of-order tags rejected");
        buf[19] = 3; memcpy(buf + 24, "main", 4);
        check(!pchie_manifest_parse(buf, 28, &junk, &err), "negative: duplicate tags rejected");
        buf[9] = 0x7F; buf[19] = 0x7E;
        check(!pchie_manifest_parse(buf, 28, &junk, &err), "negative: unknown tags rejected");
    }
    /* Negative: missing required field, named in the error. */
    {
        pchie_manifest inc;
        pchie_manifest_init(&inc);
        const char *e2 = NULL;
        bool built = pchie_manifest_fill_build_identity(&inc, &e2) &&
                     pchie_manifest_fill_platform(&inc, "cpu-test", 4, &e2) &&
                     pchie_manifest_set_str(&inc, PCHIE_MF_PROFILE, "BASE", &e2) &&
                     pchie_manifest_set_str(&inc, PCHIE_MF_BRANCH_ID, "main", &e2) &&
                     pchie_manifest_set_u64(&inc, PCHIE_MF_EPOCH, 0, &e2) &&
                     pchie_manifest_set_str(&inc, PCHIE_MF_PRODUCER_ID, "test_run_manifest", &e2) &&
                     pchie_manifest_set_str(&inc, PCHIE_MF_MODEL_ID, "model-a.bin", &e2);
        check(built, "negative setup: partial manifest built");
        err = NULL;
        check(!pchie_manifest_check_complete(&inc, &err) && err && strstr(err, "MODEL_SHA256"),
              "negative: incomplete manifest refused, naming the missing field");
        pchie_manifest_free(&inc);
    }
    /* Negative: stochastic profile without its noise fields; then completed.
     * The builder has no replace operation, so the variant is made by direct
     * field surgery on the NOISE_TYPE payload: "NONE" becomes "ACTION_REPEAT". */
    {
        pchie_manifest nz;
        check(build_manifest(&nz, model_hash, model_size, fixture_hash, genesis_head,
                             "run-manifest-test-3", nonce1, 1766500000ull, "test-host"),
              "negative setup: noise variant base built");
        for (size_t i = 0; i < nz.n; ++i) {
            if (nz.fields[i].tag == PCHIE_MF_NOISE_TYPE) {
                free(nz.fields[i].data);
                const char *rep = "ACTION_REPEAT";
                nz.fields[i].len = strlen(rep);
                nz.fields[i].data = (uint8_t *)malloc(nz.fields[i].len);
                memcpy(nz.fields[i].data, rep, nz.fields[i].len);
            }
        }
        err = NULL;
        check(!pchie_manifest_check_complete(&nz, &err) && err && strstr(err, "NOISE_PROBABILITY_PPM"),
              "negative: stochastic profile without noise fields is incomplete");
        check(pchie_manifest_set_u32(&nz, PCHIE_MF_NOISE_PROBABILITY_PPM, 250000, &err) &&
                  pchie_manifest_set_str(&nz, PCHIE_MF_NOISE_APPLICATION_LEVEL, "DECISION_STEP_ENV_BOUNDARY", &err) &&
                  pchie_manifest_set_u64(&nz, PCHIE_MF_NOISE_SEED, 424242, &err) &&
                  pchie_manifest_check_complete(&nz, &err),
              "positive: declared stochastic profile completes with its noise fields");
        pchie_manifest_free(&nz);
    }

    pchie_manifest_free(&m);
    pchie_chain_destroy(&chain);
    pchie_bytes_free(&s1);
    pchie_bytes_free(&s2);
    remove(MODEL_PATH);
    remove(FIXTURE_PATH);
    remove(MANIFEST_PATH);
    printf("RUN MANIFEST: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
