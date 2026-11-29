# Optional CUDA acceleration (`c/accel/`)

This folder is not part of the pure-C core. The default build is `make` / `CUDA=0`:
no Nvidia card, no CUDA toolkit, and no file from this folder is compiled or
linked. `make test` and `make thread-gate` must pass in that configuration.

Dropping acceleration is `rm -r c/accel` with no core edits. The Makefile's
CUDA=0 path never lists an accel file.

## Build

```
# Core (default): C fallbacks only
make -j8 && make test && make scan && make thread-gate

# Optional CUDA: compile-only on the box (there is no GPU here)
make -j8 CUDA=1 BUILD=build-cuda NVCC=/tmp/pc2/cuda13/bin/nvcc
make CUDA=1 BUILD=build-cuda scan
```

`CUDA_NQ=1` (the default with `CUDA=1`) also compiles the NanoQuant CUDA
factorizer and link-checks cuBLAS / cuSOLVER. `CUDA_NQ=0` keeps the NanoQuant
C fallback even in a CUDA build.

## Boundary (plain C ABI)

The core never includes an accel header.

- Shape limits (`include/pchie_c/cuda_limits.h`, implemented in `src/runtime/cuda_limits.c`) stay in the core so `test_cuda_limits` and backend init checks work with no accel.
- Gemma 4: `include/pchie_c/g4_cuda_ops.h` is the device-ops ABI
  (`pchie_cu_*`, `extern "C"`). The core provides the functions in
  `src/runtime/g4_cuda_stub.c` (every call reports that this build has no
  CUDA, including `pchie_g4_cuda_open`). A CUDA build links
  `accel/cuda/pchie_g4_cuda.cu` and `accel/cuda/g4_cuda_backend.c` instead;
  `g4_backend.c` still only opens `"c"` or `"cuda"` through
  `pchie_g4_backend_ops`.
- Ternary convert: `include/pchie/pchie_ternary_convert.h` (`ternary_fit_groups_cuda`
  and friends). C fallback: `src/ternary/pchie_ternary_convert_nocuda.c`.
  CUDA: `pchie_ternary_convert_cuda.cu` plus `pchie_ternary_cuda_busy.c`
  (a C11 atomic try-flag: a second fit is refused, never waits; no mutex).
- NanoQuant: `pchie_nq_cuda_factorize_hook` in `include/pchie/pchie_nanoquant.h`.
  NULL in the core (`src/nanoquant/pchie_nanoquant_cuda_stub.c`). A CUDA_NQ=1
  build sets the hook from `pchie_nanoquant_cuda_install.c` to the `.cu`
  factorizer. Query / available come from the stub or the `.cu`.

Host code in this folder uses no mutexes. The CUDA backend's `copy_failed` flag
is a sticky C11 atomic OR, not a lock.

## Bit-identity deviations (not hidden)

There is no GPU on this box, so no CUDA kernel is executed here. The following
are design or verification limits, not claims of a passing GPU run.

1. Gemma 4 kernels are written to mirror the CPU routines op for op, built with
   `-fmad=false -prec-div=true -prec-sqrt=true -ftz=false`. A previous compile
   on this box produced PTX with zero `fma.rn` instructions. Bit-identity of a
   real GPU forward pass against the CPU path is **unverified**. The CUDA gate
   (`pchie_cuda_gate_c`) is designed to require repeat GPU hashes, equal greedy
   tokens and top-8 ranks, and to report every logit bit difference. On this
   box a CUDA build refuses with `no CUDA device` (exit 1). A C-only build
   refuses `--backend cuda` with `this build has no CUDA backend (rebuild with
   make CUDA=1)`.
2. NanoQuant CUDA is **not claimed bit-identical** to the CPU factorizer. The
   inner loop uses cuBLAS (IEEE / pedantic, no TF32) and a host Cholesky of the
   r×r system, with the weight matrix streamed in tiles. That is a different
   path than `factorize_core`. Factors, packed bytes, and reconstruction error
   must be compared on a machine with a GPU before anyone treats them as
   goldens. The CPU factorizer goldens and thread-gate stay the source of
   truth for the core.
3. Ternary-convert CUDA is built with the same strict IEEE flags as the G4
   kernels and is intended to follow the CPU fit. That match is **unverified**
   on this box.
4. `src-orig/vision/cuda/CudaNemotronModel.h` is a labeled Scratch C++ IModel
   adapter ("bit-exact-by-design kernels") and is not an official runner. It is
   not ported here: it is C++, it does not produce hidden state on the CUDA
   path (already a deviation in the original), and the visnav game driver that
   would use it (`pchie_lk_visnav`) is WIN32 / LithoKraft only. A C fallback
   already exists: the visnav PURE encoder/gate in `src/vision/visnav.c`.

## Layout

- `cuda/pchie_g4_cuda.cu` — G4 device ops
- `cuda/g4_cuda_backend.c` — G4 host backend (C, talks only to `g4_cuda_ops.h`)
- `cuda/pchie_ternary_convert_cuda.cu`, `cuda/pchie_ternary_cuda_busy.c`
- `cuda/pchie_nanoquant_cuda.cu`, `cuda/pchie_nanoquant_cuda_install.c`
