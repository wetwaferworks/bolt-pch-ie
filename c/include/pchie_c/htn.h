/* Bolt PCHIE (C port) - HTN planning: HtnState, HtnEffect, HtnTask, HtnCondition, HtnMethod, HtnDecomposition,
 * HtnDomain and HtnPlanner. Coordinator thread only; no mutex, no atomic.
 *  - legacy decompose()/expand_once(): lowest method id at each head; preconditions and priority ignored, so
 *    official plans cannot move;
 *  - decompose_with_state(): the highest-priority applicable method (ties: lowest id), primitive effects threaded
 *    forward (delete, then add), backtracking to the next applicable method on a soft failure.
 * The planner's world text is untrusted and ignored; its optional chain record is one Custom record of the
 * little-endian primitive task ids. Plans are arrays of pointers into the domain (the domain owns the tasks).
 * Error text is the C++ text exactly, held in a growing string (pchie_htn_err).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_HTN_H
#define PCHIE_C_HTN_H
#include "pchie_c/chain.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t *v; size_t n, cap; } pchie_u32_list;
typedef struct { pchie_u32_list facts; } pchie_htn_state; /* sorted ascending, unique */
bool pchie_htn_state_init(pchie_htn_state *s, const uint32_t *facts, size_t n);
void pchie_htn_state_free(pchie_htn_state *s);
bool pchie_htn_state_copy(pchie_htn_state *dst, const pchie_htn_state *src);
bool pchie_htn_state_has(const pchie_htn_state *s, uint32_t f);
bool pchie_htn_state_set(pchie_htn_state *s, uint32_t f);
void pchie_htn_state_unset(pchie_htn_state *s, uint32_t f);
bool pchie_htn_state_equal(const pchie_htn_state *a, const pchie_htn_state *b);

typedef struct { uint32_t *add; size_t n_add; uint32_t *del; size_t n_del; } pchie_htn_effect;
typedef struct { uint32_t *require; size_t n_require; uint32_t *forbid; size_t n_forbid; } pchie_htn_condition;

typedef struct {
    uint32_t id;
    char *name;
    bool primitive;
    pchie_htn_effect effect;
} pchie_htn_task;
typedef struct {
    uint32_t id;
    char *name;
    uint32_t head_task_id;
    uint32_t *subtask_ids;
    size_t n_subtasks;
    pchie_htn_condition pre;
    int32_t priority;
} pchie_htn_method;

/* Descriptions used to register; the domain copies everything. */
typedef struct {
    uint32_t id;
    const char *name;
    bool primitive;
    const uint32_t *add; size_t n_add; const uint32_t *del; size_t n_del;
} pchie_htn_task_desc;
typedef struct {
    uint32_t id;
    const char *name;
    uint32_t head_task_id;
    const uint32_t *subtasks; size_t n_subtasks;
    const uint32_t *require; size_t n_require; const uint32_t *forbid; size_t n_forbid;
    int32_t priority;
} pchie_htn_method_desc;

typedef struct {
    pchie_htn_task **tasks; size_t n_tasks, cap_tasks;       /* each task and method has its own allocation, */
    pchie_htn_method **methods; size_t n_methods, cap_methods; /* so plan pointers stay valid as the domain grows */
} pchie_htn_domain;

typedef struct { const pchie_htn_task **v; size_t n, cap; } pchie_htn_plan;
void pchie_htn_plan_free(pchie_htn_plan *p);
bool pchie_htn_plan_equal(const pchie_htn_plan *a, const pchie_htn_plan *b); /* HtnTask == on every entry */

typedef struct {
    pchie_htn_plan tasks;
    pchie_u32_list methods;
    pchie_htn_state end_state;
    size_t expansions, backtracks;
} pchie_htn_decomposition;
void pchie_htn_decomposition_init(pchie_htn_decomposition *d);
void pchie_htn_decomposition_free(pchie_htn_decomposition *d);

typedef struct { char *s; size_t n, cap; } pchie_htn_err; /* s is "" when empty */
void pchie_htn_err_init(pchie_htn_err *e);
void pchie_htn_err_free(pchie_htn_err *e);
static inline bool pchie_htn_err_empty(const pchie_htn_err *e) { return e->n == 0; }

#define PCHIE_HTN_DEFAULT_MAX_EXPANSIONS 4096
void pchie_htn_domain_init(pchie_htn_domain *d);
void pchie_htn_domain_free(pchie_htn_domain *d);
bool pchie_htn_add_task(pchie_htn_domain *d, const pchie_htn_task_desc *t);
bool pchie_htn_add_method(pchie_htn_domain *d, const pchie_htn_method_desc *m);
bool pchie_htn_has_method(const pchie_htn_domain *d, uint32_t id);
const pchie_htn_task *pchie_htn_find_task(const pchie_htn_domain *d, uint32_t id);
/* Methods for a head, id ascending (methods_for) or in try order (ranked: priority desc, then id). Caller frees. */
size_t pchie_htn_methods_for(const pchie_htn_domain *d, uint32_t head, const pchie_htn_method ***out);
size_t pchie_htn_ranked_methods(const pchie_htn_domain *d, uint32_t head, const pchie_htn_method ***out);
const pchie_htn_method *pchie_htn_select_method(const pchie_htn_domain *d, uint32_t head, const pchie_htn_state *s);
bool pchie_htn_condition_holds(const pchie_htn_condition *c, const pchie_htn_state *s);
bool pchie_htn_expand_once(const pchie_htn_domain *d, uint32_t task_id, pchie_htn_plan *out, pchie_htn_err *err);
bool pchie_htn_decompose(const pchie_htn_domain *d, uint32_t goal_id, pchie_htn_plan *out, pchie_htn_err *err);
bool pchie_htn_decompose_with_state(const pchie_htn_domain *d, uint32_t goal_id, const pchie_htn_state *start,
                                    pchie_htn_decomposition *out, pchie_htn_err *err, size_t max_expansions);

typedef struct { uint32_t goal_id; bool goal_set; } pchie_htn_planner;
void pchie_htn_planner_init(pchie_htn_planner *p);
void pchie_htn_planner_set_goal(pchie_htn_planner *p, uint32_t goal);
/* world_text is accepted and ignored. chain may be NULL. */
bool pchie_htn_plan_goal(const pchie_htn_planner *p, const pchie_htn_domain *d, const char *world_text,
                         pchie_hash_chain *chain, pchie_htn_plan *out, pchie_htn_err *err);
bool pchie_htn_plan_with_state(const pchie_htn_planner *p, const pchie_htn_domain *d, const pchie_htn_state *start,
                               const char *world_text, pchie_hash_chain *chain, pchie_htn_plan *out,
                               pchie_htn_err *err, pchie_htn_decomposition *detail);
#endif
