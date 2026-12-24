/* Bolt PCHIE (C port) - C1 integration battery (Carl Integration).
 *
 * Exercises the completed bridge end to end:
 * - The run close protocol (run_close.h): session open, manifest binding,
 *   run records, the PCLOSE/1 terminal commit record, the signed receipt
 *   with the trust-policy digest bound (C1-A04), generation-directory
 *   publication (C1-A02), and the verifier's four levels (C1-A03).
 * - The terminal record's commitments checked against the journal analysis:
 *   pre-close head and length recorded before close must match what the
 *   close record commits to.
 * - Dirty-tree enforcement (P2-PROV-DIRTYTREE): a dirty manifest without a
 *   source diff cannot close; with one, the bundle carries
 *   source-diff.patch and a tampered diff is detected.
 * - The binding decision order (promotion.h): EVAL_FAULT before NO_CHANGE
 *   before the gate before KEEP, including the D-08 twin cases (identical
 *   weights with a forced evaluator mismatch; two empty seed banks), and
 *   KEEP only after durable publication.
 * - Trust policy and key lifecycle (C1-A04): rotation with historical
 *   verification, revocation, an altered policy under the same policy id
 *   (digest mismatch), signer-role substitution, interrupted key and
 *   policy persistence, duplicate and conflicting publication, and the
 *   signer-timestamp caveat in the verifier's output.
 * - The C1-A05 anchor relationship, demonstrated: an anchor record emitted
 *   over the closed run carries the same journal head the receipt signed
 *   (TERMINAL_JOURNAL_HEAD), and the anchor's STH covers it. The receipt
 *   does not sign an anchor tree head; the anchor commits to the receipt's
 *   world from outside it.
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
#include <math.h>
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
    uint8_t *buf = (uint8_t *)malloc(1 << 22);
    if (!buf) { fclose(f); return false; }
    size_t got = fread(buf, 1, 1 << 22, f);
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
static bool copy_file(const char *src, const char *dst) {
    uint8_t *buf = NULL; size_t n = 0;
    if (!read_bytes(src, &buf, &n)) return false;
    bool ok = write_bytes(dst, buf, n);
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
    snprintf(out, cap, "%s/%s", dir, rel);
}

/* A complete manifest in the P1/P2 shape, with C1 controls: dirty flag,
 * optional learning parent/candidate digests, policy id c1-test-policy. */
