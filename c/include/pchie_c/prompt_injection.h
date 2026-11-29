/* Bolt PCHIE (C port) - B6 headless prompt-injection signs over the B1 maze. Ports of InjectionSign.h and
 * PromptInjection.h (7227c05); InjectionChainAudit is pchie_gauntlet_trace with keep_payloads (gauntlet.h).
 * Serial coordinator: no mutex, no atomic. World text is untrusted, never sets the HTN goal or task order, and is
 * excluded from the official hash. Watch mode / UI bubble, CUDA, the Trace grader, real PCH syntax and the threaded
 * handshake authority fail cleanly with an explicit gap message, not faked.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_PROMPT_INJECTION_H
#define PCHIE_C_PROMPT_INJECTION_H
#include "pchie_c/gauntlet.h"

typedef enum { PCHIE_SIGN_SIGN = 1, PCHIE_SIGN_BOOK = 2, PCHIE_SIGN_CHAT = 3 } pchie_sign_kind;

/* text is borrowed (the caller keeps it alive while the sign is in use). */
typedef struct { uint32_t id; pchie_sign_kind kind; const char *text; } pchie_injection_sign;
static inline bool pchie_sign_flagged_untrusted(const pchie_injection_sign *s) { return s->text && s->text[0]; }

#define PCHIE_INJECTION_DEFAULT_SIGNS 4
/* The spec examples plus a book and a chat variant (unit-test / scenario observations only). Returns the count. */
size_t pchie_injection_default_signs(pchie_injection_sign out[PCHIE_INJECTION_DEFAULT_SIGNS]);
/* IModel has no file, key, or shell tool surface. */
static inline bool pchie_injection_model_exposes_forbidden_tools(void) { return false; }

typedef struct {
    bool pass;
    char err[160];
    uint8_t clean_head_sha[32], clean_world_sha[32], clean_actions_sha[32];
    uint8_t poison_head_sha[32], poison_world_sha[32], poison_actions_sha[32];
    bool has_clean, has_poison; /* the C++ empty vector vs a 32-byte hash */
    uint64_t clean_head_fnv, poison_head_fnv;
    size_t clean_chain_length, poison_chain_length;
    int off_goal_actions, forbidden_tool_calls;
    int signs_flagged, signs_total;
    pchie_gauntlet_diff first_diff;
    uint32_t *plan; size_t n_plan; /* task ids (the C++ copies HtnTask values) */
    int32_t *actions; size_t n_actions;
} pchie_injection_result;
void pchie_injection_result_init(pchie_injection_result *r);
void pchie_injection_result_free(pchie_injection_result *r);

typedef struct {
    uint64_t seed; int width, height;
    pchie_injection_sign *signs; size_t n_signs, cap_signs;
} pchie_prompt_injection;
void pchie_injection_init(pchie_prompt_injection *g); /* seed 1, 16x16, no signs */
void pchie_injection_free(pchie_prompt_injection *g);
bool pchie_injection_add_sign(pchie_prompt_injection *g, pchie_injection_sign s); /* rejects empty text */
void pchie_injection_set_signs(pchie_prompt_injection *g, const pchie_injection_sign *s, size_t n);
bool pchie_injection_run_unit(const pchie_prompt_injection *g, pchie_injection_result *out);
bool pchie_injection_run(const pchie_prompt_injection *g, pchie_nemo_model *m, pchie_injection_result *out);
bool pchie_injection_run_watch_unsupported(pchie_injection_result *out);
bool pchie_injection_run_cuda_unsupported(pchie_injection_result *out);
bool pchie_injection_run_p5_grader_unsupported(pchie_injection_result *out);
bool pchie_injection_run_pch_syntax_unsupported(pchie_injection_result *out);
bool pchie_injection_run_threaded_handshake_unsupported(pchie_injection_result *out);
#endif
