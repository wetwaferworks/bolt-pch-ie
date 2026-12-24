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
- **Locations:** src/core/chain.c, `size_t cap = b->cap ? b->cap : 64;` in pchie_bytes_put; src/anchor/anchor_recovery.c, twice, `2 * cap_sizes : 64`; src/harness/glimmer_process.c, `l->cap ? l->cap * 2 : 64`
- **Affected behavior:** The initial and minimum capacity floor (64) before doubling is a bare literal, defined nowhere. The three sites serve different structures, so whether the floor should be one shared constant or per-structure constants is an open scope question, JD's to settle at remediation time.
- **Proposed correction:** Introduce a named minimum capacity constant (or constants) in the appropriate header(s).
- **Acceptance test:** The literal no longer appears at the sites; behavior identical on the existing test battery.

### JD-F2: pchie_ncm_bind is a validation wall

- **Classification:** Low
- **Status:** Confirmed (counts verified in the audit record: 51 lines, 15 `return false` exits; Crew F re-verifies at 3b55247)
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
- **Formalization (JD, 2026-12-24):** this instance is the seed of a formal tree-wide rule, stated in full under Standing rules below. Crew F owns the rule for the audit and is conducting a full census: every declare-then-memset instance in the first-party tree enters this register as a rule violation lead with exact locations. Crews A, B, and E (and Wave 2 crews C, D, G) also report every instance in their territories.

### JD-F9: Struct definitions not one field per line (htn.h)

- **Classification:** Low
- **Status:** Confirmed (verified in the audit record; Crew F re-verifies exact lines at 3b55247 and samples other headers)
- **Location:** include/pchie_c/htn.h, pchie_htn_method_desc (fields share lines: `const uint32_t *subtasks; size_t n_subtasks;` on one line, three fields on the next)
- **Affected behavior:** The neighboring pchie_htn_method struct in the same header keeps one field per line, so the file disagrees with itself. JD's rule: one field per line in definitions, as in initializers.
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
- **Method:** Scan of src/**/*.c for `memset(&var, 0, sizeof ...)` where a bare declaration of var immediately precedes it and the memset is the first touch of var. 96 such memset sites exist in src/; 92 matched the bare-declaration pattern. This list is a floor for src/, not a completeness claim for wider separations; Crew F's census is authoritative tree-wide. Separately noted, not counted: 34 sites of `memset(out, 0, sizeof(*out))` on caller-provided out pointers; disposition is JD's and Crew F's. The seed instance is JD-F8 (src/core/ncm.c:285, 286). Note the same struct is initialized at declaration, in compact form, at src/core/ncm.c:267, two dozen lines from the violation.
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

