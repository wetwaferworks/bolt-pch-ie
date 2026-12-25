# PCHIE Maturity Round Report

Round: the Ratification follow-up round, implementing the dispositions
from Gizmo's review of the audit fixes round, plus the findings from
Gizmo's independent Christmas audit of the merged main.
Authorization: JD, 2026-12-25: "address all of Gizmo's concerns and get
those merged."
Base: main at 6cabb2c5099c76fbea4616f3ca57d56ba65d38dc (the ratified
fixes round). Branch: pchie-maturity.
Credit: direction JD; review Gizmo; implementation the crews and
E.L.F.I.E.

## Unfavorable results first

1. Windows durability verification (E-001/E-002) remains BLOCKED. The
   attempt was made (workstation, Muse Tether, hash-verified transfer
   into a scratch directory; the lab's pinned trees were not disturbed),
   but the tree does not build on Windows, so no Windows test binary
   could be produced and the durability cases could not be run. The
   blockers are baseline portability defects, present at 6cabb2c and
   untouched by this round: (a) src/core/receipt.c:613, unused parameter
   'secret' under -Werror on the Windows path; (b) src/core/receipt.c:1196,
   the POSIX function getline, not declared under the project's -std=c11
   on MinGW/UCRT and, as the sole remaining undefined reference after
   -lbcrypt was supplied in the scratch build, not linkable in that
   configuration; (c) src/anchor/anchor_recovery.c:432, fsync_parent_dir
   is an unused function on Windows under -Werror (its body is an
   intentional _WIN32 no-op stub; its only call site is in the POSIX-only
   lock-reclaim path); (d) BCryptGenRandom requires -lbcrypt, which the
   Makefile does not supply. Fixing these is source and build work for a
   future authorized round. The status is recorded as BLOCKED, not PASS,
   in the register.
2. G-001..G-016 remain deferred. No performance measurement was
   attempted: the bench is shared with the running Stage 5A campaign and
   contended timings are not evidence. The deferral and its reason are
   re-affirmed in the register; Crew G's measure-first protocol governs.
3. The core-test visnav extract step remains BLOCKED (WF-06, the absent
   src-orig C++ source). Per LOW-EXTRACT it now fails honestly at the
   missing source instead of at a missing extractor binary. The
   visnav-pure golden compare, which depends on the extract, is NOT RUN.
4. test_e2e and the mj_hemi gates are NOT RUN in this round (builds used
   MJ_HEMI=none, as in the fixes round).
5. A-012b: 12 of the 40 reviewed sites were left unconverted, with
   per-site reasons in the register. Five of them (the
   pchie_maze_result_init sites) are a judgment call: conversion is
   technically writable, and "left" rests on not duplicating another
   module's invariant-establishing init at five call sites. If JD
   prefers conversion, it is a small follow-up. One conversion
   (pchie_puct_init) embeds a call to pchie_search_config_default() in
   the initializer, the identical call the init body makes; it is the
   one conversion that is not purely constant data.
6. Full VSR ratification remains NOT granted by Gizmo. His scope,
   unsoftened: the public repository does not contain the newer VSR
   campaign mechanisms, so he cannot ratify unpublished mechanisms from
   this checkout; Windows runtime verification, physical storage
   durability, and complete cross-platform training parity were outside
   his review.
7. Evidence hygiene: one service restart killed the first final-battery
   thread-gate run and an early style check. Both were re-run cleanly
   from scratch; no quoted result comes from a killed run.

## Workstream outcomes

### 1. N-001 (memset NULL/0 undefined behavior): FIXED
Commit af3e69c. pchie_nemo_forward in src/runtime/nemo_model.c now checks
m->loaded and returns false with "model not loaded" before either
memset. Fixture tests/test_fix_n001_nemo.c: before the fix it aborts
under ASan+UBSan with -fno-sanitize-recover=all at nemo_model.c:140;
after the fix it passes, and test_fix_err_null completes ALL PASS under
the same flags (it previously aborted at case 18 of 22). The sibling
scan found no other instance of the pattern. Gizmo independently
confirmed the defect with UBSan (GZ-005); his confirmation is cited in
the register.

### 2. Anchor verifier flake: ROOT CAUSE PROVEN, fixed in the test only
Commits 94fc8af and d3afe0e; register entry M-001. The concurrent-emit
case denominated its busy-retry budget in attempts (2000) against a
fail-fast product lock whose hold time scales with load; successful
emits routinely needed hundreds of tries (observed up to 1649), so the
ceiling sat barely above the healthy range and loaded runs lost emits.
Characterization: under ambient and controlled load, check 1 failed by
retry exhaustion while chain integrity (check 2) passed in every run.
The fix denominates the budget in wall-clock time (600 s,
CLOCK_MONOTONIC) with the retry loop and poll unchanged, and removes a
shared capture-file hazard in the same function. No assertion was
touched and no product file was changed. After the fix: 6/6 iterations
pass under the same load, 150/150 emits, and the full binary passes
37/0 ambient and 37/0 under load. Gizmo's clean concurrent run on an
uncontended machine (32/32 signatures, 25/25 unique run IDs) supports
the load-sensitive reading.

### 3. A-012b (40 declare-then-init-call sites): REVIEWED per site
Ten per-file conversion commits (4ccb54f, 7cc3059, 9237b25, 84fe2fa,
c5189ca, 456363a, 05e7750, 2e4b0d3, e3db1cc, 451a724) and the per-site
register addendum (0caf10c). 28 sites converted to
declaration-initialization (22 pure zeroing, 6 provably exact with
designated initializers naming every non-zero field). 12 left with
reasons: 6 init calls with lazy-static side effects beyond the struct,
1 clear/reset applied to live objects, 5 delegating a nested field to
another module's init (see unfavorable item 5). No behavior change:
all batteries equal to base. No mechanical sweep was performed.

### 4. E-009 remainder (publish/adopt present-day authorization): FIXED
Commits 3ea34fa (implementation), 053c961 (fixture), 4c82f93 (register
note). REPORT FORMAT CHANGE, flagged prominently as required: the
struct pchie_publish_report gains a fourth field, pchie_vcheck
current_authorization, appended at the END of the struct. Values:
PCHIE_VC_PASS 0, PCHIE_VC_FAIL 1, PCHIE_VC_UNVERIFIED 2, PCHIE_VC_NA 3.
The report is an in-process structure only: nothing serializes it raw
or depends on its size (verified by grep), and all readers use it
field by field, so old readers are unaffected. New entry points
pchie_bundle_publish_generation2 and pchie_bundle_adopt_generation2
take a current trust policy and enforce present-day authorization
through pchie_verify_bundle2; a signer revoked after issuance can no
longer be published or adopted through them. The v1 entry points are
unchanged in behavior and now document that they judge historical
authorization only. Fixture tests/test_fix_lifecycle_e009.c: 13 checks,
all PASS, including the control showing v2 with a NULL current policy
adopts on the historical basis with the report field NA.

### 5. F-003 completion (error strings): FIXED, no PARTIAL residue
Commit ed517af; per-string disposition table in
audit/maturity-notes/F-003.md. Of the 14 message constants in ncm.h,
exactly one text was shared: "add_method" served three failure points.
It now remains only on the pchie_htn_add_method failure it names; the
method-name allocation reports "method name out of memory"
(PCHIE_NCM_ERR_METHOD_NAME_OOM) and the binder-record allocation
"concept record out of memory" (PCHIE_NCM_ERR_CONCEPT_RECORD_OOM).
Every failure point in pchie_ncm_bind now produces a unique string;
the other 12 texts already served exactly one point and were kept.
No test asserted the shared text, so no test changed. Evidence includes
an allocation fault-injection sweep producing each binding-stage
string from distinct ordinals, and ncm goldens byte-identical.

### 6. G-001..G-016: deferral MAINTAINED
Re-affirmed in the register (commit f8bc035). Nothing else; see
unfavorable item 2.

### 7. Windows durability (E-001/E-002 verification): BLOCKED
Attempt recorded in the register (commit 92ed5f8). See unfavorable
item 1 for the exact blockers.

### GZ-001 (durable write, parent directory open): FIXED
Commit 4f13cfb. pchie_anchor_durable_write now returns false with
"write fail: cannot open parent directory for sync" when opening the
parent directory fails, leaving the renamed file in place for
inspection; the contract in include/pchie_c/anchor.h now states that
true means a verified durable commit and a completed rename alone is
not one. Fixture tests/test_fix_anchor_gz001.c (LD_PRELOAD fault
injection at the directory open): fails before, passes after.

### GZ-002 (CURRENT reader embedded NULs): FIXED
Commit 43f60c3. The reader validates the full byte sequence (exactly
one id plus one trailing newline; embedded NULs rejected) and fails
closed. A single canonical generation-ID length,
PCHIE_GENERATION_ID_MAX_LEN 254 (the largest id the CURRENT writer can
emit, so every CURRENT ever written stays valid), is enforced
identically in publication, adoption, and recovery. snprintf results
are checked for truncation before writing CURRENT at both write sites.
Fixture tests/test_fix_gz002_current.c: malformed records (embedded
NUL, overlong, trailing garbage) were accepted before and are refused
after; well-formed records still read and resolve.

### GZ-003 (build-identity header blind to configuration): FIXED
Commit 3a8d9e5. A configuration fingerprint stamp covers compiler
identity, fully expanded CFLAGS and CPPFLAGS, OPENMP, CUDA, and the
git commit; the header and all objects depend on it. Evidence: an
OPENMP flip regenerates the header and rebuilds all objects in both
directions; a no-change make rebuilds nothing and the stamp mtime is
stable. One expected behavior: because the stamp covers the git
commit, the first build after a new commit rebuilds objects once.

### GZ-004 (thread-gate pipelines could mask failures): FIXED
Commit 726b626. Gated outputs are captured to files; the gate requires
producer exit 0, nonempty output, exactly 14 entries per record file,
and hash equality across thread counts. Negative controls: a producer
exiting 1 and a producer printing nothing both FAIL the hardened gate
(the old pipeline shape passes both, hashing empty output with exit
0). Gizmo's framing is preserved: this identifies a weakness in the
acceptance instrument and does not by itself invalidate prior results;
the hardened gate's rerun of the 42-hash battery is the regression
evidence. One correction to the crew note: the crew reported the
3b55247 baseline hash list as not in the repo; the coordinator located
the captured baseline in the fixes-round working files
(fixwork/baseline-hashes) and ran the full comparison in the final
battery below.

### LOW-EXTRACT (core-test extractor prerequisite): FIXED
Commit f60ecb8. Dependency declaration only: core-test now declares
$(BUILD)/pchie_visnav_extract as a prerequisite. On a fresh build
directory the extractor builds first, every step ahead of the extract
step passes, and the step then fails honestly at the missing WF-06
source. The step itself remains BLOCKED.

### Independent evidence entered in the register (Gizmo's, not the crews')
Gizmo's regression battery agrees with the fixes-round numbers (29/29,
37/37, 62/62, 89/89, 76/76, 42/42, 71/71, all 58 core executables);
his concurrent anchor verification passed clean on an uncontended
machine; his determinism spot check was bit-identical at 1/4/8 threads
on two workloads. Scope recorded exactly: he did NOT repeat the full
42-hash baseline comparison, and full VSR ratification remains NOT
granted (see unfavorable item 6).

