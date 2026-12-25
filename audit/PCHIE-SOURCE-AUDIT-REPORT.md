# PCHIE Source Audit Report

**Project:** PCHIE (bolt-pch-ie), Wet Wafer Works
**Directive:** G.I.Z.M.O. Research and Engineering Directive, PCHIE Comprehensive Source Code Audit and Benchmark Readiness (2026-12-24)
**Executive direction:** JD
**Implementation oversight:** E.L.F.I.E.
**Phases covered by this report:** Phase 1 (Inventory) and Phase 2 (Independent inspection) only. No remediation is authorized or performed under this report.
**Date:** 2026-12-24

Credit: Elfie, Grok Bot, Gizmo. Directive by Gizmo; Christmas-audit seed findings by JD; audit execution by the audit crews under Elfie.

---

## Status summary (unfavorable items first)

- The KV pool and variation-tree code carries a family of unchecked-index defects (Crew A): the KV write path never checks the layer argument and an out-of-range write through the public API was REPRODUCED under AddressSanitizer as a heap-buffer-overflow write 2560 bytes past the arena (A-001, High); the page checksum and page-table read in the same file were likewise reproduced faulting (A-002, A-003, Medium). The read paths in the same files do check; the write and accessor paths do not.
- The kv_pool thread contract contradicts itself inside one header, and the false half is the reassuring half (Crew D, D-001, High, settling B-009): the pool has no synchronization anywhere; its "Thread-safe reads" line is false and its "NOT thread-safe" line is true. In the same workstream, the thread pool itself is unsafe under concurrent or nested pchie_parallel_for calls on one pool (D-002, High), with the races confirmed by a ThreadSanitizer probe (12 warnings) and no single-caller contract stated in its header.
- The cross-machine training parity gate of 2026-12-24 FAILED and is preserved in the register as a historical determinism finding (C-001). Evaluation parity is bit-exact; training parity is not. Detail in PCHIE-DETERMINISM-AUDIT.md.
- Windows durability stands UNRESOLVED at this commit, and worse than its prior framing (Crew E, E-001 and E-002, both High): the durable-write primitive ends in a bare rename() that cannot replace an existing file on Windows, so on that platform the signing key, the CURRENT pointer, and the incumbent registry can each be written once and never advanced; directory sync is a no-op off POSIX. No Windows host test exists; the platform case stays BLOCKED.
- The Stage 5 VSR acceptance battery does NOT transfer to this tree as PASS (Crew E, E-019): the battery ran against the bolt-vsr worktree, every compared territory file differs here, whole battery modules are absent from this tree, and the CONF-1, CONF-2, and CONF-3 fixes are verified absent here (E-005, E-006). Battery results are CITED in this audit, never restated as PASS for main. This tree's own verification suites were inventoried by Crew E but not executed: NOT RUN in that workstream.
- Two standing test limitations are inherited, not new: the core-test visnav extract step is BLOCKED on this bench (it reads the 7227c05 C++ tree at src-orig/, which is absent here; register item WF-06), and the mj_hemi gates are NOT RUN on this bench (no mj_hemi binary; test_e2e is skipped under MJ_HEMI=none). Neither is a pass and neither is reported as one.
- JD's own Christmas audit (2026-12-24) seeded eight findings into the register, including one verified defensive defect: pchie_ncm_bind writes through its err pointer unconditionally as its first statement, against the codebase's own guarded habit elsewhere (finding B-001 / JD-F3). It has no in-tree callers today, which bounds the exposure; it is a real finding, not a style note.
- ThreadSanitizer: CORRECTED by Crew D (D-008). The Phase 1 draft of this report recorded TSan as unavailable on this bench; that record was inaccurate. The accurate line: GCC 13.3.0 with libtsan is present and works under setarch -R (ASLR disabled), but the as-built concurrent components are BLOCKED for TSan because GCC's TSan interceptor SEGVs inside __tsan_func_entry on the C11 thrd_create path under this bench's glibc 2.39, and Clang 23 has no TSan runtime library on this bench. Partial TSan evidence WAS obtained through a scratch-only pthread-shim build of the identical synchronization logic (both concurrency suites PASS clean; a concurrent-caller probe produced 12 TSan warnings confirming D-002). The Clang static analyzer remains not available. No result in either line was simulated.
- PCHIE-BENCHMARK-READINESS-REPORT.md is a later-phase deliverable and is PENDING. It is not produced by Phases 1 and 2 and nothing in this report substitutes for it.

## Phase 1: Inventory

### Reviewed source identity

| Item | Value |
|---|---|
| Repository | wetwaferworks/bolt-pch-ie |
| Reviewed commit | 3b5524757472c35efa4b4f60a83ed4793d97058d |
| Commit subject | JD Style: full-tree format pass (format only, no behavior change) |
| Audit branch | pchie-audit (created from the reviewed commit; verified by ls-remote) |
| Audit working copy | ~/workspace/pch-audit/work/bolt-audit |
| Prior commit | 628754f (README: the verifiable run lifecycle, VSR, and corrected credits) |

The reviewed commit is a formatting-only baseline, established by JD's direction on 2026-12-24 and verified behavior-neutral by the format crew (full build clean under -Werror; all test targets matching baseline; thread-gate determinism battery 42 of 42 output hashes bit-identical between pristine and formatted builds). Source files are never modified on the audit branch during Phases 1 and 2; only audit/ documents are added.

### Build configuration (from the reviewed Makefile)

| Item | Value |
|---|---|
| Compiler | gcc (bench: GCC 13.3.0, Ubuntu 24.04) |
| Language | C11 (-std=c11) |
| Warnings | -Wall -Wextra -Werror |
| Optimization | -O2 |
| Floating point | -ffp-contract=off, -fno-fast-math, -mfpmath=sse -msse2 |
| Other | -fno-builtin, -fopenmp |
| Include paths | include, src/ternary, third_party/monocypher |
| Library product | libpchie_c.a |
| Tools produced | 21 (pchie_verify, pchie_receipt, pchie_manifest_check, pchie_anchor, pchie_tesla_watcher, pchie_pet, pchie_research_tool, and others per the Makefile TOOLS list) |
| MJ_HEMI | defaults to build-mjolnir/mj_hemi; set to none on this bench (no binary present) |

### Source-file inventory (C sources and headers, at the reviewed commit)

First-party code in scope for deep audit:

| Directory | Files | Lines |
|---|---:|---:|
| src/ | 106 | 59,772 |
| include/ | 85 | 12,102 |
| tests/ | 97 | 37,117 |
| tools/ | 24 | 9,639 |
| fuzz/ | 3 | 352 |
| accel/ | 2 | 620 |
| **First-party total** | **317** | **119,602** |

src/ by subdirectory:

| Subdirectory | Files | Lines |
|---|---:|---:|
| src/harness/ | 18 | 10,860 |
| src/core/ | 16 | 10,303 |
| src/anchor/ | 4 | 4,922 |
| src/ternary/ | 12 | 4,583 |
| src/rl/ | 5 | 3,957 |
| src/research/ | 5 | 3,837 |
| src/runtime/ | 10 | 3,635 |
| src/trace/ | 4 | 2,680 |
| src/maze/ | 5 | 2,524 |
| src/neml/ | 2 | 2,376 |
| src/ternary_core/ | 8 | 2,335 |
| src/auth/ | 2 | 1,575 |
| src/vision/ | 2 | 906 |
| src/mcp/ | 1 | 699 |

include/ by subdirectory: include/pchie_c/ 82 files, 11,324 lines; include/pchie/ 3 files, 778 lines.

Inventoried but excluded from deep audit (per the audit charter):

