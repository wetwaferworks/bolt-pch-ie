# PCHIE Determinism Audit

First pass, Phase 2. Prepared by Crew C (Deterministic Execution); assembled onto the audit branch by the coordinator without substantive edits.

**Project:** PCHIE (bolt-pch-ie), Wet Wafer Works
**Directive:** G.I.Z.M.O. Research and Engineering Directive, PCHIE Comprehensive Source Code Audit and Benchmark Readiness (2026-12-24), Workstream C
**Reviewed commit:** 3b5524757472c35efa4b4f60a83ed4793d97058d (JD Style format baseline). The audit worktree HEAD at inspection time was a8236a7; `git diff 3b55247 HEAD -- src include` is empty, so all line citations hold at the reviewed commit.
**Scope:** determinism across the first-party tree; deep reading in src/core, src/rl, src/research, src/trace; tree-wide censuses for randomness, wall clock, libm use, threading and serialization. Findings C-001 to C-014 are in PCHIE-AUDIT-FINDINGS-REGISTER.md. This report leads with the most serious findings.

Credit: Elfie, Grok Bot, Gizmo.

---

## 1. The headline: training parity across machines FAILED on 2026-12-24, and the failing arithmetic is not in this tree

The preserved historical finding (C-001, High, Confirmed by the gate record, CITED) stands exactly as the register reserved it. The workstation re-run of training run s5a-b-r1 reproduced every episode trajectory and every recorded score exactly, but the final checkpoint is not bit-identical: bench SHA-256 35470fcf8d2171732a6a2e92e272bf104d0813db41f4c632c68386157d91367e versus workstation 9fc12c80d95bdd07eb314752b228c679db1f9f6b52fc72bfea1e511f195c83c4, both 2,382,945 bytes. First divergence at dream 1, weight_delta_l2 relative difference about 8e-08 (0.000167218705 versus 0.000167218719): a floating point last-bit class difference between the bench build (Ubuntu gcc 13.3.0) and the workstation build (MSYS2 gcc 16.2.0) and their math libraries. Cross-machine EVALUATION parity is bit-exact (mean -3.188576 on both machines). Evaluation being exact while training diverges at the first dream is the single most informative fact in this audit: whatever the evaluation path does right, the training path does not do.

The code-level work the gate could not do, done here against this tree (C-002), reaches a scope conclusion first: the dream consolidation weight update that produced weight_delta_l2 is not in this tree. There is no weight_delta, consolidation or dream-weight symbol anywhere in src/, include/, tests/ or tools/. The tree's only dream implementation, src/harness/dream.c, selects fragments and seals a record; it updates no weights. The Carl learner arithmetic lives in the project-carl and Mjolnir trees, outside this audit. Any remediation of C-001, and any audit of the arithmetic itself, must happen there.

What this tree does show is the contrast, and the contrast is sharp:

- This tree carries deterministic math on purpose. pchie_exp_det (include/pchie_c/g4_kernels.h:150-172) is built from + - * / only, with the comment saying so. pchie_det_ln and pchie_det_pow (src/core/search.c:9-43) and the pc_* family (src/pc_math.c:110-302) do the same job for the search and math layers. The Makefile pins the FP environment: -ffp-contract=off, -fno-fast-math, -fno-builtin, and -mfpmath=sse -msse2 on x86 (Makefile:11-19), and the run manifest records the numeric mode ("ieee754,sse2,fp-contract-off" on x86) as a bound field (src/core/run_manifest.c:820-831).
- Where FP results feed a hash in this tree, they are quantized to integers first. PUCT priors become prior_q20 integers (src/core/search.c:191-198) before the search hash mixes them (src/core/search.c:385). Digests over spines and rollouts are integer-only (src/core/spine.c:388-490).
- The remaining raw-libm exposure in this tree is small and now enumerated: the pet emotion probe calls exp() and lround() into recorded bytes (C-003, Medium, Suspected), and two display-or-report sqrt() sites (src/hemi_driver.c:864; src/ternary/pchie_ternary_convert.c:797-809).

Crew C's inference, labeled as inference: by elimination inside this tree, the C-001 divergence comes from learner-path FP arithmetic that neither uses a deterministic-math implementation nor quantizes before recording. Confirming that inference requires reading the learner tree, which was outside this crew's territory and outside this audit tree.

## 2. RNG and seed census

Verdict: no ambient randomness reaches a recorded experiment artifact in this tree (C-013, Confirmed).

