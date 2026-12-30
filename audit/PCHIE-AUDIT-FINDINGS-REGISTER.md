# PCHIE Audit Findings Register

**Project:** PCHIE (bolt-pch-ie), Wet Wafer Works
**Directive:** G.I.Z.M.O. Research and Engineering Directive, PCHIE Comprehensive Source Code Audit and Benchmark Readiness (2026-12-24)
**Reviewed commit:** 3b5524757472c35efa4b4f60a83ed4793d97058d
**Register opened:** 2026-12-24, Phases 1 and 2 only. No finding in this register is remediated under Phases 1 and 2; remediation is Phase 4 and requires JD's separate authorization.

Credit: Elfie, Grok Bot, Gizmo.

## How to read this register

Classifications per the directive: Critical (potential authorization, evidence-integrity or severe memory-safety failure), High (confirmed correctness, determinism or concurrency defect), Medium (bounded functional or robustness defect), Low (maintainability or defensive-programming concern), Informational (observation or improvement proposal).

Status: Confirmed means the defect or state was verified by reading the code or by a reproduced result. Suspected means a lead (tool output, pattern match, or partial reading) that has not been verified. Tool output alone never makes a finding Confirmed.

Precision standard (JD, 2026-12-24, relayed to every crew): be very precise and very detail oriented. Sloppy or approximate findings are not acceptable. Every claim carries its file, line, and evidence.

IDs: JD-Fn are JD's own Christmas-audit findings (2026-12-24), seeded by the registrar from the audit record. Lettered IDs (A-001, B-001, ...) belong to the Phase 2 workstream crews. Where a crew verifies or expands a JD seed, the crew finding cross-references the seed and the seed's status line is updated here.

## Seeded findings: JD's Christmas audit, 2026-12-24

Source of record: JD's hands-on audit of bolt-pch-ie on 2026-12-24 (GitHub and Notepad++ on the workstation, his own hand-reformatted examples), recorded in the consortium daily record for 2026-12-24. Locations below are as recorded there; Crew F verifies exact line numbers at the reviewed commit 3b55247, and Crew B verifies the err finding (JD-F3) and the ncm.c items in depth.

### JD-F1: Unnamed minimum capacity 64, three sites, three structures

- **Classification:** Low
- **Status:** Confirmed (verified in the audit record)
- **Locations:** src/core/chain.c:30, `size_t cap = b->cap ? b->cap : 64;`; src/anchor/anchor_recovery.c:286 and :311, `2 * cap_sizes : 64`; src/harness/glimmer_process.c:193, `l->cap ? l->cap * 2 : 64` (exact lines verified by Crew F at 3b55247, finding F-001, which found 17 further sites by sweep: src/common.c:38, src/harness/pet_seat.c:23, src/hemi_driver.c:402, src/hemi_driver.c:587, src/hemi_set.c:237, src/hemi_spawn.c:33, src/maze/headless_maze.c:48, src/neml/neml.c:411, src/research/research_layers.c:193, src/runtime/g4_hemi_backend.c:91, src/runtime/gguf.c:371, src/ternary_folder.c:196, src/vision/interleave_vision.c:44, accel/cuda/g4_cuda_backend.c:104, tests/test_minijson_limits.c:31, tests/test_tesla_stream.c:90. Total 21 sites; no named initial-capacity constant exists anywhere in the tree. Five further bare `: 64` occurrences were reviewed by Crew F and excluded as non-capacity values.)
- **Affected behavior:** The initial and minimum capacity floor (64) before doubling is a bare literal, defined nowhere. The three sites serve different structures, so whether the floor should be one shared constant or per-structure constants is an open scope question, JD's to settle at remediation time.
- **Proposed correction:** Introduce a named minimum capacity constant (or constants) in the appropriate header(s).
- **Acceptance test:** The literal no longer appears at the sites; behavior identical on the existing test battery.

### JD-F2: pchie_ncm_bind is a validation wall

