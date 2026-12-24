/* Bolt PCHIE (C port) - C1 binding decision order. See
 * include/pchie_c/promotion.h for the contract. MIT License. */
#include "pchie_c/promotion.h"
#include "pchie_c/anchor.h" /* C1-R02: registry claim lock, durable write, mkdir */
#include "pchie_c/common.h" /* pchie_hex */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *pchie_promotion_verdict_name(pchie_promotion_verdict v) {
    switch (v) {
        case PCHIE_PROMO_EVAL_FAULT: return "EVAL_FAULT";
        case PCHIE_PROMO_NO_CHANGE: return "NO_CHANGE";
        case PCHIE_PROMO_REJECT: return "REJECT";
        case PCHIE_PROMO_DEFER: return "DEFER";
        case PCHIE_PROMO_ELIGIBLE: return "ELIGIBLE";
        case PCHIE_PROMO_KEEP: return "KEEP";
    }
    return "?";
}

static void append_reason(char *buf, size_t cap, const char *item) {
    if (!buf || cap == 0) return;
    size_t cur = strlen(buf);
    if (cur) {
        if (cur + 2 >= cap) return;
        snprintf(buf + cur, cap - cur, "; ");
        cur = strlen(buf);
    }
    snprintf(buf + cur, cap - cur, "%s", item);
}
static void set_reason(char *buf, size_t cap, const char *item) {
    if (!buf || cap == 0) return;
    snprintf(buf, cap, "%s", item);
}

pchie_promotion_verdict pchie_promotion_evaluate(const pchie_promotion_evidence *ev,
                                                 char *fault_reasons, size_t fault_cap,
                                                 char *reason, size_t reason_cap) {
    if (fault_reasons && fault_cap) fault_reasons[0] = 0;
    if (reason && reason_cap) reason[0] = 0;
    if (!ev) {
        append_reason(fault_reasons, fault_cap, "no evidence supplied");
        set_reason(reason, reason_cap, "EVAL_FAULT: no evidence supplied");
        return PCHIE_PROMO_EVAL_FAULT;
    }
    /* Step 1: EVAL_FAULT. Every condition is checked and recorded, so a
     * fault report names all of them, not just the first. */
    int faults = 0;
    if (!ev->provenance_complete) { append_reason(fault_reasons, fault_cap, "provenance incomplete"); ++faults; }
    if (!ev->inputs_valid) { append_reason(fault_reasons, fault_cap, "inputs invalid"); ++faults; }
    if (!ev->profile_compatible) { append_reason(fault_reasons, fault_cap, "profile incompatible"); ++faults; }
    if (!ev->reset_ok) { append_reason(fault_reasons, fault_cap, "environment reset failed"); ++faults; }
    if (ev->expected_seed_count == 0) {
        append_reason(fault_reasons, fault_cap, "expected seed bank is empty (an empty bank proves nothing)");
        ++faults;
    } else if (!ev->expected_seed_ids || !ev->evaluated_seed_ids) {
        /* Fix run 2026-12-22 (review L9): a nonzero expected count with a NULL id
         * array read as an all-zero bank and passed vacuously. It faults. */
        append_reason(fault_reasons, fault_cap, "seed bank id array is NULL with a nonzero expected count");
        ++faults;
    } else if (ev->evaluated_seed_count != ev->expected_seed_count) {
        append_reason(fault_reasons, fault_cap, "evaluated seed count differs from the expected bank");
        ++faults;
    } else {
        for (size_t i = 0; i < ev->expected_seed_count; ++i) {
            uint64_t want = ev->expected_seed_ids ? ev->expected_seed_ids[i] : 0;
            uint64_t got = ev->evaluated_seed_ids ? ev->evaluated_seed_ids[i] : 0;
            if (want != got) {
                append_reason(fault_reasons, fault_cap, "evaluated seed bank differs from the expected bank (order matters)");
                ++faults;
                break;
            }
        }
    }
    if (!ev->metrics_finite || !isfinite(ev->gate_metric) || !isfinite(ev->gate_threshold)) {
        append_reason(fault_reasons, fault_cap, "nonfinite metric");
        ++faults;
    }
    if (!ev->same_weight_replay_ok) {
        append_reason(fault_reasons, fault_cap, "same-weight replay did not reproduce");
        ++faults;
    }
    if (ev->weights_identical && !ev->behavior_identical_verified) {
        append_reason(fault_reasons, fault_cap,
                      "weights identical but identical behavior was not verified (NO_CHANGE cannot be established)");
        ++faults;
    }
    if (faults) {
        if (reason && reason_cap)
            snprintf(reason, reason_cap, "EVAL_FAULT: %s", fault_reasons ? fault_reasons : "evaluation fault");
        return PCHIE_PROMO_EVAL_FAULT;
    }
    /* Step 2: NO_CHANGE. */
    if (ev->weights_identical) {
        set_reason(reason, reason_cap, "NO_CHANGE: weights identical and identical behavior verified");
        return PCHIE_PROMO_NO_CHANGE;
    }
    /* Step 3: the gate. */
    if (!ev->evidence_sufficient) {
        set_reason(reason, reason_cap, "DEFER: evidence insufficient for a gate decision");
        return PCHIE_PROMO_DEFER;
    }
    if (ev->gate_metric >= ev->gate_threshold) {
        if (reason && reason_cap)
            snprintf(reason, reason_cap, "ELIGIBLE: metric %.6f meets threshold %.6f (KEEP requires durable publication)",
                     ev->gate_metric, ev->gate_threshold);
        return PCHIE_PROMO_ELIGIBLE;
    }
    if (reason && reason_cap)
        snprintf(reason, reason_cap, "REJECT: metric %.6f below threshold %.6f", ev->gate_metric, ev->gate_threshold);
    return PCHIE_PROMO_REJECT;
}

