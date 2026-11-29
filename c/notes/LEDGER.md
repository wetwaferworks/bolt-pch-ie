# PCHIE-C pickup ledger - updated 2026-11-29 1:17 PM ET

## Where things are
- Box working tree: the box working tree/ (c/ = the port; notes in c/notes; src-orig/ = C++ reference 7227c05).
- TheWorkstation: the workstation repo is now a git repo.
  - main = 7227c05, the consortium bolt-pch-ie main, fetched into refs/remotes/consortium/main. No remote configured.
  - c-port = 8aef16829bd30de12f2521ac18750672601d6060, "Start pure C port of the harness" (2026-11-29 8:00 AM ET), adding c/ (216 files) on top of main. Tree clean, 739 tracked files.
  - Layout: upstream at the root; the whole port under c/. Nov 21 leftovers are in nov21-leftovers\ (excluded locally).
  - Details: workstation-sync.md.
- Parity reference: 7227c05. Still consortium main HEAD as of 2026-11-29 (JD checked). Ignore bolt-pch-ie-public and -release.
- Reading folder for JD: the Desktop reading folder.
- No commits or pushes. Push only on JD's own go.

## Placement decisions (Cortana, 2026-11-29 7:48)
- Sync the workstation repo from consortium bolt-pch-ie main (read-only source). Keep the old port work on local branch c-port-nov21. No push.
- Parity reference = 7227c05 (it IS current consortium main).
- CUDA, JD's ruling 7:58 AM: "We do CUDA acceleration where possible, but we also have fallback methods in C for
  those without Nvidia cards."
  - CUDA becomes an optional acceleration module in c/accel/, outside the core.
  - The pure-C core builds and runs with no Nvidia card and no CUDA toolkit, and stays hash-identical on its own.
  - The refactor is last.
- Workstation: BelowNormal priority, limited cores, no windows, no detached processes; every command = an approval card to JD.
- The workstation sync is done (2026-11-29). See workstation-sync.md for exactly what ran.

## Done
- Phase 1/2 (Nov 21): hemispheres, NanoQuant, idle runner, ternary, Gemma4/GGUF runtime (CUDA compile-only), core
  (chains/HMAC/PUCT/gates/join/HTN/RL flags), pc_math bit-exact libm. Goldens identical box / Wine / ARM64 / WSL.
