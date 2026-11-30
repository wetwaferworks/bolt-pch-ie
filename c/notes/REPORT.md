# Bolt PCHIE → pure C11: port report

Written on the box under `the box working tree/` on Sat Nov 21, 2026, finished at about 03:30 ET.
Credits: Cortana (SpaceXAI, Grok Bot) wrote the original implementation. Jaydee Wetwork designed the
architecture. Elfie drew the UML designs. Elfie's four diagrams (`ref/*.png`) were the reference.

## 1. Source and provenance
- The source is a `git archive` of public main **7227c059cb62c204b72475ff73316a136efc2161**
  (github.com/wetwaferworks/bolt-pch-ie, commit "Credit Cortana as primary implementer and Elfie for the
  UML design documents", 2026-11-19 12:49 ET). It is in `src-orig/`. TheWorkstation's tree is clean at the
  same commit. I only read it and wrote nothing there.
- Mjolnir (the `mj_hemi` gate) is in `ref/mjolnir-src/` at cca1e43. I built it CPU-only into
  `build-mjolnir/`. Python was left out of that copy.
- The original was built CPU-only into `build-orig/` (CMake, OpenMP) and used as the parity reference.
  CTest gave 59 passed and 21 failed. All 21 failures need the E4B model weights or a GPU.
- Elfie's diagrams are in `ref/` (01 architecture, 02 two-stage sequence, 03 toy vs real pass, 04 MJHEMI2 and gate).
  They are reference only: `render_diagrams.py` was not copied, and there is no Python anywhere in the port.

## 2. The live exe (not touched)
`<LIVE_NQ_EXE>`, 401,920 bytes, mtime 11/19/2026 12:56:00 PM,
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
1. Where should the C source live on TheWorkstation? For example `the workstation repo\` next to the C++ build, or a folder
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
and Elfie's UML PNGs remain the references. Nothing was copied to or run on TheWorkstation in Phase 2.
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
cd the box C port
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
  written to or run on TheWorkstation (no the workstation repo\). Stopped awaiting the new plan.
- 09:40 ET TheWorkstation (`the workstation repo`, WSL gcc 13.3 / glibc 2.39, nice 19): `make test MJ_HEMI=none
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
- 09:56 ET PAUSE (JD). MiniJson was at the source-reading stage, no code written, nothing half-done. Clean checkpoint = the pc_math state: make test green on box and WSL (the workstation repo), no skip flags. Module port (MiniJson first) not yet started.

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
  - main = 7227c05; c-port = main plus one commit, "Start pure C port of the harness" = 8aef16829bd30de12f2521ac18750672601d6060 (8:00:30 AM ET, Jaydee Wetwork).
  - No push, no remote, no defaults changed.
- **CUDA ruling (JD, 7:58 AM):** optional acceleration in c/accel/ with C fallbacks. The core must build and stay
  hash-identical with no Nvidia card or CUDA toolkit. The refactor is last.
- **Workstation make test + thread gate:** NOT RUN. The WSL command was interrupted by the user after ~4 s and I
  didn't retry it. Box results stand (section 12).
- **Caveat:** to confirm the consortium tree was clean, I ran `git -C <cons> status --porcelain --untracked-files=no`
  (0 changes). git status can quietly refresh `.git\index` stat data in that repo. No tracked content, ref or object
  changed (HEAD still 7227c05). In future I'll use `git ls-remote` only.

## 14. 2026-11-29 Box batch: high-level MCTS + harness core (~8:02-8:14 AM ET, box only)
- **Workstation:** not touched. JD stopping the WSL test is treated as a denial; nothing retried. Tarballs left in place.
- **Ported (pure C11, zero mutexes, static ranges):**
  - High-level MCTS (ledger #2, done): core/spine.c (VariationTree, CoW paged KV, Q4_0/Q8_0 dot, SplitMix64,
    rollouts on the join dispatcher with ranges [N*t/T, N*(t+1)/T)), core/mcts.c (MctsSearch, LE u32 chain record
    payloads), runtime/nemo_model.c (NemotronModel + ModelPath; same error texts). C++ throws -> failed flag / NULL.
    chain.h's byte buffer type renamed pchie_bytebuf (it clashed with gguf.h's pchie_bytes); function names unchanged.
  - Harness core (ledger #3, partial): harness/harness_core.c (Transcript, json_escape, Task state, prompt_template /
    generate / chain solvers, exact / first_word / includes / choice_letter scorers, SideLog append + verify, Digest)
    and harness/eval.c (run_eval). Each sample writes only its own slot; after the join, results and transcripts go
    onto the side chain in sample order. The C++ exception path is a solver returning false with the text the C++
    logs ("exception: boom").
  - Not yet: GamePlug, Plugs, SkillChecks (need research GoExplore/ExperienceMap/SelfObservation and ScaledPitMaze),
    McpStdioClient/BudgetHarness, and the rest of research. Stopped here as a clean checkpoint.