static bool build_manifest_c1(pchie_manifest *m, const uint8_t model_hash[32], const uint8_t genesis_head[32],
                              const char *run_id, int dirty, const uint8_t *parent, const uint8_t *candidate) {
    const char *err = NULL;
    static const uint8_t fixture_hash[32] = {0xF1};
    static const uint8_t nonce[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    pchie_manifest_init(m);
    bool ok = pchie_manifest_fill_build_identity(m, &err) &&
              pchie_manifest_fill_platform(m, "cpu-test", 4, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_PROFILE, "PCRC-BUNDLE/1", &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_RUN_ID, run_id, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_BRANCH_ID, "main", &err) &&
              pchie_manifest_set_u64(m, PCHIE_MF_EPOCH, 0, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_PRODUCER_ID, "test_c1_integration", &err) &&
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
              pchie_manifest_set_str(m, PCHIE_MF_TRUST_POLICY_ID, "c1-test-policy", &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_JOURNAL_ID, "c1-test-journal", &err) &&
              pchie_manifest_set_sha256(m, PCHIE_MF_JOURNAL_GENESIS_HEAD, genesis_head, &err) &&
              pchie_manifest_set_bytes(m, PCHIE_MF_INSTANCE_NONCE, nonce, 16, &err) &&
              pchie_manifest_set_u64(m, PCHIE_MF_START_UNIX_SECONDS, 1766500000ull, &err) &&
              pchie_manifest_set_str(m, PCHIE_MF_HOST_ID, "test-host", &err);
    /* CODE_DIRTY comes from fill_build_identity (the bench tree's real git
     * state); the fixture needs a controlled value, so set the byte in
     * place: the builder refuses duplicate tags by design. */
    if (ok) {
        int found = 0;
        for (size_t i = 0; i < m->n; ++i) {
            if (m->fields[i].tag == PCHIE_MF_CODE_DIRTY && m->fields[i].len == 1) {
                m->fields[i].data[0] = (uint8_t)(dirty ? 1 : 0);
                found = 1;
            }
        }
        ok = found != 0;
    }
    if (ok && parent) ok = pchie_manifest_set_sha256(m, PCHIE_MF_LEARN_PARENT_SHA256, parent, &err);
    if (ok && candidate) ok = pchie_manifest_set_sha256(m, PCHIE_MF_LEARN_CANDIDATE_SHA256, candidate, &err);
    return ok;
}

static void make_policy_text(char *out, size_t cap, const pchie_ed_key *a, const char *a_status,
                             const pchie_ed_key *b, const char *require_role) {
    char puba[65], pubb[65];
    pchie_hex(a->pub, 32, puba);
    int n = snprintf(out, cap,
                     "pchie-trust/1\npolicy-id: c1-test-policy\nkey: id=%s role=producer pub=%s status=%s\n",
                     a->key_id, puba, a_status);
    if (b) {
        pchie_hex(b->pub, 32, pubb);
        n += snprintf(out + n, cap - (size_t)n, "key: id=%s role=producer pub=%s status=active\n",
                      b->key_id, pubb);
    }
    snprintf(out + n, cap - (size_t)n, "require: profile=PCRC-BUNDLE/1 role=%s\n",
             require_role ? require_role : "producer");
}

/* One full run through the session protocol. Fills the source bundle
 * directory `src` (members ready for generation publication) and returns the
 * receipt's terminal journal head. When with_diff is set the run is dirty
 * and the diff file at diff_path is supplied to the session and staged. */
typedef struct {
    char src[1200];
    uint8_t terminal_head[32];
    uint8_t manifest_digest[32];
    uint8_t pre_head[32];
    uint64_t pre_len;
    int closed;
} run_out;

static int run_session(const char *base, const char *run_id, const pchie_ed_key *key,
                       const pchie_trust_policy *pol, int dirty, const char *diff_path,
                       const uint8_t *parent, const uint8_t *candidate, run_out *out) {
    const char *err = NULL;
    memset(out, 0, sizeof *out);
    char model_path[1200], result_path[1200], journal_path[1200], manifest_path[1200], p[1200];
    pathf(model_path, sizeof model_path, base, "model.bin");
    pathf(result_path, sizeof result_path, base, "result.bin");
    pathf(journal_path, sizeof journal_path, base, "run.chainfile");
    pathf(manifest_path, sizeof manifest_path, base, "manifest.pcmf");
    if (!write_file(model_path, "c1 integration model weights, fixed test content 0123456789abcdef") ||
        !write_file(result_path, "c1 integration result artifact"))
        return 0;
    uint8_t model_hash[32];
    uint64_t msz = 0;
    if (!pchie_manifest_hash_file(model_path, model_hash, &msz, &err)) return 0;
    uint8_t result_digest[32];
    uint64_t rsz = 0;
    if (!pchie_manifest_hash_file(result_path, result_digest, &rsz, &err)) return 0;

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
    if (!build_manifest_c1(&m, model_hash, ghead, run_id, dirty, parent, candidate)) {
        pchie_run_session_free(&s);
        return 0;
    }
    if (!pchie_run_session_bind(&s, &m, &err)) { pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    for (int i = 0; i < 3; ++i) {
        uint8_t payload[4] = {(uint8_t)i, 0xC1, 0x00, 0x01};
        pchie_chain_record rec = {PCHIE_REC_MODEL, payload, 4};
        if (!pchie_run_session_append(&s, &rec, &err)) { pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    }
    if (diff_path && !pchie_run_session_set_source_diff(&s, diff_path, &err)) {
        pchie_manifest_free(&m); pchie_run_session_free(&s); return 0;
    }
    /* Record the pre-close state for the terminal-record construction check. */
    pchie_chain_head(&s.chain, out->pre_head);
    out->pre_len = (uint64_t)pchie_chain_length(&s.chain);
    pchie_receipt r;
    uint8_t sig[64];
    if (!pchie_run_session_close(&s, NULL, 0, false, result_digest, "result.bin", PCHIE_RC_STATUS_CLEAN,
                                 key, "producer", pol, 1766500100ull, &r, sig, &err)) {
        pchie_manifest_free(&m);
        pchie_run_session_free(&s);
        return 0;
    }
    out->closed = 1;
    pchie_receipt_get_sha256(&r, PCHIE_RC_TERMINAL_JOURNAL_HEAD, out->terminal_head);
    if (!pchie_manifest_digest_full(&m, out->manifest_digest, &err)) { pchie_receipt_free(&r); pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    /* Stage the source bundle. */
    snprintf(out->src, sizeof out->src, "%s/src", base);
    make_dir(out->src);
    if (!pchie_manifest_write_file(&m, manifest_path, &err)) { pchie_receipt_free(&r); pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    pathf(p, sizeof p, out->src, "manifest.pcmf");
    if (!copy_file(manifest_path, p)) { pchie_receipt_free(&r); pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    pathf(p, sizeof p, out->src, "journal.chainfile");
    if (!copy_file(journal_path, p)) { pchie_receipt_free(&r); pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    pathf(p, sizeof p, out->src, "result.bin");
    if (!copy_file(result_path, p)) { pchie_receipt_free(&r); pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    pchie_bytebuf ser;
    pchie_bytes_init(&ser);
    if (!pchie_receipt_serialize(&r, &ser, &err)) { pchie_bytes_free(&ser); pchie_receipt_free(&r); pchie_manifest_free(&m); pchie_run_session_free(&s); return 0; }
    pathf(p, sizeof p, out->src, "receipt.pcrc");
    int ok = write_bytes(p, ser.p, ser.n);
    pchie_bytes_free(&ser);
    pathf(p, sizeof p, out->src, "receipt.sig");
    ok = ok && write_bytes(p, sig, 64);
    if (diff_path) {
        pathf(p, sizeof p, out->src, "source-diff.patch");
        ok = ok && copy_file(diff_path, p);
    }
    pchie_receipt_free(&r);
    pchie_manifest_free(&m);
    pchie_run_session_free(&s);
    return ok;
}

static void fresh_base(char *base, size_t cap, const char *tag) {
    snprintf(base, cap, "/tmp/pchie-c1-%s-XXXXXX", tag);
    if (!mkdtemp(base)) { printf("mkdtemp failed\n"); exit(2); }
}

/* Publish callback for promotion commits: publishes ctx's source bundle as
 * ctx's generation under ctx's root. */
typedef struct {
    const char *root;
    const char *src;
    const char *generation;
    const pchie_trust_policy *pol;
    int calls;
} pub_ctx;
static bool publish_cb(void *vctx, const char **err) {
    pub_ctx *c = (pub_ctx *)vctx;
    ++c->calls;
    return pchie_bundle_publish_generation(c->root, c->src, c->generation, c->pol, "PCRC-BUNDLE/1",
                                           NULL, 0, false, NULL, err);
}

int main(void) {
    const char *err = NULL;
    pchie_ed_key key_a, key_b;
    if (!pchie_ed_key_generate(&key_a, &err) || !pchie_ed_key_generate(&key_b, &err)) {
        printf("keygen failed\n");
        return 2;
    }
    char pol_text[4096];
    make_policy_text(pol_text, sizeof pol_text, &key_a, "active", NULL, NULL);
    pchie_trust_policy pol;
    if (!pchie_trust_policy_parse(pol_text, &pol, &err)) { printf("policy parse failed: %s\n", err); return 2; }

    /* ================= A. Full lifecycle, clean tree ================= */
    {
        char base[1200], root[1200];
        fresh_base(base, sizeof base, "life");
        pathf(root, sizeof root, base, "pub");
        run_out ro;
        check(run_session(base, "c1-run-life", &key_a, &pol, 0, NULL, NULL, NULL, &ro) && ro.closed,
              "lifecycle: session opens, binds, appends, and closes with a signed receipt");
        /* Terminal record commitments, checked against the pre-close state
         * recorded before the close and against the manifest digest. */
        pchie_journal_analysis ja;
        char jp[1200];
        pathf(jp, sizeof jp, ro.src, "journal.chainfile");
        check(pchie_receipt_analyze_journal(jp, NULL, 0, false, ro.manifest_digest, &ja, &err) && ja.ok &&
                  ja.has_terminal && ja.manifest_bound,
              "lifecycle: journal analysis finds the binding record and the terminal close record");
        check(ja.has_terminal && memcmp(ja.terminal_pre_head, ro.pre_head, 32) == 0 &&
                  ja.terminal_pre_length == ro.pre_len && ja.terminal_status == PCHIE_RC_STATUS_CLEAN &&
                  memcmp(ja.terminal_manifest_digest, ro.manifest_digest, 32) == 0 && !ja.terminal_diff_nonzero,
              "lifecycle: terminal record commits to the recorded pre-close head, length, status, and manifest");
        pchie_publish_report rep;
        check(pchie_bundle_publish_generation(root, ro.src, "run-0001", &pol, "PCRC-BUNDLE/1",
                                              NULL, 0, false, &rep, &err),
              "lifecycle: generation publication succeeds");
        check(strcmp(rep.verify.verdict, "PASS") == 0, "lifecycle: staged bundle verified PASS before publication");
        char cur[256] = "";
        check(pchie_bundle_read_current(root, cur, sizeof cur, &err) && strcmp(cur, "run-0001") == 0,
              "lifecycle: CURRENT resolves to the published generation");
        pchie_verify_result vr;
        check(pchie_verify_bundle(rep.generation_dir, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0,
              "lifecycle: the published generation verifies PASS");
        check(vr.level_authenticity == PCHIE_VC_PASS && vr.level_integrity == PCHIE_VC_PASS &&
                  vr.level_reproducibility == PCHIE_VC_UNVERIFIED && vr.level_scientific == PCHIE_VC_UNVERIFIED,
              "levels: authenticity and integrity PASS; reproducibility and scientific validity UNVERIFIED by construction");
        uint8_t pd[32];
        char pdh[65];
        check(pchie_trust_policy_digest(&pol, pd) && (pchie_hex(pd, 32, pdh), 1) &&
                  strcmp(vr.trust_policy_digest, pdh) == 0,
              "levels: the receipt binds the canonical trust-policy digest (C1-A04)");
        check(vr.timestamp_caveat[0] != 0, "levels: the verifier states the signer-timestamp caveat");
        /* Duplicate and conflicting publication under one generation id. */
        check(!pchie_bundle_publish_generation(root, ro.src, "run-0001", &pol, "PCRC-BUNDLE/1",
                                               NULL, 0, false, NULL, &err),
              "publication: a second publication under the same generation id is refused");
        check(pchie_bundle_read_current(root, cur, sizeof cur, &err) && strcmp(cur, "run-0001") == 0 &&
                  pchie_verify_bundle(rep.generation_dir, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0,
              "publication: CURRENT and the first generation stand after the refused duplicate");

        /* ============ C1-A05: the anchor commits to the same head ============ */
        {
            char adir[1200], p[1200];
            pathf(adir, sizeof adir, base, "anchorlog");
            pchie_anchor_mkdir_p(adir);
            pathf(p, sizeof p, adir, "sth");
            pchie_anchor_mkdir_p(p);
            pathf(p, sizeof p, adir, "log_id.txt");
            check(pchie_anchor_spit(p, "c1-integration-anchor\n", &err), "anchor: log initialized");
            pathf(p, sizeof p, adir, "keys");
            check(pchie_anchor_keygen(p, "pchie.anchor.logkey.v1", &err), "anchor: log key generated");
            pathf(p, sizeof p, adir, "anchors.log");
            pchie_anchor_spit(p, "", &err);
            /* Emit one record whose chain head is the receipt's terminal
             * journal head: the two systems bind the same value, from
             * opposite sides. */
            char head_hex[65];
            pchie_hex(ro.terminal_head, 32, head_hex);
            pchie_anchor_log lg;
            check(pchie_anchor_log_load(&lg, adir, &err), "anchor: log loads");
            pchie_anchor_record a;
            pchie_anchor_record_init(&a);
            a.run_id = strdup("c1-run-life");
            a.label = strdup("Scratch");
            a.weights_sha256 = strdup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
            a.chain_head_sha256 = strdup(head_hex);
            a.chain_length = 6;
            a.prev_anchor_sha256 = strdup("0000000000000000000000000000000000000000000000000000000000000000");
            a.emitted_utc = strdup("2026-12-22T00:00:00Z");
            pchie_buf can;
            pchie_buf_init(&can);
            (void)pchie_anchor_canonical(&a, &can);
            (void)pchie_buf_printf(&can, "\n");
            pathf(p, sizeof p, adir, "anchors.log");
            int appended = pchie_anchor_durable_append(p, (const char *)can.data, can.len, &err);
            pchie_buf_free(&can);
            pchie_anchor_record_free(&a);
            pchie_anchor_log_free(&lg);
            check(appended, "anchor: record carrying the receipt's terminal head appended");
            check(pchie_anchor_log_load(&lg, adir, &err) && lg.n == 1, "anchor: log holds the record");
            pchie_sth sth;
            int made = pchie_anchor_make_sth(&lg, lg.n, &sth, &err);
            check(made && sth.tree_size == 1, "anchor: STH issued over the record");
            if (made) pchie_sth_free(&sth);
            pchie_anchor_record rec0;
            pchie_anchor_record_init(&rec0);
            int parsed = lg.n == 1 && pchie_anchor_record_parse(lg.recs[0], &rec0, &err);
            check(parsed && strcmp(rec0.chain_head_sha256, head_hex) == 0,
                  "anchor: the anchored chain head equals the receipt's TERMINAL_JOURNAL_HEAD (C1-A05)");
            if (parsed) pchie_anchor_record_free(&rec0);
            pchie_anchor_log_free(&lg);
        }
    }

    /* ================= B. Interrupted publication ================= */
    {
        char base[1200], root[1200], orphan[1200], p[1200];
        fresh_base(base, sizeof base, "orphan");
        pathf(root, sizeof root, base, "pub");
        pchie_anchor_mkdir_p(root);
        pathf(orphan, sizeof orphan, root, ".staging-run-x-deadbeef");
        pchie_anchor_mkdir_p(orphan);
        pathf(p, sizeof p, orphan, "manifest.pcmf");
        write_file(p, "half staged, never verified");
        check(pchie_bundle_orphaned_staging(root) == 1, "publication: an interrupted staging directory is counted as orphaned");
        char cur[256];
        check(!pchie_bundle_read_current(root, cur, sizeof cur, &err),
              "publication: an orphaned staging directory is never resolvable as current");
        run_out ro;
        check(run_session(base, "c1-run-orphan", &key_a, &pol, 0, NULL, NULL, NULL, &ro) && ro.closed &&
                  pchie_bundle_publish_generation(root, ro.src, "run-x", &pol, "PCRC-BUNDLE/1",
                                                  NULL, 0, false, NULL, &err),
              "publication: a real publication succeeds alongside the orphan");
        check(pchie_bundle_orphaned_staging(root) == 1 &&
                  pchie_bundle_read_current(root, cur, sizeof cur, &err) && strcmp(cur, "run-x") == 0,
              "publication: the orphan remains reported and CURRENT resolves to the real generation");
    }

    /* ================= D. Dirty-tree enforcement ================= */
    {
        char base[1200], root[1200], diff_path[1200];
        fresh_base(base, sizeof base, "dirty");
        pathf(root, sizeof root, base, "pub");
        pathf(diff_path, sizeof diff_path, base, "changes.patch");
        write_file(diff_path, "diff --git a/src/core/example.c b/src/core/example.c\n+one changed line\n");
        run_out ro;
        check(!run_session(base, "c1-run-dirty-nodiff", &key_a, &pol, 1, NULL, NULL, NULL, &ro),
              "dirty: a dirty-tree run without a source diff cannot close");
        check(run_session(base, "c1-run-dirty", &key_a, &pol, 1, diff_path, NULL, NULL, &ro) && ro.closed,
              "dirty: a dirty-tree run with a source diff closes");
        pchie_publish_report rep;
        check(pchie_bundle_publish_generation(root, ro.src, "run-dirty", &pol, "PCRC-BUNDLE/1",
                                              NULL, 0, false, &rep, &err) &&
                  strcmp(rep.verify.verdict, "PASS") == 0,
              "dirty: the generation carrying source-diff.patch verifies PASS");
        char dp[1200];
        pathf(dp, sizeof dp, rep.generation_dir, "source-diff.patch");
        uint8_t *db = NULL;
        size_t dn = 0;
        check(read_bytes(dp, &db, &dn) && dn > 4, "dirty: published source-diff.patch is readable");
        if (db) { db[4] ^= 1; write_bytes(dp, db, dn); free(db); }
        pchie_verify_result vr;
        check(pchie_verify_bundle(rep.generation_dir, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && vr.evaluation == PCHIE_VC_FAIL,
              "dirty: a tampered source-diff.patch is detected at evaluation");
        char base2[1200];
        fresh_base(base2, sizeof base2, "clean");
        check(!run_session(base2, "c1-run-clean-withdiff", &key_a, &pol, 0, diff_path, NULL, NULL, &ro),
              "dirty: a source diff supplied for a clean-tree run is refused at close");
    }

    /* ================= E. Decision order ================= */
    {
        uint64_t seeds[3] = {11, 22, 33};
        uint64_t perm[3] = {22, 11, 33};
        pchie_promotion_evidence ev;
        char faults[512], reason[512];
        memset(&ev, 0, sizeof ev);
        ev.provenance_complete = 1; ev.inputs_valid = 1; ev.profile_compatible = 1; ev.reset_ok = 1;
        ev.expected_seed_count = 3; ev.expected_seed_ids = seeds;
        ev.evaluated_seed_count = 3; ev.evaluated_seed_ids = seeds;
        ev.metrics_finite = 1; ev.same_weight_replay_ok = 1;
        ev.weights_identical = 0; ev.behavior_identical_verified = 0;
        ev.evidence_sufficient = 1; ev.gate_metric = 10.0; ev.gate_threshold = 9.0;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_ELIGIBLE,
              "order: sound evaluation, changed weights, metric meets threshold is ELIGIBLE");
        ev.gate_metric = 8.0;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_REJECT,
              "order: metric below threshold is REJECT");
        ev.gate_metric = 10.0; ev.evidence_sufficient = 0;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_DEFER,
              "order: insufficient evidence is DEFER, never a manufactured gate decision");
        ev.evidence_sufficient = 1; ev.weights_identical = 1; ev.behavior_identical_verified = 1;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_NO_CHANGE,
              "order: identical weights with verified identical behavior is NO_CHANGE");
        ev.behavior_identical_verified = 0;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_EVAL_FAULT,
              "order: identical weights without verified behavior is EVAL_FAULT, not NO_CHANGE");
        ev.behavior_identical_verified = 1; ev.same_weight_replay_ok = 0;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_EVAL_FAULT,
              "order: identical weights with a forced evaluator mismatch is EVAL_FAULT (D-08 twin)");
        ev.same_weight_replay_ok = 1; ev.weights_identical = 0; ev.behavior_identical_verified = 0;
        ev.expected_seed_count = 0; ev.expected_seed_ids = NULL;
        ev.evaluated_seed_count = 0; ev.evaluated_seed_ids = NULL;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_EVAL_FAULT,
              "order: two empty seed banks are EVAL_FAULT, never an equality (D-08 twin)");
        ev.expected_seed_count = 3; ev.expected_seed_ids = seeds;
        ev.evaluated_seed_count = 3; ev.evaluated_seed_ids = perm;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_EVAL_FAULT,
              "order: a permuted seed bank is EVAL_FAULT (order matters)");
        ev.evaluated_seed_ids = seeds; ev.gate_metric = NAN;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_EVAL_FAULT,
              "order: a nonfinite metric is EVAL_FAULT");
        ev.gate_metric = 10.0; ev.reset_ok = 0;
        check(pchie_promotion_evaluate(&ev, faults, sizeof faults, reason, sizeof reason) == PCHIE_PROMO_EVAL_FAULT,
              "order: a failed environment reset is EVAL_FAULT");
    }

    /* ================= F. Promotion commit ================= */
    {
        char base[1200], root[1200];
        fresh_base(base, sizeof base, "promo");
        pathf(root, sizeof root, base, "pub");
        uint8_t parent[32], candidate[32];
        memset(parent, 0xA0, 32);
        memset(candidate, 0xC0, 32);
        run_out ro;
        check(run_session(base, "c1-run-promo", &key_a, &pol, 0, NULL, parent, candidate, &ro) && ro.closed,
              "commit: candidate run with bound parent and candidate digests closes");
        pchie_promotion_request req;
        memset(&req, 0, sizeof req);
        req.verdict = PCHIE_PROMO_ELIGIBLE;
        memcpy(req.expected_parent_sha256, parent, 32);
        memcpy(req.candidate_sha256, candidate, 32);
        req.trust_policy_id = "c1-test-policy";
        req.generation_id = "promo-1";
        pub_ctx pc = {root, ro.src, "promo-1", &pol, 0};
        pchie_promotion_commit_report rep;
        check(pchie_promotion_commit(&req, ro.src, &pol, "PCRC-BUNDLE/1", NULL, 0, false,
                                     parent, publish_cb, &pc, &rep, &err) == PCHIE_PROMO_KEEP &&
                  pc.calls == 1 && rep.publish_succeeded,
              "commit: ELIGIBLE becomes KEEP only after durable publication");
        /* Stale incumbent: refused before publishing. */
        uint8_t other[32];
        memset(other, 0xB0, 32);
        req.generation_id = "promo-2";
        pub_ctx pc2 = {root, ro.src, "promo-2", &pol, 0};
        check(pchie_promotion_commit(&req, ro.src, &pol, "PCRC-BUNDLE/1", NULL, 0, false,
                                     other, publish_cb, &pc2, &rep, &err) == PCHIE_PROMO_ELIGIBLE &&
                  pc2.calls == 0,
              "commit: a stale incumbent blocks the promotion and nothing is published");
        /* Tampered bundle: EVAL_FAULT, publish never called. */
        char rp[1200];
        pathf(rp, sizeof rp, ro.src, "result.bin");
        uint8_t *rb = NULL;
        size_t rn = 0;
        check(read_bytes(rp, &rb, &rn) && rn > 0, "commit: candidate result readable for tampering");
        if (rb) { rb[0] ^= 1; write_bytes(rp, rb, rn); free(rb); }
        pub_ctx pc3 = {root, ro.src, "promo-3", &pol, 0};
        check(pchie_promotion_commit(&req, ro.src, &pol, "PCRC-BUNDLE/1", NULL, 0, false,
                                     parent, publish_cb, &pc3, &rep, &err) == PCHIE_PROMO_EVAL_FAULT &&
                  pc3.calls == 0,
              "commit: a tampered candidate bundle is EVAL_FAULT and is never published");
        /* NO_CHANGE path: the decision record is published durably too. */
        char base2[1200], root2[1200];
        fresh_base(base2, sizeof base2, "nochange");
        pathf(root2, sizeof root2, base2, "pub");
        run_out ro2;
        check(run_session(base2, "c1-run-nochange", &key_a, &pol, 0, NULL, parent, candidate, &ro2) && ro2.closed,
              "commit: no-change run closes");
        pchie_promotion_request req2 = req;
        req2.verdict = PCHIE_PROMO_NO_CHANGE;
        req2.generation_id = "nochange-1";
        pub_ctx pc4 = {root2, ro2.src, "nochange-1", &pol, 0};
        check(pchie_promotion_commit(&req2, ro2.src, &pol, "PCRC-BUNDLE/1", NULL, 0, false,
                                     parent, publish_cb, &pc4, &rep, &err) == PCHIE_PROMO_NO_CHANGE &&
                  pc4.calls == 1 && rep.publish_succeeded,
              "commit: NO_CHANGE is final only after its record is published durably");
    }

    /* ================= G. Key lifecycle (C1-A04) ================= */
    {
        char base[1200], root[1200];
        fresh_base(base, sizeof base, "keys");
        pathf(root, sizeof root, base, "pub");
        run_out ro;
        check(run_session(base, "c1-run-keys", &key_a, &pol, 0, NULL, NULL, NULL, &ro) && ro.closed,
              "lifecycle: run signed under policy v1 (key A)");
        check(pchie_bundle_publish_generation(root, ro.src, "keys-1", &pol, "PCRC-BUNDLE/1",
                                              NULL, 0, false, NULL, &err),
              "lifecycle: generation published under policy v1");
        /* Rotation: v2 adds key B, keeps A. The receipt binds the digest of
         * the policy it was signed under, so historical verification uses
         * the archived policy version the digest identifies: under v1 the
         * pre-rotation receipt still verifies; under v2 the same receipt is
         * refused on the digest binding, which is what tells the operator
         * they are holding the wrong policy version for it. */
        char pol2_text[4096];
        make_policy_text(pol2_text, sizeof pol2_text, &key_a, "active", &key_b, NULL);
        pchie_trust_policy pol2;
        check(pchie_trust_policy_parse(pol2_text, &pol2, &err), "lifecycle: rotated policy v2 parses");
        char gdir[1200];
        pathf(gdir, sizeof gdir, root, "generations/keys-1");
        pchie_verify_result vr;
        check(pchie_verify_bundle(gdir, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "PASS") == 0,
              "lifecycle: a receipt signed before rotation verifies under its archived policy version (historical verification)");
        check(pchie_verify_bundle(gdir, &pol2, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && vr.authorization == PCHIE_VC_FAIL &&
                  strstr(vr.detail, "digest") != NULL,
              "lifecycle: under the rotated policy the same receipt fails on the policy digest binding, naming the version mismatch");
        /* New work under the new key verifies under v2, not under v1. */
        char base2[1200], root2[1200];
        fresh_base(base2, sizeof base2, "keys2");
        pathf(root2, sizeof root2, base2, "pub");
        run_out ro2;
        check(run_session(base2, "c1-run-keys2", &key_b, &pol2, 0, NULL, NULL, NULL, &ro2) && ro2.closed &&
                  pchie_bundle_publish_generation(root2, ro2.src, "keys-2", &pol2, "PCRC-BUNDLE/1",
                                                  NULL, 0, false, NULL, &err),
              "lifecycle: run signed by the rotated-in key B publishes under v2");
        char gdir2[1200];
        pathf(gdir2, sizeof gdir2, root2, "generations/keys-2");
        check(pchie_verify_bundle(gdir2, &pol, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && vr.authorization == PCHIE_VC_FAIL,
              "lifecycle: key B is unknown under policy v1 (authorization fails)");
        /* Revocation: v3 revokes A. A's historical receipt now fails
         * authorization, as the policy intends. */
        char pol3_text[4096];
        make_policy_text(pol3_text, sizeof pol3_text, &key_a, "revoked", &key_b, NULL);
        pchie_trust_policy pol3;
        check(pchie_trust_policy_parse(pol3_text, &pol3, &err), "lifecycle: policy v3 with A revoked parses");
        check(pchie_verify_bundle(gdir, &pol3, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && vr.authorization == PCHIE_VC_FAIL && vr.exit_code == 3,
              "lifecycle: a revoked signer's receipt fails authorization");
        /* Altered policy, same id: the digest binding catches what the id
         * alone would have waved through. */
        char pol4_text[4096];
        make_policy_text(pol4_text, sizeof pol4_text, &key_a, "active", NULL, "engine");
        pchie_trust_policy pol4;
        check(pchie_trust_policy_parse(pol4_text, &pol4, &err), "lifecycle: altered policy with the same id parses");
        check(pchie_verify_bundle(gdir, &pol4, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
                  strcmp(vr.verdict, "FAIL") == 0 && vr.authorization == PCHIE_VC_FAIL,
              "lifecycle: an altered policy under the same id fails the digest binding (not just the role rule)");
        pchie_trust_policy_free(&pol2);
        pchie_trust_policy_free(&pol3);
        pchie_trust_policy_free(&pol4);
        /* Interrupted persistence: truncated key and torn policy files fail
         * cleanly, never partially. */
        char base3[1200], kf[1200], pf[1200];
        fresh_base(base3, sizeof base3, "torn");
        pathf(kf, sizeof kf, base3, "key.bin");
        check(pchie_ed_key_write(kf, &key_a, "producer", &err), "lifecycle: key file written for the tear test");
        uint8_t *kb = NULL;
        size_t kn = 0;
        check(read_bytes(kf, &kb, &kn) && kn > 16, "lifecycle: key file readable");
        if (kb) { write_bytes(kf, kb, kn / 2); free(kb); }
        pchie_ed_key torn;
        char krole[64] = "";
        check(!pchie_ed_key_read(kf, &torn, krole, sizeof krole, &err),
              "lifecycle: a truncated key file is refused cleanly");
        pathf(pf, sizeof pf, base3, "policy.txt");
        write_file(pf, pol_text);
        uint8_t *pb = NULL;
        size_t pn = 0;
        check(read_bytes(pf, &pb, &pn) && pn > 40, "lifecycle: policy file readable");
        if (pb) { write_bytes(pf, pb, pn - 13); free(pb); }
        pchie_trust_policy tornpol;
        check(!pchie_trust_policy_read_file(pf, &tornpol, &err),
              "lifecycle: a torn trust policy file is refused cleanly");
    }

    pchie_trust_policy_free(&pol);
    pchie_ed_key_free(&key_a);
    pchie_ed_key_free(&key_b);
    printf("C1 INTEGRATION: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