/* Shared by the snapshot commit and the transactional commit (C1-R02): the candidate
 * bundle must verify, and its own manifest must carry the exact parent, candidate, and
 * policy this authorization names. Returns 1 when bound, 0 when blocked (the caller's
 * verdict stands), -1 on an evaluation fault (the caller returns EVAL_FAULT). */
static int promotion_verify_and_bind(const pchie_promotion_request *req, const char *bundle_dir,
                                     const pchie_trust_policy *pol, const char *profile,
                                     const uint8_t *salt, size_t salt_len, bool have_salt,
                                     pchie_promotion_commit_report *rep, const char **err) {
    pchie_verify_result vr;
    if (!pchie_verify_bundle(bundle_dir, pol, profile, salt, salt_len, have_salt, false, &vr, err)) {
        if (rep) snprintf(rep->detail, sizeof rep->detail, "blocked: candidate bundle could not be verified");
        return -1;
    }
    if (strcmp(vr.verdict, "PASS") != 0) {
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "blocked: candidate bundle verification is %s (%.400s)", vr.verdict, vr.detail);
        if (err) *err = "promotion: candidate bundle does not verify";
        return -1;
    }
    char mpath[1200];
    size_t dl = strlen(bundle_dir);
    snprintf(mpath, sizeof mpath, "%s%smanifest.pcmf", bundle_dir,
             (dl && bundle_dir[dl - 1] != '/') ? "/" : "");
    pchie_manifest m;
    const char *merr = "";
    if (!pchie_manifest_read_file(mpath, &m, &merr)) {
        if (rep) snprintf(rep->detail, sizeof rep->detail, "blocked: candidate manifest unreadable");
        if (err) *err = "promotion: candidate manifest unreadable";
        return -1;
    }
    const pchie_manifest_field *pf = pchie_manifest_get(&m, PCHIE_MF_LEARN_PARENT_SHA256);
    const pchie_manifest_field *cf = pchie_manifest_get(&m, PCHIE_MF_LEARN_CANDIDATE_SHA256);
    const char *pid = NULL;
    size_t pid_len = 0;
    bool have_pid = pchie_manifest_get_str(&m, PCHIE_MF_TRUST_POLICY_ID, &pid, &pid_len);
    bool bound = pf && pf->len == 32 && memcmp(pf->data, req->expected_parent_sha256, 32) == 0 &&
                 cf && cf->len == 32 && memcmp(cf->data, req->candidate_sha256, 32) == 0 &&
                 have_pid && req->trust_policy_id && strlen(req->trust_policy_id) == pid_len &&
                 memcmp(pid, req->trust_policy_id, pid_len) == 0 && pol &&
                 strcmp(pol->policy_id, req->trust_policy_id) == 0;
    pchie_manifest_free(&m);
    if (!bound) {
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "blocked: the authorization is not bound to this bundle's parent, candidate, and trust policy");
        if (err) *err = "promotion: authorization binding mismatch";
        return 0;
    }
    return 1;
}

