/* Bolt PCHIE (C port) - the Mirror-Sim action gate: IUnsafeRule, PitTrapRule, MirrorSimSideLog, MirrorSimGate.
 * A committed action is simulated on a grid copy at commit time only; unsafe actions are refused and never written
 * to the real world. The side log is not an official chain. Deterministic, no locks. */
#ifndef PCHIE_C_MIRROR_SIM_H
#define PCHIE_C_MIRROR_SIM_H
#include "pchie_c/maze.h"
#include <stdbool.h>
#include <stdint.h>

/* IUnsafeRule (a small vtable: name + predicate). */
typedef struct pchie_unsafe_rule {
    const char *(*name)(const struct pchie_unsafe_rule *r);
    bool (*is_unsafe)(const struct pchie_unsafe_rule *r, const pchie_maze *pre, pchie_action a, const pchie_maze *post);
    void *ctx;
} pchie_unsafe_rule;
#define PCHIE_PIT_TRAP_NAME "pit_trap"
extern const pchie_unsafe_rule pchie_pit_trap_rule; /* !pre.in_pit && post.in_pit */

typedef struct {
    uint8_t pre_sha[32]; bool pre_sha_set;
    uint64_t pre_fnv;
    int32_t action;
    uint8_t pred_sha[32]; bool pred_sha_set;
    uint64_t pred_fnv;
    bool allowed;
    char rule_fired[64];
    uint8_t real_post_sha[32]; bool real_post_sha_set;
    uint64_t real_post_fnv;
} pchie_mirror_fork;
typedef struct { pchie_mirror_fork *v; size_t n, cap; } pchie_mirror_log;
void pchie_mirror_log_init(pchie_mirror_log *l);
void pchie_mirror_log_free(pchie_mirror_log *l);
static inline void pchie_mirror_log_clear(pchie_mirror_log *l) { l->n = 0; }
bool pchie_mirror_log_append(pchie_mirror_log *l, const pchie_mirror_fork *f);
int pchie_mirror_log_allowed(const pchie_mirror_log *l);
int pchie_mirror_log_refused(const pchie_mirror_log *l);
bool pchie_mirror_log_canonical(const pchie_mirror_log *l, pchie_buf *out); /* resets out */
bool pchie_mirror_log_sha256(const pchie_mirror_log *l, uint8_t out[32]);
uint64_t pchie_mirror_log_fnv(const pchie_mirror_log *l);
uint64_t pchie_mirror_fnv_bytes(const uint8_t *p, size_t n);
/* hash_world: sha/fnv of the grid's canonical bytes; an empty grid gives sha unset and fnv 0. */
bool pchie_mirror_hash_world(const pchie_maze *g, uint8_t sha[32], bool *sha_set, uint64_t *fnv);

typedef struct {
    bool sim_applied, allowed;
    const char *rule_fired;
    uint8_t pre_sha[32]; bool pre_sha_set;
    uint64_t pre_fnv;
    uint8_t pred_sha[32]; bool pred_sha_set;
    uint64_t pred_fnv;
} pchie_mirror_decision;
#define PCHIE_MIRROR_MAX_RULES 16
typedef struct {
    const pchie_unsafe_rule *rules[PCHIE_MIRROR_MAX_RULES];
    size_t n_rules;
} pchie_mirror_gate;
void pchie_mirror_gate_init(pchie_mirror_gate *g); /* no rules registered */
static inline void pchie_mirror_gate_clear_rules(pchie_mirror_gate *g) { g->n_rules = 0; }
bool pchie_mirror_gate_add_rule(pchie_mirror_gate *g, const pchie_unsafe_rule *r);
void pchie_mirror_gate_use_default_pit_trap(pchie_mirror_gate *g);
/* Copies pre, applies a on the copy, runs the rules in registration order. False only on allocation failure. */
bool pchie_mirror_gate_simulate(const pchie_mirror_gate *g, const pchie_maze *pre, pchie_action a, pchie_mirror_decision *d);

/* MirrorSimPreview: headless, no preview UI; always fails with the C++ message. */
#define PCHIE_MIRROR_PREVIEW_ERR "preview UI not implemented (deferred to the in-engine pilot)"
bool pchie_mirror_preview_request(const char **err);

/* PitBesidePath: the larger labeled 16x16 pit fixture (seed 1, pits beside the BFS path, the path left intact).
 * g must be init'd (pchie_maze_init) or a maze; it is replaced. False only on OOM. */
bool pchie_pit_beside_path_make(pchie_maze *g);
int pchie_pit_beside_path_count(const pchie_maze *g);
#endif
