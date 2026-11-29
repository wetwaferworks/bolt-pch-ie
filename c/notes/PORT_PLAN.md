# Bolt PCHIE → pure C11: port plan

Brief (relayed from JD, Nov 21 02:21 ET): convert bolt-pch-ie to 100% C11, with no C++, CUDA or Python.
Credit Cortana as the original implementer and JD for the architecture. Neon's 4 UML PNGs are the reference.

## Rules
- Never rebuild, rename, move or overwrite `pchie_nanoquant.exe` or anything it loads. The C build uses new names (`pchie_c*`).
- TheWorkstation: read-only inspection and copying files off it only. No builds, runs or GPU use there, and no writes in this phase.
- All work happens on the box under `/workspace/scratch/pchie-c/`, in one working tree. No commits, branches, pushes or new repos.
- Engine style: mutex-free (no pthread mutex/cond/sem in our objects), deterministic, hash-checked. Every existing output
  and golden stays bit-identical, and any intended difference is listed as old → new with its cause.
- Neutral names only (bad/spoof/violation). No Python anywhere, including the build and tests.

## Method
1. Export the source with `git archive` at the public main commit (`src-orig/`). Build the original CPU-only (`build-orig/`) as the oracle.
2. Port module by module. Where the original is already C, carry it over with only a POSIX/GNU prelude.
3. For each module, compare against the oracle:
   - a dump harness written in C, linked unchanged against the original library and against the port, with byte-compared output;
   - the CLI run on synthetic fixtures generated in C, comparing every output file and stdout, masking only wall-clock timings;
   - the original C++ tests ported check for check, with the same pass counts;
   - the fuzz drivers given the same MT19937-64 streams, so the parse counts must match.
4. Put real-model and GPU work behind a C backend ops table, and test the driver with a synthetic CPU backend.
5. Check the Windows build with mingw-w64 and run its tests under wine.
6. Scans: no forbidden extensions, `nm` shows no mutex/cond/sem symbols, no disallowed words (JD's naming rule), and ASan/UBSan runs are clean.

## Phases
| # | phase | status |
|---|---|---|
| 1 | hemispheres core: MJHEMI2, verdicts, worlds, spawn, ternary folder, SHA-256 | done |
| 2 | hemispheres driver: Classroom, swap, mj_hemi gate, CLI, synthetic backend, e2e with the real mj_hemi | done |
| 3 | NanoQuant factorizer, reconstruction, CLI, idle runner, and their tests | done |
| 4 | ternary convert/pack (already C), fuzz drivers, the `pchie_c` multiplexer, Windows build | done |
| 5 | Gemma4 runtime in C (GGUF Q4_K, det math, KV), as a real backend for the hemispheres | next (needs a GPU-path decision) |
| 6 | GPU path, once JD decides between C with a vendor API and CPU-only | open |
| 7 | the rest of pchie_core (research, harness, RL, MCTS/HTN/NCM, anchoring, vision), with their tests ported to C | later |
| 8 | Peachy (already C) brought in; the scripts become C tools or are dropped | later |
| 9 | a parity run on the GPU lane against the live exe's outputs, with JD's go | later |

## Phase 2 authorization and checkpoint (Nov 21, 07:03–07:36 ET)

This supersedes the earlier no-CUDA decision: JD authorized C11 CPU plus an OPTIONAL CUDA C-style
kernel backend. `make CUDA=0` stays C-only; `make CUDA=1` includes one `.cu`, with C host orchestration
and an extern-C device wrapper interface. No handwritten C++ or Python in the implementation.
Nothing may be run on or written to TheWorkstation; placement is unanswered. The stopped live
`pchie_nanoquant.exe` and its loaded files remain untouchable. No commits or pushes.

Order and status:
1. Gemma4/GGUF runtime: C CPU parity proven on the tiny synthetic model; optional CUDA compiled with
   nvcc 13, device execution unverified. The C CUDA gate is ported and its comparison code self-tested;
   real hemispheres backend hookup, lane-partition host tests and workstation command sheet remain.
2. Peachy: already C11 upstream, 14/14 standalone tests pass; still needs integration into `c/`.
3. Remaining C++ core and all corresponding tests: not yet ported; keep explicit inventory.
4. Scripts and launchers as C tools: pending; propose removals explicitly, never silently drop them.
5. Full validation/report after the batch: CPU hashes, CUDA compile/execution status, differences,
   exact file/line accounting, remaining items, disk, and unexecuted E4B/CUDA commands for JD.

REPORT.md section 10 distinguishes verified CPU/toolchain facts from unverified GPU and unfinished
full-repository work. Do not describe this checkpoint as the completed Phase 2 port.