## Verification battery on the branch tip (b11089d, register at 92ed5f8)

| Battery item | Verdict |
|---|---|
| Clean build from make clean under -Werror (default target) | PASS, exit 0 |
| fix-test (33 regression fixtures) | PASS, 33 of 33 |
| core-test: 58 CORE_TESTS | PASS, 58 of 58 |
| core-test: test_tesla_stream | PASS, 71/0 |
| core-test: test_anchor_unit | PASS, 89/0 |
| core-test: test_anchor_verifier | PASS, 37/0 |
| core-test: C1 integration / refinements | PASS, 62/0 and 89/0 |
| core-test goldens before the extract step (ternary measure, research tool, plug server, neml CLI) | PASS, all identical to the C++ oracles |
| Post-stop goldens run manually (rl_l1l2 unit, neml non-lock compare, neml full-log compare) | PASS, all identical |
| core-test visnav extract step | BLOCKED (WF-06; honest failure at the missing source) |
| visnav-pure golden compare | NOT RUN (depends on the extract) |
| model-test (14 model tests plus grader, door, contract, run-compare, eval, research, spine goldens) | PASS, every compared output identical to the C++ tests |
| Thread-gate determinism (GZ-004 hardened gate) | PASS: identical at 1, 4, 8 threads, and all 42 output hashes bit-identical to the captured 3b55247 baseline hashes. Zero unexplained behavior change |
| JD Style fixed-point check (all first-party files, peachy/ excluded as before) | PASS, 350 of 350 |
| test_e2e, mj_hemi gates | NOT RUN |
| Windows durability cases (E-001/E-002) | BLOCKED (see unfavorable item 1) |

## Thanks on record

JD's sign-off thanks (2026-12-25 01:03 EST) to the coordinator and
crews for the work under way are recorded here with gratitude, along
with the earlier awards from the audit muster: a cookie for the audit
crew and a pie for the coordinator (2026-12-24). JD also had Gizmo's
independent Christmas audit in hand that night and was pleased with
how the consortium's findings are compounding.

## Register

audit/PCHIE-AUDIT-FINDINGS-REGISTER.md carries the per-finding
outcomes: N-001 FIXED, E-009 FIXED, F-003 FIXED, A-012b REVIEWED
per-site, M-001 recorded and fixed in test, GZ-001..GZ-004 and
LOW-EXTRACT FIXED, G-001..G-016 deferral re-affirmed, and the Windows
attempt with E-001/E-002 verification still BLOCKED. Fixes-round counts
now read: FIXED 65, PARTIAL 0, DISPOSITIONED 29, RESERVED 0,
CLOSED 14, of 108 outcome rows.
