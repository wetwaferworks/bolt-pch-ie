/* Bolt PCHIE (C port) - P2 receipt battery (PCH Upgrade Packet, Section 4
 * package P2; schema in docs/Receipt-Schema-v1.md).
 *
 * Coverage:
 * - The vendored Ed25519 (Monocypher 4.0.2) reproduces the RFC 8032 section
 *   7.1 test vectors: TEST 1 key derivation, empty-message signature and
 *   verification, and the original PCH's key-id rule value for that key
 *   (sig_vectors.json in the original repository); TEST 2 key derivation.
 * - A complete run is closed end to end: manifest (P1) bound into a ratchet
 *   journal file, a few journal records, then a signed completed receipt;
 *   the published bundle verifies PASS under a trust policy.
 * - Negative, each required to be DETECTED with its failure class: tampered
 *   manifest (authenticity), swapped result artifact (evaluation), wrong
 *   tree identity in the manifest (authenticity), forged signature
 *   (authenticity), wrong-key signature (authenticity), revoked key
 *   (authorization), wrong role (authorization), unknown key
 *   (authorization), missing sidecar (completeness), missing receipt
 *   (completeness, or LEGACY under --legacy semantics), truncated bundle
 *   (structure), edited record count (authenticity: the signature binds it),
 *   journal edited after close (replay), salted journal without the salt
 *   (UNVERIFIED) and with it (PASS).
 * - Producer refusals: signing over a non-ratchet journal mode, and over a
 *   journal that does not carry the manifest binding record.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/anchor.h"
#include "pchie_c/common.h"
#include "pchie_c/receipt.h"
#include "pchie_c/run_manifest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#else
#include <direct.h>
#endif

static int g_pass = 0, g_fail = 0;
static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (ok) ++g_pass; else ++g_fail;
}

static const char *MODEL_PATH = "test_receipt_model.bin";
static const char *FIXTURE_PATH = "test_receipt_fixture.bin";
static const char *RESULT_PATH = "test_receipt_result.bin";
static const char *JOURNAL_PATH = "test_receipt_journal.chainfile";
static const char *BUNDLE = "test_receipt_bundle";

static bool write_file(const char *path, const char *content) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    size_t n = strlen(content);
    bool ok = fwrite(content, 1, n, f) == n;
    fclose(f);
    return ok;
}
static bool read_bytes(const char *path, uint8_t **out, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint8_t *buf = (uint8_t *)malloc(1 << 20);
    if (!buf) { fclose(f); return false; }
    size_t got = fread(buf, 1, 1 << 20, f);
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) { free(buf); return false; }
    *out = buf; *n = got;
    return true;
}
static bool write_bytes(const char *path, const uint8_t *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    fclose(f);
    return ok;
}
static void make_dir(const char *path) {
#ifndef _WIN32
    mkdir(path, 0755);
#else
    _mkdir(path);
#endif
}
static void bundle_path(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s/%s", BUNDLE, name);
}
static bool copy_to_bundle(const char *src, const char *name) {
    char dst[256];
    bundle_path(dst, sizeof dst, name);
    uint8_t *buf = NULL; size_t n = 0;
    if (!read_bytes(src, &buf, &n)) return false;
    bool ok = write_bytes(dst, buf, n);
    free(buf);
    return ok;
}
static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static void unhex(const char *hex, uint8_t *out, size_t nbytes) {
    for (size_t i = 0; i < nbytes; ++i) out[i] = (uint8_t)((hexval(hex[2 * i]) << 4) | hexval(hex[2 * i + 1]));
}

/* A complete BASE manifest in the shape of the P1 battery's, bound to the
 * journal whose genesis head is passed in. */
