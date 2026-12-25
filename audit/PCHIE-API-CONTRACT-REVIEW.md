# PCHIE API Contract Review

First pass, Phase 2. Prepared by Crew B (API contracts and error handling); assembled onto the audit branch by the coordinator without substantive edits.

Audit: PCHIE Comprehensive Source Code Audit, Phase 2 (independent inspection only)
Workstream: B, API contracts and error handling
Tree under audit: bolt-pch-ie at commit 3b55247 (JD Style format baseline)
Date: 2026-12-24
Companion document: PCHIE-AUDIT-FINDINGS-REGISTER.md (findings B-001 to B-013; this review summarizes and cross-references them)

## The most serious findings first

1. Twenty-three functions write through the optional `const char **err` parameter without ever checking it for NULL (B-001, B-002, B-003). Nineteen are public API functions carrying 97 unguarded writes; four are static helpers carrying 8 more, and three further public functions (pchie_kv_k_read, pchie_kv_v_read, pchie_tesla_sender_init) reach the hazard by forwarding err unchanged into an unsafe callee. A caller that passes NULL, which the rest of the family accepts safely, crashes. No in-tree caller passes NULL today, so the defect is latent; it is a contract defect because no header warns that these functions differ (B-005). The seeded case, pchie_ncm_bind, is the worst single instance: its first statement is the unguarded write `*err = "";` at src/core/ncm.c:201, and it writes unguarded 16 times.

2. The err optionality contract is written down nowhere for the `const char **err` family (B-005). It exists only as implementation habit. The sibling pchie_err idiom documents it in words ("*err set, when err is not NULL", include/pchie_c/interleave_text.h:50) and enforces it at its root (src/common.c:10). The const char** family, 126 declarations, has no equivalent sentence in any header, including include/pchie_c/common.h.

3. Diagnostic strings are literals inside .c files: 303 direct literal assignments, 249 distinct strings, one condition ("out of memory") spelled at least seven ways (B-006). Tests already match these literals exactly (tests/test_ncm_join.c:152), so they are de facto protocol with no registry. JD's header-constant rule is fully met for protocol identifiers and met for error strings only three times.

4. Three public functions accept err and never write it, deliberately but undisclosed in their headers (B-004): pchie_verify_bundle, pchie_verify_bundle2, pchie_anchor_inspect. A caller reading *err after a false return from these reads stale text.

Everything else in this review is Low or Informational: no machine-readable error codes for the string-err APIs and five coexisting error idioms (B-007), the ncm.c magic values 48, 16 and +5 (B-008), one self-contradictory thread contract (B-009), one ownership question left as a literal question mark in a header comment (B-010), 92 declare-then-memset rule-violation leads for Crew F (B-011), and one piece of parser bookkeeping exposed in a public struct (B-012). Set against these: the tree's best headers (receipt.h, run_close.h, source_capture.h, anchor.h) document ownership, failure behavior and refusal conditions to a standard the rest can be raised to, and every safe pattern needed for remediation already exists in-tree (B-013).

## The err-parameter census

Universe: every function definition in src/**/*.c whose parameter list contains `const char **err`. Count: 158 definitions. (The public headers carry 126 declarations with this parameter; the definition count is higher because it includes static helpers and definitions whose declarations wrap differently.) Each definition was classified by a per-write guard analysis: a direct `*err = ...` write counts as guarded when it sits under an `if (err)` test (same statement, enclosing block, or `err &&` compound), under an early `if (!err) return` style guard, or after a NULL sink redirect. Writes through the file-local helpers seterr, seterr_local and rc_err count as guarded because each helper's body is `if(err) *err = m;` (src/anchor/anchor.c:25, src/anchor/anchor_fs.c:26, src/anchor/anchor_cli.c:535, src/core/run_close.c:21; all four verified by reading).

| Class | Functions | Meaning |
|---|---|---|
| Safe, direct writes, all guarded | 57 | Writes `*err` only under a guard (the receipt.c style) |
| Safe, guarded helper | 31 | First and only writes go through seterr / seterr_local / rc_err |
| Safe, delegation only | 44 | Never writes itself; passes err to a callee |
| Never writes, deliberately | 2 | inspect_ex and verify_bundle_impl, both `(void)err` with an explanatory comment (see B-004) |
| Unsafe, at least one unguarded write | 24 by script, 23 confirmed | See the table below |

