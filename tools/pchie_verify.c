/* Bolt PCHIE (C port) - P2 offline bundle verifier (schema PCRC/1).
 *
 *   pchie_verify --bundle DIR --trust POLICY --require PROFILE --json
 *                [--journal-salt-file FILE] [--legacy] [--current-trust POLICY]
 *
 * --trust names the ARCHIVED policy the receipt was signed under (historical
 * verification). --current-trust (C1-R03) additionally names the CURRENT policy:
 * present-day authorization is then judged under it alone, and a key it revokes
 * or removes fails authorization even when historical verification passes.
 *
 * Verifies a published bundle: manifest integrity (P1), journal binding and
 * replay, and the receipt's Ed25519 signature under the trust policy. The
 * seven checks (structure, completeness, authorization, authenticity,
 * inner-chain coverage, replay, evaluation) are reported separately; a
 * secret-dependent check that cannot be performed with what the verifier was
 * given reports UNVERIFIED. Exit codes (docs/Receipt-Schema-v1.md, Section 5):
 * 0 pass, 2 invalid evidence, 3 untrusted identity, 4 incomplete evidence,
 * 5 unsupported profile, 6 usage or verifier I/O error.
 *
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/receipt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *argval(int argc, char **argv, const char *name) {
    for (int i = 1; i + 1 < argc; ++i)
        if (strcmp(argv[i], name) == 0) return argv[i + 1];
    return NULL;
}
static bool argflag(int argc, char **argv, const char *name) {
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], name) == 0) return true;
    return false;
}
static const char *vc_name(pchie_vcheck v) {
    switch (v) {
        case PCHIE_VC_PASS: return "PASS";
        case PCHIE_VC_FAIL: return "FAIL";
        case PCHIE_VC_UNVERIFIED: return "UNVERIFIED";
        default: return "NOT_APPLICABLE";
    }
}
static void json_escape(FILE *f, const char *s) {
    for (const char *p = s; p && *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
}

int main(int argc, char **argv) {
    const char *bundle = argval(argc, argv, "--bundle");
    const char *trust = argval(argc, argv, "--trust");
    const char *cur_trust = argval(argc, argv, "--current-trust");
    const char *profile = argval(argc, argv, "--require");
    const char *saltf = argval(argc, argv, "--journal-salt-file");
    bool json = argflag(argc, argv, "--json");
    bool legacy = argflag(argc, argv, "--legacy");
    if (!bundle || !trust || !profile) {
        fprintf(stderr, "usage: pchie_verify --bundle DIR --trust POLICY --require PROFILE [--json] [--journal-salt-file FILE] [--legacy] [--current-trust POLICY]\n");
        return 6;
    }
    const char *err = "";
    pchie_trust_policy pol;
    if (!pchie_trust_policy_read_file(trust, &pol, &err)) {
        fprintf(stderr, "pchie_verify: trust policy: %s\n", err);
        return 6;
    }
    pchie_trust_policy curpol;
    bool have_cur = false;
    if (cur_trust) {
        if (!pchie_trust_policy_read_file(cur_trust, &curpol, &err)) {
            fprintf(stderr, "pchie_verify: current trust policy: %s\n", err);
            pchie_trust_policy_free(&pol);
            return 6;
        }
        have_cur = true;
    }
    uint8_t salt[64]; size_t salt_len = 0; bool have_salt = false;
    if (saltf) {
        FILE *f = fopen(saltf, "rb");
        if (!f) { fprintf(stderr, "pchie_verify: cannot read journal salt file\n"); pchie_trust_policy_free(&pol); return 6; }
        salt_len = fread(salt, 1, 64, f);
        bool bad = ferror(f) != 0 || salt_len == 0 || !feof(f);
        fclose(f);
        if (bad) { fprintf(stderr, "pchie_verify: journal salt file empty or too large\n"); pchie_trust_policy_free(&pol); return 6; }
        have_salt = true;
    }
    pchie_verify_result res;
    if (!pchie_verify_bundle2(bundle, &pol, have_cur ? &curpol : NULL, profile, salt, salt_len, have_salt,
                              legacy, &res, &err)) {
        fprintf(stderr, "pchie_verify: %s\n", err);
        if (have_cur) pchie_trust_policy_free(&curpol);
        pchie_trust_policy_free(&pol);
        return 6;
    }
    if (json) {
        printf("{\n");
        printf("  \"bundle\": \""); json_escape(stdout, bundle); printf("\",\n");
        printf("  \"profile\": \""); json_escape(stdout, profile); printf("\",\n");
        printf("  \"trust_policy_id\": \""); json_escape(stdout, pol.policy_id); printf("\",\n");
        printf("  \"verdict\": \"%s\",\n", res.verdict);
        printf("  \"exit_code\": %d,\n", res.exit_code);
        printf("  \"checks\": {\n");
        printf("    \"structure\": \"%s\",\n", vc_name(res.structure));
        printf("    \"completeness\": \"%s\",\n", vc_name(res.completeness));
        printf("    \"authorization\": \"%s\",\n", vc_name(res.authorization));
        printf("    \"historical_authorization\": \"%s\",\n", vc_name(res.historical_authorization));
        printf("    \"current_authorization\": \"%s\",\n", vc_name(res.current_authorization));
        printf("    \"authenticity\": \"%s\",\n", vc_name(res.authenticity));
        printf("    \"inner_chain_coverage\": \"%s\",\n", vc_name(res.inner_chain));
        printf("    \"replay\": \"%s\",\n", vc_name(res.replay));
        printf("    \"evaluation\": \"%s\"\n", vc_name(res.evaluation));
        printf("  },\n");
        printf("  \"levels\": {\n");
        printf("    \"authenticity\": \"%s\",\n", vc_name(res.level_authenticity));
        printf("    \"evidence_integrity\": \"%s\",\n", vc_name(res.level_integrity));
        printf("    \"execution_reproducibility\": \"%s\",\n", vc_name(res.level_reproducibility));
        printf("    \"scientific_validity\": \"%s\"\n", vc_name(res.level_scientific));
        printf("  },\n");
        printf("  \"trust_policy_digest\": ");
        if (res.trust_policy_digest[0]) printf("\"%s\"", res.trust_policy_digest); else printf("null");
        printf(",\n");
        printf("  \"timestamp_caveat\": ");
        if (res.timestamp_caveat[0]) { printf("\""); json_escape(stdout, res.timestamp_caveat); printf("\""); } else printf("null");
        printf(",\n");
        printf("  \"first_failed_check\": ");
        if (res.first_failed[0]) { printf("\""); json_escape(stdout, res.first_failed); printf("\""); } else printf("null");
        printf(",\n  \"first_failed_record\": ");
        if (res.first_failed_record >= 0) printf("%ld", res.first_failed_record); else printf("null");
        printf(",\n  \"detail\": \""); json_escape(stdout, res.detail); printf("\",\n");
        printf("  \"manifest_full_digest\": \"%s\",\n", res.manifest_full_digest);
        printf("  \"receipt_digest\": \"%s\",\n", res.receipt_digest);
        printf("  \"terminal_head\": \"%s\",\n", res.terminal_head);
        printf("  \"record_count\": %llu,\n", (unsigned long long)res.record_count);
        printf("  \"key_id\": \"%s\",\n", res.key_id);
        printf("  \"signer_role\": \"%s\"\n", res.signer_role);
        printf("}\n");
    } else {
        printf("verdict: %s (exit %d)\n", res.verdict, res.exit_code);
        printf("profile: %s\n", profile);
        printf("trust_policy_id: %s\n", pol.policy_id);
        printf("structure: %s\n", vc_name(res.structure));
        printf("completeness: %s\n", vc_name(res.completeness));
        printf("authorization: %s\n", vc_name(res.authorization));
        printf("historical_authorization: %s (under the archived policy the receipt was signed under)\n",
               vc_name(res.historical_authorization));
        printf("current_authorization: %s (under the current policy, when one was supplied)\n",
               vc_name(res.current_authorization));
        printf("authenticity: %s\n", vc_name(res.authenticity));
        printf("inner_chain_coverage: %s\n", vc_name(res.inner_chain));
        printf("replay: %s\n", vc_name(res.replay));
        printf("evaluation: %s\n", vc_name(res.evaluation));
        if (res.first_failed[0]) printf("first_failed_check: %s\n", res.first_failed);
        if (res.first_failed_record >= 0) printf("first_failed_record: %ld\n", res.first_failed_record);
        printf("detail: %s\n", res.detail);
        printf("manifest_full_digest: %s\n", res.manifest_full_digest);
        printf("receipt_digest: %s\n", res.receipt_digest);
        printf("terminal_head: %s\n", res.terminal_head);
        printf("record_count: %llu\n", (unsigned long long)res.record_count);
        printf("key_id: %s\n", res.key_id);
        printf("signer_role: %s\n", res.signer_role);
        printf("trust_policy_digest: %s\n", res.trust_policy_digest[0] ? res.trust_policy_digest : "(none bound)");
        printf("levels:\n");
        printf("  authenticity: %s (an authorized key signed this receipt)\n", vc_name(res.level_authenticity));
        printf("  evidence_integrity: %s (the supplied artifacts match the signed record)\n", vc_name(res.level_integrity));
        printf("  execution_reproducibility: %s (this tool does not re-execute the experiment; an independent rerun "
               "under the manifest's declared configuration is required)\n",
               vc_name(res.level_reproducibility));
        printf("  scientific_validity: %s (no signature or chain check establishes that the reported conclusions are "
               "supported; that is the evaluator's judgment)\n",
               vc_name(res.level_scientific));
        if (res.timestamp_caveat[0]) printf("timestamp_caveat: %s\n", res.timestamp_caveat);
    }
    if (have_cur) pchie_trust_policy_free(&curpol);
    pchie_trust_policy_free(&pol);
    return res.exit_code;
}
