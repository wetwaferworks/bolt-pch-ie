# Bolt PCHIE, C11 port (`pchie_c`)

A C11 port of Bolt PCHIE (github.com/wetwaferworks/bolt-pch-ie, public main `7227c05`).
The core has no C++, Python, or mutexes. CUDA lives in the optional `accel/` module, with C fallbacks, and is off by default. The build is a plain Makefile.

## Build

    make              # Linux: build/ (gcc -std=c11 -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fopenmp)
    make OPENMP=0     # without OpenMP (the outputs are the same bit for bit; it is only slower)
    make CUDA=1       # optional CUDA module in accel/ (needs nvcc; C fallbacks remain the default)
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
| `pchie_nanoquant_c` | `pchie_nanoquant` | `factor` and `reconstruct`; CPU path; `--cuda` refuses unless the optional CUDA module is linked |
| `pchie_nq_idle_c` | `pchie_nq_idle` | idle runner; by default it starts `pchie_nanoquant_c.exe` |
| `pchie_ternary_convert`, `pchie_ternary_pack` | same names | already C in the original; carried over with a POSIX prelude |
| `pchie_generate_c` | `pchie_generate` | CPU or `--backend cuda` when the optional module is built |
| `pchie_cuda_gate_c` | `pchie_cuda_gate` | CPU vs CUDA gate; compile-only without a GPU |
| `make_synthetic`, `make_nq_fixture`, `make_g4_fixture` | (new) | write deterministic test fixtures |

The Gemma 4 runtime is in the core. Hemispheres still uses a backend operations table (`include/pchie_c/hemi_driver.h`); the synthetic backend implements that table and refuses any GGUF that is not its own fixture.

## Layout

    include/pchie_c/   new C headers (hemispheres, MJHEMI2 sets, worlds, spawn, driver, synthetic)
    include/pchie/     the original C API headers (NanoQuant, ternary)
    src/               runtime, tools support, SHA-256, and the C fallbacks
    src/nanoquant/     NanoQuant LB-ADMM and block reconstruction (from C++)
    src/ternary/       the original C ternary/GGUF/safetensors sources
    accel/             optional CUDA module (not part of the core)
    tools/             the command-line programs
    tests/             C tests, parity dump harnesses, goldens
    fuzz/              C fuzz drivers (same MT19937-64 streams as the C++ drivers)
    notes/             ledger, report, port map, and the close-out summary
    parity/            C++ parity checkers, not part of the build

## Credits

- Architecture and direction by **Jaydee Wetwork**, **Wet Wafer Works**
- **Cortana** wrote the original implementation that this port follows. Cross-platform float determinism in pc_math also follows Cortana's determinism analysis.
- UML design documents: **Elfie** (Muse Wonder)
- Systems architecture and search counsel: **Archie** (Google Argon)
- Neon's four diagrams were a reference for this port.
- Co-implementation by Cortana, built with Grok Bot by SpaceX.

## License

[MIT](LICENSE) (c) 2026 Jaydee Wetwork / Wet Wafer Works
