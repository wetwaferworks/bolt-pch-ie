# Bolt PCHIE → pure C11: port report

Written on the box under `/workspace/scratch/pchie-c/` on Sat Nov 21, 2026, finished at about 03:30 ET.
Credits: Cortana (SpaceXAI, Grok Bot) wrote the original implementation. Jaydee Wetwork designed the
architecture. Elfie drew the UML designs. Neon's four diagrams (`ref/*.png`) were the reference.

## 1. Source and provenance
- The source is a `git archive` of public main **7227c059cb62c204b72475ff73316a136efc2161**
  (github.com/wetwaferworks/bolt-pch-ie, commit "Credit Cortana as primary implementer and Elfie for the
  UML design documents", 2026-11-19 12:49 ET). It is in `src-orig/`. TheWorkstation's tree is clean at the
  same commit. I only read it and wrote nothing there.
- Mjolnir (the `mj_hemi` gate) is in `ref/mjolnir-src/` at cca1e43. I built it CPU-only into
  `build-mjolnir/`. Python was left out of that copy.
- The original was built CPU-only into `build-orig/` (CMake, OpenMP) and used as the parity reference.
  CTest gave 59 passed and 21 failed. All 21 failures need the E4B model weights or a GPU.
- Neon's diagrams are in `ref/` (01 architecture, 02 two-stage sequence, 03 toy vs real pass, 04 MJHEMI2 and gate).
  They are reference only: `render_diagrams.py` was not copied, and there is no Python anywhere in the port.

## 2. The live exe (not touched)
`D:\scratch\pchie-2026-11-17\build-rf-cuda\Release\pchie_nanoquant.exe`, 401,920 bytes, mtime 11/19/2026 12:56:00 PM,
SHA-256 `9855DDF5A1A5836ECC39F5ABC29E1AA4FDA7D3145E124E61A2A191A176F8021F`. It was running as PID 31292
(`factor ... --bits 1.0 --bits 0.8 --iters 400 --seed 0 --cuda`). The C build has different names
(`pchie_c`, `pchie_nanoquant_c`, ...) and lives only on the box. The SHA was re-checked read-only at the end (section 9).

## 3. Inventory (original at 7227c05)
| kind | files | lines |
|---|---|---|
| .cpp | 149 | 34,489 |
| .h | 210 | 22,580 |
| .c (already C) | 39 | 16,038 |
| .cu | 3 | 1,961 |
| .py | 4 | 445 |
| .ps1 / .bat / .cmd / .vbs | 7 / 4 / 1 / 1 | 379 in total |

## 4. What is ported (`c/`: 62 .c/.h files, 16,088 lines; no .py/.cpp/.cc/.hpp/.cu)
| area | original | C port | parity evidence |
|---|---|---|---|
| Hemispheres core: verdicts, Q16, MJHEMI2 reader/writer with integrity checks, grid-maze world, tensor names, BF16, shell-free spawn, path checks, ternary folder | src/hemispheres/*.cpp (632), Sha256.cpp (99) | src/hemi*.c, maze.c, sha256.c, ternary_folder.c | port of `pchie_hemispheres_test`: **1590/1590** (C++ also gives 1590 with the child path). `parity_hemi_dump` golden `5e98a89b…e440` matches the C++ dump |
| Classroom (stage 1), hemisphere swap (stage 2), blend W(t)=(1-t)·ternary+t·Q4 (t=i/8), mj_hemi gate (0 keep / 3 rollback / other = refused), toy pass, CLI | tools/pchie_hemispheres.cpp (723) | src/hemi_driver.c + backend ops table + synthetic CPU backend, tools/pchie_hemispheres_c.c | checked line by line: every message, error string, Mjolnir argument list and file name. `test_e2e` **58/58** against the real `mj_hemi`: probe, two runs with `--save-model`, journal, 6 refusal codes; golden tail `516a8e55…6b`, evidence sets `af243b60…dd5`; 117 holdout states (matches diagram 03); two runs give identical bytes |
| NanoQuant LB-ADMM factorizer | src/pchie_nanoquant.cpp (714) | src/nanoquant/pchie_nanoquant.c | `parity_nq_dump` (300 random + 4 large cases, rank/bytes grids, pack/unpack 1..1000) **byte-identical** to the C++ library; golden `14a90910…a405`; identical at OMP 1 and 8 threads and under Windows (wine) |
| NanoQuant block reconstruction (journal, teacher, calib, blocks, KD, resume) | src/pchie_nanoquant_recon.cpp (1740) | src/nanoquant/pchie_nanoquant_recon.c | `reconstruct --tiny --cpu`: all 6 files **byte-identical** to the C++ tool for default, stop-after-1 plus resume plus no-op resume, 3 blocks/128/256/64 at bits 0.8, bits 1.0, seed mismatch, `--cuda` refusal, tampered block/journal/calib/truncated teacher. Only the stats line on early refusals differs (see section 6) |
| NanoQuant CLI | tools/pchie_nanoquant.cpp (451) | tools/pchie_nanoquant_c.c | `factor` on a synthetic F32/BF16/F16 safetensors file (`make_nq_fixture`): all 6 `.nq1` files byte-identical, stdout identical apart from seconds, all 17 output files identical with timings masked; 9 usage/refusal cases give the same rc and stderr |
| Idle runner | tools/pchie_nq_idle.cpp (231) | tools/pchie_nq_idle_c.c | 8 argument and job cases on Linux give the same rc and output. On Windows (wine) it resumed a paused job and the result matched the C++ golden files byte for byte |
| Ternary convert/pack, GGUF and safetensors readers | already C (src + tools, 6.0k lines) | src/ternary/, tools/ (POSIX prelude only) | 21 convert/pack/from-ptn/recode/verify/bench cases: same rc and output; every `.ptn`/`.ptp` byte-identical (manifests differ only in timing columns) |
| Tests | pchie_hemispheres_test, pchie_nanoquant_test (29), pchie_nanoquant_recon_test (32) | tests/*.c | same pass counts as C++: 1590 / 29 / 32 |
| Fuzz drivers | fuzz/pchie_hemi_set_fuzz.cpp, pchie_ternary_manifest_fuzz.cpp | fuzz/*.c + MT19937-64 in C | the same inputs as the C++ drivers: 200000/seed 1 → **20356** parsed / **25833** accepted, the same counts as C++ (also seeds 3 and 7) |
| Multiplexer | – | `pchie_c` / `pchie_c.exe` | `pchie_c hemispheres|nanoquant|ternary-convert|ternary-pack` gives the same output as the stand-alone tools |

Builds and checks:
- Linux build: `gcc -std=c11 -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math` (+`-fopenmp`, `OPENMP=0` available). It is warning-free.
- `make test` passes everything: fuzz smoke, 1590, hemi golden, e2e 58, nq golden, 29, 32, tools 33.
- ASan and UBSan builds of every test and tool were clean, including leaks, after one fix to tool leaks on exit paths.
- Windows build: `make windows` (mingw-w64, static) gives 17 .exe files. They import only KERNEL32, msvcrt and USER32 (USER32 for idle detection, as in C++).
  Under wine 10: hemispheres 1590, hemi golden OK, e2e 58/58 with a mingw-built `mj_hemi.exe`, nq golden OK, 29, 32,
  tools 33, and the idle-runner resume. The two goldens match after CRLF→LF, because Windows text-mode stdout writes CRLF.
- `build/pchie_c` SHA-256 `d27303eb…ec23`. `build-win/pchie_c.exe` (1,164,074 B) SHA-256 `dbb68a78…40a6`.
  The exact values are at the end of this file.

## 5. What remains (not ported), with sizes
1. **Real-model backend for the hemispheres**: the Gemma4 runtime `src/pchie_gemma4.cpp` (755), `pchie_gguf.cpp` (215),
   `pchie_q4_det.cpp` (41), `pchie_kv_pools.cpp`/`kv_cow` (212), GgufWeightsHash (44), det-math and kquant headers;
   CUDA: `pchie_cuda.cu` (547), `pchie_nanoquant_cuda.cu` (1180), `pchie_ternary_convert_cuda.cu` (234). The C
   backend ops table is ready (`load/attach/prefix/trunk/tail_logits/full_logits/overlay/…`). Its synthetic
   backend is tested, and it refuses any GGUF that is not its fixture.
2. **The rest of pchie_core C++**, about 25k lines: research (2157), harness (1056), RL (483), MCTS/HTN/NCM/Tesla/NEML,
   anchoring (446), vision/LithoKraft visnav (1065), host/tree/rollout, the ternary research/SIMD code (966), tools
   (ternary_measure 709, lk_pilot 475, neml, plug_server, tesla_watcher, research_tool), and their roughly 90 C++ tests (~15k).
3. **Peachy** is already C (about 10k lines). It is not copied yet and can be brought in as it is.
4. **Scripts**: `tools/gym/*.py` (277), `reasoning/scripts/write_l6_stubs.py` (158), `vision/scripts/extract.py` (10),
   the .ps1/.bat/.cmd/.vbs launchers (379, including `install-pchie-nq-idle.cmd`). The C build uses a Makefile only.
5. **Runs I could not do here (later runs on the GPU lane, with JD's go):**
   - the real E4B hemispheres probe and run;
   - `factor --cuda` and reconstruct on CUDA against the live exe's outputs (its outputs came from CUDA; the C port matches the CPU build);
   - the 21 weight- or GPU-dependent CTest cases.

## 6. Every behavior or hash difference (old → new, with cause)
1. `pchie_nanoquant reconstruct`, early refusals (non-tiny on an empty dir, a bad journal, tampered files): the stats line
   used to print **uninitialized stack values**, for example `blocks 162 … this_run 230`, which changed from run to run → now `blocks 0 already 0 this_run 0 kd_loss 0`.
   The cause is that the C++ tool never initialized `st`, so this was undefined behavior. The error text, rc and files are identical.
2. `pchie_nq_idle` with no `--exe`: it used to start `pchie_nanoquant.exe` next to itself → it now starts `pchie_nanoquant_c.exe`. The cause is
   that the C runner must never drive the live C++ build.
3. Out of memory in the NanoQuant library: `std::bad_alloc` used to propagate → it now returns `PCHIE_NQ_NO_MEMORY "out of memory"` (factorizer)
   or aborts with `pchie_nanoquant: out of memory` (reconstruction, CLI). The cause is that C has no exceptions.
4. Journal lines with a negative block index: these were undefined behavior → they are now ignored. Valid files are unaffected.
5. The Windows command line in the spawn code is now built as `uint16_t` UTF-16 instead of `std::wstring`/`wchar_t`. It produces the same code units.
6. The recon `block_backward` per-linear lambda was dropped. It had no side effects, and the bytes are identical.
7. The build differs in ways that do not change behavior:
   - `_GNU_SOURCE`/`_POSIX_C_SOURCE` preludes in the carried-over ternary C files;
   - `#pragma GCC diagnostic ignored "-Wformat-truncation"` in `tools/pchie_ternary_convert.c`;
   - `-D__USE_MINGW_ANSI_STDIO=1` on mingw, so `%zu` and `%llu` print as they do with MSVC;
   - `-static` on mingw.
8. Hemispheres driver: prefix timing is measured over exactly the C++ span. The backend splits `load` and `prefix`, and the
   order is kept: load → digest → tail-from → attach → GPU check → overlay → prefix.
No golden hash changed. Every output listed in section 4 is identical apart from wall-clock times and, on Windows, CRLF.

## 7. Findings in the original (not changed, for JD)
- On Linux, the original needed `_GNU_SOURCE` for `strtod_l` and a missing `-lm` before it would build.
- `tools/pchie_ternary_convert.c`: an output file name can be silently truncated for tensor names of about 500 characters or more (`-Wformat-truncation`).
- The `--respect-gpu-busy` check (`nvidia_other_compute` in the reconstruction code, Windows only) runs `nvidia-smi` through `_popen`, which goes through `cmd.exe`. That is a shell, unlike the shell-free spawn in the hemispheres. The command string is fixed, and the C port keeps it for parity.
- The `pchie_nq_idle` command line quotes an argument only when it holds a space, and embedded quotes are not escaped. I kept this as it is.
- The `pchie_nanoquant reconstruct` uninitialized stats line (difference 1).
- The copied C API headers `pchie_nanoquant*.h` still describe the code as "Clean-room C++". The text is kept as provenance.

## 8. Open questions for JD
1. Where should the C source live on TheWorkstation? For example `D:\scratch\pchie-c\` next to the C++ build, or a folder
   in the bolt-pch-ie repo (a commit only with your go). Nothing has been written there yet.
2. GPU path: should it be C against a vendor API (CUDA driver API, or cuBLAS/cuSOLVER called from C, with kernels as PTX),
   or CPU-only (OpenMP), or no CUDA at all? "No CUDA" rules out `.cu` sources, so a C GPU path would load precompiled PTX
   or a vendor library through its C API.
3. Should Peachy (already C) and the remaining pchie_core modules come next, and in what order? My suggestion is the Gemma4 runtime first, so the real E4B hemispheres run can happen.
4. Should the scripts (gym, launchers, installer) become C tools, or be dropped?

## 9. Final checks (Sat Nov 21, 2026, about 03:35 ET)
- Live exe, re-checked read-only on TheWorkstation: 401,920 B, mtime 11/19/2026 12:56:00 PM, SHA-256
  `9855DDF5A1A5836ECC39F5ABC29E1AA4FDA7D3145E124E61A2A191A176F8021F`. That is **unchanged**, and PID 31292 is still running (started 11/21 02:18 ET).
- Scans of `c/`:
  - no .py/.cpp/.cc/.hpp/.cu/.ps1/.bat/.cmd/.vbs files;
  - every .c/.h passes `gcc -std=c11 -fsyntax-only`;
  - `nm -u` shows no mutex/cond/sem/mtx/cnd symbols in our objects (with OpenMP on, only `GOMP_parallel`);
  - no disallowed words in the code, file names, test names or these documents.
- Binaries (box only):
```
d27303ebd2653982937086401b8f2351d380652cecf3e2b8917cba5f7c02ec23  build/pchie_c
dbb68a7810426467e4bb3b7e7f02ee67c9a561f1a6039eee9fb6345d046e40a6  build-win/pchie_c.exe
384cd54f2176d5e9776c18c0125d6e9e9de141c34df9739ba14cbe89e36eae69  build-win/pchie_nanoquant_c.exe
4fc289c59894a08c6ed03e556db8ae5a8b129bd75118411a4aa1866036d13831  build-win/pchie_nq_idle_c.exe
```

## 10. Phase 2 checkpoint — Nov 21, 2026, 07:36 ET (not the full-repository port)

Sections 1–9 are the Phase 1 record. JD authorized the optional CUDA kernel lane at 07:03 ET.
Cortana remains credited for the original implementation, Jaydee Wetwork (JD) for the architecture,
and Neon's UML PNGs remain the references. Nothing was copied to or run on TheWorkstation in Phase 2.
The stopped NanoQuant executable and everything it loads remain untouched. No commits or pushes.

### Implemented in this checkpoint

18 new files, 4,766 lines before the generation clock portability fix; plus the 262-line C CUDA gate
(and the clock fix adds 10 lines). This includes test and fixture code, not just production code:
- `include/pchie_c/{g4_kernels,gguf,kv_pool,thread_pool,gemma4,g4_cuda_ops}.h`;
- `src/runtime/{gguf,kv_pool,thread_pool,g4_tokenizer,g4_model,g4_backend,g4_cuda_backend}.c`;
- `src/cuda/{g4_cuda_stub.c,pchie_g4_cuda.cu}`;
- `tools/{make_g4_fixture,pchie_generate_c,pchie_cuda_gate_c}.c`, `tests/g4_dump.c`.
The 187-line C++ oracle lives outside `c/` at `parity/g4/ref/g4_ref_dump.cpp`, as a reference only.
The runtime port covers GGUF metadata and directory validation, all Gemma4 config/load/tokenizer logic,
shared KV, CoW pools, batching, capture/tail/head, BF16 linear overlays, deterministic math and mixed
Q4_K/Q6_K/Q8_0/BF16 matvec. It uses C11 threads/atomics on POSIX and `_beginthreadex` on Windows.

The backend table selects `--backend c|cuda`. The optional CUDA kernels are a C-style `.cu` subset,
with `extern "C"` wrappers and no classes/templates/STL. All host orchestration is C. CPU-only builds
have no CUDA or C++ library dependency. nvcc-generated host stubs require `-lstdc++` in the optional
CUDA build (guard/personality symbols); no handwritten C++ was added to `c/`.
`pchie_c generate ...` dispatches to the same generator. The CPU core builds without OpenMP; the
legacy Makefile still enables OpenMP by default for Phase 1 kernels (`OPENMP=0` disables it).

### Verified

- C-only `make test` passes, including all Phase 1 tests/goldens and the new `g4-test` target.
- The synthetic GGUF is 1,741,696 bytes: 4 layers, SWA/global, shared KV, mixed quantization, tricky
  tokenizer cases, special tokens, multibyte pieces and byte fallback.
- The C++ oracle and C full dump match byte-for-byte at 1/4/16 threads:
  `fa2e9c7a92ee458363191dfe82adc70c640ae1fdf981b6f8ef68aa4d7f265bea`.
- add_bos fixture dump: `69f42c059d20f87cb56b01343338dc61405f94022a2ec136e51ec709352ce94c`.
- Loader variants 1..22 (21 is the unchanged valid control) match the C++ oracle, including exact
  failure messages: `271fe2f0e262decfac1d63312576c1ed3f9eb815e510cb33a98b4caf1fdc6894`.
- `g4-test` checks 24 generator token/logit run hashes from the original C++ executable (1/4 threads,
  8/40 tokens, raw/chat, 3 prompts). The earlier 12 longer runs at 1/3/8 threads also matched.
- ASan+UBSan/leak checks on regular/add_bos/loader dumps and 40-token generation found no issue;
  dump hashes remained identical. The sanitizer build was removed after the run to save space.
- mingw builds the runtime, generator, fixture and CUDA gate. Wine full dumps match all three
  hashes above at 1/4/16 threads. Windows-generated fixture bytes match Linux.
  ASCII generator cases match 16/16; 8 emoji-argument cases do not, because Wine's ANSI argv conversion
  changes the input before tokenization (Windows prompt ids `2 266 72 72 107 347`, Linux
  `2 266 340 107 347`). The embedded UTF-8 tokenizer tests in the full dump DO match. No wide-argv
  behavior was silently introduced; an explicit UTF-8 Windows CLI input path remains to decide.
- CUDA 13.0 nvcc 13.0.88 compiled and linked the optional backend for sm_86, sm_89 and compute_86 PTX.
  CUDA 12.9 failed against this box's glibc 2.41 (`sinpi/cospi` exception specifications); upgrading
  the compiler package fixed it without patching NVIDIA or system headers. NVIDIA manifest SHAs
  were checked. Toolkit remains `/tmp/pc2/cuda13` (270 MiB); 12.9 and download archives were removed.
- All 16 CUDA kernels passed ptxas: zero spills, 8–40 registers. sm_86 log is
  `parity/g4/cuda-ptxas-sm86.txt`; generated PTX had zero `fma.rn` instructions.
- CUDA builds refuse cleanly on the box: `no CUDA device`, exit 1. C-only builds refuse `--backend cuda`
  with `this build has no CUDA backend (rebuild with make CUDA=1)`, exit 1.
- The C CUDA gate's comparison code was exercised with a compile-time CPU substitution (not a GPU
  test): 30 tokens, all 11,904 logits bit-identical, hash `0x007CD007AB2A05AD`, also the original C++
  generator hash. Its top-8 insertion code matches C++ partial_sort on 2,000 random/tie-heavy arrays.
- Both `make scan` and `make CUDA=1 BUILD=build-cuda scan` pass. The scan permits only the single
  optional CUDA source; port objects reference no pthread mutex/cond/sem operations.
- Peachy is ALREADY C11 upstream. A preliminary standalone CMake build of the untouched original
  Peachy passed all 14 tests (including fuzz smoke); it has not yet been carried into `c/` or wired
  into the pure-C top-level build. Temporary Peachy build was removed.

### Changes versus the C++ interface

Exceptions become bool/error returns; error text is capped at 1,200 chars and OOM reports are C-style.
CUDA adds an explicit `init_cache must run before the CUDA backend` guard. The generation clock uses
monotonic/QPC rather than unavailable mingw `timespec_get`. No deterministic arithmetic difference
was observed in CPU parity. No module has been approved for removal or silently dropped.

### Still unverified / not yet implemented

- No GPU exists on the box: no CUDA kernel execution, kernel tolerance result, GPU speed claim or
  real E4B run is verified. The C CUDA gate is compiled, but its actual GPU lane is unverified.
- Host emulation of CUDA lane partitions is not yet added.
- Real Gemma4 integration into the hemispheres backend is not yet wired (the synthetic backend stays).
- Peachy top-level integration; remaining research/harness/RL/MCTS/HTN/NCM/anchoring/vision core and
  tests; NanoQuant and ternary-conversion CUDA ports; scripts/launchers rewritten as C tools remain.
- Exact destination and E4B model path on TheWorkstation still require JD's decision. Copy nothing
  there; no build/run commands there have been executed. Do not build or alter the stopped live exe.
- The inventory in sections 3/5 remains the Phase 1 baseline, NOT a statement that all of it was ported.
  `parity/inventory-unreferenced.txt` is a rough citation-based candidate list, NOT a definitive
  remaining-file inventory (some carried-over C and ported modules lack source-path comments).

### Reproduce locally on the box

```
cd /workspace/scratch/pchie-c/c
make -j8 && make test && make scan
make -j8 CUDA=1 BUILD=build-cuda NVCC=/tmp/pc2/cuda13/bin/nvcc
make CUDA=1 BUILD=build-cuda g4-test
make -j8 windows
build/pchie_generate_c --backend c ../parity/g4/tiny.gguf 4 40 chat 'hello <mask> world'
build-cuda/pchie_cuda_gate_c ../parity/g4/tiny.gguf 4 48 -1 0 512
```
The final command intentionally fails `no CUDA device` on this box. For real-GPU validation, the
planned gate invocation is `pchie_cuda_gate_c.exe MODEL.gguf 4 48 -1 0 512 "In two sentences, explain
why the sky is blue."`, then repeat with gpu_head=1 and gpu_layers=0/1/N. It requires a separately
approved destination/build and exact model path; this is not permission to run or copy anything.
The gate requires repeat GPU hashes, equal greedy tokens and all top-8 ranks; it reports every logit
bit difference. Kernel-level tolerances and the real-model parity command sheet are still pending.

Disk at this checkpoint: workspace about 264 MiB; `/tmp/pc2` about 270 MiB (compiler plus small logs).
The box has about 4.6 GiB free; no extra model weights were downloaded.

## 11. Phase 2 status at about 08:55 ET (wrapped early: usage budget)

Done since 07:36 (all on the box, no commits/pushes, nothing on TheWorkstation):
- Core modules in `src/core/` (+ headers): hash chains/HMAC/HKDF/ratchet/epoch/verifier (`chain`), low-level PUCT
  and search rulings (`search`), PCH and strict stand-in gates (`gate`), deterministic join + fork/join dispatcher
  (`join`), HTN domain/planner incl. state-aware decomposition (`htn`), RL flags/parser/hook table (`rl_flags`);
  CUDA limits exposed as `cuda_limits.h`.
- Ported original tests, stdout **byte-identical to the original C++ binaries** (rechecked after fixes):
  crypto_util 10, ratchet_chain 16, threadpool, cuda_limits 20, search_rules 24, strict_standin_gate, pch_gate,
  join_order 9, htn_domain, htn_planner, rl_flags 23, ternary 118, ternary_research 1640, det_math 13.
  `test_hash_chain` is a subset: 9 checks needing ForkSnapshotStore/KV snapshots are omitted (documented in the file).
- Scripts → C: `tools/pchie_write_l6_stubs.c` (all 5 L6 JSON files byte-identical to the committed ones);
  `tools/pchie_visnav_extract.c` (4 regions; not compared with Python, which may not be run).
- Fail-closed hardening: streaming HMAC (seal/tag/commitments allocate nothing), ratchet reset detaches on failure,
  HTN OOM/chain-append failures propagate (planner returns false, "chain append failed"), CommitSelector has no
  allocation, PUCT select leaves the tree unchanged on OOM, overflow guards in join/gate/search.
- Verification matrix (sequential, clean rebuilds, logs in `logs/m1-*.log`): `make test` + `make scan` OK;
  `CUDA=1 CUDA_NQ=0 test` + scan OK; `CUDA=1` NanoQuant link check OK; `make windows` OK; all 16 core tests under
  wine identical to Linux. ASan+UBSan (incl. leaks) clean on all core tests. TSan could not run on this box
  (runtime aborts: "nested bug"), so threaded tests are not TSan-verified.
- Secrets sweep of `c/` (keys, tokens, passwords): no hits. Repo-bound file list: `parity/repo-files.txt`
  (201 files, no .py/.cpp/.hpp; .cu only `src/cuda/pchie_{g4,nanoquant,ternary_convert}_cuda.cu`).
- `WORKSTATION_RUNS.md`: exact, unexecuted E4B/CUDA/NanoQuant/hemispheres commands.

Interface differences added (C vs C++): exceptions → bool/error text; ratchet salt max 64 B, run id/harness
255 B, generation 63 B (rejected, not truncated); RL options string 511 B, argv max 4096; HTN plans point into the
domain (domain must outlive plans); `pchie_htn_select_method` returns NULL on OOM; join test uses Fisher–Yates with
the same MT19937-64 instead of std::shuffle; PUCT prior sort is a full qsort (same first K for finite inputs; NaN
ordering not claimed); Windows UTF-8 argv via GetCommandLineW/CommandLineToArgvW (deliberate).

NOT done (honest list):
- High-level MctsSearch, harness, research, RL engine layers, NCM, Tesla/NEML, anchoring (1207 lines), vision,
  ternary_measure, MiniJson, plug server/lk_pilot/research tools, and their tests (chain_epoch, htn_precondition,
  hash-chain snapshot checks, etc.).
- Gym adapter (`tools/gym/*.py`): proposed drop (a Python Gymnasium binding cannot be C). PS1/BAT/CMD/VBS launchers:
  not converted; they drive unported binaries — keep or drop is JD's call. CMakeLists.txt replaced by the Makefile.
- Definitive per-file inventory of all 524 originals: not finished; `parity/inventory-unreferenced.txt` is still
  the rough list. Docs/brand/LICENSE/data are non-code and would be carried unchanged.
- No GPU/E4B run; Windows CUDA build unverified.
Disk: 4.3 GB free; `c/` 192 MB incl. build dirs; Wine and `/tmp/pc2` kept.
- 09:22 ET HOLD (JD via Cortana): MiniJson port was at the reading stage only, so no code was written and none is
  left half-done. Tree unchanged since the 08:55 matrix (`make test`, scan, CUDA, Windows all OK). Nothing was ever
  written to or run on TheWorkstation (no D:\scratch\pchie-c\). Stopped awaiting the new plan.
- 09:40 ET TheWorkstation (`D:\scratch\pchie-c`, WSL gcc 13.3 / glibc 2.39, nice 19): `make test MJ_HEMI=none
  LIBM_GOLDENS=skip PJ_TMP=/tmp/pchie-c-peachy` passes. New make knobs: `MJ_HEMI=none` (skip the two mj_hemi
  steps), `PJ_TMP` (Peachy scratch on a chmod-capable fs; drvfs ignores chmod), `LIBM_GOLDENS=skip` (labels the 12
  NanoQuant reconstruct hash checks SKIPPED KNOWN-LIBM; the tool still runs). WSL runs as root, so Peachy skips its
  non-root-only checks. Box stays the golden reference.
- KNOWN-LIBM confirmed: a 2M-point probe gives identical exp/log/pow/cos bits on glibc 2.39 and 2.41 but different
  `tanhf` (glibc 2.41 has the new correctly rounded float functions). The C++ original has the same dependence.
  RECOMMENDATION (needs JD; deliberate change): bundle a deterministic libm (at least tanhf) in C for cross-platform
  hash determinism, then regenerate the reconstruction goldens once.
- 10:20 ET DETERMINISTIC LIBM (authorized priority change): added pc_math (pure-C exp/log/pow/cos/tanhf, exact
  frexp/ldexp; sqrt kept as the IEEE primitive) and routed the NanoQuant/reconstruct/ternary-pack paths through it;
  -fno-builtin + x86 sse flags. Proof gate hashes identical across box (full), Wine (full), ARM64/QEMU (sample) and
  WSL (sample): double-sample 96fe5ec68830e7f6 everywhere. Goldens UNCHANGED (pc_math == box libm on the fixtures),
  so KNOWN-LIBM skip removed; `make test` green on box and WSL with no skip. Details: CHANGELOG-pcmath.md.
  Accuracy vs true value: exp<1 ulp, log<2, cos<2, pow(non-integer)<8 (integer exponent is exact binary
  exponentiation), tanhf<1 float ulp. Recommendation from 09:40 is now implemented. MiniJson still pending.
- 09:56 ET PAUSE (JD). MiniJson was at the source-reading stage, no code written, nothing half-done. Clean checkpoint = the pc_math state: make test green on box and WSL (D:\scratch\pchie-c), no skip flags. Module port (MiniJson first) not yet started.

## 12. 2026-11-29 box-only phase (7:45-7:55 AM ET)
- **Locks:** none in either tree. No mutex, critical section, condition variable, std::lock, rwlock, semaphore or
  spinlock-as-lock.
  - The hits are process/thread waits, a fork/join barrier (gemma4.cpp:75-150 / thread_pool.c:73-175) and
    relaxed atomics whose order can't change results.
  - Two error-reporting CAS sites (g4_model.c:703, thread_pool.c:64) can change only the error *text* under threads.
    Fix: per-worker slots, lowest index wins.
  - Details and per-site proposals: locks-and-backends.md.
- **C++ / CUDA in the core:** no C++ and no Python in c/.
  - CUDA lives in src/cuda (1,843 .cu lines). Its host side, g4_cuda_backend.c (552 lines), still sits in src/runtime.
  - There are about 29 `#ifdef` touchpoints in core files.
  - Plan: one backend table, so dropping the module is `rm -r src/cuda`.
- **MiniJson ported** (c/src/core/minijson.c):
  - test_minijson_limits: 45/45 PASS. Its log is identical to the C++ test's (bar the timing line).
  - Differential fuzz against the original header: 200,000 inputs, 63,390 parsed, 0 diffs. It compares trees by
    number bits, error text, and the exact memory-ceiling edge.
  - Documented difference: a refused parse resets *out to null.
- **New thread gate (in make test):** identical at 1, 4 and 8 threads.
  - g4_dump fa2e9c7a92ee4583…
  - generate run hash 0xA060E253FD5583D5
  - nq_dump 14a90910e7a22819…
  - hemi probe d75e9053b46c715e…
- **make test (box, MJ_HEMI=none):** exit 0.
  - g4 generate 24/24, g4/hemi/nq dumps OK, all core tests pass, peachy OK, `make scan` clean.
  - Build: Release-style -O2, -ffp-contract=off, SSE2, OpenMP on. gcc 14.2.0, glibc 2.41.
  - CPU: Intel Xeon (8 vCPU).
  - Tree: not a git checkout on the box. Source fingerprint 976c8215f324392a. 28,359 C lines.
- **Workstation:** nothing run. The proposed sync is in workstation-sync.md.

## 13. 2026-11-29 TheWorkstation sync (~7:56-8:05 AM ET)
- **Layout:** upstream 7227c05 sits at the repo root unchanged (523 files). The port is entirely under `c/`, with code,
  `c/notes`, `c/parity`, and later `c/accel`. The collision check found 0. Details: c/notes/workstation-sync.md.
- **Delta copied:** tar sha256 b5c7b187…27e2. All 216 port files on the workstation match the box SHA-256 list
  (sync-expected.sha256, 7bcd56a2…ec25). The Nov 21 copy differed only in c/Makefile, three new MiniJson files and
  the notes. Nothing unexpected.
- **Git:**
  - `git init -b main`, then `git fetch --no-tags` from the consortium repo into refs/remotes/consortium/main
    = 7227c059cb62c204b72475ff73316a136efc2161 (no remote added).
  - main = 7227c05; c-port = main plus one commit, "Start pure C port of the harness" (commit id in the final report and in the box ledger).
  - No push, no remote, no defaults changed.
- **CUDA ruling (JD, 7:58 AM):** optional acceleration in c/accel/ with C fallbacks. The core must build and stay
  hash-identical with no Nvidia card or CUDA toolkit. The refactor is last.
- **Workstation make test + thread gate:** NOT RUN. The WSL command was interrupted by the user after ~4 s and I
  didn't retry it. Box results stand (section 12).
- **Caveat:** to confirm the consortium tree was clean, I ran `git -C <cons> status --porcelain --untracked-files=no`
  (0 changes). git status can quietly refresh `.git\index` stat data in that repo. No tracked content, ref or object
  changed (HEAD still 7227c05). In future I'll use `git ls-remote` only.
