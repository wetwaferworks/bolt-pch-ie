/* Port of pchie_rl_flags_test.cpp. */
#include "pchie_c/rl_flags.h"
#include <stdio.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) { printf("[RL-FLAGS] %-72s %s\n", what, ok ? "PASS" : "FAIL"); if (!ok) ++g_fail; }
#define PARSE(...) pchie_rl_parse_args((const char *const[]){__VA_ARGS__}, sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *))
int main(void) {
    const pchie_rl_flags d = pchie_rl_official_defaults();
    check(!pchie_rl_any_on(&d), "default flags: any_on() is false");
    check(pchie_rl_official_runner_clean(&d), "default flags pass official_runner_clean");
    const pchie_rl_flags od = pchie_rl_official_defaults();
    check(pchie_rl_official_runner_clean(&od), "official_defaults() is clean");
    char id0[1024], id1[1024];
    pchie_rl_identity_line(&d, id0, sizeof id0); pchie_rl_identity_line(&od, id1, sizeof id1);
    check(strcmp(id0, id1) == 0, "identity_line is stable for defaults");
    check(strstr(id0, "puct_model=0") != NULL, "identity_line records puct_model=0");
    check(strstr(id0, "verifier_mode=record") != NULL, "default verifier mode is record");
    check(strstr(id0, "qbp_min_truth=sim") != NULL, "proposed min-truth default is sim (still an open question)");
    const pchie_rl_parse_result empty = pchie_rl_parse_args(NULL, 0);
    check(empty.ok && pchie_rl_official_runner_clean(&empty.flags), "parse of no args is official-clean");
    const pchie_rl_parse_result ignored = PARSE("--budget=8", "maze.bin");
    check(ignored.ok && pchie_rl_official_runner_clean(&ignored.flags), "non --rl-* args are ignored");
    const pchie_rl_parse_result m = PARSE("--rl-puct-model");
    check(m.ok && m.flags.puct_model, "--rl-puct-model sets puct_model");
    check(m.flags.puct_prior == PCHIE_PRIOR_MODEL && m.flags.puct_value == PCHIE_VALUE_MODEL, "--rl-puct-model sets prior and value to model");
    check(pchie_rl_any_on(&m.flags) && !pchie_rl_official_runner_clean(&m.flags), "flags on fails official_runner_clean");
    const pchie_rl_parse_result v = PARSE("--rl-puct-value=null");
    check(v.ok && v.flags.puct_value == PCHIE_VALUE_NULL && !v.flags.puct_model, "--rl-puct-value=null is a standalone null control");
    const pchie_rl_parse_result vis = PARSE("--rl-vision-only");
    check(vis.ok && vis.flags.vision_only && vis.flags.belief, "--rl-vision-only implies --rl-belief");
    const pchie_rl_parse_result hz = PARSE("--rl-fork-score", "--rl-fork-horizon=3");
    check(hz.ok && hz.flags.fork_score && hz.flags.fork_horizon == 3, "--rl-fork-horizon=3");
    const pchie_rl_parse_result bad = PARSE("--rl-not-a-real-flag");
    check(!bad.ok && bad.err[0], "unknown --rl-* flag fails closed");
    const pchie_rl_parse_result badh = PARSE("--rl-fork-horizon=0");
    check(!badh.ok, "horizon 0 fails closed");
    const pchie_rl_parse_result all = PARSE("--rl-qbp", "--rl-qbp-write", "--rl-qbp-min-truth=human", "--rl-fork-score",
                                            "--rl-belief", "--rl-options", "--rl-options-set=corridor,turn,backout,probe",
                                            "--rl-symbolic-peer", "--rl-symbolic-weight=262144", "--rl-verifier",
                                            "--rl-verifier-mode=enforce");
    check(all.ok, "all documented flags parse");
    check(all.flags.qbp && all.flags.qbp_write && all.flags.qbp_min_truth == PCHIE_MIN_TRUTH_HUMAN, "L2 flags");
    check(strcmp(all.flags.options_set, "corridor,turn,backout,probe") == 0, "L5 options-set");
    check(all.flags.symbolic_weight_q20 == 262144 && all.flags.verifier_mode == PCHIE_VERIFIER_ENFORCE, "L6 weight and enforce mode");
    pchie_rl_hooks hooks; memset(&hooks, 0, sizeof hooks);
    check(pchie_rl_flags_off_hooks_are_idle(&d, &hooks), "flags off and hooks idle");
    int hook_sentinel = 0;
    hooks.leaf_value_source = &hook_sentinel;
    check(!pchie_rl_flags_off_hooks_are_idle(&d, &hooks), "an engaged hook is not idle");
    if (g_fail) { printf("[RL-FLAGS] %d FAILED\n", g_fail); return 1; }
    printf("[RL-FLAGS] ALL PASS\n");
    return 0;
}
