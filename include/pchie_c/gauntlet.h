/* Bolt PCHIE (C port) - B4 CPU determinism gauntlet over the B1 headless maze, its recording chain, and the B6
 * injection audit chain. Ports of GauntletChainTrace.h, InjectionChainAudit.h and DeterminismGauntlet.h (7227c05).
 * The recording chains are a SHA-256 official chain plus an append observer (the C++ decorators), so a TESLA wrapper
 * can still chain on top. Coordinator thread only: no mutex, no atomic. Workers exist only inside the model forward
 * (the model's fixed-range thread pool, swapped per worker count for a row, like the C++ set_dispatcher hook).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_GAUNTLET_H
#define PCHIE_C_GAUNTLET_H
#include "pchie_c/chain.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/nemo_model.h"

#define PCHIE_GAUNTLET_MAX_WORKERS 16

/* GauntletChainTrace (keep_payloads = false) / InjectionChainAudit (keep_payloads = true).
 * Pass &t->chain wherever the C++ passes the decorator. Must not move after init. */
typedef struct {
    pchie_hash_chain chain; /* official: SHA-256 */
    pchie_hash_chain fnv;
    uint32_t *kinds;
    uint8_t (*heads)[32];
    uint8_t (*fnv_heads)[8];
    size_t n, cap;
    bool keep_payloads;
    uint8_t **payloads; size_t *payload_lens; size_t n_payloads;
    bool oom;
} pchie_gauntlet_trace;
void pchie_gtrace_init(pchie_gauntlet_trace *t, bool keep_payloads);
void pchie_gtrace_reset(pchie_gauntlet_trace *t);
void pchie_gtrace_free(pchie_gauntlet_trace *t);
static inline size_t pchie_gtrace_length(const pchie_gauntlet_trace *t) { return pchie_chain_length(&t->chain); }
uint64_t pchie_gtrace_fnv_head_u64(const pchie_gauntlet_trace *t);
bool pchie_gtrace_payload_contains(const pchie_gauntlet_trace *t, const char *needle);

typedef struct {
    long long index; /* -1 = identical */
    uint32_t kind_a, kind_b;
    bool kind_a_present, kind_b_present;
} pchie_gauntlet_diff;
pchie_gauntlet_diff pchie_gauntlet_first_diff(const pchie_gauntlet_trace *a, const pchie_gauntlet_trace *b);

typedef struct {
    int workers, runs, unique_hashes, b1_failures;
    uint8_t head_sha[32]; bool has_head;
    uint64_t head_fnv;
    bool pass;
    pchie_gauntlet_diff first_diff;
    int first_diff_run;
} pchie_gauntlet_row;
typedef struct {
    pchie_gauntlet_row *rows; size_t n_rows;
    bool pass;
    char err[160];
    uint8_t ref_head_sha[32], ref_actions_sha[32], ref_world_sha[32];
    bool has_ref;
    size_t ref_chain_length;
    int total_runs;
} pchie_gauntlet_result;
void pchie_gauntlet_result_init(pchie_gauntlet_result *r);
void pchie_gauntlet_result_free(pchie_gauntlet_result *r);

typedef struct {
    int workers[32]; size_t n_workers; /* default {1, 2, 4, 8, 16} */
    int runs;                          /* default 100 */
    uint64_t seed;
    int width, height;
    int pc, pr;                        /* unit-test perturb hook: (config, run) uses seed + 1 */
} pchie_gauntlet;
void pchie_gauntlet_init(pchie_gauntlet *g);
bool pchie_gauntlet_set_workers(pchie_gauntlet *g, const int *w, size_t n);
void pchie_gauntlet_hash_actions(const int32_t *acts, size_t n, uint8_t out[32]);
bool pchie_gauntlet_run_unit(const pchie_gauntlet *g, pchie_gauntlet_result *out);
bool pchie_gauntlet_run(const pchie_gauntlet *g, pchie_nemo_model *m, pchie_gauntlet_result *out);
bool pchie_gauntlet_run_cuda_unsupported(pchie_gauntlet_result *out);
bool pchie_gauntlet_run_b3_unsupported(pchie_gauntlet_result *out);
#endif
