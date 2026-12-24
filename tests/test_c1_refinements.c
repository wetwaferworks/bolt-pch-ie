/* Bolt PCHIE (C port) - C1-R certification refinements battery (Gizmo's C1 review).
 *
 * One section per refinement:
 *   R01 complete source provenance: PCSC/1 capture digests, certified-profile
 *       completeness, close-time re-verification (capture, rebuild, executable), and
 *       the verifier's both-directions capture checks.
 *   R02 transactional incumbent promotion: two candidates from one parent resolve to
 *       exactly one KEEP, sequentially, under a held claim, and in a two-thread race
 *       whose publish step sleeps inside the transaction window.
 *   R03 historical trust vs current authorization: a receipt verifies historically
 *       under its archived policy while present-day authorization under a current
 *       policy that revoked its key is refused; the trust-policy digest is mandatory
 *       for the certified profile and optional on the legacy path.
 *   R05 exact receipt binding at the anchor: v3 records commit the leaf to the
 *       receipt digest and the detached signature digest in addition to the journal
 *       head; receipts sharing a head but differing anywhere give distinct leaves;
 *       the inclusion proof for a v3 leaf verifies against the STH root.
 *   R06 publication crash recovery: planted states at every persistence boundary,
 *       adoption of a complete unreferenced generation, refusal to displace a
 *       verified incumbent, corrupted and missing CURRENT, an incomplete generation
 *       that can never become incumbent, and simultaneous same-id publication.
 * (R04's boundary battery lives in test_anchor_recovery.c cases 9 to 16, beside the
 * recovery code it exercises.)
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include "pchie_c/common.h"
#include "pchie_c/promotion.h"
#include "pchie_c/receipt.h"
#include "pchie_c/run_close.h"
#include "pchie_c/run_manifest.h"
#include "pchie_c/source_capture.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#include <direct.h>
#endif

static int g_pass = 0, g_fail = 0;
static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (ok) ++g_pass; else ++g_fail;
}
static bool write_file(const char *path, const char *content) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const size_t n = strlen(content);
    const bool ok = fwrite(content, 1, n, f) == n;
    fclose(f);
    return ok;
}
static bool read_bytes(const char *path, uint8_t **out, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint8_t *buf = (uint8_t *)malloc(1 << 22);
    if (!buf) { fclose(f); return false; }
    const size_t got = fread(buf, 1, 1 << 22, f);
    const bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) { free(buf); return false; }
    *out = buf;
    *n = got;
    return true;
}
static bool write_bytes(const char *path, const uint8_t *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const bool ok = fwrite(data, 1, n, f) == n;
    fclose(f);
    return ok;
}
static bool copy_file(const char *src, const char *dst) {
    uint8_t *buf = NULL;
    size_t n = 0;
    if (!read_bytes(src, &buf, &n)) return false;
    const bool ok = write_bytes(dst, buf, n);
    free(buf);
    return ok;
}
static void make_dir(const char *path) {
#ifndef _WIN32
    mkdir(path, 0755);
#else
    _mkdir(path);
#endif
}
static void pathf(char *out, size_t cap, const char *dir, const char *rel) {
    /* Explicit bounded join: fixture paths never approach the cap, and this shape
     * stays clear of the format-truncation analysis at -Werror. */
    const size_t dl = strlen(dir), rl = strlen(rel);
    if (dl + 1 + rl + 1 > cap) {
        const size_t keep = cap - 1 < dl ? cap - 1 : dl;
        memcpy(out, dir, keep);
        out[keep] = 0;
        return;
    }
    memcpy(out, dir, dl);
    out[dl] = '/';
    memcpy(out + dl + 1, rel, rl + 1);
}
static void fresh_base(char *base, size_t cap, const char *tag) {
    snprintf(base, cap, "/tmp/pchie-c1r-%s-XXXXXX", tag);
    if (!mkdtemp(base)) { printf("mkdtemp failed\n"); exit(2); }
}
static void hex32(const uint8_t d[32], char out[65]) { pchie_hex(d, 32, out); }

/* Manifest builder in the C1 shape, parameterized for the refinements: profile,
 * learning parent/candidate, and the C1-R01 provenance fields. */
static bool build_manifest_r(pchie_manifest *m, const uint8_t model_hash[32], const uint8_t genesis_head[32],
                             const char *run_id, const char *profile, const uint8_t *parent,
                             const uint8_t *candidate, const uint8_t *cap_digest, const uint8_t *exe_digest) {
    const char *err = NULL;
    static const uint8_t fixture_hash[32] = {0xF1};
    static const uint8_t nonce[16] = {16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};
    static const char build_config[] = "compiler=clang (test fixture)\nflags=-O2 -std=c11\ntarget=bench\n";
    pchie_manifest_init(m);
    bool ok = pchie_manifest_fill_build_identity(m, &err) &&
              pchie_manifest_fill_platform(m, "cpu-test", 4, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_PROFILE, profile, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_RUN_ID, run_id, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_BRANCH_ID, "main", &err) &&
              pchie_manifest_set_u64(m, PCHIE_MF_EPOCH, 0, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_PRODUCER_ID, "test_c1_refinements", &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_MODEL_ID, "model-a.bin", &err) &&
              pchie_manifest_set_sha256(m, PCHIE_MF_MODEL_SHA256, model_hash, &err) &&
              pchie_manifest_set_u64(m, PCHIE_MF_MODEL_BYTES, 64, &err) &&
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
              pchie_manifest_set_str(m, PCHIE_MF_TRUST_POLICY_ID, "c1r-test-policy", &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_JOURNAL_ID, "c1r-test-journal", &err) &&
              pchie_manifest_set_sha256(m, PCHIE_MF_JOURNAL_GENESIS_HEAD, genesis_head, &err) &&
              pchie_manifest_set_bytes(m, PCHIE_MF_INSTANCE_NONCE, nonce, 16, &err) &&
              pchie_manifest_set_u64(m, PCHIE_MF_START_UNIX_SECONDS, 1766500000ull, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_HOST_ID, "test-host", &err);
    if (ok) { /* CODE_DIRTY: the fixture runs are clean in the C1 git sense */
        int found = 0;
        for (size_t i = 0; i < m->n; ++i)
            if (m->fields[i].tag == PCHIE_MF_CODE_DIRTY && m->fields[i].len == 1) {
                m->fields[i].data[0] = 0;
                found = 1;
            }
        ok = found != 0;
    }
    if (ok && strcmp(profile, PCHIE_RECEIPT_PROFILE_CERTIFIED) == 0)
        ok = pchie_manifest_set_str(m, PCHIE_MF_SUITE_ID, "FREEDOOM-MAP01-SUBSTITUTE-V1", &err);
    if (ok && cap_digest)
        ok = pchie_manifest_set_sha256(m, PCHIE_MF_SOURCE_CAPTURE_SHA256, cap_digest, &err) &&
             pchie_manifest_set_u64(m, PCHIE_MF_SOURCE_CAPTURE_UNIX, 1766499900ull, &err) &&
             pchie_manifest_set_bytes(m, PCHIE_MF_BUILD_CONFIG, build_config, sizeof build_config - 1, &err);
    if (ok && exe_digest) ok = pchie_manifest_set_sha256(m, PCHIE_MF_EXECUTABLE_SHA256, exe_digest, &err);
    if (ok && parent) ok = pchie_manifest_set_sha256(m, PCHIE_MF_LEARN_PARENT_SHA256, parent, &err);
    if (ok && candidate) ok = pchie_manifest_set_sha256(m, PCHIE_MF_LEARN_CANDIDATE_SHA256, candidate, &err);
    return ok;
}