| Source | Location | Custody |
|---|---|---|
| rand(), random(), srand(), drand48, arc4random | nowhere in src/ or include/ (tree-wide search, zero hits) | n/a |
| splitmix64 (stateless mix) | src/maze.c:7; src/core/spine.c:388-395 (splitmix64_next) | caller seed in, deterministic stream out |
| mulberry32 (dream selection) | src/harness/dream.c:21-30 | 64-bit caller seed folded to 32-bit state; the seed is sealed into the dream record (src/harness/dream.c:394-395) |
| Node seed derivation | src/maze.c:15-20 (child seed, uniform) | pure function of parent seed, token, depth |
| Maze and plug generators | src/maze.c:261-262; src/harness/plugs.c:356-367; src/scaled_pit_maze.c (seeded make) | explicit seed parameters; plug defaults are named constants, not ambient values |
| Fixed check seed | src/harness/skill_checks.c:108 (0x5C111C0DE) | a constant, by design |
| Joined stack root seed | src/core/pch_stack.c:535 (default 42) | fixed constant default, caller-configured |
| OS randomness | pchie_os_random_bytes, src/auth/stream_auth.c:22-50 (getrandom, /dev/urandom, BCryptGenRandom) | key material only: anchor keys (src/anchor/anchor.c:558), Ed25519 keys (src/core/receipt.c:584-591), TESLA secret seed with its kind recorded (src/auth/stream_auth.c:574-709), temp file names (src/anchor/anchor_fs.c:35, :184) |
| Manifest instance nonce | src/core/run_manifest.c:833-858 | OS randomness where available; time, pid and counter fallback... on Windows the fallback is the only compiled path (C-005, Low) |
| Staging name nonce | src/core/run_close.c:468-490 | counter, pid and a static's address; names a directory only, never recorded |
| Manifest seed fields | src/core/run_manifest.c:84-91, :523-545 | SEED_AGENT, SEED_ENVIRONMENT, RNG_SCHEDULE, NOISE_SEED are classed DETERMINISTIC and required per run class |

## 3. Wall-clock census

Verdict: no wall-clock value affects an output, an ordering, a digest or a receipt decision in this tree. Two wall-clock values are recorded as data, and both are named here so replay comparisons can treat them correctly.

| Use | Location | Effect |
|---|---|---|
| time(NULL) into the NEML receipt timestamp_utc | src/neml/neml_io.c:1225; stored at src/neml/neml.c:78-83 | recorded field (C-006, Low): two identical runs differ in this field alone; replay comparisons must exclude it explicitly |
| pchie_anchor_now_utc timestamp string | src/anchor/anchor.c:1713-1719 | informational timestamp text for witness records; affects no computation |
| time(NULL) in the manifest nonce fallback | src/core/run_manifest.c:845 | nonce only; see C-005 |
| Torn-journal backup file name stamp | src/neml/neml_io.c:981-989 | file name only |
| CLOCK_MONOTONIC elapsed timing | src/hemi_driver.c:45-58; src/mcp/mcp_stdio.c:49; src/ternary/pchie_ternary_convert.c:130 | elapsed-time reporting and timeouts only; the hemi variant is a QueryPerformanceCounter pair on Windows |
| Deterministic stand-in for time | include/pchie_c/budget_harness.h:3 | the budget harness counts MCTS iterations as ticks expressly instead of reading a clock |

## 4. Canonical serialization and padding verdicts

Per site examined (full evidence in C-012):

- Hash chain (src/core/chain.c): PASS by construction. Length-prefixed payloads and field-wise encodings; no struct image is hashed.
- Receipts and run manifests (src/core/receipt.c, src/core/run_manifest.c): PASS by construction. Field-by-field byte buffer encoding; the manifest binds PLATFORM, BYTE_ORDER and NUMERIC_MODE as fields.
- Dream records (src/harness/dream.c:388-445): PASS. Field-wise big-endian encoding including RNG name and seed; a dream replays from its record alone.
- NEML receipt and ring (include/pchie_c/neml.h:15-64; src/neml/neml.c:173-177): PASS with one note. This is the tree's only raw-struct serialization, and it is safe by construction: #pragma pack(push, 1), explicit reserved fields, _Static_assert sizes (32, 256 and 32 bytes), and producers that zero the struct before filling it (src/neml/neml.c:82, :115), so no uninitialized padding byte can enter the record. The note: the packed image is host byte order with no conversion or check, so the format is portable only between same-endian hosts. Both C-001 machines are little-endian; this is not a parity factor.
- Whole-tree pattern search for struct memcpy into a digest and for fwrite of a bare struct: no further instances in src/core, src/rl, src/research or src/trace. Every fwrite site in src/ writes a byte buffer, text, or a fixed byte array.

## 5. Iteration and reduction order verdicts

