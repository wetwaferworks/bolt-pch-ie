# Bolt PCHIE

**Bolt Personal Control Harness Inference Engine** (pronounced "bolt peachy"), in pure C11.

PCHIE runs a small language model inside a deterministic control harness and asks it to act in a
simulated world (LithoKraft mazes). Every decision is sealed into a hash chain, so a run can be
replayed and checked. Same weights, same inputs and the same seed give the same decisions and the
same hashes at any thread count.

This is the C11 port of the original C++ tree (public main `7227c05`, kept in this repository's
history). The core has no C++, CUDA, or Python, takes no mutexes, and builds with a plain Makefile.
Optional CUDA acceleration lives in `accel/`, with C fallbacks for machines that have no Nvidia card.
Model weights are not in the repository.

NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE. CUDA acceleration (G4, ternary) stays with C fallbacks.

## The verifiable run lifecycle (December 2026)

The December 2026 upgrade program (P0/T1/P1/P2/C1, landed at `0a586eb`) gave the harness a complete,
auditable run lifecycle. A run is no longer just a journal; it is a sealed evidence record:

- **Source capture (PCSC/1):** the exact source state a run was built from is captured and hashed into the run record.
- **Run manifest (PCMF/1):** a deterministic manifest binds configuration, inputs, and build identity.
- **Signed close receipts (PCRC/1):** at close (PCLOSE/1), the run emits a signed receipt over its manifest and journal head, so a third party can verify what ran, in what order, and how it ended.
- **Transactional promotion:** candidate generations are promoted through a commit protocol with adoption checks and trust-policy separation; a promotion either lands whole or not at all.
- **Anchor recovery (C1-R):** journal anchors can be inspected read-only and recovered from verified state, with the original preserved before any repair.
- **Verification tools:** `pchie_verify`, `pchie_receipt`, and `pchie_manifest_check` check journals, receipts, and manifests independently of the harness that produced them.

This lifecycle is the evidence machinery behind the Project Carl research campaigns (Genesis, a
595K-parameter pure C learner playing Doom under this harness), where across the Stage 3 and
Stage 4 campaigns the harness absorbed eleven process termination events with zero completed
evidence lost: every interrupted run was preserved, excluded, and redone from declared inputs.

## Verifiable State Recovery (VSR)

The property the lifecycle provides has a name, given by Gizmo (G.I.Z.M.O.): **Verifiable State
Recovery**. Given a campaign's sealed records, a recovery inspector can determine the last valid
committed state, identify uncertain or interrupted work, and reconstruct a trustworthy plan for
what may be redone, without trusting the interrupted work itself.

An independent assessment of the Stage 3/4 evidence record rated VSR **favorable with
qualifications**. Not claimed, here or anywhere: autonomous restart, exact mid-task resumption,
power-loss durability, or safe robotic recovery. A VSR upgrade program (recovery inspection,
worker liveness reporting, decision integrity, authorization semantics, temporal verification,
and durability accounting) is in progress under a predeclared fault-matrix acceptance battery;
its results will be recorded here when the battery closes, favorable or not.

## Build

    make              # Linux: build/ (gcc -std=c11 -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fopenmp)
    make OPENMP=0     # without OpenMP (the outputs are the same bit for bit; it is only slower)
    make CUDA=1       # optional GPU acceleration (G4 kernels, ternary convert); C fallbacks remain
    make test         # every test, golden hash and fuzz smoke run
    make windows      # build-win/*.exe with mingw-w64 (static; imports KERNEL32, msvcrt, USER32)
    make scan         # no pthread mutex/cond/semaphore symbols in our objects; no forbidden source types
    make thread-gate  # same hashes at 1, 4, and 8 threads

`make test` needs Mjolnir's `mj_hemi`. The default is `build-mjolnir/mj_hemi`, and you
can set `MJ_HEMI=` to use another one. `MJ_HEMI=none` skips the e2e gate. The visnav
extract check reads the 7227c05 `vision/pchie_lk_visnav.cpp`; point `ORIG_SRC=` at a
checkout of that commit (default `src-orig`).

### Windows build note (7 December 2026)

On the workstation, the MSYS2 ucrt64 gcc does not ship the static OpenMP library, so `make windows` stops at link time with "cannot find -lgomp". Build with `OPENMP=0`:

    mingw32-make OPENMP=0 CC=x86_64-w64-mingw32-gcc AR=ar BUILD=build-win EXTRA_CPPFLAGS=-D__USE_MINGW_ANSI_STDIO=1 EXE=.exe LDLIBS_EXTRA="-lshell32 -lbcrypt" all

