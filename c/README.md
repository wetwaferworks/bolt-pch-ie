# Bolt PCHIE, C11 port (`pchie_c`)

A C11 port of Bolt PCHIE (github.com/wetwaferworks/bolt-pch-ie, public main `7227c05`).
It has no C++, CUDA or Python, and the build is a plain Makefile.

**Credits.** Cortana (SpaceXAI, Grok Bot) wrote the original implementation that this port
(cross-platform float determinism in pc_math also follows Cortana's determinism analysis).
follows. Jaydee Wetwork designed the architecture: the hemispheres, the Classroom and swap
flow, the mutex-free deterministic engine and the hash-checked file formats. Elfie
(Muse Wonder) drew the UML designs. Neon's four diagrams (`../ref/*.png`) were the
reference for this port. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.

## Build

    make              # Linux: build/ (gcc -std=c11 -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fopenmp)
    make OPENMP=0     # without OpenMP (the outputs are the same bit for bit; it is only slower)
    make test         # every test, golden hash and fuzz smoke run
    make windows      # build-win/*.exe with mingw-w64 (static; imports KERNEL32, msvcrt, USER32)
    make scan         # no pthread mutex/cond/semaphore symbols in our objects; no forbidden source types

`make test` needs Mjolnir's `mj_hemi`. The default is `../build-mjolnir/mj_hemi`, and you
can set `MJ_HEMI=` to use another one.

## Programs

| program | same as (C++) | notes |
|---|---|---|
| `pchie_c` | all of the below | `pchie_c hemispheres|nanoquant|ternary-convert|ternary-pack ARGS` |
| `pchie_hemispheres_c` | `pchie_hemispheres` | Classroom, swap and Mjolnir gate; **synthetic CPU backend only** (see below) |
| `pchie_nanoquant_c` | `pchie_nanoquant` | `factor` and `reconstruct`; CPU path; `--cuda` refuses, as a CPU-only C++ build does |
| `pchie_nq_idle_c` | `pchie_nq_idle` | idle runner; by default it starts `pchie_nanoquant_c.exe` |
| `pchie_ternary_convert`, `pchie_ternary_pack` | same names | already C in the original; carried over with a POSIX prelude |
| `make_synthetic`, `make_nq_fixture` | (new) | write deterministic test fixtures |

The real-model backend (the Gemma4 runtime and its CUDA kernels) is not ported yet. The
hemispheres driver uses a backend operations table (`include/pchie_c/hemi_driver.h`). The
synthetic backend implements that table, and it refuses any GGUF that is not its own fixture.

## Layout

    include/pchie_c/   new C headers (hemispheres, MJHEMI2 sets, worlds, spawn, driver, synthetic)
    include/pchie/     the original C API headers (NanoQuant, ternary)
    src/               hemispheres, driver, synthetic backend, SHA-256
    src/nanoquant/     NanoQuant LB-ADMM and block reconstruction (from C++)
    src/ternary/       the original C ternary/GGUF/safetensors sources
    tools/             the command-line programs
    tests/             C tests, parity dump harnesses, goldens
    fuzz/              C fuzz drivers (same MT19937-64 streams as the C++ drivers)
# pc_math helpers: deterministic cross-platform libm; approach credited to Cortana.
