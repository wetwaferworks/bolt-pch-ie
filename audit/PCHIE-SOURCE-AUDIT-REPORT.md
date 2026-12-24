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

- The cross-machine training parity gate of 2026-12-24 FAILED and is preserved in the register as a historical determinism finding (C-001). Evaluation parity is bit-exact; training parity is not. Detail in PCHIE-DETERMINISM-AUDIT.md.
- Two standing test limitations are inherited, not new: the core-test visnav extract step is BLOCKED on this bench (it reads the 7227c05 C++ tree at src-orig/, which is absent here; register item WF-06), and the mj_hemi gates are NOT RUN on this bench (no mj_hemi binary; test_e2e is skipped under MJ_HEMI=none). Neither is a pass and neither is reported as one.
- JD's own Christmas audit (2026-12-24) seeded eight findings into the register, including one verified defensive defect: pchie_ncm_bind writes through its err pointer unconditionally as its first statement, against the codebase's own guarded habit elsewhere (finding B-001 / JD-F3). It has no in-tree callers today, which bounds the exposure; it is a real finding, not a style note.
- ThreadSanitizer and the Clang static analyzer are not available on this bench; those inspection lines are BLOCKED with reasons recorded in the workstream reports, never simulated.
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

Waves: Wave 1 is crews A, B, E, F (disjoint territories). Wave 2 is crews C, D, G, dispatched after Wave 1 lands, so no two crews read the same files at the same time.

## Phase 2: Independent inspection

(Assembled from the workstream crew reports as they land. Each workstream section names the tools that ran, the tools that were BLOCKED and why, and points into the findings register. Tool output is treated as a lead, never as a confirmed defect.)

### Workstream B: API contracts and error handling (landed 2026-12-24)

Deliverable: PCHIE-API-CONTRACT-REVIEW.md. Findings B-001 to B-013 in the register: 13 findings, all Confirmed. Critical 0, High 2, Medium 4, Low 5, Informational 2. No builds were run by this crew (read-only inspection and censuses); no tool lines are BLOCKED for this workstream.

Headline results, most serious first:

- 23 functions write through the optional `const char **err` parameter without a NULL check (B-001, B-002, B-003): 19 public functions with 97 unguarded writes, 4 static helpers with 8 more, out of a census of 158 err-taking definitions and 328 direct writes. No in-tree caller passes NULL today; the defect is latent and is a contract defect, because the convention that err is optional is written in no header (B-005, Medium). The seeded case, pchie_ncm_bind (JD-F3), is the worst instance: its first statement is the unguarded write, and Crew B's verification corrected two details of the seeded record (declaration at include/pchie_c/ncm.h:78-84, not :62; test callers exist at tests/test_ncm_join.c:110, 140, 152, 663, all non-NULL). Both corrections are recorded in JD-F3, whose classification was revised Medium to High on the strength of the census.
- Diagnostic strings are literals in .c files: 303 assignments, 249 distinct strings, "out of memory" in at least seven spellings (B-006, Medium). JD's header-constant rule holds for protocol identifiers and for error strings only three times. Tests already match some literals exactly, making them de facto protocol.
- Three public functions accept err and never write it, deliberately but undisclosed in their headers (B-004, Medium): pchie_verify_bundle, pchie_verify_bundle2, pchie_anchor_inspect.
- Also recorded: no machine-readable error codes and five coexisting error idioms (B-007, Low); the ncm.c magic values with exact lines (B-008, Low; JD-F5, JD-F6, JD-F7); a self-contradictory thread contract in kv_pool.h (B-009, Low, cross-referenced for Crew D); an ownership question left as a literal question mark in anchor.h (B-010, Low); 92 declare-then-memset instances in src/ with exact line pairs (B-011, Low), a floor for Crew F's tree-wide census; minijson bookkeeping fields in a public struct (B-012, Informational); and the in-tree safe patterns Phase 4 should copy (B-013, Informational).

## Deliverables status

| Deliverable | Status |
|---|---|
| PCHIE-SOURCE-AUDIT-REPORT.md | This file; Phase 1 complete, Phase 2 sections assembled from crew reports |
| PCHIE-AUDIT-FINDINGS-REGISTER.md | Live; seeded with JD's Christmas-audit findings, crew findings appended |
| PCHIE-API-CONTRACT-REVIEW.md | First pass landed (Crew B, 2026-12-24) |
| PCHIE-DETERMINISM-AUDIT.md | First pass from Crew C |
| PCHIE-MEMORY-SAFETY-REPORT.md | First pass from Crew A |
| PCHIE-BENCHMARK-READINESS-REPORT.md | PENDING (later phase; not fabricated by Phases 1 and 2) |

## Unresolved limitations of this audit

- ThreadSanitizer: BLOCKED on this bench (tool unavailable); concurrency inspection is manual plus existing thread-gate evidence.
- Clang static analyzer: BLOCKED on this bench (tool unavailable); compiler diagnostics are GCC-based.
- No live performance benchmarking during Phase 2: the bench is shared with the running Stage 5A campaign, and benchmark numbers taken under contention would not be evidence.
- Nothing in Phases 1 and 2 modifies source, weakens an acceptance criterion, or certifies the architecture. Findings go to JD for Phase 6 review and ratification; remediation (Phase 4) requires JD's separate authorization.

Credit: Elfie, Grok Bot, Gizmo.
