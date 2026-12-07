# Phase I Baselines — December 6, 2026

Phase I of the adopted Gizmo brief (execution order item 1): reproduce the
deterministic harness results, establish resource baselines, and investigate
the transient `test_research` segmentation fault reported during the Dec 6
switching pass. No harness sources were modified in this pass. The segfault
hunt produced a finding that calls for a test-source change; per the brief it
is reported here, not applied.

## Bench conditions (the footing for every number below)

- Machine: Elfie's bench cell, 4 visible vCPUs on a shared/throttled quota
  (~1.5 effective CPUs), ~6 GB shared memory limit, overlay filesystem on a
  250 GB volume (91 GB free at measurement time).
- Toolchain: gcc 13.3.0 (Ubuntu 24.04), tree flags `-std=c11 -O2 -Werror
  -ffp-contract=off -fno-fast-math -fopenmp`.
- Background load: the Nemotron Omni download (sequential curl writes to the
  same filesystem) was running during the timing pass. CPU-bound numbers are
  tight in spite of it; the one I/O-bound suite (test_nq2_stream) is visibly
  inflated by it and by page-cache eviction, and is flagged where it appears.
- `/usr/bin/time` does not exist on this bench; wall time and peak RSS were
  measured with a Python wrapper (perf_counter + `ru_maxrss` of waited
  children, one suite per process so peaks are per-suite).

## 1. Determinism reproduction

Two full runs of the core-test loop, each from `make clean`
(`make -j4 core-test`), plus the recipe's post-loop golden comparisons
reproduced step-for-step in a script (the visnav *extract* step is the only
omission: it needs `src-orig/vision/pchie_lk_visnav.cpp`, and no src-orig
tree exists on this bench; the visnav *pure* golden comparison, which needs
only the binary, is included and passes).

- Run A wall (clean build + loop, up to the anchor-verifier step): 596.8 s.
- Run B wall: 594.9 s.
- All 34 core suites passed in both runs, with the expected counts
  (test_pillars 63, test_metacognate 177, test_state_table 60,
  test_feed_pack 40, interleave_vision 123, interleave_text 56 PASS lines;
  test_nq2_stream PASS, streaming the real Glimmer U4 pack).
  test_tesla_stream 71 pass, test_anchor_unit 89 passed, both runs.
- Every PASS/FAIL summary line in the two make outputs is byte-identical
  (diff of the filtered line sequences: empty).
- **Reference journal head confirmed**: `build/test_metacognate.log` prints
  `journal head for the reference scenario:
  22247d30894d3c9775cb5d0e5c3a871e20a3c66a2aade33778b536cbd048464f`,
  exactly the value pinned at tests/test_metacognate.c:362. The rename
  compatibility pin holds on a clean build.
- Golden comparisons, both runs, all byte-identical: ternary measure tables
  (timings masked), research tool usage/verify/freeze, plug server session,
  neml usage/empty status/priors/verify/repair, neml stdout (masked and
  full), visnav pure, rl l1l2. 14/14 OK in run A and in run B.
