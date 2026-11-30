/* Bolt PCHIE (C port) - rl::LoopGuard v2: the maze drivers' loop recovery (on by default). The 4th entry of one
 * committed state forces a reasoning-check decision (fresh seed, 4x budget, no 180 turn) and turns cautious mode
 * on. Deterministic, no locks. */
#ifndef PCHIE_C_LOOP_GUARD_H
#define PCHIE_C_LOOP_GUARD_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_LOOP_TRIGGER_ENTRY 4
#define PCHIE_LOOP_BUDGET_MULT 4
#define PCHIE_LOOP_SEED_SALT 0x4C4F4F5047554152ULL /* "LOOPGUAR" */

typedef struct { uint64_t key; int count; } pchie_loop_visit;
typedef struct {
    bool enabled, force, caution, have_prev, have_last;
    uint64_t prev, last;
    int triggers;
    pchie_loop_visit *visits; size_t n_visits, cap_visits; /* sorted by key */
    uint64_t *taboo; size_t n_taboo, cap_taboo;           /* sorted set */
    char note[256];
    char **log; size_t n_log, cap_log;
    bool oom;
} pchie_loop_guard;
void pchie_loop_guard_init(pchie_loop_guard *g); /* enabled */
void pchie_loop_guard_free(pchie_loop_guard *g);
void pchie_loop_guard_reset(pchie_loop_guard *g);
void pchie_loop_guard_set_enabled(pchie_loop_guard *g, bool on);
void pchie_loop_guard_after_commit(pchie_loop_guard *g, uint64_t key, size_t committed_steps, int x, int y,
                                   const char *task_name);
static inline bool pchie_loop_guard_forcing(const pchie_loop_guard *g) { return g->enabled && g->force; }
static inline bool pchie_loop_guard_cautious(const pchie_loop_guard *g) { return g->enabled && g->caution; }
bool pchie_loop_guard_taboo(const pchie_loop_guard *g, uint64_t key);
uint64_t pchie_loop_guard_reseed(const pchie_loop_guard *g, uint64_t step_seed);
static inline int pchie_loop_guard_budget(const pchie_loop_guard *g, int base) {
    return pchie_loop_guard_forcing(g) ? base * PCHIE_LOOP_BUDGET_MULT : base;
}
/* root_filter: keep[] gets the legal moves whose next state is not taboo (all of legal when that would be empty
 * or the guard is not forcing). next_key returns false for a move that cannot be applied (dropped). Returns count. */
typedef bool (*pchie_loop_next_key)(void *ctx, int action, uint64_t *key);
size_t pchie_loop_guard_root_filter(const pchie_loop_guard *g, const int *legal, size_t n, pchie_loop_next_key nk,
                                    void *ctx, int *keep);
#endif