static bool build_manifest(pchie_manifest *m, const uint8_t model_hash[32], uint64_t model_size,
                           const uint8_t fixture_hash[32], const uint8_t genesis_head[32],
                           const char *run_id, const uint8_t nonce[16]) {
    const char *err = NULL;
    pchie_manifest_init(m);
    return pchie_manifest_fill_build_identity(m, &err) &&
           pchie_manifest_fill_platform(m, "cpu-test", 4, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_PROFILE, "PCRC-BUNDLE/1", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_RUN_ID, run_id, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_BRANCH_ID, "main", &err) &&
           pchie_manifest_set_u64(m, PCHIE_MF_EPOCH, 0, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_PRODUCER_ID, "test_receipt", &err) &&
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
           pchie_manifest_set_str(m, PCHIE_MF_RNG_SCHEDULE, "agent stream consumed by the sampler; environment stream declared, not consumed", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_SAMPLING_ALGORITHM, "greedy", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_NOISE_TYPE, "NONE", &err) &&
           pchie_manifest_set_bytes(m, PCHIE_MF_CONFIG_CANONICAL, "alpha=1\nbeta=two\n", 16, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_CHAIN_MODE, "journal: ratchet v2 (test chain)", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_SIGNER_ROLE, "producer", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_TRUST_POLICY_ID, "bench-test-policy", &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_JOURNAL_ID, "test-journal", &err) &&
           pchie_manifest_set_sha256(m, PCHIE_MF_JOURNAL_GENESIS_HEAD, genesis_head, &err) &&
           pchie_manifest_set_bytes(m, PCHIE_MF_INSTANCE_NONCE, nonce, 16, &err) &&
           pchie_manifest_set_u64(m, PCHIE_MF_START_UNIX_SECONDS, 1766500000ull, &err) &&
           pchie_manifest_set_str(m, PCHIE_MF_HOST_ID, "test-host", &err);
}

/* Build a journal file: ratchet chain over the model hash; the first record
 * is the manifest binding (kind 255, payload = manifest full digest), then a
 * few ordinary records. When bind is false the binding record is omitted. */
static bool build_journal(const char *path, const uint8_t model_hash[32], const char *run_id,
                          const uint8_t manifest_digest[32], bool bind, const uint8_t *salt, size_t salt_len,
                          uint8_t genesis_head_out[32]) {
    const char *err = NULL;
    pchie_ratchet_genesis gen;
    pchie_ratchet_genesis_init(&gen);
    memcpy(gen.weights_sha256, model_hash, 32);
    gen.weights_len = 32;
    gen.run_id = run_id;
    gen.harness_version = PCHIE_HARNESS_VERSION_STR;
    if (salt_len) {
        if (!pchie_ratchet_genesis_with_secret_salt(&gen, salt, salt_len)) return false;
    }
    pchie_hash_chain chain;
    if (!pchie_chain_init_ratchet(&chain, &gen, &err)) return false;
    pchie_chain_head(&chain, genesis_head_out);
    pchie_ratchet_file_writer w;
    if (!pchie_ratchet_file_writer_open(&w, path, &chain, &err)) { pchie_chain_destroy(&chain); return false; }
    bool ok = true;
    if (bind) {
        pchie_chain_record rec = {PCHIE_REC_CUSTOM, manifest_digest, 32};
        ok = pchie_ratchet_file_writer_append(&w, &rec, &err);
    }
    for (int i = 0; ok && i < 3; ++i) {
        uint8_t payload[4] = {(uint8_t)i, 0xAA, 0xBB, 0xCC};
        pchie_chain_record rec = {PCHIE_REC_MODEL, payload, 4};
        ok = pchie_ratchet_file_writer_append(&w, &rec, &err);
    }
    pchie_ratchet_file_writer_close(&w);
    pchie_chain_destroy(&chain);
    return ok;
}

static char g_policy_text[4096];
static void make_policy(const pchie_ed_key *good, const char *good_status, const pchie_ed_key *extra, const char *extra_role) {
    char pub1[65], pub2[65];
    pchie_hex(good->pub, 32, pub1);
    int n = snprintf(g_policy_text, sizeof g_policy_text,
                     "pchie-trust/1\npolicy-id: bench-test-policy\nkey: id=%s role=producer pub=%s status=%s\nrequire: profile=PCRC-BUNDLE/1 role=producer\n",
                     good->key_id, pub1, good_status);
    if (extra) {
        pchie_hex(extra->pub, 32, pub2);
        snprintf(g_policy_text + n, sizeof g_policy_text - (size_t)n,
                 "key: id=%s role=%s pub=%s status=active\n", extra->key_id, extra_role, pub2);
    }
}

