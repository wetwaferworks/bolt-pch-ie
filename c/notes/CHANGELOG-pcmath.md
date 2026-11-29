# Deterministic libm (pc_math) — changelog

Date: 2026-11-21 (box, America/New_York). Author: C port, approach credited to Cortana (cross-platform
determinism pitfalls: platform libm, FMA contraction, x87 excess precision, variable-order reductions).

## What changed
- Added `src/pc_math.c` + `include/pchie_c/pc_math.h`: pure-C deterministic `pc_exp/pc_log/pc_pow/pc_cos`
  (double), `pc_tanhf` (float), and exact `pc_frexp/pc_ldexp/pc_frexpf/pc_ldexpf`. Built only from + - * / and
  `sqrt` (IEEE-754 correctly-rounded primitive), integer bit splitting and hex-float constants. No platform libm.
- Replaced every libm transcendental in the NanoQuant / reconstruct / ternary-pack paths with the pc_ versions
  (`src/nanoquant/pchie_nanoquant.c`, `pchie_nanoquant_recon.c`, `src/ternary/pchie_ternary_pack.c`). `sqrt`/`sqrtf`
  are kept (correctly-rounded, identical on every target). `strtod_l` in the safetensors reader is left as is
  (correctly-rounded decimal parsing; it reads header metadata, not the hashed weight math).
- Build flags: `-fno-builtin` everywhere, and `-mfpmath=sse -msse2` on an x86 target (detected from the compiler
  triple). FTZ/DAZ and the rounding mode are untouched.

## Golden hashes: old -> new
- UNCHANGED. pc_math is bit-identical to the box C library (glibc 2.41) on the NanoQuant/reconstruct fixtures, so
  every existing `.nqb/.nqj/.nqt/.nqk/calib.bin` hash in `tests/test_nq_tools.c`, and the `parity_nq_dump` and
  `test_nanoquant_recon` goldens, are the SAME. The difference pc_math removes is on OTHER platforms (previously
  glibc 2.39/WSL produced different `tanhf` bits). No golden value changed, so there is no legacy golden file; the
  prior C++-derived goldens and the new cross-platform goldens are the same bytes.
- The temporary `LIBM_GOLDENS=skip` / KNOWN-LIBM skip (added at 09:40 ET) is REMOVED: the hashes now match
  unconditionally.

## Proof gate (raw result bits; never strtof/printf) — `tools/pc_math_proof.c`
Full = full 2^32 tanhf sweep + 2^24 strided double sample; sample = strided 2^24 tanhf + same doubles.
- box x86_64 Linux (glibc 2.41), full:    pcmath 61aeff5c085dfc93 96fe5ec68830e7f6
- Windows .exe under Wine on box, full:    pcmath 61aeff5c085dfc93 96fe5ec68830e7f6
- box x86_64, sample:                      pcmath a7860102587d811b 96fe5ec68830e7f6
- ARM64 under QEMU (aarch64-linux-gnu):    pcmath a7860102587d811b 96fe5ec68830e7f6
- WSL on TheWorkstation (glibc 2.39), gcc 13.3, sample: pcmath a7860102587d811b 96fe5ec68830e7f6
The double-sample hash 96fe5ec68830e7f6 is identical on every platform including both full runs; the tanhf hash
matches within each sweep mode. `make test` (NanoQuant + reconstruct + ternary goldens) now passes on the box and
on WSL with no skip. ARM64 ran the sweep gate only (no full cross build/run of the test suite under QEMU).
