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