typedef struct {
    const pchie_ed_key *key;
    const char *status;
} pol_key;
static void make_policy_r(char *out, size_t cap, const pol_key *keys, size_t nkeys, const char *require_profile) {
    int n = snprintf(out, cap, "pchie-trust/1\npolicy-id: c1r-test-policy\n");
    for (size_t i = 0; i < nkeys; ++i) {
        char pub[65];
        pchie_hex(keys[i].key->pub, 32, pub);
        n += snprintf(out + n, cap - (size_t)n, "key: id=%s role=producer pub=%s status=%s\n",
                      keys[i].key->key_id, pub, keys[i].status);
    }
    snprintf(out + n, cap - (size_t)n, "require: profile=%s role=producer\n", require_profile);
}

typedef struct {
    const char *profile;
    const uint8_t *parent, *candidate;
    const pchie_trust_policy *pol; /* NULL closes on the legacy producer path */
    const pchie_source_provenance *prov;
    const uint8_t *cap_digest, *exe_digest;
    const char *capture_member; /* staged into the bundle as source-capture.bin */
} run_params;
typedef struct {
    char src[1200];
    uint8_t receipt_digest[32];
    uint8_t terminal_head[32];
    int closed;
} run_out;

static int run_session_r(const char *base, const char *run_id, const pchie_ed_key *key,
                         const run_params *prm, run_out *out) {
    const char *err = NULL;
    memset(out, 0, sizeof *out);
    char model_path[1200], result_path[1200], journal_path[1200], manifest_path[1200], p[1200];
    pathf(model_path, sizeof model_path, base, "model.bin");
    pathf(result_path, sizeof result_path, base, "result.bin");
    pathf(journal_path, sizeof journal_path, base, "run.chainfile");
    pathf(manifest_path, sizeof manifest_path, base, "manifest.pcmf");
    make_dir(base);
    if (!write_file(model_path, "c1r refinements model weights, fixed test content fedcba9876543210") ||
        !write_file(result_path, "c1r refinements result artifact"))
        return 0;
    uint8_t model_hash[32], result_digest[32];
    uint64_t sz = 0;
    if (!pchie_manifest_hash_file(model_path, model_hash, &sz, &err)) return 0;
    if (!pchie_manifest_hash_file(result_path, result_digest, &sz, &err)) return 0;
    pchie_ratchet_genesis gen;
    pchie_ratchet_genesis_init(&gen);
    memcpy(gen.weights_sha256, model_hash, 32);
    gen.weights_len = 32;
    gen.run_id = run_id;
    gen.harness_version = PCHIE_HARNESS_VERSION_STR;
    pchie_run_session s;
    if (!pchie_run_session_open(&s, journal_path, &gen, &err)) return 0;
    uint8_t ghead[32];
    pchie_run_session_genesis_head(&s, ghead);
    pchie_manifest m;
    if (!build_manifest_r(&m, model_hash, ghead, run_id, prm->profile, prm->parent, prm->candidate,
                          prm->cap_digest, prm->exe_digest)) {
        pchie_run_session_free(&s);
        return 0;
    }
    if (!pchie_run_session_bind(&s, &m, &err)) { pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    if (prm->prov && !pchie_run_session_set_source_provenance(&s, prm->prov, &err)) {
        pchie_manifest_free(&m);
        pchie_run_session_free(&s);
        return 0;
    }
    for (int i = 0; i < 2; ++i) {
        uint8_t payload[4] = {(uint8_t)i, 0xC1, 0x52, 0x01};
        pchie_chain_record rec = {PCHIE_REC_MODEL, payload, 4};
        if (!pchie_run_session_append(&s, &rec, &err)) { pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    }
    pchie_receipt r;
    uint8_t sig[64];
    if (!pchie_run_session_close(&s, NULL, 0, false, result_digest, "result.bin", PCHIE_RC_STATUS_CLEAN,
                                 key, "producer", prm->pol, 1766500100ull, &r, sig, &err)) {
        pchie_manifest_free(&m);
        pchie_run_session_free(&s);
        return 0;
    }
    out->closed = 1;
    if (!pchie_receipt_digest(&r, out->receipt_digest, &err)) { pchie_receipt_free(&r); pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    pchie_receipt_get_sha256(&r, PCHIE_RC_TERMINAL_JOURNAL_HEAD, out->terminal_head);
    snprintf(out->src, sizeof out->src, "%s/src", base);
    make_dir(out->src);
    int ok = pchie_manifest_write_file(&m, manifest_path, &err);
    pathf(p, sizeof p, out->src, "manifest.pcmf");
    ok = ok && copy_file(manifest_path, p);
    pathf(p, sizeof p, out->src, "journal.chainfile");
    ok = ok && copy_file(journal_path, p);
    pathf(p, sizeof p, out->src, "result.bin");
    ok = ok && copy_file(result_path, p);
    pchie_bytebuf ser;
    pchie_bytes_init(&ser);
    ok = ok && pchie_receipt_serialize(&r, &ser, &err);
    pathf(p, sizeof p, out->src, "receipt.pcrc");
    ok = ok && write_bytes(p, ser.p, ser.n);
    pchie_bytes_free(&ser);
    pathf(p, sizeof p, out->src, "receipt.sig");
    ok = ok && write_bytes(p, sig, 64);
    if (prm->capture_member) {
        pathf(p, sizeof p, out->src, "source-capture.bin");
        ok = ok && copy_file(prm->capture_member, p);
    }
    pchie_receipt_free(&r);
    pchie_manifest_free(&m);
    pchie_run_session_free(&s);
    return ok;
}

/* Publish callback with a call counter and an optional delay inside the
 * transaction window (R02 race). */
typedef struct {
    const char *root;
    const char *src;
    const char *generation;
    const pchie_trust_policy *pol;
    const char *profile;
    int calls;
    int delay_us;
} pub_ctx;
static bool publish_cb(void *vctx, const char **err) {
    pub_ctx *c = (pub_ctx *)vctx;
    ++c->calls;
    if (c->delay_us) usleep((useconds_t)c->delay_us);
    return pchie_bundle_publish_generation(c->root, c->src, c->generation, c->pol, c->profile,
                                           NULL, 0, false, NULL, err);
}
typedef struct {
    const pchie_promotion_request *req;
    const char *bundle;
    const pchie_trust_policy *pol;
    const char *reg;
    pub_ctx pub;
    pchie_promotion_verdict result;
} race_arg;
static void *race_main(void *v) {
    race_arg *a = (race_arg *)v;
    const char *err = NULL;
    pchie_promotion_commit_report rep;
    a->result = pchie_promotion_commit_tx(a->req, a->bundle, a->pol, "PCRC-BUNDLE/1", NULL, 0, false,
                                          a->reg, publish_cb, &a->pub, &rep, &err);
    return NULL;
}

int main(void) {
    const char *err = NULL;
    pchie_ed_key key_a, key_b;
    if (!pchie_ed_key_generate(&key_a, &err) || !pchie_ed_key_generate(&key_b, &err)) {
        printf("keygen failed\n");
        return 2;
    }
    char text[4096];
    pchie_trust_policy pol_keen_v1, pol_keen_v2, pol_keen_v2b, pol_bundle;
    {
        const pol_key k1[1] = {{&key_a, "active"}};
        make_policy_r(text, sizeof text, k1, 1, PCHIE_RECEIPT_PROFILE_CERTIFIED);
        if (!pchie_trust_policy_parse(text, &pol_keen_v1, &err)) { printf("policy parse failed: %s\n", err); return 2; }
        const pol_key k2[2] = {{&key_a, "revoked"}, {&key_b, "active"}};
        make_policy_r(text, sizeof text, k2, 2, PCHIE_RECEIPT_PROFILE_CERTIFIED);
        if (!pchie_trust_policy_parse(text, &pol_keen_v2, &err)) { printf("policy parse failed: %s\n", err); return 2; }
        const pol_key k3[2] = {{&key_a, "active"}, {&key_b, "active"}};
        make_policy_r(text, sizeof text, k3, 2, PCHIE_RECEIPT_PROFILE_CERTIFIED);
        if (!pchie_trust_policy_parse(text, &pol_keen_v2b, &err)) { printf("policy parse failed: %s\n", err); return 2; }
        make_policy_r(text, sizeof text, k1, 1, "PCRC-BUNDLE/1");
        if (!pchie_trust_policy_parse(text, &pol_bundle, &err)) { printf("policy parse failed: %s\n", err); return 2; }
    }

    /* ================= R01: complete source provenance ================= */
    char gen_prov[1200]; /* the published certified generation, reused by R03 and R05 */
    uint8_t prov_receipt_digest[32];
    {
        printf("R01 complete source provenance\n");
        char base[1200], tree[1200], p[1200];
        fresh_base(base, sizeof base, "prov");
        pathf(tree, sizeof tree, base, "tree");
        make_dir(tree);
        pathf(p, sizeof p, tree, "src");
        make_dir(p);
        pathf(p, sizeof p, tree, "notes");
        make_dir(p);
        char diff_path[1200], extra_path[1200], newc_path[1200], exe_path[1200], cap_path[1200];
        pathf(diff_path, sizeof diff_path, tree, "tracked.diff");
        pathf(extra_path, sizeof extra_path, tree, "src/extra.h");
        pathf(newc_path, sizeof newc_path, tree, "notes/newfile.c");
        pathf(exe_path, sizeof exe_path, base, "harness.bin");
        pathf(cap_path, sizeof cap_path, base, "capture.bin");
        write_file(diff_path, "diff --git a/src/core/example.c b/src/core/example.c\n+tracked change\n");
        write_file(extra_path, "/* untracked header, preserved by the capture */\n");
        write_file(newc_path, "int c1r_fixture(void) { return 1; }\n");
        write_file(exe_path, "c1r harness executable fixture, version 1 bytes");
        /* Deliberately unsorted input order: the archive canonicalizes it. */
        const pchie_source_file untracked[2] = {{"src/extra.h", extra_path}, {"notes/newfile.c", newc_path}};
        uint8_t cap_digest[32], rebuilt[32], exe_digest[32];
        uint64_t sz = 0;
        check(pchie_source_capture_write(cap_path, diff_path, untracked, 2, cap_digest, &err),
              "R01: the source capture archive is written before execution");
        check(pchie_source_capture_verify(cap_path, cap_digest, &err),
              "R01: the capture verifies against its own digest");
        static const uint8_t zero_digest[32] = {0};
        check(!pchie_source_capture_verify(cap_path, zero_digest, &err),
              "R01: the capture refuses a wrong digest");
        check(pchie_source_capture_rebuild_digest(diff_path, untracked, 2, rebuilt, &err) &&
                  memcmp(rebuilt, cap_digest, 32) == 0,
              "R01: a rebuild from the same inputs reproduces the capture digest");
        write_file(extra_path, "/* untracked header, EDITED after capture */\n");
        check(pchie_source_capture_rebuild_digest(diff_path, untracked, 2, rebuilt, &err) &&
                  memcmp(rebuilt, cap_digest, 32) != 0,
              "R01: editing an untracked file after capture changes the rebuild digest");
        write_file(extra_path, "/* untracked header, preserved by the capture */\n");
        check(pchie_manifest_hash_file(exe_path, exe_digest, &sz, &err), "R01: executable digest taken");
        /* Certified-profile completeness at the manifest layer. */
        uint8_t dummy_head[32];
        memset(dummy_head, 0x11, 32);
        uint8_t model_hash[32];
        memset(model_hash, 0x22, 32);
        pchie_manifest m;
        check(build_manifest_r(&m, model_hash, dummy_head, "c1r-completeness", PCHIE_RECEIPT_PROFILE_CERTIFIED,
                               NULL, NULL, NULL, NULL) &&
                  !pchie_manifest_check_complete(&m, &err),
              "R01: a certified manifest without provenance fields is incomplete (fails closed)");
        pchie_manifest_free(&m);
        check(build_manifest_r(&m, model_hash, dummy_head, "c1r-completeness", PCHIE_RECEIPT_PROFILE_CERTIFIED,
                               NULL, NULL, cap_digest, exe_digest) &&
                  pchie_manifest_check_complete(&m, &err),
              "R01: a certified manifest with provenance fields is complete");
        pchie_manifest_free(&m);
        /* The happy certified run: capture before execution, close re-verifies. */
        pchie_source_provenance prov = {cap_path, diff_path, untracked, 2, exe_path};
        run_params prm = {PCHIE_RECEIPT_PROFILE_CERTIFIED, NULL, NULL, &pol_keen_v1, &prov,
                          cap_digest, exe_digest, cap_path};
        char runbase[1200], pubroot[1200];
        pathf(runbase, sizeof runbase, base, "run1");
        pathf(pubroot, sizeof pubroot, base, "pub");
        run_out ro;
        check(run_session_r(runbase, "c1r-run-prov", &key_a, &prm, &ro) && ro.closed,
              "R01: the certified run with registered provenance closes");
        memcpy(prov_receipt_digest, ro.receipt_digest, 32);
        pchie_publish_report rep;
        check(pchie_bundle_publish_generation(pubroot, ro.src, "prov-1", &pol_keen_v1,
                                              PCHIE_RECEIPT_PROFILE_CERTIFIED, NULL, 0, false, &rep, &err) &&
                  strcmp(rep.verify.verdict, "PASS") == 0,
              "R01: the certified generation carrying source-capture.bin publishes with a PASS");
        snprintf(gen_prov, sizeof gen_prov, "%s", rep.generation_dir);
        pchie_verify_result vr;
        check(pchie_verify_bundle(gen_prov, &pol_keen_v1, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                  NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0,
              "R01: the published certified generation verifies PASS");
        /* Close-time refusals: each varies exactly one thing from the happy run. */
        char rb[1200];
        run_params bad = prm;
        write_file(newc_path, "int c1r_fixture(void) { return 2; } /* edited after capture */\n");
        pathf(rb, sizeof rb, base, "run-bad-rebuild");
        check(!run_session_r(rb, "c1r-run-bad1", &key_a, &bad, &ro),
              "R01: close refuses when a source input changed after capture (rebuild mismatch)");
        write_file(newc_path, "int c1r_fixture(void) { return 1; }\n");
        bad.prov = NULL;
        pathf(rb, sizeof rb, base, "run-bad-noprov");
        check(!run_session_r(rb, "c1r-run-bad2", &key_a, &bad, &ro),
              "R01: close refuses a capture-committed manifest with no provenance registration");
        bad = prm;
        write_file(exe_path, "c1r harness executable fixture, version 2 bytes");
        pathf(rb, sizeof rb, base, "run-bad-exe");
        check(!run_session_r(rb, "c1r-run-bad3", &key_a, &bad, &ro),
              "R01: close refuses when the executable changed after capture");
        write_file(exe_path, "c1r harness executable fixture, version 1 bytes");
        /* A different, internally valid archive substituted for the committed one. */
        char cap2_path[1200];
        pathf(cap2_path, sizeof cap2_path, base, "capture2.bin");
        write_file(diff_path, "diff --git a/src/core/example.c b/src/core/example.c\n+a different tracked change\n");
        uint8_t cap2_digest[32];
        check(pchie_source_capture_write(cap2_path, diff_path, untracked, 2, cap2_digest, &err) &&
                  memcmp(cap2_digest, cap_digest, 32) != 0,
              "R01: a second capture of a different tree has a different digest");
        write_file(diff_path, "diff --git a/src/core/example.c b/src/core/example.c\n+tracked change\n");
        pchie_source_provenance prov2 = prov;
        prov2.capture_path = cap2_path;
        bad = prm;
        bad.prov = &prov2;
        pathf(rb, sizeof rb, base, "run-bad-subst");
        check(!run_session_r(rb, "c1r-run-bad4", &key_a, &bad, &ro),
              "R01: close refuses a substituted capture archive (digest mismatch)");
        /* Verifier directions on the published generation. */
        char cp[1200];
        pathf(cp, sizeof cp, gen_prov, "source-capture.bin");
        uint8_t *cb = NULL;
        size_t cn = 0;
        check(read_bytes(cp, &cb, &cn) && cn > 16, "R01: published capture member readable");
        if (cb) { cb[16] ^= 1; write_bytes(cp, cb, cn); free(cb); }
        check(pchie_verify_bundle(gen_prov, &pol_keen_v1, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                  NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && vr.evaluation == PCHIE_VC_FAIL,
              "R01: a tampered source-capture.bin fails verification at evaluation");
        check(copy_file(cap_path, cp), "R01: capture member restored");
        char hidden[1200];
        pathf(hidden, sizeof hidden, gen_prov, "source-capture.bin.hidden");
        check(rename(cp, hidden) == 0, "R01: capture member moved aside");
        check(pchie_verify_bundle(gen_prov, &pol_keen_v1, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                  NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0,
              "R01: a certified bundle missing its committed capture fails verification");
        check(rename(hidden, cp) == 0, "R01: capture member restored again");
        /* Undeclared member in a bundle whose manifest commits to no capture. */
        char bbase[1200];
        pathf(bbase, sizeof bbase, base, "run-base");
        run_params bprm = {"PCRC-BUNDLE/1", NULL, NULL, &pol_bundle, NULL, NULL, NULL, NULL};
        run_out bro;
        check(run_session_r(bbase, "c1r-run-base", &key_a, &bprm, &bro) && bro.closed,
              "R01: a plain bundle-profile run closes");
        pathf(cp, sizeof cp, bro.src, "source-capture.bin");
        check(copy_file(cap_path, cp), "R01: undeclared capture planted in the plain bundle");
        check(pchie_verify_bundle(bro.src, &pol_bundle, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && strstr(vr.detail, "does not commit") != NULL,
              "R01: a capture the manifest does not commit to fails verification");
    }

    /* ================= R03: historical trust vs current authorization ================= */
    {
        printf("R03 historical trust vs current authorization\n");
        pchie_verify_result vr;
        check(pchie_verify_bundle2(gen_prov, &pol_keen_v1, &pol_keen_v1, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                   NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0 && vr.historical_authorization == PCHIE_VC_PASS &&
                  vr.current_authorization == PCHIE_VC_PASS,
              "R03: same policy as archived and current: both authorizations PASS");
        check(pchie_verify_bundle2(gen_prov, &pol_keen_v1, NULL, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                   NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0 && vr.current_authorization == PCHIE_VC_NA,
              "R03: no current policy supplied: current authorization is NOT_APPLICABLE, verdict stands");
        check(pchie_verify_bundle2(gen_prov, &pol_keen_v1, &pol_keen_v2, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                   NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && vr.exit_code == 3 &&
                  vr.historical_authorization == PCHIE_VC_PASS && vr.current_authorization == PCHIE_VC_FAIL &&
                  strcmp(vr.first_failed, "current_authorization") == 0 &&
                  strstr(vr.detail, "present-day") != NULL,
              "R03: a key revoked under the current policy fails present-day authorization while its historical verification stands");
        check(pchie_verify_bundle2(gen_prov, &pol_keen_v1, &pol_keen_v2b, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                   NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0 && vr.current_authorization == PCHIE_VC_PASS,
              "R03: a rotated current policy that retains the key authorizes it (not a digest-equality test)");
        check(pchie_verify_bundle(gen_prov, &pol_keen_v1, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                  NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0,
              "R03: the legacy single-policy API is unchanged");
        /* The certified mandate: a certified run signed on the legacy producer path
         * (no trust-policy digest bound) cannot verify, however valid its signature.
         * The run itself is fully provenance-complete; only the signing path is legacy. */
        char base[1200], rb[1200], p[1200];
        fresh_base(base, sizeof base, "mandate");
        pathf(p, sizeof p, base, "tree");
        make_dir(p);
        char diff_path[1200], untr_path[1200], exe_path[1200], cap_path[1200];
        pathf(diff_path, sizeof diff_path, base, "tree/tracked.diff");
        pathf(untr_path, sizeof untr_path, base, "tree/newfile.c");
        pathf(exe_path, sizeof exe_path, base, "harness.bin");
        pathf(cap_path, sizeof cap_path, base, "capture.bin");
        write_file(diff_path, "diff --git a/x b/x\n+change\n");
        write_file(untr_path, "int c1r_mandate(void) { return 0; }\n");
        write_file(exe_path, "c1r mandate harness fixture");
        const pchie_source_file untr[1] = {{"newfile.c", untr_path}};
        uint8_t cap_digest[32], exe_digest[32];
        uint64_t sz = 0;
        check(pchie_source_capture_write(cap_path, diff_path, untr, 1, cap_digest, &err) &&
                  pchie_manifest_hash_file(exe_path, exe_digest, &sz, &err),
              "R03: mandate fixture capture written");
        pchie_source_provenance prov = {cap_path, diff_path, untr, 1, exe_path};
        pathf(rb, sizeof rb, base, "run-nodigest");
        run_params prm = {PCHIE_RECEIPT_PROFILE_CERTIFIED, NULL, NULL, NULL, &prov,
                          cap_digest, exe_digest, cap_path};
        run_out ro;
        check(run_session_r(rb, "c1r-run-nodigest", &key_a, &prm, &ro) && ro.closed,
              "R03: a certified run can still be produced on the legacy path (production is not blocked)");
        check(pchie_verify_bundle(ro.src, &pol_keen_v1, PCHIE_RECEIPT_PROFILE_CERTIFIED,
                                  NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && vr.authorization == PCHIE_VC_FAIL &&
                  strstr(vr.detail, "trust-policy digest") != NULL,
              "R03: the certified profile refuses a receipt with no trust-policy digest bound");
        /* Legacy readability: a bundle-profile run on the legacy path still verifies. */
        pathf(rb, sizeof rb, base, "run-legacy");
        run_params lprm = {"PCRC-BUNDLE/1", NULL, NULL, NULL, NULL, NULL, NULL, NULL};
        check(run_session_r(rb, "c1r-run-legacy", &key_a, &lprm, &ro) && ro.closed,
              "R03: a legacy bundle-profile run closes");
        check(pchie_verify_bundle(ro.src, &pol_bundle, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0 && vr.trust_policy_digest[0] == 0,
              "R03: legacy receipts remain readable on the legacy path (absence reported, not failed)");
    }

    /* ================= R02: transactional incumbent promotion ================= */
    {
        printf("R02 transactional incumbent promotion\n");
        char base[1200];
        fresh_base(base, sizeof base, "promo");
        uint8_t parent[32], cand1[32], cand2[32], cand3[32];
        memset(parent, 0xA0, 32);
        memset(cand1, 0xC1, 32);
        memset(cand2, 0xC2, 32);
        memset(cand3, 0xC3, 32);
        run_params prmA = {"PCRC-BUNDLE/1", parent, cand1, &pol_bundle, NULL, NULL, NULL, NULL};
        run_params prmB = {"PCRC-BUNDLE/1", parent, cand2, &pol_bundle, NULL, NULL, NULL, NULL};
        run_params prmC = {"PCRC-BUNDLE/1", cand1, cand3, &pol_bundle, NULL, NULL, NULL, NULL};
        char ra[1200], rb2[1200], rc[1200], reg[1200], rootA[1200], rootB[1200], rootC[1200];
        pathf(ra, sizeof ra, base, "run-a");
        pathf(rb2, sizeof rb2, base, "run-b");
        pathf(rc, sizeof rc, base, "run-c");
        pathf(reg, sizeof reg, base, "registry");
        pathf(rootA, sizeof rootA, base, "pub-a");
        pathf(rootB, sizeof rootB, base, "pub-b");
        pathf(rootC, sizeof rootC, base, "pub-c");
        run_out roA, roB, roC;
        check(run_session_r(ra, "c1r-run-txa", &key_a, &prmA, &roA) && roA.closed &&
                  run_session_r(rb2, "c1r-run-txb", &key_a, &prmB, &roB) && roB.closed &&
                  run_session_r(rc, "c1r-run-txc", &key_a, &prmC, &roC) && roC.closed,
              "R02: three candidate runs close (two from the parent, one from candidate 1)");
        uint8_t live[32];
        char live_gen[256] = "";
        check(pchie_incumbent_init(reg, parent, "genesis", &err) &&
                  pchie_incumbent_load(reg, live, live_gen, sizeof live_gen, &err) &&
                  memcmp(live, parent, 32) == 0 && strcmp(live_gen, "genesis") == 0,
              "R02: the incumbent registry initializes and reads back");
        pchie_promotion_request reqA, reqB, reqC;
        memset(&reqA, 0, sizeof reqA);
        reqA.verdict = PCHIE_PROMO_ELIGIBLE;
        memcpy(reqA.expected_parent_sha256, parent, 32);
        memcpy(reqA.candidate_sha256, cand1, 32);
        reqA.trust_policy_id = "c1r-test-policy";
        reqA.generation_id = "tx-a";
        reqB = reqA;
        memcpy(reqB.candidate_sha256, cand2, 32);
        reqB.generation_id = "tx-b";
        reqC = reqA;
        memcpy(reqC.expected_parent_sha256, cand1, 32);
        memcpy(reqC.candidate_sha256, cand3, 32);
        reqC.generation_id = "tx-c";
        pub_ctx pcA = {rootA, roA.src, "tx-a", &pol_bundle, "PCRC-BUNDLE/1", 0, 0};
        pub_ctx pcB = {rootB, roB.src, "tx-b", &pol_bundle, "PCRC-BUNDLE/1", 0, 0};
        pub_ctx pcC = {rootC, roC.src, "tx-c", &pol_bundle, "PCRC-BUNDLE/1", 0, 0};
        pchie_promotion_commit_report rep;
        check(pchie_promotion_commit_tx(&reqA, roA.src, &pol_bundle, "PCRC-BUNDLE/1", NULL, 0, false,
                                        reg, publish_cb, &pcA, &rep, &err) == PCHIE_PROMO_KEEP &&
                  pcA.calls == 1,
              "R02: the first transactional promotion is KEEP after publication");
        check(pchie_incumbent_load(reg, live, live_gen, sizeof live_gen, &err) &&
                  memcmp(live, cand1, 32) == 0 && strcmp(live_gen, "tx-a") == 0,
              "R02: the registry advanced to candidate 1 under the transaction");
        check(pchie_promotion_commit_tx(&reqB, roB.src, &pol_bundle, "PCRC-BUNDLE/1", NULL, 0, false,
                                        reg, publish_cb, &pcB, &rep, &err) == PCHIE_PROMO_ELIGIBLE &&
                  pcB.calls == 0 && strstr(rep.detail, "expected parent") != NULL,
              "R02: the competing candidate from the same parent is refused as stale and never published");
        check(pchie_incumbent_load(reg, live, NULL, 0, &err) && memcmp(live, cand1, 32) == 0,
              "R02: the incumbent is still candidate 1 after the stale refusal");
        /* Held claim: a contender is refused without publishing while another
         * transaction holds the registry. */
        char lockp[1200];
        pathf(lockp, sizeof lockp, reg, "incumbent.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        check(pchie_anchor_lock_acquire(&lk, lockp, lerr, sizeof lerr), "R02: test takes the registry claim");
        check(pchie_promotion_commit_tx(&reqC, roC.src, &pol_bundle, "PCRC-BUNDLE/1", NULL, 0, false,
                                        reg, publish_cb, &pcC, &rep, &err) == PCHIE_PROMO_ELIGIBLE &&
                  pcC.calls == 0 && strstr(rep.detail, "held by another promotion transaction") != NULL,
              "R02: a promotion attempted under a held claim is refused and publishes nothing");
        pchie_anchor_lock_release(&lk);
        check(pchie_promotion_commit_tx(&reqC, roC.src, &pol_bundle, "PCRC-BUNDLE/1", NULL, 0, false,
                                        reg, publish_cb, &pcC, &rep, &err) == PCHIE_PROMO_KEEP && pcC.calls == 1,
              "R02: after release, the correctly-parented promotion proceeds");
        /* The race: both threads evaluate against the same parent and their publish
         * steps sleep inside the window. Exactly one may win. */
        char base2[1200], reg2[1200], rrootA[1200], rrootB[1200];
        fresh_base(base2, sizeof base2, "race");
        pathf(reg2, sizeof reg2, base2, "registry");
        pathf(rrootA, sizeof rrootA, base2, "pub-a");
        pathf(rrootB, sizeof rrootB, base2, "pub-b");
        check(pchie_incumbent_init(reg2, parent, "genesis", &err), "R02: race registry initialized");
        pchie_promotion_request reqRA = reqA, reqRB = reqB;
        reqRA.generation_id = "race-a";
        reqRB.generation_id = "race-b";
        race_arg argA = {&reqRA, roA.src, &pol_bundle, reg2,
                         {rrootA, roA.src, "race-a", &pol_bundle, "PCRC-BUNDLE/1", 0, 150000},
                         PCHIE_PROMO_EVAL_FAULT};
        race_arg argB = {&reqRB, roB.src, &pol_bundle, reg2,
                         {rrootB, roB.src, "race-b", &pol_bundle, "PCRC-BUNDLE/1", 0, 150000},
                         PCHIE_PROMO_EVAL_FAULT};
        pthread_t thA, thB;
        check(pthread_create(&thA, NULL, race_main, &argA) == 0 &&
                  pthread_create(&thB, NULL, race_main, &argB) == 0,
              "R02: race threads started");
        pthread_join(thA, NULL);
        pthread_join(thB, NULL);
        const int keeps = (argA.result == PCHIE_PROMO_KEEP) + (argB.result == PCHIE_PROMO_KEEP);
        const int total_calls = argA.pub.calls + argB.pub.calls;
        check(keeps == 1 && total_calls == 1,
              "R02: the two-thread race yields exactly one KEEP and exactly one publication");
        check(pchie_incumbent_load(reg2, live, live_gen, sizeof live_gen, &err) &&
                  ((argA.result == PCHIE_PROMO_KEEP && memcmp(live, cand1, 32) == 0) ||
                   (argB.result == PCHIE_PROMO_KEEP && memcmp(live, cand2, 32) == 0)),
              "R02: the registry names the race winner's candidate");
    }

    /* ================= R05: exact receipt binding at the anchor ================= */
    {
        printf("R05 exact receipt binding at the anchor\n");
        uint8_t rd1[32], rd2[32], sd1[32], sd2[32];
        pchie_sha256((const uint8_t *)"receipt-one", 11, rd1);
        pchie_sha256((const uint8_t *)"receipt-two", 11, rd2);
        pchie_sha256((const uint8_t *)"sig-one", 7, sd1);
        pchie_sha256((const uint8_t *)"sig-two", 7, sd2);
        char R1[65], R2[65], S1[65], S2[65];
        hex32(rd1, R1);
        hex32(rd2, R2);
        hex32(sd1, S1);
        hex32(sd2, S2);
        /* In-memory records sharing one journal head, differing only in receipt fields. */
        struct rec_spec { const char *receipt, *sig; uint8_t leaf[32]; char line[2048]; };
        struct rec_spec specs[3] = {{R1, S1, {0}, ""}, {R1, S2, {0}, ""}, {R2, S1, {0}, ""}};
        for (int i = 0; i < 3; ++i) {
            pchie_anchor_record a;
            pchie_anchor_record_init(&a);
            a.run_id = strdup("c1r-anchor-x");
            a.label = strdup("Scratch");
            a.weights_sha256 = strdup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
            a.chain_head_sha256 = strdup("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
            a.chain_length = 5;
            a.prev_anchor_sha256 = strdup("0000000000000000000000000000000000000000000000000000000000000000");
            a.emitted_utc = strdup("2026-12-22T00:00:00Z");
            a.receipt_sha256 = strdup(specs[i].receipt);
            a.receipt_sig_sha256 = strdup(specs[i].sig);
            pchie_buf can;
            pchie_buf_init(&can);
            (void)pchie_anchor_canonical(&a, &can);
            snprintf(specs[i].line, sizeof specs[i].line, "%s", pchie_buf_cstr(&can));
            pchie_anchor_leaf_hash((const uint8_t *)specs[i].line, strlen(specs[i].line), specs[i].leaf);
            pchie_buf_free(&can);
            pchie_anchor_record_free(&a);
        }
        check(strncmp(specs[0].line, "pchie.anchor.v3|", 16) == 0,
              "R05: a record carrying receipt digests takes the v3 canonical form");
        check(memcmp(specs[0].leaf, specs[1].leaf, 32) != 0 && memcmp(specs[0].leaf, specs[2].leaf, 32) != 0 &&
                  memcmp(specs[1].leaf, specs[2].leaf, 32) != 0,
              "R05: receipts sharing a journal head but differing in any field produce distinct leaves");
        pchie_anchor_record parsed;
        check(pchie_anchor_record_parse(specs[0].line, &parsed, &err) &&
                  parsed.receipt_sha256 && strcmp(parsed.receipt_sha256, R1) == 0 &&
                  parsed.receipt_sig_sha256 && strcmp(parsed.receipt_sig_sha256, S1) == 0,
              "R05: the v3 record parses back with both receipt digests intact");
        pchie_anchor_record_free(&parsed);
        char bad[2048];
        snprintf(bad, sizeof bad, "%s", specs[0].line);
        {
            char *hit = strstr(bad, R1);
            check(hit != NULL, "R05: fixture line contains the receipt digest");
            if (hit) memset(hit, 'z', 64);
        }
        check(!pchie_anchor_record_parse(bad, &parsed, &err),
              "R05: a v3 record with a malformed receipt digest is refused");
        {
            /* A record whose receipt fields are empty canonicalizes to v1: there is
             * no hollow v3 form to hide in. */
            pchie_anchor_record a;
            pchie_anchor_record_init(&a);
            a.run_id = strdup("c1r-anchor-x");
            a.label = strdup("Scratch");
            a.weights_sha256 = strdup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
            a.chain_head_sha256 = strdup("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
            a.chain_length = 5;
            a.prev_anchor_sha256 = strdup("0000000000000000000000000000000000000000000000000000000000000000");
            a.emitted_utc = strdup("2026-12-22T00:00:00Z");
            a.receipt_sha256 = strdup("");
            a.receipt_sig_sha256 = strdup("");
            pchie_buf can;
            pchie_buf_init(&can);
            (void)pchie_anchor_canonical(&a, &can);
            check(strncmp(pchie_buf_cstr(&can), "pchie.anchor.v1|", 16) == 0,
                  "R05: empty receipt fields canonicalize to v1, never to a hollow v3");
            pchie_buf_free(&can);
            pchie_anchor_record_free(&a);
        }
        /* Log integration: a real log whose second record is a v3 record bound to the
         * R01 run's actual receipt and signature digests; its inclusion proof verifies. */
        char base[1200], adir[1200], p[1200];
        fresh_base(base, sizeof base, "anchor");
        pathf(adir, sizeof adir, base, "log");
        pchie_anchor_mkdir_p(adir);
        pathf(p, sizeof p, adir, "sth");
        pchie_anchor_mkdir_p(p);
        pathf(p, sizeof p, adir, "log_id.txt");
        check(pchie_anchor_spit(p, "c1r-refinements-anchor\n", &err), "R05: anchor log initialized");
        pathf(p, sizeof p, adir, "keys");
        check(pchie_anchor_keygen(p, "pchie.anchor.logkey.v1", &err), "R05: anchor log key generated");
        pathf(p, sizeof p, adir, "anchors.log");
        pchie_anchor_spit(p, "", &err);
        /* The R01 run's receipt digest and the digest of its detached signature. */
        char realR[65], realS[65];
        hex32(prov_receipt_digest, realR);
        {
            /* signature bytes: re-read from the published generation */
            char sp[1200];
            pathf(sp, sizeof sp, gen_prov, "receipt.sig");
            uint8_t *sb = NULL;
            size_t sn = 0;
            check(read_bytes(sp, &sb, &sn) && sn == 64, "R05: published signature readable");
            uint8_t sd[32];
            pchie_sha256(sb, sn, sd);
            free(sb);
            hex32(sd, realS);
        }
        for (int rec_i = 0; rec_i < 2; ++rec_i) {
            pchie_anchor_log lg;
            check(pchie_anchor_log_load(&lg, adir, &err), "R05: anchor log loads");
            pchie_anchor_record a;
            pchie_anchor_record_init(&a);
            a.run_id = strdup(rec_i == 0 ? "c1r-anchor-first" : "c1r-run-prov");
            a.label = strdup("Scratch");
            a.weights_sha256 = strdup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
            a.chain_head_sha256 = strdup("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
            a.chain_length = 5;
            if (lg.n) {
                pchie_anchor_record prev;
                pchie_anchor_record_init(&prev);
                if (!pchie_anchor_record_parse(lg.recs[lg.n - 1], &prev, &err)) exit(2);
                uint8_t h[32];
                pchie_anchor_record_hash(&prev, h);
                char hx[65];
                hex32(h, hx);
                a.prev_anchor_sha256 = strdup(hx);
                pchie_anchor_record_free(&prev);
            } else {
                a.prev_anchor_sha256 = strdup("0000000000000000000000000000000000000000000000000000000000000000");
            }
            a.emitted_utc = strdup("2026-12-22T00:00:00Z");
            if (rec_i == 1) {
                a.receipt_sha256 = strdup(realR);
                a.receipt_sig_sha256 = strdup(realS);
            }
            pchie_buf can;
            pchie_buf_init(&can);
            (void)pchie_anchor_canonical(&a, &can);
            (void)pchie_buf_printf(&can, "\n");
            pathf(p, sizeof p, adir, "anchors.log");
            check(pchie_anchor_durable_append(p, (const char *)can.data, can.len, &err),
                  rec_i == 0 ? "R05: v1 record appended" : "R05: v3 record appended");
            pchie_buf_free(&can);
            pchie_anchor_record_free(&a);
            pchie_anchor_log_free(&lg);
            check(pchie_anchor_log_load(&lg, adir, &err), "R05: anchor log reloads");
            pchie_sth sth;
            check(pchie_anchor_make_sth(&lg, lg.n, &sth, &err), "R05: STH issued over the log");
            pchie_sth_free(&sth);
            if (rec_i == 1) {
                pchie_anchor_record rec1;
                check(pchie_anchor_record_parse(lg.recs[1], &rec1, &err) &&
                          rec1.receipt_sha256 && strcmp(rec1.receipt_sha256, realR) == 0 &&
                          rec1.receipt_sig_sha256 && strcmp(rec1.receipt_sig_sha256, realS) == 0,
                      "R05: the anchored v3 record commits to the published run's receipt and signature digests");
                pchie_anchor_record_free(&rec1);
                uint8_t (*proof)[32] = NULL;
                size_t nproof = 0;
                uint8_t root[32];
                check(pchie_anchor_inclusion_proof(lg.L, lg.n, 1, lg.n, &proof, &nproof, &err) &&
                          pchie_anchor_log_root(&lg, lg.n, root, &err) &&
                          pchie_anchor_verify_inclusion(lg.L[1], 1, lg.n, (const uint8_t (*)[32])proof, nproof, root),
                      "R05: the v3 leaf's inclusion proof verifies against the tree root (proof stays external)");
                free(proof);
            }
            pchie_anchor_log_free(&lg);
        }
        pchie_anchor_report arep;
        check(pchie_anchor_inspect(adir, &arep, &err) && arep.state == PCHIE_ANCHOR_STATE_COMPLETED,
              "R05: the log holding a v3 record inspects COMPLETED under the recovery classifier");
    }

    /* ================= R06: publication crash recovery ================= */
    {
        printf("R06 publication crash recovery\n");
        char base[1200], root[1200], p[1200];
        fresh_base(base, sizeof base, "pub");
        pathf(root, sizeof root, base, "pub");
        run_params prm = {"PCRC-BUNDLE/1", NULL, NULL, &pol_bundle, NULL, NULL, NULL, NULL};
        char r1[1200], r2[1200];
        pathf(r1, sizeof r1, base, "run-1");
        pathf(r2, sizeof r2, base, "run-2");
        run_out ro1, ro2;
        check(run_session_r(r1, "c1r-run-pub1", &key_a, &prm, &ro1) && ro1.closed &&
                  run_session_r(r2, "c1r-run-pub2", &key_a, &prm, &ro2) && ro2.closed,
              "R06: two runs close for the publication battery");
        check(pchie_bundle_publish_generation(root, ro1.src, "g1", &pol_bundle, "PCRC-BUNDLE/1",
                                              NULL, 0, false, NULL, &err),
              "R06: g1 publishes");
        char resolved[1200], expect_dir[1200];
        pathf(expect_dir, sizeof expect_dir, root, "generations/g1");
        check(pchie_bundle_resolve_current(root, resolved, sizeof resolved, &err) &&
                  strcmp(resolved, expect_dir) == 0,
              "R06: resolve_current validates and locates the incumbent generation");
        check(pchie_bundle_publish_generation(root, ro2.src, "g2", &pol_bundle, "PCRC-BUNDLE/1",
                                              NULL, 0, false, NULL, &err),
              "R06: g2 publishes; g1 is now complete but unreferenced");
        char cur[256] = "";
        check(!pchie_bundle_adopt_generation(root, "g1", &pol_bundle, "PCRC-BUNDLE/1",
                                             NULL, 0, false, NULL, &err) &&
                  pchie_bundle_read_current(root, cur, sizeof cur, &err) && strcmp(cur, "g2") == 0,
              "R06: adoption never displaces a verified incumbent (g2 stands)");
        pathf(p, sizeof p, root, "CURRENT");
        write_file(p, "!!bogus!!\n");
        check(!pchie_bundle_resolve_current(root, resolved, sizeof resolved, &err),
              "R06: a corrupted CURRENT does not resolve");
        check(pchie_bundle_adopt_generation(root, "g1", &pol_bundle, "PCRC-BUNDLE/1",
                                            NULL, 0, false, NULL, &err) &&
                  pchie_bundle_read_current(root, cur, sizeof cur, &err) && strcmp(cur, "g1") == 0,
              "R06: the complete unreferenced generation is adopted over the corrupted CURRENT");
        /* An incomplete generation can never become the incumbent. */
        char bad_dir[1200];
        pathf(bad_dir, sizeof bad_dir, root, "generations/bad1");
        make_dir(bad_dir);
        char mp[1200], tp2[1200];
        pathf(mp, sizeof mp, ro1.src, "manifest.pcmf");
        pathf(tp2, sizeof tp2, bad_dir, "manifest.pcmf");
        check(copy_file(mp, tp2), "R06: incomplete generation planted (manifest only)");
        check(!pchie_bundle_adopt_generation(root, "bad1", &pol_bundle, "PCRC-BUNDLE/1",
                                             NULL, 0, false, NULL, &err) &&
                  pchie_bundle_read_current(root, cur, sizeof cur, &err) && strcmp(cur, "g1") == 0,
              "R06: the incomplete generation is refused adoption; the incumbent stands");
        write_file(p, "bad1\n"); /* a hand-corrupted pointer at the incomplete generation */
        pchie_verify_result vr;
        check(pchie_bundle_resolve_current(root, resolved, sizeof resolved, &err) &&
                  pchie_verify_bundle(resolved, &pol_bundle, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0,
              "R06: a CURRENT naming an incomplete generation is detectable (resolves, then fails verification)");
        check(pchie_bundle_adopt_generation(root, "g2", &pol_bundle, "PCRC-BUNDLE/1",
                                            NULL, 0, false, NULL, &err) &&
                  pchie_bundle_read_current(root, cur, sizeof cur, &err) && strcmp(cur, "g2") == 0,
              "R06: adoption repairs a CURRENT that names a generation failing verification");
        /* Missing CURRENT. */
        char bak[1200];
        pathf(bak, sizeof bak, root, "CURRENT.bak");
        check(rename(p, bak) == 0, "R06: CURRENT moved aside");
        check(!pchie_bundle_resolve_current(root, resolved, sizeof resolved, &err),
              "R06: a missing CURRENT does not resolve");
        check(pchie_bundle_adopt_generation(root, "g1", &pol_bundle, "PCRC-BUNDLE/1",
                                            NULL, 0, false, NULL, &err) &&
                  pchie_bundle_read_current(root, cur, sizeof cur, &err) && strcmp(cur, "g1") == 0,
              "R06: adoption restores an incumbent after CURRENT loss");
        /* Persistence-boundary states: orphaned stagings at three depths. */
        char root2[1200], st[1200];
        pathf(root2, sizeof root2, base, "pub2");
        pchie_anchor_mkdir_p(root2);
        const char *stages[3] = {".staging-s1-aaaa", ".staging-s1-bbbb", ".staging-s1-cccc"};
        for (int i = 0; i < 3; ++i) {
            pathf(st, sizeof st, root2, stages[i]);
            pchie_anchor_mkdir_p(st);
        }
        pathf(st, sizeof st, root2, ".staging-s1-bbbb/manifest.pcmf");
        check(copy_file(mp, st), "R06: partial staging planted (one member)");
        static const char *const members[5] = {"manifest.pcmf", "journal.chainfile", "result.bin",
                                               "receipt.pcrc", "receipt.sig"};
        int planted = 1;
        for (int i = 0; i < 5; ++i) {
            char src_m[1200], dst_m[1200];
            pathf(src_m, sizeof src_m, ro1.src, members[i]);
            pathf(dst_m, sizeof dst_m, root2, ".staging-s1-cccc");
            char dst2[1200];
            pathf(dst2, sizeof dst2, dst_m, members[i]);
            planted = planted && copy_file(src_m, dst2);
        }
        check(planted, "R06: full-but-unverified staging planted (all members, never renamed)");
        check(pchie_bundle_orphaned_staging(root2) == 3, "R06: three orphaned stagings counted at the boundaries");
        check(!pchie_bundle_read_current(root2, cur, sizeof cur, &err),
              "R06: no staging state is resolvable as current");
        check(pchie_bundle_publish_generation(root2, ro1.src, "s1", &pol_bundle, "PCRC-BUNDLE/1",
                                              NULL, 0, false, NULL, &err) &&
                  pchie_bundle_orphaned_staging(root2) == 3 &&
                  pchie_bundle_read_current(root2, cur, sizeof cur, &err) && strcmp(cur, "s1") == 0,
              "R06: a real publication succeeds alongside the orphans and becomes current");
        /* A source bundle missing a member publishes nothing. */
        char root3[1200], partial_src[1200];
        pathf(root3, sizeof root3, base, "pub3");
        pathf(partial_src, sizeof partial_src, base, "partial-src");
        make_dir(partial_src);
        planted = 1;
        for (int i = 0; i < 5; ++i) {
            if (i == 2) continue; /* result.bin deliberately omitted */
            char src_m[1200], dst_m[1200];
            pathf(src_m, sizeof src_m, ro1.src, members[i]);
            pathf(dst_m, sizeof dst_m, partial_src, members[i]);
            planted = planted && copy_file(src_m, dst_m);
        }
        check(planted && !pchie_bundle_publish_generation(root3, partial_src, "never", &pol_bundle,
                                                          "PCRC-BUNDLE/1", NULL, 0, false, NULL, &err) &&
                  !pchie_bundle_read_current(root3, cur, sizeof cur, &err),
              "R06: an incomplete source bundle publishes nothing and leaves no CURRENT");
        /* Simultaneous publication under one generation id. */
#ifndef _WIN32
        int race_ok = 1;
        for (int round = 0; round < 4 && race_ok; ++round) {
            char rbase[1200], rroot[1200];
            fresh_base(rbase, sizeof rbase, "pubrace");
            pathf(rroot, sizeof rroot, rbase, "pub");
            pid_t kids[2];
            const char *srcs[2] = {ro1.src, ro2.src};
            for (int k = 0; k < 2; ++k) {
                fflush(stdout);
                kids[k] = fork();
                if (kids[k] == 0) {
                    const char *e2 = NULL;
                    _exit(pchie_bundle_publish_generation(rroot, srcs[k], "race-1", &pol_bundle,
                                                          "PCRC-BUNDLE/1", NULL, 0, false, NULL, &e2)
                              ? 0
                              : 1);
                }
            }
            int wins = 0;
            for (int k = 0; k < 2; ++k) {
                int st2 = 0;
                (void)waitpid(kids[k], &st2, 0);
                if (WIFEXITED(st2) && WEXITSTATUS(st2) == 0) ++wins;
            }
            char gdir[1200], rp[1200];
            pathf(gdir, sizeof gdir, rroot, "generations/race-1");
            pathf(rp, sizeof rp, gdir, "receipt.pcrc");
            uint8_t *gb = NULL;
            size_t gn = 0;
            int content_ok = 0;
            if (read_bytes(rp, &gb, &gn)) {
                for (int k = 0; k < 2; ++k) {
                    char sp2[1200];
                    pathf(sp2, sizeof sp2, srcs[k], "receipt.pcrc");
                    uint8_t *sb = NULL;
                    size_t sn2 = 0;
                    if (read_bytes(sp2, &sb, &sn2) && sn2 == gn && memcmp(sb, gb, gn) == 0) content_ok = 1;
                    free(sb);
                }
                free(gb);
            }
            pchie_verify_result vr2;
            race_ok = wins == 1 && content_ok &&
                      pchie_bundle_read_current(rroot, cur, sizeof cur, &err) && strcmp(cur, "race-1") == 0 &&
                      pchie_verify_bundle(gdir, &pol_bundle, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr2, &err) &&
                      strcmp(vr2.verdict, "PASS") == 0;
        }
        check(race_ok, "R06: simultaneous same-id publication (4 rounds): exactly one winner, the generation verifies, CURRENT names it");
#endif
    }

    pchie_trust_policy_free(&pol_keen_v1);
    pchie_trust_policy_free(&pol_keen_v2);
    pchie_trust_policy_free(&pol_keen_v2b);
    pchie_trust_policy_free(&pol_bundle);
    pchie_ed_key_free(&key_a);
    pchie_ed_key_free(&key_b);
    printf("C1 REFINEMENTS: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