The script flagged 24; manual reading cleared one. mj_parse (src/core/minijson.c:604) redirects a NULL err to a static sink at src/core/minijson.c:606-607 before writing, so it is safe, and it is the model pattern for the fix. Confirmed totals: 158 definitions; 328 direct `*err =` writes in them; 105 unguarded writes in 23 functions (19 public, 4 static).

### The 23 confirmed unsafe functions

| Function | File (definition) | First unguarded write | Unguarded writes |
|---|---|---|---|
| pchie_ncm_bind | src/core/ncm.c:193 | src/core/ncm.c:201 | 16 |
| pchie_frozen_dyn_from_canonical | src/research/research_layers.c:763 | src/research/research_layers.c:772 | 11 |
| pchie_parse_label_json | src/rl/rl_layers.c:1052 | src/rl/rl_layers.c:1054 | 10 |
| pchie_ncm_span_propose | src/core/pch_stack.c:1169 | src/core/pch_stack.c:1180 | 9 |
| pchie_joined_step_back | src/core/pch_stack.c:404 | src/core/pch_stack.c:411 | 8 |
| pchie_joined_checkpoint | src/core/pch_stack.c:348 | src/core/pch_stack.c:355 | 6 |
| pchie_tesla_schedule_check | src/auth/stream_auth.c:65 | src/auth/stream_auth.c:69 | 4 |
| pchie_rh_rank | src/trace/retry.c:271 | src/trace/retry.c:280 | 4 |
| pchie_rl_tokenize_untrusted | src/rl/rl_core.c:557 | src/rl/rl_core.c:561 | 4 |
| pchie_tesla_keychain_init | src/auth/stream_auth.c:108 | src/auth/stream_auth.c:119 | 3 |
| pchie_tesla_sender_emit | src/auth/stream_auth.c:299 | src/auth/stream_auth.c:310 | 3 |
| queue_disclosure (static) | src/auth/stream_auth.c:255 | src/auth/stream_auth.c:259 | 3 |
| pchie_rh_prime | src/trace/retry.c:223 | src/trace/retry.c:225 | 3 |
| pchie_side_log_append | src/harness/harness_core.c:518 | src/harness/harness_core.c:525 | 3 |
| pchie_trace_l1_key_write_readable | src/trace/trace.c:236 | src/trace/trace.c:238 | 3 |
| pchie_trace_l1_run | src/trace/trace.c:304 | src/trace/trace.c:312 | 3 |
| pchie_tesla_sender_finish | src/auth/stream_auth.c:342 | src/auth/stream_auth.c:346 | 2 |
| load_policy (static) | src/anchor/anchor_cli.c:539 | src/anchor/anchor_cli.c:561 | 2 |
| pchie_may_step_back | src/rl/rl_core.c:133 | src/rl/rl_core.c:137 | 2 |
| pchie_sb_attempt_model | src/trace/stageb.c:460 | src/trace/stageb.c:467 | 2 |
| kv_read (static) | src/runtime/kv_pool.c:311 | src/runtime/kv_pool.c:315 | 2 |
| check_policy (static) | src/anchor/anchor_cli.c:594 | src/anchor/anchor_cli.c:614 | 1 |
| pchie_mirror_preview_request | src/maze/mirror_sim.c:204 | src/maze/mirror_sim.c:206 | 1 |

Verification notes. Every function in this table was additionally checked for a sink redirect or a dominating NULL test anywhere in its file (patterns `err = &`, `if(!err)`, `err == NULL`): none of the 13 affected files contains one. Reachability: a per-function grep of all call sites in src/, tests/, tools/ and fuzz/ found no call passing a literal NULL err to any of the 19 public functions; sampled call sites pass `&err` or forward the caller's own err. Three nominally safe public functions forward into this table and are listed in B-003: pchie_kv_k_read (src/runtime/kv_pool.c:327), pchie_kv_v_read (src/runtime/kv_pool.c:332), pchie_tesla_sender_init (src/auth/stream_auth.c:234).