pchie_promotion_verdict pchie_promotion_commit(const pchie_promotion_request *req,
                                               const char *bundle_dir, const pchie_trust_policy *pol,
                                               const char *profile, const uint8_t *salt, size_t salt_len,
                                               bool have_salt, const uint8_t incumbent_sha256[32],
                                               pchie_promotion_publish_fn publish, void *publish_ctx,
                                               pchie_promotion_commit_report *rep, const char **err) {
    if (rep) memset(rep, 0, sizeof *rep);
    if (!req || (req->verdict != PCHIE_PROMO_ELIGIBLE && req->verdict != PCHIE_PROMO_NO_CHANGE)) {
        if (err) *err = "promotion: commit requires an ELIGIBLE or NO_CHANGE verdict";
        return req ? req->verdict : PCHIE_PROMO_EVAL_FAULT;
    }
    if (!publish) {
        if (err) *err = "promotion: no publication step supplied";
        return req->verdict;
    }
    /* The incumbent must still be the parent this promotion was authorized
     * against; a stale request is refused before anything is published. */
    if (!incumbent_sha256 || memcmp(incumbent_sha256, req->expected_parent_sha256, 32) != 0) {
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "blocked: the live incumbent is not the expected parent (stale promotion request)");
        if (err) *err = "promotion: incumbent is not the expected parent";
        return req->verdict;
    }
    const int vb = promotion_verify_and_bind(req, bundle_dir, pol, profile, salt, salt_len, have_salt, rep, err);
    if (vb < 0) return PCHIE_PROMO_EVAL_FAULT;
    if (vb == 0) return req->verdict;
    /* Durable publication is the only road to KEEP. */
    const char *perr = "";
    if (rep) rep->publish_attempted = 1;
    if (!publish(publish_ctx, &perr)) {
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "blocked: durable publication failed (%s); the verdict stands unpublished", perr);
        if (err) *err = "promotion: durable publication failed";
        return req->verdict;
    }
    if (rep) {
        rep->publish_succeeded = 1;
        snprintf(rep->detail, sizeof rep->detail, "published durably as generation %s",
                 req->generation_id ? req->generation_id : "?");
    }
    return req->verdict == PCHIE_PROMO_ELIGIBLE ? PCHIE_PROMO_KEEP : PCHIE_PROMO_NO_CHANGE;
}

/* ---- C1-R02: the incumbent registry and the transactional commit ---- */
static void promo_join(char *out, size_t cap, const char *dir, const char *name) {
    const size_t dl = strlen(dir);
    snprintf(out, cap, "%s%s%s", dir, (dl && dir[dl - 1] != '/') ? "/" : "", name);
}
static int promo_hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
/* avail is the number of readable bytes at s (fix run 2026-12-22, review L2: the
 * unbounded form read past the caller's stack buffer when the weights key began
 * late in a near-full incumbent file). avail == 64 means the hex runs exactly to
 * the end of the readable data, whose following byte the caller guarantees is a
 * NUL (the load buffer is NUL-terminated at its read length). */
static bool promo_parse_hex32(const char *s, size_t avail, uint8_t out[32]) {
    if (avail < 64) return false;
    for (int i = 0; i < 32; ++i) {
        const int hi = promo_hexval(s[2 * i]), lo = promo_hexval(s[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return avail == 64 || s[64] == 0 || s[64] == '\n';
}
static bool incumbent_write(const char *dir, const uint8_t sha[32], const char *generation_id,
                            const char **err) {
    char path[1200];
    promo_join(path, sizeof path, dir, "incumbent.txt");
    char hex[65];
    pchie_hex(sha, 32, hex);
    char content[640];
    const int n = snprintf(content, sizeof content, "pchie-incumbent/1\nweights_sha256=%s\ngeneration=%s\n",
                           hex, generation_id ? generation_id : "");
    if (n < 0 || (size_t)n >= sizeof content) {
        if (err) *err = "promotion: incumbent record does not fit its buffer";
        return false;
    }
    return pchie_anchor_durable_write(path, content, (size_t)n, err);
}
bool pchie_incumbent_init(const char *dir, const uint8_t weights_sha256[32],
                          const char *generation_id, const char **err) {
    if (!dir || !weights_sha256) {
        if (err) *err = "promotion: bad incumbent registry arguments";
        return false;
    }
    if (!pchie_anchor_mkdir_p(dir)) {
        if (err) *err = "promotion: cannot create the incumbent registry directory";
        return false;
    }
    return incumbent_write(dir, weights_sha256, generation_id, err);
}
bool pchie_incumbent_load(const char *dir, uint8_t weights_sha256_out[32],
                          char *generation_out, size_t generation_cap, const char **err) {
    char path[1200];
    promo_join(path, sizeof path, dir, "incumbent.txt");
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) *err = "promotion: the incumbent registry is not initialized";
        return false;
    }
    char buf[1024];
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    const bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) {
        if (err) *err = "promotion: the incumbent registry cannot be read";
        return false;
    }
    buf[n] = 0;
    if (strncmp(buf, "pchie-incumbent/1\n", 18) != 0) {
        if (err) *err = "promotion: the incumbent registry is malformed";
        return false;
    }
    const char *wp = strstr(buf, "\nweights_sha256=");
    const char *gp = strstr(buf, "\ngeneration=");
    if (!wp || !promo_parse_hex32(wp + 16, (size_t)(buf + n - (wp + 16)), weights_sha256_out)) {
        if (err) *err = "promotion: the incumbent registry carries no valid weight digest";
        return false;
    }
    if (generation_out && generation_cap) {
        generation_out[0] = 0;
        if (gp) {
            const char *g = gp + 12;
            size_t gl = strcspn(g, "\r\n");
            if (gl >= generation_cap) gl = generation_cap - 1;
            memcpy(generation_out, g, gl);
            generation_out[gl] = 0;
        }
    }
    return true;
}