| Directory | Files | Lines | Reason |
|---|---:|---:|---|
| third_party/ | 4 | 3,917 | Vendored code (Monocypher), upstream style and maintenance |
| peachy/ | 44 | 11,219 | Embedded component with its own house style; JD's ruling on its style is pending |

Boundary issues crossing into an excluded directory, if any crew finds one, are recorded in the register with the boundary named; the exclusion is an audit-scope decision, not a claim that the excluded code is defect-free.

Also present and inventoried: accel/cuda/*.cu (2 CUDA sources, not C), win/ (Windows build support), parity/, docs/, and the repo-root record documents (README, CHANGELOG, CLAIMS, CREDITS, RELEASE-NOTES, and the 2026-12-08 reports).

### Existing test inventory

The Makefile `test` target runs, in order: all, fuzz-smoke, g4-test, lane-test, hemi-g4-test, peachy-test, core-test, mcp-test, model-test, thread-gate, then test_hemispheres, the parity_hemi_dump golden check against tests/golden/hemi_dump.sha256, and test_e2e when MJ_HEMI is available.

| Target | Covers |
|---|---|
| core-test | 58 core test binaries (CORE_TESTS list): ternary and math kernels, crypto utilities, ratchet and hash chains, threadpool, HTN domain and planner, RL flags and contracts, harness eval, trace grader, NEML, visnav pure, pet engine and sessions, speaker tag, dream and provenance, body and event ledger, KV ownership and fault injection, run manifest, receipt, chain restore, anchor recovery, C1 integration and refinements |
| fuzz-smoke | Fuzz harnesses (cuda_lane_emu, g4_dump, g4_fidelity, hemi_set_fuzz, ternary_manifest_fuzz) in smoke mode |
| g4-test, g4-fidelity-test | G4 hemisphere fidelity |
| lane-test | Lane execution |
| hemi-g4-test | Hemisphere G4 gates |
| peachy-test | The embedded peachy component's own suite |
| mcp-test | MCP surface |
| model-test | Model surface |
| thread-gate | Threading determinism gate, including the 14-program determinism battery at 1, 4, and 8 threads |
| test_hemispheres | Hemisphere integration binary |
| hemi_dump golden | parity_hemi_dump output checked against tests/golden/hemi_dump.sha256 |
| test_e2e | End to end with the mj_hemi gate; SKIPPED under MJ_HEMI=none |

Known standing limitations in the test inventory (recorded, not hidden):

| Item | Status | Reason |
|---|---|---|
| core-test visnav extract step | BLOCKED | Reads src-orig/vision/pchie_lk_visnav.cpp from the 7227c05 C++ tree, absent on this bench (register WF-06). core-test exits 2 at this step after the 58 core tests and suites pass. |
| test_e2e and mj_hemi gates | NOT RUN on this bench | No mj_hemi binary present; MJ_HEMI=none |
| Windows durability of the VSR storage layer | BLOCKED (inherited) | Platform limitation recorded in the VSR acceptance work; see PCHIE-SOURCE-AUDIT-REPORT open items and the findings register |
| Physical power-loss test (VSR X-01) | NOT RUN (inherited) | Not authorized on this bench |

### Workstream ownership (Phase 2)

One crew per workstream, one file area per crew, no two crews in the same files at the same time. Crews inspect read-only; builds happen only on a crew's own scratch copy at -j2 maximum, because Stage 5A is running on this bench.

| Workstream | Area | Primary file territory |
|---|---|---|
| A: Memory safety and computational correctness | Crew A | src/core, src/runtime, src/ternary, src/ternary_core, src/neml, src/maze and their headers; sanitizer build evidence |
| B: API contracts and error handling | Crew B | include/pchie_c, include/pchie; err-parameter and error-string practice across src |
| C: Deterministic execution | Crew C | src/core serialization and chains, src/rl, src/research, src/trace; seed custody and wall-clock dependence tree-wide |
| D: Concurrency and resource ownership | Crew D | src/harness threading and threadpool, thread-gate surface, publication and promotion paths |
| E: Verification, recovery and authorization | Crew E | src/anchor, src/auth, verification and receipt tools; the verifiable run lifecycle end to end |
| F: JD Style and maintainability | Crew F | Whole first-party tree by tooling (clang-format 18.1.3 dry runs), magic-number and comment sampling; verification of JD's seed findings at the reviewed commit |
| G: Performance and architectural efficiency | Crew G | Hot paths in src/core and src/harness; allocation and copying patterns. Live benchmarking deferred while the bench is shared with Stage 5A |

Waves: Wave 1 was crews A, B, E, F (disjoint territories). Wave 2 was crews C, D, G, dispatched after Wave 1 landed, so no two crews read the same files at the same time. All seven workstreams have now landed; Phase 2 is complete. Findings totals (recounted by the coordinator from the crew sections of the register): 98 numbered crew findings (A 12, B 13, C 14, D 10, E 19, F 12, G 18), plus JD's 9 seeded findings (JD-F9 closed by the baseline), plus the 206-row declare-then-memset census carried as Appendix A. Across the seven crews: Critical 0, High 10, Medium 27, Low 36, Informational 25. Status: Confirmed 82, Suspected 15, Confirmed by CITED record 1 (C-001). Crew G's convention is preserved in its register section: structures Confirmed, magnitudes Suspected and NOT MEASURED. No source file was modified at any point in Phases 1 or 2.

## Phase 2: Independent inspection

(Assembled from the workstream crew reports as they land. Each workstream section names the tools that ran, the tools that were BLOCKED and why, and points into the findings register. Tool output is treated as a lead, never as a confirmed defect.)

### Workstream A: Memory safety and computational correctness (landed 2026-12-24)

Deliverable: PCHIE-MEMORY-SAFETY-REPORT.md. Findings A-001 to A-012 in the register: 12 findings, Confirmed 8, Suspected 4. Critical 0, High 1, Medium 6, Low 4, Informational 1. Tool passes on the crew's scratch copy: baseline build PASS (zero warnings under -Werror); extra-diagnostics pass COMPLETED (110 warnings; the 5 -fanalyzer warnings were each examined and dispositioned as false positives with reasons in the crew findings; no confirmed defect came from the conversion warnings); ASan+UBSan build of the library and all 58 core tests, 57 of 58 PASS clean, test_anchor_recovery NOT RUN to completion under ASan (long-running by design; reached CASE 10 with all PASS lines and no sanitizer report inside 600 s). Clang static analyzer NOT RUN; ThreadSanitizer NOT RUN (Crew D's workstream); standalone fuzz campaign NOT RUN; full make test NOT RUN.

Headline results, most serious first:

- A-001 (High, Confirmed, reproduced): the KV write path (pchie_kv_k_write and pchie_kv_v_write, src/runtime/kv_pool.c:296 to 309) never checks the layer argument against the pool's layer count, although the read path in the same file does (:313) and the header promises the contract for reads. Under ASan, a write through the pointer returned for layer 7 of a 2-layer, 1-page pool is a heap-buffer-overflow write 2560 bytes past the 1024-byte arena.
- A-002 and A-003 (Medium, Confirmed, reproduced): pchie_kv_page_checksum indexes the arena with an unchecked page id (page = -1 segfaults at kv_pool.c:346 under ASan); pchie_kv_page_of reads the page table with no bound check (UBSan reports a null-pointer load at kv_pool.c:295 on an empty table).
- A-004, A-005, A-006 (Medium, Confirmed): the copy-on-write and variation-tree code in src/core/spine.c indexes caller-supplied block and parent ids without range checks (ref_count increments at :276, release at :333 and :338, node indexing at :221 to 226), and the clone path leaks the references it took if its copy then fails. The sibling implementation in kv_pool.c validates the same class of ids; spine.c does not.
- A-007 (Medium, Suspected): an unvalidated temperature or NaN logit can put NaN into a float-to-uint32 conversion (undefined behavior) in pchie_puct_priors_from_logits (src/core/search.c:196).
- Also recorded: a family of public functions dereferencing string arguments with no NULL guard where siblings guard (A-008, Low, Confirmed; the contract decision is Crew B's); tokenizer load failure exits deferring cleanup to the caller (A-009, Low, Suspected); an mj_quote size overflow reachable only near SIZE_MAX (A-010, Low, Suspected); a free-list fill truncating max_pages through an int32 cast (A-011, Low, Suspected); and the territory memset leads (A-012, Informational): 32 direct declare-then-memset sites inside Crew F's census, plus 40 declare-then-init-call sites that sit outside the census's stated scope, whose disposition under JD's rule is flagged for JD at Phase 6.
- Clean-verified areas, recorded because a clean verdict is also evidence: the two GGUF readers, the MiniJson parser, the source-capture verifier, and the NEML journal parser bound-check counts, lengths, and offsets against file size before allocating, check allocation results, and clean up on error paths, to a high standard.

### Workstream C: Deterministic execution (landed 2026-12-24)

Deliverable: PCHIE-DETERMINISM-AUDIT.md. Findings C-001 to C-014 in the register: 14 findings, Confirmed 11, Suspected 2, Confirmed by CITED record 1. Critical 0, High 1, Medium 2, Low 2, Informational 9. Checks on the crew's scratch copy: full build PASS; 14 determinism-relevant test binaries PASS. This crew's own thread-gate run is NOT RUN (killed by SIGTERM after the 1-thread column; the crew caught and corrected a draft PASS claim for it before delivery, which is recorded in the register as the precision standard working). Cross-compiler reproduction NOT RUN (no second toolchain on the bench); g4-fidelity-test NOT RUN; full make test NOT RUN.

Headline results, most serious first:

- C-001 (High, Confirmed by the gate record, CITED): the 2026-12-24 cross-machine training parity gate FAILED. The workstation re-run of training run s5a-b-r1 reproduced every episode trajectory and every recorded score exactly, but the final checkpoint is not bit-identical (bench SHA-256 35470fcf8d2171732a6a2e92e272bf104d0813db41f4c632c68386157d91367e versus workstation 9fc12c80d95bdd07eb314752b228c679db1f9f6b52fc72bfea1e511f195c83c4, both 2,382,945 bytes); first divergence at dream 1, weight_delta_l2 relative difference about 8e-08, a floating point last-bit class difference between the two builds' compilers and math libraries (bench Ubuntu gcc 13.3.0, workstation MSYS2 gcc 16.2.0). Cross-machine EVALUATION parity is bit-exact (mean -3.188576 both machines). Preserved as a historical finding, not remediated and not softened.
- C-002 (Informational, Confirmed, and it bounds the whole workstream): the dream consolidation weight-update arithmetic that produced weight_delta_l2 is NOT in this tree. A tree-wide search for weight_delta and consolidation symbols returns zero hits; src/harness/dream.c only selects fragments and seals records and mutates no weights. The learner lives in the project-carl and Mjolnir trees, which is where the C-001 divergence physically occurred and where any parity remediation must be audited. Inside this tree, the same exposure class is engineered away almost everywhere: deterministic math (pchie_exp_det built from basic operations only; pchie_det_ln and pchie_det_pow; the pc_* family), FP flags pinned in the Makefile, and FP results quantized to prior_q20 integers before they feed any hash. The crew's elimination argument localizing the failure to the out-of-tree learner path is labeled inference in the register, not a gate fact.
- C-003 (Medium, Suspected): the pet emotion probe feeds raw libm exp() and lround() into recorded bytes (src/harness/pet_emotion_probe.c:20, 21, 47)... the same failure class as C-001, in-tree, at a rounding boundary; the tree's own deterministic exp exists and is not used there.
- C-004 (Medium, Suspected): the trust-policy comparators (src/core/receipt.c:802 to 809) are not total orders, so pchie_trust_policy_digest can depend on platform qsort order if a policy ever carries duplicate key_ids or profiles with different remaining fields. Every other comparator in the territory is a total order (C-011); this pair is the one ordering hole found.
- C-005 (Low): the manifest nonce on Windows always falls back to time plus pid plus a process counter (src/core/run_manifest.c:833 to 858); no experiment output depends on the nonce, so the concern is identifier uniqueness and predictability only. C-006 (Low): the recorded NEML receipt carries a time(NULL) field (src/neml/neml_io.c:1225), so byte-exact replay comparisons must exclude timestamp_utc explicitly or report a false divergence.
- Clean verdicts, recorded as evidence: seed custody (C-013)... zero rand(), random(), or srand() anywhere in src/ or include/; all experiment randomness is caller-seeded splitmix64 or mulberry32, classified DETERMINISTIC and required in the manifest; OS randomness reaches key material only. Wall clock: no behavior-affecting use tree-wide (2 recorded-as-data uses, 3 monotonic timing-only uses). Serialization (C-012): canonical per site examined; the one raw-struct path (NEML) is pack(1) with static asserts, explicit reserved fields, and zero-initialized producers, with a little-endian-only portability note. Iteration and reduction order (C-009, C-011): thread-count invariance is engineered at the reduction sites checked (per-index rollout slots folded in index order; per-row ternary partials combined in fixed row order); there are NO OpenMP pragmas anywhere despite the -fopenmp link flag (C-008), so no OpenMP reduction exists. UDecimal16 and UDecimal12 are absent from the tree entirely (C-007), recorded for the separate research track. What the thread gate does not cover is stated in C-010 (cross-compiler variation, the ternary converter, the standalone g4 fidelity check, and all out-of-tree code).

### Workstream B: API contracts and error handling (landed 2026-12-24)

Deliverable: PCHIE-API-CONTRACT-REVIEW.md. Findings B-001 to B-013 in the register: 13 findings, all Confirmed. Critical 0, High 2, Medium 4, Low 5, Informational 2. No builds were run by this crew (read-only inspection and censuses); no tool lines are BLOCKED for this workstream.

Headline results, most serious first:

- 23 functions write through the optional `const char **err` parameter without a NULL check (B-001, B-002, B-003): 19 public functions with 97 unguarded writes, 4 static helpers with 8 more, out of a census of 158 err-taking definitions and 328 direct writes. No in-tree caller passes NULL today; the defect is latent and is a contract defect, because the convention that err is optional is written in no header (B-005, Medium). The seeded case, pchie_ncm_bind (JD-F3), is the worst instance: its first statement is the unguarded write, and Crew B's verification corrected two details of the seeded record (declaration at include/pchie_c/ncm.h:78-84, not :62; test callers exist at tests/test_ncm_join.c:110, 140, 152, 663, all non-NULL). Both corrections are recorded in JD-F3, whose classification was revised Medium to High on the strength of the census.
- Diagnostic strings are literals in .c files: 303 assignments, 249 distinct strings, "out of memory" in at least seven spellings (B-006, Medium). JD's header-constant rule holds for protocol identifiers and for error strings only three times. Tests already match some literals exactly, making them de facto protocol.
- Three public functions accept err and never write it, deliberately but undisclosed in their headers (B-004, Medium): pchie_verify_bundle, pchie_verify_bundle2, pchie_anchor_inspect.
- Also recorded: no machine-readable error codes and five coexisting error idioms (B-007, Low); the ncm.c magic values with exact lines (B-008, Low; JD-F5, JD-F6, JD-F7); a self-contradictory thread contract in kv_pool.h (B-009, Low, cross-referenced for Crew D); an ownership question left as a literal question mark in anchor.h (B-010, Low); 92 declare-then-memset instances in src/ with exact line pairs (B-011, Low), a floor for Crew F's tree-wide census; minijson bookkeeping fields in a public struct (B-012, Informational); and the in-tree safe patterns Phase 4 should copy (B-013, Informational).

### Workstream F: JD Style and maintainability (landed 2026-12-24)

Findings F-001 to F-012 in the register: 12 findings. Critical 0, High 0, Medium 0, Low 7, Low and Suspected 1, Informational 3, Informational and Suspected 1. Plus the 206-row declare-then-memset census, appended to this report as Appendix A. Tooling: clang-format 18.1.3 in check mode only. Compilation and test-suite runs: NOT RUN by this crew (outside its tooling-and-sampling charter; no finding depends on them). Tokenizer token counts: NOT RUN (no tokenizer measurement available; none claimed, per the directive).

Headline results:

- JD Style conformance is exact at the reviewed commit: 317 of 317 first-party files are clang-format fixed points under the tree's own .clang-format, byte-identical to the validated JD Style config (F-011, Informational, Confirmed). The format crew's fixed-point claim is VERIFIED. peachy (excluded) measures 0 of 44 conformant, recorded as a measurement, never a failure.
- The declare-then-memset census (F-002, Low, Confirmed): 206 instances tree-wide (src/ 96, tests/ 80, tools/ 30), reconciling exactly against all 209 tree-wide `memset(&name, 0, ...)` calls (the other 3 are documented mid-function resets). JD's seed instance is census row M-012. Detection method and its blind spots are stated in full in the register entry.
- The unnamed minimum capacity 64 stands at 21 sites, not 4 (F-001, Low, Confirmed): JD's named sites verified, 17 more found by sweep, and no named initial-capacity constant exists anywhere in the tree.
- Seed verifications: ncm_bind's 15 exits CONFIRMED, its line count corrected to 121 at this commit (51 exact at the parent; F-003); the ncm.c buffers and the +5 CONFIRMED (F-004, F-005); the htn.h shared-field-lines finding NOT PRESENT at this commit, resolved by the format commit itself, with JD's reading verified against the parent (F-006; register JD-F9 updated accordingly).
- Also recorded: comma-separated multi-variable declarations at 504 pattern lines across 66 headers in include/, a pattern the format pass does not touch (F-007, Low); a magic-number density measurement with an honestly stated upper-bound method, handing Crews A and G a ranked reading list headed by src/vision/visnav.c and src/harness/pet_seat.c (F-008, Low); compressed one-line struct initializers diverging from JD's exemplar form, with confirmed examples and the exact count expressly NOT claimed (F-009, Low, Suspected); two C++ exactness claims in comments that this tree cannot verify (F-010, Informational, Suspected); and the size and whitespace measurements: 4,061,817 bytes, leading whitespace 4.79 percent of characters (178,215 tabs, 16,347 spaces), with no token claim made (F-012, Informational, Confirmed).

### Workstream E: Verification, recovery and authorization (landed 2026-12-24)

Findings E-001 to E-019 in the register: 19 findings, 17 Confirmed, 2 Suspected. Critical 0, High 2, Medium 7, Low 6, Informational 4. Method: manual source inspection only; no builds run, no tests executed by this crew (this tree's verification suites: NOT RUN in this workstream). Two process notes from the crew, recorded plainly: the VSR reference documents named in its brief under bolt-vsr/vsr/ do not exist at that path and were read read-only from the Stage 5 run record instead, with nothing there touched; and the six-class recovery classification does not exist in this tree (it is the bolt-vsr worktree's campaign_inspect module); this tree's five-state anchor recovery machine audits sound. No autonomous restart, exact mid-task recovery, or expanded privilege exists in the territory, as required.

Verdicts on the three named revisits:

- **Windows durability: STANDS, UNRESOLVED (E-001 and E-002, both High).** The durable-write primitive ends in a bare rename() at src/anchor/anchor_fs.c:91, which cannot replace an existing file on Windows, so on that platform the signing key can never advance, CURRENT can never update, and the incumbent registry can never advance. Directory sync is a no-op off POSIX (src/core/run_close.c:61 to 71), and two Windows write branches sync nothing at all. Battery Windows cases remain BLOCKED (CITED).
- **Anchor certification: self-signed STH implemented, integrated certification WITHHELD (E-007, Medium).** STHs are signed by the log's own HBS key; witness cosigning, intake, and threshold policy machinery exist but are optional at verify time. P1-ANCHOR-EMIT FAIL stands (CITED from the Stage 5 acceptance report). No code in this tree certifies an anchor log.
- **Ignored synchronization returns: narrowed, not closed (E-003, Medium).** Payload fsyncs are checked everywhere in the territory; 9 ignored instances remain, all directory-entry or post-truncate syncs, catalogued line by line. The degradation is invisible in every return value and report.

Further headline results: the ratchet journal writer never syncs and its stdio results are unchecked (E-004, Medium); journal analysis reads an unbounded journal into memory, and the bolt-vsr CONF-3 caps are absent here (E-005, Medium); torn-tail truncation discards the torn bytes without the preservation the bolt-vsr CONF-1 and CONF-2 fixes added, also absent here (E-006, Medium); anchor verify trusts sth_latest.txt alone and can be rolled back silently by an older genuine STH (E-008, Medium, Suspected); present-day authorization is enforced correctly inside pchie_verify_bundle2 but promotion, publication, and adoption all call pchie_verify_bundle, which cannot judge current authorization at all (E-009, Medium); the promotion header claims a four-way binding the code checks only three of (E-010, Low); witness pin and held-head writes may fail silently inside witness_cosign (E-011, Low); the keygen git-tree refusal is compiled out on Windows (E-012, Low); the Windows secret key file gets no restrictive permissions and no sync, against the header's unqualified 0600 claim (E-013, Low); the signing key loader accepts an out-of-range next_q without complaint (E-014, Low, Suspected); and three Informational records (E-015 manual-mode anchor emit, E-016 a benign ignored finish result, E-017 simulated attestation correctly labeled and fenced). The territory memset census (E-018, Low) found 9 direct instances, all inside Crew F's tree-wide census. E-019 (Informational) records that the bolt-vsr battery does not transfer to this tree as PASS, with the file-comparison evidence.

### Workstream G: Performance and architectural efficiency (landed 2026-12-24)

No separate deliverable file: the workstream summary lives here and the full findings in the register (G-001 to G-018: 18 findings; Critical 0, High 2, Medium 5, Low 7, Informational 4). Method, stated plainly: NO live benchmarking was run in this wave, because the bench is shared with the running Stage 5A campaign and timings taken under contention are not evidence. Every finding's code structure is Confirmed by direct read; every performance magnitude is Suspected and NOT MEASURED. The crew's report records what a real benchmarking pass requires (quiet bench; six named workloads: joined run at two budgets, span-mode run, bundle verify and close on the largest journal, pack seating with bytes-read evidence, session open, large-snapshot dream; before and after protocol with repetitions, spread, peak RSS, allocator counts, and deterministic-oracle re-checks) as the NOT RUN record for Phase 5.

Headline results, most serious first:

- G-001 (High): the joined search checkpoints by deep-copying the entire PUCT tree on EVERY budget iteration (src/core/pch_stack.c:877 calling :356 to 402 and :283 to 306), then digests the whole tree and frees the previous copy; the tree grows about one node per iteration, so cumulative copy, allocation, and digest work is quadratic in the budget, and each copy replaces the last.
- G-002 (High): every node expansion builds one heap concept per vocabulary logit (two mallocs each, src/core/ncm.c:152 to 176 with :17 to 38), qsorts the whole vocabulary, and keeps prior_k concepts (default 8): 2 x vocabulary allocations plus a vocabulary-sized sort per expansion to keep 8.
- G-003 (Medium): the pet record log observer duplicates the entire journal in memory, one malloc per record, retained for the log's life, unbounded in journal length (src/harness/pet_seat.c:17 to 44), and its matches check re-hashes the whole retained log per call.
- G-004 (Medium): one journal analysis performs three full passes over the chain file (in-memory read, re-parse scan, on-disk re-derivation; src/core/receipt.c:1145 to 1316), paid by every close and every bundle verification; the unbounded-memory aspect is E-005, the repeated-pass structure is this finding. G-016 records that run_close adoption pays two complete verifications by deliberate design, and proposes no weakening of it.
- Also: span-mode trie scans sized by the whole concept count per expansion (G-005); pack seating re-reads each pack in full for a standalone SHA-256 after three seat loads, the one pass the verify memo does not cover (G-006, Suspected overall); per-iteration free/malloc/memcpy of the leaf buffers in the joined loop (G-007); token_path's per-iteration malloc (G-008); session open's two full journal passes plus a partial third (G-009); the trust-policy digest computed twice in one verification (G-010); HTN per-attempt allocation and re-sorting (G-011); dream selection sorting the whole eligible pool to return at most a bounded number of fragments, with an explicit warning that any change there must be replay-verified bit for bit because selection output is journal-sealed (G-012); visnav's per-pixel double scan (G-013); per-record hex mallocs in both JSONL writers (G-014); bounded visnav observations recorded for completeness (G-015); and deliberate, documented tradeoffs recorded so they are not mistaken for oversights (G-017).
- Allocation census: 148 allocation call sites in territory (src/core 80, src/harness 68) against 601 free( call sites; the worst per-step offenders by site are G-001, G-002, and G-007; one-time setup allocations dominate the rest and are not indicted.
- F-008 follow-up (G-018, Informational): in visnav.c the literal density is mostly data (the prototype RGB table); the genuine policy values are the encoder defaults (band geometry tables, strip and percentage constants, the 320.0 x 180.0 reference frame, and the glass and key-band thresholds), which are exactly what a naming pass should name. In pet_seat.c the density is overwhelmingly journal-format data; only three resource values are policy-flavored. Register note: visnav.c first for the naming pass; pet_seat.c mostly skippable.
- Declare-then-memset spot check: 17 in-territory instances encountered during the reads were looked up in the F-002 census; all present, no misses found (a spot check, not a recount).

### Workstream D: Concurrency and resource ownership (landed 2026-12-24)

No separate deliverable file: the workstream summary lives here and the full findings in the register (D-001 to D-010: 10 findings; Critical 0, High 2, Medium 3, Low 4, Informational 1; Confirmed 6, Suspected 4). The concurrency model as implemented: a C11-threads thread pool (src/runtime/thread_pool.c) whose fork/join synchronization inside a single call is correct (job fields published by an acq_rel generation increment, results ordered by the caller's acquire spin on the remaining counter), a join dispatcher (src/core/join.c) partitioning fixed contiguous ranges by worker index, and phase boundaries at thread join. There are no OpenMP pragmas anywhere (D-007, also C-008).

Headline results, most serious first:

- D-001 (High, Confirmed) settles B-009: kv_pool.h:15 to 17 ("NOT thread-safe... a pool belongs to ONE coordinator thread") is TRUE of the implementation, and kv_pool.h:79 ("Thread-safe reads") is FALSE. There is no synchronization primitive anywhere in src/runtime/kv_pool.c; kv_read checks p->refs[pg] at :334 and dereferences the arena at :340, a check-then-use pair a concurrent release and realloc can invalidate; ensure_private mutates refs, free list, and arena under a concurrent reader; and even table_audit mutates the pool through the audit scratch (:138 to 149), so validate cannot run concurrently with anything, including another validate. The proposed correction is one sentence of header text; no locks are proposed, because the mutex-free coordinator principle is deliberate and the implementation honors it. (Crew D's TSan probe on this pair produced no report; the crew states plainly that TSan on this bench also missed a naked control race, so the verdict rests on the code evidence.)
- D-002 (High, Confirmed, with dynamic confirmation): pchie_parallel_for is unsafe under concurrent or nested calls on one pool, and thread_pool.h states no single-caller contract. The job fields (fn, ctx, count, first_error) are plain non-atomic fields rewritten by every call (thread_pool.c:224 to 227, :238 to 240); a second concurrent call overwrites the first call's job mid-flight and the two callers share one remaining counter; pchie_thread_pool_free has no interlock against an in-flight call. A scratch TSan probe (two caller threads, 50 rounds each, on the pthread-shim build) produced 12 data-race warnings naming thread_pool.c:224 to 227 and :240. Contrast: kv_pool.h and several harness headers state their coordinator contract explicitly; the thread pool's header, the one component whose whole purpose is threads, states none.
- D-003 (Medium, Suspected): pchie_det_join_deposit publishes the filled flag (atomic exchange at join.c:56) BEFORE copying the payload (:60), and pchie_det_join_complete carries no "after the phase boundary" qualifier in its header, unlike fold_ready. A caller polling complete() concurrently with depositors can read a slot whose memcpy is still in flight. No in-tree manifestation exists (the in-tree fold path reads slots only after thread join, a true phase boundary); the hazard is in the API's stated contract.
- D-004 (Medium, Confirmed): pchie_join_parallel_for returns TRUE with no work run when the dispatcher is invalid (join.c:131 to 134 folds workers <= 0 and count <= 0 into one early return). A caller that ignores dispatcher_init's false return, or uses a zero-initialized dispatcher, receives success although not one item ran... failing in the worst direction. In-tree callers check init's return (spine.c:476 to 481), so no current caller is harmed.
- D-005 (Medium, Suspected): generation publication and adoption in run_close.c take no lock. The duplicate check (file_exists at :457) and the rename into place (:566) are a check-then-act pair; CURRENT is written after the rename with no lock, so two publishers of different generations can leave CURRENT naming the generation that finished first; adoption verifies incumbent and candidate and then writes CURRENT, all unlocked, so an interleaved publish or adoption is displaced silently. The staging nonce's static counter (:470) is not atomic: two threads in one process can draw the same nonce and stage into each other's directory. The promotion path does this correctly (commit_tx holds the anchor claim across publish, promotion.c:418 to 502) and is recorded as the model; E-009 audited these paths' authorization logic, D-005 only their concurrency.
- Also: lock release unlinks by path without verifying the file released is the file acquired (D-006, Low, Suspected; the composition needs recovery's unstamped or Windows residual that Crew E already records); the OpenMP link flag reaches every binary although no OpenMP exists in the tree, so the build identity misleads a parallelism audit (D-007, Low, Confirmed; also C-008); pet_session's persistence registry and temp-name counter are unsynchronized process-global state with no header contract (D-009, Low, Suspected; no in-tree concurrent caller found); and the thread gate proves less than its name suggests: one run per thread count, output text only, and neither concurrency unit test is a gate member (D-010, Low, Confirmed).
- ThreadSanitizer (D-008, Informational, Confirmed): the Phase 1 record is corrected in the inventory above. The tool is present and produced real partial evidence; the as-built line is BLOCKED for two concrete reasons (libtsan SEGV on the C11 thrd_create interceptor path under glibc 2.39; Clang TSan runtime absent), plus a startup requirement that ASLR be disabled. Nothing was simulated. Crew D's own thread-gate rerun was NOT RUN to completion (first attempt killed by a service restart, second hit a 280 s timeout with the 1-thread file complete at 14 of 14 and the 4-thread file at 7 of 14, all identical); the format verification's 42-hash result is CITED.
- Declare-then-memset: no in-territory instances missed by Crew F's census; the territory memsets act on caller-supplied structs inside init functions, a different pattern, documented in the crew findings.

## Deliverables status

| Deliverable | Status |
|---|---|
| PCHIE-SOURCE-AUDIT-REPORT.md | This file; Phase 1 complete, Phase 2 sections assembled from crew reports |
| PCHIE-AUDIT-FINDINGS-REGISTER.md | Live; seeded with JD's Christmas-audit findings, crew findings appended |
| PCHIE-API-CONTRACT-REVIEW.md | First pass landed (Crew B, 2026-12-24) |
| PCHIE-DETERMINISM-AUDIT.md | First pass landed (Crew C, 2026-12-24) |
| PCHIE-MEMORY-SAFETY-REPORT.md | First pass landed (Crew A, 2026-12-24) |
| PCHIE-BENCHMARK-READINESS-REPORT.md | PENDING (later phase; not fabricated by Phases 1 and 2) |

## Unresolved limitations of this audit

- ThreadSanitizer: BLOCKED for the as-built concurrent components (GCC libtsan SEGV on the C11 thrd_create path under glibc 2.39; Clang TSan runtime absent); partial evidence obtained via a pthread-shim build of the identical logic (see D-008). The Phase 1 draft's "tool unavailable" wording was inaccurate and is corrected above.
- Clang static analyzer: BLOCKED on this bench (tool unavailable); compiler diagnostics are GCC-based.
- No live performance benchmarking during Phase 2: the bench is shared with the running Stage 5A campaign, and benchmark numbers taken under contention would not be evidence.
- Nothing in Phases 1 and 2 modifies source, weakens an acceptance criterion, or certifies the architecture. Findings go to JD for Phase 6 review and ratification; remediation (Phase 4) requires JD's separate authorization.

Credit: Elfie, Grok Bot, Gizmo.

## Appendix A: Declare-then-memset census (finding F-002), 206 instances

Carried verbatim from Crew F's findings appendix. Each row: one struct variable declared bare and first initialized by memset(&var, 0, sizeof var). M-012 is the seeded instance, register item JD-F8. Method and limitations: see F-002 in the register.

| ID | File | Declared (line) | memset (line) | Type | Variable |
|---|---|---|---|---|---|
| M-001 | src/anchor/anchor.c | 1250 | 1251 | pchie_ratchet_file_result | R |
| M-002 | src/anchor/anchor.c | 1874 | 1875 | pchie_hbs_key | k |
| M-003 | src/anchor/anchor_cli.c | 1171 | 1172 | packet | p |
| M-004 | src/anchor/anchor_cli.c | 1282 | 1283 | packet | p |
| M-005 | src/anchor/anchor_cli.c | 1369 | 1370 | packet | p |
| M-006 | src/anchor/anchor_recovery.c | 255 | 256 | pchie_hbs_key | k |
| M-007 | src/auth/stream_auth.c | 521 | 522 | pchie_stream_auth_parse | p |
| M-008 | src/auth/stream_auth.c | 779 | 780 | pchie_simulated_quote | q |
| M-009 | src/auth/stream_auth.c | 782 | 783 | pchie_measurement_set | m |
| M-010 | src/core/htn.c | 119 | 120 | pchie_htn_state | t |
| M-011 | src/core/htn.c | 566 | 567 | pchie_htn_state | saved |
| M-012 | src/core/ncm.c | 285 | 286 | pchie_htn_method_desc | md |
| M-013 | src/core/pch_stack.c | 382 | 383 | pchie_puct_checkpoint | staged |
| M-014 | src/core/pch_stack.c | 899 | 900 | pchie_err | e |
| M-015 | src/core/pch_stack.c | 1081 | 1082 | pchie_err | e |
| M-016 | src/core/pch_stack.c | 1110 | 1111 | pchie_err | e |
| M-017 | src/core/pch_stack.c | 1225 | 1226 | pchie_err | e |
| M-018 | src/core/receipt.c | 985 | 986 | pchie_trust_key | k |
| M-019 | src/core/receipt.c | 1048 | 1049 | pchie_trust_require | rq |
| M-020 | src/core/rl_flags.c | 11 | 12 | pchie_rl_flags | f |
| M-021 | src/core/rl_flags.c | 62 | 63 | pchie_rl_parse_result | r |
| M-022 | src/core/rl_flags.c | 190 | 191 | pchie_rl_parse_result | r |
| M-023 | src/core/search.c | 89 | 90 | pchie_puct_node | n |
| M-024 | src/core/search.c | 475 | 476 | pchie_leaf_context | c |
| M-025 | src/harness/body.c | 328 | 329 | pchie_anim_state | anim |
| M-026 | src/harness/body.c | 762 | 763 | pchie_body_state | st |
| M-027 | src/harness/glimmer_process.c | 98 | 99 | SECURITY_ATTRIBUTES | sa |
| M-028 | src/harness/glimmer_process.c | 110 | 111 | STARTUPINFOA | si |
| M-029 | src/harness/glimmer_process.c | 117 | 118 | PROCESS_INFORMATION | pi |
| M-030 | src/harness/glimmer_process.c | 445 | 446 | SECURITY_ATTRIBUTES | sa |
| M-031 | src/harness/glimmer_process.c | 458 | 459 | STARTUPINFOA | si |
| M-032 | src/harness/glimmer_process.c | 465 | 466 | PROCESS_INFORMATION | pi |
| M-033 | src/harness/reflect.c | 388 | 389 | pchie_avatar_record | rec |
| M-034 | src/hemi_driver.c | 103 | 104 | ternary_ptn1_view | v |
| M-035 | src/hemi_driver.c | 232 | 233 | ternary_source_file | src |
| M-036 | src/hemi_driver.c | 255 | 256 | tail_tensor | t |
| M-037 | src/hemi_driver.c | 952 | 953 | tables | TT |
| M-038 | src/hemi_driver.c | 952 | 954 | tables | TH |
| M-039 | src/hemi_driver.c | 1281 | 1282 | runner | R |
| M-040 | src/hemi_set.c | 248 | 249 | pchie_hemi_tally | t |
| M-041 | src/hemi_spawn.c | 183 | 184 | STARTUPINFOW | si |
| M-042 | src/hemi_spawn.c | 186 | 187 | PROCESS_INFORMATION | pi |
| M-043 | src/maze/gauntlet.c | 144 | 145 | pchie_gauntlet_diff | d |
| M-044 | src/maze/headless_maze.c | 415 | 416 | pchie_research_view | v |
| M-045 | src/maze/headless_maze.c | 549 | 550 | pchie_err | e |
| M-046 | src/maze/headless_maze.c | 815 | 816 | pchie_mirror_fork | fork |
| M-047 | src/maze/headless_maze.c | 1257 | 1258 | pchie_tesla_wrap | wrap |
| M-048 | src/mcp/mcp_stdio.c | 159 | 160 | SECURITY_ATTRIBUTES | sa |
| M-049 | src/mcp/mcp_stdio.c | 191 | 192 | STARTUPINFOEXW | si |
| M-050 | src/mcp/mcp_stdio.c | 199 | 200 | PROCESS_INFORMATION | pi |
| M-051 | src/neml/neml.c | 65 | 66 | pchie_neml_event | e |
| M-052 | src/neml/neml.c | 81 | 82 | pchie_neml_receipt | rc |
| M-053 | src/neml/neml.c | 114 | 115 | pchie_neml_receipt | r |
| M-054 | src/neml/neml.c | 207 | 208 | pchie_neml_priors | p |
| M-055 | src/neml/neml.c | 291 | 292 | pchie_neml_junction | j |
| M-056 | src/research/constraint.c | 21 | 22 | pchie_gate_answer | a |
| M-057 | src/research/constraint.c | 1013 | 1014 | pchie_thought | t |
| M-058 | src/research/constraint.c | 1085 | 1086 | pchie_thought | root |
| M-059 | src/research/maze_advisor.c | 352 | 353 | pchie_tot_result | tr |
| M-060 | src/research/maze_advisor.c | 537 | 538 | pchie_lessons | lessons |
| M-061 | src/research/research_layers.c | 24 | 25 | pchie_step_features | f |
| M-062 | src/research/research_layers.c | 51 | 52 | pchie_step_weights | w |
| M-063 | src/research/research_layers.c | 1072 | 1073 | pchie_context_plan | p |
| M-064 | src/research/research_layers.c | 1112 | 1113 | pchie_research_flags | f |
| M-065 | src/rl/maze_rl.c | 79 | 80 | pchie_err | e |
| M-066 | src/rl/maze_rl.c | 170 | 171 | pchie_err | e |
| M-067 | src/rl/maze_rl.c | 219 | 220 | pchie_err | e |
| M-068 | src/rl/maze_rl.c | 284 | 285 | pchie_err | pe |
| M-069 | src/rl/maze_rl.c | 299 | 300 | pchie_rl_eval | e |
| M-070 | src/rl/maze_rl.c | 504 | 505 | pchie_situation_key | key |
| M-071 | src/rl/maze_rl.c | 709 | 710 | pchie_research_view | v |
| M-072 | src/rl/maze_rl.c | 1101 | 1102 | pchie_research_view | v |
| M-073 | src/rl/rl_core.c | 401 | 402 | pchie_memory_row | r |
| M-074 | src/rl/rl_layers.c | 380 | 381 | pchie_option_result | r |
| M-075 | src/rl/rl_layers.c | 593 | 594 | pchie_rl_proposal | p |
| M-076 | src/rl/rl_layers.c | 766 | 767 | pchie_tuple_verify_result | r |
| M-077 | src/scaled_pit_maze.c | 97 | 98 | spm | s |
| M-078 | src/ternary/pchie_gguf_reader.c | 322 | 324 | ternary_source_file | file_info |
| M-079 | src/ternary/pchie_gguf_reader.c | 316 | 332 | gguf_reader | reader |
| M-080 | src/ternary/pchie_safetensors_json.c | 630 | 631 | ternary_json_parse_state | state |
| M-081 | src/ternary/pchie_ternary_convert.c | 267 | 273 | ternary_json_value | root |
| M-082 | src/ternary/pchie_ternary_convert.c | 268 | 274 | ternary_source_file | file |
| M-083 | src/ternary/pchie_ternary_convert_nocuda.c | 12 | 13 | ternary_cuda_info | info |
| M-084 | src/ternary/pchie_ternary_pack.c | 860 | 872 | ternary_ptt1_desc | d |
| M-085 | src/trace/retry.c | 211 | 212 | pchie_err | e |
| M-086 | src/trace/retry.c | 239 | 240 | pchie_err | e |
| M-087 | src/trace/retry.c | 288 | 289 | pchie_err | e |
| M-088 | src/trace/stageb.c | 402 | 403 | pchie_sb_attempt | a |
| M-089 | src/trace/stageb_maze.c | 377 | 378 | pchie_err | e |
| M-090 | src/trace/stageb_maze.c | 595 | 596 | pchie_mirror_fork | fork |
| M-091 | src/trace/stageb_maze.c | 965 | 966 | pchie_sb_attempt | a |
| M-092 | src/trace/stageb_maze.c | 978 | 979 | pchie_trace_l1_task | t |
| M-093 | src/trace/stageb_maze.c | 1048 | 1049 | pchie_trace_l1_task | t |
| M-094 | src/trace/stageb_maze.c | 1305 | 1306 | pchie_pch_stack | stack |
| M-095 | src/trace/stageb_maze.c | 1311 | 1312 | pchie_htn_plan | plan |
| M-096 | src/trace/trace.c | 324 | 325 | pchie_err | e |
| M-097 | tests/g4_fidelity.c | 152 | 153 | rec | stA |
| M-098 | tests/g4_fidelity.c | 152 | 154 | rec | stB |
| M-099 | tests/test_anchor_verifier.c | 194 | 195 | pchie_chain_record | r |
| M-100 | tests/test_anchor_verifier.c | 805 | 806 | pchie_chain_record | r |
| M-101 | tests/test_body.c | 215 | 216 | pchie_body_change | chg |
| M-102 | tests/test_c1_integration.c | 577 | 579 | pchie_promotion_evidence | ev |
| M-103 | tests/test_c1_integration.c | 652 | 653 | pchie_promotion_request | req |
| M-104 | tests/test_c1_refinements.c | 683 | 684 | pchie_promotion_request | reqA |
| M-105 | tests/test_cuda_limits.c | 15 | 16 | pchie_g4_config | c |
| M-106 | tests/test_dream.c | 161 | 162 | pchie_dream_config | cfg |
| M-107 | tests/test_dream.c | 184 | 185 | journal_log | logA |
| M-108 | tests/test_dream.c | 184 | 186 | journal_log | logB |
| M-109 | tests/test_dream.c | 433 | 434 | fault_journal | fj |
| M-110 | tests/test_dream_provenance.c | 666 | 667 | pchie_dream_config | cfg |
| M-111 | tests/test_dream_provenance.c | 1531 | 1532 | journal_log | blog |
| M-112 | tests/test_gate5_model_replacement.c | 93 | 94 | pchie_pack_verify_memo | memo |
| M-113 | tests/test_glimmer_argv.c | 30 | 31 | pchie_err | err |
| M-114 | tests/test_harness_eval.c | 715 | 716 | pchie_skill_report | good |
| M-115 | tests/test_hash_chain.c | 21 | 22 | srec | o |
| M-116 | tests/test_maze_rl.c | 124 | 125 | pchie_memory_row | row |
| M-117 | tests/test_metacognate.c | 322 | 323 | scenario | sc |
| M-118 | tests/test_metacognate.c | 385 | 386 | scenario | a |
| M-119 | tests/test_metacognate.c | 385 | 387 | scenario | b |
| M-120 | tests/test_metacognate.c | 419 | 420 | scenario | sc |
| M-121 | tests/test_metacognate.c | 468 | 469 | scenario | sc |
| M-122 | tests/test_metacognate.c | 573 | 574 | scenario | sc |
| M-123 | tests/test_metacognate.c | 577 | 578 | emo_journal_recorder | jr |
| M-124 | tests/test_metacognate.c | 695 | 696 | scenario | sc |
| M-125 | tests/test_metacognate.c | 699 | 700 | emo_journal_recorder | jr |
| M-126 | tests/test_metacognate.c | 976 | 977 | emo_journal_recorder | jr |
| M-127 | tests/test_metacognate.c | 1247 | 1248 | scenario | sc |
| M-128 | tests/test_metacognate.c | 1637 | 1638 | scenario | sc |
| M-129 | tests/test_ncm_join.c | 93 | 94 | pchie_htn_method_desc | m |
| M-130 | tests/test_ncm_join.c | 200 | 201 | pchie_htn_method_desc | hm |
| M-131 | tests/test_neml.c | 132 | 133 | Run | r |
| M-132 | tests/test_neml.c | 394 | 395 | pchie_neml_v1_receipt | o |
| M-133 | tests/test_neml.c | 538 | 539 | pchie_neml_junction | j |
| M-134 | tests/test_neml.c | 547 | 548 | pchie_neml_junction | none |
| M-135 | tests/test_pch_stack.c | 36 | 37 | pchie_htn_method_desc | m |
| M-136 | tests/test_pet_engine_setup.c | 35 | 36 | pchie_err | err |
| M-137 | tests/test_pet_verify_cache.c | 30 | 31 | pchie_pack_verify_memo | m |
| M-138 | tests/test_ratchet_chain.c | 18 | 19 | head_t | out |
| M-139 | tests/test_reflect.c | 184 | 185 | journal_log | log |
| M-140 | tests/test_research.c | 124 | 125 | episode | e |
| M-141 | tests/test_research.c | 327 | 328 | pchie_step_features | zero |
| M-142 | tests/test_research.c | 385 | 386 | pchie_thought | t |
| M-143 | tests/test_research.c | 462 | 463 | pchie_thought | root |
| M-144 | tests/test_research.c | 497 | 498 | pchie_run_trace | t |
| M-145 | tests/test_research.c | 810 | 811 | pchie_trace_l1_task | d0 |
| M-146 | tests/test_research.c | 934 | 935 | maze_tok | t |
| M-147 | tests/test_research.c | 1011 | 1012 | maze_tok | t |
| M-148 | tests/test_research.c | 1358 | 1359 | pchie_tot_result | r |
| M-149 | tests/test_research.c | 1392 | 1393 | pchie_maze_advisor_stats | st |
| M-150 | tests/test_research.c | 1416 | 1417 | pchie_maze_advisor_stats | st |
| M-151 | tests/test_research.c | 1438 | 1439 | pchie_maze_advisor_stats | st |
| M-152 | tests/test_research.c | 1496 | 1497 | pchie_maze_advisor_stats | st |
| M-153 | tests/test_rl_contract.c | 98 | 99 | pchie_rl_hooks | hooks |
| M-154 | tests/test_rl_contract.c | 103 | 104 | pchie_hash_move | rec |
| M-155 | tests/test_rl_contract.c | 196 | 197 | pchie_situation_key | k |
| M-156 | tests/test_rl_contract.c | 205 | 206 | pchie_memory_row | r |
| M-157 | tests/test_rl_contract.c | 406 | 407 | pchie_crutch_audit | audit |
| M-158 | tests/test_rl_contract.c | 419 | 420 | pchie_option_registry | reg |
| M-159 | tests/test_rl_contract.c | 500 | 501 | pchie_label_load | loaded |
| M-160 | tests/test_rl_contract.c | 500 | 502 | pchie_label_load | run |
| M-161 | tests/test_rl_contract.c | 529 | 530 | pchie_label_load | s4 |
| M-162 | tests/test_rl_flags.c | 58 | 59 | pchie_rl_hooks | hooks |
| M-163 | tests/test_rl_l1l2.c | 220 | 221 | pchie_memory_row | r |
| M-164 | tests/test_state_table.c | 224 | 225 | journal_recorder | jr |
| M-165 | tests/test_ternary_research.c | 116 | 117 | ptr_tl3_act | xt |
| M-166 | tests/test_ternary_research.c | 549 | 550 | ptr_tl3_act | xt |
| M-167 | tests/test_tesla_stream.c | 741 | 742 | pchie_measurement_set | m |
| M-168 | tests/test_tesla_stream.c | 748 | 749 | pchie_known_good_entry | ent |
| M-169 | tests/test_tesla_stream.c | 756 | 757 | pchie_simulated_quote | q |
| M-170 | tests/test_tesla_stream.c | 763 | 764 | pchie_simulated_quote | q_wrong |
| M-171 | tests/test_tesla_stream.c | 776 | 777 | pchie_simulated_quote | q_other |
| M-172 | tests/test_tesla_stream.c | 790 | 791 | pchie_simulated_quote | absent |
| M-173 | tests/test_tesla_stream_tail.c | 81 | 82 | pchie_tesla_disclosure | forged |
| M-174 | tests/test_tesla_stream_tail.c | 142 | 143 | pchie_tesla_disclosure | k0 |
| M-175 | tests/test_tesla_stream_tail.c | 287 | 288 | pchie_tesla_disclosure | swapped |
| M-176 | tests/test_tesla_stream_tail.c | 302 | 303 | pchie_tesla_disclosure | above |
| M-177 | tools/pchie_cuda_gate_c.c | 195 | 196 | pchie_g4_backend | gpu |
| M-178 | tools/pchie_cuda_gate_c.c | 195 | 197 | pchie_g4_backend | cpu |
| M-179 | tools/pchie_cuda_gate_c.c | 198 | 199 | run | g1 |
| M-180 | tools/pchie_cuda_gate_c.c | 198 | 200 | run | g2 |
| M-181 | tools/pchie_cuda_gate_c.c | 198 | 201 | run | c |
| M-182 | tools/pchie_generate_c.c | 230 | 231 | pchie_g4_backend | be |
| M-183 | tools/pchie_neml.c | 265 | 266 | pchie_neml_snapshot | s |
| M-184 | tools/pchie_plug_server.c | 231 | 232 | pchie_plug_step | s |
| M-185 | tools/pchie_plug_server.c | 261 | 262 | pchie_plug_grade | g |
| M-186 | tools/pchie_ternary_convert.c | 564 | 569 | ternary_source_file | source |
| M-187 | tools/pchie_ternary_convert.c | 799 | 803 | ternary_reconstruction_error | all |
| M-188 | tools/pchie_ternary_convert.c | 821 | 829 | ternary_convert_result | result |
| M-189 | tools/pchie_ternary_measure.c | 1032 | 1033 | ptr_b3b_act | a |
| M-190 | tools/pchie_ternary_measure.c | 1039 | 1040 | ptr_tl3_act | a |
| M-191 | tools/pchie_ternary_measure.c | 1188 | 1189 | ptr_b3b_act | xb |
| M-192 | tools/pchie_ternary_measure.c | 1190 | 1191 | ptr_tl3_act | xt |
| M-193 | tools/pchie_ternary_pack.c | 1017 | 1024 | padded_ctx | c |
| M-194 | tools/pchie_ternary_pack.c | 1047 | 1048 | rstats | st |
| M-195 | tools/pchie_ternary_pack.c | 1076 | 1085 | ternary_convert_result | res |
| M-196 | tools/pchie_ternary_pack.c | 1138 | 1139 | variant_ctx | vc |
| M-197 | tools/pchie_ternary_pack.c | 1190 | 1197 | totals | T |
| M-198 | tools/pchie_ternary_pack.c | 1186 | 1198 | ternary_source_file | src |
| M-199 | tools/pchie_ternary_pack.c | 1188 | 1199 | ref_dir | ref |
| M-200 | tools/pchie_ternary_pack.c | 1189 | 1200 | pack_writer | pw |
| M-201 | tools/pchie_ternary_pack.c | 1264 | 1268 | ternary_out | to |
| M-202 | tools/pchie_ternary_pack.c | 1297 | 1298 | rstats | st |
| M-203 | tools/pchie_ternary_pack.c | 1323 | 1324 | q8_ctx | qc |
| M-204 | tools/pchie_ternary_pack.c | 1502 | 1519 | ternary_ptt1_desc | d |
| M-205 | tools/pchie_ternary_pack.c | 1657 | 1674 | ref_dir | ref |
| M-206 | tools/pchie_ternary_pack.c | 1931 | 1937 | pack_options | o |

