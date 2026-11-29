/* Bolt PCHIE (C port) - opt-in reasoning-layer flags (port of rl/RlFlags.h, RlFlags.cpp, PchStackRlHooks.h).
 * Every flag defaults to off. Official runners use pchie_rl_official_defaults() and never pass --rl-* arguments.
 * Unknown --rl-* flags fail closed; non --rl-* arguments are ignored. --rl-puct-model sets prior and value to
 * model; --rl-vision-only implies belief. Difference: options_set is a fixed 511-byte field, and a longer
 * --rl-options-set value fails closed ("bad --rl-options-set (longer than 511 bytes)") instead of being kept.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_RL_FLAGS_H
#define PCHIE_C_RL_FLAGS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { PCHIE_PRIOR_CURRENT = 0, PCHIE_PRIOR_MODEL = 1 } pchie_prior_src;
typedef enum { PCHIE_VALUE_ORACLE = 0, PCHIE_VALUE_MODEL = 1, PCHIE_VALUE_NULL = 2 } pchie_value_src;
typedef enum { PCHIE_MIN_TRUTH_SIM = 0, PCHIE_MIN_TRUTH_HUMAN = 1 } pchie_min_truth;
typedef enum { PCHIE_VERIFIER_RECORD = 0, PCHIE_VERIFIER_ENFORCE = 1 } pchie_verifier_mode;

typedef struct {
    bool puct_model; pchie_prior_src puct_prior; pchie_value_src puct_value;            /* L1 */
    bool qbp, qbp_write; pchie_min_truth qbp_min_truth;                                 /* L2 */
    bool fork_score; uint32_t fork_horizon, fork_budget;                                /* L3 */
    bool belief, vision_only;                                                           /* L4 */
    bool options; char options_set[512];                                                /* L5 */
    bool symbolic_peer; int32_t symbolic_weight_q20; bool verifier; pchie_verifier_mode verifier_mode; /* L6 */
} pchie_rl_flags;

pchie_rl_flags pchie_rl_official_defaults(void);
bool pchie_rl_any_on(const pchie_rl_flags *f);
/* Stable, parseable summary (flags-off digest). Returns the snprintf length. */
int pchie_rl_identity_line(const pchie_rl_flags *f, char *out, size_t cap);
bool pchie_rl_official_runner_clean(const pchie_rl_flags *f);

typedef struct { pchie_rl_flags flags; bool ok; char err[640]; } pchie_rl_parse_result;
pchie_rl_parse_result pchie_rl_parse_args(const char *const *args, size_t n);
pchie_rl_parse_result pchie_rl_parse_argv(int argc, char **argv); /* skips argv[0] */

typedef struct {
    void *leaf_value_source, *plan_memory;
    const void *fork_score, *option_specs;
    size_t option_count;
    void *proposal_source, *verifier;
} pchie_rl_hooks;
bool pchie_rl_hooks_any_engaged(const pchie_rl_hooks *h);
bool pchie_rl_flags_off_hooks_are_idle(const pchie_rl_flags *f, const pchie_rl_hooks *h);
#endif
