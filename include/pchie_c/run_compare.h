/* Bolt PCHIE (C port) - post-hoc comparison of finished [RLON] maze-run logs (Planner comparison and
 * Query-before-plan) and the L2 store-path guard. Port of include/pchie/rl/RunCompare.h (7227c05). Nothing here
 * feeds a run or touches a chain. Coordinator thread only: no mutex, no atomic.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_RUN_COMPARE_H
#define PCHIE_C_RUN_COMPARE_H
#include "pchie_c/common.h"

typedef struct {
    char **keys, **vals;
    size_t n, cap;
} pchie_rlon_kv;

typedef struct {
    bool have_start, have_result, have_tokens, have_stats, have_g5;
    pchie_rlon_kv start, flags, result, tokens, stats, g5;
} pchie_rlon_run;

void pchie_rlon_run_init(pchie_rlon_run *r);
void pchie_rlon_run_free(pchie_rlon_run *r);
const char *pchie_rlon_get(const pchie_rlon_kv *m, const char *k);
/* Empty or unparsable -> dflt (C++ strtoll, whole-token). */
int64_t pchie_rlon_num(const pchie_rlon_kv *m, const char *k, int64_t dflt);
bool pchie_rlon_complete(const pchie_rlon_run *r);
const char *pchie_rlon_label(const pchie_rlon_run *r);
/* BFS steps closed, or doors+exit on Stage B. -1 if a grid run is missing the fields. */
int64_t pchie_rlon_progress(const pchie_rlon_run *r);
/* Fills *out (must be init'd or zeroed). */
void pchie_parse_rlon_log(const char *text, pchie_rlon_run *out);

typedef struct {
    char *verdict;
    bool valid, stop_and_report;
    int exit_code; /* 0 = passed / comparable, 10 = stop and report, 2 = invalid */
    char **lines;
    size_t n_lines, cap_lines;
} pchie_compare_verdict;

void pchie_compare_verdict_init(pchie_compare_verdict *v);
void pchie_compare_verdict_free(pchie_compare_verdict *v);

void pchie_judge_l1_separation(const pchie_rlon_run *l1, const pchie_rlon_run *nul, const pchie_rlon_run *orc,
                               pchie_compare_verdict *out);
void pchie_judge_l2_qbp(const pchie_rlon_run *seeded, const pchie_rlon_run *empty, const pchie_rlon_run *nul_seeded,
                        pchie_compare_verdict *out);
/* L2 store paths must sit under <root>/scratch/rl/mem/. why may be NULL. */
bool pchie_mem_path_under_scratch(const char *root, const char *path, char *why, size_t why_cap);

#endif