### The seeded finding, verified and corrected (B-002)

JD's 2026-12-24 finding on pchie_ncm_bind is confirmed in substance and corrected in two details. Confirmed: the first statement of the function body is `*err = "";` at src/core/ncm.c:201, unguarded, and all 16 of its writes are unguarded; receipt.c by contrast guards throughout (for example src/core/receipt.c:66, :73, :202). Correction 1: the declaration is at include/pchie_c/ncm.h:78-84, not ncm.h:62. Correction 2: "no in-tree callers" holds for src/ only; tests/test_ncm_join.c calls pchie_ncm_bind at lines 110, 140, 152 and 663, always with a non-NULL err.

## Constants practice summary

JD's standing rule (2026-12-24): string constants belong in headers as #define symbolic constants with ALL-UPPERCASE names, not static const. Measured distance from the rule at 3b55247:

- Protocol identifiers and format strings: the rule is met. Examples: PCHIE_RECEIPT_PROFILE_BUNDLE and PCHIE_RECEIPT_PROFILE_CERTIFIED (include/pchie_c/receipt.h:30, :37), PCHIE_RATCHET_GENERATION_ID and its salted variant (include/pchie_c/chain.h:75-76), PCHIE_PCLOSE_MAGIC (include/pchie_c/run_close.h:66, with its payload length constant at :67-68 carrying a byte-by-byte explanation), PCHIE_LABEL_SCHEMA_VERSION and the label vocabulary (include/pchie_c/rl_layers.h:261-266), PCHIE_ANCHOR_BUSY's sibling constants PCHIE_RATCHET_FILE_TAG and PCHIE_VISNAV_GENERATION_ID (include/pchie_c/anchor.h:18-19).
- Error and diagnostic strings: the rule is met three times (PCHIE_ANCHOR_BUSY, include/pchie_c/anchor.h:17; PCHIE_NEML_BUSY, include/pchie_c/neml.h:243; PCHIE_MIRROR_PREVIEW_ERR, include/pchie_c/mirror_sim.h:81) against 303 direct literal assignments in .c files carrying 249 distinct strings, plus further literals passed to the guarded helpers (the anchor files repeat "bad hex" 5 times and "bad field" 4 times through seterr).
- Repetition: "out of memory" appears bare 20 times across 9 files, and the same allocation-failure condition is also spelled "receipt: out of memory" (4), "manifest: out of memory" (3), "source capture: out of memory" (3), "trust policy: out of memory" (2), "ratchet genesis: out of memory" (2) and "run session: out of memory (C1-R01)" (2). Centralization candidates, in order: the out-of-memory family, the TESLA field errors in stream_auth.c ("bad TESLA step field" 4 times, "bad TESLA disclose field" 3 times), and the ncm.c message set, which a test already treats as protocol.
- Collision in the other direction: one string, several meanings. In pchie_ncm_bind the literal "add_method" reports three different failure causes (src/core/ncm.c:281, :304, :309), and "add_task" at src/core/ncm.c:270 names a callee rather than a cause. Centralizing without splitting these would preserve the ambiguity; the proposed correction in B-006 keeps texts byte-identical except where a split is the point.
- Numerical constants in headers are generally named and explained (PCHIE_ERR_CAP, include/pchie_c/common.h:14; the HBS parameters, include/pchie_c/anchor.h:20-25; MJ_MAX_* ceilings, include/pchie_c/minijson.h:51-56). The ncm.c locals of B-008 (48 at src/core/ncm.c:251, 16 at :274, +5 at :277) are the exception JD already spotted, not the pattern.

## Error codes and idioms summary

Five error-reporting idioms coexist (B-007): `const char **err` (126 header declarations), `pchie_err *` buffer struct (128 header declarations), `pchie_htn_err *` growing string (htn.h only), a caller buffer `char *err, size_t err_cap` (exactly one function, pchie_anchor_lock_acquire, include/pchie_c/anchor.h:38), and error fields embedded in result structs (five instances listed in B-007). No enumerated, machine-readable error code exists for the string-err families; callers branch on message text. The enum-plus-name-function pattern the directive asks for already exists in the sibling tree: ternary_convert_status with ternary_convert_status_name (include/pchie/pchie_ternary_convert.h:65-79), and verdict enums exist in-tree (pchie_vcheck, include/pchie_c/receipt.h:288-294; pchie_anchor_state, include/pchie_c/anchor.h:214-221).