- **Parity evidence (oracle: the 7227c05 C++ binaries in build-orig, not part of the C build):**
  - test_spine stdout == pchie_spine_test (golden tests/golden/spine.txt, sha256 bc7e481e…ad99): tree 0x430A8EA7A74191AC,
    matvec 0xAF22A1DFAD9B7399, rollouts 0x05F50306D4C2221F.
  - test_mcts_search stdout+stderr == the C++ test with no model, and with PCHIE_MODEL=tiny.gguf at 1, 4 and 8 threads
    (golden tests/golden/mcts_search_tiny.txt, sha256 60d6128e…1dfe; real digest 0xF9A1EE466A8B31F3).
  - test_harness_eval: 28/28 (the C++ task_eval section's 28 checks, same texts). Its line
    "harness eval compass: digest=84d7c5d41ee0ee27 head=d0f4a7ba504db8d5 (1/2/4/8/12 workers)" is byte-identical to
    `pchie_harness_test --unit` (golden tests/golden/harness_eval_compass.txt). The side-chain head chains SHA-256 over
    every line (header, 72 events, 24 scores, summary), so an equal head means equal side-log bytes.
  - model-test cmp's all three goldens on every make test.
- **make test (box, clean build, MJ_HEMI=none):** exit 0 (14.7 s at -j8). All core tests pass, including
  test_spine and test_harness_eval 28/28; model-test identical (mcts search, harness eval, spine); g4 generate 24/24;
  nq_dump OK; hemispheres 1590/0; peachy OK; `make scan` clean (no pthread mutex/cond/sem symbols, no C++/Python/CUDA
  outside src/cuda).
- **thread-gate (in make test), identical at 1, 4 and 8 threads:**
  - g4_dump fa2e9c7a92ee458363191dfe82adc70c640ae1fdf981b6f8ef68aa4d7f265bea
  - generate run hash 0xA060E253FD5583D5
  - nq_dump 14a90910e7a22819f0ccde4fcd536eb4b93327b05f9e152b12bdbd180433a405
  - mcts_search 60d6128e314d02e14a0f71daf8b0807e7f86211d5bb1ee63e32c170090604dfe (new)
  - rollouts 662c59d5387df18dbd186a85e76e8dea3aefe69486bd645ce96f8a1a52ffc060 (new, N=64 and N=257)
  - harness_eval f662e22f47fb0da53bbc35fb9e3d9b481f38af7b4b33d7190f09bb5535b70377 (new; full digest 84d7c5d4…c9fe40e,
    head d0f4a7ba…3d75cffc)
  - hemi_probe d75e9053b46c715e94e2a2235105b4a2e7bcbf1be87cf5e07c6dcd78184b020c
- **Build:** C11, -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fno-builtin -mfpmath=sse -msse2 -fopenmp;
  gcc 14.2.0 (Debian 14.2.0-19), glibc 2.41. CPU: Intel Xeon Processor, 8 vCPU. No CUDA.
- **Tree:** not a git checkout on the box. Fingerprint 452b2f1b59f15aa3 =
  `find Makefile include src tests tools fuzz parity -type f | LC_ALL=C sort | xargs sha256sum | sha256sum | cut -c1-16`
  (run in c/, before this report edit; the method is now pinned here, so it isn't comparable with section 12's value).
  30,986 C lines (.c/.h under include src tests tools fuzz). New this batch: 2,326 lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.

## 15. 2026-11-29 Box batch: research + the rest of the harness (~8:15-8:40 AM ET, box only)
- **Workstation:** not touched. Tarballs left in place. No commits.
- **Ported (pure C11, zero mutexes, static ranges):**
  - Research:
    - research/research_map.c: SelfObservation keys, ExperienceMap, Go-Explore. std::map is a sorted array
      (pchie_kmap), and indices are re-found after every insert.
    - research/research_layers.c: StepScorer, Reflexion (ledger append/verify), FrozenDynamics with depth-limited
      look-ahead, Tree of Thoughts (scores on the dispatcher, one slot per job), ContextBudget, ResearchFlags.
    - research/ascii_obs.c: AsciiObservation, with RLE capture, canonical record and side-log view.
    - src/scaled_pit_maze.c: ScaledPitMaze, the Stage A labeled 64x64 maze.
  - Harness:
    - harness/game_plug.c: the plug socket, run_episode, the Go-Explore and cycle agents, the agent solver,
      the game_progress scorer and game_task.
    - harness/plugs.c: the B1 / Stage A maze, the LithoLattice stub and the Craftax-like grid.
    - harness/skill_checks.c: compass, glyph_count, grid_lookup, maze_rules, run_skill_suite, regressions and
      report_text.
  - McpStdioClient: src/mcp/mcp_stdio.c and include/pchie_c/mcp_stdio.h.
    - Like the C++, it is outside the core library; only its test (and later the pilot tool) links it.
    - POSIX: fork/execv by absolute path, never searched. The child keeps fds 0-2 only. Its stdin is a socket,
      so a vanished reader gives EPIPE (MSG_NOSIGNAL) and never SIGPIPE. Reads use poll() waits.
    - Stop: close stdin -> SIGTERM to the child's own pid -> grace -> SIGKILL -> reap.
    - Win32: the C++ code line for line (CreateProcessW, a 3-handle inherit list, PeekNamedPipe, WM_CLOSE, then
      TerminateProcess). Compile- and link-checked with mingw only; not run.
    - Same error texts as the C++. Process I/O and waits only: no lock, no atomic, no thread.
- **Deferred:**
  - Research ConstraintSolver, MazeAdvisor and OwnMapPlans (~1,080 lines). They need Dividor, Multiplexor,
    TraceL1Task, SimTraceGrader, TraceStrength, StageB* and rl/ResearchAdvisor. Their test sections
    (constraint_solver, maze_wiring, own_graph, plan_wiring) wait with them.
  - BudgetHarness. It needs HeadlessMaze (1,048 lines), DeterminismGauntlet, InjectionChainAudit and NemotronModel.
  - The ScaledPitMaze unit-driver and real-weight sections. They need HeadlessMaze and MirrorSim.
- **Parity evidence (oracle: 7227c05 binaries/libraries in build-orig; parity tools in c/parity, not built):**
  - **Research:** test_research 75/75. Every line it prints equals the deduplicated pchie_research_test lines of
    the same sections (golden tests/golden/research_lines.txt, sha256 f1104467…53ee):
    - go-explore seed 1 digest a47a589426bd22b6;
    - 64-maze fold 5957abf58c74ddf6 at 1/2/4/8/12 workers;
    - step scorer rule table 1b27c7714c4b4dc4;
    - ToT: 21 thoughts, best "N N N" q20=1551018, digest bfd9f45e5bdc34d0;
    - frozen dynamics: 156 entries bf628ecd052dd463, look-ahead 50 steps, 3528 nodes;
    - both context-budget lines.
    The C++ binary prints 14 more lines, from the deferred sections. They are excluded from the golden.
  - **ScaledPitMaze:**
    - parity/scaled_pit_dump.cpp vs `test_scaled_pit_maze --dump`: identical cell + start/key SHA-256, pit count
      and safe BFS on 11 seeds (1, 2, 3, 7, 17, 33, 64, 65, 100, 999, 123456789). Seed 64: 103 pits, safe BFS 470,
      sha 0d73d2ea…934e.
    - The first 14 lines equal `pchie_scaled_pit_maze_test --unit` (golden scaled_pit_maze_unit.txt, adb9427a…59aa).
  - **Harness:** test_harness_eval 57/57, the same total as `pchie_harness_test --unit`. Its 7 printed lines are
    identical (golden harness_lines.txt, e9b6336d…04ca9), including:
    - plug b1 seed 1: sense=0 steps=189 actions 677a739b0b185797; sense=1 steps=230 actions d19c3896cb2b9718;
    - stagea 300 steps, progress 40/470;
    - craftax_like finished=13, collected_wood=16;
    - plug task b1, 8 seeds: digest=dbf917742fca55d4;
    - skills perfect: digest=9e1c0a4689e35445, damaged glyph_count=5461/65536.
    parity/harness_digest_dump.cpp, linked against the C++ libpchie_harness/research/core at 4 workers, gives the
    same full digests and side heads as `test_harness_eval --workers 4`:
    - plug task: dbf917742fca55d4aa48dd255e1a4ea138ca7c4fa6be11aff7a4ff2d9a96b88d, head a7a1f1d1…6d5026;
    - skills: 9e1c0a4689e354451239dfc8733bde945b4dbe0447fc741f24ca4199d23ba01c, head d8f2a6cc…7d059bb8.
  - **McpStdioClient:** the C++ is Windows-only and has no test in 7227c05. test_mcp_stdio runs 26 checks against a
    fake game child (the test binary re-run with --child). They cover:
    - refusals: missing file, directory, already started, send before start / after stop;
    - boot-log skipping and counting;
    - the child inherits only fds 0-2;
    - rpc error text, response without result, split and 300 KB lines, timeout, bad JSON head/tail text, child exit;
    - the stderr log;
    - stop on EOF, and SIGKILL of a child that ignores SIGTERM.
  - model-test now also cmp's the research, scaled-pit and harness goldens.
- **make test (box, clean build, MJ_HEMI=none):** exit 0.
  - Core tests all pass: harness 57/57, research 75/75, scaled pit geometry PASS, mcp stdio 26/26 (new mcp-test).
  - model-test identical for mcts search, harness eval compass, spine, research, scaled pit maze and harness lines.
  - g4 generate 24/24; g4/hemi/nq dumps OK; hemispheres 1590/0; nanoquant 29/32/33; peachy OK.
  - Re-run on the final tree at 8:39 AM ET: exit 0.
  - `make scan` clean; it now also checks mcp_stdio.o.
  - `make windows` (mingw cross-build) exit 0. That needed a one-line fix: test_minijson_limits' timing helper falls
    back to clock() where timespec_get is missing.
- **thread-gate (in make test), identical at 1, 4 and 8 threads:**
  - g4_dump fa2e9c7a92ee458363191dfe82adc70c640ae1fdf981b6f8ef68aa4d7f265bea
  - generate run hash 0xA060E253FD5583D5
  - nq_dump 14a90910e7a22819f0ccde4fcd536eb4b93327b05f9e152b12bdbd180433a405
  - mcts_search 60d6128e314d02e14a0f71daf8b0807e7f86211d5bb1ee63e32c170090604dfe
  - rollouts 662c59d5387df18dbd186a85e76e8dea3aefe69486bd645ce96f8a1a52ffc060
  - harness_eval 13f48738eaf1699117c42410b7224b86de6ee1453b179bc09d1e56daf6416b11 (changed: `--workers N` now
    also prints the full plug-task and skills digests + heads, next to the compass eval)
  - research aa0bcb8d5a162cb82bcc6ae237ab24f0635cc1f0b1f3bfe97b560f9ee11805a0 (new: Go-Explore 64-maze fold
    5957abf5…51564ac + ToT digest bfd9f45e…f1471fb81e9 best 13)
  - hemi_probe d75e9053b46c715e94e2a2235105b4a2e7bcbf1be87cf5e07c6dcd78184b020c
  - Not threaded: ScaledPitMaze, the plugs and McpStdioClient. Plugs and skills run on the eval dispatcher, which
    the harness_eval line covers.
- **Build:** C11, -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fno-builtin -mfpmath=sse -msse2 -fopenmp;
  gcc 14.2.0 (Debian 14.2.0-19), glibc 2.41. Intel Xeon Processor, 8 vCPU. No CUDA.
- **Tree:** not a git checkout on the box. Fingerprint e57a4cbe3f0f7fd4, by the pinned method (run in c/ before
  this report edit). 36,105 C lines (.c/.h under include src tests tools fuzz); about 5,100 new this batch.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.

## 16. 2026-11-29 Box batch: HeadlessMaze, gauntlet, injection, budget, ScaledPitMaze, Trace L1 (~8:41-9:30 AM ET, box only)
- **Workstation:** not touched. Tarballs left in place. No commits.
- **Stopped at a clean checkpoint** after step 1 and the Trace L1 half of step 2. Not started: StageB* (StageBDoorMaze
  923 lines + 7 headers; pchie_stageb_door_test 555 lines), research ConstraintSolver / MazeAdvisor / OwnMapPlans,
  and the RL engine (incl. rl/ResearchAdvisor). The C++ stageb_door tiny output is captured in
  /tmp/cppruns/pchie_stageb_door_test.tiny.txt (box /tmp, regenerable from build-orig).
- **Ported (pure C11, zero mutexes, static ranges):**
  - neml/neml.c (NEML, in-memory part): record layouts, Recorder, Ring, priors, Snapshot-from-bytes, junction and
    memory prior, GridTracker. NOT ported: the journal, store, SaveLock, write_receipt, Snapshot::take,
    inject/digest. The C++ SaveLock is an OS file lock (flock on POSIX, CRT byte lock on Windows), so it needs JD's
    ruling under "no locks" (locks-and-backends.md section 1). Until then the C driver reports
    neml_err "neml ledger write not in the C port yet" and receipt 0 wherever the C++ would record.
  - maze/headless_maze.c (HeadlessMaze, 1,048 C++ lines): budgets, mirror gate, tiptoe, loop guard, stream auth
    (TESLA bind), NEML tracker, memory prior, and a generic rl hook (MazeRl / ResearchAdvisor plug into it in step 3).
    Grid copies are deep on Pickup, because Pickup rewrites the key cell.
  - maze/mirror_sim.c additions: preview_request (fails cleanly as a gap), the pit_beside_path factory.
  - maze/gauntlet.c: GauntletChainTrace and InjectionChainAudit (one recording chain; keep_payloads for the audit),
    built as a chain observer so TESLA can still wrap it; DeterminismGauntlet. runtime/nemo_model.c gains
    pchie_nemo_set_dispatcher and pchie_join_dispatcher_new (the C++ set_dispatcher hook). A C++ worker exception
    maps to a job returning false, reported after the join.
  - maze/prompt_injection.c: InjectionSign and PromptInjection.
  - maze/budget_harness.c: BudgetHarness (node, tick and token budgets; BudgetExhausted records).
  - test_scaled_pit_maze: the unit driver and the real section (it was geometry only).
    **REAL-WEIGHT NOTE:** on the box, the real section runs on the tiny Gemma4 fixture, not on Little Nemo. That proves
    C == C++ on the same weights. Little Nemo's own 64x64 result needs the workstation weights.
  - trace/trace.c: TraceFacing, TraceStrength, Dividor, Multiplexor, probes, circuits and grades, SimTraceGrader,
    TraceL1Curriculum, TraceL1AnswerKey (readable file, canonical bytes, sha/fnv) and TraceL1Harness.
  - Makefile: header dependencies (-MMD -MP). Mid-batch, a stale object compiled against the old nemo_model struct
    broke the maze run. A header change now rebuilds every object that includes it.
- **Parity evidence (oracle: 7227c05 binaries in build-orig; goldens = the C++ stdout+stderr on build/tg/tiny.gguf):**
  - test_maze == pchie_maze_test (maze_tiny.txt, 67d0d2fa…dc90). Unit H_world 457668e7…8ec5, bfs=50, path=50.
  - test_maze --dump == parity/maze_driver_dump.cpp (maze_dump.txt, 870d7ce6…04e7). 134 configs:
    - 7 seeds;
    - mirror, tiptoe, loop guard;
    - node, tick, token and step budgets;
    - freeze retry, scaled 64x64, no chain.
  - test_mirror_sim == pchie_mirror_sim_test (33f648d5…8463).
  - test_gauntlet == pchie_determinism_gauntlet_test (54a250e1…ab5f).
    - Unit H_bolt de479b0a…9533 (3882 records).
    - Real (tiny) H_bolt 9932d9e1…aaba over 1, 2, 4, 8 and 16 dispatcher workers, one hash per row.
  - test_injection == pchie_prompt_injection_test (6122e72e…87a3). Poisoned == clean H_bolt, and no poison bytes in
    any payload.
  - test_budget == pchie_budget_timeout_test (df07915a…3125).
  - test_scaled_pit_maze == pchie_scaled_pit_maze_test with wall_clock_s masked (98bbf1fe…4ef0).
    - Path 478, avoid-BFS 470, 478 allowed / 0 refused.
    - Side log 3c49dcf3…7408.
    - The C unit driver takes 2.2 s; the C++ takes 8.7 s.
  - test_trace_grader == pchie_trace_grader_test (9475b099…d4dc).
  - test_trace_curriculum == pchie_trace_curriculum_test (7ed9b199…547e).
    - Draft key sha 32a5a928…520f.
    - The emitted P5_L1_DRAFT_ANSWER_KEY.txt is byte-identical to the C++ file.
- **make test (box, after `make clean`, MJ_HEMI=none):** exit 0 in 58 s.
  - model-test now cmp's every golden above.
  - `make scan` is clean.
  - `make windows` (clean build-win) exits 0, and every new test builds as an .exe.
- **thread-gate, identical at 1, 4 and 8 threads:**
  - g4_dump fa2e9c7a92ee458363191dfe82adc70c640ae1fdf981b6f8ef68aa4d7f265bea
  - generate run hash 0xA060E253FD5583D5
  - nq_dump 14a90910e7a22819f0ccde4fcd536eb4b93327b05f9e152b12bdbd180433a405
  - mcts_search 60d6128e314d02e14a0f71daf8b0807e7f86211d5bb1ee63e32c170090604dfe
  - rollouts 662c59d5387df18dbd186a85e76e8dea3aefe69486bd645ce96f8a1a52ffc060
  - harness_eval 13f48738eaf1699117c42410b7224b86de6ee1453b179bc09d1e56daf6416b11
  - research aa0bcb8d5a162cb82bcc6ae237ab24f0635cc1f0b1f3bfe97b560f9ee11805a0
  - maze 67d0d2fabe357b994d122adc92ee1bf22154391c682ea314d7a56e172584dc90 (new)
  - gauntlet 54a250e18a328999cfe78563334a5db5802f6f1fb6bb55447fc38a5bfdccab5f (new; it also swaps 1-16 dispatchers
    inside)
  - injection 6122e72e64e64556ada72948195a96b9768c7579ede1db682b6ea8742c4187a3 (new)
  - budget df07915a3490ccb2ab4f6b44c77c2e25b3764665582c463496de6b6f292f3125 (new)
  - trace_l1 7ed9b199fc68c6ff9d7f9b26a660601e2753be0688604850c3bb3b99ab8f547e (new)
  - hemi_probe d75e9053b46c715e94e2a2235105b4a2e7bcbf1be87cf5e07c6dcd78184b020c
  - Each new row is the sha256 of its tiny golden. So the output at 1, 4 and 8 threads equals the C++ output.
- **Build:** C11, -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fno-builtin -mfpmath=sse -msse2 -fopenmp
  (plus -MMD -MP for objects). gcc 14.2.0 (Debian 14.2.0-19), glibc 2.41. Intel Xeon Processor, 8 vCPU. No CUDA.
- **Tree:** fingerprint 62cff6394b17d995 (the pinned method, run in c/ before this report edit). 44,775 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.

## 17. 2026-11-29 Box batch: RL contract layers + RunCompare (~10:13-10:31 AM ET, box only)
- **Workstation:** not touched. No commits or pushes.
- **Already on disk at pickup (10:20 AM ET), verified this batch:** the RL contract layers listed as "next" at the
  10:13 checkpoint. `rl/rl_layers.c` and `tests/test_rl_contract.c` were present, `make test` already compared them
  to `tests/golden/rl_contract.txt`, and the C++ oracle `pchie_rl_contract_test` (run from src-orig so it finds the
  L6 stubs) is byte-identical to that golden (112 lines, sha256 5a3764fb857d5d0023c44e5fa671d225af13218555dc74e8d5c61551ad9c5dcd).
  Ported types: LeafValueSource (L1), BeliefState + CrutchAudit (L4), Options (L5), thin SymbolicPlanner + stub peer
  and LabelSchema (L6), HashMoveRecord, DecisionTupleVerify. Official-token 98/98 regression stays deferred, as in
  the C++. std::maps in BeliefState are sorted arrays. Coordinator thread only: no mutex, no atomic, no thread-gate
  row. The 10:13-10:20 work also left StageB sections 1-4, FailureTrace / TraceL1RetryHarness, and the RL engine core
  (RlCommon, RlSideChain, ForkScore, PlanMemory, UntrustedTokens, MazeRl) already passing; those were ledgered then
  and are not re-described here.
- **Ported this batch (pure C11, zero mutexes):**
  - `rl/run_compare.c` and `include/pchie_c/run_compare.h`: post-hoc reader for finished `[RLON]` maze-run logs.
    Ports `include/pchie/rl/RunCompare.h` (7227c05). `parse_kv` keeps a space-joined value when a token has no `=`
    (`err=step budget` does not swallow the next key). `judge_l1_separation` (Planner comparison) and `judge_l2_qbp`
    (Query-before-plan) plus `mem_path_under_scratch` (L2 store paths must sit under `<root>/scratch/rl/mem/`).
    Nothing here feeds a run or touches a chain.
  - `tests/test_rl_run_compare.c`: port of `tests/rl/pchie_rl_run_compare_test.cpp`, same output line for line,
    including the real 2026-11-12 fixtures and the edited planner-comparison cases. In `CORE_TESTS`; `model-test`
    cmp's the golden.
- **Parity evidence (oracle: the 7227c05 C++ binary `build-orig/pchie_rl_run_compare_test`):**
  - test_rl_run_compare stdout == pchie_rl_run_compare_test (golden tests/golden/rl_run_compare.txt, sha256
    57851a4a8b373ca0421ea0720dfbbbd0978f93e42503a725d63522fd811ee915): 23 passed, 0 failed. Includes the
    `(-4.4%)` forwards cut and both verdict blocks (`L2_ENGAGED_WALK_UNCHANGED`, `NO_SEPARATION_SAME_WALK`).
- **make test (box, MJ_HEMI=none):** exit 0. `make scan` clean (no pthread mutex/cond/sem symbols, no C++/Python/CUDA
  outside src/cuda).
- **thread-gate, identical at 1, 4 and 8 threads (unchanged; RunCompare does not thread):**
  - g4_dump fa2e9c7a92ee458363191dfe82adc70c640ae1fdf981b6f8ef68aa4d7f265bea
  - generate run hash 0xA060E253FD5583D5
  - nq_dump 14a90910e7a22819f0ccde4fcd536eb4b93327b05f9e152b12bdbd180433a405
  - mcts_search 60d6128e314d02e14a0f71daf8b0807e7f86211d5bb1ee63e32c170090604dfe
  - rollouts 662c59d5387df18dbd186a85e76e8dea3aefe69486bd645ce96f8a1a52ffc060
  - harness_eval 13f48738eaf1699117c42410b7224b86de6ee1453b179bc09d1e56daf6416b11
  - research aa0bcb8d5a162cb82bcc6ae237ab24f0635cc1f0b1f3bfe97b560f9ee11805a0
  - maze 67d0d2fabe357b994d122adc92ee1bf22154391c682ea314d7a56e172584dc90
  - gauntlet 54a250e18a328999cfe78563334a5db5802f6f1fb6bb55447fc38a5bfdccab5f
  - injection 6122e72e64e64556ada72948195a96b9768c7579ede1db682b6ea8742c4187a3
  - budget df07915a3490ccb2ab4f6b44c77c2e25b3764665582c463496de6b6f292f3125
  - trace_l1 7ed9b199fc68c6ff9d7f9b26a660601e2753be0688604850c3bb3b99ab8f547e
  - retry b497d6cde81d8e5b21abaeb47e4e439806c107e51c7d1341c8c86d8c7db2c85c
  - maze_rl 4215c8fa9f706255aadeb85e7ddd6b785a11484d2869b383a8dd186ecc76c540
  - hemi_probe d75e9053b46c715e94e2a2235105b4a2e7bcbf1be87cf5e07c6dcd78184b020c
- **Build:** C11, -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fno-builtin -mfpmath=sse -msse2 -fopenmp
  (plus -MMD -MP for objects). gcc 14.2.0 (Debian 14.2.0-19), glibc 2.41. Intel Xeon Processor, 8 vCPU. No CUDA.
- **Tree:** fingerprint 3c6c9f8773918d05 (the pinned method, run in c/ before this report edit). 50,327 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** StageBDoorMaze (so the unit-driver and real sections of pchie_stageb_door_test can run), then research
  ConstraintSolver, MazeAdvisor and OwnMapPlans. Not ported: ResearchAdvisor, the large pchie_rl_l1l2_test, NCM
  leftovers if any, Tesla/NEML ledger I/O (OS file lock still needs a ruling), anchoring, vision, remaining tools,
  and the CUDA-to-c/accel/ move (last).

## 18. 2026-11-29 Box batch: StageBDoorMaze unit driver (~10:31-10:40 AM ET, box only)
- **Workstation:** not touched. No commits or pushes.
- **Ported (pure C11, zero mutexes):**
  - `src/trace/stageb_maze.c` and `include/pchie_c/stageb_maze.h`: StageBDoorMaze. HTN domain (ClearSections),
    official PUCT navigation over the Stage B grid (same mixed-prior scoring as HeadlessMaze, via
    `pchie_hm_mixed_prior_score`), door answers through `pchie_sb_resolve` / `pchie_sb_attempt_model`, Mirror-Sim
    commits, loop guard v2 (on by default), TESLA/attestation session (on by default). Failed-actuation retry and
    the identical-retry stop are implemented but off by default, as in the C++.
  - `tests/test_stageb_door.c`: unit-driver section added (right answers, always-dividor, always-multiplexor).
    `make test` compares `test_stageb_door --unit` with `wall_clock_s` masked.
- **Deliberately not finished in this batch:**
  - The real Little Nemo / tiny-model section (`pchie_sb_maze_run` exists; the test does not call it yet). Confirm
    whether `/tmp/cppruns/pchie_stageb_door_test.tiny.txt` was captured on Little Nemo or on tiny.gguf before
    using it as a tiny golden.
  - MazeRl traits / `decide` for the Stage B grid (`set_rl` is stored; the decide path is not wired).
  - NEML tracker and receipt write: `pchie_neml_tracker` is `pchie_maze`-only, and `write_receipt` is not ported
    yet (same gap as HeadlessMaze). Unit tests do not record (`neml_record_unit` defaults off; no model).
- **Parity evidence (oracle: 7227c05 `build-orig/pchie_stageb_door_test --unit`):**
  - 68 lines identical after masking `wall_clock_s=…` (golden tests/golden/stageb_door_unit.txt, sha256
    79fd252a0436d8893be694a1c2196f59d36639116ed3d6559e63a85d1943e77f). Unit right-answers: ok=1 win=1 path=40
    steps=42 cap=168 bfs=42 attempts=1/1. Always-dividor: stall at door 1, attempts=1/141, steps=168. Always-
    multiplexor: stall at door 0, attempts=156/0, steps=168, wall_clock_s=0.000 (the C++ passes 0.0).
- **make test (box, MJ_HEMI=none):** exit 0. `make scan` clean.
- **thread-gate, identical at 1, 4 and 8 threads (unchanged; the unit driver is single-coordinator):**
  - g4_dump fa2e9c7a92ee458363191dfe82adc70c640ae1fdf981b6f8ef68aa4d7f265bea
  - generate run hash 0xA060E253FD5583D5
  - nq_dump 14a90910e7a22819f0ccde4fcd536eb4b93327b05f9e152b12bdbd180433a405
  - mcts_search 60d6128e314d02e14a0f71daf8b0807e7f86211d5bb1ee63e32c170090604dfe
  - rollouts 662c59d5387df18dbd186a85e76e8dea3aefe69486bd645ce96f8a1a52ffc060
  - harness_eval 13f48738eaf1699117c42410b7224b86de6ee1453b179bc09d1e56daf6416b11
  - research aa0bcb8d5a162cb82bcc6ae237ab24f0635cc1f0b1f3bfe97b560f9ee11805a0
  - maze 67d0d2fabe357b994d122adc92ee1bf22154391c682ea314d7a56e172584dc90
  - gauntlet 54a250e18a328999cfe78563334a5db5802f6f1fb6bb55447fc38a5bfdccab5f
  - injection 6122e72e64e64556ada72948195a96b9768c7579ede1db682b6ea8742c4187a3
  - budget df07915a3490ccb2ab4f6b44c77c2e25b3764665582c463496de6b6f292f3125
  - trace_l1 7ed9b199fc68c6ff9d7f9b26a660601e2753be0688604850c3bb3b99ab8f547e
  - retry b497d6cde81d8e5b21abaeb47e4e439806c107e51c7d1341c8c86d8c7db2c85c
  - maze_rl 4215c8fa9f706255aadeb85e7ddd6b785a11484d2869b383a8dd186ecc76c540
  - hemi_probe d75e9053b46c715e94e2a2235105b4a2e7bcbf1be87cf5e07c6dcd78184b020c
- **Build:** C11, -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fno-builtin -mfpmath=sse -msse2 -fopenmp
  (plus -MMD -MP for objects). gcc 14.2.0 (Debian 14.2.0-19), glibc 2.41. Intel Xeon Processor, 8 vCPU. No CUDA.
- **Tree:** fingerprint a9632f7739b6dffe (the pinned method, run in c/ before this report edit). 51,557 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** (done in sections 19–20 below).

## 19. Stage B real section (`pchie_sb_maze_run`) and the Tesla/NEML lock ruling (box, 10:42–10:47 AM ET)

- **Ported:**
  - Tesla/NEML OS file-lock ruling written into `c/notes/locks-and-backends.md` section 1 as a reversible
    deviation (JD can overrule): no file lock. Each ledger file has one writer — the process that opens it for
    writing. Writes go to a temp file, fsync, then an atomic rename. Appends are a single `write()` with
    `O_APPEND`. A second writer is refused with a clear error instead of waiting. Output bytes must still match
    the C++. Journal / store / `write_receipt` / `Snapshot::take` were not ported in this batch; they follow this
    rule when they are.
  - `tests/test_stageb_door.c`: the real Little Nemo section (`pchie_sb_maze_run`, `init_cache(128, 8)`, join
    dispatcher, loop guard / TESLA / attest flags, two Mirror-Sim runs, attempts, side-log sha/fnv, H_world, live
    pages). `--workers`, `--loop-guard`, and `pchie_parse_stream_auth_flags` match the C++. Core-test without
    `PCHIE_MODEL` skips the real section and stays green (C++ would FAIL).
  - `tests/golden/stageb_door_tiny.txt`: regenerated on the box from
    `build-orig/pchie_stageb_door_test --workers 8` with `PCHIE_MODEL=<tiny.gguf>`
    (sha256 `16fddefeb818067e131f62da81b56fc4be09f7be0ad32b523973cb457017c1a1`). `/tmp/cppruns/*.tiny.txt` were
    treated as unverified and not used. `wall_clock_s` is masked. `make test` model-test compares the C port with
    `--workers 8` against this golden.
- **Deliberately not finished in this batch:** MazeRl decide for Stage B (section 20); NEML tracker / `write_receipt`;
  research ConstraintSolver, MazeAdvisor, OwnMapPlans; ledger I/O and anchoring.
- **Parity evidence (oracle: 7227c05 `build-orig/pchie_stageb_door_test --workers 8` on tiny.gguf):**
  - 82 lines identical after masking `wall_clock_s=…` (golden sha256
    615457201f437119d727c81c1e88f62b1ec5747cca98d1591c6285dbbd90e7eb). Real run1/run2: ok=1 win=1 path=40
    steps=42 cap=168 bfs=42 attempts=1/1, loop-guard triggers 0/0, proposed dividor then multiplexor.
    side_log sha256=9a116bd67c930b973e69e1a699b8653920cb121b8c47008d749ca3e56426a8ec fnv=0x94FB10A84E9CCF60.
    H_world sha256=7587ad56f229dd9f6ca94390950217eb94cd6e55e38f9310907a16e49ea6e5c1 fnv=0xA5522298CE172A28.
    live_pages start=0 end=0. C wall times were ~0.10s / 0.13s vs C++ ~2.37s / 1.66s (bytes match after masking).
- **make test (box, MJ_HEMI=none):** exit 0. `make scan` clean.
- **thread-gate, identical at 1, 4 and 8 threads (unchanged; no new row — the workers= line is pinned to 8 in
  model-test, not hashed in the gate):**
  - g4_dump fa2e9c7a92ee458363191dfe82adc70c640ae1fdf981b6f8ef68aa4d7f265bea
  - generate run hash 0xA060E253FD5583D5
  - nq_dump 14a90910e7a22819f0ccde4fcd536eb4b93327b05f9e152b12bdbd180433a405
  - mcts_search 60d6128e314d02e14a0f71daf8b0807e7f86211d5bb1ee63e32c170090604dfe
  - rollouts 662c59d5387df18dbd186a85e76e8dea3aefe69486bd645ce96f8a1a52ffc060
  - harness_eval 13f48738eaf1699117c42410b7224b86de6ee1453b179bc09d1e56daf6416b11
  - research aa0bcb8d5a162cb82bcc6ae237ab24f0635cc1f0b1f3bfe97b560f9ee11805a0
  - maze 67d0d2fabe357b994d122adc92ee1bf22154391c682ea314d7a56e172584dc90
  - gauntlet 54a250e18a328999cfe78563334a5db5802f6f1fb6bb55447fc38a5bfdccab5f
  - injection 6122e72e64e64556ada72948195a96b9768c7579ede1db682b6ea8742c4187a3
  - budget df07915a3490ccb2ab4f6b44c77c2e25b3764665582c463496de6b6f292f3125
  - trace_l1 7ed9b199fc68c6ff9d7f9b26a660601e2753be0688604850c3bb3b99ab8f547e
  - retry b497d6cde81d8e5b21abaeb47e4e439806c107e51c7d1341c8c86d8c7db2c85c
  - maze_rl 4215c8fa9f706255aadeb85e7ddd6b785a11484d2869b383a8dd186ecc76c540
  - hemi_probe d75e9053b46c715e94e2a2235105b4a2e7bcbf1be87cf5e07c6dcd78184b020c
- **Build:** C11, -Wall -Wextra -Werror -O2 -ffp-contract=off -fno-fast-math -fno-builtin -mfpmath=sse -msse2 -fopenmp
  (plus -MMD -MP for objects). gcc 14.2.0 (Debian 14.2.0-19), glibc 2.41. Intel Xeon Processor, 8 vCPU. No CUDA.
- **Tree:** fingerprint 7aa9ec1a4aff16a2 (the pinned method, run in c/ before this report edit). 51,724 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.

## 20. Stage B MazeRl decide (box, 10:47–10:51 AM ET)

- **Ported:**
  - `src/trace/stageb_maze.c`: `MazeTraits<StageBDoorGrid>` as a `pchie_maze_traits` table — struct copy (the
    grid is a fixed-size value), `legal` / `apply` / `goal` / `oracle_value` (`pchie_sb_maze_value`),
    `official_edges` / `official_pick` (the existing Stage B PUCT helpers), `rl_obs_text` (5×5 view, Door0 /
    Door1 / Exit targets), `state_key` (`lg_key`), no `unsafe` (this fixture has no pits), no research view.
  - `drive_nav` calls `pchie_maze_rl_decide` when `set_rl` is engaged (points the hook at the maze's loop guard,
    chain is null, then `commit_nav` + `after_commit`), matching the C++. Official runners never set rl.
- **Deliberately not finished in this batch:** no official C++ test engages Stage B MazeRl, so there is no new
  golden for this path. NEML tracker / `write_receipt` for both mazes; research ConstraintSolver, MazeAdvisor,
  OwnMapPlans; NCM leftovers, Tesla/NEML ledger I/O, anchoring.
- **Parity evidence:** `test_stageb_door --unit` and the tiny.gguf real section (`--workers 8`, timings masked)
  are still identical to the section 18 / 19 goldens (official path does not set rl).
- **make test (box, MJ_HEMI=none):** exit 0. `make scan` clean.
- **thread-gate:** identical at 1, 4 and 8 threads; hashes unchanged (same list as section 19).
- **Build:** same as section 19.
- **Tree:** fingerprint ff6644229066168b (the pinned method, run in c/ before this report edit). 51,802 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** (tracker done in section 21; `write_receipt` still open).

## 21. Stage B NEML tracker (box, 10:52–10:56 AM ET)

- **Ported:**
  - `pchie_neml_tracker_begin_g` / `pchie_neml_tracker_step_g` plus `pchie_neml_grid_ops` (x, y, at_exit,
    open_moves) and a `special` callback. This is the C++ `GridTracker` template (HeadlessMaze and Stage B).
    The existing `pchie_maze` wrappers are unchanged; HeadlessMaze still uses them.
  - Stage B: `pchie_sb_maze` holds a tracker; `commit_nav` records the four salience triggers after each
    committed nav step (fork pivot, dead end, visual recovery, exit found; special = adjacent to a door).
    `run_common` begins the tracker, then fills `neml_events` / `neml_forks` / `neml_dead_ends`.
- **Deliberately not finished in this batch:** `write_receipt` for HeadlessMaze and Stage B. When a run would
  record (model run, or `neml_record_unit`), the C port still reports `neml_err` `PCHIE_NEML_NOT_PORTED` and
  receipt id 0, and writes nothing. Official stdout goldens do not print those fields. Ledger I/O under the
  no-lock ruling (temp+fsync+rename, O_APPEND, refuse a second writer) is next, then research ConstraintSolver,
  MazeAdvisor, OwnMapPlans, NCM leftovers, Tesla/NEML ledger I/O, anchoring.
- **Parity evidence:** `test_stageb_door --unit`, the tiny.gguf real section (`--workers 8`, timings masked),
  and `test_maze` on tiny.gguf are still identical to the existing goldens (the tracker is side-only; official
  runners do not print receipt fields).
- **make test (box, MJ_HEMI=none):** exit 0. `make scan` clean.
- **thread-gate:** identical at 1, 4 and 8 threads; hashes unchanged (same list as section 19).
- **Build:** same as section 19.
- **Tree:** fingerprint 9a49067ab6d23764 (the pinned method, run in c/ before this report edit). 51,872 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** (write_receipt and NEML ledger I/O done in section 22).

## 22. NEML ledger I/O and write_receipt (box, 10:56–11:17 AM ET)

- **Ported:**
  - `c/src/neml/neml_io.c` plus the I/O API in `include/pchie_c/neml.h`: process/env/CLI config and paths,
    exclusive writer claim (`O_CREAT|O_EXCL` on `<dir>/<name>`, no flock, no wait; unlink on release),
    `write_file_atomic` (temp + fsync + rename), journal check/append (`O_APPEND` + one `write()` of the
    whole line), `load_checked` / `save_checked`, `journal_repair_tail` (exclusive backup, truncate to
    `good_bytes`), ring and chat apply, `write_receipt` (mkdir, claim, load, `time(NULL)` timestamp, save,
    atomic priors file), chat load/write-back, `Snapshot::take`, digest (token cap, oldest-first drop,
    priors, chat notes), `memory_block`, query helpers (`runs_for` / `events` / `recent_outcomes`), and
    the `--neml-inject` gates (`PCHIE_ALLOW_NEML_INJECT` off by default; `--out` must stay under a
    `scratch*` folder after a lexical weakly_canonical walk of `..`).
  - HeadlessMaze `neml_write` and Stage B `run_common` call `pchie_neml_write_receipt` when recording is
    on (model run or `neml_record_unit`, and `cfg->record`). Receipt info matches the C++ (maze_key/seed/w/h,
    path_kind maze vs stageb, flags model/memory-prior, notes "maze ok" / "maze <err>" or "stage b ok" /
    "stage b <err>"). `set_neml_config` / `set_neml_record` / `set_neml_record_unit` are on both structs
    (borrowed `const pchie_neml_config *`; NULL uses `process_config()`).
  - `tests/test_neml.c` is in CORE_TESTS (no model). Goldens: `tests/golden/neml_nomodel_cpp.txt` is the
    verified no-model C++ oracle from `build-orig/pchie_neml_test` (81 lines, stand-in tokenizer, full
    block 351 tokens, seed 1 unit run steps=50 events=1 forks=0 dead_ends=0 exit=1). `neml_nomodel.txt`
    is the C stdout. `core-test` compares them after dropping the six lock-section lines, then cmps the
    full C stdout to the C golden.
- **Lock-section deviation (documented, reversible, see locks-and-backends.md):** the C++ waits on an OS
  file lock (up to ~10 s) and serializes concurrent savers ("all chained, none lost"). The C port refuses
  a second writer immediately with `PCHIE_NEML_BUSY` ("ledger busy: another writer already has this ledger
  open"). The six check lines differ; the other 75 lines are byte-identical to the C++ oracle, including
  journal/tamper/repair/chat/inject and the seed-1 junction line
  `junction (3,14) step 15 dir E: plain steps=50, with memory steps=200 nudges=1118`. Concurrent C tests
  check that successful writes are chained and the ledger stays consistent, not that all 60/40 attempts
  land. A stale claim file after a crash refuses until it is removed (caveat; JD can overrule).
- **Official tests do not write the user ledger:** `Makefile` sets `PCHIE_NEML=0` on every `PCHIE_MODEL=...`
  invocation in `model-test` and `thread-gate`. `test_neml` uses throwaway dirs under
  `/tmp/pchie-neml-test/` and never touches the process default dir. Official maze/Stage B goldens are
  unchanged (they do not print receipt fields; unit runs have `neml_record_unit` off).
- **Parity evidence:** `test_neml` PASS (0 failures). Non-lock lines identical to the C++ no-model oracle.
  Official unit/tiny maze and Stage B goldens unchanged. `make test` exit 0. `make scan` clean.
- **thread-gate:** identical at 1, 4 and 8 threads. No hashes new or changed. 15 rows (same list as section 19).
- **Build:** same as section 19.
- **Tree:** fingerprint c755d957657cd083 (the pinned method, run in c/ before this report edit). 54,425 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** research ConstraintSolver, MazeAdvisor and OwnMapPlans + the research test sections
  `constraint_solver`, `maze_wiring`, `own_graph`, `plan_wiring`. Then NCM leftovers, TeslaWatcher, the
  separate Anchoring module, optional vision, remaining tools. (NEML ledger I/O and journal line-hash
  pinning are done in this section.)

## 23. ConstraintSolver, MazeAdvisor and OwnMapPlans (box, 11:19–11:37 AM ET)

- **Ported:**
  - `c/src/research/constraint.c` and `include/pchie_c/constraint.h` (~905 lines): Stage B logic-gate door
    solver and SMT-LIB2 (`pchie_gate_door_solve` / `pchie_gate_door_smt2`); gated-graph BFS over
    `(node, keys held, doors open)` with a fixed action order (pickup keys, open doors, moves by neighbour
    id); plan describe and SMT-LIB2; optional pinned Z3 (`smt.random_seed=0`, `sat.random_seed=0`, step
    rlimit default 20_000_000, never wall time; SHA-256 of the binary and companions must match or the
    check is refused); OwnSight (sorted `uint64` place-key sets), `pchie_build_own_graph` (one key opens
    every door; a held key is modelled as a key at the start node; goal is an exit if seen else a shut
    door), `pchie_first_plan_act`, and `pchie_own_map_tree` (ToT over move plans on his own map; thought
    text is concatenated `"N"+"E"="NE"` with no spaces). The peer only reports; it never moves Nemo.
    Coordinator thread only: no mutex. Positions are relative to where he first stood.
  - `c/src/research/maze_advisor.c` and `include/pchie_c/maze_advisor.h` (~556 lines): the six research
    layers (Go-Explore, look-ahead on frozen dynamics, step scorer record/enforce, Reflexion, Tree of
    Thoughts, constraint peer) as one `pchie_research_advisor` for the grid-maze decide loop. Optional
    pinned Z3 checks plan length (sat at L, unsat at L-1) or unsat at H=min(nodes*3+2, 64). Side-log
    bodies are JSON objects without a closing brace; `pchie_side_log_append` adds prev and sha256.
    Jobs for ToT go through `pchie_dispatcher` (JoinJobDispatcher); results are identical at every
    thread count. Official runners never set an advisor. Stage B still has no research view: an engaged
    advisor fails closed with `"view"` in err (expected, same as the C++).
  - `tests/test_research.c` now includes `test_constraint_solver`, `test_maze_wiring`, `test_own_graph`
    and `test_plan_wiring`, plus `run_b1` / `run_with` and `--z3=` / `--z3-sha=` / `--z3-lib=` CLI.
    `tests/golden/research_lines.txt` is the 22 `^  ` lines from a verified no-z3 C++ oracle
    (`build-orig/pchie_research_test --unit`, captured on the box).
- **Parity evidence:** `test_research` 113 passed, 0 failed. All 22 printed lines are byte-identical to
  the C++ `--unit` oracle (no `--z3`): including stage B door 0 (`SB-3F9A` / dividor), flags-off B1
  `a4f229b6c7bd7d9e` / Stage A `bf42ffa77b707148`, B1 Go-Explore actions `c7859c8f491c814d` side
  `7c15e2ed41286b50`, look-ahead sha `bf628ecd052dd463`, B1 Go-Explore 4-seed fold `cc3365c47bd19c85`,
  and B1 planners 4-seed fold `27522c95b4118481`. `make test` exit 0 (`research: every printed line
  identical to the C++ test`). `make scan` clean.
- **thread-gate:** identical at 1, 4 and 8 threads. No hashes new or changed. 15 rows (same list as
  section 19). The `--workers N` path is still the Go-Explore 64-maze fold + ToT digest (research
  `aa0bcb8d5a162cb82bcc6ae237ab24f0635cc1f0b1f3bfe97b560f9ee11805a0`).
- **Build:** same as section 19. Pinned Z3 is optional and off in default `make test`.
- **Tree:** fingerprint 794e16b66974b12c (the pinned method, run in c/ before this report edit). 56,575 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** NCM leftovers, then TeslaWatcher and the separate Anchoring module, then the remaining tools.
  Vision is optional and comes last. (Continued in section 24.)

## 24. NCM leftovers confirmed done; TeslaWatcher (box, 11:38–11:52 AM ET)

- **NCM leftovers:** no new NCM code. All five C++ NCM headers were already in the tree:
  NcmConcept, NcmCandidateGenerator, NcmMethodBinder and NcmSpanTrie in `c/src/core/ncm.c` +
  `include/pchie_c/ncm.h`; NcmSpanProposer as `pchie_ncm_span_propose` in `pch_stack`.
  `test_ncm_candidate` and `test_ncm_join` (including "real: NcmSpanProposer gives 4 spans,
  deterministic") were already in MODEL_TESTS. The 11:37 "next" row was stale; locks-and-backends
  row 6 is marked DONE in this checkpoint.
- **Ported (TeslaWatcher):**
  - `c/include/pchie_c/tesla_watcher.h` and `c/src/auth/tesla_watcher.c` (~490 lines): port of
    TeslaWatcher.h. Arrival order of `accept_*` is the clock, never a wall clock. A step is safe
    only if it arrived before its interval key was disclosed. Late cannot be proven honest. A bad
    MAC fails that step and nothing later is released. Gaps are never smoothed. A wrong-key
    disclosure fails authenticity and stops. `note_end_of_steps` is one-shot; a second call or a
    step after it is AfterEnd and fails the stream. Bounds match the C++: `PCHIE_TESLA_MAX_STEPS`
    1<<24, `MAX_GAP_INDICES` 1024, `MAX_FLAGS` 1024, default `max_intervals` 4096. Coordinator
    thread only: no mutex. Constructor failures (schedule, commitment not 32 bytes, max_intervals
    out of range) return false with the C++ message.
  - TeslaStream parse/writer in `stream_auth.h` / `stream_auth.c`: `pchie_tesla_unhex`,
    `pchie_tesla_parse_step_line` / `parse_disclose_line` (rebuild the canonical line and require
    an exact match), `pchie_tesla_writer` (header, steps, disclosures, end-steps).
  - `c/tools/pchie_tesla_watcher.c`: port of pchie_tesla_watcher.cpp. Exit 0 only if
    authentic && all_verified; 1 if the stream does not verify; 2 if unreadable or malformed
    (overlong line > 4096, file > 64 MiB, bad header, parse error). Header
    `pchie.tesla.v1.stream` + commitment/I/d; lines `step|...`, `disclose|...`, `end-steps`.
  - `c/tests/test_tesla_stream.c` (+ `test_tesla_stream_tail.c`): port of
    pchie_tesla_stream_test.cpp, including `--watcher PATH` (wired in `core-test` as
    `$(BUILD)/test_tesla_stream --watcher $(BUILD)/pchie_tesla_watcher`). 71 checks: neutrality
    goldens, honest 40/36, workers digest, byte-flip / injection / drop / late / early disclosure
    / wrong key, watcher CLI (including Helia far-step / garbage / badhdr / longline),
    attestation, flags, official 16x16 maze hashes, duplicate / out-of-range / too-long /
    AfterEnd, bounded 16.7M gap report, step 268435455, full-length 32768, trailing-keys-only,
    exact key repeat vs wrong/above-range keys, and seed OS/dev-insecure/forged/short/flat/
    installed/no-rng/zero-rng plus maze seed neutrality. No new thread-gate row: the 1/2/4/8/16
    workers check overwrites payload so it does not depend on worker count.
- **Parity evidence:** `test_tesla_stream` 71 passed, 0 failed. All 73 printed lines are
  byte-identical to `build-orig/pchie_tesla_stream_test --watcher build-orig/pchie_tesla_watcher`
  after masking the full-length `%.0f ms` timing. Official maze 16x16 action hash
  `0c21184625c3c03b8cfb4259213604f731098618cbbb578e0473eaa44333aa4e` and chain head
  `de479b0a2dd6c4ad69dc379c34139a3a64a7a27d6c9074d59e22a6b632e79533` unchanged with TESLA
  on or off. Neutrality goldens unchanged (v1 head
  `f4c122234f3fd97c5c495a028af4c62c593e0b6865c239c155e2643d2c5f2445`, ratchet head
  `a781fda17ae8a2228d5f03431aa78b933837c02ee206e7ea571fce54a1601c29`). Watcher CLI exits:
  honest 0, flipped 1, far step at I=65536 exits 1, garbage/badhdr/longline exit 2.
  `make test` exit 0. `make scan` clean.
- **thread-gate:** identical at 1, 4 and 8 threads. No hashes new or changed. 15 rows (same list as
  section 19).
- **Build:** same as section 19.
- **Tree:** fingerprint 2abb7037077b4699 (the pinned method, run in c/ before this report edit). 58,535 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** the separate Anchoring module, then the remaining tools (ternary_measure and leftovers).
  Vision is optional and comes last. (Continued in section 25.)

## 25. Anchoring (box, 11:53 AM–12:24 PM ET)

- **Ported:**
  - `c/include/pchie_c/anchor.h`, `c/src/anchor/anchor_fs.c`, `anchor.c`, `anchor_cli.c`,
    `c/tools/pchie_anchor.c`. Side tool only: reads finished-run artifacts, never feeds a run,
    never upgrades a label, no network. In-house Sha256/HmacSha256. Merkle log in the manner of
    RFC 9162 (inclusion and consistency proofs, signed tree heads). Witness cosignatures after
    the Sigsum design. Safety-number fingerprint (60 digits in 12 groups of 5; 5200-round
    iterated SHA-256). Signatures are a stateful hash-based scheme modeled on RFC 8554
    (LMS/LM-OTS, SHA-256, n=32, w=4, p=67, ls=4, h=10, 1024 leaves, sig 2500 bytes); not claimed
    interoperable with RFC 8554. Coordinator thread only: no mutex.
  - File lock: the C++ ExclusiveFileLock (blocking flock / LockFileEx) is not used, same
    reversible ruling as NEML (locks-and-backends.md). Exclusive writer claim (`O_CREAT|O_EXCL`,
    no wait); temp+fsync+rename; `O_APPEND` appends; a second writer is refused with
    `PCHIE_ANCHOR_BUSY` ("anchor busy: another writer already holds this lock"). A stale claim
    file after a crash refuses until it is removed (documented caveat; JD can overrule). Signing
    persists next_q+1 under the claim, then signs with the pre-increment key (a crash after
    reservation wastes one leaf, never reuses one). `sign_persist` rebuilds the 1024-leaf tree
    from the seed (correct, slower than the C++ vector copy of T).
  - `c/tests/test_anchor_unit.c`: 89 CHECKs (SHA-256, HMAC, HKDF, Merkle inclusion/consistency
    including RFC 9162 example sizes and out-of-range refusals, HBS sign/verify/rebuild,
    fingerprint, v1 record round-trip). Prints only FAIL lines, `keygen_s=`, and
    `UNIT PASS 89 passed, 0 failed`.
  - `c/tests/test_anchor_verifier.c`: port of anchor_verifier_test.cpp, 37 checks. Invokes
    `pchie_anchor_main` in-process (stdout/stderr captured via a temp file). Concurrent sign
    and emit retry on `PCHIE_ANCHOR_BUSY` in the test only, so all 32 signatures and 24+1
    emits still land and the check text matches C++. `core-test` runs
    `test_anchor_verifier $(BUILD)/anchor-verifier-tmp tests/golden/anchor_policy $(BUILD)/pchie_anchor`.
  - Policy goldens: `c/tests/golden/anchor_policy/{bench.txt,three-way.txt}`.
- **Parity evidence:** `test_anchor_unit` 89 passed, 0 failed; stdout identical to
  `build-orig/pchie_anchor_unit_test` after masking `keygen_s=` (sig_bytes=2500,
  fp_sample=`49859 30451 87249 37880 23294 91296 26185 15054 06891 45008 82945 96519`).
  `test_anchor_verifier` 37 passed, 0 failed. All `[ANCHOR]` lines and the
  `ANCHOR-VERIFIER: 37 passed, 0 failed` summary are byte-identical to
  `build-orig/pchie_anchor_verifier_test`. Thread-neutral seals_sha256 / head / root at
  1/2/4/8/16 workers are identical to C++ after masking the racy
  `arrivals_out_of_canonical_order=` diagnostic (`seals_sha256=02c9187a8c167f6e`
  `head=e518c39faa41ecc0` `root=a7ce5157c60d6586`). Fingerprint generations match C++
  (v1 `10946 64075 96542 49169 15837 49247 60686 95747 96227 50449 55335 59234`,
  v2-ratchet `33334 97967 86772 93896 18068 91284 71108 37246 80202 15836 74833 14654`,
  v2-ratchet-salted `11005 00572 67279 75257 74075 84678 14791 13954 04942 45719 47183 50629`).
  v1 record hash `3a1cb1fa7e8cf4851771926397e53b40b53e708d66cacd6f85bdd37e49a99606`. Show()
  dumps are not compared byte-for-byte (STH `timestamp_utc` is `now_utc()`, signatures and
  paths change between runs). `make test` exit 0. `make scan` clean.
- **thread-gate:** identical at 1, 4 and 8 threads. No hashes new or changed. 15 rows (same list as
  section 19). Anchoring does not add a row: official runners never call the tool; the
  thread-neutrality payloads are index-deposited and folded in index order.
- **Build:** same as section 19.
- **Tree:** fingerprint 984c1cb8ca944a29 (the pinned method, run in c/ before this report edit). 63,010 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** remaining tools (ternary_measure and leftovers; AtomicPool replaced by static ranges).
  Vision is optional and comes last.

## 26. Remaining tools (box, 12:25–12:44 PM ET)

- **Pickup:** 12:24 PM ET anchoring checkpoint (`984c1cb8ca944a29`). Remaining tools:
  `pchie_ternary_measure` and leftovers, AtomicPool replaced by static ranges, byte-identical
  against `build-orig`. Vision last and optional. Box only; no commits or pushes;
  TheWorkstation not touched.
- **What landed:**
  - `c/tools/pchie_ternary_measure.c` (1,245 lines): port of `tools/pchie_ternary_measure.cpp`
    (709 lines at 7227c05). CLI is the same: `pchie_ternary_measure <scales|accum|pack|softmax|norm|all>
    [threads, default 4, clamped 1..8]`. mt19937_64 seed/extract and the Gaussian / Laplacian /
    Student-t(4) transforms are compiler-identical to libstdc++. M1–M4 tables (scales, accum,
    packing density / bits-match / zero-skip percentages, softmax, RMSNorm including worst-case
    `ok, y[0] = 0.992279` / `1023.9980`) are byte-identical to `build-orig/pchie_ternary_measure all 4`.
    Timings are masked in the golden (`c/tests/mask_ternary_measure.awk`,
    `c/tests/golden/ternary_measure_all_masked.txt`): converter-cost ns; M3.2 throughput cols;
    M3.3 median ms / weights per ns / packed GB/s and activation-prep times, keeping
    “Bits match reference”; M3.4 ms / speed-up, keeping any “ (BITS DIFFER)”; scalar-speed ns;
    section run time. AtomicPool (dynamic `std::atomic<int> next`) is replaced by static ranges:
    worker `w` owns `[w*count/n, (w+1)*count/n)`, pthreads, join in index order, max 8 workers.
    Used only in M3.3 multi-thread GEMV over pre-built row slices. Every kernel printed
    `yes` for bits-match; no `BITS DIFFER`. The tool is not a new thread-gate row (timings only;
    official runners never call it; bits-match is intra-run).
  - Leftovers, all compared to `build-orig`:
    - `c/tools/pchie_neml.c`: `--status`, `--block [--cap N]`, `--priors`, `--verify [--expect SEQ:SHA]`,
      `--repair-tail`, `--neml DIR`. Same exclusive-writer ruling as the library (`PCHIE_NEML_BUSY`,
      no flock). Usage, empty-dir `--status` / `--priors` / `--verify` / `--repair-tail` identical
      (ledger path masked in the test). `--block` still needs Little Nemo’s tokenizer
      (`PCHIE_MODEL` or the default model).
    - `c/tools/pchie_plug_server.c`: JSON stdin/stdout gym adapter server. `list` / `make` /
      `reset` / `step` / `grade` / `close` session on `lithokraft.maze.b1` (and the other three
      plugs, checked off to the side) identical to the C++ tool. No Python gym test added
      (parked pending JD’s go).
    - `c/tools/pchie_research_tool.c`: `verify LOG` and `freeze OUT LOG [LOG ...]`. Usage,
      verify, freeze stdout, and the frozen model file are identical to the C++ tool on
      `tests/fixtures/research_side.jsonl`.
    - `pchie_lk_pilot` is not ported: CMake `if(WIN32)` only, LithoKraft game launcher with MCP.
  - Makefile: `TOOLS` includes the four new binaries. `core-test` runs measure `all 4` (masked
    cmp, ~22 s on this box) and the leftover goldens.
- **Parity evidence:** C `all 4` vs `/tmp/cpp_tm_all.out` (and `tests/golden/ternary_measure_all_masked.txt`):
  312 lines, identical after the timing mask. M1/M2/M4 error tables and M3 density / zero-skip
  percentages / bits-match columns unmasked and matching. Leftover CLIs as above, all compared
  this turn to `build-orig`. `make test` exit 0. `make scan` clean.
- **thread-gate:** identical at 1, 4 and 8 threads. No hashes new or changed. 15 rows (same list as
  section 19).
- **Build:** same as section 19.
- **Tree:** fingerprint 7d2ce5586723af9b (the pinned method, run in c/ before this report edit). 64,911 C lines.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** vision (optional, last), then move CUDA into c/accel/ with C fallbacks (last).
  Standing later: pchie_rl_l1l2_test; thread_pool static-range / first-error slot fixes;
  official-token 98/98 deferred.

## 27. Vision PURE path (box, 12:44–1:01 PM ET)

- **Pickup:** 12:44 PM ET remaining-tools checkpoint (`7d2ce5586723af9b`). Vision next,
  byte-identical against build-orig where the box can run it; then CUDA into `c/accel/`.
  Box only; no commits or pushes; TheWorkstation not touched.
- **What landed:**
  - Box-runnable surface is the PURE encoder/gate path (`VISNAV_PURE_BEGIN/END` regions of
    `src-orig/vision/pchie_lk_visnav.cpp`). CMake builds `pchie_lk_visnav` only `if(WIN32)`
    (LithoKraft + user32 + Vulkan capture), so it is not in `build-orig` on this Linux box
    and is not ported here (same class as `pchie_lk_pilot`). `--nav/--probe/--speed` need
    LithoKraft.exe; `--offline` is PNG encode-only and has no in-tree fixtures.
  - Oracle: 7227c05 `visnav_pure_test.cpp` compiled on the box
    (`g++ -std=c++17 -O2 -ffp-contract=off -fno-fast-math`), because `build-orig` has no
    visnav binary. Golden: `c/tests/golden/visnav_pure.txt` (131 lines, `== 64 passed, 0 failed ==`).
  - Extract: `pchie_visnav_extract` (already ported) vs `scripts/extract.py` on
    `pchie_lk_visnav.cpp`: 4 regions, `c/tests/golden/visnav_pure.inc` (276 lines), byte-identical.
  - `c/include/pchie_c/visnav.h`, `c/src/vision/visnav.c` (403 lines): png (stored-deflate
    only), encoder (`EncCfg` defaults/load, `px_class`, `encode_dir`, `dir_phrase`), acts,
    gate (`build_obs`, `occluder_world`, `key_bands_clean`, shut promotion of “floor, door”
    only after a blocked walk), reach fields. `ShutMemory` is a fixed cap-256 array, not
    `std::set`. `pchie_visnav_in_init` mirrors C++ default member initialization.
  - `c/tests/test_visnav_pure.c`: T1–T12 and R1–R13 plus `--encode`. Stdout is
    byte-identical to the C++ oracle (64/64). Makefile `SRC` includes `src/vision/*.c`;
    `core-test` runs extract (`regions 4` + cmp to the inc golden) and the pure test cmp.
  - `CudaNemotronModel.h` is not ported (C++ Scratch IModel adapter; see section 28).
- **Parity evidence:** C test IDENTICAL to the 7227c05 visnav_pure_test oracle (64/64).
  Extract golden identical. `make test` exit 0. `make scan` clean (CUDA=0).
- **thread-gate:** identical at 1, 4 and 8 threads. No hashes new or changed. 15 rows (same list as
  section 19). Visnav PURE has no threads and does not add a row.
- **Build:** same as section 19.
- **Tree:** see section 28 (same checkpoint; fingerprint includes the CUDA move).
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.

## 28. CUDA optional module in `c/accel/` (box, 12:44–1:01 PM ET)

- **Pickup:** same 12:44 PM ET checkpoint. Move the CUDA code into `c/accel/` as an
  optional module with C fallbacks. Core must build and pass the thread gate with no
  CUDA at all. CUDA builds are compile-only on the box (no GPU). Plain C ABI at the
  boundary. No mutexes in host code. Note any CUDA results that cannot match
  bit-for-bit; do not hide them.
- **What landed:**
  - Layout: `c/accel/cuda/` holds `pchie_g4_cuda.cu`, `g4_cuda_backend.c`,
    `pchie_ternary_convert_cuda.cu`, `pchie_ternary_cuda_busy.c`,
    `pchie_nanoquant_cuda.cu`, `pchie_nanoquant_cuda_install.c`. `c/accel/README.md`
    documents the boundary and the deviations below. `rm -r c/accel` leaves the
    CUDA=0 core build unchanged (the Makefile's default path never lists an accel file).
  - Core C fallbacks: `src/runtime/g4_cuda_stub.c` (device ops plus `pchie_g4_cuda_open`),
    `src/ternary/pchie_ternary_convert_nocuda.c`,
    `src/nanoquant/pchie_nanoquant_cuda_stub.c` (hook is NULL). Shape limits stay in the
    core (`src/runtime/cuda_limits.c`, `include/pchie_c/cuda_limits.h`) so
    `test_cuda_limits` and backend init checks work with no accel (20 PASS / 0 FAIL).
  - Plain C ABI: Gemma 4 device ops stay in `include/pchie_c/g4_cuda_ops.h`
    (`pchie_cu_*`). The core talks to CUDA through `pchie_g4_backend_ops` (`"c"` or
    `"cuda"`). NanoQuant's `#ifdef PCHIE_NANOQUANT_CUDA` is gone; the core calls
    `pchie_nq_cuda_factorize_hook` (NULL in a C-only build; a CUDA_NQ=1 link sets it
    from `pchie_nanoquant_cuda_install.c`). Ternary convert keeps its existing
    `ternary_fit_groups_cuda` ABI, stub vs `.cu`. The core never includes an accel header.
  - Host code has no mutexes. `copy_failed` is a sticky C11 atomic OR. Ternary CUDA
    `g_busy` is a C11 atomic try-flag (second fit refused, never waits), still only in
    the CUDA module.
  - Default `CUDA=0`. `make CUDA=1 BUILD=build-cuda NVCC=/tmp/pc2/cuda13/bin/nvcc`
    compiled and linked the optional module (sm_86, sm_89, compute_86 PTX) including
    NanoQuant (`CUDA_NQ=1`). `make CUDA=1 BUILD=build-cuda scan` is clean. On this box
    `pchie_cuda_gate_c` / `pchie_generate_c --backend cuda` refuse with `no CUDA device`
    (exit 1). A C-only build refuses with `this build has no CUDA backend (rebuild with
    make CUDA=1)` (exit 1). The NanoQuant CUDA binary is a link check only: running
    `pchie_nanoquant_c` from build-cuda fails to load `libcusolver.so.12` unless the
    BLAS directory is on the loader path (already the documented box limitation).
- **Bit-identity deviations (not hidden):**
  1. There is no GPU on this box, so no CUDA kernel is executed here. Gemma 4 kernels
     are written to mirror the CPU routines op for op (`-fmad=false -prec-div=true
     -prec-sqrt=true -ftz=false`; a previous compile produced PTX with zero `fma.rn`).
     Bit-identity of a real GPU forward pass against the CPU path is **unverified**.
     The CUDA gate is designed to require repeat GPU hashes, equal greedy tokens and
     top-8 ranks, and to report every logit bit difference.
  2. NanoQuant CUDA is **not claimed bit-identical** to the CPU factorizer. The inner
     loop uses cuBLAS (IEEE / pedantic, no TF32) and a host Cholesky of the r×r
     system, with the weight matrix streamed in tiles — a different path than
     `factorize_core`. CPU goldens and the thread gate remain the source of truth.
  3. Ternary-convert CUDA is built with the same strict IEEE flags and is intended
     to follow the CPU fit. That match is **unverified** on this box.
  4. `src-orig/vision/cuda/CudaNemotronModel.h` is a labeled Scratch C++ IModel
     adapter and is not an official runner. It is not ported: it is C++, it does not
     produce hidden state on the CUDA path (already a deviation in the original),
     and the visnav game driver that would use it is WIN32 / LithoKraft only. The C
     fallback is the PURE encoder/gate in `src/vision/visnav.c`.
- **Parity evidence:** `make test` (CUDA=0) exit 0. `make scan` clean. `make CUDA=1
  BUILD=build-cuda` compile + scan clean. CPU goldens and the 1/4/8 thread gate pass
  with no CUDA.
- **thread-gate:** identical at 1, 4 and 8 threads. No hashes new or changed. 15 rows (same list as
  section 19).
- **Build:** same as section 19 for CUDA=0. CUDA=1 uses nvcc 13.0 at `/tmp/pc2/cuda13`.
- **Tree:** fingerprint 99874d66b423b3d1 (method now `find Makefile include src tests tools fuzz parity accel -type f | LC_ALL=C sort | xargs sha256sum | sha256sum | cut -c1-16`, run in c/ before this report edit). The previously pinned find set, which excludes `accel`, hashes to 5b709e42cfae64b3. 65,212 C lines in the core (`include`/`src`/`tests`/`tools`/`fuzz`); accel adds 541 C lines and 1,843 lines of `.cu`.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** `pchie_rl_l1l2_test`; thread_pool static-range / first-error slot fixes;
  official-token 98/98 deferred.

## 29. Close-out: L1/L2, thread_pool / first-error, audit (box, 1:03–1:17 PM ET)

- **Pickup:** the 1:01 PM ET checkpoint. Finish the backlog (`pchie_rl_l1l2_test`
  byte-identical against build-orig; thread_pool static-range and first-error slot
  fixes; ResearchAdvisor if still open), then a final close-out audit of the whole
  tree. Box only. No commits or pushes. TheWorkstation and any GPU were not touched.
- **L1/L2:** `c/tests/test_rl_l1l2.c` is a faithful port of
  `tests/rl/pchie_rl_l1l2_test.cpp`. `--unit` (also the default with no mode flag)
  runs `unit_tests()` + `closeout_tests()` against `--root /tmp/pchie-rl-l1l2`.
  Stdout is 67 lines, byte-identical to `build-orig/pchie_rl_l1l2_test --unit`
  (`cmp` against `tests/golden/rl_l1l2_unit.txt`). Last line:
  `[RLON] unit PASS (0 failures)`. `--compare-l1` / `--compare-l2` /
  `--verify-tuples` are ported for CLI completeness. `--maze`, `--bench` and
  `--seed-mem` need Little Nemo and refuse with exit 2 on this box.
- **thread_pool:** dynamic `fetch_add` item claim is gone. Worker `t` of `n` owns
  `[count*t/n, count*(t+1)/n)` — the same split as `join.c`. First-failure CAS is
  gone; each worker writes a `fail_at[]` slot and stops at the first false in its
  own range. After the join, `pchie_thread_pool_first_error` returns the lowest
  failing item index, or -1. `n==1` or `count==1` still runs on the caller only.
  Fork/join generation counter and idle backoff are unchanged. `test_threadpool`
  still prints the three C++ `[POOL]` PASS lines, 0 failures.
- **g4 attention first-error:** `att_job.err` CAS is gone. Per-item `err_at[bh]`
  slots; after a failed parallel_for, the lowest index's message wins.
- **ResearchAdvisor:** already done. MazeAdvisor (`c/src/research/maze_advisor.c`)
  is the IResearchAdvisor implementation; the vtable hook is on
  `pchie_maze_rl.research`. LEDGER already marked it DONE (REPORT section 23).
  Confirmed still complete; no new files.
- **Close-out audit:**
  - Core (`include`, `src`, `tests`, `tools`, `fuzz`): no `pthread_mutex`,
    `pthread_cond`, `sem_init`, `flock(`, `lockf(`, `std::mutex`, or
    `std::lock_guard`. Mentions of flock in comments are the NEML/Anchoring
    "no flock" ruling, not a call. No `.py`, `.cpp`, `.cc`, `.cxx`, `.hpp`,
    `.cu`, or `.cuh` under those trees.
  - `c/accel/` has `.cu` (allowed) and no Python or C++. Host code has no mutexes
    (`make scan` also greps the accel tree).
  - `make scan` (CUDA=0) exit 0.
  - Every C++ test and tool is in `c/notes/PORT_MAP.md` as ported, not ported
    with a reason, or deferred. Official-token 98/98 remains deferred.
  - Short summary for JD: `c/notes/FINAL.md`.
- **Parity evidence:** `make test` (CUDA=0) exit 0, including
  `rl l1l2: --unit stdout identical to build-orig/pchie_rl_l1l2_test --unit`.
  `make scan` clean. CUDA=1 was not re-linked this pickup (accel sources did not
  change; the host thread_pool / g4_model edits are in the CUDA=0 core that was
  tested).
- **thread-gate:** identical at 1, 4 and 8 threads. No hashes new or changed. 15 rows (same list as
  section 19 / later 15-row list).
- **Build:** same as section 19 for CUDA=0.
- **Tree:** fingerprint 05235092410c25fc (method `find Makefile include src tests tools fuzz parity accel -type f | LC_ALL=C sort | xargs sha256sum | sha256sum | cut -c1-16`, run in c/ before this report edit). The previously pinned find set, which excludes `accel`, hashes to 3c7b0d315a3693ab. 66,272 C lines in the core (`include`/`src`/`tests`/`tools`/`fuzz`); accel still adds 541 C lines and 1,843 lines of `.cu`.
- **Box is ahead of the workstation c-port commit 8aef168.** Syncing needs JD's go.
- **Next:** official-token 98/98 deferred; a few standalone C++ tests have no
  dedicated C test file (see PORT_MAP.md). Later items still need JD's go
  (workstation sync, GPU/E4B runs, gym adapter).

## 30. NanoQuant removed (2026-11-29, 3:00 PM ET)

NanoQuant removed; Nano Tensor will deliver weights directly to PCHIE. CUDA acceleration (G4, ternary) stays with C fallbacks.

The NanoQuant factorizer, reconstruct path, CLI, idle runner, CUDA hook, `CUDA_NQ` option, tests, goldens and fuzz drivers were deleted. Shared helpers stay. The thread gate drops the `nq_dump` row (14 rows); every other hash is unchanged. gcc 13 format-truncation and unused-result warnings in `anchor_cli.c` and `neml_io.c` are fixed in the source.
