# PCHIE Fixes Round Report (Audit Directive Phases 3 and 4)

Date: 2026-12-24/25. Repository: wetwaferworks/bolt-pch-ie, branch pchie-audit.
Baseline source: 3b55247 (the JD Style format commit). Audit branch point: 85e5239.
Authorization: JD, 2026-12-24... "get all these issues resolved and possibly the
source codes updated while everything is cooking." Scope held throughout: work
only on pchie-audit; nothing merged to main (merge is JD's Phase 6 ratification);
the frozen Stage 5A tree (bolt-vsr) was never touched; builds at -j2 maximum on
the shared bench; free disk never fell below roughly 130 GB.

Credit: fixes implemented by the fixes-round crews under the coordinator;
audit findings by the Phase 1-2 crews and JD's Christmas audit; directive by
Gizmo. Credit line: Elfie, Grok Bot, Gizmo. Direction: JD.

Muster: JD's thanks of 2026-12-24 (a cookie for the audit crew, a pie for the
coordinator) were read to every crew at dispatch and are recorded in the bench
record at ~/workspace/pch-audit/THANKS-2026-12-24.md.

## Unfavorable and limiting results, first

1. NEW FINDING N-001 (found by this round's own battery, not fixed in this
   round). src/runtime/nemo_model.c:140 calls memset(m->residual, 0, ...) where
   a zero-initialized model supplies a NULL pointer and a zero size; UBSan
   reports a null argument to a never-null parameter. The file is byte-identical
   to the baseline (git diff 3b55247..HEAD for it is empty), so the defect is
   pre-existing and untouched by this round; it is functionally benign in this
   instance (the forward call proceeds and returns false through begin_token
   validation). It surfaced because the battery's sanitizer pass used
   -fno-sanitize-recover=all, which aborts test_fix_err_null at case 18 of 22;
   under default UBSan recovery the same fixture passes 22/22 (wave 1 evidence).
   Disposition: recorded in the register index for JD's Phase 6; the recommended
   fix is an early validation return in pchie_nemo_forward plus a sibling scan,
   under a follow-up authorization. It was not fixed here because it is outside
   the chartered finding set, and this round's scope discipline is JD's own rule.
2. test_anchor_verifier has one load-sensitive case ("concurrent emit: 8
   processes x 3 emits..."). It failed 36 passed / 1 failed in two runs under
   heavy bench contention (the coordinator's post-E-004 run and Crew STYLE's
   run) and passed 37/0 in the Phase 5 battery run. Crew STYLE proved the same
   36/1 result at the pre-round base c22d8d8, so the behavior is pre-existing
   and unchanged by this round; it is a race-sensitive test on a shared bench,
   not a product regression. Recorded here so the battery's 37/0 is not read
   as the only data point.
3. D-003's pre-fix defect did not reproduce dynamically on this bench: the
   stress fixture saw zero torn rounds in 2,200 rounds on the unmodified code.
   The fix (a separate atomic claimed array in the join deposit path) rests on
   the register's code-ordering evidence, the same limitation Crew D recorded
   for its TSan probe. The fixture passes after the fix.
4. A-011's before-reproduction was NOT RUN by design: the unfixed code would
   attempt an allocation of tens of GB on the shared bench. The after behavior
   (immediate refusal) is fixture-verified.
5. Two fault-injection acceptances were NOT RUN: E-003's lifecycle half (no
   honest in-tree harness for selectively failing fsync in that path) and
   E-006's pet half preservation-failure case (no deterministic in-process
   block available). Both fixes are code-complete and their primary fixtures
   pass; the unrun variants are named, not silently passed.
6. Sanitizer pass limits: the three LD_PRELOAD fixtures (test_fix_anchor_e003,
   e004, e011) cannot run under ASan as written... the fixture's child re-exec
   replaces LD_PRELOAD with its own shim, which breaks ASan's runtime-first
   requirement ("ASan runtime does not come first"). e003 is recorded FAIL
   under ASan for that environmental reason; e004 and e011 are NOT RUN under
   ASan. All three pass in the normal build, and e004 also passed standalone
   (7/7, including its new close-failure variant). This is a property of the
   fault-injection mechanism, not of the fixed code.