## Header contract completeness summary

The directive's contract list has eight clauses: required vs optional parameters, pointer nullability, input ranges, resource ownership, allocation and release responsibilities, return-value semantics, thread-safety, failure behavior. Coverage across the 85 public headers, by keyword census (a header counts when it addresses the topic anywhere, for any function): NULL mentioned in 43 of 85 headers; ownership or release language (own, caller frees, malloc, release) in 61 of 85; thread, serial or coordinator language in 45 of 85; range or bound language (at least, at most, must be, bound) in 51 of 85. These are presence counts, not quality grades; the deep reads below are the quality evidence.

Where the standard is met, by direct reading: receipt.h is the most complete header in the tree (ownership on every container, the length-delimited getter warning at lines 116-118, refusal conditions spelled out for the signing entry points, verdict semantics for the verifier). run_close.h documents a named failure state and its operator recovery (lines 168-180) and marks optional out-parameters ("rep may be NULL", lines 193 and 217). source_capture.h specifies its format, ordering and binding guarantees completely. anchor.h documents the recovery state machine in full (lines 189-211). kv_pool.h documents failure atomicity and its thread rule (lines 8-17), subject to the self-contradiction of B-009. chain.h states ranges and refusal cases per function (for example line 41 and line 89).

Where it falls short, uniformly: the err clause. Even the best headers above do not say whether err may be NULL, what it holds on success, or that its messages point at static storage. ncm.h documents the nullability of pre but not of err (line 77). minijson.h documents mj_parse's outputs precisely except err nullability (lines 73-74), which only the implementation reveals. Two headers leave specific gaps recorded as findings: kv_pool.h contradicts itself on thread-safety (B-009), and anchor.h leaves an ownership question unanswered in its own comment (B-010, anchor.h:132-133). On private-detail exposure (B-012): public headers include only standard headers and other pchie headers, and no third-party implementation types leak; the one clear case of pure internal bookkeeping in a public struct is mj_value's charge fields (include/pchie_c/minijson.h:36-37). Full struct exposure is otherwise this tree's consistent C style and is not flagged.

## Declare-then-memset leads (for Crew F)

Under JD's standing rule formalized 2026-12-24 (initialize at declaration; exemplar: his hand-restructured pchie_htn_task_desc initializer, one field per line in declaration order), a scan of src/**/*.c found 92 instances of a bare struct declaration immediately followed by `memset(&var, 0, sizeof var)` as the first touch of the variable, out of 96 total `memset(&var, 0, sizeof ...)` sites in src/. Finding B-011 lists every instance with exact declaration and memset lines, the method, and the five instances verified by direct reading. Crew F owns the tree-wide census; B-011 is a floor for the adjacent pattern.

## Method note

Headers read in full (12): include/pchie_c/common.h, ncm.h, kv_pool.h, minijson.h, stream_auth.h, source_capture.h, receipt.h, pch_stack.h, htn.h, anchor.h, chain.h, run_close.h. Headers read deeply by targeted sampling (contract comment blocks and all err declarations read; remainder skimmed): include/pchie_c/promotion.h, run_manifest.h, interleave_text.h, interleave_vision.h, and include/pchie/pchie_ternary_convert.h. The remaining 68 headers were sampled through the keyword census above, the complete err-declaration grep (126 hits, all inspected as a list), and the include-graph listing. Source-side work was grep-and-read: the err census ran as a scripted per-write guard analysis over all src/**/*.c (script retained by the crew), with every unsafe classification, every NO_EVENT classification, the one cleared classification (mj_parse), and a sample of safe classifications verified by direct reading; the literal-string counts are grep counts over stated patterns; the memset leads come from a scripted adjacent-declaration scan with five direct-reading spot checks. No builds were run and no file in the tree was modified; this is inspection only, per Phase 2. PASS, FAIL, BLOCKED, NOT RUN and CITED are not used in this review because no tests were executed; every claim is a source claim with a location.

Credit: Elfie, Grok Bot, Gizmo.