- 2026-11-29 (box):
  - Lock inventory + CUDA/C++ inventory + plan: locks-and-backends.md. Zero locks in either tree.
  - `make thread-gate`, now part of make test: hashes are identical at 1, 4 and 8 threads.
  - MiniJson ported: c/src/core/minijson.c and include/pchie_c/minijson.h, plus tests/test_minijson_limits.c.
    - 45/45, and the log diffs identical to the C++ test.
    - c/parity/minijson_diff.cpp (a parity tool, not in the build): 200k inputs, 0 diffs, memory edges included.
  - High-level MCTS ported (box, ~8:02-8:14 AM ET): core/spine.c (VariationTree, CoW paged KV, Q4_0/Q8_0 dot,
    rollouts on static ranges), core/mcts.c (MctsSearch + chain records), runtime/nemo_model.c (NemotronModel,
    ModelPath). Tests: test_spine (identical to pchie_spine_test), test_mcts_search (identical to the C++ test with
    no model and on the tiny fixture at 1/4/8 threads), test_rollouts_at (thread gate).
  - Harness core ported (box): harness/harness_core.c (Transcript, Task, solvers, scorers, SideLog, Digest) and
    harness/eval.c (run_eval on any dispatcher, per-sample slots, side chain written in sample order after the join).
    test_harness_eval: the 28 task_eval checks, and "harness eval compass: digest=84d7c5d41ee0ee27
    head=d0f4a7ba504db8d5 (1/2/4/8/12 workers)" is byte-identical to the C++ pchie_harness_test line.
  - Research + rest of the harness (box, ~8:15-8:40 AM ET; REPORT section 15):
    - research/research_map.c (ExperienceMap, Go-Explore, sorted kmap), research/research_layers.c (StepScorer,
      Reflexion, FrozenDynamics, Tree of Thoughts, ContextBudget, ResearchFlags), research/ascii_obs.c, and
      src/scaled_pit_maze.c. test_research 75/75: all 8 printed lines identical to pchie_research_test.
      test_scaled_pit_maze: the 16x16 + factory lines identical to the C++ --unit run.
    - harness/game_plug.c, plugs.c, skill_checks.c: test_harness_eval 57/57 (the full C++ count). Plug task digest
      dbf917742fca55d4 and skills digest 9e1c0a4689e35445 match the C++ in full (64 hex, plus the side heads).
    - src/mcp/mcp_stdio.c (McpStdioClient; POSIX + Win32; not in libpchie_c.a): test_mcp_stdio 26/26 (fake child).
    - Deferred: research ConstraintSolver / MazeAdvisor / OwnMapPlans; BudgetHarness (needs HeadlessMaze).
  - HeadlessMaze + gauntlet + injection + budget + ScaledPitMaze + Trace L1 (box, ~8:41-9:30 AM ET; REPORT section 16):
    - neml/neml.c (in-memory NEML; ledger I/O + SaveLock deferred: OS file lock, needs JD's ruling),
      maze/headless_maze.c, maze/gauntlet.c (GauntletChainTrace / InjectionChainAudit / DeterminismGauntlet),
      maze/prompt_injection.c, maze/budget_harness.c, trace/trace.c (Dividor, Multiplexor, SimTraceGrader, L1
      curriculum, draft key, L1 harness), nemo set_dispatcher hook.
    - Identical to the C++ tests on the tiny fixture: maze (+134-config dump), mirror_sim, determinism gauntlet,
      prompt injection, budget timeout, scaled pit maze (timings masked), trace grader, trace curriculum.
    - thread-gate gained maze, gauntlet, injection, budget, trace_l1. Makefile now tracks header deps (-MMD -MP).
    - Fingerprint 62cff6394b17d995.
  - RL contract layers (box, already on disk at 10:20 AM ET, verified 10:28): rl/rl_layers.c (LeafValueSource, BeliefState,
    CrutchAudit, Options, thin SymbolicPlanner + stub peer, LabelSchema, HashMoveRecord, DecisionTupleVerify).
    test_rl_contract stdout is byte-identical to pchie_rl_contract_test (112 lines, sha256 5a3764fb…5dcd).
  - RunCompare (box, 10:28-10:31 AM ET): rl/run_compare.c (parse [RLON] logs, judge_l1_separation, judge_l2_qbp,
    mem_path_under_scratch). test_rl_run_compare stdout is byte-identical to pchie_rl_run_compare_test (36 lines,
    sha256 57851a4a…e915; 23 passed, 0 failed). No threads, so no new thread-gate row.
  - StageBDoorMaze (box, 10:31-10:40 AM ET): src/trace/stageb_maze.c — the driver (HTN plan, official PUCT nav over
    the Stage B grid, door answers through StageBLogicDoor, Mirror-Sim, loop guard v2, TESLA/attest session).
    test_stageb_door --unit (68 lines, timings masked) is identical to pchie_stageb_door_test --unit, sha256
    79fd252a…e77f. Includes the unit driver: right-answers win path=40 steps=42, always-dividor stall 1/141,
    always-multiplexor stall 156/0.
  - Tesla/NEML OS file-lock ruling recorded (box, 10:42 AM ET; reversible, JD can overrule): no file lock. Each
    ledger file has one writer (the process that opens it for writing). Writes go to a temp file, fsync, then an
    atomic rename. Appends are a single write() with O_APPEND. A second writer is refused with a clear error
    instead of waiting. Output bytes must still match the C++. See locks-and-backends.md section 1.
  - Stage B real section (box, 10:42-10:47 AM ET): test_stageb_door wires pchie_sb_maze_run. Golden regenerated
    from build-orig/pchie_stageb_door_test --workers 8 with PCHIE_MODEL=c/build/tg/tiny.gguf (sha256
    16fddefeb818067e131f62da81b56fc4be09f7be0ad32b523973cb457017c1a1); /tmp/cppruns/*.tiny.txt were not used.
    82 lines, wall_clock_s masked, sha256 61545720…e7eb. Win path=40 steps=42 attempts=1/1, side_log
    9a116bd6…a8ec / fnv 0x94FB10A84E9CCF60, H_world 7587ad56…e5c1 / fnv 0xA5522298CE172A28. Core-test without
    a model skips the real section (stays green; C++ would FAIL). Fingerprint 7aa9ec1a4aff16a2.
  - Stage B MazeRl decide (box, 10:47-10:51 AM ET): Stage B MazeTraits (copy/legal/apply/goal/oracle_value,
    official_edges/pick, rl_obs_text, lg_key; no unsafe cells) and pchie_maze_rl_decide in drive_nav. Official
    runners never set rl; unit and tiny goldens unchanged. Fingerprint ff6644229066168b.
  - Stage B NEML tracker (box, 10:52-10:56 AM ET): pchie_neml_tracker_begin_g / step_g (grid ops: x, y, at_exit,
    open_moves + special). HeadlessMaze wrappers unchanged. Stage B commit_nav records the same four triggers;
    run_common fills neml_events/forks/dead_ends. write_receipt still stubbed (PCHIE_NEML_NOT_PORTED, receipt 0)
    when recording would run. Official goldens unchanged. Fingerprint 9a49067ab6d23764.
  - NEML ledger I/O + write_receipt (box, 10:56-11:17 AM ET): neml/neml_io.c (journal, store, exclusive writer
    claim, write_receipt, Snapshot::take, digest, memory_block, chat notes, inject gates, journal repair).
    HeadlessMaze and Stage B write a receipt at teardown when recording is on. test_neml is a CORE test: 75
    non-lock lines identical to the verified C++ no-model oracle; 6 lock lines are the refuse-instead-of-wait
    deviation (locks-and-backends.md). Makefile sets PCHIE_NEML=0 on model-test and thread-gate so official
    maze runs do not write the user ledger. Fingerprint c755d957657cd083.
  - ConstraintSolver, MazeAdvisor, OwnMapPlans (box, 11:19-11:37 AM ET): research/constraint.c (gate-door
    solver + SMT-LIB2, gated-graph BFS, pinned Z3 optional, OwnSight / build_own_graph / first_plan_act /
    own_map_tree) and research/maze_advisor.c (the six research layers as one IResearchAdvisor for the
    grid-maze decide loop; coordinator thread only; official runners never set an advisor). test_research
    113/113; all 22 printed lines identical to build-orig/pchie_research_test --unit (no --z3). Golden
    tests/golden/research_lines.txt extended from that C++ oracle. Thread-gate --workers path (Go-Explore
    fold + ToT) unchanged. Fingerprint 794e16b66974b12c.
  - Box tree is ahead of the workstation c-port commit (8aef168): these files are box-only until JD asks for a sync.
  - Close-out (box, 1:03–1:17 PM ET; REPORT section 29, FINAL.md, PORT_MAP.md):
    pchie_rl_l1l2_test --unit is byte-identical to build-orig (67/67). thread_pool uses static
    ranges and per-worker first-error slots; g4 attention first-error is the same pattern.
    ResearchAdvisor (MazeAdvisor) was already done. make test exit 0, make scan clean,
    thread-gate 15 rows unchanged. Fingerprint 05235092410c25fc. 66,272 C lines in the core;
    accel still 541 C and 1,843 of .cu.

## Pick up here
0. Checkpoint 9:33 AM ET: the batch was interrupted after REPORT section 16. Re-checked: make test exit 0, make scan
   clean, no half-written or zero-byte files, fingerprint 62cff6394b17d995. Resume at StageB* (item 2).
   Checkpoint 9:36 AM ET: StageB core (trace/stageb.c: grid, factory, oracle, key, grader, logic door, retry step)
   + test_stageb_door sections 1-4 (55 lines == C++). make test exit 0, scan clean, fingerprint db67c51454b6823d.
   Next: FailureTrace + TraceL1RetryHarness, then the RL engine (StageBDoorMaze needs rl/MazeL1).
   Checkpoint 9:43 AM ET: trace/retry.c (UntrustedText as a plain char*, FailureTrace, IdenticalRetryStop, WorldTabu,
   TraceL1RetryHarness) + test_retry; --dump == parity/retry_dump.cpp (b497d6cd…c85c, forked-trace path exercised),
   thread-gate row "retry". make test exit 0, scan clean, fingerprint 0a322287a17d8021. Next: the RL engine.
   Checkpoint 10:13 AM ET: RL engine core: rl/rl_core.c (RlCommon, RlSideChain, ForkScore, PlanMemory, UntrustedTokens)
   + rl/maze_rl.c (MazeRl/MazeL1 decide loop, traits as callbacks, b1_obs_text, HeadlessMaze hook) + test_maze_rl.
   Full dump == parity/maze_rl_dump.cpp (95 lines, 78073540…e47d, incl. model prior/value on tiny); make test runs the
   fast subset (83 lines), thread-gate row "maze_rl". make test exit 0, scan clean, fingerprint 4c4ca33d2ee80ffe.
   Note: C model-mode search ~4x slower than C++ (12 min vs 3.2 min for the full dump) - profile later.
   Checkpoint 10:20 AM ET (verified 10:28): RL contract layers (rl/rl_layers.c + test_rl_contract). 112 lines
   identical to pchie_rl_contract_test, sha256 5a3764fb…5dcd. make test already included this (CORE_TESTS + golden).
   Checkpoint 10:31 AM ET: RunCompare (rl/run_compare.c + test_rl_run_compare). 36 lines identical to
   pchie_rl_run_compare_test, sha256 57851a4a…e915. make test exit 0, scan clean, fingerprint 3c6c9f8773918d05.
   Thread-gate hashes unchanged (module does not thread). Next: StageBDoorMaze, then research ConstraintSolver /
   MazeAdvisor / OwnMapPlans.
   Checkpoint 10:40 AM ET: StageBDoorMaze driver + test_stageb_door --unit (68 lines, wall_clock_s masked) identical
   to pchie_stageb_door_test --unit, sha256 79fd252a…e77f. make test exit 0, scan clean, fingerprint a9632f7739b6dffe.
   Thread-gate hashes unchanged (unit driver is single-coordinator, no new row). Next: the real Little Nemo / tiny
   model section of test_stageb_door (pchie_sb_maze_run), then research ConstraintSolver, MazeAdvisor, OwnMapPlans.
   Checkpoint 10:47 AM ET: pchie_sb_maze_run wired; tiny.gguf golden self-regenerated from build-orig (not
   /tmp/cppruns/*.tiny.txt), sha256 61545720…e7eb, 82 lines, timings masked. Lock ruling recorded in
   locks-and-backends.md. make test exit 0, scan clean, fingerprint 7aa9ec1a4aff16a2. Thread-gate hashes unchanged
   (no new row; model-test pins --workers 8).
   Checkpoint 10:51 AM ET: Stage B MazeRl traits + decide wired. Official goldens unchanged. make test exit 0,
   scan clean, fingerprint ff6644229066168b. Thread-gate hashes unchanged. Next: Stage B NEML tracker and
   write_receipt for both mazes (no file lock, per the ruling), then research ConstraintSolver, MazeAdvisor,
   OwnMapPlans, then NCM leftovers, Tesla/NEML ledger I/O, anchoring.
   Checkpoint 10:56 AM ET: NEML GridTracker generalized and wired into Stage B. write_receipt still not ported
   (same stub as HeadlessMaze). make test exit 0, scan clean, fingerprint 9a49067ab6d23764. Thread-gate hashes
   unchanged. Next: write_receipt for both mazes under the no-lock ruling, then research ConstraintSolver,
   MazeAdvisor, OwnMapPlans, then NCM leftovers, Tesla/NEML ledger I/O, anchoring.
   Checkpoint 11:17 AM ET: NEML journal/store/write_receipt (no file lock), wired into HeadlessMaze and Stage B.
   test_neml CORE + goldens (non-lock lines == C++ no-model oracle; lock section adapted). make test exit 0,
   scan clean, fingerprint c755d957657cd083. Thread-gate hashes unchanged (15 rows, none new or changed).
   Next: research ConstraintSolver, MazeAdvisor, OwnMapPlans + the research test sections constraint_solver,
   maze_wiring, own_graph, plan_wiring. NEML ledger I/O and journal line-hash pinning are done; TeslaWatcher
   and the separate Anchoring module are still open.
   Checkpoint 11:37 AM ET: ConstraintSolver, MazeAdvisor, OwnMapPlans + research test sections
   (constraint_solver, maze_wiring, own_graph, plan_wiring). test_research 113/113; 22 printed lines
   identical to the C++ --unit oracle (no --z3). make test exit 0, scan clean, fingerprint 794e16b66974b12c.
   Thread-gate hashes unchanged (15 rows, none new or changed).
   Next: NCM leftovers, then TeslaWatcher and the separate Anchoring module, then the remaining tools.
   Vision is optional and comes last.
   Checkpoint 11:52 AM ET: NCM leftovers confirmed already ported (stale ledger row; no new NCM
   code). TeslaWatcher library + pchie_tesla_watcher tool + test_tesla_stream 71/71; stdout
   identical to the C++ oracle after masking the full-length timing line. make test exit 0,
   scan clean, fingerprint 2abb7037077b4699. Thread-gate hashes unchanged (15 rows, none new
   or changed). Next: the separate Anchoring module, then the remaining tools. Vision is
   optional and comes last.
   Checkpoint 12:24 PM ET: Anchoring (pchie_anchor, anchor_fs, test_anchor_unit 89/89,
   test_anchor_verifier 37/37). Unit stdout identical to build-orig after masking keygen_s=.
   Verifier [ANCHOR] lines and ANCHOR-VERIFIER summary identical to build-orig (37/37);
   thread-neutral seals/head/root identical after masking arrivals_out_of_canonical_order=;
   fingerprint generations identical. File-lock ruling same as NEML (no flock; exclusive
   claim; second writer refused with PCHIE_ANCHOR_BUSY; concurrent tests retry on busy).
   make test exit 0, scan clean, fingerprint 984c1cb8ca944a29. Thread-gate hashes
   unchanged (15 rows, none new or changed). Next: remaining tools (ternary_measure and
   leftovers; AtomicPool -> static ranges). Vision is optional and comes last.
   Checkpoint 12:44 PM ET: remaining tools. pchie_ternary_measure (AtomicPool replaced
   by static ranges, join in index order); tables byte-identical to build-orig all 4
   after masking timings. Leftovers: pchie_neml CLI, pchie_plug_server, pchie_research_tool,
   all byte-identical to build-orig on the compared sessions (usage, empty ledger,
   plug list/make/reset/step/grade, research verify/freeze including the frozen model
   file). pchie_lk_pilot skipped (WIN32 / LithoKraft only). No Python gym test added.
   make test exit 0, scan clean, fingerprint 7d2ce5586723af9b. Thread-gate hashes
   unchanged (15 rows, none new or changed). Next: vision (optional, last), then
   CUDA into c/accel/ with C fallbacks (last).
   Checkpoint 1:01 PM ET: vision PURE path + CUDA moved into c/accel/.
   test_visnav_pure 64/64, stdout identical to the 7227c05 visnav_pure_test oracle
   built on the box (build-orig has no visnav binary); extract golden (regions 4)
   identical to the Python extractor. pchie_lk_visnav skipped (WIN32 / LithoKraft).
   CUDA is an optional module under c/accel/cuda/ with C fallbacks in the core.
   make test (CUDA=0) exit 0, make scan clean, also make CUDA=1 BUILD=build-cuda
   compile + scan (compile-only; no GPU). Fingerprint 99874d66b423b3d1 (find set
   now includes accel; the previously pinned set, excluding accel, is
   5b709e42cfae64b3). Thread-gate hashes unchanged (15 rows, none new or changed).
   Next: pchie_rl_l1l2_test; thread_pool static-range / first-error slot fixes;
   official-token 98/98 deferred.
   Checkpoint 1:17 PM ET: close-out. pchie_rl_l1l2_test --unit 67/67, stdout
   identical to build-orig/pchie_rl_l1l2_test --unit. thread_pool static ranges
   and first-error slots; g4 attention first-error slots (lowest index wins).
   ResearchAdvisor (MazeAdvisor) confirmed already ported; no new work.
   Close-out audit: no mutex / pthread_mutex / flock / C++ / Python in the core.
   Every C++ test and tool is in c/notes/PORT_MAP.md (ported / not ported with a
   reason / deferred). Short summary for JD in c/notes/FINAL.md. make test
   (CUDA=0) exit 0, make scan clean. Fingerprint 05235092410c25fc (find set
   includes accel; the set excluding accel is 3c7b0d315a3693ab). Thread-gate
   hashes unchanged (15 rows, none new or changed). Official-token 98/98 still
   deferred. A few standalone C++ tests have no dedicated C test file (see
   PORT_MAP). Syncing the box tree to the workstation needs JD's go.
1. The workstation make test + thread gate (WSL) was stopped by JD: treat it as DENIED. Don't run it, or touch the
   workstation at all, until the user says JD asked for it. The copied tarballs stay where they are. If he asks:
   `wsl -e bash -c 'cd the workstation C port (WSL path) && nice -n 19 taskset -c 0,1 make -j2 BUILD=build-1129 MJ_HEMI=none PJ_TMP=/tmp/pchie-peachy-1129 test'`
   Expected hashes at 1/4/8 threads are in REPORT section 16 (latest).
2. Next, in order:
   - StageB* core, FailureTrace, TraceL1RetryHarness, RL engine core and contract layers, RunCompare,
     StageBDoorMaze unit driver, pchie_sb_maze_run real section (tiny.gguf golden self-regenerated), MazeRl
     decide for Stage B, the NEML tracker on both grids, write_receipt for HeadlessMaze and Stage B, and NEML
     ledger I/O (journal/store/Snapshot::take/chat/inject/repair, no file lock; see locks-and-backends.md): DONE.
   - research ConstraintSolver, MazeAdvisor, OwnMapPlans + the research test sections constraint_solver,
     maze_wiring, own_graph, plan_wiring: DONE (REPORT section 23). MazeAdvisor is the IResearchAdvisor
     implementation (the vtable hook was already in maze_rl).
   - NCM leftovers: already DONE (NcmConcept, NcmCandidateGenerator, NcmMethodBinder, NcmSpanTrie
     in ncm.c; NcmSpanProposer as pchie_ncm_span_propose in pch_stack; test_ncm_candidate and
     test_ncm_join). The 11:37 "next" row was stale.
   - TeslaWatcher + tesla stream test + pchie_tesla_watcher tool: DONE (REPORT section 24).
   - Anchoring (pchie_anchor, anchor_fs, unit + verifier): DONE (REPORT section 25).
   - remaining tools (ternary_measure and leftovers; AtomicPool -> static ranges):
     DONE (REPORT section 26). pchie_lk_pilot skipped (WIN32 / LithoKraft only).
   - vision (optional): DONE (REPORT section 27). PURE 64/64 identical to the
     7227c05 visnav_pure_test oracle built on the box. pchie_lk_visnav skipped
     (WIN32 / LithoKraft only).
   - Move CUDA into c/accel/ with C fallbacks: DONE (REPORT section 28). Core
     builds and thread-gates with CUDA=0; CUDA=1 is compile-only on this box.
   - RL engine remaining: tests/rl/pchie_rl_l1l2_test: DONE (REPORT section 29). `--unit`
     is byte-identical to build-orig (67/67). `--maze` / `--bench` / `--seed-mem` need
     Little Nemo and were not run on the box. loop_guard library is in the core and
     used by maze / Stage B; the standalone pchie_loop_guard_test is deferred (PORT_MAP).
     MazeL1 / PlanMemory / ForkScore / RlCommon / RlSideChain / UntrustedTokens / ResearchAdvisor (MazeAdvisor): DONE.
   - Tesla/NEML file-lock ruling is recorded (reversible) and the I/O is ported under it: no lock; exclusive
     writer claim (O_CREAT|O_EXCL, no wait); temp+fsync+rename; O_APPEND appends; refuse a second writer with
     PCHIE_NEML_BUSY. A stale claim file after a crash refuses until it is removed (documented caveat; JD can
     overrule). TeslaWatcher is done (REPORT section 24). Anchoring is done (REPORT section 25). NEML
     journal line hashes for --verify/--expect style pinning are on pchie_neml_loaded; the pchie_neml CLI
     is done (REPORT section 26).
   - Then: vision and the c/accel/ CUDA move: DONE (REPORT sections 27 and 28).
   Each one comes with its original tests, and each module that threads joins the thread-gate.
3. Small determinism fixes from the inventory: DONE (REPORT section 29).
   - thread_pool: dynamic claim -> static ranges.
   - g4_model and thread_pool: the first-error CAS -> per-worker slots, report the lowest index.
4. Later, needs JD's go: GPU/E4B runs (WORKSTATION_RUNS.md), launchers keep/drop, gym adapter drop.
5. Parked: Mjolnir (next week); HandshakeOS kernel integration (Cortana).

## Rules
- Pure C11 (assembly OK; no C++/Python/CUDA in the core; CUDA only in the optional acceleration module, c/accel/).
- Zero mutex. Hash-identical to the C++ and across 1/4/8 threads.
- Human-looking names and commits.
- Stay out of the local consortium tree (read-only source for the sync), nanoquant-queue and mjolnir dirs. The models directory is read-only.
- pchie_nanoquant.exe is never touched.

## 30. NanoQuant removed (2026-11-29, 3:00 PM ET)

NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE. CUDA acceleration (G4, ternary) stays with C fallbacks.

The NanoQuant factorizer, reconstruct path, CLI, idle runner, CUDA hook, `CUDA_NQ` option, tests, goldens and fuzz drivers were deleted. Shared helpers stay. The thread gate drops the `nq_dump` row (14 rows); every other hash is unchanged. gcc 13 format-truncation and unused-result warnings in `anchor_cli.c` and `neml_io.c` are fixed in the source.