pchie_promotion_verdict pchie_promotion_commit_tx(const pchie_promotion_request *req,
                                                  const char *bundle_dir, const pchie_trust_policy *pol,
                                                  const char *profile, const uint8_t *salt, size_t salt_len,
                                                  bool have_salt, const char *incumbent_dir,
                                                  pchie_promotion_publish_fn publish, void *publish_ctx,
                                                  pchie_promotion_commit_report *rep, const char **err) {
    if (rep) memset(rep, 0, sizeof *rep);
    if (!req || (req->verdict != PCHIE_PROMO_ELIGIBLE && req->verdict != PCHIE_PROMO_NO_CHANGE)) {
        if (err) *err = "promotion: commit requires an ELIGIBLE or NO_CHANGE verdict";
        return req ? req->verdict : PCHIE_PROMO_EVAL_FAULT;
    }
    if (!publish) {
        if (err) *err = "promotion: no publication step supplied";
        return req->verdict;
    }
    if (!incumbent_dir || !incumbent_dir[0]) {
        if (err) *err = "promotion: no incumbent registry directory supplied (C1-R02)";
        return req->verdict;
    }
    /* The claim is the transaction boundary: parent check, verification, publication,
     * and the registry advance all happen while it is held, so the interleaving in
     * which two competing promotions both pass their parent check before either
     * commits cannot occur. A contender that finds the claim held is refused without
     * publishing anything. */
    char lock_path[1200];
    promo_join(lock_path, sizeof lock_path, incumbent_dir, "incumbent.lock");
    pchie_anchor_lock lk;
    char lerr[256] = "";
    if (!pchie_anchor_lock_acquire(&lk, lock_path, lerr, sizeof lerr)) {
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "blocked: the incumbent registry is held by another promotion transaction (%.300s); "
                          "nothing was published", lerr);
        if (err) *err = "promotion: incumbent registry is busy (C1-R02)";
        return req->verdict;
    }
    pchie_promotion_verdict out = req->verdict;
    uint8_t live[32];
    char live_gen[256] = "";
    if (!pchie_incumbent_load(incumbent_dir, live, live_gen, sizeof live_gen, err)) {
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "blocked: the incumbent registry cannot be read; nothing was published");
        pchie_anchor_lock_release(&lk);
        return out;
    }
    if (memcmp(live, req->expected_parent_sha256, 32) != 0) {
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "blocked: the live incumbent is not the expected parent (stale promotion request); "
                          "the candidate must be re-evaluated against the live incumbent");
        if (err) *err = "promotion: incumbent is not the expected parent";
        pchie_anchor_lock_release(&lk);
        return out;
    }
    const int vb = promotion_verify_and_bind(req, bundle_dir, pol, profile, salt, salt_len, have_salt, rep, err);
    if (vb <= 0) {
        pchie_anchor_lock_release(&lk);
        return vb < 0 ? PCHIE_PROMO_EVAL_FAULT : out;
    }
    const char *perr = "";
    if (rep) rep->publish_attempted = 1;
    if (!publish(publish_ctx, &perr)) {
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "blocked: durable publication failed (%s); the verdict stands unpublished", perr);
        if (err) *err = "promotion: durable publication failed";
        pchie_anchor_lock_release(&lk);
        return out;
    }
    if (rep) rep->publish_succeeded = 1;
    if (req->verdict == PCHIE_PROMO_ELIGIBLE) {
        const char *werr = "";
        if (!incumbent_write(incumbent_dir, req->candidate_sha256, req->generation_id, &werr)) {
            if (rep) snprintf(rep->detail, sizeof rep->detail,
                              "blocked: generation %s was published but the incumbent registry advance failed "
                              "(%.200s); the promotion is not final and the candidate must be re-evaluated",
                              req->generation_id ? req->generation_id : "?", werr);
            if (err) *err = "promotion: incumbent registry advance failed (C1-R02)";
            pchie_anchor_lock_release(&lk);
            return out;
        }
        if (rep) snprintf(rep->detail, sizeof rep->detail,
                          "published durably as generation %s; the incumbent registry advanced under the "
                          "promotion claim", req->generation_id ? req->generation_id : "?");
        pchie_anchor_lock_release(&lk);
        return PCHIE_PROMO_KEEP;
    }
    if (rep) snprintf(rep->detail, sizeof rep->detail,
                      "published durably as generation %s; the incumbent is unchanged (NO_CHANGE)",
                      req->generation_id ? req->generation_id : "?");
    pchie_anchor_lock_release(&lk);
    return PCHIE_PROMO_NO_CHANGE;
}
