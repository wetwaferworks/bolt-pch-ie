/* Bolt PCHIE (C port) - reasoning-layer flags (see pchie_c/rl_flags.h). Original implementation: Cortana. */
#include "pchie_c/rl_flags.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RL_Q20 (1 << 20)

pchie_rl_flags pchie_rl_official_defaults(void) {
    pchie_rl_flags f;
    memset(&f, 0, sizeof f);
    f.fork_horizon = 2;
    return f;
}
bool pchie_rl_any_on(const pchie_rl_flags *f) {
    return f->puct_model || f->puct_prior != PCHIE_PRIOR_CURRENT || f->puct_value != PCHIE_VALUE_ORACLE || f->qbp ||
           f->qbp_write || f->fork_score || f->belief || f->vision_only || f->options || f->symbolic_peer ||
           f->symbolic_weight_q20 != 0 || f->verifier;
}
int pchie_rl_identity_line(const pchie_rl_flags *f, char *out, size_t cap) {
    return snprintf(out, cap,
                    "puct_model=%d puct_prior=%s puct_value=%s qbp=%d qbp_write=%d qbp_min_truth=%s fork_score=%d "
                    "fork_horizon=%u fork_budget=%u belief=%d vision_only=%d options=%d options_set=%s symbolic_peer=%d "
                    "symbolic_weight_q20=%d verifier=%d verifier_mode=%s",
                    f->puct_model ? 1 : 0, f->puct_prior == PCHIE_PRIOR_MODEL ? "model" : "current",
                    f->puct_value == PCHIE_VALUE_MODEL ? "model" : f->puct_value == PCHIE_VALUE_NULL ? "null" : "oracle",
                    f->qbp ? 1 : 0, f->qbp_write ? 1 : 0, f->qbp_min_truth == PCHIE_MIN_TRUTH_HUMAN ? "human" : "sim",
                    f->fork_score ? 1 : 0, (unsigned)f->fork_horizon, (unsigned)f->fork_budget, f->belief ? 1 : 0,
                    f->vision_only ? 1 : 0, f->options ? 1 : 0, f->options_set, f->symbolic_peer ? 1 : 0,
                    (int)f->symbolic_weight_q20, f->verifier ? 1 : 0,
                    f->verifier_mode == PCHIE_VERIFIER_ENFORCE ? "enforce" : "record");
}
bool pchie_rl_official_runner_clean(const pchie_rl_flags *f) {
    const pchie_rl_flags d = pchie_rl_official_defaults();
    char a[1024], b[1024];
    pchie_rl_identity_line(f, a, sizeof a);
    pchie_rl_identity_line(&d, b, sizeof b);
    return strcmp(a, b) == 0 && !pchie_rl_any_on(f);
}
static bool starts_with(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }
static const char *take_eq(const char *a, const char *key) {
    const size_t n = strlen(key);
    return strncmp(a, key, n) == 0 && a[n] == '=' ? a + n + 1 : NULL;
}
#define FAIL(msg) do { r.ok = false; snprintf(r.err, sizeof r.err, "%s", msg); return r; } while (0)
pchie_rl_parse_result pchie_rl_parse_args(const char *const *args, size_t n) {
    pchie_rl_parse_result r;
    memset(&r, 0, sizeof r);
    r.flags = pchie_rl_official_defaults();
    r.ok = true;
    for (size_t i = 0; i < n; ++i) {
        const char *a = args[i], *val;
        if (!starts_with(a, "--rl-")) continue;
        if (strcmp(a, "--rl-puct-model") == 0) {
            r.flags.puct_model = true; r.flags.puct_prior = PCHIE_PRIOR_MODEL; r.flags.puct_value = PCHIE_VALUE_MODEL;
        } else if ((val = take_eq(a, "--rl-puct-prior")) != NULL) {
            if (strcmp(val, "model") == 0) r.flags.puct_prior = PCHIE_PRIOR_MODEL;
            else if (strcmp(val, "current") == 0) r.flags.puct_prior = PCHIE_PRIOR_CURRENT;
            else FAIL("bad --rl-puct-prior (want model|current)");
        } else if ((val = take_eq(a, "--rl-puct-value")) != NULL) {
            if (strcmp(val, "model") == 0) r.flags.puct_value = PCHIE_VALUE_MODEL;
            else if (strcmp(val, "oracle") == 0) r.flags.puct_value = PCHIE_VALUE_ORACLE;
            else if (strcmp(val, "null") == 0) r.flags.puct_value = PCHIE_VALUE_NULL;
            else FAIL("bad --rl-puct-value (want model|oracle|null)");
        } else if (strcmp(a, "--rl-qbp") == 0) {
            r.flags.qbp = true;
        } else if (strcmp(a, "--rl-qbp-write") == 0) {
            r.flags.qbp_write = true;
        } else if ((val = take_eq(a, "--rl-qbp-min-truth")) != NULL) {
            if (strcmp(val, "sim") == 0) r.flags.qbp_min_truth = PCHIE_MIN_TRUTH_SIM;
            else if (strcmp(val, "human") == 0) r.flags.qbp_min_truth = PCHIE_MIN_TRUTH_HUMAN;
            else FAIL("bad --rl-qbp-min-truth (want sim|human)");
        } else if (strcmp(a, "--rl-fork-score") == 0) {
            r.flags.fork_score = true;
        } else if ((val = take_eq(a, "--rl-fork-horizon")) != NULL) {
            char *end = NULL;
            const unsigned long v = strtoul(val, &end, 10);
            if (!end || *end || v == 0 || v > 16) FAIL("bad --rl-fork-horizon");
            r.flags.fork_horizon = (uint32_t)v;
        } else if ((val = take_eq(a, "--rl-fork-budget")) != NULL) {
            char *end = NULL;
            const unsigned long v = strtoul(val, &end, 10);
            if (!end || *end || v > 1000000ul) FAIL("bad --rl-fork-budget");
            r.flags.fork_budget = (uint32_t)v;
        } else if (strcmp(a, "--rl-belief") == 0) {
            r.flags.belief = true;
        } else if (strcmp(a, "--rl-vision-only") == 0) {
            r.flags.vision_only = true; r.flags.belief = true;
        } else if (strcmp(a, "--rl-options") == 0) {
            r.flags.options = true;
        } else if ((val = take_eq(a, "--rl-options-set")) != NULL) {
            if (strlen(val) >= sizeof r.flags.options_set) FAIL("bad --rl-options-set (longer than 511 bytes)");
            memcpy(r.flags.options_set, val, strlen(val) + 1);
        } else if (strcmp(a, "--rl-symbolic-peer") == 0) {
            r.flags.symbolic_peer = true;
        } else if ((val = take_eq(a, "--rl-symbolic-weight")) != NULL) {
            char *end = NULL;
            const long v = strtol(val, &end, 10);
            if (!end || *end || v < 0 || v > RL_Q20) FAIL("bad --rl-symbolic-weight (Q20)");
            r.flags.symbolic_weight_q20 = (int32_t)v;
        } else if (strcmp(a, "--rl-verifier") == 0) {
            r.flags.verifier = true;
        } else if ((val = take_eq(a, "--rl-verifier-mode")) != NULL) {
            if (strcmp(val, "record") == 0) r.flags.verifier_mode = PCHIE_VERIFIER_RECORD;
            else if (strcmp(val, "enforce") == 0) r.flags.verifier_mode = PCHIE_VERIFIER_ENFORCE;
            else FAIL("bad --rl-verifier-mode (want record|enforce)");
        } else {
            r.ok = false;
            snprintf(r.err, sizeof r.err, "unknown reasoning-layer flag: %.600s", a);
            return r;
        }
    }
    return r;
}
pchie_rl_parse_result pchie_rl_parse_argv(int argc, char **argv) {
    const char *args[4096];
    size_t n = 0;
    for (int i = 1; i < argc && n < 4096; ++i) if (argv[i]) args[n++] = argv[i];
    if (argc > 4097) {
        pchie_rl_parse_result r;
        memset(&r, 0, sizeof r);
        r.flags = pchie_rl_official_defaults();
        r.ok = false;
        snprintf(r.err, sizeof r.err, "too many arguments (limit 4096)");
        return r;
    }
    return pchie_rl_parse_args(args, n);
}
bool pchie_rl_hooks_any_engaged(const pchie_rl_hooks *h) {
    return h->leaf_value_source || h->plan_memory || h->fork_score || h->option_specs || h->option_count ||
           h->proposal_source || h->verifier;
}
bool pchie_rl_flags_off_hooks_are_idle(const pchie_rl_flags *f, const pchie_rl_hooks *h) {
    return !pchie_rl_any_on(f) && pchie_rl_official_runner_clean(f) && !pchie_rl_hooks_any_engaged(h);
}
