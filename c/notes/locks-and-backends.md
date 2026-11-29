# Locks, threads and backends - inventory (2026-11-29)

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
| include/pchie/McpStdioClient.h:201-202 | waits for the MCP child process | not ported yet (harness) |
| tests/pchie_tesla_stream_test.cpp:195 | test waits for a child | not ported yet |
| peachy/src/pj_platform_win.c:316-360 | Peachy's process wait (already C) | same file |
| std::thread::join everywhere | fork/join edge | thrd_join / WaitForSingleObject on a thread |

### Busy waits that act as a join barrier (not mutual exclusion)
| C++ | C port | Note | Proposal |
|---|---|---|---|
| src/pchie_gemma4.cpp:75-150: `gen` fork counter, `remaining` join counter, pause -> yield -> 50 us sleep idle loop | c/src/runtime/thread_pool.c:73-85 (worker idle), 168-175 (join spin) | A fork/join barrier. Nobody holds anything across a wait. | Keep. It is a single-producer generation counter plus a countdown, the lock-free form we want. |

### Atomics, one by one
| C++ | C port | Use | Can order change results? | Proposal |
|---|---|---|---|---|
| pchie_gemma4.cpp:92 `next` (fetch_add work claim) | thread_pool.c:60 | dynamic claim of item i | No: item i writes only slot i. Which thread ran i doesn't matter. | Switch to static ranges (item i -> worker i*W/N, the way join.c and ternary_convert_util.c already split). That makes the schedule itself deterministic. Small change; keep fetch_add as an option only if profiling wants it. |
| pchie_gemma4.cpp:99 `failed` | thread_pool.c:61-64 | first failure stops the rest | Only on failure, and then the output is discarded. | Per-worker failure slots, OR'd in index order after the join; report the lowest failing item. |
| (none in C++; std::string err) | g4_model.c:703, 775 `J->err` CAS | first error message wins | The error *text* can depend on timing, not the result. | Per-worker error slots; after the join, report the lowest item index. Deterministic error text. |
| StrictStandInGate.h:74-75 reject_count, last_reject_token | core/gate.c:41-52 | diagnostic counters, relaxed | No: never hashed. `last_reject_token` can differ under threads. | Keep (C11 relaxed atomics). If last_reject_token ever has to be stable, use per-thread slots joined in index order. |
| pchie_cuda.cu:293, 401 copy_failed | runtime/g4_cuda_backend.c:181, 400, 470, 503 | OR-flag from the CUDA host callback | No: it's a sticky OR. | Keep. |
| pchie_ternary.cpp:456-457 g_hw_tier_plus1 | ternary_core/ternary.c:540-543 | idempotent CPU-tier cache | No: every writer stores the same value. | Keep; or compute once at init and pass it down (single owner). |
| pchie_ternary_convert_cuda.cu:94 g_busy | cuda/pchie_ternary_cuda_busy.c:15-18 | try-flag: a second fit is refused, never waits | No, but it is global state. It's the closest thing to a lock in either tree. | Single owner: the caller owns one device context and passes it in, so there's no global. This lives in the CUDA module and is optional. |
| tools/pchie_ternary_measure.cpp:401 AtomicPool `next` | not ported | dynamic claim (measurement tool) | No if fn(i) writes only slot i | Port onto the static-range dispatcher. |
| pchie_rollout.cpp:60-69, JoinJobDispatcher.h:34 | core/join.c:107-110 | static ranges + join | No | Already the target pattern. |
| pchie_nanoquant.cpp:151 `omp parallel for schedule(static)` | nanoquant/pchie_nanoquant.c:155 | per-tile GEMM, no reduction | No: each tile owns its rows, and each dot product is serial. | Keep. OPENMP=0 gives the same bytes. Optional: move it onto the C dispatcher so OpenMP isn't needed. |
| DeterministicJoin.h (13 hits) | core/join.c:35-56 | filled[] flags, duplicate/out-of-range flags | No: fixed slots, folded in index order. | Already the target pattern. |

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
- **Refactor plan (into c/accel/):**
  - Move src/cuda/* and src/runtime/g4_cuda_backend.c into c/accel/cuda/.
  - Make the core talk to it through one backend table (`g4_backend_ops`), filled in by either the stub or the CUDA module.
  - Replace the nanoquant `#ifdef PCHIE_NANOQUANT_CUDA` blocks with one hook pointer.
  - Result: the core never includes an accel header. The C fallback is the default, and dropping acceleration is `rm -r c/accel` with no core edits.
  - The fallback gate: the CPU-only build's goldens and the 1/4/8 thread gate must pass on a machine with no CUDA.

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
| 2 | High-level MCTS (pchie_mcts.cpp, MctsSearch.h, rollout) | ~370 | The PUCT core is already in core/search.c. |
| 3 | Harness (src/harness 1056 + include/harness 364 + McpStdioClient/BudgetHarness) | ~1,600 | Uses MiniJson. The MCP child process goes on hemi_spawn-style process code. |
| 4 | Research (src/research 2157 + include/research 1076) | ~3,230 | serial |
| 5 | RL engine (include/rl 2955 + src/rl 483) | ~3,440 | DeterministicJoin users go to core/join.c |
| 6 | NCM (NcmSpanTrie etc.) | ~300 | |
| 7 | Tesla/NEML (include/neml 1293 + Tesla* ~690) | ~2,000 | |
| 8 | Anchoring (src 830 + tests 377) | 1,207 | |
| 9 | Vision (optional) | 1,282 + 64 cu | |
| 10 | ternary_measure + remaining tools | ~3,050 in tools/ minus the ones already ported | AtomicPool -> static ranges |
| 11 | Move CUDA into c/accel/ (section 2), last | ~2,400 moved | JD ruled 11-29: optional acceleration, C fallback always |
| gate | thread-count hash gate 1/4/8 | - | **in make test now.** Extend it to each module that threads (RL, harness eval samples, ternary convert). |