- Known flake, reported for completeness: test_anchor_verifier stopped both
  make runs at 36 passed / 1 failed, the failing check being the documented
  multi-process concurrent-emit race ("8 processes x 3 emits all land once,
  and of two racing emits of one run id exactly one is accepted") in both
  runs, and a third standalone timed run also ended rc=1. Earlier today the
  same suite passed 37/0 in the push clone and in a quiet window. This is
  the load-dependent environmental flake named in the brief; it is not the
  segfault and was not chased.

**Determinism verdict: CONFIRMED.** Two clean builds produce identical
results across all 34 suites and all 14 bench-runnable golden comparisons,
and the pinned reference journal head matches byte for byte.

## 2. Journal hashing overhead (brief O5: measured independently of storage)

Methodology: `pchie_chain_append` performs no file I/O; it canonicalizes the
record and hashes it onto the chain head in memory, so timing it isolates
sealing cost from storage latency by construction. A scratch benchmark
(linked against `build/libpchie_c.a`, kept outside the tree) appended
10,000 records per configuration after a 100-append warmup, timed with
`clock_gettime(CLOCK_MONOTONIC)`, three repetitions each, on synthetic
chains. A windowed run (appends 0..999 vs 19000..19999 of one 20,000-record
chain) checks whether per-seal cost grows with chain length.

| Chain / payload | Seals/sec (3 reps) | µs/seal |
|---|---|---|
| SHA-256 v1, 64 B | 873k / 988k / 981k | 1.15 / 1.01 / 1.02 |
| SHA-256 v1, 512 B | 220k / 241k / 237k | 4.55 / 4.15 / 4.22 |
| Ratchet v2, 64 B | 139k / 140k / 140k | 7.20 / 7.17 / 7.15 |
| FNV-1a, 64 B | 6.49M / 6.38M / 6.44M | 0.154 / 0.157 / 0.155 |

Windowed (one run each): SHA-256 v1 first 1000 seals 1.007 µs/seal, last
1000 seals 1.203 µs/seal; ratchet first 1000 7.845 µs/seal, last 1000
7.013 µs/seal. Per-seal cost is flat in chain length (O(1)), differences
within bench noise. Headline: a v1 seal of a typical small event record
costs about **1 µs**; the ratcheted seal about **7 µs**; neither is anywhere
near a bottleneck at harness event rates, and hashing overhead is two to
three orders of magnitude below the storage and I/O costs around it.

## 3. Per-suite wall times and peak memory

Core-test loop binaries, run bare from the tree root exactly as the loop
runs them, 3 repetitions each (test_nq2_stream 2, for obvious reasons).
Walls in seconds; peak RSS is the maximum across repetitions. First
repetitions of the millisecond suites carry a cold-cache premium of a few
tens of ms; the warm figures are the second/third values.

| Suite | Wall (s), reps | Peak RSS (MB) |
|---|---|---|
| test_ternary | 0.127 / 0.118 / 0.120 | 11.2 |
| test_ternary_research | 0.411 / 0.372 / 0.375 | 11.2 |
| test_det_math | 0.011 x3 | 11.5 |
| test_kernels | 0.037 / 0.019 / 0.019 | 11.4 |
| test_crypto_util | 0.033 / 0.003 / 0.002 | 11.3 |
| test_ratchet_chain | 0.064 / 0.005 / 0.005 | 11.3 |
| test_hash_chain | 0.054 / 0.002 / 0.001 | 11.4 |
| test_threadpool | 0.003 / 0.002 / 0.002 | 11.3 |
| test_cuda_limits | 0.001 x3 | 11.3 |
| test_search_rules | 0.053 / 0.002 / 0.001 | 11.3 |
| test_strict_standin_gate | 0.022 / 0.002 / 0.002 | 11.4 |
| test_pch_gate | 0.070 / 0.001 / 0.001 | 11.4 |
| test_join_order | 0.017 / 0.015 / 0.015 | 11.3 |
| test_htn_domain | 0.044 / 0.002 / 0.001 | 11.3 |
| test_htn_planner | 0.102 / 0.002 / 0.001 | 11.4 |
| test_rl_flags | 0.002 / 0.002 / 0.001 | 11.3 |
| test_minijson_limits | 0.383 / 0.329 / 0.374 | 42.3 |
| test_spine | 0.669 / 0.365 / 0.332 | **243.5** |
| test_harness_eval | 1.528 / 1.319 / 1.253 | 11.3 |
| test_research | 7.332 / 7.175 / 7.272 | 11.4 |
| test_trace_grader | 0.052 / 0.002 / 0.002 | 11.3 |
| test_stageb_door | 0.170 / 0.036 / 0.039 | 11.3 |
| test_rl_contract | 0.051 / 0.002 / 0.002 | 11.2 |
| test_rl_run_compare | 0.007 / 0.002 / 0.001 | 11.2 |
| test_neml | 0.761 / 0.663 / 0.671 | 11.2 |
| test_visnav_pure | 0.042 / 0.002 / 0.001 | 11.3 |
| test_rl_l1l2 | 6.717 / 6.512 / 6.350 | 11.4 |
| test_interleave_vision | 0.025 / 0.004 / 0.004 | 11.3 |
| test_metacognate | 0.072 / 0.007 / 0.007 | 11.4 |
| test_interleave_text | 0.023 / 0.002 / 0.001 | 11.3 |
| test_pillars | 0.033 / 0.003 / 0.002 | 11.2 |
| test_feed_pack | 0.053 / 0.002 / 0.002 | 11.4 |
| test_state_table | 0.108 / 0.082 / 0.079 | 11.4 |
| test_nq2_stream | 385.1 / 472.5 (2 reps) | 11.2 |
| test_tesla_stream | 7.283 / 7.142 / 7.555 | 18.5 |
| test_anchor_unit | 2.355 / 2.238 / 2.261 | 11.3 |
| test_anchor_verifier | 154.5 (1 rep, rc=1, flake) | 11.5 |

Notes:
- The ~11.3 MB RSS floor is the runtime/library footprint shared by every
  suite; the metacognate, pillars, and state-table suites all sit on that
  floor (11.2–11.4 MB peak). test_spine is the one memory outlier at
  243.5 MB peak; test_minijson_limits peaks at 42.3 MB by design (limit
  probing).
- test_nq2_stream wall time is dominated by re-reading the 14.4 GB Glimmer
  U4 pack through a ~6 GB page cache (it streams the pack twice per run)
  under concurrent download writes. Treat 385–473 s as an I/O-contended
  bench figure, not an engine figure; re-measure on the workstation before
  drawing conclusions about pack streaming.
- One full sequential pass of the 34 suites at these rates is ~8 minutes,
  of which test_nq2_stream is ~80%.

## 4. Binary and archive sizes

From the run B clean build (`build/`, 100 files, 9.5 MB total):

| Artifact | Bytes |
|---|---|
| libpchie_c.a | 1,564,882 |
| test_research | 523,464 |
| test_anchor_verifier | 195,408 |
| pchie_anchor | 144,416 |
| test_metacognate | 123,160 |
| test_state_table | 101,312 |
| pchie_ternary_measure | 91,352 |
| pchie_research_tool | 81,752 |
| test_pillars | 67,464 |

## 5. The test_research segfault: REPRODUCED, isolated, and convicted

Incident shape (Dec 6, switching pass): one segfault in the first batch run
of test_research after a rebuild; never reproduced in repeated passes in
this tree or the pristine push clone; the test has no code path through the
metacognate module. Hunt method per JD's doctrine: isolate by areas, then
instrument.

### Run counts (plain build, tree root unless stated)

- 200 sequential bare runs: **0 failures**.
- 100 worker-variant runs (`--workers` 1/2/4/8/12, 20 each): **0 failures**.
- 120 same-cwd parallel runs (8 concurrent x 15 rounds): **112 rc=1 check
  failures, 0 crashes** — isolated separately below.
- 9 runs from an empty foreign cwd: **9 SIGSEGV (rc=139)** — 8/8 concurrent
  plus 1/1 line-buffered.
- ASan/UBSan build (separate `build-asan` dir, flags only, no source
  changes; removed after the hunt): 1 run from an empty cwd (conviction
  below), 1 run from the tree root (clean, 113 passed, zero sanitizer
  reports).
- A/B control: plain build from a foreign cwd with `tests/data/research`
  copied in relative to that cwd: **clean, 113 passed**.

### The conviction (AddressSanitizer, empty-cwd run)

```
ERROR: AddressSanitizer: heap-buffer-overflow on address 0x5060000191ba
READ of size 1 at 0x5060000191ba thread T0
    #0 test_ascii_observation  tests/test_research.c:567
    #1 main                    tests/test_research.c:1349
0x5060000191ba is located 6 bytes before 64-byte region
allocated by: realloc <- pchie_buf_reserve  src/common.c:38
SUMMARY: heap-buffer-overflow tests/test_research.c:567 in test_ascii_observation
```

### Mechanism

1. `PCHIE_RESEARCH_DATA` defaults to the **relative** path
   `tests/data/research` (tests/test_research.c:26-27). The fixture
   `nemo_ascii_fixture_80x45.json` therefore loads only when the working
   directory is the tree root.
2. `load_fixture()` returns false when the fopen fails (line 516). The
   check at line 541 records the failure but does not stop the section.
3. The mutation block then unconditionally indexes fixed offsets into the
   capture's buffers — `t.fg.data[100]` at line 567, `t.glyph.data[90]`,
   `t.glyph.data[0]`, and friends — which are empty when the fixture never
   loaded. Line 567's read is the first out-of-bounds touch; in the plain
   build the same overflow corrupts the heap and the process dies with
   SIGSEGV at a heap-state-dependent point (the line-buffered plain run
   crashed just after the ascii ctx checks, consistent with corruption
   surfacing downstream).
4. In-tree, the fixture loads, the buffers are full-size, and the block is
   in-bounds: hence 300 clean sequential runs and a clean in-tree ASan run.

### The same-cwd concurrency failures (separate, lesser finding)

main() passes `"."` as the scratch dir (lines 1346-1349), and every
scratch file is a fixed name under it (`research_b1_go_explore.jsonl`,
`research_dynamics.txt`, `research_lessons.jsonl`, the ledger and side
chains). Eight instances in one cwd interleave those files; the failing
checks are exactly the file-backed ones ("ledger side chain verifies",
"B1 research side chain verifies", the frozen look-ahead trio, "B1 Tree of
Thoughts side chain verifies", "B1 constraint peer side chain verifies";
a captured diff shows 106 passed / 7 failed at worst, 112 / 1 at best).
Eight instances in separate cwds do not collide — but see the segfault
above: separate *empty* cwds trip the fixture path instead. rc=1 check
failures, no crashes: a test-harness shared-file property, not an engine
defect and not the incident.

### Relation to the Dec 6 incident

The incident's exact working directory was not recorded, so identity
cannot be proven from the record. What is proven: test_research contains a
deterministic segfault whose sole trigger is the fixture being unloadable
at run time, which happens whenever the binary is invoked from any cwd
other than the tree root (a batch script invoking `build/test_research`
from a parent directory is sufficient). In-tree runs never trigger it,
which matches the incident's one-off, never-reproduced shape. Verdict:
**this is in all likelihood the incident's mechanism; the honest residue
is that the incident's cwd is unrecorded, so the identification is
probable, not proven.**

### Finding (no source changed in this pass)

tests/test_research.c should not proceed into the fixture-dependent
mutation block when `load_fixture` fails: gate the ascii section's
mutations (and the ctx-plan checks that read from the empty view) on load
success, or make the section return after the failed load check. A
secondary hardening would resolve the fixture path relative to the binary
or an explicit `--root`, as test_rl_l1l2 already accepts. Either change is
a test-source edit and awaits a directed pass.

## 6. Flags for the adopted execution order

1. **Insert a small test-harness fix before any phase that runs
   test_research from a script** (Phases III/V especially): the section
   above. Until then, the operational rule is simple: test_research runs
   from the tree root or not at all.
2. **Anchor verifier scheduling**: the concurrent-emit flake fired in all
   three verifier runs made on this bench today (36/1 each time, same
   check), while passing in quieter windows. Any phase that needs a green
   verifier run should schedule it in a genuinely quiet window or on the
   workstation.
3. **Pack-streaming baselines belong on the workstation**: test_nq2_stream
   wall time on this bench measures the bench's page cache and I/O
   contention, not the engine. No order change; a footing note for Phase II
   / O1 measurements.
4. Nothing found argues for reordering the adopted lanes. O5 (journal
   efficiency) starts from a strong position: sealing costs ~1 µs (v1) /
   ~7 µs (ratchet) per record, flat in chain length.

*Measured and recorded by the Phase I pass, December 6, 2026. Scratch
evidence (run logs, hunt outputs, the ASan report, the chain benchmark
source) is preserved with the pass under /tmp/phase1/ on the bench.*
