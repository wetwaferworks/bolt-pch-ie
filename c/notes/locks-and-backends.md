# Locks, threads and backends - inventory (2026-11-29; thread_pool / g4 first-error closed 1:17 PM ET)

Reference: src-orig = bolt-pch-ie main 7227c05 (stale; re-run this scan on the synced main once it's pinned).
C port: c/ on the box. Scan: rg over both trees for mutex/condition_variable/lock_guard/unique_lock/CRITICAL_SECTION/
SRWLOCK/pthread_mutex|cond|rwlock|spin/sem_/omp critical/omp_set_lock/atomic_flag, then every std::atomic, std::thread,
_beginthreadex/thrd_create/pthread_create and #pragma omp site. `make scan` (nm, no pthread mutex/cond/sem symbols) passes.

## 1. Locks

**Neither tree has a mutex, critical section, condition variable, std::lock, rwlock, semaphore or spinlock used as
a lock.** What the scan does turn up is below. None of these is mutual exclusion around shared state.

### Not locks: process and thread waits (C++ reference)
| Site | What it is | C port |
|---|---|---|
| tools/pchie_nq_idle.cpp:136,147,150 | WaitForSingleObject on a child process | idle runner: waitpid / WaitForSingleObject on a child, same |
| src/hemispheres/Spawn.cpp:101 | waits for a spawned hemisphere process | src/hemi_spawn.c, same |
| include/pchie/McpStdioClient.h:201-202 | waits for the MCP child process | src/mcp/mcp_stdio.c: POSIX waitpid (WNOHANG poll during the grace period, then a blocking reap after SIGKILL) / WaitForSingleObject, same order; no lock |
| tests/pchie_tesla_stream_test.cpp:195 | test waits for a child | ported (test_tesla_stream.c, waitpid / WaitForSingleObject on the watcher child) |
| peachy/src/pj_platform_win.c:316-360 | Peachy's process wait (already C) | same file |
| std::thread::join everywhere | fork/join edge | thrd_join / WaitForSingleObject on a thread |

### Busy waits that act as a join barrier (not mutual exclusion)
| C++ | C port | Note | Proposal |
|---|---|---|---|
| src/pchie_gemma4.cpp:75-150: `gen` fork counter, `remaining` join counter, pause -> yield -> 50 us sleep idle loop | c/src/runtime/thread_pool.c:73-85 (worker idle), 168-175 (join spin) | A fork/join barrier. Nobody holds anything across a wait. | Keep. It is a single-producer generation counter plus a countdown, the lock-free form we want. |

### Atomics, one by one
| C++ | C port | Use | Can order change results? | Proposal |
|---|---|---|---|---|
| pchie_gemma4.cpp:92 `next` (fetch_add work claim) | thread_pool.c (static ranges) | dynamic claim of item i | No: item i writes only slot i. Which thread ran i doesn't matter. | DONE (2026-11-29 1:17 PM ET): static ranges, worker t of n owns [count*t/n, count*(t+1)/n), same split as join.c. |
| pchie_gemma4.cpp:99 `failed` | thread_pool.c (fail_at slots) | first failure stops the rest | Only on failure, and then the output is discarded. | DONE (2026-11-29 1:17 PM ET): per-worker fail_at slots; after the join, pchie_thread_pool_first_error is the lowest failing item index (or -1). Each worker stops at the first false in its own range. |
| (none in C++; std::string err) | g4_model.c (err_at[bh] slots) | first error message wins | The error *text* can depend on timing, not the result. | DONE (2026-11-29 1:17 PM ET): per-item err_at slots; after a failed parallel_for, the lowest index's message wins. No compare_exchange in this file. |
| StrictStandInGate.h:74-75 reject_count, last_reject_token | core/gate.c:41-52 | diagnostic counters, relaxed | No: never hashed. `last_reject_token` can differ under threads. | Keep (C11 relaxed atomics). If last_reject_token ever has to be stable, use per-thread slots joined in index order. |
| pchie_cuda.cu:293, 401 copy_failed | runtime/g4_cuda_backend.c:181, 400, 470, 503 | OR-flag from the CUDA host callback | No: it's a sticky OR. | Keep. |
| pchie_ternary.cpp:456-457 g_hw_tier_plus1 | ternary_core/ternary.c:540-543 | idempotent CPU-tier cache | No: every writer stores the same value. | Keep; or compute once at init and pass it down (single owner). |
| pchie_ternary_convert_cuda.cu:94 g_busy | cuda/pchie_ternary_cuda_busy.c:15-18 | try-flag: a second fit is refused, never waits | No, but it is global state. It's the closest thing to a lock in either tree. | Single owner: the caller owns one device context and passes it in, so there's no global. This lives in the CUDA module and is optional. |
| tools/pchie_ternary_measure.cpp:401 AtomicPool `next` | not ported | dynamic claim (measurement tool) | No if fn(i) writes only slot i | Port onto the static-range dispatcher. |
| pchie_rollout.cpp:60-69, JoinJobDispatcher.h:34 | core/join.c:107-110 | static ranges + join | No | Already the target pattern. |
| pchie_nanoquant.cpp:151 `omp parallel for schedule(static)` | nanoquant/pchie_nanoquant.c:155 | per-tile GEMM, no reduction | No: each tile owns its rows, and each dot product is serial. | Keep. OPENMP=0 gives the same bytes. Optional: move it onto the C dispatcher so OpenMP isn't needed. |
| DeterministicJoin.h (13 hits) | core/join.c:35-56 | filled[] flags, duplicate/out-of-range flags | No: fixed slots, folded in index order. | Already the target pattern. |

### OS file lock in the C++ NEML ledger — ruling (2026-11-29, logged as reversible; JD can overrule)
| C++ | What it is | C port |
|---|---|---|
| include/pchie/neml (SaveLock): flock(LOCK_EX) on POSIX, _locking byte lock on Windows, around the episodic store / journal / receipt writes | An inter-process advisory file lock. It is not a thread mutex, but it is a lock. | **Deviation: no file lock (option b).** Under JD's zero-mutex rule, the C port does not use SaveLock or any other file lock. Each ledger file has one writer: the process that opens it for writing. Writes go to a temp file, fsync, then an atomic rename onto the destination. Appends are a single write() with O_APPEND. If a second writer is detected, the call refuses with a clear error instead of waiting. Output bytes must still match the C++ ledger format. This is recorded so JD can overrule it. The in-memory NEML is already ported (neml/neml.c); journal / store / write_receipt / Snapshot::take are ported under this rule (`PCHIE_NEML_BUSY`). |
| anchoring ExclusiveFileLock (pchie_anchor_fs.cpp): blocking flock / LockFileEx around one-time HBS leaf reservation and durable key/log writes | Same class of inter-process advisory file lock as NEML SaveLock. | **Same ruling as NEML (reversible).** No flock. Exclusive writer claim (`O_CREAT|O_EXCL`, no wait); temp+fsync+rename; `O_APPEND` appends; a second writer is refused with `PCHIE_ANCHOR_BUSY`. A stale claim file after a crash refuses until it is removed (documented caveat; JD can overrule). Concurrent unit/verifier checks retry on busy in the test only, so the 32-signature and 24+1-emit check texts still match C++. |

### Dispatcher hook (NemotronModel::set_dispatcher)
pchie_nemo_set_dispatcher(m, pool) borrows a fixed-range pool for the forward (pchie_join_dispatcher_new(w), 1-16
workers). It is the same static-range pool as the model's own pool, with no lock and no atomic claim. The gauntlet
swaps it per row, and its rows are hash-identical at 1, 2, 4, 8 and 16 workers.

Thread-count proof: the new `make thread-gate` (part of `make test`) runs g4_dump, g4 generate, the NanoQuant dump
(OMP_NUM_THREADS) and the hemisphere probe at 1, 4 and 8 threads, and requires identical hashes.

## 2. CUDA and C++ in the core

### C port today
- **C++: none.** Every source under c/src and c/tools is C11. The only C++ dependency is `-lstdc++` on the CUDA=1
  link line, for nvcc's host stubs. It is gone with CUDA=0, which is the default.
- **Python: none** in the build or the tests. The two original Python scripts are now C tools.
- **CUDA (optional module, CUDA=0 by default):**
  - c/src/cuda/pchie_g4_cuda.cu 366, pchie_nanoquant_cuda.cu 1239, pchie_ternary_convert_cuda.cu 238 (C-style .cu)
  - pchie_ternary_cuda_busy.c 18, g4_cuda_stub.c 85 (the CUDA=0 stub)
  - The host side lives outside src/cuda: src/runtime/g4_cuda_backend.c 552 lines.
  - `#ifdef` touchpoints in core files: g4_backend.c (6), g4_hemi_backend.c (2), nanoquant.c (11), nanoquant_recon.c (3), ternary_convert.c (1), ternary_convert_nocuda.c (6).
- **JD's ruling (2026-11-29 7:58 AM ET, relayed by Cortana):** "We do CUDA acceleration where possible, but we also have
  fallback methods in C for those without Nvidia cards." So CUDA becomes an optional acceleration module in its own
  top-level folder, `c/accel/`, outside the core.
  - The pure-C core must build and run on a machine with no Nvidia card and no CUDA toolkit.
  - On its own, the core must stay hash-identical to the reference.
  - Every CUDA path keeps a C fallback.
  - The refactor stays last.
- **Refactor (done 2026-11-29 1:01 PM ET, REPORT section 28):**
  - Moved the `.cu` sources, `g4_cuda_backend.c`, and the ternary busy flag into `c/accel/cuda/`. The C stubs stay in the core (`src/runtime/g4_cuda_stub.c`, `pchie_ternary_convert_nocuda.c`, `pchie_nanoquant_cuda_stub.c`). Shape limits stay in `src/runtime/cuda_limits.c`.
  - The core talks to CUDA through `pchie_g4_backend_ops` (`"c"` or `"cuda"`) and the plain C `pchie_cu_*` ABI. The stub fills the table in a C-only build; the accel module fills it when `CUDA=1`.
  - NanoQuant `#ifdef PCHIE_NANOQUANT_CUDA` is replaced by `pchie_nq_cuda_factorize_hook` (NULL in the core).
  - The core never includes an accel header. The C fallback is the default, and dropping acceleration is `rm -r c/accel` with no core edits.
  - The fallback gate: the CPU-only build's goldens and the 1/4/8 thread gate pass on this machine with no CUDA. CUDA=1 is compile-only here (no GPU). Bit-identity deviations are in REPORT section 28 and `c/accel/README.md`.

### C++ reference (what is left to port)
| Area | Lines (h+cpp) | Core or optional |
|---|---|---|
| CUDA .cu (cuda, nanoquant_cuda, ternary_convert_cuda) + vision/cuda | 1961 + 64 | optional backend |
| vision (vision/, 2 files) | 1282 | optional module |
| everything else in src/include/tools/anchoring/fuzz | see plan | core |

## 3. Remaining work (ledger order)
Approximate C++ lines still to port. Tests count separately: tests/ is 18,335 lines, ported module by module with
each module's own tests.

| # | Module | C++ lines | Notes |
|---|---|---|---|
| 1 | MiniJson | 475 + 205 test | **DONE today** (box). The 45 checks diff identical to the C++ test. 200k-input differential fuzz shows 0 diffs, memory edges included. |
| 2 | High-level MCTS (pchie_mcts.cpp, MctsSearch.h, rollout) | ~370 | **DONE 2026-11-29** (box). core/spine.c, core/mcts.c, runtime/nemo_model.c. test_spine and test_mcts_search identical to the C++ tests (tiny fixture at 1/4/8 threads); mcts_search + rollouts in thread-gate. |
| 3 | Harness (src/harness 1056 + include/harness 364 + McpStdioClient/BudgetHarness) | ~1,600 | **DONE except BudgetHarness, 2026-11-29** (box). Transcript/Task/Eval/SideLog/Digest (harness_core.c, eval.c); GamePlug + Plugs + SkillChecks (game_plug.c, plugs.c, skill_checks.c): 57/57 = the full pchie_harness_test --unit count; plug task digest dbf917742fca55d4… and skills 9e1c0a4689e35445… identical to C++ in full (64 hex + side heads, parity/harness_digest_dump.cpp); plug/skills digests in thread-gate. McpStdioClient: src/mcp/mcp_stdio.c (POSIX + Win32, outside libpchie_c.a like the C++), test_mcp_stdio 26/26 against a fake child. BudgetHarness **DONE 2026-11-29** (maze/budget_harness.c, identical to pchie_budget_timeout_test). |
| 4 | Research (src/research 2157 + include/research 1076) + ScaledPitMaze 356 | ~3,230 | **DONE 2026-11-29** (box). SelfObservation, ExperienceMap, GoExplore, StepScorer, Reflexion, FrozenDynamics, TreeOfThoughts (dispatcher, slot per job), ContextBudget, ResearchFlags, AsciiObservation, ScaledPitMaze, ConstraintSolver, MazeAdvisor (IResearchAdvisor), OwnMapPlans. test_research 113/113, all 22 printed lines identical to pchie_research_test --unit (no --z3); Go-Explore 64-maze fold + ToT in thread-gate (hash unchanged). ScaledPitMaze cells identical on 11 seeds. Trace L1 and StageB* already done (REPORT 16–22). Pinned Z3 is optional and off in default make test. |
| 5 | RL engine (include/rl 2955 + src/rl 483) | ~3,440 | DeterministicJoin users go to core/join.c |
| 6 | NCM (NcmSpanTrie etc.) | ~300 | **DONE** (already in ncm.c / pch_stack; REPORT section 24). |
| 7 | Tesla/NEML (include/neml 1293 + Tesla* ~690) | ~2,000 | **DONE** (REPORT sections 22 and 24). Ledger I/O under the section 1 no-lock ruling (`PCHIE_NEML_BUSY`). TeslaWatcher + test_tesla_stream 71/71. |
| 8 | Anchoring (src 830 + tests 377) | 1,207 | **DONE 2026-11-29 12:24 PM ET** (box, REPORT section 25). pchie_anchor + anchor_fs; test_anchor_unit 89/89; test_anchor_verifier 37/37, [ANCHOR] lines identical to build-orig. Same no-flock ruling as NEML (`PCHIE_ANCHOR_BUSY`). |
| 9 | Vision (optional) | 1,282 + 64 cu | **DONE 2026-11-29 1:01 PM ET** (box, REPORT section 27). PURE path 64/64 identical to the 7227c05 visnav_pure_test oracle built on the box (`build-orig` has no visnav binary). `pchie_lk_visnav` skipped (WIN32 / LithoKraft). `CudaNemotronModel.h` not ported (C++ Scratch adapter; section 28). |
| 10 | ternary_measure + remaining tools | tools ported; lk_pilot skipped (WIN32) | **DONE 2026-11-29 12:44 PM ET** (box, REPORT section 26). AtomicPool -> static ranges. Measure tables identical to build-orig after timing mask. pchie_neml, pchie_plug_server, pchie_research_tool identical to build-orig on the compared sessions. |
| 11 | Move CUDA into c/accel/ (section 2), last | ~2,400 moved | **DONE 2026-11-29 1:01 PM ET** (box, REPORT section 28). Optional module in `c/accel/cuda/` with C fallbacks. Core + thread-gate pass with CUDA=0. CUDA=1 is compile-only on this box. Plain C ABI; no host mutexes. Bit-identity deviations are listed in section 28, not hidden. |
| gate | thread-count hash gate 1/4/8 | - | **in make test now.** Covers g4, generate, nq, mcts, rollouts, harness, research, maze, gauntlet, injection, budget, trace L1, hemi probe. Extend it to RL and ternary convert. |