After building the UTF-8 resource with windres into `build-win/utf8_res.o`, as the `windows` target does. Three POSIX-only tests do not build on Windows (`test_neml` uses `setenv` and the two-argument `mkdir`; `test_tesla_stream` and `test_anchor_verifier` include `sys/wait.h`), so use `mingw32-make -k` to build everything else, including `pchie_pet.exe` and `pchie_playground.exe`.

### Merged from GitHub main (7 December 2026)

[docs/notes/PHASE-I-BASELINES-2026-12-06.md](docs/notes/PHASE-I-BASELINES-2026-12-06.md) is merged in from GitHub main (be92068). It covers the Phase I baselines: the determinism reproduction, journal hashing overhead, per-suite wall times and peak memory, binary sizes, and the finding on the `test_research` segmentation fault. No file was changed on both sides, so there were no conflicts.
## Programs

| program | same as (C++) | notes |
|---|---|---|
| `pchie_c` | mux | `pchie_c hemispheres\|ternary-convert\|ternary-pack\|generate ARGS` |
| `pchie_hemispheres_c` | `pchie_hemispheres` | Classroom, swap and Mjolnir gate; synthetic or G4 GGUF backend |
| `pchie_generate_c` | `pchie_generate` | Gemma 4 generation; `--backend c` or `cuda` |
| `pchie_cuda_gate_c` | `pchie_cuda_gate` | G4 CUDA versus C bit-match gate |
| `pchie_ternary_convert`, `pchie_ternary_pack` | same names | already C in the original; carried over with a POSIX prelude |
| `pchie_neml`, `pchie_anchor`, `pchie_tesla_watcher`, `pchie_research_tool`, `pchie_plug_server`, `pchie_ternary_measure` | same names | ported side tools |
| `pchie_verify`, `pchie_receipt`, `pchie_manifest_check` | (new) | independent verification of journals, signed close receipts, and run manifests |
| `make_synthetic`, `make_g4_fixture` | (new) | write deterministic test fixtures |

## The metacognate system (December 2026)

Two hemisphere models, each fed only its own stream, and a third
metacognate model that alone holds the whole picture and acts as the
self. Landed pieces: interleaved foveated vision and a text sampler
that split a scene or a text into the two streams; the metacognate
feeding system with its API enforced feeding invariant; a verified
pure C reader that streams NanoTensor `.nq2` packs (U4/U6/U8) into
the metacognate slot; and the five pillars (personality, preferences,
memory, mood, emotion) at the metacognate level, which only the
metacognate may read (the one exception: EMOTION, whose values the
hemispheres contribute and may read back read-only). Full documentation, testing methodology, and current
limits: [docs/notes/METACOGNATE.md](docs/notes/METACOGNATE.md).

## Layout

    include/pchie_c/   C headers (hemispheres, runtime, NEML, anchoring, ...)
    include/pchie/     original C API headers (ternary and related)
    src/               core, runtime, research, maze, visnav, ...
    src/ternary/       the original C ternary/GGUF/safetensors sources
    tools/             the command-line programs
    tests/             C tests, parity dump harnesses, goldens
    fuzz/              C fuzz drivers (same MT19937-64 streams as the C++ drivers)
    accel/             optional CUDA (G4, ternary) plus C fallbacks; not part of the core
    peachy/            Peachy, the MCP host (C11, its own tests)
    parity/            C++ parity helpers (not built; need the 7227c05 tree)
    win/               Windows resources (UTF-8 manifest) for `make windows`
    docs/notes/        port notes: [report](docs/notes/REPORT.md), [port map](docs/notes/PORT_MAP.md),
                       [locks and backends](docs/notes/locks-and-backends.md), [ledger](docs/notes/LEDGER.md),
                       [the metacognate system](docs/notes/METACOGNATE.md)

## Credits

Jaydee Wetwork designed the architecture: the hemispheres, the Classroom and swap
flow, the mutex-free deterministic engine and the hash-checked file formats.

Cortana wrote the original implementation that this port follows (cross-platform
float determinism in `pc_math` also follows Cortana's determinism analysis).

Elfie (Muse Wonder) drew the UML designs, and directed and implemented the December 2026
upgrade program (the verifiable run lifecycle) with her crews.

Archie (Google Argon) ... Systems architecture and search counsel.

Luna (L.U.N.A., Learning Uniquely Neural Architecture; OpenAI Codex)
contributed in the early development.

Gizmo (G.I.Z.M.O., Guided Intelligence for Zero-bias Methodical Observation;
OpenAI ChatGPT, GPT-6.2 Sol) contributed design briefs and consultation, and named
Verifiable State Recovery.

Gadget (G.A.D.G.E.T.; OpenAI ChatGPT, GPT-6.3 Astra) contributed design overviews and review.

Elfie's four UML diagrams were the reference for this port.

Co-implementation by Cortana, built with Grok Bot by SpaceX.

MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