/* Publish a bundle from parts; returns via the library verifier. */
static bool publish_and_verify(const pchie_manifest *m, const pchie_receipt *r, const uint8_t sig[64],
                               const char *journal_src, const pchie_trust_policy *pol, bool legacy,
                               pchie_verify_result *res) {
    const char *err = NULL;
    make_dir(BUNDLE);
    char p[256];
    if (!pchie_manifest_write_file(m, (bundle_path(p, sizeof p, "manifest.pcmf"), p), &err)) return false;
    if (!copy_to_bundle(journal_src, "journal.chainfile")) return false;
    if (!copy_to_bundle(RESULT_PATH, "result.bin")) return false;
    pchie_bytebuf ser; pchie_bytes_init(&ser);
    if (!pchie_receipt_serialize(r, &ser, &err)) { pchie_bytes_free(&ser); return false; }
    bundle_path(p, sizeof p, "receipt.pcrc");
    bool ok = write_bytes(p, ser.p, ser.n);
    pchie_bytes_free(&ser);
    if (!ok) return false;
    bundle_path(p, sizeof p, "receipt.sig");
    if (!write_bytes(p, sig, 64)) return false;
    return pchie_verify_bundle(BUNDLE, pol, "PCRC-BUNDLE/1", NULL, 0, false, legacy, res, &err);
}

