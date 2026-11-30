# Bolt PCHIE C port — notes for JD

Sunday, November 29, 2026, 3:00 PM ET (America/New_York).

NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE. CUDA acceleration (G4, ternary) stays with C fallbacks.

The factorizer, reconstruct path, CLI, idle runner, NanoQuant CUDA hook, `CUDA_NQ` option, and the NanoQuant tests, goldens and fuzz drivers are gone. Shared helpers such as `pc_math` stay. The thread gate no longer has an `nq_dump` row (14 rows). Every other hash is unchanged. gcc 13 `-Werror` format-truncation and unused-result warnings in `anchor_cli.c` and `neml_io.c` are fixed in the source, not with warning flags. Success-path output is unchanged.

The 1:17 PM ET close-out is kept below for the record. Line counts and the fingerprint in that section are from before this removal.

---

# Bolt PCHIE C port — close-out for JD

Sunday, November 29, 2026, 1:17 PM ET (America/New_York).

This is the end of the box-only C port of Bolt PCHIE, under `c/`. Nothing was committed or pushed. TheWorkstation was not touched. No GPU was used.

The core is Pure C11. There is no C++ and no Python in it. There are no mutexes, no `pthread_mutex`, and no file locks (`flock`). Work is split into fixed ranges per thread, and threads are joined in index order so the answer does not depend on who finished first. CUDA, when you want it, lives in the optional `accel/` folder, with C fallbacks for machines that have no Nvidia card. This box has no GPU, so that path is compile-only.

## What this last pickup finished

- The L1/L2 test (`pchie_rl_l1l2_test`). The `--unit` run matches the original C++ binary, line for line (67 lines). The maze / bench paths need Little Nemo and were not run here.
- The thread pool now uses fixed work ranges instead of grabbing the next item as threads become free. When something fails, the lowest failing item is the one reported, every time. The Gemma 4 attention path uses the same first-error rule.
- ResearchAdvisor was already in (as MazeAdvisor). Nothing more was needed.

## Audit

- `make test` passed.
- `make scan` passed.
- The thread gate passed: 15 checks, same hashes at 1, 4, and 8 threads as before (none new, none changed).
- No mutexes, `pthread_mutex`, `flock`, or C++ in the core. No Python in the core.
- Every C++ test and tool is listed in `docs/notes/PORT_MAP.md` as ported, not ported (with a reason), or deferred.

## Fingerprint and size

- Fingerprint: `05235092410c25fc` (the find set includes `accel`).
- The older find set, which leaves `accel` out, is `3c7b0d315a3693ab`.
- 66,272 C lines in the core (`include`, `src`, `tests`, `tools`, `fuzz`).
- The optional accel tree adds 541 C lines and 1,843 lines of CUDA (`.cu`).

## What is still waiting on you

- The official-token 98/98 regression is still deferred, as agreed all along.
- A few standalone C++ tests do not have their own C test file. The libraries they use are mostly already in the core. They are marked deferred in `PORT_MAP.md`.
- The LithoKraft / Windows visnav game driver and the Python gym adapter were skipped on purpose.
- This box tree is ahead of the workstation `c-port` commit `8aef168`. Syncing it over, and any GPU or E4B runs, need your go.