- Hash-map or unordered iteration feeding outputs: none exists in the C tree. All iteration is over arrays in index order.
- Sort order: every qsort comparator in the deep-reading territory is a total order with an explicit final tie-break (evidence list in C-011), with one exception pair: the trust policy comparators (src/core/receipt.c:802-809) compare only key_id or profile, so pchie_trust_policy_digest can, in the presence of duplicate ids, depend on the platform qsort's order among equals (C-004, Medium, Suspected). This is the one place in the territory where the C-001 platform pair (glibc versus MSYS2 runtime) could produce different bytes from identical input through ordering alone.
- OpenMP: the build links -fopenmp (Makefile:18-20) but no first-party file contains an OpenMP pragma or runtime call (C-008). There is no OpenMP reduction in the tree.
- Thread scheduling: the two real parallel FP paths are engineered against reduction-order variation. Rollouts write disjoint per-index results and fold digests in index order (src/core/spine.c:465-490, via the fixed-range dispatcher at src/core/join.c:131-190). Ternary conversion accumulates FP statistics per row and combines partials in fixed row order, invariant to thread count even though the default thread count is the machine's CPU count (src/ternary/pchie_ternary_convert.c:836-903; src/ternary/pchie_ternary_convert_util.c:127-145).
- Thread-gate evidence, stated precisely: the gate is defined at Makefile:228-246 (hash comparison at 1, 2, 4 and 8 threads over g4_dump, generate, mcts_search, rollouts, harness_eval, research, maze and related workloads). This crew's own run of the gate was killed by SIGTERM after completing only the 1-thread column, so for this crew the gate is NOT RUN and no comparison result is claimed. The gate, even when run to completion, covers one machine, one compiler and one libm; it does not cover the cross-compiler axis of C-001, the ternary converter at varying thread counts, or the standalone g4 fidelity target, which is not wired into `make test` (Makefile:195-203; C-010).

## 6. UDecimal16 and UDecimal12

Presence and status in this tree only, per the directive's separate-track ruling (C-007): absent. No implementation, stub or reference exists anywhere in the first-party tree. No numerical representation proposal is made by this audit.

## 7. Checks run

Scratch copy at ~/workspace/pch-audit/work/build-C, make -j2, MJ_HEMI=none, bench load kept low. Disk free space was 130 GB before and after; the 10 GB stop line was never approached.

| Check | Result |
|---|---|
| Full build `make all` | PASS (exit 0) |
| test_det_math, test_pc_math | PASS, PASS |
| test_dream, test_dream_provenance | PASS, PASS |
| test_rollouts_at, test_join_order, test_threadpool, test_spine | PASS (all) |
| test_search_rules, test_research, test_rl_run_compare | PASS (all) |
| test_neml, test_run_manifest, test_receipt | PASS (all) |
| `make thread-gate` | NOT RUN (killed by SIGTERM after the 1-thread column; no comparison completed) |
| Cross-compiler or cross-libm reproduction (C-001, C-003, C-004) | NOT RUN (no second toolchain on this bench; C-001 is CITED from the gate record) |
| g4-fidelity-test | NOT RUN (standalone target; see Section 5) |
| Full `make test` battery | NOT RUN (outside this crew's charter; standing limitations WF-06 BLOCKED and mj_hemi gates NOT RUN are recorded by the earlier crews and are not findings against the code) |

## 8. What remains unexamined

- The Carl learner and Mjolnir trees, where the C-001 arithmetic lives (C-002). This is the largest open item in the determinism workstream.
- Whether duplicate key_id or profile values can reach the trust policy sort (C-004): upstream policy validation was not fully traced.
- The g4 GPU and CUDA paths (accel/): read at grep level only; the CUDA flags are determinism-conscious (Makefile:25) but no kernel was deep-read by this crew.
- peachy/ (excluded from the first-party tree by the earlier crews' convention): not examined.
- Generation and sampling internals of src/runtime/g4_model.c beyond the threading structure: the per-row partitioning was verified through the thread pool's call structure and the gate definition, not by a line-by-line FP read of every kernel; the kernels in include/pchie_c/g4_kernels.h were read and are deterministic-math based.
- A row-by-row diff of this crew's memset adjacency scan against Crew F's 206-row Appendix A: NOT RUN (C-014). The scan itself found 48 territory instances, exactly the B-011 subset, and no instance the earlier lists missed, within its adjacency method.
- Behavior under a big-endian host: reasoned about (Section 4) but not tested; no big-endian machine is available to this bench.

## 9. Summary counts

14 findings: Critical 0, High 1 (C-001), Medium 2 (C-003, C-004), Low 2 (C-005, C-006), Informational 9 (C-002, C-007 to C-014). Confirmed 11, Suspected 2 (C-003, C-004), Confirmed by CITED record 1 (C-001).

Credit: Elfie, Grok Bot, Gizmo.