int main(void) {
    const char *err = NULL;
    /* ---------- RFC 8032 vectors through the vendored Monocypher ---------- */
    {
        uint8_t seed[32], want_pub[32], sig[64], want_sig[64];
        unhex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", seed, 32);
        unhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", want_pub, 32);
        unhex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b", want_sig, 64);
        pchie_ed_key k;
        check(pchie_ed_key_from_seed(&k, seed), "rfc8032: TEST 1 key derived from seed");
        check(memcmp(k.pub, want_pub, 32) == 0, "rfc8032: TEST 1 public key matches the RFC");
        check(strcmp(k.key_id, "21fe31dfa154a261") == 0, "rfc8032: key id reproduces the original PCH's value for TEST 1");
        check(pchie_ed_sign(&k, (const uint8_t *)"", 0, sig) && memcmp(sig, want_sig, 64) == 0,
              "rfc8032: TEST 1 empty-message signature matches the RFC");
        check(pchie_ed_verify(want_pub, (const uint8_t *)"", 0, want_sig), "rfc8032: TEST 1 signature verifies");
        want_sig[0] ^= 1;
        check(!pchie_ed_verify(want_pub, (const uint8_t *)"", 0, want_sig), "rfc8032: flipped signature byte rejected");
        pchie_ed_key_free(&k);
        uint8_t seed2[32], want_pub2[32];
        unhex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", seed2, 32);
        unhex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", want_pub2, 32);
        check(pchie_ed_key_from_seed(&k, seed2) && memcmp(k.pub, want_pub2, 32) == 0,
              "rfc8032: TEST 2 public key matches the RFC");
        pchie_ed_key_free(&k);
    }
    /* ---------- key files ---------- */
    pchie_ed_key key, key2;
    {
        uint8_t seed[32];
        for (int i = 0; i < 32; ++i) seed[i] = (uint8_t)(0x10 + i);
        check(pchie_ed_key_from_seed(&key, seed), "keys: bench producer key derived");
        for (int i = 0; i < 32; ++i) seed[i] = (uint8_t)(0x40 + i);
        check(pchie_ed_key_from_seed(&key2, seed), "keys: second key derived");
        check(pchie_ed_key_write("test_receipt_key.key", &key, "producer", &err), "keys: secret key file written");
        pchie_ed_key back;
        char role[64] = "";
        check(pchie_ed_key_read("test_receipt_key.key", &back, role, sizeof role, &err) &&
                  memcmp(back.pub, key.pub, 32) == 0 && strcmp(role, "producer") == 0,
              "keys: secret key file round-trips with its role");
        pchie_ed_key_free(&back);
        check(!pchie_ed_key_write("test_receipt_key.key", &key, "producer", &err),
              "keys: key write refuses to overwrite an existing file");
        remove("test_receipt_key.key");
    }
    /* ---------- a complete run, closed and verified ---------- */
    check(write_file(MODEL_PATH, "model-a weights, deterministic test content\n"), "setup: model artifact written");
    check(write_file(FIXTURE_PATH, "fixture-b content, different from the model\n"), "setup: fixture artifact written");
    check(write_file(RESULT_PATH, "result: the run's output artifact\n"), "setup: result artifact written");
    uint8_t model_hash[32], fixture_hash[32], result_digest[32];
    uint64_t model_size = 0, result_size = 0;
    check(pchie_manifest_hash_file(MODEL_PATH, model_hash, &model_size, &err), "setup: model hashed");
    check(pchie_manifest_hash_file(FIXTURE_PATH, fixture_hash, NULL, &err), "setup: fixture hashed");
    check(pchie_manifest_hash_file(RESULT_PATH, result_digest, &result_size, &err), "setup: result hashed");

    static const uint8_t nonce[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    /* The manifest needs the genesis head before it exists; use a scratch
     * journal build to learn it, exactly as a harness would at run start. */
    uint8_t zero_digest[32] = {0};
    uint8_t genesis_head[32];
    check(build_journal(JOURNAL_PATH, model_hash, "run-receipt-test-1", zero_digest, false, NULL, 0, genesis_head),
          "setup: genesis head learned from a scratch journal");
    pchie_manifest m;
    check(build_manifest(&m, model_hash, model_size, fixture_hash, genesis_head, "run-receipt-test-1", nonce),
          "positive: complete manifest built");
    check(pchie_manifest_check_complete(&m, &err), "positive: manifest complete under the P1 bar");
    uint8_t full[32];
    check(pchie_manifest_digest_full(&m, full, &err), "positive: manifest full digest computed");
    check(build_journal(JOURNAL_PATH, model_hash, "run-receipt-test-1", full, true, NULL, 0, genesis_head),
          "positive: journal written with the manifest binding record");

    pchie_receipt r;
    uint8_t sig[64];
    check(pchie_receipt_close_and_sign(&r, sig, &m, JOURNAL_PATH, NULL, 0, false, result_digest, "result.bin",
                                       PCHIE_RC_STATUS_CLEAN, &key, "producer", "bench-test-policy", 1766500100ull, &err),
          "positive: completed receipt signed at close");
    check(pchie_receipt_check_complete(&r, &err), "positive: receipt complete under the PCRC/1 bar");
    {
        uint64_t cnt = 0;
        check(pchie_receipt_get_u64(&r, PCHIE_RC_RECORD_COUNT, &cnt) && cnt == 4,
              "positive: record count is the journal's (1 binding + 3 records)");
    }
    pchie_trust_policy pol;
    make_policy(&key, "active", NULL, NULL);
    check(pchie_trust_policy_parse(g_policy_text, &pol, &err), "positive: trust policy parses");
    pchie_verify_result res;
    check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 0 &&
              strcmp(res.verdict, "PASS") == 0 && res.structure == PCHIE_VC_PASS && res.completeness == PCHIE_VC_PASS &&
              res.authorization == PCHIE_VC_PASS && res.authenticity == PCHIE_VC_PASS && res.inner_chain == PCHIE_VC_PASS &&
              res.replay == PCHIE_VC_PASS && res.evaluation == PCHIE_VC_PASS,
          "positive: published bundle verifies PASS on all seven checks");
    pchie_trust_policy_free(&pol);

    /* ---------- negatives, each DETECTED with its class ---------- */
    /* Tampered manifest: flip the host id after signing (digests no longer match). */
    {
        pchie_manifest tm;
        check(build_manifest(&tm, model_hash, model_size, fixture_hash, genesis_head, "run-receipt-test-1", nonce),
              "negative setup: tamper base manifest built");
        for (size_t i = 0; i < tm.n; ++i)
            if (tm.fields[i].tag == PCHIE_MF_HOST_ID) tm.fields[i].data[0] ^= 1;
        make_policy(&key, "active", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&tm, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 2 &&
                  res.authenticity == PCHIE_VC_FAIL,
              "negative: tampered manifest detected (authenticity, exit 2)");
        pchie_trust_policy_free(&pol);
        pchie_manifest_free(&tm);
    }
    /* Wrong tree identity: manifest rebuilt over a different code identity is a
     * different manifest; its digest mismatch is the same authenticity class,
     * exercised here through a foreign model hash (artifact swap). */
    {
        uint8_t foreign[32];
        memcpy(foreign, model_hash, 32); foreign[0] ^= 0xFF;
        pchie_manifest wm;
        check(build_manifest(&wm, foreign, model_size, fixture_hash, genesis_head, "run-receipt-test-1", nonce),
              "negative setup: foreign-identity manifest built");
        make_policy(&key, "active", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&wm, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 2 &&
                  res.authenticity == PCHIE_VC_FAIL,
              "negative: wrong artifact identity detected (authenticity, exit 2)");
        pchie_trust_policy_free(&pol);
        pchie_manifest_free(&wm);
    }
    /* Swapped result artifact: bundle's result.bin is not what was signed. */
    {
        make_policy(&key, "active", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 0,
              "negative setup: control bundle passes before the swap");
        check(write_file(RESULT_PATH, "result: a different output entirely\n"), "negative setup: result artifact replaced");
        char p[256]; bundle_path(p, sizeof p, "result.bin");
        check(copy_to_bundle(RESULT_PATH, "result.bin"), "negative setup: swapped result published");
        const char *verr = NULL;
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &res, &verr) &&
                  res.exit_code == 2 && res.evaluation == PCHIE_VC_FAIL,
              "negative: swapped result artifact detected (evaluation, exit 2)");
        check(write_file(RESULT_PATH, "result: the run's output artifact\n"), "setup: result artifact restored");
        check(pchie_manifest_hash_file(RESULT_PATH, result_digest, &result_size, &err), "setup: result digest restored");
        pchie_trust_policy_free(&pol);
    }
    /* Forged signature: one flipped byte in the sidecar. */
    {
        make_policy(&key, "active", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        uint8_t bad_sig[64];
        memcpy(bad_sig, sig, 64); bad_sig[10] ^= 1;
        check(publish_and_verify(&m, &r, bad_sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 2 &&
                  res.authenticity == PCHIE_VC_FAIL,
              "negative: forged signature detected (authenticity, exit 2)");
        /* Wrong-key signature: key2 signs the same payload; policy trusts key only. */
        pchie_bytebuf payload; pchie_bytes_init(&payload);
        uint8_t sig2[64];
        check(pchie_receipt_signing_payload(&r, &payload, &err) && pchie_ed_sign(&key2, payload.p, payload.n, sig2),
              "negative setup: wrong-key signature produced");
        pchie_bytes_free(&payload);
        check(publish_and_verify(&m, &r, sig2, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 2 &&
                  res.authenticity == PCHIE_VC_FAIL,
              "negative: wrong-key signature detected (authenticity, exit 2)");
        pchie_trust_policy_free(&pol);
    }
    /* Revoked key, wrong role, unknown key: authorization class. */
    {
        make_policy(&key, "revoked", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 3 &&
                  res.authorization == PCHIE_VC_FAIL,
              "negative: revoked key detected (authorization, exit 3)");
        pchie_trust_policy_free(&pol);
        /* require a different role for the profile */
        {
            char pub1[65]; pchie_hex(key.pub, 32, pub1);
            snprintf(g_policy_text, sizeof g_policy_text,
                     "pchie-trust/1\npolicy-id: bench-test-policy\nkey: id=%s role=producer pub=%s status=active\nrequire: profile=PCRC-BUNDLE/1 role=promotion\n",
                     key.key_id, pub1);
        }
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 3 &&
                  res.authorization == PCHIE_VC_FAIL,
              "negative: wrong role for the profile detected (authorization, exit 3)");
        pchie_trust_policy_free(&pol);
        make_policy(&key2, "active", NULL, NULL); /* policy knows only key2 */
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 3 &&
                  res.authorization == PCHIE_VC_FAIL,
              "negative: unknown signing key detected (authorization, exit 3)");
        pchie_trust_policy_free(&pol);
    }
    /* Missing sidecar, missing receipt, truncated bundle: completeness/structure. */
    {
        make_policy(&key, "active", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 0,
              "negative setup: control bundle passes");
        char p[256];
        bundle_path(p, sizeof p, "receipt.sig");
        remove(p);
        const char *verr = NULL;
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &res, &verr) &&
                  res.exit_code == 4 && res.completeness == PCHIE_VC_FAIL,
              "negative: missing sidecar detected (completeness, exit 4)");
        bundle_path(p, sizeof p, "receipt.pcrc");
        remove(p);
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &res, &verr) &&
                  res.exit_code == 4 && res.completeness == PCHIE_VC_FAIL,
              "negative: missing receipt detected (completeness, exit 4)");
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", NULL, 0, false, true, &res, &verr) &&
                  res.exit_code == 0 && strcmp(res.verdict, "LEGACY") == 0 && res.authenticity == PCHIE_VC_UNVERIFIED,
              "negative: receipt-less bundle under --legacy is LEGACY with authenticity UNVERIFIED");
        /* truncated receipt file */
        check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 0,
              "negative setup: bundle republished");
        bundle_path(p, sizeof p, "receipt.pcrc");
        uint8_t *raw = NULL; size_t rn = 0;
        check(read_bytes(p, &raw, &rn) && rn > 16 && write_bytes(p, raw, rn - 7), "negative setup: receipt truncated");
        free(raw);
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &res, &verr) &&
                  res.exit_code == 2 && res.structure == PCHIE_VC_FAIL,
              "negative: truncated receipt detected (structure, exit 2)");
        pchie_trust_policy_free(&pol);
    }
    /* Journal edited after close: replay class. */
    {
        make_policy(&key, "active", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        char jp[256];
        bundle_path(jp, sizeof jp, "journal.chainfile");
        check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 0,
              "negative setup: control bundle passes");
        uint8_t *raw = NULL; size_t rn = 0;
        check(read_bytes(jp, &raw, &rn), "negative setup: journal read");
        if (raw) raw[rn] = 0;
        /* flip one payload hex character in the binding record (step 1) */
        char *hit = raw ? strstr((char *)raw, "payload=") : NULL;
        check(hit != NULL, "negative setup: journal payload located");
        if (hit) { hit[8] = (hit[8] == '0') ? '1' : '0'; }
        check(write_bytes(jp, raw, rn), "negative setup: journal edited");
        free(raw);
        const char *verr = NULL;
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &res, &verr) &&
                  res.exit_code == 2 && res.inner_chain == PCHIE_VC_FAIL,
              "negative: binding record edited after close detected (inner-chain coverage, exit 2)");
        /* republish, then flip a payload character in a later record: replay class */
        check(publish_and_verify(&m, &r, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 0,
              "negative setup: bundle republished for the replay edit");
        raw = NULL; rn = 0;
        check(read_bytes(jp, &raw, &rn), "negative setup: journal re-read");
        if (raw) raw[rn] = 0;
        char *first = raw ? strstr((char *)raw, "payload=") : NULL;
        char *second = first ? strstr(first + 8, "payload=") : NULL;
        check(second != NULL, "negative setup: second journal payload located");
        if (second) { second[8] = (second[8] == '0') ? '1' : '0'; }
        check(write_bytes(jp, raw, rn), "negative setup: journal edited again");
        free(raw);
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &res, &verr) &&
                  res.exit_code == 2 && res.replay == PCHIE_VC_FAIL && res.first_failed_record == 2,
              "negative: journal edited after close detected (replay, exit 2, first failed record named)");
        pchie_trust_policy_free(&pol);
    }
    /* Edited record count in the receipt: the signature binds it. */
    {
        pchie_receipt edited;
        pchie_receipt_init(&edited);
        for (size_t i = 0; i < r.n; ++i) {
            const pchie_receipt_field *f = &r.fields[i];
            if (f->tag == PCHIE_RC_RECORD_COUNT) pchie_receipt_set_u64(&edited, f->tag, 99, &err);
            else if (f->type == PCHIE_RT_STR) pchie_receipt_set_bytes(&edited, f->tag, f->data, f->len, &err);
            else if (f->type == PCHIE_RT_U64) { uint64_t v; pchie_receipt_get_u64(&r, f->tag, &v); pchie_receipt_set_u64(&edited, f->tag, v, &err); }
            else if (f->type == PCHIE_RT_U32) { uint32_t v; pchie_receipt_get_u32(&r, f->tag, &v); pchie_receipt_set_u32(&edited, f->tag, v, &err); }
            else if (f->type == PCHIE_RT_SHA256) { uint8_t d[32]; pchie_receipt_get_sha256(&r, f->tag, d); pchie_receipt_set_sha256(&edited, f->tag, d, &err); }
        }
        make_policy(&key, "active", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&m, &edited, sig, JOURNAL_PATH, &pol, false, &res) && res.exit_code == 2 &&
                  res.authenticity == PCHIE_VC_FAIL,
              "negative: record count edited after signing detected (authenticity, exit 2)");
        pchie_trust_policy_free(&pol);
        pchie_receipt_free(&edited);
    }
    /* Salted journal: UNVERIFIED without the salt, PASS with it. */
    {
        static const uint8_t salt[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        uint8_t gh2[32];
        check(build_journal("test_receipt_journal_salted.chainfile", model_hash, "run-receipt-test-1", zero_digest, false, salt, 16, gh2),
              "salted setup: genesis head learned");
        pchie_manifest sm;
        check(build_manifest(&sm, model_hash, model_size, fixture_hash, gh2, "run-receipt-test-1", nonce),
              "salted setup: manifest built");
        uint8_t sfull[32];
        pchie_manifest_digest_full(&sm, sfull, &err);
        check(build_journal("test_receipt_journal_salted.chainfile", model_hash, "run-receipt-test-1", sfull, true, salt, 16, gh2),
              "salted setup: journal written");
        pchie_receipt sr;
        uint8_t ssig[64];
        check(pchie_receipt_close_and_sign(&sr, ssig, &sm, "test_receipt_journal_salted.chainfile", salt, 16, true,
                                           result_digest, "result.bin", PCHIE_RC_STATUS_CLEAN, &key, "producer",
                                           "bench-test-policy", 1766500100ull, &err),
              "salted: receipt signed with the salt held by the producer");
        make_policy(&key, "active", NULL, NULL);
        pchie_trust_policy_parse(g_policy_text, &pol, &err);
        check(publish_and_verify(&sm, &sr, ssig, "test_receipt_journal_salted.chainfile", &pol, false, &res),
              "salted setup: bundle published (the publish step's own verdict is superseded by the two checks below)");
        const char *verr = NULL;
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &res, &verr) &&
                  strcmp(res.verdict, "UNVERIFIED") == 0 && res.replay == PCHIE_VC_UNVERIFIED,
              "salted: without the salt the verdict is UNVERIFIED, never PASS");
        check(pchie_verify_bundle(BUNDLE, &pol, "PCRC-BUNDLE/1", salt, 16, true, false, &res, &verr) &&
                  res.exit_code == 0 && strcmp(res.verdict, "PASS") == 0,
              "salted: with the salt the bundle verifies PASS");
        pchie_trust_policy_free(&pol);
        pchie_receipt_free(&sr);
        pchie_manifest_free(&sm);
        remove("test_receipt_journal_salted.chainfile");
    }
    /* Producer refusals. */
    {
        pchie_receipt jr;
        uint8_t jsig[64];
        /* journal without the binding record */
        uint8_t gh3[32];
        build_journal("test_receipt_journal_unbound.chainfile", model_hash, "run-receipt-test-1", zero_digest, false, NULL, 0, gh3);
        pchie_manifest um;
        build_manifest(&um, model_hash, model_size, fixture_hash, gh3, "run-receipt-test-1", nonce);
        check(!pchie_receipt_close_and_sign(&jr, jsig, &um, "test_receipt_journal_unbound.chainfile", NULL, 0, false,
                                            result_digest, "result.bin", PCHIE_RC_STATUS_CLEAN, &key, "producer",
                                            "bench-test-policy", 1766500100ull, &err),
              "producer: refuses a journal with no manifest binding record");
        pchie_receipt_free(&jr);
        pchie_manifest_free(&um);
        remove("test_receipt_journal_unbound.chainfile");
        /* non-ratchet chain mode */
        pchie_manifest fm;
        build_manifest(&fm, model_hash, model_size, fixture_hash, genesis_head, "run-receipt-test-1", nonce);
        for (size_t i = 0; i < fm.n; ++i)
            if (fm.fields[i].tag == PCHIE_MF_CHAIN_MODE) {
                free(fm.fields[i].data);
                const char *rep = "journal: none (FNV diagnostic, non-evidence)";
                fm.fields[i].len = strlen(rep);
                fm.fields[i].data = (uint8_t *)malloc(fm.fields[i].len);
                memcpy(fm.fields[i].data, rep, fm.fields[i].len);
            }
        check(!pchie_receipt_close_and_sign(&jr, jsig, &fm, JOURNAL_PATH, NULL, 0, false,
                                            result_digest, "result.bin", PCHIE_RC_STATUS_CLEAN, &key, "producer",
                                            "bench-test-policy", 1766500100ull, &err),
              "producer: refuses to sign over a non-evidence journal mode");
        pchie_receipt_free(&jr);
        pchie_manifest_free(&fm);
    }
    /* Receipt parser negatives. */
    {
        pchie_bytebuf ser; pchie_bytes_init(&ser);
        check(pchie_receipt_serialize(&r, &ser, &err), "parser setup: receipt serialized");
        pchie_receipt pr;
        check(pchie_receipt_parse(ser.p, ser.n, &pr, &err), "parser: canonical receipt round-trips");
        pchie_receipt_free(&pr);
        uint8_t save = ser.p[0];
        ser.p[0] ^= 0xFF;
        check(!pchie_receipt_parse(ser.p, ser.n, &pr, &err), "parser: corrupted magic detected");
        ser.p[0] = save;
        save = ser.p[13]; /* low byte of the first field's length */
        ser.p[13] ^= 0xFF;
        check(!pchie_receipt_parse(ser.p, ser.n, &pr, &err), "parser: corrupted field length detected");
        ser.p[13] = save;
        pchie_bytes_put_u8(&ser, 0x00);
        check(!pchie_receipt_parse(ser.p, ser.n, &pr, &err), "parser: trailing byte detected");
        pchie_bytes_free(&ser);
    }

    pchie_receipt_free(&r);
    pchie_manifest_free(&m);
    pchie_ed_key_free(&key);
    pchie_ed_key_free(&key2);
    remove(MODEL_PATH);
    remove(FIXTURE_PATH);
    remove(RESULT_PATH);
    remove(JOURNAL_PATH);
    {
        char p[256];
        bundle_path(p, sizeof p, "manifest.pcmf"); remove(p);
        bundle_path(p, sizeof p, "journal.chainfile"); remove(p);
        bundle_path(p, sizeof p, "result.bin"); remove(p);
        bundle_path(p, sizeof p, "receipt.pcrc"); remove(p);
        bundle_path(p, sizeof p, "receipt.sig"); remove(p);
#ifndef _WIN32
        rmdir(BUNDLE);
#else
        _rmdir(BUNDLE);
#endif
    }
    printf("RECEIPT: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
