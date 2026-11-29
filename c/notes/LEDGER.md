# PCHIE-C pickup ledger - updated 2026-11-29 ~8:05 AM ET (Mr Data)

## Where things are
- Box working tree: /workspace/scratch/pchie-c/ (c/ = the port; notes in c/notes; src-orig/ = C++ reference 7227c05).
- TheWorkstation: D:\scratch\pchie-c is now a git repo.
  - main = 7227c05, the consortium bolt-pch-ie main, fetched into refs/remotes/consortium/main. No remote configured.
  - c-port = main plus one local commit, "Start pure C port of the harness", which adds c/ (216 files).
  - Layout: upstream at the root; the whole port under c/. Nov 21 leftovers are in nov21-leftovers\ (excluded locally).
  - Details: workstation-sync.md.
- Parity reference: 7227c05. Still consortium main HEAD as of 2026-11-29 (JD checked). Ignore bolt-pch-ie-public and -release.
- Reading folder for JD: C:\Users\jdwetwork\OneDrive\Desktop\PCHIE Pure C Port.
- No commits or pushes. Push only on JD's own go.

## Placement decisions (Cortana, 2026-11-29 7:48)
- Sync D:\scratch\pchie-c from consortium bolt-pch-ie main (read-only source). Keep the old port work on local branch c-port-nov21. No push.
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

## Pick up here
1. The workstation make test + thread gate (WSL) was interrupted by the user at ~4 s and not retried. Run it only
   when JD says so:
   `wsl -e bash -c 'cd /mnt/d/scratch/pchie-c/c && nice -n 19 taskset -c 0,1 make -j2 BUILD=build-1129 MJ_HEMI=none PJ_TMP=/tmp/pchie-peachy-1129 test'`
   Expected hashes at 1/4/8 threads are in REPORT section 12.
2. Remaining order: high-level MCTS -> harness (uses MiniJson) -> research -> RL engine -> NCM -> Tesla/NEML ->
   anchoring -> vision (optional) -> ternary_measure and the remaining tools -> move CUDA into c/accel/ with C fallbacks (last).
   Each one comes with its original tests, and each module that threads joins the thread-gate.
3. Small determinism fixes from the inventory:
   - thread_pool: dynamic claim -> static ranges.
   - g4_model and thread_pool: the first-error CAS -> per-worker slots, report the lowest index.
4. Later, needs JD's go: GPU/E4B runs (WORKSTATION_RUNS.md), launchers keep/drop, gym adapter drop.
5. Parked: Mjolnir (next week); HandshakeOS kernel integration (Cortana).

## Rules
- Pure C11 (assembly OK; no C++/Python/CUDA in the core; CUDA only in the optional acceleration module, c/accel/ after the refactor, src/cuda today).
- Zero mutex. Hash-identical to the C++ and across 1/4/8 threads.
- Human-looking names and commits.
- Stay out of .aaa.www.inc (read-only source for the sync), nanoquant-queue and mjolnir dirs. D:\models is read-only.
- pchie_nanoquant.exe is never touched.