7. Windows verification is BLOCKED for every Windows-surface fix (E-001, E-002,
   E-012, E-013, the Windows branches of D-006 and E-003, C-005's runtime).
   The platform code is implemented with correct semantics (atomic replace via
   MoveFileExA with REPLACE_EXISTING and WRITE_THROUGH, directory sync via
   FlushFileBuffers, _commit on key writes) and the touched files cross-compile
   clean under MinGW -Werror where a pattern existed; no Windows host exists on
   this bench, so no Windows runtime result is claimed anywhere in this round.
8. The core-test visnav extract step is BLOCKED (WF-06), exactly as at baseline:
   it needs the 7227c05 original source tree (src-orig/vision/pchie_lk_visnav.cpp),
   which is not on this bench. core-test stops there in both trees; every step
   before it passed, and the two golden compares after it that do not depend on
   the extract (rl_l1l2, neml logs) were run manually and are identical. The
   visnav-pure golden compare that depends on the extract is NOT RUN.
9. Register count discrepancy (F-001): the register headline says 21 capacity
   sites; its own enumeration lists 20, and re-derivation on the current tree
   finds 20. All 20 enumerated sites were converted. The headline number does
   not reconcile and is corrected in the register index.
10. Bench interruptions: one bench runtime restart killed an early coordinator
    exec mid-merge in wave 1 (state verified clean afterward; no merge in
    progress, the KV merge intact) and one killed the battery's first
    thread-gate attempt partway (partial .h files discarded; the gate was
    rerun to completion). No work product was lost either time. These are the
    same bench restarts recorded against Stage 5A (INC-1..INC-8 class).

## Verification battery (Phase 5 core), final tree at c2a78b5 plus this report

| Item | Result |
| --- | --- |
| Clean build, make -j2 all, -Werror, MJ_HEMI=none (from make clean) | PASS (zero errors; a rerun reports nothing to be done) |
| fix-test (the round's 29 regression fixtures, wired into the Makefile by c2a78b5) | PASS, 29 of 29 |
| core-test: 58 CORE_TESTS | PASS, 58 of 58 |
| core-test: test_tesla_stream | PASS, 71/0 |
| core-test: test_anchor_unit | PASS, 89/0 |
| core-test: test_anchor_verifier | PASS, 37/0 (see unfavorable item 2) |
| core-test goldens: ternary measure, research tool (usage, verify, freeze), plug server, neml CLI (usage, empty status, priors, verify, repair-tail) | PASS, all identical to the C++ oracles |
| Post-stop goldens run manually: rl_l1l2 unit, neml non-lock compare, neml full-log compare | PASS, all identical |
| core-test visnav extract step | BLOCKED (WF-06; baseline-identical) |
| visnav-pure golden compare (depends on the extract) | NOT RUN |
| fuzz-smoke (hemi_set_fuzz and ternary_manifest_fuzz, 200,000 inputs each) | PASS, no crash, no invariant broken |
| g4-test (including 24/24 generate run hashes) | PASS |
| lane-test (cuda_lane_emu) | PASS, bit-exact |
| hemi-g4-test | PASS |
| peachy-test | PASS, 28/0 and 28/0 |
| mcp-test | PASS, 26/0 |
| model-test (14 model tests plus grader, door, contract, run-compare, eval, research, spine goldens) | PASS, every compared output identical to the C++ tests |
| thread-gate determinism battery | PASS: identical at 1, 4, 8 threads, and all 42 output hashes bit-identical to the captured 3b55247 baseline hashes. Zero unexplained behavior change; this also settles D-007's acceptance |
| test_e2e and mj_hemi gates | NOT RUN (standing bench limitation, MJ_HEMI=none; same as baseline) |
| ASan/UBSan fixture pass (sanitizer build of the final tree) | 25 of 26 individually run fixtures PASS clean; test_fix_err_null aborts at case 18 under -fno-sanitize-recover=all on N-001 (unfavorable item 1); the 3 LD_PRELOAD fixtures dispositioned in unfavorable item 6 |
| JD Style fixed point, all first-party .c/.h (src, include, tests, tools, fuzz, accel; peachy and third_party excluded per standing rulings) | PASS, 346 of 346 at a clang-format fixed point |
| B-006 acceptance grep: direct literal err assignments in src/ | PASS, zero |
| F-002 census re-check | 206 of 206 census instances converted; 8 memset(&name...) sites remain tree-wide, none of them census instances (5 member/element resets through pointers, 3 documented mid-function resets in tests/test_body.c) |

## What landed

169 commits on pchie-audit over the audit branch point 85e5239 before this
report: seven crew branches merged in order, each merge followed by a clean
-Werror build check, plus two coordinator commits (E-004 completion, Makefile
integration). This report and the register index land as the final commits. Crew branch tips: fix/kv 213f1bc (8 commits),
fix/err 9038743 (15), fix/anchor 566b6c8 (9), fix/lifecycle 4305e8e (13),
fix/core b0596f0 (8), fix/join 54156c7 (4), fix/style 421a9c2 (103 over the
wave 1 merge point c22d8d8).
Merge commits: 110e5b9, 877326c, 3096992, 1d60e80, 15382bb, c22d8d8, 6716560.
Coordinator commits: b0b4eea (E-004 completion), c2a78b5 (fixture wiring).

Outcome counts over the 107 register findings (108 outcome rows; A-012 splits):
FIXED 63, PARTIAL 2, DISPOSITIONED 28, RESERVED 1, CLOSED 14, plus one new
finding (N-001) recorded and dispositioned. The per-finding table with commit
references and evidence is the fixes-round outcome index appended to
audit/PCHIE-AUDIT-FINDINGS-REGISTER.md; it is part of this deliverable.

High findings, individually: A-001, A-002, A-003 (KV pool bounds; fixtures fail
under ASan/UBSan before, pass after); D-001 (kv_pool.h contract text corrected);
D-002 (single-caller contract documented, no synchronization added, no in-tree
violation found); B-001 (19 public functions sink-guarded across 11 files;
fixture 22/22, all 22 crashed under ASan before); E-001 and E-002 (Windows
durability code implemented, verification BLOCKED); C-001 (dispositioned, see
below); G-001 and G-002 (dispositioned, see below).

## Dispositions (written, not silent)

- C-001: not fixed in this tree. The cross-machine training parity arithmetic
  lives in project-carl/Mjolnir (C-002 is the scope fact). The finding is
  preserved unsoftened as a historical record, per the directive.
- G-001..G-016 (Crew G performance class): deferred as a class. Structures are
  confirmed; magnitudes were never measured, and honest before/after
  measurement is impossible on a bench shared with the running Stage 5A
  campaign. The measure-first protocol Crew G recorded in Phase 2 governs any
  future fix. G-017 and G-018 are informational.
- E-019: informational, no code fix. The Stage 5 VSR acceptance battery stays
  CITED for this tree, never PASS.
- E-007: anchor certification withheld by design; no correction proposed or
  taken.
- A-012b: the 40 declare-then-init-call sites are listed in the register at
  the A-012 entry and were NOT swept; their disposition is reserved for JD's
  Phase 6 call.
- B-007: deferred. Enumerated error codes beside the string APIs are an API
  design commission, not a defect fix.
- B-010: no code change, plus a new sub-finding: pchie_ratchet_file_generation
  is declared in anchor.h, defined nowhere, and called nowhere. Recommendation:
  JD retires the bare declaration in favor of the _copy form, or restores an
  implementation with a stated lifetime.
- E-009 (partial): promotion reports now record the historical-only basis of
  their authorization judgment. The publish/adopt half stopped at the report
  type's field boundary; the recommendation (a bundle3-style variant taking a
  current policy, or an added report field) needs JD's API approval.
- F-003 (partial): pchie_ncm_bind was decomposed (JD-F2) with behavior proven
  unchanged, but its distinct-error-strings half was not done: the shared texts
  are load-bearing (tests compare message text exactly), so renaming is a
  test-visible behavior change for JD's Phase 6 call.
- C-010 and D-010: deferred to Phase 6 (test-scope and gate-scope design).
- E-002 orphan-accounting sub-item: dispositioned by Crew LIFECYCLE; no in-tree
  Windows enumeration pattern exists to build an honest implementation from;
  the path still returns unknown on Windows.
- E-015, E-016, E-017: informational in the register with no correction
  proposed; no action taken.
- F-007 and F-009: as-files-are-touched rule per the register; no mass rewrite.
- Function renaming to the pchie_BytesPut form, the peachy/ style ruling, the
  growth-if brace question, and the AllowShortFunctionsOnASingleLine knob were
  not actioned; all are Phase 6 questions for JD.
- UDecimal16/UDecimal12: absent from this tree (C-007); separately commissioned
  track; no numerical representation changes were authorized or made.

## Method notes

- Every fix landed as one isolated commit per finding or tight cluster, naming
  the finding ID(s), after a reproduction or a written reason one was not
  feasible. No acceptance criterion was weakened anywhere in the round.
- No synchronization primitives were added. D-002 took the contract fix the
  brief prescribed; D-003's claimed-array change is a memory-ordering fix
  inside the existing lock-free design, evidenced in its commit.
- JD Style was verified per file by every crew (formatter fixed points), and
  re-verified tree-wide in the battery (346 of 346).
- The E-004 completion commit (b0b4eea) closed the one limitation Crew ANCHOR
  had to leave: pchie_ratchet_file_writer_close now returns bool and
  pchie_run_session_close propagates a close failure instead of signing a
  receipt over a chain file whose final state is not durable. Its fixture's
  previously NOT RUN variant now runs and passes.
- PCHIE-BENCHMARK-READINESS-REPORT.md remains a later-phase deliverable and
  was not fabricated in this round.

## Branch state

pchie-audit carries this report and the register index as its final commits.
main is untouched at 3b55247; merging pchie-audit to main is JD's Phase 6
ratification and is not authorized by this round. Final tip and ls-remote
verification are stated in the coordinator's delivery message.