- **Classification:** Low
- **Status:** Confirmed (counts verified in the audit record and re-verified by Crew F at 3b55247, finding F-003: the function spans src/core/ncm.c:193 to :313 at this commit, 121 lines, with the 15 `return false` exits at lines 205, 210, 216, 221, 226, 232, 237, 242, 249, 257, 263, 271, 282, 305, 310 and 1 `return true` at :312. JD's 51-line count is exact at the pre-format parent 628754f, lines 154 to 204, same 15 exits; the format commit's Allman expansion accounts for the growth.)
- **Location:** src/core/ncm.c, pchie_ncm_bind
- **Affected behavior:** Roughly the first half of the function is validation guards (span length, NaN score, negative tokens, concept id range, head checks, precondition, id collisions) fused with the binding action in one block. Readability and reviewability suffer; JD's words: "just big block meh."
- **Proposed correction:** Decompose into a validation stage and a binding stage (JD's own hand-restructured version demonstrates the target shape).
- **Acceptance test:** Same acceptance and rejection behavior on every guard, demonstrated by tests over each guard case.

### JD-F3: pchie_ncm_bind writes through err unconditionally

- **Classification:** High (revised 2026-12-24 on Crew B's verification; originally seeded Medium, see the correction note)
- **Status:** Confirmed (verified in the audit record; re-verified in depth by Crew B as finding B-002, with two corrections to the seeded record, both accepted and recorded here)
- **Location:** Definition src/core/ncm.c:193; first statement src/core/ncm.c:201, `*err = "";`; 16 unguarded writes in total in this one function. Declaration include/pchie_c/ncm.h:78-84.
- **Affected behavior:** A caller passing NULL for err crashes (JD's note: "possible 0xc0000005"); because the unguarded write is the function's first statement, even a successful call crashes a NULL-err caller. Elsewhere the codebase guards with `if (err) *err = ...` (verified for src/core/receipt.c by Crew B), so the unguarded write breaks the house's own safer habit. Crew B's census (B-001) shows ncm_bind is the worst instance of a 19-public-function family, which is why the classification is High.
- **Corrections to the seeded record (Crew B, verified at 3b55247):** (1) the declaration is at include/pchie_c/ncm.h:78-84, not :62 as first recorded (line 62 sits inside pchie_ncm_gen_max_span). (2) "No in-tree callers" holds only for src/: tests/test_ncm_join.c calls the function at lines 110, 140, 152, and 663, all passing a valid &err, so no current caller triggers the crash. The original Medium classification rested on the no-callers premise; with the family census in hand the finding follows B-002 at High.
- **Proposed correction:** Guard the write the way the rest of the codebase does, and audit every err-taking function for the same pattern (done: Crew B's census, B-001 and B-003).
- **Acceptance test:** A fixture calling the function with err = NULL completes without a crash and returns the same result as with a valid err pointer (Crew B's precise form: pchie_ncm_bind(&b, &d, &c, head, NULL, 0, NULL) on passing and failing inputs; tests/test_ncm_join.c still passes).

### JD-F4: Error strings as literals in .c files; JD's header-constants rule

- **Classification:** Low
- **Status:** Confirmed (state verified in the audit record; extent measured by Crew B)
- **Location:** Seeded from src/core/ncm.c; applies tree-wide as a rule. Extent measured by Crew B (finding B-006, Medium, Confirmed): 303 direct literal `*err = "..."` assignments across src/, 249 distinct strings, one condition ("out of memory") in at least seven spellings; JD's rule is met for protocol identifiers throughout and for error strings only three times (PCHIE_ANCHOR_BUSY, PCHIE_NEML_BUSY, PCHIE_MIRROR_PREVIEW_ERR).
- **Affected behavior:** Diagnostic string constants are written as literals inside .c code. JD's settled rule (2026-12-24, confirmed by JD as a rule): string constants are #define symbolic constants with ALL-UPPERCASE names, declared in the headers, NOT static const (a static const becomes a named object in the compiled binary's data section; a define is resolved by the compiler with no per-translation-unit object). The rule also serves readability for humans and crews and cuts error rates.
- **Proposed correction:** Move string constants into headers as #define constants per the rule, starting with ncm.c.
- **Acceptance test:** No diagnostic string literals remain in the remediated files; binary behavior unchanged.

### JD-F5: Magic number 48 in ncm.c

- **Classification:** Low
- **Status:** Confirmed
- **Location:** src/core/ncm.c:251, `char tname[48];` (exact line verified by Crew B at 3b55247; filled at :252, longest possible content 23 bytes, the 48 nowhere explained)
- **Affected behavior:** The 48 is unnamed; its required size is not derivable at the call site.
- **Proposed correction:** Named constant in the header.
- **Acceptance test:** Constant in place; buffer behavior unchanged.

### JD-F6: Magic number 16 in ncm.c

- **Classification:** Low
- **Status:** Confirmed
- **Location:** src/core/ncm.c:274, `char idbuf[16]` (exact line verified by Crew B at 3b55247; filled at :275, longest possible content 11 bytes, the 16 nowhere explained)
- **Affected behavior:** The 16 is unnamed. JD's suggested name: MAX_ID_BUF.
- **Proposed correction:** Named constant in the header.
- **Acceptance test:** Constant in place; buffer behavior unchanged.

### JD-F7: Unexplained + 5 in ncm.c length computation

- **Classification:** Low
- **Status:** Confirmed (question answered in the audit record)
- **Location:** src/core/ncm.c:277, `size_t ml = strlen(nm) + 5;` (exact line verified by Crew B at 3b55247; the malloc is at :278, the snprintf at :284)
- **Affected behavior:** The 5 is the length of the prefix "ncm:" (4 chars) plus the NUL terminator. As a bare literal it can silently drift from the snprintf format that uses it.
- **Proposed correction:** `sizeof("ncm:")`, which cannot drift from the literal it measures.
- **Acceptance test:** Computed lengths identical for all inputs; the literal 5 gone.

### JD-F8: Struct declared bare, then memset, in ncm.c

- **Classification:** Low
- **Status:** Confirmed
- **Location:** src/core/ncm.c:285 (declaration) and :286 (memset), `pchie_htn_method_desc md;` followed by `memset(&md, 0, sizeof md);` (exact lines verified by Crew B at 3b55247, finding B-011, which lists 92 declare-then-memset instances in src/ as a floor for Crew F's tree-wide census)
- **Affected behavior:** JD's rule: a struct is initialized at declaration (`= {0}` or a full declared initializer), never declared bare and then memset. The memset form is equivalent here but contradicts the house rule and costs a call.
- **Proposed correction:** Initialize at declaration. Crew F samples the tree for the declare-then-memset pattern's frequency.
- **Acceptance test:** Pattern gone from remediated files; behavior unchanged.
- **Formalization (JD, 2026-12-24):** this instance is the seed of a formal tree-wide rule, stated in full under Standing rules below. Crew F owns the rule for the audit and has completed the full census (finding F-002): 206 declare-then-memset instances tree-wide (src/ 96, tests/ 80, tools/ 30, none in include/, fuzz/, accel/), each with exact declaration and memset lines in the census table appended to PCHIE-SOURCE-AUDIT-REPORT.md. This seed instance is census row M-012. Crew B's src/ scan (B-011) listed 92 instances under a narrower adjacency method and is a subset floor; the two counts differ by method, and Crew F's census is the authoritative list. Crews A and E (and Wave 2 crews C, D, G) also report every instance in their territories.

### JD-F9: Struct definitions not one field per line (htn.h)

- **Classification:** Low
- **Status:** Confirmed at the pre-format parent; NOT PRESENT at the reviewed commit. Closed by the baseline format commit itself; preserved here as history, per the directive's rule that no historical finding is erased. (Verified by Crew F at 3b55247, finding F-006.)
- **Location:** As recorded by JD from the tree he read: include/pchie_c/htn.h, pchie_htn_method_desc (fields sharing lines: `const uint32_t *subtasks; size_t n_subtasks;` on one line, three fields on the next). At the reviewed commit 3b55247 the struct occupies include/pchie_c/htn.h:79 to :91, one field per line, and a tree-wide search for two typed declarations on one line returns zero hits in first-party headers and .c files. JD's reading is verified against the parent 628754f, where the shared lines exist in pchie_htn_method_desc and in pchie_htn_domain; commit 3b55247 changed htn.h by 106 insertions and 47 deletions and split every shared line.
- **Affected behavior:** At the parent, the neighboring pchie_htn_method struct in the same header kept one field per line, so the file disagreed with itself. JD's rule: one field per line in definitions, as in initializers. At the reviewed commit the divergence no longer exists.
- **Proposed correction:** One field per line in struct definitions tree-wide.
- **Acceptance test:** Definitions conform; the format configuration or a check enforces it where expressible.

## Standing rules from JD's audit (context for Phase 4, not findings)

- Function naming: the lowercase module tag stays lowercase, the verb after it is capitalized (pchie_BytesPut, pchie_NCM_Bind). Existing names predate the rule; renaming is a Phase 4 question for JD, not an audit finding.
- String constants: #define, ALL-UPPERCASE, in headers (see JD-F4).
- Structs initialized at declaration (see JD-F8); one field per line in definitions and initializers (see JD-F9).
- **The declare-then-memset rule, formalized by JD on 2026-12-24 (workstream F owns it in this audit; all crews apply it when they encounter it):** struct initializations must NOT use memset right after the struct is declared. A struct is initialized at its declaration... either zero-initialized (= {0}) or with each field set individually to the values needed. Every declare-then-memset instance found during Phase 2 inspection goes into this register as a rule violation lead with exact locations. This formalizes the rule JD first stated in his own hand-annotation on pchie_ncm_bind during his Christmas audit (seed instance: JD-F8).
- **Reference exemplar for the rule (JD, 2026-12-24, from his own hand-restructured pchie_NCM_Bind; entered verbatim; this is the standard workstream F measures against):**

```c
pchie_htn_task_desc td =
{
	tid,
	tname,
	true,
	NULL,
	0,
	NULL,
	0
}; // all structure inits should be declared like a structure is.
```

  JD's annotation is the rule's caption: "all structure inits should be declared like a structure is." The initializer is written expanded, one field per line, in declaration order, mirroring the struct definition's own shape. Combined with the rule above: initialized at declaration (= {0} or field by field with needed values), never declare-then-memset.
- Single-statement guards ride on the if's line; a function call as an if body gets its own line (the second half is a written convention the formatter cannot express).

## Reserved

- The 2026-12-24 cross-machine training parity failure (PARITY GATE: FAIL) is preserved as a historical determinism finding. Crew C enters it in the determinism section of this register as its first item, with the quantification from the parity gate report (checkpoint hashes differ; first divergence at dream 1, weight_delta_l2 relative difference about 8e-08; trajectories and scores identical). It is not remediated, reclassified, or softened by this audit.
- The standing test limitations WF-06 (visnav extract step BLOCKED on this bench) and the mj_hemi gates (NOT RUN on this bench) are recorded in PCHIE-SOURCE-AUDIT-REPORT.md and are not findings against the code.

## Crew findings

(Appended as the Phase 2 workstream crews report: A memory safety, B API contracts, C determinism, D concurrency, E verification and authorization, F style and maintainability, G performance.)

Credit: Elfie, Grok Bot, Gizmo.

## Crew B findings: API contracts and error handling (landed 2026-12-24)

Full text and evidence: PCHIE-API-CONTRACT-REVIEW.md (the crew's review) and the crew findings file held by the coordinator. Count: 13 findings, all Confirmed, 0 Suspected. Critical 0, High 2, Medium 4, Low 5, Informational 2. Method headline: census of all 158 function definitions in src/ taking `const char **err` (126 public header declarations); per-write guard analysis of all 328 direct `*err =` writes; 12 headers read in full, 5 more read deeply by targeted sampling, the remaining 68 sampled via keyword census and the full err-declaration grep. No builds were run by this crew; the audit tree's git status stayed clean.

### B-001: Unguarded writes through the optional err parameter in 19 public functions

- **Classification:** High
- **Status:** Confirmed
- **Locations:** 19 public functions, 97 unguarded `*err = ...` writes; first unguarded write per function: src/auth/stream_auth.c:69 pchie_tesla_schedule_check (4 unguarded); src/auth/stream_auth.c:119 pchie_tesla_keychain_init (3); src/auth/stream_auth.c:310 pchie_tesla_sender_emit (3); src/auth/stream_auth.c:346 pchie_tesla_sender_finish (2); src/core/ncm.c:201 pchie_ncm_bind (16, see B-002); src/core/pch_stack.c:355 pchie_joined_checkpoint (6); src/core/pch_stack.c:411 pchie_joined_step_back (8); src/core/pch_stack.c:1180 pchie_ncm_span_propose (9); src/harness/harness_core.c:525 pchie_side_log_append (3); src/maze/mirror_sim.c:206 pchie_mirror_preview_request (1); src/research/research_layers.c:772 pchie_frozen_dyn_from_canonical (11); src/rl/rl_core.c:137 pchie_may_step_back (2); src/rl/rl_core.c:561 pchie_rl_tokenize_untrusted (4); src/rl/rl_layers.c:1054 pchie_parse_label_json (10); src/trace/retry.c:225 pchie_rh_prime (3); src/trace/retry.c:280 pchie_rh_rank (4); src/trace/stageb.c:467 pchie_sb_attempt_model (2); src/trace/trace.c:238 pchie_trace_l1_key_write_readable (3); src/trace/trace.c:312 pchie_trace_l1_run (3)
- **Affected behavior:** A caller passing NULL for err, which the API family's own convention permits (132 of 158 definitions accept it safely), writes through a null pointer and crashes. Census totals: 328 direct `*err =` writes, 105 unguarded, in 23 confirmed functions (19 public here, 4 static in B-003); the other definitions are safe (57 guarded direct, 31 via guarded helpers, 44 delegation-only, 2 deliberately (void)err). One script-flagged function, mj_parse, was cleared by hand: it sink-redirects NULL at src/core/minijson.c:606-607. No in-tree caller passes a literal NULL err today; the defect is latent and real against the family's convention.
- **Proposed correction:** Guard every write (`if(err) *err = ...`), or adopt the mj_parse sink pattern at function entry, or route through a guarded local helper; state the convention once in include/pchie_c/common.h.
- **Acceptance test:** For each of the 19 functions, a regression call with err = NULL on a failing input path returns false without crashing (under AddressSanitizer); plus a source scan showing zero unguarded `*err =` writes in err-taking definitions.

### B-002: Seeded finding verified: pchie_ncm_bind (JD-F3)

- **Classification:** High
- **Status:** Confirmed, with two corrections to the seeded record (both folded into JD-F3 above)
- **Location:** Definition src/core/ncm.c:193; first write src/core/ncm.c:201; 16 unguarded writes at lines 201, 204, 209, 215, 220, 225, 231, 236, 241, 248, 256, 262, 270, 281, 304, 309. Declaration include/pchie_c/ncm.h:78-84 (not :62); test callers at tests/test_ncm_join.c:110, 140, 152, 663, all non-NULL.
- **Affected behavior:** The worst single instance of B-001: the function's first statement dereferences err, so even a successful call crashes a NULL-err caller.
- **Proposed correction:** As B-001; the sink pattern or a single entry guard fits this function with the least churn.
- **Acceptance test:** pchie_ncm_bind called with err = NULL on passing and failing inputs returns the correct bool without crashing; tests/test_ncm_join.c still passes, including the message comparison at line 152.

### B-003: Unguarded writes in 4 static helpers, with transitive exposure through public wrappers

- **Classification:** Medium
- **Status:** Confirmed
- **Locations:** src/anchor/anchor_cli.c:561 load_policy (2 unguarded writes; the same function also calls the guarded seterr_local at :535, so one function mixes both practices); src/anchor/anchor_cli.c:614 check_policy (1); src/auth/stream_auth.c:259 queue_disclosure (3); src/runtime/kv_pool.c:315 kv_read (2). Transitive exposure: pchie_kv_k_read (src/runtime/kv_pool.c:327) and pchie_kv_v_read (:332) forward err unchanged to kv_read, under a header contract (include/pchie_c/kv_pool.h:79) that never says err itself may be NULL; pchie_tesla_sender_init (src/auth/stream_auth.c:234) forwards err to pchie_tesla_keychain_init (B-001).
- **Affected behavior:** The B-001 hazard one call level down; Medium because the helpers are reachable only through the listed wrappers.
- **Proposed correction:** Guard the writes in the four helpers; the wrappers then inherit safety.
- **Acceptance test:** pchie_kv_k_read with err = NULL and an out-of-range layer returns NULL without crashing; pchie_tesla_sender_init with err = NULL and a short seed returns false without crashing.

### B-004: Three public functions accept err and never write it; headers do not disclose this

- **Classification:** Medium
- **Status:** Confirmed
- **Locations:** pchie_verify_bundle (declared include/pchie_c/receipt.h:342) and pchie_verify_bundle2 (:360), defined src/core/receipt.c:2121 and :2136, both delegating to verify_bundle_impl (src/core/receipt.c:1555) whose second statement is `(void)err;` at :1566, commented "outcomes are reported through the result struct, not an error string". pchie_anchor_inspect (declared include/pchie_c/anchor.h:249), defined src/anchor/anchor_recovery.c:417, delegating to inspect_ex (:177) with `(void)err;` at :179, similarly commented.
- **Affected behavior:** Deliberate and commented in the implementations, but undisclosed in the headers: a caller reading *err after a false return from these functions reads stale or uninitialized text as the failure reason.
- **Proposed correction:** One sentence in each header declaration: err is accepted for signature uniformity and never written; outcomes are reported through the result struct. No code change.
- **Acceptance test:** Documentation check: a header reader can state the err behavior of all three functions without opening the .c file.

### B-005: No header states whether err may be NULL; the convention exists only as implementation habit

- **Classification:** Medium
- **Status:** Confirmed
- **Locations:** include/pchie_c/common.h (58 lines) documents the pchie_err struct at lines 16-31 and says nothing about the `const char **err` convention used by 126 public declarations. Silent declarations spot-verified: include/pchie_c/ncm.h:77, stream_auth.h:4, kv_pool.h:79, minijson.h:73-74, source_capture.h:56-73, run_manifest.h:148 and :155. Contrast: the sibling pchie_err idiom documents it (include/pchie_c/interleave_text.h:50, interleave_vision.h:108) and its writer is NULL-safe at its root (src/common.c:10). Only 43 of 85 public headers mention NULL anywhere, for any parameter.
- **Affected behavior:** A caller cannot learn from any header which behavior a given err-taking function has; this is exactly how the 23 unsafe functions of B-001 and B-003 stay invisible.
- **Proposed correction:** One contract paragraph in include/pchie_c/common.h: err is always optional, never dereferenced unguarded, *err contents on success defined, messages point at static storage. Then make B-001 and B-003 true of the tree.
- **Acceptance test:** The paragraph exists; the B-001 scan passes; every err-taking declaration inherits the common.h contract or states its deviation (as B-004 requires).

### B-006: Diagnostic strings live as literals in .c files, repeated and divergent

- **Classification:** Medium
- **Status:** Confirmed
- **Locations and counts:** 303 direct literal `*err = "..."` assignments across src/, 249 distinct strings. "out of memory" appears 20 times bare across 9 files, plus at least six prefixed variants ("receipt: out of memory" 4, "manifest: out of memory" 3, "source capture: out of memory" 3, "trust policy: out of memory" 2, "ratchet genesis: out of memory" 2, "run session: out of memory (C1-R01)" 2): one condition, at least seven spellings. In src/anchor/anchor.c the literal "bad hex" is passed to seterr 5 times, "bad field" 4 times across the anchor files. ncm.c (seed JD-F4): all 16 pchie_ncm_bind messages are literals (src/core/ncm.c:201-309), including "add_method" written at :281, :304, :309 for three different failure causes. The literals are load-bearing: tests compare them exactly (tests/test_ncm_join.c:152). JD's header-constant rule is met for protocol identifiers throughout (for example include/pchie_c/receipt.h:30 and :37, chain.h:75, run_close.h:66, rl_layers.h:261) and for error strings only three times (PCHIE_ANCHOR_BUSY anchor.h:17, PCHIE_NEML_BUSY neml.h:243, PCHIE_MIRROR_PREVIEW_ERR mirror_sim.h:81).
- **Affected behavior:** No single place defines the diagnostic vocabulary; identical failures report different strings by file, different failures share one string, and consumers matching on message text depend on literals scattered across .c files.
- **Proposed correction:** Per-module error-string constants in the module's public header, named per JD's rule, starting with the "out of memory" family and ncm.c; keep string text byte-identical in the move.
- **Acceptance test:** Grep for `\*err = "` in src/core/ncm.c returns zero; the "out of memory" family resolves to at most one constant per module; tests/test_ncm_join.c passes unchanged.

### B-007: No machine-readable error codes for the string-err APIs; five error idioms coexist

- **Classification:** Low
- **Status:** Confirmed
- **Locations:** Idiom 1, `const char **err`: 126 header declarations, 158 src/ definitions. Idiom 2, `pchie_err *` fixed-buffer struct (include/pchie_c/common.h:18-21, PCHIE_ERR_CAP 1200 at :14): 128 header declarations. Idiom 3, `pchie_htn_err *` (include/pchie_c/htn.h:118-126). Idiom 4, caller buffer `char *err, size_t err_cap`: one function, pchie_anchor_lock_acquire (include/pchie_c/anchor.h:38). Idiom 5, error text in result structs: include/pchie_c/kv_pool.h:45, stream_auth.h:177, pch_stack.h:133, receipt.h:209, anchor.h:244. No enumerated error code type exists for idioms 1, 2, or 4; the tree does use enums for verdict domains (receipt.h:288-294, anchor.h:214-221, stream_auth.h:108-113) and a full status enum with name function in include/pchie/pchie_ternary_convert.h:65-79.
- **Affected behavior:** Programmatic handling of core API failures is string matching; five idioms impose five caller disciplines for one conceptual operation.
- **Proposed correction:** Per the directive, introduce a stable enumerated code alongside (not instead of) the human-readable string for the core families, following the ternary_convert_status pattern; strings and codes stay separate.
- **Acceptance test:** A caller can distinguish at least the allocation-failure, invalid-argument, and refusal cases of pchie_receipt_parse and pchie_manifest_parse by code, without strcmp on the message.

### B-008: JD seed findings in ncm.c verified: magic values 48, 16, +5

- **Classification:** Low
- **Status:** Confirmed (all three, exact locations; these are JD-F5, JD-F6, JD-F7 with their lines now fixed in the seed entries)
- **Locations:** src/core/ncm.c:251 `char tname[48]` (content bound 23 bytes); src/core/ncm.c:274 `char idbuf[16]` (content bound 11 bytes; JD's suggested name MAX_ID_BUF); src/core/ncm.c:277 `strlen(nm) + 5` (the 5 is sizeof("ncm:") by construction).
- **Affected behavior:** No defect today (buffers oversized, snprintf-bounded); readability and drift risk only.
- **Proposed correction:** Named constants in include/pchie_c/ncm.h; the +5 written as sizeof("ncm:").
- **Acceptance test:** The three literals gone from src/core/ncm.c; tests/test_ncm_join.c passes.

### B-009: kv_pool.h states two contradictory thread contracts

- **Classification:** Low
- **Status:** Confirmed (flagged for Crew D's concurrency pass as a cross-reference)
- **Location:** include/pchie_c/kv_pool.h:15-17 ("a pool is NOT thread-safe... single coordinator thread") versus :79 ("Thread-safe reads") on the read functions. The reads take a const pool pointer, but the pool carries mutable audit scratch (kv_pool.h:46-55).
- **Affected behavior:** A caller trusting line 79 could read from a second thread while the coordinator mutates the pool, against the contract at lines 15-17.
- **Proposed correction:** Qualify or delete "Thread-safe reads" at :79 so the header speaks once.
- **Acceptance test:** Documentation check: the header contains exactly one thread contract.

### B-010: anchor.h leaves an ownership question unanswered in its own comment

- **Classification:** Low
- **Status:** Confirmed
- **Location:** include/pchie_c/anchor.h:132-133: the comment on pchie_ratchet_file_generation reads `/* "" if not a ratchet file; pointer is static/owned? returned via buf */`, a question mark where the ownership answer belongs. A copying sibling exists immediately below at :135.
- **Affected behavior:** A caller cannot tell whether the returned pointer may be stored, must be copied before the next call, or is callee-owned; for a generation identifier, storing an overwritten pointer would corrupt comparisons silently.
- **Proposed correction:** State the lifetime in the comment, or deprecate the bare form in favor of the _copy form.
- **Acceptance test:** Documentation check: the comment answers the question it currently asks.

### B-011: Declare-then-memset instances in src/ (JD's rule; floor for Crew F's census)

- **Classification:** Low
- **Status:** Confirmed as rule-violation leads for Crew F's tree-wide census (method stated by Crew B; five instances additionally verified by direct reading: src/anchor/anchor.c:1250-1251, src/anchor/anchor.c:1874-1875, src/trace/retry.c:211-212, src/ternary/pchie_gguf_reader.c:322-324, src/ternary/pchie_ternary_convert.c:267-274)
- **Method:** Scan of src/**/*.c for `memset(&var, 0, sizeof ...)` where a bare declaration of var immediately precedes it and the memset is the first touch of var. 96 such memset sites exist in src/; 92 matched the bare-declaration pattern. This list is a floor for src/, not a completeness claim for wider separations; Crew F's census is authoritative tree-wide. (Reconciliation, added when the census landed: Crew F's census, finding F-002, counts 96 instances in src/ under its wider pairing method, which reconciles exactly against all 209 tree-wide `memset(&name, 0, ...)` calls; the 4-instance difference from this list is the pairing window, and every instance in this list appears in the census.) Separately noted, not counted: 34 sites of `memset(out, 0, sizeof(*out))` on caller-provided out pointers; disposition is JD's and Crew F's. The seed instance is JD-F8 (src/core/ncm.c:285, 286). Note the same struct is initialized at declaration, in compact form, at src/core/ncm.c:267, two dozen lines from the violation.
- **Instances (file: declaration line, memset line):**
  - src/anchor/anchor.c: 1250, 1251; 1874, 1875
  - src/anchor/anchor_cli.c: 1171, 1172; 1282, 1283; 1369, 1370
  - src/anchor/anchor_recovery.c: 255, 256
  - src/auth/stream_auth.c: 521, 522; 779, 780; 782, 783
  - src/core/htn.c: 119, 120; 566, 567
  - src/core/ncm.c: 285, 286
  - src/core/pch_stack.c: 382, 383; 899, 900; 1081, 1082; 1110, 1111; 1225, 1226
  - src/core/receipt.c: 985, 986; 1048, 1049
  - src/core/rl_flags.c: 11, 12; 62, 63; 190, 191
  - src/core/search.c: 89, 90; 475, 476
  - src/harness/body.c: 328, 329; 762, 763
  - src/harness/glimmer_process.c: 98, 99; 110, 111; 117, 118; 445, 446; 458, 459; 465, 466
  - src/harness/reflect.c: 388, 389
  - src/hemi_driver.c: 103, 104; 232, 233; 255, 256; 1281, 1282
  - src/hemi_set.c: 248, 249
  - src/hemi_spawn.c: 183, 184; 186, 187
  - src/maze/gauntlet.c: 144, 145
  - src/maze/headless_maze.c: 415, 416; 549, 550; 815, 816; 1257, 1258
  - src/mcp/mcp_stdio.c: 159, 160; 191, 192; 199, 200
  - src/neml/neml.c: 65, 66; 81, 82; 114, 115; 207, 208; 291, 292
  - src/research/constraint.c: 21, 22; 1013, 1014; 1085, 1086
  - src/research/maze_advisor.c: 352, 353; 537, 538
  - src/research/research_layers.c: 24, 25; 51, 52; 1072, 1073; 1112, 1113
  - src/rl/maze_rl.c: 79, 80; 170, 171; 219, 220; 284, 285; 299, 300; 504, 505; 709, 710; 1101, 1102
  - src/rl/rl_core.c: 401, 402
  - src/rl/rl_layers.c: 380, 381; 593, 594; 766, 767
  - src/scaled_pit_maze.c: 97, 98
  - src/ternary/pchie_gguf_reader.c: 322, 324
  - src/ternary/pchie_safetensors_json.c: 630, 631
  - src/ternary/pchie_ternary_convert.c: 267, 273; 268, 274
  - src/ternary/pchie_ternary_convert_nocuda.c: 12, 13
  - src/trace/retry.c: 211, 212; 239, 240; 288, 289
  - src/trace/stageb.c: 402, 403
  - src/trace/stageb_maze.c: 377, 378; 595, 596; 965, 966; 978, 979; 1048, 1049; 1305, 1306; 1311, 1312
  - src/trace/trace.c: 324, 325
- **Affected behavior:** None functional; memset zeroing is semantically the = {0} the rule asks for. The finding is rule conformance and readability, recorded because JD formalized the rule on 2026-12-24 and Crew F's census consumes exact locations.
- **Proposed correction:** Rewrite each instance as a declaration initializer: = {0} where zero is the intent, field by field in the exemplar's expanded form where specific values are needed.
- **Acceptance test:** The scan returns zero matches in src/; build and existing tests pass unchanged.

### B-012: Public struct in minijson.h exposes pure implementation bookkeeping

- **Classification:** Informational
- **Status:** Confirmed
- **Location:** include/pchie_c/minijson.h:36-37: mj_value carries `size_t str_cap_, arr_cap_, obj_cap_;` (comment: "charge bookkeeping: the original's capacities"). With this one exception, no public header was found exposing third-party or platform internals (Monocypher types, for example, do not appear in receipt.h despite the implementation using them).
- **Proposed correction:** None required; if the parser internals are revisited, a private extension struct or opaque handle would remove them.
- **Acceptance test:** None (informational).

### B-013: Positive observations: the safe patterns already exist inside the tree

- **Classification:** Informational
- **Status:** Confirmed
- **Locations:** The NULL-sink pattern at src/core/minijson.c:606-607. All four file-local err writer helpers guard (seterr src/anchor/anchor.c:25-29 and src/anchor/anchor_fs.c:26-30; seterr_local src/anchor/anchor_cli.c:535-538; rc_err src/core/run_close.c:21-24). pchie_err_set is NULL-safe at its root (src/common.c:10). Header documentation at its best is genuinely complete against the directive's contract list: include/pchie_c/receipt.h, run_close.h, source_capture.h, kv_pool.h (subject to B-009), anchor.h. The gap is not capability; the err contract (B-005) is the one clause even these headers omit.
- **Proposed correction:** None. Recorded so Phase 4 remediation copies in-tree patterns rather than importing new ones.
- **Acceptance test:** None (informational).


## Crew F findings: JD Style and maintainability (landed 2026-12-24)

Full text and evidence: the crew findings file held by the coordinator; summary in the Workstream F section of PCHIE-SOURCE-AUDIT-REPORT.md, whose appendix carries the full census table. Count: 12 findings plus the 206-row census. Critical 0, High 0, Medium 0, Low 7 (F-001, F-002, F-003, F-004, F-005, F-007, F-008), Low and Suspected 1 (F-009), Informational 3 (F-006, F-011, F-012), Informational and Suspected 1 (F-010). Tooling: clang-format 18.1.3 in check mode only; no source modified; compilation and test-suite runs NOT RUN by this crew (outside its charter, and no finding depends on them).

### F-001: Unnamed minimum capacity 64 in the grow idiom, 21 sites

- **Classification:** Low
- **Status:** Confirmed (this is JD-F1 with its full extent)
- **Locations:** JD's four named sites: src/core/chain.c:30; src/anchor/anchor_recovery.c:286; src/anchor/anchor_recovery.c:311; src/harness/glimmer_process.c:193. Seventeen further sites found by sweep: src/common.c:38, src/harness/pet_seat.c:23, src/hemi_driver.c:402, src/hemi_driver.c:587, src/hemi_set.c:237, src/hemi_spawn.c:33, src/maze/headless_maze.c:48, src/neml/neml.c:411, src/research/research_layers.c:193, src/runtime/g4_hemi_backend.c:91, src/runtime/gguf.c:371, src/ternary_folder.c:196, src/vision/interleave_vision.c:44, accel/cuda/g4_cuda_backend.c:104, tests/test_minijson_limits.c:31, tests/test_tesla_stream.c:90. Total 21 (19 in src/ and accel/, 2 in tests/). No named initial-capacity constant exists anywhere in the tree (INIT_CAP, INITIAL_CAP, DEFAULT_CAP, MIN_CAP searched: zero hits). Five further bare `: 64` occurrences were reviewed and excluded as non-capacity values (src/hemi_driver.c:179; src/hemi_world.c:44, 45, 46, 47; tests/test_ternary_research.c:399).
- **Affected behavior:** None functional. A reader cannot tell whether the 21 bare 64s are one shared policy or 21 independent choices.
- **Proposed correction:** One named constant per owning module, or one shared constant in an appropriately scoped header, used at all 21 sites.
- **Acceptance test:** Grep for the ternary capacity pattern returns zero bare `: 64` capacity fallbacks; full test suite result unchanged.

### F-002: Declare-then-memset census: 206 struct instances tree-wide

- **Classification:** Low (rule violation, maintainability), every instance
- **Status:** Confirmed
- **Locations:** All 206 instances, each with declaration and memset lines, type, and variable, are in the census table (M-001 to M-206) appended to PCHIE-SOURCE-AUDIT-REPORT.md. By directory: src/ 96, tests/ 80, tools/ 30, include/ 0, fuzz/ 0, accel/ 0. The seed instance (JD-F8) is M-012.
- **Method:** Comment-stripped and string-stripped search for `memset(&NAME, 0, sizeof ...)` and the bare-name form over all first-party .c and .h files; pairing to the nearest preceding bare declaration of the same name within 300 lines, no pair crossing a function boundary. Reconciliation is exact: a raw grep returns 209 tree-wide `memset(&name, 0, ...)` calls, all with sizeof sizes; 206 are census instances and 3 are documented mid-function resets in tests/test_body.c (memsets at lines 231, 241, 441 of a variable whose first memset, line 216, is census instance M-101). Every instance with a declaration-to-memset gap of 6 or more lines in src/ and tools/ was read in context.
- **Stated blind spots (Crew F, verbatim in substance):** memset through a pointer alias or of a pointed-to struct (the *_init idiom) is deliberately excluded as out of the rule's scope; zeroing by a non-memset route was not searched; a declaration and memset separated by more than 300 lines, or in a form both passes missed, could escape, with the 209-occurrence reconciliation bounding the risk; 21 memsets zeroing just-declared arrays are documented separately and excluded (arrays are not structs), plus 4 array resets in tests/test_body.c.
- **Affected behavior:** None functional identified; in every inspected instance the memset is the variable's first initialization and precedes any read. A full use-before-initialization analysis belongs to Crew A; this census makes no correctness claim beyond the inspected spots.
- **Proposed correction:** Convert each instance to initialization at declaration, = {0} or the expanded field-by-field exemplar form where fields are then set individually.
- **Acceptance test:** The census detector re-run after remediation returns zero struct instances; full test suite result unchanged.

### F-003: pchie_ncm_bind at 3b55247: 121 lines, 15 return-false exits

- **Classification:** Low
- **Status:** Confirmed (this is JD-F2 with its counts fixed at the reviewed commit; see the JD-F2 entry)
- **Location:** src/core/ncm.c:193 to :313. The 15 `return false` exits are at lines 205, 210, 216, 221, 226, 232, 237, 242, 249, 257, 263, 271, 282, 305, 310; `return true` at :312.
- **Affected behavior:** None. Maintainability: one function carrying 15 validation exits is a candidate for a validation-helper split; its error strings repeat ("add_method" at :281, :304, :309 for three different failure points; the string aspect is Crew B's B-006).
- **Proposed correction:** Extract the precondition checks into a static validation helper; give each failure point a distinct error string.
- **Acceptance test:** Line and exit counts re-measured; existing ncm tests pass unchanged; each failure point produces a distinct error string.

### F-004: Fixed-size name buffers in ncm.c with unexplained sizes

- **Classification:** Low
- **Status:** Confirmed (JD-F5 and JD-F6, jointly with Crew B's B-008)
- **Locations:** src/core/ncm.c:251 `char tname[48]` (longest possible output 23 bytes); src/core/ncm.c:274 `char idbuf[16]` (longest possible output 11 bytes). Both snprintf with sizeof, so neither can overflow.
- **Affected behavior:** None identified; the sizes are unexplained magic values.
- **Proposed correction:** Size each buffer from the format it holds, or add a named constant with a one-line derivation comment (JD's suggested name for the id buffer: MAX_ID_BUF).
- **Acceptance test:** Buffer-size expressions at both sites are self-deriving or named; existing ncm tests pass unchanged.

### F-005: size_t ml = strlen(nm) + 5 in ncm.c

- **Classification:** Low
- **Status:** Confirmed (JD-F7)
- **Location:** src/core/ncm.c:277; the malloc is at :278, the snprintf at :284.
- **Affected behavior:** None; the arithmetic is correct (4-char prefix "ncm:" plus terminator). The bare 5 is unexplained at the site and silently becomes wrong if the prefix changes.
- **Proposed correction:** Write the size as strlen(nm) + sizeof "ncm:".
- **Acceptance test:** No bare + 5 remains at the site; existing ncm tests pass unchanged.

### F-006: Seed item (f), htn.h shared field lines: NOT PRESENT at 3b55247

- **Classification:** Informational
- **Status:** Confirmed (as a negative result at this commit; JD-F9 carries the full record)
- **Evidence:** pchie_htn_method_desc occupies include/pchie_c/htn.h:79 to :91 at 3b55247, one field per line; the refined tree-wide search for a line carrying two typed declarations returns zero hits in first-party headers and .c files. JD's reading is verified against the parent 628754f, where the shared lines exist; the format commit resolved it.
- **Proposed correction:** None. Recorded so the register does not carry a stale finding.
- **Acceptance test:** NOT RUN (nothing to correct); the zero-hit search is the standing check.

### F-007: Comma-separated multi-variable declarations in headers: 504 pattern hits in include/

- **Classification:** Low
- **Status:** Confirmed (as a pattern count; method stated by Crew F)
- **Locations:** 504 lines across 66 header files in include/ match one declaration statement naming two or more variables. Verified examples: include/pchie_c/anchor.h:164 (`size_t n, cap;`); include/pchie_c/ascii_obs.h:14; include/pchie_c/budget_harness.h:13 (six variables on one line); include/pchie_c/budget_harness.h:31 (four on one line). The pattern also appears 7 times in src/ headers and 2 times in tests/ headers.
- **Affected behavior:** None functional. Distinct from F-006: no two declarations share a line at this commit, and clang-format neither creates nor removes this pattern, so it survives the format pass untouched. It runs against the same one-name-per-line spirit as JD's exemplar standard: a reader scanning for one field can miss the later names, and a per-variable comment cannot attach.
- **Proposed correction:** Split comma-separated declarations to one variable per line as files are next touched; no mass rewrite in this audit.
- **Acceptance test:** Pattern count in include/ reported again after any remediation pass; no PASS or FAIL is claimed by this finding.

### F-008: Magic-number density in production and tool sources: measurement

- **Classification:** Low
- **Status:** Confirmed (as a measurement; no threshold verdict claimed)
- **Method:** All 125 .c files under src/, accel/, fuzz/, tools/ (tests excluded); comments, string and char literals stripped; preprocessor lines skipped; literals equal to 0 or 1 excluded. The count is an upper-bound density, because a text method cannot separate data values from policy values.
- **Result:** 7,508 bare literals over 69,825 lines, 107.5 per 1,000 lines. Densest files are SHA-256 constant tables (src/sha256.c, 1,146.2 per 1,000; src/ternary/pj_sha256.c, 1,126.0 per 1,000), which the density does not indict, and a numerical kernel (src/pc_math.c, 401.3). First candidates for a human naming pass: src/vision/visnav.c (170 literals, 283.8 per 1,000) and src/harness/pet_seat.c (182 literals, 260.4 per 1,000). Worst by raw count: tools/pchie_ternary_measure.c 437, src/anchor/anchor.c 408, src/core/receipt.c 307.
- **Affected behavior:** None. This finding hands Crews A and G a ranked reading list; it asserts no specific literal is wrong.
- **Proposed correction:** A human pass over src/vision/visnav.c and src/harness/pet_seat.c first, naming policy values and leaving data values bare.
- **Acceptance test:** NOT RUN. Re-measurement with the same method after any naming pass is the comparison.

### F-009: Compressed one-line struct initializers diverge from JD's exemplar form

- **Classification:** Low
- **Status:** Suspected (the count is a pattern sample; every named example is Confirmed by direct read)
- **Locations (confirmed examples):** src/core/ncm.c:267 (the very declaration JD hand-restructured into the exemplar, `pchie_htn_task_desc td = {tid, tname, true, NULL, 0, NULL, 0};`); src/core/search.c:49 (9 fields, all bare values); src/core/minijson.c:608; src/core/chain.c:787; src/core/join.c:190; src/core/pch_stack.c:1092; src/auth/stream_auth.c:506, :511, :516.
- **Affected behavior:** None functional. Positional one-line initializers are the fragile form: inserting a field in the struct silently rebinds every value after it, and no value carries its field name. A grep upper bound (three or more comma-separated items in braces on one line, all first-party .c files) is 541 lines, but that pattern also matches array initializers and character tables, so the struct-only count is NOT claimed; an exact count needs a compiler AST pass.
- **Proposed correction:** Expand multi-field struct initializers to the exemplar form as files are next touched, starting with config structs whose values are bare numbers (src/core/search.c:49 first).
- **Acceptance test:** NOT RUN by Crew F. A struct-aware recount (compiler AST) would be needed for an exact figure.

### F-010: Comment audit sample: two provenance claims cannot be verified from this tree

- **Classification:** Informational
- **Status:** Suspected (the claims may be true; this tree cannot establish them)
- **Sample:** Every comment in src/core/ncm.c, include/pchie_c/htn.h, src/core/chain.c, src/anchor/anchor_recovery.c, src/harness/glimmer_process.c, with checkable claims checked at the code site. Sampled comments verify accurate where checkable (src/core/ncm.c:129; src/harness/glimmer_process.c:623).
- **Locations:** src/core/chain.c:1 (header comment claiming the port produces the "Same bytes in the same order as the C++") and include/pchie_c/htn.h:8 ("Error text is the C++ text exactly"): no C++ original exists in this tree, so neither exactness claim can be verified or refuted from the audited source; per the directive, these are unsupported inside the repository an evaluator would download. Also src/core/chain.c:91, elliptical to the point of confusion on a standalone read. A tree-wide marker scan found no TODO or FIXME debt in src/; the only TODO token is the deliberate PCHIE_PET_NEEDS_TODO placeholder (include/pchie_c/pet_session.h:51 and :66).
- **Affected behavior:** None functional. Documentation credibility only.
- **Proposed correction:** Point both provenance claims at the parity evidence (the parity/ directory or the specific golden tests), or soften them to name the original implementation without an exactness claim.
- **Acceptance test:** Each exactness claim in a header comment names a checkable artifact in the repo.

### F-011: JD Style conformance at 3b55247: 317 of 317 first-party files are exact fixed points

- **Classification:** Informational
- **Status:** Confirmed
- **Evidence:** The tree's own .clang-format is byte-identical to the validated JD Style config. clang-format 18.1.3 run as --dry-run --Werror over all 317 first-party .c and .h files: 317 conformant, 0 non-conformant. The format crew's fixed-point claim is VERIFIED at this commit. peachy (excluded): 44 files, 0 conformant, recorded as a measurement, never as a failure. Method note: the check proves the tree and the config agree exactly; it does not prove the config captures all of JD Style (the config's own header lists what it cannot express).
- **Proposed correction:** None.
- **Acceptance test:** CITED (the check above is the test; re-run at any later commit to re-verify).

### F-012: Source size and leading-whitespace measurements (measurements only, no token claim)

- **Classification:** Informational
- **Status:** Confirmed (as byte and character counts)
- **Evidence:** First-party 317 files: 4,061,817 bytes; 4,061,803 characters; 119,919 lines. Leading-whitespace characters 194,562, which is 4.79 percent of all characters: 178,215 tabs and 16,347 spaces (the residual leading spaces are continuation alignment the config produces deliberately). peachy (excluded): 422,725 bytes, 30,992 leading-whitespace characters (7.33 percent), all spaces. JD's earlier 11.4 percent figure was spaces share on the pre-format tree, a different metric, so no reduction percentage is derived.
- **Token statement:** No tokenizer measurement was available to this crew and none is claimed; whitespace is not equated with tokens anywhere in this workstream. Tokenizer-specific token counts: NOT RUN.
- **Proposed correction:** None.
- **Acceptance test:** None (measurements).

## Crew E findings: verification, recovery and authorization (landed 2026-12-24)

Full text and evidence: the crew findings and report files held by the coordinator. Count: 19 findings, 17 Confirmed, 2 Suspected. Critical 0, High 2, Medium 7 (1 Suspected), Low 6 (1 Suspected), Informational 4. Method: manual source inspection only. No builds were run and no tests were executed by this crew; this tree's own verification suites are NOT RUN in this workstream (see E-019). Process corrections recorded by the crew and accepted by the coordinator: the VSR reference documents named in the crew brief under bolt-vsr/vsr/ do not exist at that path; the crew read them read-only from the Stage 5 run record's vsr/ folder and touched nothing there. The crew also records that the six-class recovery classification does not exist in this tree (it is the bolt-vsr worktree's campaign_inspect module, absent here); this tree has the five-state anchor recovery machine, which audits sound. No autonomous restart, exact mid-task recovery, or expanded execution privilege exists anywhere in the territory, as the directive requires.

### E-001: Durable write cannot replace an existing file on Windows

- **Classification:** High
- **Status:** Confirmed (code inspection; no Windows host test exists, see E-002)
- **Location:** src/anchor/anchor_fs.c:91, bare `rename(tmp, path)` at the end of pchie_anchor_durable_write
- **Affected behavior:** The single durable-write primitive under the whole lifecycle: source capture publication (src/core/source_capture.c:189), signing key advance (src/anchor/anchor.c:1846 to 1861), STH latest pointer (src/anchor/anchor.c:2032), CURRENT recording (src/core/run_close.c:576 to 585 and 700 to 710), incumbent registry advance (src/core/promotion.c:308 to 325). On Windows the C runtime rename does not replace an existing destination and fails; the tree itself states this rule in a sibling module (src/harness/pet_session.c:99 to 107, replace_file, using MoveFileExA with MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH), and no such call exists in src/anchor/, src/core/, or the verification tools. Consequence at this commit: on Windows the first durable write to a path succeeds and every later write to the same path fails. The signing key can never advance past its first save, CURRENT can be recorded once and never updated, and the incumbent registry can never advance.
- **Proposed correction:** Give anchor_fs.c a platform replace step with the semantics pet_session.c already uses (MoveFileExA with MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH under _WIN32), keeping the POSIX path byte-identical.
- **Acceptance test:** On a Windows host, two consecutive durable writes to one path both succeed and the second payload is what a reader sees; same sequence for key save, CURRENT update, and incumbent advance. Until a Windows host runs it, the platform case stays BLOCKED, matching battery case S-08 (CITED).

### E-002: Windows durability limitation stands unresolved at this commit (named revisit)

- **Classification:** High
- **Status:** Confirmed
- **Locations:** src/core/run_close.c:61 to 71 (fsync_dir); src/anchor/anchor_fs.c:111 to 118 (directory sync after rename); include/pchie_c/posix_compat.h:21 (fsync mapped to _commit); src/core/receipt.c:642 to 652 (key file write, Windows branch); tools/pchie_receipt.c:148 to 154 (tool durable_write, Windows branch); src/core/run_close.c:714 to 730 (orphan accounting unavailable under _WIN32)
- **Affected behavior:** Every durability claim the publication path makes on Windows. Directory sync is a no-op off POSIX, so the syncs after staging, after the generations rename, after the CURRENT write, and in adoption do nothing on Windows; the directory sync inside the durable write silently skips on Windows; file fsync reaches Windows only as _commit and only via posix_compat.h; two Windows branches bypass even that (the Ed25519 key file write has no commit call at all, and the receipt tool's durable_write is a plain overwrite with no temp file, rename, or commit, so a crash mid-write leaves a torn file); orphan accounting returns unknown on Windows. The prior-state reference agrees (STORAGE-SEMANTICS.md, CITED: directory-entry durability on Windows UNKNOWN).
- **Verdict on the revisit:** The limitation is real, present at 3b55247, and unresolved. Nothing in this tree certifies Windows durability, and the code, read strictly, does not claim to.
- **Proposed correction:** A Windows durability pass over the five locations (directory handle sync via FlushFileBuffers on a directory handle, or an explicit documented non-guarantee surfaced in the publish report), plus the E-001 fix, verified on a real Windows host.
- **Acceptance test:** Battery Storage group Windows case (S-08, CITED as BLOCKED) executed on a Windows host, including crash interruption between rename and CURRENT write, with post-restart classification by pchie_bundle_resolve_current.

### E-003: Ignored synchronization return values (named revisit)

- **Classification:** Medium
- **Status:** Confirmed
- **Locations:** src/anchor/anchor_fs.c:113 to 115 (fsync failure branch is an empty block commented "best-effort dir sync"; the durable write returns true regardless); src/anchor/anchor_fs.c:193 ((void)fsync on the lock stamp write); src/core/run_close.c:67 ((void)fsync inside fsync_dir, inherited by the sync points at :529, 571, 582, 710); src/anchor/anchor_recovery.c:446 ((void)fsync in fsync_parent_dir); src/anchor/anchor_recovery.c:576 ((void)fsync after torn-tail truncation); src/core/receipt.c:633 to 635 (fsync failure in the key file write explicitly ignored); tools/pchie_receipt.c:140 to 142 (fsync failure ignored in the tool's durable_write); src/harness/pet_session.c:72 ((void)fsync in sync_parent_dir); src/harness/pillars.c:450 (fsync failure branch an empty "best effort" block)
- **Affected behavior:** Durability reporting accuracy. The current state is precise: payload fsyncs are checked everywhere in the territory (anchor_fs.c:89 and :135; pet_session.c:45 to 53, honored at :226, 433, 701, 1299; pillars.c:406 to 417); directory-entry and post-truncate syncs are best-effort, and their failure is indistinguishable from success in every return value and report the code produces.
- **Proposed correction:** Record a durability-degraded flag in pchie_publish_report and the anchor report when a directory sync fails, and return it through the receipt tool's durable_write; keep the best-effort policy, stop reporting it as indistinguishable from full durability.
- **Acceptance test:** Fault injection making directory fsync fail shows the degraded flag set and named in the operation's report, on publish, adopt, recover, and key write paths.

### E-004: The ratchet journal writer never syncs, and its stdio results are unchecked

- **Classification:** Medium
- **Status:** Confirmed
- **Locations:** src/anchor/anchor.c:1538 (writer open); :1557, 1594, 1615 (unchecked fprintf calls); :1620 to 1627 (writer close: fclose unchecked, no fsync anywhere in the writer)
- **Affected behavior:** Journal durability at run close. pchie_run_session_close (src/core/run_close.c:373 to 380) appends the PCLOSE/1 terminal record through this writer and closes it under the comment "the file is complete on disk before the receipt producer re-reads it". In-process verification is internally consistent through the OS page cache, but no fsync ever touches the chain file in the session lifecycle, so a power loss after a reported close can lose journal bytes the receipt was signed over. Bundle publication stages the journal durably later (run_close.c:545 to 560), bounding the exposure to runs that crash between close and publication. The ratchet writer is the only journal writer in the lifecycle with no sync call at all (contrast pet_session.c:684 to 706 and anchor_fs.c:124 to 143).
- **Proposed correction:** Check fprintf and fclose results in the writer, and fsync the chain file at writer close (or in session close before receipt production), reporting failure through the existing err channel.
- **Acceptance test:** A close run under an fsync-counting shim shows exactly one file sync of the chain file before receipt production; a shim failing the sync makes close return false with the journal left in the documented closed-without-receipt state.

### E-005: Journal analysis reads an unbounded journal into memory

- **Classification:** Medium
- **Status:** Confirmed
- **Location:** src/core/receipt.c:1166 to 1193 (pchie_receipt_analyze_journal line loop)
- **Affected behavior:** Verifier and receipt producer robustness against a malformed or hostile bundle. The loop getline()s the entire chain file and strdup()s every line with no cap on line count, line length, or total bytes, while bundle members are size-capped elsewhere (receipt read 262144 bytes at :1668, signature 4096 at :1699, staging members 67108864 at run_close.c:551). The bolt-vsr work added exactly these caps (CONF-3, CITED); a grep for PCHIE_RECEIPT_JOURNAL_MAX in this tree returns nothing: the caps are not here.
- **Proposed correction:** Adopt caps of the same kind in analyze_journal, failing with a named error past the cap.
- **Acceptance test:** A synthetic journal past each cap is refused with the cap named in the error; the Stage 4 bundle journal (CITED fixture identity) still analyzes cleanly.

### E-006: Torn-tail truncation discards the torn bytes without preservation

- **Classification:** Medium
- **Status:** Confirmed
- **Locations:** src/anchor/anchor_recovery.c:569 (truncate in pchie_anchor_recover); src/harness/pet_session.c:819 to 848 (repair_tail), called from the journal load path at :963
- **Affected behavior:** Preservation of interrupted evidence. Both paths cut the file at the last complete record and keep no copy of the removed bytes; after truncation no later inspection can distinguish a torn write from a deliberate shortening. The bolt-vsr work fixed exactly this, backup-first, as CONF-1 and CONF-2 (CITED); that fix is not in this tree.
- **Proposed correction:** Preserve the removed tail (or the full original) under a named sidecar path before truncating, and refuse when preservation fails, mirroring the CITED fix.
- **Acceptance test:** Fault-injected torn tails in both journals recover to the same classification as today, with the removed bytes present byte-for-byte in the preservation file; a forced preservation failure leaves the journal byte-identical and recovery refused.

### E-007: Anchor certification status: self-signed STH implemented, integrated certification withheld (named revisit)

- **Classification:** Medium
- **Status:** Confirmed (implementation half, by inspection) and CITED (withheld half, from the Stage 5 acceptance report)
- **Locations:** src/anchor/anchor.c:1984 to 2040 (pchie_anchor_make_sth); src/anchor/anchor_cli.c:281 to 475 (witness_cosign); intake region :1517 to 1640; verify --policy via check_policy :594 to 690; plain verify :1721 to 1900
- **Affected behavior:** What an anchor STH proves to a third party. An STH is signed by the log's own HBS key, so by itself it proves the log operator's consistency claim, nothing external. The independent attestation machinery exists and is well built (witness cosigning with pinned keys, held-head consistency proofs and rollback refusal, cosignature intake, threshold policy checking) but is optional at the point of use: pchie_anchor verify without --witness-pub and without --policy passes on the self-signature and internal checks alone. The Stage 5 acceptance report records the standing disposition: P1-ANCHOR-EMIT FAIL stands, integrated anchor certification withheld (CITED). Nothing in this tree changes that status; no code path here certifies an anchor log, and none claims to.
- **Proposed correction:** None in code; documentary discipline. Reports generated from this tree should describe anchor output as "self-signed STH, witness cosignatures where collected", never as certified.
- **Acceptance test:** Not applicable to code; the acceptance evidence would be JD and Gizmo disposition of P1-ANCHOR-EMIT, outside this audit.

### E-008: Anchor verify trusts sth_latest.txt alone; an older genuine STH rolls the verified tree back silently

- **Classification:** Medium
- **Status:** Suspected (behavior derived from code reading; not executed by this crew)
- **Location:** src/anchor/anchor_cli.c:1733 to 1760 (verify takes its STH exclusively from sth_latest.txt)
- **Affected behavior:** Rollback detection by the standalone anchor verifier. Verify never opens sth/sth_<tree_size>.txt for comparison and never compares the latest STH's size against the largest STH present, so substituting an older, genuine, validly signed STH yields PASS for every record inside the smaller tree: each check is honestly recomputed against a rolled-back head. The recovery inspector is not fooled this way (src/anchor/anchor_recovery.c:300 to 390 scans the plausible STH range and credits coverage from the largest verified STH); the standalone verify command is the weak surface.
- **Proposed correction:** In verify, cross-check sth_latest against sth/sth_<tree_size>.txt for byte equality and report the largest verified STH size in the directory alongside the one used.
- **Acceptance test:** A fixture log with STHs at sizes 3 and 5 whose sth_latest is replaced by the size 3 STH: verify must report the rollback (FAIL or an explicit rolled-back notice) instead of PASS.

### E-009: Present-day authorization is caller discipline, not code enforcement, on the promotion and publication paths

- **Classification:** Medium
- **Status:** Confirmed
- **Locations:** src/core/receipt.c:2121 to 2134 (pchie_verify_bundle passes current_pol NULL); src/core/promotion.c:177 (promotion calls pchie_verify_bundle); src/core/run_close.c:533 (publication), :678 and :688 (adoption); tools/pchie_verify.c:76 and :124 to 125 (the only current-policy entry point, optional)
- **Affected behavior:** The distinction between verified historical evidence and authorization for new execution. The distinction is correctly implemented inside the verifier: when a current policy is supplied, pchie_verify_bundle2 judges present-day authorization under it alone, fails the overall verdict when the current check fails, and reports historical_authorization and current_authorization separately (src/core/receipt.c:1825 to 1874; contract include/pchie_c/receipt.h:310 to 345). No path lets a historical signature substitute when the current policy is actually supplied. But no library path supplies it: promotion, publication, and adoption all call pchie_verify_bundle, whose signature has no current-policy parameter, so a key revoked after its receipts were issued still passes those paths whenever the caller hands them the archived policy, and their reports do not record that only historical authorization was judged. Only the standalone pchie_verify tool can judge current authorization, and only with --current-trust (absent the flag, current_authorization reports NOT_APPLICABLE).
- **Proposed correction:** Add current-policy parameters to the promotion and publication entry points (a bundle3-style variant, as the bolt-vsr tree later did for the verifier, CITED), or at minimum record in the promotion and publish reports that authorization was judged historically only.
- **Acceptance test:** A fixture whose signer is revoked in the current policy but valid in the archived policy: promotion and publication must refuse (or report the historical-only basis) while pchie_verify --current-trust already refuses today.

### E-010: Promotion header claims a four-way binding the code does not check

- **Classification:** Low
- **Status:** Confirmed
- **Locations:** include/pchie_c/promotion.h:158 to 166 (contract text); src/core/promotion.c:206 to 214 (promotion_verify_and_bind)
- **Affected behavior:** Accuracy of the authorization binding claim. The header states the request binds authorization to one parent, one candidate, one trust policy, and one generation, re-checked against the manifest and the live incumbent. The code re-checks three (parent digest, candidate digest, trust policy id); no manifest field carries a generation id, none is compared, and req->generation_id serves only as publication label and registry record (promotion.c:479). Generation uniqueness is enforced separately by publication's duplicate refusal (run_close.c:476 to 481), a real control but a different one.
- **Proposed correction:** Correct the header to name the three checked bindings and the separate duplicate-generation control, or add a generation field to the manifest and check it.
- **Acceptance test:** Documentation review against promotion.c, or a mismatched-generation fixture refused at commit if the field is added.

### E-011: Witness pin and held-head writes are allowed to fail silently inside witness_cosign

- **Classification:** Low
- **Status:** Confirmed
- **Locations:** src/anchor/anchor_cli.c:433 ((void) cast on the trusted log pub pin write); src/anchor/anchor_cli.c:456 ((void) cast on the held-head write)
- **Affected behavior:** Witness state durability. A failed pin write silently returns the witness to trust-on-first-use at the next cosign, weakening the LOG KEY CHANGED refusal that is the pin's purpose. A failed held-head write leaves the rollback baseline stale (that direction fails safer, but the witness has issued a cosignature its own records do not reflect). The neighboring witness-trust command does check its pin write (anchor_cli.c:879), so the discipline exists in the same file.
- **Proposed correction:** Check both writes and refuse the cosignature when either fails, as witness-trust already does.
- **Acceptance test:** A witness directory made unwritable after key load: cosign refuses and issues no cosignature line.

### E-012: Receipt keygen's git-tree refusal is compiled out on Windows

- **Classification:** Low
- **Status:** Confirmed
- **Location:** tools/pchie_receipt.c:54 to 81 (path_in_git_tree; the _WIN32 branch at :61 to 65 returns false unconditionally)
- **Affected behavior:** The key discipline that secret keys live outside repositories. On POSIX the function walks ancestors for a .git entry and keygen refuses inside a tree; on Windows the check always answers "not in a tree", so the refusal can never fire. The key write itself refuses to overwrite, so the exposure is placement, not clobbering: a Windows operator can keygen into a repository and later commit the secret by accident, with no warning.
- **Proposed correction:** Implement the ancestor walk for Windows paths (backslash separators) instead of returning false.
- **Acceptance test:** On Windows, keygen --out inside a directory containing a .git entry refuses with the same message as POSIX.

### E-013: Ed25519 secret key file on Windows: no restrictive permissions, no sync

- **Classification:** Low
- **Status:** Confirmed
- **Location:** src/core/receipt.c:642 to 652 (Windows branch of write_text_excl), contrasted with :616 to 640 (POSIX branch)
- **Affected behavior:** Secret key file protection at creation. The POSIX branch creates the file mode 0600 via open O_EXCL and fsyncs before close; the Windows branch uses fopen "wx", inherits default ACLs, and never calls _commit. The header contract (include/pchie_c/receipt.h:171 to 174) states only "The secret file is written mode 0600", a POSIX-only truth at this commit.
- **Proposed correction:** Create the Windows file with an explicit restrictive ACL, or document the POSIX-only scope of the 0600 claim in receipt.h.
- **Acceptance test:** On Windows, a generated secret key file's ACL grants the owner only; the header text matches the implemented guarantee on both platforms.

### E-014: Signing key loader accepts an out-of-range next_q without complaint

- **Classification:** Low
- **Status:** Suspected (downstream effects are fail-closed; the gap is classification, not safety of signing)
- **Locations:** src/anchor/anchor.c:1836 (strtoul into pchie_hbs_key_from_seed); src/anchor/anchor.c:590 to 608 (from_seed, no range check against PCHIE_HBS_LEAVES)
- **Affected behavior:** Recovery classification of a corrupted or hand-edited key file. Signing itself is protected (sign_persist refuses at next_q >= PCHIE_HBS_LEAVES, anchor.c:1880 to 1886; hbs_sign likewise, :617 to 622), and inspection flags next_q at or below a used leaf as INCONSISTENT (anchor_recovery.c:410 to 414). But a key file whose next_q was rolled forward past every used leaf is not flagged as an integrity event in itself, and the burned-leaf accounting is bounded by PCHIE_HBS_LEAVES (:415 to 417): a rolled-forward key is indistinguishable from honest leaf burning.
- **Proposed correction:** Refuse next_q > PCHIE_HBS_LEAVES at load, and have inspection flag next_q values inconsistent with the persisted STH set as their own condition.
- **Acceptance test:** Key files with next_q of 1025 and of 4294967295 are refused at load with a named error; the recovery battery gains a case for each.

### E-015: Anchor emit accepts a caller-asserted chain head with no re-derivation

- **Classification:** Informational
- **Status:** Confirmed
- **Location:** src/anchor/anchor_cli.c:1041 to 1063 (the --chain-head / --chain-length fallback in emit)
- **Affected behavior:** Provenance strength of anchor records created in manual mode. With --chain-file, emit re-derives the chain and cross-checks run id, genesis weights, and an optional expected head (:958 to 1030); with only --chain-head and --chain-length, the record commits to whatever head the caller typed, and the two forms produce identical record shapes. A documented usage mode, not a hidden path.
- **Proposed correction:** None required; optionally mark manual-mode records in the emit output. The record format should not change (v1 and v2 canonical forms are frozen).
- **Acceptance test:** Not applicable; observation only.

### E-016: TESLA watcher tool discards the finish result; outcome is still fail-closed

- **Classification:** Informational
- **Status:** Confirmed
- **Location:** tools/pchie_tesla_watcher.c:190 ((void)pchie_tesla_watcher_finish)
- **Affected behavior:** None adverse. If finish fails, the output result stays at its initialized value whose all_verified is false, so the tool exits 1 rather than 0. Recorded so this ignored return is a known, judged instance in the E-003 landscape: benign by construction.
- **Proposed correction:** None.
- **Acceptance test:** Not applicable.

### E-017: Attestation in src/auth is simulated, and is labeled and fenced as simulated

- **Classification:** Informational
- **Status:** Confirmed
- **Locations:** include/pchie_c/stream_auth.h:1 to 4 ("simulated attestation"); src/auth/stream_auth.c:439 to 447 (quote signing is HMAC-SHA256 under a shared attestation key); :462 to 507 (appraisal); :790 to 804 (pchie_stream_auth_set_appraisal)
- **Affected behavior:** None adverse. The quote mechanism is an HMAC under a shared key, not a hardware quote, and the code says so in its header and type names. Two fences are recorded as correct: appraisal requires nonce freshness, signature validity, measurement-set equality, and known-good registry membership before ATTESTED (:475 to 506), and a caller-supplied ATTESTED verdict is downgraded to REJECTED with a stated reason (:797 to 802). No path in src/auth lets an unverified attestation be upgraded.
- **Proposed correction:** None.
- **Acceptance test:** Not applicable.

### E-018: Declare-then-memset census, Crew E territory (JD's rule)

- **Classification:** Low
- **Status:** Confirmed (all 9 instances are inside Crew F's tree-wide census, Appendix A of the audit report; this entry is the territory view)
- **Locations:** src/anchor/anchor.c:1250, 1251; src/anchor/anchor.c:1874, 1875; src/anchor/anchor_recovery.c:255, 256; src/anchor/anchor_cli.c:1171, 1172; src/anchor/anchor_cli.c:1282, 1283; src/anchor/anchor_cli.c:1369, 1370; src/auth/stream_auth.c:521, 522; src/auth/stream_auth.c:779, 780; src/auth/stream_auth.c:782, 783. Adjacent harness instances found while scanning (recorded for the census): src/harness/body.c:328, 329; src/harness/body.c:762, 763; src/harness/reflect.c:388, 389. Tools and the harness lifecycle files (pillars.c, pet_session.c) contain no direct instances; the five verification tools contain no memset call at all. Parameter and pointed-to memsets are a different pattern and are recorded in the crew findings as leads, not violations.
- **Proposed correction:** Rewrite the 9 direct instances as declaration initializers in the exemplar's form.
- **Acceptance test:** A grep census of the territory returns zero direct instances; compilation and the anchor and auth suites (execution NOT RUN by this crew) pass unchanged.

### E-019: The bolt-vsr acceptance battery does not transfer to this tree as PASS

- **Classification:** Informational
- **Status:** Confirmed (by file comparison and by the acceptance report's own tree identity section)
- **Locations:** Comparison over 21 territory files (src/anchor 4, src/auth 2, src/core 6, tools 5, include/pchie_c 4)
- **Affected behavior:** Any claim made about this tree on the strength of the Stage 5 VSR battery (72 cases: 63 PASS, 0 FAIL, 7 BLOCKED, 1 NOT RUN, 1 CITED). The battery ran against the bolt-vsr post-fix tree (build-id SHA-256 f7fcded27503928d64c498a299c6be98362c780cee251242c81a7f2c63fe4067). Every one of the 21 compared territory files differs between that tree and this tree at 3b55247 (whitespace-insensitive diffs also nonzero: src/core/receipt.c 1444 changed lines, src/core/run_close.c 439, src/anchor/anchor_fs.c 116, tools/pchie_verify.c 179). Whole modules the battery exercised do not exist in this tree (no campaign_inspect, stop_grant, worker_watch, temporal, durability, or verify_bundle3 code), so the battery groups resting on those modules have no counterpart code to transfer to; the remaining groups ran on code that differs from this tree in the very files under audit.
- **Ruling applied by Crew E throughout:** battery results are CITED when they describe the shared C1 substrate's design intent or a fix whose presence or absence was verified independently in this tree (see E-005 and E-006, where the bolt-vsr fixes are absent here), and are never restated as PASS for this tree. This tree's own verification test files (tests/test_receipt.c, tests/test_c1_integration.c, tests/test_c1_refinements.c, tests/test_anchor_recovery.c, tests/test_anchor_verifier.c, tests/test_anchor_unit.c, tests/test_gate1_crash_recovery.c, tests/test_gate3_journal_tampering.c) exist but were not executed by this crew: NOT RUN.
- **Proposed correction:** None. This entry exists so no later report converts the battery into a claim about main.
- **Acceptance test:** None (informational).

## Crew A findings: memory safety and computational correctness (landed 2026-12-24)

Full text and evidence: PCHIE-MEMORY-SAFETY-REPORT.md and the crew findings file held by the coordinator. Count: 12 findings. Critical 0, High 1, Medium 6 (1 Suspected), Low 4 (3 Suspected), Informational 1. Confirmed 8, Suspected 4. Tool passes on the crew's own scratch copy (make -j2, MJ_HEMI=none): baseline build PASS (gcc 13.3, -Wall -Wextra -Werror, zero warnings); extra-diagnostics pass COMPLETED (110 warnings: 5 -fanalyzer warnings examined and dispositioned as false positives with reasons, recorded in the crew findings; the conversion-warning output produced no confirmed defect); ASan+UBSan build of the library and all 58 CORE_TESTS: 57 of 58 tests PASS with no sanitizer report; test_anchor_recovery NOT RUN to completion under ASan (reached CASE 10, all PASS lines, no sanitizer report, inside a 600 s window; the baseline build's same test also exceeds 120 s, so it is long-running by design; recorded as NOT RUN to completion, not a pass). Clang static analyzer NOT RUN; ThreadSanitizer NOT RUN (Crew D's workstream, which will verify or refute its availability); standalone fuzz campaign NOT RUN; full make test NOT RUN (reasons in the crew report). Three of the findings below (A-001, A-002, A-003) were reproduced at runtime under the sanitizers, the strongest evidence class this audit produces.

### A-001: KV write path has no layer bound check; out-of-bounds heap write through the public API

- **Classification:** High
- **Status:** Confirmed (code reading plus ASan reproducer)
- **Location:** src/runtime/kv_pool.c:296 to 301 (static kv_write), reached from pchie_kv_k_write (:302 to 305) and pchie_kv_v_write (:306 to 309); offset math at :290 to 294
- **Affected behavior:** kv_write validates the token position but never checks layer against p->layers. The read path in the same file does (kv_read, :311 to 324, check at :313; see also Crew B's B-003 for kv_read's err side), and the header states the contract for reads (include/pchie_c/kv_pool.h:79). The write functions' header comment (:76 to 78) promises "NULL on failure" but no layer failure exists. A layer at or past p->layers yields an offset past the page end; on the last page, past the arena allocation, and the caller writes floats through the returned pointer into unowned heap.
- **Evidence:** ASan reproducer (pool: layers 2, kv_heads 1, head_dim 4, max_pages 1; arena 1024 bytes): pchie_kv_k_write(&p, &t, 7, 0) returned non-NULL; ASan reported a heap-buffer-overflow WRITE of size 4, 2560 bytes after the 1024-byte region allocated at src/runtime/kv_pool.c:16. No in-tree caller was found passing an unchecked layer; the defect is in the public function's contract asymmetry with the read path.
- **Proposed correction:** In kv_write, refuse layer >= p->layers exactly as kv_read does (set p->err, return NULL) before the position check runs.
- **Acceptance test:** Unit test calling both write functions with layer == p->layers and layer == UINT32_MAX on a small pool, requiring NULL plus a set error, under ASan with no report; test_kv_ownership and test_glimmer_kv_reused still pass.

### A-002: pchie_kv_page_checksum indexes the arena with an unchecked page id

- **Classification:** Medium
- **Status:** Confirmed (code reading plus ASan reproducer)
- **Location:** src/runtime/kv_pool.c:338 to 348 (faulting read at :346)
- **Affected behavior:** The page parameter indexes &p->arena[(size_t)page * p->page_floats] with no check against 0 <= page < max_pages and no liveness check. A negative page reads before the arena; a page past max_pages reads past it.
- **Evidence:** ASan reproducer with a 4-page pool: pchie_kv_page_checksum(&p, -1) produced a SEGV on READ at src/runtime/kv_pool.c:346.
- **Proposed correction:** Validate page at entry and return a defined sentinel for an invalid page.
- **Acceptance test:** Unit test calling with -1 and with max_pages on a live pool under ASan/UBSan, requiring no sanitizer report and the documented sentinel.

### A-003: pchie_kv_page_of reads the page table with no bounds check

- **Classification:** Medium
- **Status:** Confirmed (code reading plus UBSan reproducer)
- **Location:** src/runtime/kv_pool.c:295
- **Affected behavior:** `return t->pages[pos / PCHIE_KV_PAGE_TOKENS];` never checks the index against t->n. On an empty table t->pages is NULL and the function loads through a null pointer; on a shorter table it reads out of bounds. The sibling kv_read checks the same index against t->n (:313).
- **Evidence:** UBSan reproducer on a freshly initialized empty table: pchie_kv_page_of(&t, 0) produced "runtime error: load of null pointer of type 'int32_t'" at src/runtime/kv_pool.c:295.
- **Proposed correction:** Return -1 (the file's released sentinel for "no page") when the index is out of range.
- **Acceptance test:** Unit test on an empty table and past the end of a populated table under ASan/UBSan, requiring -1 and no sanitizer report.

### A-004: pchie_kv_cow_clone increments reference counts for unchecked block ids, and leaks the references if the copy fails

- **Classification:** Medium
- **Status:** Confirmed (code reading; no runtime reproducer run)
- **Location:** src/core/spine.c:273 to 283; the unchecked increment at :276; the un-rolled-back failure return at :278 to 282
- **Affected behavior:** Two defects in one function. (1) parent is caller-supplied; no entry is checked against kv->max_blocks, so an out-of-range block id writes outside the ref_count array. The sibling implementation validates every page id first (src/runtime/kv_pool.c:141 to 198). (2) All increments happen before the table copy; if the copy fails on allocation, the function returns false with the increments in place, permanently leaking those references. In-tree callers pass pool-built tables (for example src/core/spine.c:400), so no in-tree trigger was established; the exposure is the public contract.
- **Proposed correction:** Validate every parent->v[i] < kv->max_blocks before incrementing any count (fail with no mutation), and on copy failure decrement exactly the references taken.
- **Acceptance test:** Unit test cloning a table with an out-of-range block id under ASan (refusal, no report), and a fault-injection clone failing the copy allocation, verifying the free-block count is unchanged.

### A-005: pchie_kv_cow_release indexes ref_count with an unchecked block id

- **Classification:** Medium
- **Status:** Confirmed (code reading; no runtime reproducer run)
- **Location:** src/core/spine.c:328 to 338; unchecked reads and writes at :333 and :338
- **Affected behavior:** Release detects a zero ref count (double release) but an out-of-range block id indexes ref_count out of bounds for both the check and the decrement. Same exposure class as A-004, in the release entry point.
- **Proposed correction:** Refuse b >= kv->max_blocks with kv_fail before indexing, consistent with A-004.
- **Acceptance test:** Unit test releasing a table containing an out-of-range block id under ASan, requiring a clean failure and no sanitizer report.

### A-006: pchie_vtree_append_child indexes the node array with an unchecked parent id

- **Classification:** Medium
- **Status:** Confirmed (missing check verified by reading; no in-tree caller passes an invalid parent)
- **Location:** src/core/spine.c:206 to 232; unchecked uses at :221, 223, 226
- **Affected behavior:** parent indexes t->nodes without a parent < t->n_nodes check; an invalid parent reads and writes outside the nodes array. The same file validates fork_id before indexing elsewhere (src/core/spine.c:170 to 182).
- **Proposed correction:** Return PCHIE_INVALID_ID when parent >= t->n_nodes, before any indexing.
- **Acceptance test:** Unit test calling with parent == t->n_nodes under ASan, requiring PCHIE_INVALID_ID and no sanitizer report.

### A-007: pchie_puct_priors_from_logits: unvalidated temperature and logits can put NaN into a float-to-integer conversion (undefined behavior)

- **Classification:** Medium
- **Status:** Suspected (trigger depends on caller-supplied values; no in-tree caller shown to pass a bad value)
- **Location:** src/core/search.c:168 to 199; inv_t at :187 (1.0f / temp); the conversion at :196
- **Affected behavior:** The function validates n and K but not temp or the logits. temp == 0 makes inv_t +inf and the maximal logit's term NaN (0 * inf); a NaN logit propagates through pchie_exp_det (include/pchie_c/g4_kernels.h:152) into the sum, and converting NaN to uint32_t at :196 is undefined behavior in C. A related unguarded caller temperature sits at src/core/search.c:418.
- **Proposed correction:** Refuse when temp is not finite and positive or when any selected logit is not finite; or clamp the probability ratio into [0, 1] before conversion.
- **Acceptance test:** Unit tests with temp = 0, temp = NaN, and a NaN logit under UBSan with -fsanitize=float-cast-overflow added, requiring a defined result and no report.

### A-008: Public functions that dereference string arguments with no NULL guard, where siblings guard

- **Classification:** Low
- **Status:** Confirmed (missing guards verified by reading; whether NULL is a legal input is a contract question owned by Crew B's workstream)
- **Locations:** src/core/chain.c:55 (pchie_bytes_put_str, strlen unguarded; also reached via pchie_bytes_put_lp, :76 to 84); src/core/chain.c:220 to 222 (pchie_is_ratchet_generation, strcmp unguarded; its sibling pchie_parse_chain_generation at :751 to 753 handles NULL explicitly); src/core/chain.c:793 (pchie_chain_verify, memcmp runs when expected_len > 0 even if expected_head is NULL); src/runtime/gguf.c:352 to 354 and :669 to 671 (strlen unguarded); src/core/minijson.c:635 to 638 (mj_get, strlen(key) unguarded)
- **Affected behavior:** A NULL argument crashes (or is UB) instead of producing the error return these APIs otherwise provide. No in-tree caller was found passing NULL in this territory.
- **Proposed correction:** Add NULL guards returning each function's existing failure value, or document non-null as a header precondition with Crew B owning the contract decision.
- **Acceptance test:** Unit tests calling each function with NULL under ASan/UBSan, requiring the documented failure value and no sanitizer report.

### A-009: pchie_g4_tok_load failure exits leave tokenizer allocations in place

- **Classification:** Low
- **Status:** Suspected (the memory stays reachable through the tokenizer struct and is reclaimed if the caller calls pchie_g4_tok_free; it is a leak only for a caller treating a failed load as terminal, which the function does not rule out)
- **Location:** src/runtime/g4_tokenizer.c:116 to 212; allocations at :121, 130, 133, 134; unguarded failure exits at :171 to 172 and :206 to 207; the oom label at :210 also returns without freeing
- **Affected behavior:** Incomplete error-path cleanup inside the function, inconsistent with the file's own pattern (the function begins by calling pchie_g4_tok_free(t) at :118, so a second load is safe; a caller that frees the model without the tokenizer free leaks the three allocations).
- **Proposed correction:** Route post-allocation failure exits through a cleanup calling pchie_g4_tok_free(t), or document in the header that a failed load still requires pchie_g4_tok_free.
- **Acceptance test:** A test loading a fixture with an out-of-range bos id under LeakSanitizer, dropping the tokenizer without pchie_g4_tok_free, requiring no leaked blocks attributed to the load (or, if the documented contract is chosen, the header text is the deliverable).

### A-010: mj_quote size computation can overflow for very large inputs

- **Classification:** Low
- **Status:** Suspected (no reachable in-tree input established; the two in-tree callers pass strlen-bounded strings and sit outside this territory)
- **Location:** src/core/minijson.c:659 to 663 (`malloc(len * 6 + 3)`)
- **Affected behavior:** For len > (SIZE_MAX - 3) / 6 the multiplication wraps, malloc under-allocates, and the escaping loop writes past the buffer. Not reachable with any string that fits in memory alongside a 6x buffer on this bench; recorded because the function is public and takes len from its caller.
- **Proposed correction:** Refuse len > (SIZE_MAX - 3) / 6 at entry (return NULL).
- **Acceptance test:** Unit test calling mj_quote with len == SIZE_MAX/6 + 1 and a short buffer under ASan, requiring NULL and no write.

### A-011: pchie_kv_pool_init free-list fill truncates max_pages through an int32_t cast

- **Classification:** Low
- **Status:** Suspected (requires max_pages > INT32_MAX, far beyond any sane pool)
- **Location:** src/runtime/kv_pool.c:28 to 29
- **Affected behavior:** For max_pages > INT32_MAX the cast wraps, the fill loop runs for the wrong range or not at all, and the pool is left with n_free inconsistent with max_pages while the arrays were allocated at full size.
- **Proposed correction:** Refuse max_pages > INT32_MAX at entry, before any large allocation is attempted.
- **Acceptance test:** Unit test calling pchie_kv_pool_init with max_pages == (uint32_t)INT32_MAX + 1, requiring false before allocation.

### A-012: Declare-then-memset rule leads in Crew A territory (JD's rule)

- **Classification:** Informational (rule violation leads; no behavioral defect claimed for any site)
- **Status:** Confirmed (every site verified by reading its declaration and memset or init line in context)
- **A-012a, direct declare-then-memset, 32 sites (declaration line, memset line):** src/core/htn.c: 119, 120; 566, 567. src/core/ncm.c: 285, 286 (the seed instance, JD-F8; census row M-012). src/core/pch_stack.c: 382, 383; 899, 900; 1081, 1082; 1110, 1111; 1225, 1226. src/core/receipt.c: 985, 986; 1048, 1049. src/core/rl_flags.c: 11, 12; 62, 63; 190, 191. src/core/search.c: 89, 90; 475, 476. src/ternary/pchie_gguf_reader.c: 322, 324; and 316, 332 (gguf_reader reader, a wider separation). src/ternary/pchie_safetensors_json.c: 630, 631. src/ternary/pchie_ternary_convert.c: 267, 273; 268, 274. src/ternary/pchie_ternary_convert_nocuda.c: 12, 13. src/ternary/pchie_ternary_pack.c: 860, 872. src/neml/neml.c: 65, 66; 81, 82; 114, 115; 207, 208; 291, 292. src/maze/gauntlet.c: 144, 145. src/maze/headless_maze.c: 415, 416; 549, 550; 815, 816; 1257, 1258. Method note: the territory grep for the memset(&name, 0, sizeof name) forms returned 33 lines; one (src/ternary/pchie_safetensors_json.c:562) is a memset of an array element through a pointer and is not a declare-then-memset site, leaving exactly 32. All 32 sit inside Crew F's census (F-002) under its wider pairing method.
- **A-012b, declare-then-init-call, 40 verified sites (declaration line, init call line, function):** a bare local declaration followed within 4 lines by a call to an init or clear function whose definition memsets its pointer parameter (47 such functions identified in territory; the count is a verified lower bound for the pattern). src/core/chain.c: 303, 304 and 479, 480 (pchie_bytes_init). src/core/htn.c: 731, 732 (pchie_htn_decomposition_init). src/core/mcts.c: 61, 62; 96, 97; 136, 137; 187, 188 (pchie_bytes_init). src/core/minijson.c: 473, 474; 528, 529 (value_init). src/core/pch_stack.c: 305, 306 (pchie_puct_init); 754, 755 (pchie_ncm_list_init); 867, 868 (pchie_puct_pick_init); 1073, 1074 (pchie_chain_init_fnv). src/core/receipt.c: 448, 449; 834, 835; 1489, 1490; 1914, 1915 (pchie_bytes_init); 1214, 1215 (pchie_ratchet_genesis_init); 1592, 1593 (pchie_manifest_init); 1662, 1663 (pchie_receipt_init). src/core/run_close.c: 119, 120 (pchie_bytes_init). src/core/run_manifest.c: 379, 380; 392, 393; 635, 636; 664, 665 (pchie_bytes_init). src/core/spine.c: 423, 424 (pchie_vtree_init). src/neml/neml_io.c: 781, 782; 963, 964 (jv_init); 1216, 1217; 1291, 1292; 1367, 1368; 1422, 1423 (pchie_neml_loaded_init); 1612, 1613 (pchie_neml_ring_clear). src/maze/budget_harness.c: 116, 117; 159, 160; 227, 228 (pchie_maze_result_init). src/maze/gauntlet.c: 246, 247; 315, 316 (pchie_maze_result_init). src/maze/headless_maze.c: 904, 905 (pchie_puct_pick_init); 1273, 1274 (pchie_neml_receipt_info_init).
- **Category note (coordinator):** A-012b is OUTSIDE Crew F's census scope by F's stated method, which deliberately excluded pointer-target memsets and the *_init idiom. Whether an init call on the line after a bare declaration violates JD's rule (whose letter requires initialization AT declaration) or is an accepted idiom is a disposition question for JD at Phase 6; this entry records the sites so the question reaches him with exact locations. A-012a's 32 sites need no such judgment: they are direct instances inside the F-002 census.
- **Proposed correction:** Convert each site to JD's exemplar form in a separate formatting commit, per the directive's separation of formatting from functional corrections (disposition of the A-012b category first, per the note above).
- **Acceptance test:** Tree builds under the project Makefile and the core battery passes unchanged; the census for the two patterns returns zero in territory (A-012b contingent on JD's disposition).

### A-012b maturity review addendum (2026-12-25, branch maturity/a012b, base 6cabb2c)

Disposition applied, per Gizmo's ruling authorized by JD: review individually; do not mechanically replace initialization calls that might establish invariants or have side effects. Every one of the 40 sites was re-located by pattern at the branch base (the audit line numbers above date from 3b55247 and had shifted); the line numbers below are the branch-base (pre-conversion) declaration and init-call lines. Result: 28 sites converted, 12 sites left unchanged with reasons. No site outside the 40 was touched.

Init function classifications (body read at the branch base):

- Class (a), pure zeroing (memset only): pchie_bytes_init (src/core/chain.c:13); pchie_htn_decomposition_init (src/core/htn.c:211); pchie_ncm_list_init (src/core/ncm.c:56); pchie_puct_pick_init (src/core/search.c:242); pchie_manifest_init (src/core/run_manifest.c:167); pchie_receipt_init (src/core/receipt.c:174); pchie_neml_receipt_info_init (src/neml/neml_io.c:1209).
- Class (b), specific field values after memset: value_init (src/core/minijson.c:44: type = MJ_NULL, str_cap_ = MJ_SSO_CAP, all else zero); pchie_puct_init (src/core/search.c:95: cfg = pchie_search_config_default(), vloss_weight_q20 = PCHIE_PUCT_Q20, all else zero); pchie_chain_init_fnv (src/core/chain.c:425: type = PCHIE_CHAIN_FNV, fnv = FNV_OFFSET, all else zero); pchie_ratchet_genesis_init (src/core/chain.c:230: run_id = "", harness_version = "", generation = PCHIE_RATCHET_GENERATION_ID, all else zero); pchie_vtree_init (src/core/spine.c:39: cursor_node_id = PCHIE_INVALID_ID, active_fork_id = PCHIE_MAINLINE_FORK, all else zero); pchie_maze_result_init (src/maze/headless_maze.c:23: memset, pchie_ncm_list_init on last_ncm, and pchie_stream_auth_result_init on the nested auth field, which writes non-zero invariants of another module: tesla_enabled and attest_enabled true, attest_status = PCHIE_UNATTESTED, attest_reason = "", at src/auth/stream_auth.c:815).
- Class (c), touches state beyond the struct: jv_init (src/neml/neml_io.c:532: memset, pchie_buf_init on two subfields, and snprintf of head from pchie_neml_zero_sha(), which lazily initializes a static buffer outside the struct); pchie_neml_loaded_init (src/neml/neml_io.c:752: memset, pchie_buf_init on state, and the same snprintf from pchie_neml_zero_sha()).
- Class (d), clear/reset of an in-use object (also class (b) values): pchie_neml_ring_clear (src/neml/neml.c:104: memset, magic copied as "NEML0002", h.capacity = PCHIE_NEML_CAP; the same function resets already-live rings at src/neml/neml_io.c:1183 and 1190).

Converted sites (class (a) to `= {0}`; class (b) to an expanded designated initializer naming every non-zero field, one field per line; all other fields take the zero the memset gave them):

- src/core/chain.c:309-310, pchie_bytebuf gb, pchie_bytes_init, (a), commit 4ccb54f. src/core/chain.c:485-486, pchie_bytebuf gb, pchie_bytes_init, (a), commit 4ccb54f.
- src/core/htn.c:729-730, pchie_htn_decomposition dd, pchie_htn_decomposition_init, (a), commit 7cc3059.
- src/core/mcts.c:61-62, pchie_bytebuf p, pchie_bytes_init, (a), commit 9237b25. src/core/mcts.c:96-97, pchie_bytebuf p, pchie_bytes_init, (a), commit 9237b25. src/core/mcts.c:136-137, pchie_bytebuf b, pchie_bytes_init, (a), commit 9237b25. src/core/mcts.c:187-188, pchie_bytebuf p, pchie_bytes_init, (a), commit 9237b25.
- src/core/minijson.c:473-474, mj_value child, value_init, (b), commit 84fe2fa. Initializer: .type = MJ_NULL, .str_cap_ = MJ_SSO_CAP (the macro is defined in the same file, src/core/minijson.c:13). src/core/minijson.c:528-529, mj_value child, value_init, (b), commit 84fe2fa, same initializer.
- src/core/pch_stack.c:305-306, pchie_puct_search probe, pchie_puct_init, (b), commit c5189ca. Initializer: .cfg = pchie_search_config_default() (the same call the init body makes), .vloss_weight_q20 = PCHIE_PUCT_Q20. src/core/pch_stack.c:757-758, pchie_ncm_list cands, pchie_ncm_list_init, (a), commit c5189ca. src/core/pch_stack.c:870-871, pchie_puct_pick p, pchie_puct_pick_init, (a), commit c5189ca. src/core/pch_stack.c:1075-1076, pchie_hash_chain kv_chain, pchie_chain_init_fnv, (b), commit c5189ca. Initializer: .type = PCHIE_CHAIN_FNV, .fnv = PCHIE_FNV_OFFSET (the public name for the same FNV_OFFSET constant, already used in this file).
- src/core/receipt.c:450-451, pchie_bytebuf b, pchie_bytes_init, (a), commit 456363a. src/core/receipt.c:868-869, pchie_bytebuf b, pchie_bytes_init, (a), commit 456363a. src/core/receipt.c:1282-1283, pchie_ratchet_genesis gen, pchie_ratchet_genesis_init, (b), commit 456363a. Initializer: .run_id = "", .harness_version = "", .generation = PCHIE_RATCHET_GENERATION_ID. src/core/receipt.c:1557-1558, pchie_bytebuf payload, pchie_bytes_init, (a), commit 456363a. src/core/receipt.c:1660-1661, pchie_manifest m, pchie_manifest_init, (a), commit 456363a. src/core/receipt.c:1730-1731, pchie_receipt r, pchie_receipt_init, (a), commit 456363a. src/core/receipt.c:1982-1983, pchie_bytebuf payload, pchie_bytes_init, (a), commit 456363a.
- src/core/run_close.c:132-133, pchie_bytebuf ser, pchie_bytes_init, (a), commit 05e7750.
- src/core/run_manifest.c:380-381, pchie_bytebuf b, pchie_bytes_init, (a), commit 2e4b0d3. src/core/run_manifest.c:393-394, pchie_bytebuf b, pchie_bytes_init, (a), commit 2e4b0d3. src/core/run_manifest.c:636-637, pchie_bytebuf b, pchie_bytes_init, (a), commit 2e4b0d3. src/core/run_manifest.c:665-666, pchie_bytebuf b, pchie_bytes_init, (a), commit 2e4b0d3.
- src/core/spine.c:438-439, pchie_vtree t, pchie_vtree_init, (b), commit e3db1cc. Initializer: .cursor_node_id = PCHIE_INVALID_ID, .active_fork_id = PCHIE_MAINLINE_FORK.
- src/maze/headless_maze.c:901-902, pchie_puct_pick p, pchie_puct_pick_init, (a), commit 451a724. src/maze/headless_maze.c:1269-1270, pchie_neml_receipt_info info, pchie_neml_receipt_info_init, (a), commit 451a724.

Left sites (unchanged, with reason):

- src/neml/neml_io.c:801-802 and 983-984, journal_view v, jv_init, class (c), LEFT. The head field is filled by snprintf from pchie_neml_zero_sha(); a declared initializer would have to duplicate that function's 64-character zero SHA as a literal and would skip its lazy static initialization, which is state beyond the struct. The conversion cannot be shown value-for-value from named constants alone.
- src/neml/neml_io.c:1236-1237, 1311-1312, 1387-1388, 1442-1443, pchie_neml_loaded ld, pchie_neml_loaded_init, class (c), LEFT, same reason as jv_init: head comes from snprintf of pchie_neml_zero_sha().
- src/neml/neml_io.c:1632-1633, pchie_neml_ring ring, pchie_neml_ring_clear, class (d), LEFT. A clear/reset function, used elsewhere on already-live rings; per the review rule, clear sites stay as calls. Its magic and capacity values are established by the same call.
- src/maze/budget_harness.c:116-117, pchie_maze_result open_res, pchie_maze_result_init, class (b nested), LEFT. src/maze/budget_harness.c:159-160, pchie_maze_result res, LEFT. src/maze/budget_harness.c:227-228, pchie_maze_result res, LEFT. src/maze/gauntlet.c:245-246, pchie_maze_result rr, LEFT. src/maze/gauntlet.c:314-315, pchie_maze_result res, LEFT. Reason for all five: the init body delegates the nested auth field to pchie_stream_auth_result_init, another module's init, which establishes non-zero invariants (both enable flags true, PCHIE_UNATTESTED, empty reason string). A declared initializer at these sites would duplicate that function's values in the maze files and drift from it if it ever changes; the judgment call is to keep the single canonical init call.

Verification: clean build under -Werror (MJ_HEMI=none), full core-test and fix-test targets, compared against the same targets run at the branch base before any conversion. Every touched file is at a clang-format fixed point under the JD Style config. Results recorded in the crew report for this branch; any test difference from base is named there, not smoothed over.

### A-012b provisional-retention disposition (2026-12-30)

Disposition, per Gizmo's decision on the review brief's open questions (delivered 2026-12-30, approved by JD the same morning): the twelve sites the maturity review left unchanged are RETAINED as semantic exceptions, provisionally. They stay as init calls because they establish invariants; no invariant-establishing call is to be mechanically removed or converted to a declaration initializer. This disposition records that decision; it changes no call site.

The twelve retained sites (locations verified against main at c7e2250 on 2026-12-30; declaration line, init call line):

- Six class (c) sites whose init functions carry lazy-static side effects beyond the struct (the head field is snprintf-filled from pchie_neml_zero_sha(), which lazily initializes a static buffer): src/neml/neml_io.c: 801, 802 and 983, 984 (journal_view v, jv_init); 1236, 1237; 1311, 1312; 1387, 1388; 1442, 1443 (pchie_neml_loaded ld, pchie_neml_loaded_init).
- One class (d) site, a clear/reset function also applied to already-live rings elsewhere: src/neml/neml_io.c: 1632, 1633 (pchie_neml_ring ring, pchie_neml_ring_clear).
- Five class (b nested) sites whose init body delegates a nested field to another module's invariant-establishing init (pchie_stream_auth_result_init, which sets both enable flags true, PCHIE_UNATTESTED, and the empty reason string): src/maze/budget_harness.c: 116, 117; 159, 160; 227, 228; src/maze/gauntlet.c: 245, 246; 314, 315 (pchie_maze_result, pchie_maze_result_init).

The retention is provisional: it is Gizmo's disposition, adopted for now, and it does not close JD's underlying judgment call on the five nested-delegation sites (whether the letter of the declare-then-init rule governs them). A future conversion of any retained site requires a per-site showing that the replacement is value-for-value identical, including the lazy-static and cross-module effects named above. The summary table entry for A-012b stands as REVIEWED (maturity round), with this addendum as its current disposition.

## Crew G findings: performance and architectural efficiency (landed 2026-12-24)

Full text and evidence: the crew findings file held by the coordinator; the workstream summary is in PCHIE-SOURCE-AUDIT-REPORT.md. Count: 18 findings. Critical 0, High 2, Medium 5, Low 7, Informational 4. Status convention, stated by the crew and preserved here: the code structure of every finding is Confirmed by direct read at the cited lines; every performance magnitude is Suspected and NOT MEASURED, because NO live benchmarking was run in this wave (the bench is shared with the running Stage 5A campaign and timings under contention are not evidence). G-006 is Suspected overall (its extra hash pass is Confirmed; the total file-pass count depends on the metacognate verify memo state). Allocation census headline: 148 allocation call sites in territory (src/core 80, src/harness 68) against 601 free( call sites. Declare-then-memset: no re-census; 17 in-territory instances spot-checked against the F-002 census, all present, no misses found (a spot check, reported as such).

### G-001: Joined search checkpoints deep-copy the entire PUCT tree on every budget iteration

- **Classification:** High
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** Call at src/core/pch_stack.c:877 (inside the budget loop at :872, in simulate_task, :821); src/core/pch_stack.c:356 to 402 (pchie_joined_checkpoint); :283 to 306 (pchie_puct_nodes_copy)
- **Affected behavior:** Per-step cost of the joined (model-backed) search path the Carl campaign exercises. No correctness, determinism, or evidence behavior affected. Every budget iteration deep-copies the whole node table (one malloc for the array plus one malloc per node with edges, memcpy of every edge array), computes a digest over the entire tree (:391), and frees the previous iteration's copy. The tree grows by roughly one node per iteration, so cumulative copying, allocation, and digest work over one run grows quadratically in the budget. The checkpoint label is always 0 in this loop, so each copy replaces the last.
- **Proposed correction:** Checkpoint at caller-named phase boundaries, or make the per-iteration checkpoint incremental or copy-on-write; or retain the design and document the quadratic term as an accepted cost with its budget bound stated.
- **Acceptance test:** NOT RUN this wave. Phase 5: quiet-bench timing of a joined run at two budgets showing the per-step cost curve before and after; deterministic replay digest unchanged.

### G-002: Every node expansion builds one heap concept per vocabulary logit, sorts the whole vocabulary, and keeps prior_k (default 8)

- **Classification:** High
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/core/ncm.c:152 to 176 (pchie_ncm_gen_propose_from_logits); :17 to 38 (pchie_ncm_concept_make); :131 to 144 (sort_now); call site src/core/pch_stack.c:714 (expand_node); prior_k default 8 at src/core/pch_stack.c:534
- **Affected behavior:** Per-expansion cost of the main search loop (one expansion per budget iteration). No output value affected: the survivors are the same top-prior_k by score. Each expansion loops over all n logits and calls concept_make for each (two allocations per concept: the name dup_str at ncm.c:23 and the tokens array at :27, although the name built here is the empty string and the token list is a single token), then mallocs a sort array of the full list and qsorts the entire vocabulary-sized list, then truncates to max_candidates and frees the rest. With prior_k 8, each expansion performs 2 x vocabulary allocations plus a vocabulary-sized sort to keep 8 concepts.
- **Proposed correction:** Select the top-prior_k logits with a bounded selection pass over the raw logits first and materialize concepts only for the survivors; or build the 1-token concepts in place in a preallocated arena with no per-concept heap allocation.
- **Acceptance test:** NOT RUN this wave. Phase 5: quiet-bench expansion-cost timing at campaign vocabulary size, before and after; expansion edge sets and PUCT digests byte-identical on the existing search tests.

### G-003: The pet record log observer duplicates the entire journal in memory, one malloc per record, retained for the log's life

- **Classification:** Medium
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/harness/pet_seat.c:17 to 44 (pchie_pet_rec_log_observe), allocation at :36; growth idiom :21 to 33; release only at :317 to 327
- **Affected behavior:** Memory consumption of any session binding this observer to its chain. The observer fires on every chain append, so retained memory equals the full journal payload bytes plus one heap allocation per record, for the log's life; growth is unbounded in journal length, reachable from ordinary inputs by running a longer session. Correctness unaffected. Additionally pchie_pet_rec_log_matches (:347 to 355) re-derives the SHA-256 chain from record 0 over the whole retained log on every call, so each matches check is O(journal size) in hashing on top of the retained copy.
- **Proposed correction:** Stream the log to its JSONL form as records arrive instead of retaining payloads, or retain only kind, length, and head per record (the head is already captured at :43) and re-read payloads from the journal file when a full recompute is requested.
- **Acceptance test:** NOT RUN this wave. Phase 5: peak-RSS measurement on a long synthetic journal before and after; matches verdicts unchanged on existing pet tests.

### G-004: One journal analysis performs three full passes over the chain file

- **Classification:** Medium
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/core/receipt.c:1145 (pchie_receipt_analyze_journal); whole-file read :1165 to 1187 (getline loop, strdup per line at :1187); binding scan re-parsing every line :1277 to 1290 (ja_parse_line at :1281); second full read inside pchie_rederive_ratchet_chain, called at :1316. Callers: :1445 (close and sign) and :1935 (bundle verification)
- **Affected behavior:** Cost of every receipt close and every bundle verification: linear in journal size with a constant factor of roughly three full passes plus a full in-memory copy of the file as individually duplicated strings. Cross-reference: the unbounded-memory aspect of the read is E-005; this finding covers only the repeated-pass structure. See also G-016 for how run_close multiplies whole verifications.
- **Proposed correction:** Fuse the binding scan into the re-derivation pass, or have the analysis consume the already-read lines instead of re-reading the file; keep the authoritative re-derivation itself untouched.
- **Acceptance test:** NOT RUN this wave. Phase 5: verification wall-time and peak RSS on the largest campaign journal available, before and after; all existing receipt verification verdicts unchanged.

### G-005: Span-mode expansion scans the whole concept trie twice per expansion, with concept-count-sized allocations and insertion memmoves

- **Classification:** Medium
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/core/ncm.c:420 to 475 (pchie_ncm_trie_edges_at), allocations :426 to 427, prefix scan :437, insertion memmoves :445 to 446; preceded by :340 to 345 (pchie_ncm_trie_continues); call pair in the search loop at src/core/pch_stack.c:969 and 973
- **Affected behavior:** Per-expansion cost whenever span mode is active: O(concepts x prefix length) for each of two full scans, plus O(distinct tokens squared) worst case from the sorted-insertion memmoves, plus two allocations sized by the total concept count on every call.
- **Proposed correction:** Build an actual trie or prefix-indexed structure at build time so edges-at-prefix is a node lookup; or fuse the continues check into edges_at and size scratch arrays by match count.
- **Acceptance test:** NOT RUN this wave. Phase 5: span-mode run timing before and after at campaign concept counts; expansion edge sets identical on existing span tests.

### G-006: Pack seating reads each pack file again for a standalone SHA-256 after the harness has already streamed and verified it in three seats

- **Classification:** Medium
- **Status:** Suspected (the extra pass in pet_seat.c is Confirmed by direct read; the total full-file pass count depends on the metacognate verify memo state, which this crew did not instrument)
- **Location:** src/harness/pet_seat.c:427 and 439 (seat loads), :456 (standalone hash call); definition :290 to 316 (pchie_pet_file_sha256, 8 MiB buffer at :296 to 297); recombinant path: :598 (three hash passes up front) with seat loads at :626 and 638
- **Affected behavior:** Seating latency for large model packs, the largest files the harness handles. In seat_one_pack the same file is loaded through the stream-and-verify path for three seats and then read end to end once more for the digest that is sealed. Mitigation on record: src/harness/metacognate.c:646 introduces a verify memo ("verify once, seat many"), so repeat seat loads may be cheap; the standalone hash pass is not covered by that memo and always reads the whole file.
- **Proposed correction:** Have the seat load path return the whole-file digest it already computes or verifies against while streaming, and seal that digest; keep the recombinant distinctness check on the returned digests.
- **Acceptance test:** NOT RUN this wave. Phase 5: seating wall-time and bytes-read evidence for the largest campaign pack, before and after; sealed digests unchanged.

### G-007: The joined search loop frees and re-mallocs the leaf logits and hidden buffers, and memcpys both in full, on every iteration

- **Classification:** Medium
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/core/pch_stack.c:911 to 920 (free :911 to 912, malloc :913 to 914, memcpy :918 to 919), inside the budget loop at :872
- **Affected behavior:** Per-step allocator churn and copying in the model-backed search path. Both buffer sizes are properties of the loaded model and do not change between iterations of one run, so the repeated free/malloc pair buys nothing; the buffers are freed once more at loop exit (:1036 to 1037).
- **Proposed correction:** Allocate both buffers once before the loop, sized from the model, and reuse them; keep the single free at loop exit.
- **Acceptance test:** NOT RUN this wave. Phase 5: allocator call counts per joined run, before and after; leaf evaluations and digests unchanged.

### G-008: token_path mallocs a fresh path array on every search iteration

- **Classification:** Low
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/core/pch_stack.c:583 to 606 (token_path, malloc at :589); per-iteration free and call at :941 to 942
- **Affected behavior:** One allocation and free per budget iteration, sized by pick path length; the same per-step heap-traffic pattern as G-001, G-002, and G-007, for a value whose maximum size is bounded by tree depth.
- **Proposed correction:** Reuse a caller-owned scratch buffer grown to the maximum path length seen, or write the tokens into the pick's existing path storage.
- **Acceptance test:** NOT RUN this wave. Covered by the G-007 allocator-count protocol.

### G-009: Session open makes two full passes over the previous journal, plus a third partial pass in one branch

- **Classification:** Low
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** Call sites src/harness/pet_session.c:1456 to 1458 (resume path); :958 to 1000 (verify_prev_journal, full replay via pchie_pet_journal_verify_file at :1109); :869 to 957 (check_previous_pack_identity, second full line-by-line pass); :787 to 820 (stated_head_at, called at :989, re-reads up to the named record)
- **Affected behavior:** Startup latency of a resumed pet session, linear in previous journal size with a constant factor of two full parses (each line also strstr-scanned and each record's payload malloc'd and hex-parsed during replay, :1132 to 1160), plus a third partial read in the grown-journal branch. The two passes answer different questions but read and split the same lines independently; nothing from the first pass is carried into the second.
- **Proposed correction:** Extract the pack-identity fields during the replay pass and pass them to the identity check; keep stated_head_at for the prefix branch, or record the prefix head during replay when the count is known in advance.
- **Acceptance test:** NOT RUN this wave. Phase 5: session-open timing on the largest campaign journal, before and after; all resume verdicts unchanged on existing pet session tests.

### G-010: One bundle verification computes the same trust-policy digest twice

- **Classification:** Low
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/core/receipt.c:1796 and :1837 (both compute pchie_trust_policy_digest inside one verify_bundle_impl call); cost per call at :810 to 870 (two pointer-array mallocs, two qsorts, full policy serialization, one SHA-256)
- **Affected behavior:** Verification cost only; policies are small, so the absolute waste is minor. Named because it is exact, bounded, and free to fix, and because the digest function is not the cheap accessor its call sites suggest. The archived-policy digest computed at :1796 is recomputed at :1837 with no intervening mutation.
- **Proposed correction:** Compute the archived policy's digest once per verification and reuse it at both checks.
- **Acceptance test:** NOT RUN this wave. Existing receipt verification tests pass unchanged; digest values identical.

### G-011: HTN decomposition allocates and re-sorts a method pointer array per expansion attempt, copies the state per attempt, and heap-builds every error string

- **Classification:** Low
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/core/htn.c:331 to 368 (pchie_htn_methods_for malloc at :334 plus insertion sort; pchie_htn_ranked_methods second insertion sort); :117 to 130 (pchie_htn_state_copy, heap duplication of the facts array), used per method attempt at :567; :75 to 80 (err_set2 mallocs a concatenated string per error set), exercised on every backtrack
- **Affected behavior:** Planning cost per pchie_htn_plan_goal / pchie_htn_plan_with_state call (once per task in the search driver, src/core/pch_stack.c:676 to 690). Campaign domain sizes are modest, hence Low; the pattern scales with methods-per-head and backtracking volume, and the method set for a head does not change during a decomposition, so the repeated sort is redundant work.
- **Proposed correction:** Cache the ranked method list per head for the duration of one decomposition, and give the error object a fixed buffer or a no-allocate set path for the backtracking loop.
- **Acceptance test:** NOT RUN this wave. Phase 5: planning timing on the largest campaign domain, before and after; plans produced byte-identical.

### G-012: Dream fragment selection sorts or copies the entire eligible pool to select at most PCHIE_DREAM_MAX_FRAGMENTS fragments

- **Classification:** Low
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/harness/dream.c:354 (elig malloc sized by history->count); :229 to 246 (mode 3: candidate array malloc at :229, full qsort at :243); :251 to 271 (mode 2: pool malloc at :251)
- **Affected behavior:** Cost of one dream call, bounded in frequency (at most one dream per sleep interval, enforced at :322 to 326), hence Low despite the whole-pool work: mode 3 builds and sorts a candidate record for every eligible fragment, and mode 2 materializes a full pool permutation array, in both cases to return k selections. Any change here must be replay-verified bit for bit, because selection output is journal-sealed evidence.
- **Proposed correction:** Partial selection (bounded heap or nth-element style pass) for mode 3 and a partial Fisher-Yates materializing only the drawn prefix for mode 2, preserving the exact seeded outputs.
- **Acceptance test:** NOT RUN this wave. Mandatory if ever remediated: dream replay from recorded seeds produces identical fragment index sets on the existing dream tests, plus timing on a large synthetic snapshot.

### G-013: visnav direction encoding rescans the prototype table and the class table for every classified pixel

- **Classification:** Low
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/vision/visnav.c:296 to 311 (pchie_visnav_px_class, linear scan over all prototypes per pixel); per-pixel call and class-table linear scan at :345 to 358; per-band snprintf and double strlen at :375 to 378
- **Affected behavior:** Per-frame cost of pchie_visnav_encode_dir. The classified region is bounded by the encoder's own geometry, so the absolute pixel count is modest; the finding is the per-pixel constant: up to n_protos squared-distance evaluations (13 in the default table) plus a linear scan of the 7-entry class table to map the returned char back to an index the classifier already knew.
- **Proposed correction:** Have the classifier return the class index alongside the char; leave the prototype scan as is unless a future measured profile indicts it.
- **Acceptance test:** NOT RUN this wave. Existing visnav tests produce identical direction views; timing only if Phase 5 profiles this path.

### G-014: JSONL journal writers malloc a fresh hex buffer for every record written

- **Classification:** Low
- **Status:** Confirmed (structure); magnitude Suspected, NOT MEASURED
- **Location:** src/harness/pet_seat.c:357 to 375 (pchie_pet_write_jsonl, malloc at :364); the same pattern in src/harness/pet_session.c:671 to 705 (append_records, malloc at :685)
- **Affected behavior:** One allocation and free per record on every journal flush or export, sized at twice the payload length. Bounded and predictable; named to complete the per-record allocation census for the journal write path.
- **Proposed correction:** Hoist one scratch buffer out of each loop, grown on demand.
- **Acceptance test:** NOT RUN this wave. Written JSONL bytes identical on existing journal tests.

### G-015: visnav observations: bounded quadratic string appends, double-buffered PNG decode, double sscanf config parse

- **Classification:** Informational
- **Status:** Confirmed (structure); no cost claim beyond the bounded shapes stated
- **Location:** src/vision/visnav.c:483 to 489 (append computes strlen of both strings per call), used throughout pchie_visnav_build_obs at :491 to 526; :412 to 433 (pchie_visnav_dir_phrase, strncat with a fresh strlen per cell); :104 to 199 (PNG decode keeps the compressed concatenation, the raw filtered image, and the final RGB buffer live in sequence); :253 to 285 (config load scans each line once for its key and again with the full format)
- **Affected behavior:** None beyond small bounded costs: the string builders write into fixed-capacity struct buffers, the PNG path's peak memory is roughly compressed plus raw plus decoded for one image, and the config parse is a one-time load. Recorded so the F-008 follow-up read is complete, not as defects.
- **Proposed correction:** None proposed.
- **Acceptance test:** CITED (this read is the record).

### G-016: run_close adoption performs two complete bundle verifications in one operation

- **Classification:** Informational
- **Status:** Confirmed (structure)
- **Location:** src/core/run_close.c:677 to 684 (verify the incumbent generation) and :687 to 695 (verify the candidate generation); each verification includes the G-004 journal analysis
- **Affected behavior:** Adoption latency is two full verification costs, including two full journal re-derivations. This reads as a deliberate safety design (never displace a verified incumbent, per the comment at :669 to 672), and the crew records the cost fact without proposing any weakening of it, per the directive's precedence of verification over speed.
- **Proposed correction:** None proposed.
- **Acceptance test:** CITED (this read is the record).

### G-017: Two recomputation patterns in the search core are deliberate, documented tradeoffs; one sort-per-push exists only on a test-exercised path

- **Classification:** Informational
- **Status:** Confirmed (structure)
- **Location:** src/core/search.c:471 to 490 (pchie_commit_select recomputes commit weights in a second pass; the comment at :471 states the no-allocation tradeoff explicitly); src/core/ncm.c:146 to 151 (pchie_ncm_gen_add re-sorts the whole list on every add via sort_now); tree-wide caller search shows pchie_ncm_gen_add is exercised only from tests/test_ncm_candidate.c:51, not from any production path in src/
- **Affected behavior:** None in production for gen_add. commit_select is recorded so a later reader does not mistake a stated tradeoff for an oversight. pchie_puct_select also makes two passes over a node's edges per descent level (src/core/search.c:313 to 345); the passes are over per-node edge counts and are not indicted.
- **Proposed correction:** None proposed. If gen_add ever gains a production caller, G-002's selection concern applies to it and it should be re-read then.
- **Acceptance test:** CITED (this read is the record).

### G-018: F-008 follow-up observations: policy-value literals in visnav.c and pet_seat.c

- **Classification:** Informational
- **Status:** Confirmed (values and locations, by direct read of both files in full)
- **Location:** src/vision/visnav.c and src/harness/pet_seat.c, detailed in the affected behavior
- **Affected behavior:** None. This entry discharges Crew G's F-008 follow-up duty: naming which literals in the two densest files are policy values versus data values, as observations for the register; Crew F owns any style finding and Crew G files none here. In visnav.c, the F-008 density (170 literals, 283.8 per 1,000 lines) is mostly data: the 13-entry prototype RGB table (:229 to 231) and pixel arithmetic. The genuine policy values are the encoder defaults: band geometry tables band_top {99, 67, 43, 30} and band_bot {127, 99, 67, 43} (:213 to 220), strip_half 18, pit_pct 25, lamp_pct 20, glass_pct 30 (:221 to 225), the 320.0 x 180.0 reference frame (:327), and the decision thresholds in pchie_visnav_glass_at_feet (3, 12, 70; :470) and pchie_visnav_key_bands_clean (10; :479). These are exactly the values a human naming pass should name, because they are the vision policy. In pet_seat.c, the F-008 density (182 literals, 260.4 per 1,000 lines) is overwhelmingly data: the record-format tag numbers and byte-offset arithmetic inside pchie_pet_describe (:118 to 330) and the event-name switch (:46 to 111) describe a fixed journal format, not tunable policy. The few policy-flavored values are resource choices: the 8 MiB hashing buffer (:296), the record log's initial capacity 64 (:23, already counted in F-001's grow-idiom sites), and the fixed text buffers 2048, 1400, and 4096 (:360, 476, 545). A naming pass over pet_seat.c would find far less to name than the density figure suggests.
- **Proposed correction:** None from Crew G. Register note for Crew F's naming pass: visnav.c first, pet_seat.c mostly skippable except the resource values named above.
- **Acceptance test:** CITED (F-008's own acceptance test governs any naming pass: re-measurement with the same method).

## Crew C findings: deterministic execution (landed 2026-12-24)

Full text and evidence: PCHIE-DETERMINISM-AUDIT.md and the crew findings file held by the coordinator. Count: 14 findings. Critical 0, High 1, Medium 2, Low 2, Informational 9. Confirmed 11, Suspected 2, Confirmed by CITED record 1 (C-001). Checks run on the crew's scratch copy (make -j2, MJ_HEMI=none): full build PASS; 14 determinism-relevant test binaries PASS (det_math, pc_math, dream, dream_provenance, rollouts_at, join_order, threadpool, spine, search_rules, research, rl_run_compare, neml, run_manifest, receipt). NOT RUN, kept distinct: make thread-gate by this crew (the process was killed by SIGTERM after the 1-thread column only; an earlier draft of the crew's findings briefly carried a PASS claim for the gate sourced from the Makefile's own success-message text, and the crew caught and corrected it to NOT RUN with the reason stated before delivery... recorded here because that is the precision standard working); cross-compiler reproduction (no second toolchain on the bench); g4-fidelity-test; full make test; the row-by-row Appendix A diff (C-014).

### C-001: Cross-machine training parity gate FAILED, 2026-12-24 (preserved historical finding)

- **Classification:** High (confirmed determinism defect, cross-platform scope)
- **Status:** Confirmed by the gate record (CITED as evidence; the gate was not re-run by this crew and must not be re-run against the frozen Stage 5A campaign)
- **Location:** No single line in this tree; see the code-level analysis and C-002.
- **Facts of record (CITED from the parity gate report in the Stage 5 record):** the workstation re-run of training run s5a-b-r1 reproduced every episode trajectory and every recorded score exactly, but the final checkpoint is not bit-identical. Bench SHA-256 35470fcf8d2171732a6a2e92e272bf104d0813db41f4c632c68386157d91367e; workstation SHA-256 9fc12c80d95bdd07eb314752b228c679db1f9f6b52fc72bfea1e511f195c83c4; both 2,382,945 bytes. First divergence at dream 1, weight_delta_l2 relative difference about 8e-08 (0.000167218705 vs 0.000167218719), a floating point last-bit class difference between the two builds' compilers and math libraries (bench Ubuntu gcc 13.3.0; workstation MSYS2 gcc 16.2.0). Cross-machine EVALUATION parity is bit-exact (mean -3.188576 on both machines).
- **Affected behavior:** Training (the dream consolidation weight update path) is not bit-reproducible across compilers or math libraries, although evaluation and episode trajectories are. Any claim of cross-machine training replay bit-exactness is false as of 2026-12-24.
- **Code-level analysis (crew's inference, labeled as such):** the arithmetic that produced weight_delta_l2 is not in this tree (C-002). Within this tree the same last-bit exposure class exists at exactly the sites in C-003 and is elsewhere engineered away: deterministic math (pchie_exp_det, include/pchie_c/g4_kernels.h:150 to 172, built from + - * / only; pchie_det_ln and pchie_det_pow, src/core/search.c:9 to 43; the pc_* family, src/pc_math.c:110 to 302), pinned FP flags (Makefile:11 to 19), and FP results quantized to integers before they feed any hash (PUCT priors become prior_q20 integers at src/core/search.c:191 to 198 before the hash mix at :385). The parity failure therefore localizes, by elimination inside this tree, to FP arithmetic in the out-of-tree learner path that neither uses a deterministic-math implementation nor quantizes before recording. That localization is the crew's inference from the tree plus the gate record, not a gate fact.
- **Proposed correction:** In the learner path that owns the dream weight update, route the update arithmetic through a deterministic-math implementation of the kind this tree already carries, or record a per-platform numeric-mode binding in the run manifest and refuse cross-platform checkpoint bit-identity claims. Do not weaken the parity gate.
- **Acceptance test:** The same training run executed on the bench (gcc 13.3.0) and the workstation (MSYS2 gcc 16.2.0) produces bit-identical checkpoint SHA-256, with trajectories and scores still identical; the new gate record replaces nothing in the historical record.

### C-002: The training path that failed parity is not present in this tree

- **Classification:** Informational (scope fact bounding every other Crew C verdict)
- **Status:** Confirmed
- **Evidence:** A tree-wide search for weight_delta, consolidation, and dream-weight symbols across src/, include/, tests/, and tools/ returns zero hits. The only dream implementation in the tree, src/harness/dream.c, performs fragment SELECTION only: its sole FP uses are the mode-3 jitter at :223 (floor, an exactly-rounded operation) and double sort keys at :241 with a total-order comparator at :186 to 194; it mutates no weights and computes no weight delta. Present in the tree: the PCHIE harness, search, RL, research, and trace layers, the deterministic math libraries, the manifest and receipt machinery. Not present: the Carl learner's weight-update (dream consolidation) code and the Mjolnir model code; those live in the project-carl and Mjolnir trees outside this audit tree (per the Stage 5 record), which is where the C-001 divergence physically occurred.
- **Affected behavior:** No determinism verdict in this audit covers the learner arithmetic itself. Any future parity remediation must be audited in the tree that holds that arithmetic.
- **Proposed correction:** None (recorded so the register does not overclaim coverage).
- **Acceptance test:** None.

### C-003: Raw libm transcendentals feed recorded bytes in the pet emotion probe

- **Classification:** Medium
- **Status:** Suspected (mechanism confirmed by reading; no cross-compiler reproduction run by this crew)
- **Locations:** src/harness/pet_emotion_probe.c:20 (exp into absolute_probability), :21 (lround into a recorded byte), :47 (lround of 255.0 * exp(...) into a recorded byte)
- **Affected behavior:** exp() is a libm transcendental whose last bit is not guaranteed identical across libm implementations (the exact failure class of C-001: bench gcc 13.3.0 and glibc versus workstation MSYS2 gcc 16.2.0). Here the FP result is rounded into recorded uint8 outputs (absolute_byte, relative_affinity), so a last-bit difference at a rounding boundary flips a recorded byte. The tree's own deterministic exp (pchie_exp_det, include/pchie_c/g4_kernels.h:150) exists and is not used at these sites. Two lesser instances of the same pattern, display or report only: src/hemi_driver.c:864 (sqrt inside a printf at 4 decimal places) and src/ternary/pchie_ternary_convert.c:797, 803, 809 (sqrt in reported reconstruction statistics; sqrt is IEEE correctly rounded, so the exposure there is the surrounding double arithmetic and division, not sqrt itself).
- **Proposed correction:** Route the probe's exp through pchie_exp_det or an equivalent deterministic implementation, and state in the header whether the probe's bytes are replay-grade or display-grade.
- **Acceptance test:** The probe run under two different libm builds produces byte-identical absolute_byte and relative_affinity outputs on the existing test_pet_emotion_probe fixtures, or the outputs are documented as display-grade and excluded from recorded digests.

### C-004: Trust policy digest input order is unspecified when key ids or profiles repeat

- **Classification:** Medium
- **Status:** Suspected (the comparators and digest path are confirmed by reading; whether duplicate ids can reach the sort was not verified... policy validation upstream was not fully traced by this crew)
- **Locations:** src/core/receipt.c:802 to 805 (cmp_trust_key_ptr compares key_id by strcmp only) and :806 to 809 (cmp_trust_req_ptr compares profile by strcmp only); both feed qsort at :820 and :832 inside pchie_trust_policy_digest (:810), whose output is a SHA-256 digest over the sorted entries
- **Affected behavior:** qsort is not stable, and the order of comparator-equal elements is unspecified and differs between qsort implementations (glibc versus the MSYS2 runtime is exactly the C-001 platform pair). If a policy ever carries two keys with the same key_id (or two requirements with the same profile) with different remaining fields, the digest can differ across platforms for identical policy content... an evidence-integrity surface, cross-referenced to Crew E's verification territory. Every other qsort comparator in the deep-reading territory is a total order (C-011), which makes this pair the exception. The same pattern at lower stakes: src/core/minijson.c:129 to 136, key_cmp is total on key bytes and length, so only exactly duplicate keys are comparator-equal there.
- **Proposed correction:** Extend both comparators with a final tie-break over the full serialized entry, or reject duplicate key_id and profile values before sorting, with a test.
- **Acceptance test:** A fixture policy containing duplicate key_id entries with different fields yields the same pchie_trust_policy_digest when its entries are presented in permuted input orders, on both platform families; or the duplicate case is refused with a named error.

### C-005: Manifest nonce falls back to time, pid, and a process counter... and on Windows that fallback is the only path

- **Classification:** Low
- **Status:** Confirmed
- **Locations:** src/core/run_manifest.c:833 to 858 (pchie_manifest_nonce). The /dev/urandom read is inside `#if !defined(_WIN32)` at :836 to 844; the fallback at :845 to 858 mixes (uint64_t)time(NULL), getpid() (non-Windows only), and a static counter. Header contract: include/pchie_c/run_manifest.h:206 to 208 (the nonce is instance class; its source is not part of any deterministic claim)
- **Affected behavior:** No experiment output depends on the nonce, so run determinism is unaffected. The concern is uniqueness and predictability of an instance identifier: on Windows builds the time-derived path is unconditional, the counter is per-process, and two processes started in the same second on the same machine are separated only by pid and counter state. Cross-reference Crew E for any place a nonce collision would matter.
- **Proposed correction:** Use the OS randomness source on Windows as well (the tree already wraps BCryptGenRandom in pchie_os_random_bytes, src/auth/stream_auth.c:22 to 50), and keep the time path only as a last resort with the limitation stated.
- **Acceptance test:** On a Windows build, pchie_manifest_nonce output is sourced from BCryptGenRandom (code inspection plus a stubbed-failure test showing the fallback is reached only on OS-source failure).

### C-006: A wall-clock timestamp is a field of the recorded NEML receipt

- **Classification:** Low
- **Status:** Confirmed
- **Locations:** src/neml/neml_io.c:1225 passes (uint32_t)time(NULL) into pchie_neml_recorder_finish (src/neml/neml.c:78 to 83), which stores it in rc.timestamp_utc; the receipt is the fixed 256-byte record defined at include/pchie_c/neml.h:23 to 37 and enters the ring and journal byte stream (src/neml/neml.c:173 to 177)
- **Affected behavior:** By design (it is a timestamp), but two otherwise identical runs produce receipt bytes that differ in exactly this field. Any byte-exact replay comparison over NEML receipts must exclude timestamp_utc explicitly, or it will report a false divergence of the same shape as C-001.
- **Proposed correction:** None to the field; document the exclusion in the replay comparison procedure, next to the field definition.
- **Acceptance test:** Documentation check: the replay procedure names timestamp_utc as the one non-replay field of the receipt record.

### C-007: UDecimal16 and UDecimal12 are not present in this tree

- **Classification:** Informational
- **Status:** Confirmed
- **Evidence:** Tree-wide search for UDecimal, udecimal, Decimal16, and Decimal12 across all first-party files (excluding .git) returns zero hits. The only decimal mentions are canonical decimal TEXT parsing (for example src/harness/pillars.c:283) and a generated-table comment (src/ternary_core/ternary_research_tables.h:5).
- **Affected behavior:** None in this tree. Per the directive, UDecimal16 and UDecimal12 belong to a separately commissioned research track; this crew records presence and status only and makes no numerical representation proposal. Status in this tree: absent... neither implemented, stubbed, nor referenced.
- **Proposed correction:** None.
- **Acceptance test:** None.

### C-008: The build links OpenMP, but no first-party code uses it

- **Classification:** Informational
- **Status:** Confirmed
- **Locations:** Makefile:18 to 20 adds -fopenmp when OPENMP=1 (the default). A tree-wide search for `#pragma omp` and omp_ runtime calls across src/, include/, tests/, and tools/ returns zero hits.
- **Affected behavior:** The -fopenmp flag is inert for first-party code: it links libgomp but parallelizes nothing. All actual threading in the tree is C11 threads and pthreads (src/core/join.c, src/runtime/thread_pool.c, src/ternary/pchie_ternary_convert_util.c). In particular there is no OpenMP reduction anywhere, so the directive's OpenMP-reduction question has a clean negative answer for this tree. The flag remains a latent risk only if a future pragma is added casually, because an OpenMP FP reduction's order can vary with thread count.
- **Proposed correction:** Either drop -fopenmp from the default flags or add a comment in the Makefile stating why it is linked (the generated build identity already records the full flag string, Makefile:69).
- **Acceptance test:** Build with OPENMP=0 and OPENMP=1 produces identical test-battery results (already the expectation; the check documents it).

### C-009: Thread-count invariance is engineered at the reduction sites checked

- **Classification:** Informational (positive observation with stated limits; limits in C-010)
- **Status:** Confirmed (by code reading). This crew's own thread-gate run did NOT complete (NOT RUN; see the checks note above), so no gate PASS is claimed by this crew; the gate's standing PASS record belongs to the earlier crews' runs.
- **Evidence:** Rollouts: src/core/spine.c:465 to 479, each rollout item derives its seed from its index and writes only its own out[i] slot; the combined digest at :481 to 490 folds results in index order, sequentially. The dispatcher (src/core/join.c:131 to 190, pchie_join_parallel_for) partitions [0, count) into fixed contiguous ranges by worker index; item results do not depend on which worker ran them. Ternary conversion statistics: src/ternary/pchie_ternary_convert.c:836 to 868 accumulates FP statistics per row only (a row is never split across workers), and :890 to 903 combines the per-row partials in fixed row order (the code comments say exactly this). The group fit worker (:736 to 757) writes disjoint per-group outputs. Result: statistics are identical for any thread count, even though ternary_pick_thread_count defaults to the online CPU count when the caller passes 0 (src/ternary/pchie_ternary_convert_util.c:127 to 145).
- **Proposed correction:** None.
- **Acceptance test:** make thread-gate run to completion (its Makefile:228 to 246 definition compares 1, 2, 4, and 8 threads); NOT RUN to completion by this crew.

### C-010: What the thread gate does not cover

- **Classification:** Informational
- **Status:** Confirmed
- **Evidence:** The thread gate (Makefile:228 to 246) compares output hashes across 1, 2, 4, and 8 threads for its listed workloads, on one machine, with one compiler and one libm. It does not cover: cross-compiler or cross-libm variation (the C-001 axis); the ternary converter at varying thread counts (no gate line runs it); the g4 fidelity reconstruction check, a standalone target explicitly not wired into make test (Makefile:195 to 203, comment at :195 to 197); or any code outside this tree, including the C-001 learner path.
- **Proposed correction:** Wire g4-fidelity-test into the standard battery or record why it stays standalone; add a ternary conversion line to the thread gate.
- **Acceptance test:** make test output shows the fidelity and ternary lines, or the Makefile comment records the deliberate exclusion.

### C-011: Iteration and sort order in the deep-reading territory is deterministic, with the C-004 exception

- **Classification:** Informational (positive observation)
- **Status:** Confirmed
- **Evidence:** There are no hash maps or unordered containers in the C tree; all iteration over collections is over arrays in index order. Every qsort comparator in src/core, src/rl, src/research, src/trace, and src/harness was read: prio_cmp (src/core/search.c:152 to 159, total order over logit, key, index), edge_token_cmp (src/core/search.c:160 to 164, distinct tokens), rank_cmp (src/core/pch_stack.c:1163 to 1168, tie-break on id), lesson_cmp (src/research/research_layers.c:293 to 305, tie-break on original index), thought_rank (src/research/research_layers.c:956 to 961, tie-break on id), candidate_cmp (src/harness/dream.c:186 to 194, tie-break on position), cmp_item (src/core/ncm.c:129 to 140, original index as last key), key_cmp (src/core/minijson.c:129 to 136), entry_cmp (src/ternary_folder.c:221 to 224), and the scalar i32/u32 comparators (src/core/gate.c:25, src/core/htn.c:105, src/core/search.c:500). The only comparators that can return 0 for distinct items are the pair in C-004. FP reductions in the territory are sequential single-threaded loops in fixed index order (for example src/core/search.c:404 to 414 and :439 to 449), apart from the engineered cases in C-009.
- **Proposed correction:** None.
- **Acceptance test:** None (standing check: any new qsort comparator must be a total order).

### C-012: Canonical serialization verdicts per site examined

- **Classification:** Informational (positive observations, one byte-order note)
- **Status:** Confirmed for the sites listed; sites not listed were not examined (see the crew report's unexamined list)
- **Evidence:** Hash chain records: src/core/chain.c hashes length-prefixed payload bytes and field-wise encodings (sha_lp at :354 to 360 writes a 4-byte length then the bytes; record framing at :208). No struct image is hashed. Receipts and manifests: built field by field through the byte buffer puts used throughout src/core/receipt.c and src/core/run_manifest.c; the manifest digest binds field encodings, and the manifest records PLATFORM, BYTE_ORDER, and NUMERIC_MODE explicitly (src/core/run_manifest.c:820 to 831). Dream records: field-wise big-endian encoding including the RNG name and the seed (src/harness/dream.c:388 to 445), so a dream replays from its record alone. The one raw-struct serialization in the tree is safe by construction: the NEML receipt and ring (include/pchie_c/neml.h:15 to 64) sit under `#pragma pack(push, 1)` with explicit reserved fields and _Static_assert sizes (event 32 bytes, receipt 256 bytes, ring header 32 bytes), so there is no padding to leak; producers zero the struct before filling it (src/neml/neml.c:82 and :115); the ring serializes by memcpy of the packed header and slots (src/neml/neml.c:173 to 177). Note: the packed image is host byte order; no byte-order conversion or check exists on this path, so the record format is portable only between same-endian hosts. Both C-001 machines are little-endian, so this is a portability note, not a parity factor. No instance of a struct memcpy into a digest, or of fwrite of a bare struct, was found in src/core, src/rl, src/research, or src/trace (pattern search plus reading of every fwrite site in src/: all write byte buffers, text, or fixed byte arrays; the one sizeof-block write, src/synthetic.c:290, writes a uint8_t array).
- **Proposed correction:** State the little-endian assumption at the NEML record definition, or record it in the portability notes.
- **Acceptance test:** Documentation check at include/pchie_c/neml.h.

### C-013: Seed custody: no ambient randomness reaches a recorded experiment artifact

- **Classification:** Informational (positive observation, census summary; the full census is in PCHIE-DETERMINISM-AUDIT.md)
- **Status:** Confirmed
- **Evidence:** Zero calls to rand(), random(), srand(), or any libc PRNG anywhere in src/ or include/ (tree-wide search). All experiment randomness derives from caller-supplied uint64 seeds through deterministic generators: splitmix64 (src/maze.c:7, src/core/spine.c:388 to 395), mulberry32 (src/harness/dream.c:21 to 30, seed sealed into the dream record at :394 to 395). The run manifest classifies SEED_AGENT, SEED_ENVIRONMENT, RNG_SCHEDULE, and NOISE_SEED as DETERMINISTIC fields (src/core/run_manifest.c:84 to 91) and requires them per run class (:523 to 545). OS randomness (pchie_os_random_bytes, src/auth/stream_auth.c:22 to 50) is used only for key material and the TESLA secret seed, whose kind is recorded (src/auth/stream_auth.c:574 to 610, :651 to 709), and for anchor key generation (src/anchor/anchor.c:558) and Ed25519 key generation (src/core/receipt.c:584 to 591)... key custody, not experiment content. One default to note: the joined stack's root seed defaults to the constant 42 at src/core/pch_stack.c:535; it is a fixed constant, not an ambient source, and callers set it through the normal configuration path.
- **Proposed correction:** None.
- **Acceptance test:** None (standing check: the rand-family search stays at zero hits).

### C-014: Declare-then-memset in Crew C territory: no instances beyond the Crew F census found by this crew's scan

- **Classification:** Informational
- **Status:** Confirmed (within the stated method)
- **Method and evidence:** This crew re-ran Crew B's adjacency scan (bare declaration immediately followed by memset(&var, 0, sizeof ...)) over src/core, src/rl, src/research, and src/trace. It found 48 instances, and the set is exactly Crew B's B-011 territory subset (which Crew F's census, F-002, subsumes): zero instances in the territory that the earlier lists missed, by this method. A row-by-row diff against Crew F's 206-row Appendix A table was NOT RUN by this crew; the adjacency method also cannot see wider declaration-to-memset separations, which is Crew F's stated pairing window, not this crew's.
- **Proposed correction:** None beyond F-002's.
- **Acceptance test:** None for this crew.

## Crew D findings: concurrency and resource ownership (landed 2026-12-24)

Full text and evidence: the crew findings file held by the coordinator; the workstream summary is in PCHIE-SOURCE-AUDIT-REPORT.md. Count: 10 findings. Critical 0, High 2, Medium 3, Low 4, Informational 1. Confirmed 6, Suspected 4. Builds ran only on the crew's scratch copy (make -j2, MJ_HEMI=none). Declare-then-memset: no in-territory instances missed by Crew F's census (the territory memsets act on caller-supplied structs inside init functions, a different pattern, documented in the crew findings).

### D-001: kv_pool.h "Thread-safe reads" is false; the NOT thread-safe contract at the top of the same header is the true one (settles B-009)

- **Classification:** High
- **Status:** Confirmed
- **Locations:** include/pchie_c/kv_pool.h:15 to 17 (the NOT thread-safe contract) versus :79 ("Thread-safe reads"); src/runtime/kv_pool.c:324 to 341 (kv_read), :264 to 305 (ensure_private), :116 to 186 (table_audit), :207 to 222 (drop_range)
- **Affected behavior:** Any caller that believes line 79 and reads a pool from one thread while another thread writes, forks, releases, trims, or validates on the same pool.
- **Evidence:** There is no synchronization primitive anywhere in src/runtime/kv_pool.c: no atomics, no locks, no fences; every pool field is plain memory. kv_read reads p->refs[pg] at :334 to decide the page is live, then dereferences p->arena at :340; a concurrent release or drop_range decrements refs and returns the page to the free list, and a concurrent alloc_page (:104 to 114) can hand the same page to a new writer: the check at :334 and the dereference at :340 are a time-of-check/time-of-use pair with no atomicity between them. A concurrent pchie_kv_k_write runs ensure_private, which mutates refs, free_list, n_free, cow_copies, and the arena itself (the CoW memcpy at :283 to 284), and writes through the returned pointer afterwards; a reader holding the pointer returned by pchie_kv_k_read reads the same arena floats with no ordering against any of that. Even the read-like audit path mutates the pool object: table_audit (:138 to 149) reallocs p->audit_ids, updates p->audit_ids_cap, sorts in that scratch, and writes p->err on failure paths, so pchie_kv_table_validate cannot run concurrently with any other call on the pool, including another validate (this is exactly the audit scratch B-009 and B-003 noted). The pointer returned by the read functions points into the arena; its validity ends at the next release, trim, truncate, or pool free on any thread, and nothing in the API revokes or versions it. Dynamic check, stated honestly: a ThreadSanitizer probe (reader and writer threads, 2,000,000 iterations each, scratch build only) produced NO sanitizer report; on this bench TSan also failed to report a naked two-thread heap float race written as a control, so the absence of a report is a limitation of the tool here, not evidence of safety. The verdict rests on the code evidence, which needs no tool: unsynchronized plain reads and writes of the same fields is a data race under C11 regardless of what any one run observes.
- **Verdict on B-009:** kv_pool.h:15 to 17 is true of the implementation. kv_pool.h:79 is false as written. The strongest true statement is narrower: concurrent reads are safe only while no thread calls any mutating entry point on the pool or the table, which is the single-coordinator contract of :15 to 17 restated, not a separate thread-safe-reads guarantee.
- **Proposed correction:** Change kv_pool.h:79 to state that reads carry the same single-coordinator contract as every other call on the pool, and delete the words "Thread-safe reads". No synchronization change is proposed; the architecture's mutex-free coordinator principle is deliberate and the implementation honors it.
- **Acceptance test:** Header text review against kv_pool.c, plus a grep showing no remaining "thread-safe" claim for kv_pool anywhere in include/.

### D-002: pchie_parallel_for is unsafe under concurrent or nested calls on one pool, and the header states no single-caller contract; TSan confirms the races

- **Classification:** High
- **Status:** Confirmed (code reading plus TSan probe)
- **Locations:** src/runtime/thread_pool.c:222 to 252 (pchie_parallel_for), :224 to 227 (plain writes of fn, ctx, count, first_error), :233 to 236 (temporary mutation of p->n), :238 to 240 (fail_at reset), :210 to 219 (pchie_thread_pool_free); include/pchie_c/thread_pool.h:19 to 28 (the API, silent on caller threading)
- **Affected behavior:** Two coordinator threads driving one pool at once, a job that itself calls pchie_parallel_for on the same pool (nesting), or pchie_thread_pool_free running while a parallel_for is in flight.
- **Evidence:** The fork/join synchronization inside one call is correct: fn, ctx, and count are published by the acq_rel generation increment at :242 and read by workers after an acquire load of gen at :103, and fail_at is read by the caller only after the acquire spin on remaining at :245 to 251 observes zero, which orders it after each worker's acq_rel decrement at :118. A single caller at a time is safe. Nothing enforces or documents the single-caller condition: fn, ctx, count, and first_error are plain (non-atomic) fields written at :224 to 227 by every call; remaining is stored at :241 and gen incremented at :242 with no check that a previous call finished. A second concurrent call overwrites the first call's job mid-flight: workers pick up the new generation and run the new call's ranges against the new fn and count, the two callers share one remaining counter, and either caller can observe the other's completion and fold a first_error from fail_at slots the other call reset at :238 to 240. A nested call from inside a job has the same effect from within. pchie_thread_pool_free (:210 to 219) sets stop and joins; called concurrently with an in-flight parallel_for it tears the pool down under the other caller with no interlock. Dynamic confirmation: a scratch ThreadSanitizer probe (two caller threads, 50 rounds each of pchie_parallel_for on one 4-worker pool, pthread-shim TSan build, see D-008) produced 12 ThreadSanitizer data-race warnings, with summaries naming src/runtime/thread_pool.c:224, :225, :226, :227, and :240 in pchie_parallel_for (exit code 66). Contrast inside the same tree: kv_pool.h:15 to 17 and several harness headers state their coordinator-thread contract explicitly; thread_pool.h states none, although the pool is the one component whose whole purpose is threads, so a caller has the least reason to guess the restriction.
- **Proposed correction:** State the contract in include/pchie_c/thread_pool.h: one caller thread at a time per pool, no nesting on the same pool, and free only when no parallel_for is in flight. If enforcement is ever wanted, a busy flag claimed by an atomic exchange at entry and released at exit, failing closed, fits the existing mutex-free design; that is a design decision for JD, not part of this finding.
- **Acceptance test:** The two-caller TSan probe, run against a build whose header carries the contract, is out-of-contract usage and is retired; a contract test instead asserts the documented behavior, and the existing test_threadpool suite (which is single-caller) still passes, including under the TSan shim build.

### D-003: pchie_det_join_deposit publishes the filled flag before it copies the payload

- **Classification:** Medium
- **Status:** Suspected
- **Locations:** src/core/join.c:52 to 61 (pchie_det_join_deposit; the atomic exchange at :56, the memcpy at :60), :63 to 74 (pchie_det_join_complete), :75 to 95 (pchie_det_join_fold_ready), :96 (pchie_det_join_slot); include/pchie_c/join.h:28 to 35
- **Affected behavior:** A coordinator that polls pchie_det_join_complete while deposits are still arriving, then reads slots.
- **Evidence:** Deposit claims the slot first: atomic_exchange_explicit on filled[work_id] with memory_order_acq_rel at join.c:56, and only afterwards memcpy's the value into the slot at :60. The flag that means "payload present" becomes visible to other threads before the payload is written. pchie_det_join_complete (:63 to 74) has no "after the phase boundary" qualifier in the header, unlike fold_ready, whose comment at join.h:32 to 34 does say "Coordinator, after the phase boundary". A caller polling complete() concurrently with depositors, which the API surface invites, can observe filled set for every id, call pchie_det_join_slot, and read a slot whose memcpy is still in flight: a torn or stale payload folded as if complete. No in-tree manifestation was found: the in-tree fold path reads slots only after the dispatcher's thread join (tests/test_join_order.c:23 to 27 fold after pchie_join_parallel_for returns), and thread join is a true phase boundary that orders the memcpy. The hazard is in the API's stated contract, not in a current caller. Dynamic check, stated honestly: a TSan probe with one depositing thread and one polling thread produced no report on this bench (the same bench limitation noted in D-001 applies). The finding is Suspected on code-ordering evidence alone.
- **Proposed correction:** Copy the payload first, then publish with a release store of filled, keeping the duplicate claim by having only the thread that wins a separate claim step copy... in concrete terms, claim and publish need two steps: an exchange on a claimed flag for duplicate detection, the memcpy, then a release store on filled. complete and fold_ready already acquire-load filled, so the reader side needs no change.
- **Acceptance test:** A stress fixture that deposits from 4 threads while a fifth polls complete() and immediately hashes every slot, run for many rounds under the TSan shim build and plain, requiring zero torn hashes; the existing test_join_order suite still passes 9 of 9.

### D-004: pchie_join_parallel_for returns true with no work run when the dispatcher is invalid

- **Classification:** Medium
- **Status:** Confirmed
- **Locations:** src/core/join.c:131 to 134 (the early return), :99 to 110 (pchie_join_dispatcher_init refusing workers outside 1..16 by setting workers to 0); a caller that does check: src/core/spine.c:476 to 481
- **Affected behavior:** Any caller that ignores the false return of pchie_join_dispatcher_init, or uses a zero-initialized dispatcher, receives success from parallel_for although not one item ran.
- **Evidence:** join.c:133 reads `if(d->workers <= 0 || count <= 0) return true;`. One condition covers two different cases: count <= 0 is a legitimate empty range, but workers <= 0 means the dispatcher was refused at init or never initialized. Both return true. The thread pool's equivalent entry point has no such silent path: pchie_thread_pool_new returns NULL when it cannot start threads. In-tree, pchie_run_rollouts checks init's return (spine.c:481), so no current caller is harmed; the trap is for the next caller, and it fails in the worst direction, reporting success for work that never happened.
- **Proposed correction:** Return false when d->workers <= 0, and keep true only for count <= 0 with a valid dispatcher.
- **Acceptance test:** A unit case that inits a dispatcher with 0 workers (init returns false), then calls pchie_join_parallel_for on it and requires a false return; and a valid dispatcher with count 0 still returns true.

### D-005: Generation publication and adoption take no lock; the duplicate check is a TOCTOU pair and CURRENT is last-writer-wins

- **Classification:** Medium
- **Status:** Suspected
- **Locations:** src/core/run_close.c:457 to 461 (file_exists duplicate check), :466 to 492 (staging nonce; the non-atomic static counter at :470), :564 to 582 (rename into place, then CURRENT written), :622 to 715 (pchie_bundle_adopt_generation, no lock); include/pchie_c/run_close.h (no threading or single-caller contract stated); mitigation on one path only: src/core/promotion.c:418 to 502 (commit_tx holds the anchor claim across publish)
- **Affected behavior:** Two processes, or two threads, publishing or adopting generations against one root concurrently. Cross-reference E-009, which audited the authorization logic of these same paths; this finding covers only their concurrency and lifetime behavior.
- **Evidence:** pchie_publish_generation checks file_exists(gen_dir) at :457 and renames the staging directory onto gen_dir much later at :566, after staging, verifying, and re-reading every member. On POSIX, rename of a directory onto an existing non-empty directory fails, so the second publisher most likely errors at :566 rather than overwriting; but it errors after doing all the work, and on the window between :457 and :566 both publishers believe the id is theirs. The check is advisory, not a claim. CURRENT is written after the rename by a plain durable write at :574 to 582 with no lock. Two publishers of different generations can interleave as A rename, B rename, B CURRENT, A CURRENT, leaving CURRENT naming the generation that finished first. Nothing is corrupted, and both generations exist and verify, but which generation is current becomes a scheduling artifact instead of a decision. pchie_bundle_adopt_generation (:622 to 715) verifies the incumbent and the candidate and then writes CURRENT, all unlocked; a publish or a second adoption interleaved between its incumbent check (:666 to 688) and its CURRENT write (:700 to 705) is displaced silently, in the opposite direction from the protection the incumbent check exists to give. The staging nonce mixes a static counter that is not atomic: run_close.c:470 `static unsigned counter = 0;`, incremented at :473 as part of the nonce mix, with the counter's own address as the other entropy. Two threads in one process calling publish concurrently race on that counter (a C11 data race by construction) and can draw the same nonce value, hence the same staging directory name for the same generation id, and stage into each other's directory. Two processes are separated by the pid term at :475; two threads are not separated by anything. The promotion path does this correctly: pchie_promotion_commit_tx acquires the incumbent claim before its parent check and holds it across verification, publication, and registry advance (promotion.c:418 to 502), and its comment at :418 to 422 names exactly the interleaving the claim prevents. The exposure is confined to direct callers of the run_close entry points, which are public and carry no stated contract.
- **Proposed correction:** State a single-writer contract for the publication root in run_close.h, or take the same anchor claim used by promotion around publish and adopt. Separately, make the staging counter atomic or derive the nonce without shared mutable state. No change to the promotion path is proposed; it is the model.
- **Acceptance test:** A two-process fixture publishing the same generation id concurrently requires exactly one success and one clean refusal before staging begins; a two-thread in-process fixture publishing different generations requires CURRENT to name the generation of the caller that completed last by program order, or a clean refusal for one of them; the existing run_close and promotion suites still pass.

### D-006: Lock release unlinks by path without verifying the file released is the file acquired

- **Classification:** Low
- **Status:** Suspected
- **Locations:** src/anchor/anchor_fs.c:145 to 197 (acquire; the holder stamp with pid, host, and nonce at :180 to 196), :199 to 209 (release: close, then unconditional unlink of lk->path); the same pattern at src/neml/neml_io.c:345 to 360 (pchie_neml_writer_release: close, then remove(w->path)); careful counterpart: src/anchor/anchor_recovery.c:422 to 510 (reclaim_lock)
- **Affected behavior:** The anchor writer claim that promotion's transaction boundary rests on (promotion.c:427), and the NEML writer claim.
- **Evidence:** Acquire stamps the claim file with a random nonce (anchor_fs.c:185 to 196), but release never reads the file back and never compares nonce, pid, or inode. Release closes the descriptor and unlinks whatever file currently sits at the path. The composition that breaks it: a holder judged stale has its lock quarantined by recovery (anchor_recovery.c:488 to 501, itself carefully inode-checked), a new holder acquires the same path, and then the first holder, if it was in fact alive (the unstamped, operator-accepted case at :478 to 482, or the Windows path at :455 to 466 where no inode identity exists), releases and unlinks the new holder's live claim. A third writer can then acquire, and two promotions believe they hold the transaction boundary at once. On POSIX with stamped locks the window is narrow: recovery only classifies a stamped lock stale when its pid is dead (:477), and a dead holder never releases. That is why this is Low and Suspected: the defect is real in the release primitive, but reaching it needs the unstamped or Windows residual that Crew E's durability findings already record in their own terms. The NEML release has the same shape with no recovery consumer at all: if a neml lock file is removed by an operator and reacquired by a second writer, the first writer's release removes the second writer's claim file.
- **Proposed correction:** At release, stat the path and compare device and inode against fstat of the held descriptor (POSIX), unlinking only on a match; on Windows, compare the stamped nonce read back through the held handle. Apply the same check in pchie_neml_writer_release.
- **Acceptance test:** A fixture that acquires a claim, quarantines it by hand, acquires a second claim at the same path, then releases the first handle and requires the second claim file to still exist and a third acquire to still be refused.

### D-007: The build links OpenMP into every binary and no OpenMP exists in the tree

- **Classification:** Low
- **Status:** Confirmed
- **Locations:** Makefile:8 (OPENMP ?= 1), Makefile:18 to 20 (CFLAGS += -fopenmp when OPENMP is 1)
- **Affected behavior:** Build identity and reader comprehension; no functional or determinism effect was found. (Also recorded by Crew C as C-008.)
- **Evidence:** A tree-wide search of src, include, tests, tools, fuzz, and accel at 3b55247 finds zero `#pragma omp`, zero calls to any omp_ runtime function, and zero uses of the _OPENMP macro. The only OpenMP token in the build is the Makefile flag itself. Every object and every linked binary nevertheless carries -fopenmp (visible in the compile lines of Crew D's scratch builds), which links the GNU OpenMP runtime and records -fopenmp in the build-flags string that the P1 run manifest treats as part of the build's identity (Makefile:69). A reader auditing parallelism from the build configuration would conclude OpenMP is a live mechanism; the actual thread-count control is the PCHIE_THREADS environment variable and argv parameters feeding the C11 thread pool and the join dispatcher. Because there are no pragmas, the flag cannot schedule anything, so no recorded result is affected; the harm is a misleading build identity and a runtime dependency nothing uses.
- **Proposed correction:** Default OPENMP to 0, or remove the flag, keeping the OPENMP variable available for any future experiment that actually introduces a pragma.
- **Acceptance test:** A full build with the flag off produces identical thread-gate hash files to the current build (the 14-entry files at 1, 4, and 8 threads), and nm on the resulting binaries shows no GOMP symbols.

### D-008: ThreadSanitizer verdict: the Phase 1 "unavailable" record is inaccurate; the as-built line is BLOCKED for two concrete reasons, and partial TSan evidence was obtained

- **Classification:** Informational
- **Status:** Confirmed
- **Locations:** PCHIE-SOURCE-AUDIT-REPORT.md (the Phase 1 record; corrected in this landing at the coordinator's hand, per this finding's proposed correction); src/runtime/thread_pool.c:197 and src/core/join.c:160 (the C11 thrd_create calls on the POSIX path)
- **Affected behavior:** The audit's own evidence base for every concurrency claim in this workstream.
- **Evidence (each step executed on this bench, 2026-12-24; logs under ~/workspace/pch-audit/work/build-D/):** REFUTED, "tool unavailable": GCC 13.3.0 is installed with libtsan present; a trivial -fsanitize=thread binary compiles and links. First concrete failure: that binary dies at startup with "FATAL: ThreadSanitizer: unexpected memory mapping" under this VM's address-space randomization; run under setarch -R (ASLR disabled) it runs clean, and on a textbook two-thread race probe it prints a correct data race report. The runtime works; it needs ASLR off. Clang is not an alternative: Clang 23.1.8 fails to link any TSan binary (no libclang_rt.tsan.a on this bench). Second concrete failure: the as-built test_threadpool and test_join_order, built with -fsanitize=thread by the project's own Makefile on the scratch copy, both die with ThreadSanitizer DEADLYSIGNAL (SEGV on address 0x18, exit code 66) before printing anything; a gdb backtrace places the fault inside libtsan's __tsan_func_entry called from glibc's start_thread, reached from worker_main at thread_pool.c:125: the POSIX threading path in both components is C11 thrd_create, and GCC's TSan interceptor for it crashes against this glibc (2.39) on this bench. A minimal C11 thrd_create program reproduces the same SEGV; a minimal pthread_create program does not. Workaround used, with its limit stated: on the scratch copy only, thread_pool.c and join.c were also built with a build-only shim header mapping the C11 threads surface they use onto pthreads (glibc's own thrd_create is itself a thin pthread wrapper; the atomics, ranges, and synchronization logic under audit are byte-identical). Under setarch -R, test_threadpool PASSED all its checks and test_join_order PASSED 9 of 9, with zero ThreadSanitizer warnings in either log. That is real evidence about the synchronization logic and no evidence at all about the C11 threads API surface itself. The same shim build produced the D-002 confirmation (12 warnings on the concurrent-caller probe) and the D-001 and D-003 non-results (no warnings; both findings explain why that does not clear them).
- **Verdict:** The TSan line for the as-built concurrent components is BLOCKED, reason: GCC libtsan SEGV inside __tsan_func_entry on C11 thrd_create under glibc 2.39, plus a startup requirement for ASLR to be disabled; Clang TSan runtime absent. It is not "unavailable": the tool is present and produced the partial evidence above. No TSan result in this workstream was simulated.
- **Proposed correction:** Correct the Phase 1 inventory line to the BLOCKED wording above (DONE in this landing), and keep the shim build recipe in the audit work directory so a future bench (or a glibc or libtsan update) can rerun it in minutes.
- **Acceptance test:** On a bench where a minimal C11 thrd_create TSan program runs clean, build test_threadpool and test_join_order as-built with -fsanitize=thread and run them; both pass with zero warnings closes this item.

### D-009: pet_session keeps its persistence registry in unsynchronized process-global state

- **Classification:** Low
- **Status:** Suspected
- **Locations:** src/harness/pet_session.c:92 (static unsigned g_tmp_seq), :93 to 96 (tmp_name), :260 (static persist_slot *g_slots), :262 to 277 (slot_for), and slot_release in the same region; include/pchie_c/pet_session.h (no thread contract stated)
- **Affected behavior:** Two pet sessions persisted from two threads of one process at once.
- **Evidence:** g_slots is a plain linked list mutated by slot_for (prepend at :272) and slot_release (unlink and free) with no atomics or locks, and g_tmp_seq is a plain counter incremented at :95 to make temporary file names unique within the process. The per-identity writer lock (:297 to 345, flock on POSIX, an exclusive CreateFile on Windows) is genuinely well built, but it guards the on-disk self folder between processes and sessions; it does not guard the in-process registry or the counter, and two sessions with different identities share both. Concurrent slot_for calls can lose a prepend or walk a list being freed; concurrent tmp_name calls can draw the same sequence number (the name also carries the pid, which is the same for both threads), colliding on a temporary path. No in-tree caller was found driving two sessions concurrently, and the header states no contract either way, so this is Suspected.
- **Proposed correction:** State the coordinator-thread contract for pet sessions in the header, matching the rest of the harness; if concurrent sessions are ever wanted, the registry and counter are the two items that would need atomics, not the file protocol.
- **Acceptance test:** A two-thread fixture persisting two distinct sessions concurrently, run under the TSan shim build, reports races on g_slots and g_tmp_seq before the contract or fix, and is either clean after or documented as out of contract.

### D-010: The thread-gate proves less than its name suggests: one run per thread count, stdout only, and the two concurrency unit tests are not in it

- **Classification:** Low
- **Status:** Confirmed
- **Locations:** Makefile:227 to 246 (the thread-gate target; GATE_THREADS at :227, the recipe at :228 to 246)
- **Affected behavior:** How much weight the gate's identical-hash result can bear as determinism evidence.
- **Evidence:** The gate runs each of its 14 programs exactly once at each of 1, 4, and 8 threads and compares the three resulting hash files. It never repeats a run at the same thread count. A defect that varies run to run only under some schedules, but happened to agree on the three sampled runs, passes. Cross-count equality is the right primary check for this architecture (static ranges make the count itself the main risk), but it is one sample per count, not a stability bound. The hashes cover program output text only: g4 generate contributes only its extracted run-hash substring (Makefile:232), the hemispheres probe has its tok/s lines filtered out before hashing (:244), and files a program writes are not hashed by the gate at all (separate golden tests cover some of those, outside the gate). test_threadpool and test_join_order, the two suites that exercise the concurrent components directly, are core-test members, not thread-gate members; the gate reaches the pool only indirectly, through the model-backed programs. Crew D's own rerun: NOT RUN to completion (first attempt terminated by a service restart during the recipe; second reached a 280 second timeout with the 1-thread hash file complete at 14 of 14 entries and the 4-thread file at 7 of 14, those 7 identical to the 1-thread values). The full 42-hash identical result from the format verification is CITED, not reproduced by this crew.
- **Proposed correction:** Add a same-count repetition dimension for the cheapest gate members (for example rollouts and harness_eval run three times at 8 threads), and name the gate's scope in its echo line: output-hash equality across thread counts, one run each.
- **Acceptance test:** A seeded order-scrambling mutation in a test copy of one gate member is caught by the repetition runs, or the scope line is updated so the claim matches the mechanism.

## Fixes round outcome index (Phases 3 and 4, landed 2026-12-24/25)

Appended by the fixes-round coordinator. The finding texts above are the audit
record and are unchanged; this index records what the fixes round did about
each one. Status key: FIXED (code change landed, regression evidence named),
FIXED (doc) (the defect was documentation and the fix is text), PARTIAL (part
fixed, remainder dispositioned in the note), DISPOSITIONED (no code change;
written rationale in audit/PCHIE-FIXES-ROUND-REPORT.md), RESERVED (JD's
Phase 6 call), CLOSED (already resolved before this round). Fix commits are
on this branch (pchie-audit); crew branch tips and merge commits are listed
in the fixes-round report. The full battery results are in the report.

Thanks recorded: JD's thanks of 2026-12-24 (a cookie for the audit crew, a
pie for the coordinator) were read at muster to every fixes-round crew and
are recorded at ~/workspace/pch-audit/THANKS-2026-12-24.md in the bench
record.

| ID | Status | Fix commit(s) / note |
| --- | --- | --- |
| JD-F1 | FIXED | Via F-001 (per-module MIN_CAP constants, 20 sites; see F-001 note on the count) |
| JD-F2 | FIXED | ncm_bind decomposed, ea91eed (structure only, behavior unchanged) |
| JD-F3 | FIXED | Via B-002, bc4a134 |
| JD-F4 | FIXED | Via B-006 (330 literal sites to header constants; grep returns zero) |
| JD-F5 | FIXED | PCHIE_NCM_TNAME_CAP, ea91eed |
| JD-F6 | FIXED | PCHIE_NCM_MAX_ID_BUF, ea91eed (JD's suggested name MAX_ID_BUF, module-prefixed) |
| JD-F7 | FIXED | strlen(nm) + sizeof("ncm:"), ea91eed |
| JD-F8 | FIXED | Subsumed by the F-002 census sweep |
| JD-F9 | CLOSED | Resolved by the baseline JD Style format commit 3b55247 before this round |
| A-001 | FIXED | d28e410; fixture test_fix_kv_a001 (ASan heap overflow before, refused after) |
| A-002 | FIXED | fecbf20; fixture test_fix_kv_a002; sentinel PCHIE_KV_PAGE_CHECKSUM_INVALID |
| A-003 | FIXED | 3fda17d; fixture test_fix_kv_a003 |
| A-004 | FIXED | 5ab19a4; fixture test_fix_kv_a004 (wrap-realloc fault injection) |
| A-005 | FIXED | 5ab19a4; fixture test_fix_kv_a005 (reference leak reproduced before) |
| A-006 | FIXED | 213f1bc; fixture test_fix_kv_a006 |
| A-007 | FIXED | e363076; fixture test_fix_core_a007 (UBSan float-cast crash before) |
| A-008 | FIXED | 47c60ec; fixture test_fix_core_a008 |
| A-009 | FIXED | 3cea08a; fixture test_fix_core_a009 (LeakSanitizer report before) |
| A-010 | FIXED | efc038a; fixture test_fix_core_a010 |
| A-011 | FIXED | cf16037; fixture test_fix_kv_a011 (before-reproduction not run by design, tens-of-GB attempt) |
| A-012a | FIXED | Subsumed by the F-002 census sweep (32 sites) |
| A-012b | REVIEWED (maturity round) | All 40 sites individually reviewed (per-site decisions at the A-012b maturity review addendum above): 28 converted to declaration-initialization in 10 per-file commits on maturity/a012b; 12 left with reasons (6 init calls with lazy-static side effects beyond the struct, 1 clear/reset applied to live objects, 5 delegating a nested field to another module's invariant-establishing init; the 5 are JD's open judgment call). No behavior change: batteries equal to base |
| B-001 | FIXED | Per-file sink-guard commits 8dc83aa, e9d3469, d30d546, 2fa6d58, 8c14aba, 297b20a, ebfb8f1, 4be804e, d9f1ef8, a7427db plus ncm bc4a134; fixture test_fix_err_null, 22/22 (all crashed under ASan before). See N-001 for a sanitizer note on this fixture |
| B-002 | FIXED | bc4a134 |
| B-003 | FIXED | kv part 7a93323; stream part in 8dc83aa; anchor part 826f215 |
| B-004 | FIXED (doc) | 3cdf43b |
| B-005 | FIXED (doc) | d2cb0bb (err contract paragraph in common.h) |
| B-006 | FIXED | ncm ea91eed plus per-directory commits b7d1bef, ac4b8b4, 5f5b38b, 37f4374, 75537e4, 2c0bbae, 9da1573, 4831f4c; 330 sites, 257 constants, message text byte-identical |
| B-007 | DISPOSITIONED | Enumerated error codes are an API design commission, not a defect fix; deferred |
| B-008 | FIXED | Seed verifications closed by the JD-F5/F6/F7 fixes |
| B-009 | FIXED | Settled by the D-001 header correction |
| B-010 | DISPOSITIONED | No code change. New sub-finding: pchie_ratchet_file_generation is declared in anchor.h but defined nowhere and called nowhere; recommendation in the report (retire the declaration or restore an implementation); JD's call |
| B-011 | FIXED | Subsumed by the F-002 census sweep |
| B-012 | FIXED (doc) | b0596f0; the API-restructure half dispositioned (fields stay public, mj_value is caller-allocated) |
| B-013 | CLOSED | Positive observation; no action required |
| C-001 | DISPOSITIONED | Not fixable in this tree: the parity arithmetic lives in project-carl/Mjolnir. Preserved unsoftened as a historical finding |
| C-002 | CLOSED | Scope fact supporting C-001; no action |
| C-003 | FIXED | 7452652; deterministic double-precision exp in the probe; fixture test_fix_core_c003; canonical bytes unchanged, test_pet_emotion_probe output identical. The float det-exp variant was measured and rejected (moved absolute_probability up to 1.19e-08, over the 1e-9 tolerance) |
| C-004 | FIXED | 2f7702b; fixture test_fix_lifecycle_c004 |
| C-005 | FIXED | 020b5b9; fixture test_fix_core_c005; MinGW cross-compile PASS; Windows runtime BLOCKED |
| C-006 | FIXED (doc) | c609edf (with C-012, neml.h) |
| C-007 | CLOSED | Informational (UDecimal16/12 absent from this tree; separate track) |
| C-008 | FIXED | Via D-007, 54156c7 (OpenMP no longer linked by default) |
| C-009 | CLOSED | Informational; no action |
| C-010 | DISPOSITIONED | Test-scope design change deferred to Phase 6 |
| C-011 | CLOSED | Informational; no action |
| C-012 | FIXED (doc) | c609edf (little-endian assumption stated) |
| C-013 | CLOSED | Informational; no action |
| C-014 | CLOSED | Informational; no action |
| D-001 | FIXED (doc) | c2f79e5 (kv_pool.h thread contract corrected) |
| D-002 | FIXED (doc) | 4ffd8d8 (single-caller contract in thread_pool.h; no synchronization added; caller check found no in-tree violation) |
| D-003 | FIXED | 3860f42 (separate atomic claimed array); fixture test_fix_join_deposit. Dynamic pre-fix reproduction honestly not observed on this bench (0 torn rounds in 2,200 rounds); the fix rests on the code-ordering evidence |
| D-004 | FIXED | e058e5a; fixture test_fix_join_dispatcher |
| D-005 | FIXED | ebd1101 (contract text plus atomic staging nonce; the cross-process half is covered by the stated contract) |
| D-006 | FIXED | anchor part 566b6c8, fixture test_fix_anchor_d006; neml part 2c9482a, fixture test_fix_lifecycle_d006; Windows branches BLOCKED |
| D-007 | FIXED | 54156c7 (OPENMP default 0; no GOMP symbols in built binaries). The crew's own gate comparison was PARTIAL on the contended bench; the coordinator's battery settled it: the full thread-gate run on the final tree produced 42 of 42 output hashes bit-identical to the captured 3b55247 baseline (see the report) |
| D-008 | CLOSED | Informational (ThreadSanitizer availability correction); no action |
| D-009 | FIXED (doc) | 0862390 (pet_session.h coordinator-thread contract) |
| D-010 | DISPOSITIONED | Deferred with C-010 (gate scope is a Phase 6 design question) |
| E-001 | FIXED | 2077832; fixture test_fix_anchor_e001; Windows runtime BLOCKED (MinGW cross-compile PASS) |
| E-002 | FIXED | d7e0b9e plus the receipt tool durable_write; verification BLOCKED on this bench. Orphan-accounting sub-item DISPOSITIONED (no in-tree Windows enumeration pattern exists to build from) |
| E-003 | FIXED | anchor part 7357707, fixture test_fix_anchor_e003 (fsync-failure shim); lifecycle part f822277 (fault injection for that part NOT RUN, no honest in-tree harness) |
| E-004 | FIXED | 7546813 plus completion b0b4eea (writer close returns bool; session close propagates); fixture test_fix_anchor_e004, 7/7 including the previously NOT RUN close-failure variant |
| E-005 | FIXED | fbf76e1 (journal caps as named constants); fixture test_fix_lifecycle_e005 |
| E-006 | FIXED | anchor part 20ad74b, fixture test_fix_anchor_e006; pet part 8d945a2, fixture test_fix_lifecycle_e006 (that fixture's preservation-failure injection case NOT RUN, no deterministic in-process block) |
| E-007 | DISPOSITIONED | Anchor certification withheld by design; no correction proposed or taken |
| E-008 | FIXED | 2fe114c; fixture test_fix_anchor_e008 (rollback now named, never a silent PASS) |
| E-009 | FIXED (maturity round) | The promotion half was fixed in the fixes round (995202f). The publish/adopt half is FIXED in the maturity round under JD's 2026-12-25 API authorization: new entry points pchie_bundle_publish_generation2 and pchie_bundle_adopt_generation2 take a current trust policy and enforce present-day authorization through pchie_verify_bundle2; the v1 entry points keep their historical-only basis with unchanged behavior. Report format change: pchie_publish_report gains a fourth field, pchie_vcheck current_authorization, appended at the end; in-process report only, readers are field-by-field, no raw serialization depends on the struct. Commits 3ea34fa (implementation), 053c961 (fixture tests/test_fix_lifecycle_e009.c, 13 checks). Detail: audit/maturity-notes/E-009.md |
| E-010 | FIXED (doc) | 280848f (checked bindings named; generation id documented as label only) |
| E-011 | FIXED | 91b240d; fixture test_fix_anchor_e011 |
| E-012 | FIXED | f75365f; verification BLOCKED (Windows) |
| E-013 | FIXED | 5f6c07d; verification BLOCKED (Windows). No ACL code invented; the header now states the Windows permission position honestly |
| E-014 | FIXED | 793e1c2 (load refusal only, per the register); fixture test_fix_anchor_e014 |
| E-015 | DISPOSITIONED | No correction proposed in the register; no action this round |
| E-016 | DISPOSITIONED | Fail-closed as recorded; no correction proposed; no action |
| E-017 | DISPOSITIONED | Simulated attestation is labeled and fenced as simulated; no action |
| E-018 | FIXED | Subsumed by the F-002 census sweep |
| E-019 | DISPOSITIONED | Informational. The Stage 5 VSR battery stays CITED for this tree, never PASS |
| F-001 | FIXED | 20 sites in 18 per-file commits (d037db4..e2635cb, placement fix 421a9c2). Note: the register headline says 21 sites but its own enumeration lists 20, and re-derivation on the current tree finds 20; every enumerated site is converted |
| F-002 | FIXED | 206 census instances converted in 72 per-file commits; re-check: 8 memset(&name...) sites remain, none of them census instances, each explained in the report |
| F-003 | FIXED (maturity round) | Decomposition landed in the fixes round (ea91eed, with JD-F2). The distinct-error-strings half landed in the maturity round (ed517af): the shared "add_method" text, which served three failure points in pchie_ncm_bind, is split. The method-name allocation now reports "method name out of memory" (PCHIE_NCM_ERR_METHOD_NAME_OOM) and the binder-record allocation "concept record out of memory" (PCHIE_NCM_ERR_CONCEPT_RECORD_OOM); "add_method" remains only on the pchie_htn_add_method failure it literally names. Every other bind string already served exactly one failure point and is unchanged. No test asserted the shared text, so no test changed. Evidence: clean -Werror build, fix-test green, ncm goldens byte-identical, and an allocation fault-injection sweep producing each binding-stage string from distinct ordinals. Detail: audit/maturity-notes/F-003.md |
| F-004 | FIXED | In the ncm cluster, ea91eed (PCHIE_NCM_TNAME_CAP, PCHIE_NCM_MAX_ID_BUF) |
| F-005 | FIXED | In the ncm cluster, ea91eed (sizeof("ncm:")) |
| F-006 | CLOSED | Informational at the baseline; no action |
| F-007 | DISPOSITIONED | As-files-are-touched rule; no mass rewrite (504 pattern hits stand) |
| F-008 | FIXED | visnav.c 418103c (19 constants); pet_seat.c 502b32f (one policy literal; the rest of the file is journal-format data, dispositioned in the commit) |
| F-009 | DISPOSITIONED | As-files-are-touched rule; no mass rewrite |
| F-010 | FIXED | 997b44e (both provenance comments softened per the register's proposal) |
| F-011 | CLOSED | Verified at the baseline; re-verified in this round's battery (346/346 files at a formatter fixed point) |
| F-012 | CLOSED | Informational; no action |
| G-001 | DISPOSITIONED | Deferred as a class with G-002..G-016: structures confirmed, magnitudes never measured; honest measurement is impossible on the bench shared with Stage 5A; the measure-first protocol recorded in Phase 2 governs any future fix |
| G-002 | DISPOSITIONED | Same class disposition as G-001 |
| G-003 | DISPOSITIONED | Same class disposition as G-001 |
| G-004 | DISPOSITIONED | Same class disposition as G-001 |
| G-005 | DISPOSITIONED | Same class disposition as G-001 |
| G-006 | DISPOSITIONED | Same class disposition as G-001 |
| G-007 | DISPOSITIONED | Same class disposition as G-001 |
| G-008 | DISPOSITIONED | Same class disposition as G-001 |
| G-009 | DISPOSITIONED | Same class disposition as G-001 |
| G-010 | DISPOSITIONED | Same class disposition as G-001 |
| G-011 | DISPOSITIONED | Same class disposition as G-001 |
| G-012 | DISPOSITIONED | Same class disposition as G-001 |
| G-013 | DISPOSITIONED | Same class disposition as G-001 |
| G-014 | DISPOSITIONED | Same class disposition as G-001 |
| G-015 | DISPOSITIONED | Same class disposition as G-001 |
| G-016 | DISPOSITIONED | Same class disposition as G-001 |
| G-017 | CLOSED | Informational; no action |
| G-018 | CLOSED | Informational; no action (its reading governed the F-008 scope) |
| N-001 | FIXED (maturity round) | Surfaced by this round's Phase 5 sanitizer pass: src/runtime/nemo_model.c:140 calls memset(m->residual, 0, ...) where a zero-initialized model gives a NULL pointer and zero size; UBSan reports a null argument to a never-null parameter. The file is byte-identical to the baseline (the round did not touch it); the behavior is functionally benign here (the forward proceeds and returns false through begin_token validation). FIXED in the maturity round (JD authorization 2026-12-25): guard fix af3e69c on pchie-maturity; pchie_nemo_forward now checks m->loaded and returns false with "model not loaded" before either memset, and the sibling scan found no other instance of the pattern. Fixture tests/test_fix_n001_nemo.c: before the fix it aborts under ASan+UBSan -fno-sanitize-recover=all with the nemo_model.c:140 null-argument runtime error; after the fix it passes, and test_fix_err_null now completes ALL PASS under the same flags. Independently confirmed by Gizmo (GZ-005, his Christmas audit of main at 6cabb2c): he compiled the affected source with UBSan, exercised the uninitialized-model case, and reproduced the identical runtime error. Evidence: battery-asan run of test_fix_err_null under -fno-sanitize-recover=all aborts at this line after 17 of 22 cases; under default UBSan recovery all 22 cases pass (wave 1 evidence) |

Counts: 107 register findings, 108 outcome rows (A-012 splits into A-012a and
A-012b). FIXED 65 (including doc-only fixes, subsumptions, and the JD seeds;
E-009 and F-003 completed in the maturity round), PARTIAL 0, DISPOSITIONED 29
(including A-012b, reviewed per-site in the maturity round), RESERVED 0,
CLOSED 14. One new finding (N-001) recorded, fixed in the maturity round.
The maturity round additionally closed five findings from Gizmo's
independent Christmas audit (GZ-001, GZ-002, GZ-003, GZ-004, LOW-EXTRACT)
and one pre-existing test defect (M-001); those six are recorded in the
maturity addenda below and are not part of the 108-row count.

## Maturity round addendum (2026-12-25; JD authorization: "address all of Gizmo's concerns and get those merged")

### G-001..G-016: deferral RE-AFFIRMED

Gizmo's disposition (his fixes-round review) maintains the deferral of the
G performance class until isolated performance measurement is possible, and
JD's maturity-round authorization adopts it. The deferral and its reason are
re-affirmed here unchanged: the structures are confirmed, the magnitudes were
never measured, and timings taken on the bench shared with the running
Stage 5A campaign are not evidence. No measurement was attempted in this
round. Crew G's measure-first protocol from Phase 2 governs any future fix.

### Independent evidence: Gizmo's Christmas audit of main at 6cabb2c

The following is Gizmo's evidence from his own independent run (his checkout,
GCC 14.2.0, Linux x86-64, no source modifications; filed at
PCHIE-Independent-Christmas-Audit-from-Gizmo-2026-12-25), recorded here as
his evidence, not the crews'.

- Regression agreement: his battery agrees with the fixes-round numbers:
  fixes-round regression fixtures 29/29, anchor verifier 37/37, C1
  integration 62/62, C1 refinements 89/89, receipt verification 76/76, run
  manifest 42/42, TESLA stream 71/71, anchor unit 89/89; transactional
  anchor recovery, KV ownership, KV fault injection, chain restoration, and
  the ternary numerical golden comparison all PASS; all 58 core test
  executables returned successfully (the NQ2 streaming test explicitly
  skipped its model-dependent check).
- Concurrent anchor verification, uncontended machine: concurrent signing
  produced 32 signatures on 32 distinct leaves with 0 errors; concurrent
  emission produced 25 records with 25 unique run IDs, chain linkage intact,
  exactly one duplicate-ID contender accepted. Both cases passed clean.
  This supports the load-sensitive reading of the bench's test_anchor_verifier
  concurrent-emit flake (see the maturity-round flake record): the same case
  that intermittently fails 36/1 under bench contention passes on an
  uncontended machine.
- Determinism spot check: two workloads (harness evaluation, research
  evaluation) run at 1, 4, and 8 threads with process exit status checked
  independently of the Makefile hashing pipeline; all six executions
  succeeded and both hash sets were bit-identical across thread counts.
  Scope, exactly as Gizmo states it: he did NOT independently repeat the
  complete 42-output historical baseline comparison.
- Full VSR ratification: NOT granted by Gizmo. His scope, unsoftened: the
  public repository does not contain the newer VSR campaign mechanisms, so
  he cannot ratify unpublished mechanisms from this checkout; Windows
  runtime verification, physical storage durability, and complete
  cross-platform training parity were outside his review.
## Maturity round entry (2026-12-25): M-001, the test_anchor_verifier concurrent-emit flake

Appended by the maturity-round crew on branch maturity/flake, base 6cabb2c
(the ratified fixes round on main). This entry closes the open item recorded
as unfavorable item 2 in audit/PCHIE-FIXES-ROUND-REPORT.md: the case
"concurrent emit: 8 processes x 3 emits all land once, and of two racing
emits of one run id exactly one is accepted" in tests/test_anchor_verifier.c
failed 36 passed / 1 failed in two runs under heavy bench contention and
passed 37/0 in an unloaded battery run; Crew STYLE proved the identical 36/1
at the pre-fixes-round base c22d8d8. Gizmo's disposition, authorized by JD:
record as a pre-existing defect and investigate separately. This entry is
that investigation.

### Verdict

PRE-EXISTING TEST DEFECT, root cause proven, fixed in the test only. No
product code is implicated: in every characterization run below, every emit
the product accepted landed exactly once, the anchor chain stayed linked,
and the latest signed head covered every record (the case's second check
passed in every run, including every failing run). The product's duplicate
refusal also behaved exactly as designed in every instrumented run.

### The mechanism (proven)

The case's 8 workers are pthreads in the test process, each spawning real
pchie_anchor processes via system(). The product lock is fail-fast by
design: pchie_anchor_lock_acquire is O_CREAT|O_EXCL and returns
PCHIE_ANCHOR_BUSY at once (src/anchor/anchor_fs.c), and the test file's own
header records the ruling: "Concurrent sections retry on PCHIE_ANCHOR_BUSY
(library refuses instead of waiting; same ruling as NEML)." Retrying on
busy is therefore the documented contract, not a workaround. The holder
keeps anchors.lock across the whole emit, including pchie_anchor_make_sth,
whose pchie_anchor_sign_persist rebuilds the full HBS tree (1024 leaves)
on every signature (src/anchor/anchor.c). Both the lock hold time and the
cost of one spawn-and-fail retry therefore scale with machine load.

run_emit_exe denominated its retry budget in attempts: 2000 tries,
usleep(10000) between tries, then return 3, and the emit is silently lost
to the count. A try count is a load-sensitive unit. An instrumented harness
(the emit logic copied verbatim, plus in-memory recording of tries, final
outcome kind, and last capture text per emit) shows successful emits
routinely needing hundreds of tries on this bench: observed successful try
counts include 1649, 1646, 1601, 1479, 1429, 1409 and 1398, with a median
near 400. The 2000-try ceiling sits barely above the healthy range, so
under heavier contention a worker starves past it while every emit it
waits for is healthy.

Direct convictions, two independent runs:
- Ambient bench, harness iteration 3: thread 4's second emit (run-c-4-1)
  ended kind=EXHAUSTED, tries=2000, rc=3, and that run id is the one
  record missing from the log (launched_ok=23, dup_ok=1, records=24,
  run_ids=24, linked=1, latest_tree=24, root matches; check 1 FAIL,
  check 2 PASS).
- Controlled load (4 CPU spinners added on the 4-core bench), harness
  iteration 0: TWO workers exhausted (thread 2 slot 0, run-c-2-0; thread 5
  slot 1, run-c-5-1), launched_ok=22, dup_ok=1, records=23, check 1 FAIL,
  check 2 PASS.
The failing assertion in the full test is therefore the first
concurrent-emit check, quoted above.

### Characterization numbers

Full test binary (build/test_anchor_verifier, MJ_HEMI=none tree):
- Fixes round record: 36/1 twice under heavy contention, 37/0 once
  unloaded; Crew STYLE 36/1 at pre-round base c22d8d8.
- This crew, pre-fix, ambient bench: 1 run, 37 passed / 0 failed, 6m19s.

Instrumented harness (verbatim emit logic; the scenario alone, 25 counted
emits per iteration: 24 distinct ids plus the run-c-same duplicate race):
- Ambient bench, 4 iterations: check 1 FAILED in 1 of 4 (the EXHAUSTED
  run above); check 2 passed in 4 of 4. The duplicate race resolved
  exactly as designed in 4 of 4 (one SUCCESS; one refusal whose capture
  text was "ERROR: run_id already anchored: run-c-same", system rc 768,
  i.e. child exit 3).
- Controlled load (4 spinners), BEFORE the fix, 3 iterations: check 1
  FAILED in 1 of 3 (the two-EXHAUSTED run above); check 2 passed in 3
  of 3.
- Pre-restart ambient run (heavier bench, load average near 6; harness
  without instrumentation; the bench VM restarted mid-investigation and
  wiped /tmp, so these two iterations rest on the crew's run notes):
  2 iterations, check 1 FAILED in 2 of 2. Iteration 0: launched_ok=23,
  dup_ok=1, records=24 (one distinct emit lost, consistent with the
  exhaustion mechanism proven later; the specific worker was not
  instrumented in that run). Iteration 1: launched_ok=24, dup_ok=0,
  records=24 (the duplicate emit never landed; both duplicate workers
  lost, consistent with exhaustion under that heavier load; the shared
  capture path below is a second candidate for this one iteration and is
  NOT convicted for it).

### Hypotheses tested

- H1, shared output capture path (test defect, real but not convicted):
  run_emit_exe built its capture path as "<T>/ce-<getpid()>-<run_id>.out".
  All 8 workers share one pid, so the two run-c-same workers shared ONE
  capture file: concurrent shell truncation, cross-reads and unlink under
  the sibling could in principle corrupt busy detection for the duplicate
  pair. In the instrumented iterations the duplicate pair's busy detection
  worked correctly every time (losing workers read "anchor busy" and kept
  retrying, in one case for 491 tries, before the designed duplicate
  refusal), so H1 is not convicted by any observed failure. It remains a
  proven-by-reading hazard in the same function, and the fix removes it
  while that function is open (per-worker capture path). Distinct-id
  workers always had unique paths, so H1 never could explain a lost
  distinct emit.
- H2, retry-budget starvation: CONVICTED, see above.
- H3, non-busy transient failure returned immediately: not observed. In
  all instrumented runs the only NONBUSY outcomes were the designed
  duplicate refusals; no emit landed without being counted, and none
  failed after landing (records always equalled launched_ok + dup_ok).
- H4, product duplicate-check race: killed. No run ever produced dup_ok=2
  or 26 records; the scan is re-done on a log re-read under anchors.lock
  (src/anchor/anchor_cli.c), and observed behavior matches that reading in
  every iteration.
- H5, lock primitive failure: killed by the same evidence as H4; no
  double-hold was ever observed.
- H6, system() concurrency in a multithreaded caller: not observed; every
  system() result in the instrumented runs matched the child process's
  real outcome as verified against the landed log.
- H7, shared product temp paths: killed by reading. Product durable
  writes use pid plus 96-bit random suffixes (unique_suffix,
  src/anchor/anchor_fs.c); STH files are per tree size and written under
  the lock.
- H8, STH timestamp effects on the second check: killed by reading; the
  check compares tree size and root only.

### The fix (test only, assertions unchanged)

tests/test_anchor_verifier.c, run_emit_exe only:
1. The busy retry budget is now a wall-clock deadline
   (EMIT_BUSY_BUDGET_SECONDS, 600 s per emit, CLOCK_MONOTONIC) instead of
   a 2000-try count, with the reasoning recorded in a comment at the site.
   The retry-on-busy loop itself, the 10 ms poll interval, and every
   assertion in the case are unchanged; a wedged lock still fails the
   emit, in bounded time. This is not retries-until-pass and adds no
   sleep: it denominates an existing, contract-required budget in a
   load-insensitive unit.
2. The capture path gains the worker index (ce-<pid>-<t>-<run_id>.out),
   so no two workers ever share a capture file (H1).

No product file is touched. The concurrent-signing section's separate
retry loop (sign_worker, 4000 tries at 20 ms) is the same pattern but was
not implicated by any observed failure and is left alone under scope
discipline; it is recorded here so a future crew knows it was considered.

### After-fix evidence

- Instrumented harness with the fixed logic, same controlled load
  (4 spinners), 6 iterations: check 1 and check 2 PASSED in 6 of 6;
  150 of 150 counted emits succeeded; zero EXHAUSTED outcomes. Three
  emits in those iterations needed more than the old 2000-try ceiling
  (2041, 2154 and 2165 tries) and succeeded under the deadline, so those
  iterations would each have lost an emit under the old budget.
- Full test binary after the fix: 37 passed / 0 failed in an ambient run
  (7m01s; bench load average 5.6 to 9.8 during the run) and 37 passed /
  0 failed under the 4-spinner load (load average 11.9 at start).
- Whole tree after the fix: MJ_HEMI=none make -j2 exits 0, -Werror clean;
  the touched test file is at the JD Style formatter fixed point
  (cf.sh, clang-format 18.1.3).

### Bench note

The bench VM restarted once during this investigation (uptime reset
between runs, /tmp wiped). Pre-restart observations are marked as such
above and are used only where the post-restart instrumented evidence
independently proves the mechanism. The harness source and run logs are
kept in the bench record at
~/workspace/pch-audit/fixwork-maturity/flake-scratch/ (outside the repo
tree; the repo change is the test fix and this entry only).

### GZ findings from Gizmo's independent Christmas audit (maturity round)

Recorded and closed in the maturity round under the same JD authorization.
Full per-finding records: audit/maturity-notes/GZ-003.md, GZ-004.md,
LOW-EXTRACT.md; GZ-001 and GZ-002 are summarized here.

- **GZ-001 FIXED** (High, reproduced by Gizmo): src/anchor/anchor_fs.c
  pchie_anchor_durable_write returned true when opening the parent directory
  for the post-rename fsync failed, skipping the sync and reporting a durable
  commit that was never verified (EACCES injected at the directory open:
  durable_write=1, no error). Fix 4f13cfb: the open failure now returns false
  with "write fail: cannot open parent directory for sync", the renamed file
  is retained for inspection, and the contract in include/pchie_c/anchor.h
  states that true means a verified durable commit. Fixture
  tests/test_fix_anchor_gz001.c (LD_PRELOAD fault injection at the directory
  open): fails before, passes after.
- **GZ-002 FIXED** (Medium, reproduced by Gizmo): the CURRENT reader in
  src/core/run_close.c accepted embedded NUL bytes and resolved a malformed
  record as its pre-NUL prefix. Fix 43f60c3: the reader validates the full
  byte sequence (exactly one id plus one trailing newline; embedded NULs
  rejected), a single canonical generation-ID length
  (PCHIE_GENERATION_ID_MAX_LEN 254, the largest id the CURRENT writer can
  emit) is enforced identically in publication, adoption, and recovery, and
  snprintf truncation is checked before writing CURRENT. Fixture
  tests/test_fix_gz002_current.c: malformed records accepted before, refused
  after; well-formed records still read and resolve.
- **GZ-003 FIXED** (High for provenance, reproduced by Gizmo): the
  build-identity header's regeneration prerequisites were source timestamps,
  so a configuration change left the header stale. Fix 3a8d9e5: a
  configuration fingerprint stamp (compiler identity, fully expanded flags,
  OPENMP, CUDA, git commit) invalidates the header and all objects when the
  configuration changes; an unchanged configuration rebuilds nothing.
  Evidence: OPENMP flips regenerate the header and rebuild all objects in
  both directions; no-change make rebuilds nothing.
- **GZ-004 FIXED** (Medium, test infrastructure): thread-gate pipelines
  could mask a failed producer (empty output hashes cleanly, pipeline exit
  0). Fix 726b626: outputs are captured to files; the gate requires producer
  exit 0, nonempty output, exactly 14 entries per record file, and hash
  equality across thread counts. Negative controls: a producer exiting 1
  and a producer printing nothing both FAIL the hardened gate. Gizmo's
  framing is preserved: this identifies a weakness in the acceptance
  instrument and does not by itself invalidate prior results. Scope note:
  the 3b55247 baseline hash list is not in this repo, so this round's
  comparison is the cross-thread-count comparison plus the gate's printed
  values, not a fresh hash-by-hash check against a 3b55247 list.
- **LOW-EXTRACT FIXED** (dependency declaration only): core-test now
  declares $(BUILD)/pchie_visnav_extract as a prerequisite (f60ecb8). The
  extract step then fails honestly at the missing WF-06 source
  (src-orig/vision/pchie_lk_visnav.cpp), which remains BLOCKED and out of
  scope.

### Windows durability verification attempt (E-001/E-002): BLOCKED, attempt recorded

Attempted 2026-12-25 in the maturity round, per Gizmo's disposition (status
stays BLOCKED until tested on Windows). The branch tree was transferred to
the workstation (Windows host, MSYS2 GCC 16.2.0) via the Muse Tether into
a scratch directory under R:\carl-lab\scratch; the transfer was SHA-256
verified end to end and the lab's pinned trees were not disturbed. No
Windows test binary could be produced, so the E-001/E-002 durability cases
could not be run. The blockers are baseline portability defects, present at
6cabb2c and untouched by this round:

1. Under the project's own flags (-std=c11 -Werror): src/core/receipt.c:613
   fails with unused parameter 'secret' on the Windows path, and
   src/core/receipt.c:1196 uses the POSIX function getline, which is not
   declared under strict C11 on MinGW/UCRT.
2. With scratch-only warning demotions (EXTRA_CPPFLAGS, no source changes):
   src/anchor/anchor_recovery.c:432 fsync_parent_dir is an unused function
   on Windows under -Werror (its body is an intentional _WIN32 no-op stub;
   its only call site is in the POSIX-only lock-reclaim path).
3. At link: BCryptGenRandom requires -lbcrypt, which the Makefile does not
   supply (worked around in the scratch build via EXTRA_LDFLAGS). With
   -lbcrypt supplied, the sole remaining undefined reference is getline:
   no linkable definition exists in this MinGW/UCRT configuration.

Disposition: E-001/E-002 Windows verification remains BLOCKED. The four
defects above are recorded here as the exact blockers; fixing them (a
getline replacement, the bcrypt link flag, and the two -Werror hygiene
items) is source and build work for a future authorized round, out of this
round's charter.
