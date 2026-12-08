# PCHIE (bolt-pch-ie) Code Review — 2026-12-07

**Scope:** fresh clone of `wetwaferworks/bolt-pch-ie` at remote HEAD `5b6ca9a`
("CLAIMS: use LF line endings throughout"), ~84k lines of C/H across 415 files.
Read-only review; no repo files were modified. Method: three parallel area
reviews (journal/sealing core; file parsers & memory safety; determinism &
hemisphere switching) plus a full build and test-suite run on this bench
(gcc 13.3.0, Ubuntu 24.04).

**Overall shape:** the cryptographic core is genuinely solid — both SHA-256
implementations are correct, HMAC/HKDF are right, the ratchet seal covers
header + payload, the parsers are unusually disciplined, and the thread-count
determinism engineering is real and verified by the repo's own thread-gate.
The exposure is concentrated at the trust seams around that core: the
directed hemisphere switch, the verify-reuse cache, session linking, and two
places where platform libm bypasses the deterministic-math layer.

---

## Critical

### C1. The directed hemisphere switch seals intent, not outcome — and does not verify the pack or update pack identity
`src/harness/metacognate.c:704-722`, `pchie_metacognate_system_switch_hemisphere_pack()`:

```c
if (!seal_load_pack(s, side, pack_path, err)) return false;   /* EV_LOAD_PACK (12) sealed */
return it->ops->load_pack(it->self, pack_path, err);          /* may fail; seal already stands */
```

- The journal records that a switch was *directed*, whether or not it
  happened. There is no `LOAD_PACK_OK` / `LOAD_PACK_FAILED` follow-up event,
  so a replay cannot distinguish a completed switch from a failed one. The
  header admits this (`include/pchie_c/metacognate.h:342-348`): "the chain
  records what was asked." That is a defensible design choice, but it means
  the journal is evidence of intent, not of state, at exactly the seam where
  the SWITCHING-READINESS doc wanted provenance.
- Unlike `pchie_metacognate_system_load_hemisphere_pack`
  (`metacognate.c:674-701` — streams and verifies the whole pack, seals
  `EV_FEED_HEMI` with generation/digest/bits, only then records identity),
  the switch path never calls `stream_pack_verified`. At most, if a width
  policy is set, it does a header-only seat check.
- The switch also never writes `s->hemi_pack[side]`, so after a successful
  directed switch, `pchie_metacognate_system_hemisphere_pack()` still
  returns the *previous* pack's identity (or `loaded == false`). Provenance
  and reality diverge. (Masked in `src/harness/pet_seat.c:309-362` only
  because it calls `load_hemisphere_pack` for the same pack immediately
  before switching.)

### C2. The Glimmer adapter's `load_pack` can fail after the seal, and strands the resident engine between packs
`src/harness/glimmer_process.c:590-622` (`gl_load_pack`): fails on
path-too-long, `fopen` failure, `pchie_nq2_open` failure, or `bits != 8` —
all *after* the seal in C1. It verifies only the header bit width, not the
pack generation chain or byte counts. On success with a resident engine, it
stops the old engine (`gl_child_stop`) before the new one is known to start
(engine start is lazy, at next interpret); a start failure leaves the
hemisphere holding a new pack name and no engine — half-switched in effect.

**Net for C1+C2:** the O3 directed switch is implemented (it is no longer
just the proposal in `docs/notes/SWITCHING-READINESS-2026-12-06.md`), but it
is **not transactional**: seal-first / mutate-second, no completion record,
no rollback, no identity update. `load_hemisphere_pack` in the same file
already demonstrates the verify-then-seal-then-record pattern the switch
should have reused.

---

## High

### H1. Verify-reuse trusts a pack on path + size + 1-second-resolution mtime; a same-size swap inherits the verified identity and it is sealed as verified
`src/harness/metacognate.c:510-520` (`pchie_pack_file_stamp`) records only
`st_size` and `st_mtime` (whole seconds, no nsec, no content hash).
`verified_for_seat()` (`:579-590`) and
`pchie_metacognate_system_trust_verified()` (`:530-543`): if path, size, and
mtime-second match a memo, the memo's generation/total_bytes/digest are
copied into the result and `seal_verify_reused()` seals them — the pack is
never streamed or hashed. A replacement file of identical size written
within the same mtime second (or with mtime restored via `utimens`) is
seated with the *previous* pack's identity digest sealed in the journal.
The journal then attests a verification that did not happen for those bytes.
The verify cache (`tools/pet_verify_cache.h`) does store the file's
SHA-256, but the reuse test does not re-check it. This is documented design
("valid only while size and mtime match"), but mtime-seconds is too weak a
key for a tamper-evidence claim. Off by default; the pet/verify-cache flows
turn it on.

### H2. A missing previous journal file silently skips session-link verification, yet the link is still trusted
`src/harness/pet_session.c:368-385` (`pchie_pet_session_load_self`):
verification runs only inside `if (probe) { … ps->prev_verified = true; }`.
If the journal file is absent, the block is skipped and execution falls
through to `pchie_pillars_load_linked(..., head, ...)`, `ps->linked = true`,
`ps->sitting = prev + 1` — where `head` comes solely from `sitting.pchie`,
a plain canonical-text file with no signature or MAC. Deleting the journal
(or forging `sitting.pchie`) bypasses the replay check while the new chain
still seals the asserted previous head as its link. The UI does disclose it
(`pet_session.c:520`: "its journal file is missing, so the link is
unchecked"), but the load succeeds and links.

### H3. Platform libm feeds G4 inference, bypassing the deterministic-math layer
`src/runtime/g4_model.c:500` (`1.0f / sqrtf(mean + eps)`, RMSNorm, every
layer) and `g4_model.c:506-509` (`pow()`, `cos(th)`, `sin(th)` building the
RoPE table). `pc_math` exists precisely because platform libm is not
bit-stable across x86_64/ARM64/mingw (`include/pchie_c/pc_math.h:1-6`), and
the deterministic kernels use only `+ - * /` with fixed Horner order
(`src/pc_math.c`, `include/pchie_c/g4_kernels.h:117-131`). `sqrtf` is
correctly rounded on mainstream libms but not guaranteed by C11; `pow`/
`cos`/`sin` are not correctly rounded in general. Cross-platform
bit-identity of G4 inference is therefore not established, despite the
(correct) Makefile mitigations (`-ffp-contract=off -fno-fast-math
-fno-builtin`, `-mfpmath=sse -msse2`).

### H4. `exp`/`log` (platform libm) feed hemisphere decisions outside the G4 path
`src/hemi_set.c:94` — the softmax producing the Q16 probabilities hemisphere
decisions are built from: `e[a] = exp((double)logits[a] - mx)`.
`src/hemi_driver.c:460` — `sum += x->weight * log(p)` (fit scoring).
`src/rl/maze_rl.c:251` — `exp(l[i] - m)`. Contrast `src/core/search.c:9-28,
107-130`, which correctly uses `pchie_det_ln` / `pchie_exp_det` /
`pchie_det_pow` with fixed-order summation.

---

## Medium

### M1. `make` / `make test` fail on gcc 13.3 — `-Werror=format-truncation` in `tools/pet_verify_cache.h`, with a real silent truncation underneath
On this bench (gcc 13.3.0, `-Wall -Wextra -Werror`), three targets fail to
build: `pchie_pet`, `pchie_playground`, and `test_pet_verify_cache` — all
from one header:
- `tools/pet_verify_cache.h:39`: `snprintf(m->path, sizeof m->path, "%s", line + 5)` — the line buffer is 1400 bytes, `m->path` is 1024; a longer path is **silently truncated**, and the truncated path becomes the verify-cache key (see H1).
- `tools/pet_verify_cache.h:48`: same pattern into an 80-byte (64 in the test) `where` buffer from a ~1390-byte line.

Because `test_pet_verify_cache` is in `CORE_TESTS` (Makefile:38), the
`core-test` phase of `make test` cannot run at all on this toolchain; the
rest of the suite was run manually (see Test Results). Everything else —
86 build artifacts including `libpchie_c.a` — compiles clean under
`-Werror`. The workstation's gcc evidently accepts this; gcc 13.3 does not.

### M2. The VERIFY_REUSED journal record seals filesystem mtime and a local-time string — the journal head is not a function of weights/inputs/seed when verify-reuse is on
`seal_verify_reused` (`metacognate.c` ~L595-610) seals
`pchie_bytes_put_u64be(&b, m->mtime)`, and the memo is keyed on `stat()`
size+mtime. Separately, `tools/pet_verify_cache.h:70-72` stamps the cache
with `time(NULL)` / `strftime(..., localtime, ...)` and `:60` folds that
string into `m->where`, which `seal_verify_reused()` seals at
`metacognate.c:555`. Same pack bytes re-saved (new mtime), or a cache
written at a different time of day, produce a different journal. This
breaks the headers' "no clocks; same inputs give the same journal head"
guarantee (`metacognate.h`, `pillars.h:61`) in the verify-reuse flow
specifically. (The in-sitting memo path at `metacognate.c:605` uses fixed
text and is clean.)

### M3. `pchie_pillars_save()` and plain `pchie_pillars_load()` swallow journal-seal failures
`src/harness/pillars.c:546` (save) and `:608` (plain load):
`(void)pchie_chain_append(pp->journal, &rec, &e2);` — the function then
returns `true`. If the bound chain refuses (e.g. a detached ratchet chain),
the save/load succeeds with **no** `PILLAR_EV_SAVE` / `PILLAR_EV_LOAD`
record: a silent gap in the self's history. The rest of the module fails
the act on seal failure (`journal_event()`, `pillars.c:85-108`;
`seal_load()`, `:556-570`). The plain-load swallow is documented
(`pillars.h:169`); the save swallow is not.

### M4. Pillars load conflates "missing file" with "unreadable / OOM" and loads an empty self
`src/harness/pillars.c:372-400` `read_file()` returns NULL for fopen
failure, malloc failure, and realloc failure alike, and ignores `ferror`.
`load_impl()` (`:587-598`) treats any NULL as "missing file loads as an
empty pillar" and continues (sealing a 0-count load in linked mode). An
existing-but-unreadable pillar file therefore silently empties that pillar
instead of failing closed. Same root in
`pchie_pillars_emotion_file_verify()` (`:640-648`): `!data` verifies
successfully whenever the live emotion pillar is empty. (Contrast
`pet_session.c` `read_small()`, which distinguishes missing from error.)

### M5. `pchie_chain_restore_head()` is an unauthenticated, infallible forge point for SHA-256/FNV chains
`src/core/chain.c:405-424`: returns `void`, accepts any `head_len`
(zero-pads short, truncates long), sets `length` to any caller value. For
ratchet chains this is safe (restore sets `detached = true`; appends refuse
until `reroot`). SHA-256 and FNV chains have no detached state: appends
continue immediately from the asserted head/length, indistinguishable from
a genuinely continued chain. A trusted-local API by design (used by
`pch_stack.c:143` rollback), but nothing in the type marks a restored SHA
chain as restored.

### M6. Canonical record header silently truncates `payload_len` to 32 bits; length-prefixed writers do the same
`src/core/chain.c:139-143` `pchie_record_header()`:
`const uint32_t n = (uint32_t)r->payload_len;` with no range check in
`chain_append_inner` (`:353-391`). For a payload ≥ 4 GiB the header claims
the truncated length while the full payload is hashed — internally
inconsistent canonical bytes. Same unchecked cast in `chain.c:51-54`
(`pchie_bytes_put_lp`), `chain.c:246-248` (`sha_lp`),
`metacognate.c:98-101` (`put_lp_bytes`), `pillars.c:90-97`
(`journal_event`). The ratchet chain's sequence number is correctly u64
(`chain_append_inner` passes `(uint64_t)c->length + 1`); it is the payload
length that truncates.

### M7. Runtime GGUF reader silently accepts tensors of unknown ggml type with no byte-extent check — contradicting its own header
`src/runtime/gguf.c:404-419`: the extent check runs only inside
`if (pchie_ggml_type_block(ti->type, &be, &bb))`. Unknown type ⇒ branch
skipped, `nbytes` stays 0, `size_known` stays false, and
`pchie_gguf_open` returns **success** (only the offset itself is checked).
`include/pchie_c/gguf.h:3-5` claims "every tensor's shape, offset and byte
extent are checked against the file size before anything is allocated."
The ternary reader refuses exactly this case
(`src/ternary/pchie_gguf_reader.c:379-385`) because unknown-size tensors
"could hide an overlap." No overflow inside `gguf.c` itself, but any
consumer trusting the directory of an opened file inherits an unvalidated
tensor.

### M8. Glimmer `swap` does not reset the resident engine's context/KV — the P5 duty is waived by comment, not enforced
`src/harness/glimmer_process.c` `gl_swap` (~L461-468) is `++g->resets;
return true;`, with the comment that a resident engine "keeps only a cache
whose use cannot change a reply" (greedy decoding + exact token-prefix
reuse). `include/pchie_c/glimmer_process.h:16-20` states the same, and
`metacognate.h:99-105` admits the duty is contractual. Nothing in this repo
verifies it; the engine is an external process, so end-to-end determinism
at this seam is asserted, not proven in-tree. Related: the twin-reuse
shortcut in `gl_interpret_sample` (~L518-535) returns the other
hemisphere's cached reply without running the engine when
pack/persona/ckpt/`max_new`/token-ids match — path-dependent on
consultation history (`tw->runs > 0`, `last_ids`).

### M9. Pillar saves are per-file atomic only — a crash mid-save leaves a mixed-generation self, and there is no fsync
`src/harness/pillars.c:354-372` `write_file_atomic` (sibling `.tmp` +
`rename`; `MoveFileExA(WRITE_THROUGH)` on Win32) gives old-or-new per file.
But `pchie_pillars_save` (`:522-550`) loops over all 5 pillars returning on
first failure, so a crash/failure mid-save leaves some pillars new, some
old; the per-file `PILLAR_EV_SAVE` append's failure is explicitly ignored
(`(void)...`, `:546`, see M3). Neither `write_file` (`:345-350`) nor the
atomic path fsyncs file or directory, so the "never a torn half of the
self" comment does not extend to power loss. The repo contains the correct
exemplar: `src/anchor/anchor_fs.c` (unique `O_EXCL` temp, fsync file,
rename, fsync dir), also `src/neml/neml_io.c:315-327`,
`src/harness/pet_session.c:129-148`.

### M10. Non-atomic direct writes remain in non-pillar outputs
`src/harness/harness_core.c:367` (research log: `fopen(path,"ab")` +
`fwrite`, no temp/rename/fsync); `src/hemi_set.c:321`;
`src/hemi_driver.c:538,553`; `src/synthetic.c:227,263,296`;
`src/trace/trace.c:159` — all direct `fopen(...,"wb")`. A crash leaves
torn files. None is journal-claimed at write time the way pillars are, so
severity is bounded.

### M11. Ternary engine selects its CPU tier from a hardware probe / environment variable; cross-tier bit-identity is asserted, not proven
`src/ternary_core/ternary.c:537-580`: tier probed once (relaxed atomic
cache), overridable by `getenv("PCHIE_TERNARY_TIER")`; `pt_dot_row`
dispatches scalar/SSSE3/AVX2/NEON implementations. The G4 kernels header
asserts SIMD paths give "the same bits" as scalar; no equivalent in-tree
proof exists for the ternary tiers. Thread count is not the variable here
— machine/env is.

---

## Low

- **L1. Vacuous/prefix-valid verify surfaces (API shape).**
  `pchie_chain_verify()` (`chain.c:483-498`) compares only the final head
  and takes no expected length; with `n == 0` and the genesis head it
  returns ok — mathematically right for an empty chain, but a caller
  holding only the genesis head cannot distinguish "verified empty" from
  "nothing checked." `first_bad_index` is always `(size_t)-1`.
  `pchie_pet_journal_verify_file()` (`pet_session.c:163-…`) returns true
  for an empty file and for any valid *prefix* of a journal (tail
  truncation passes); it has no expected-head/length parameters. Its
  in-tree caller does compare count+head (`pet_session.c:373-379`), so
  this is an API hazard, not an in-tree bypass.
- **L2. `read_emotion_vector()` masks corrupt stored values as 0.**
  `metacognate.c:820-834`: any category whose typed get fails — including
  "stored value unparseable," not just "unset" — reads as intensity 0, by
  the code's own comment. `…_emotion()`, `…_hemisphere_emotion()`, and the
  vector in `…_verify_emotion_mood()` (`:897`) can silently present a
  sanitized vector for a corrupt in-memory pillar. (The file-vs-live
  digest check in `verify_emotion_mood` itself is sound.)
- **L3. Unchecked `sscanf` numeric conversions from file data (UB on
  out-of-range input).** `pillars.c:438` parses file lengths into `size_t`
  with `%zu`; a decimal too large for the type is UB per C11 before the
  (otherwise good) bounds checks run. Same pattern at `pillars.c:286`
  (`sscanf(key, "mem-%u", &num)` on keys that can originate from a loaded
  pillar file).
- **L4. `pchie_chain_reroot()` copies uninitialized stack bytes into chain
  state.** `chain.c:440-444`: `copy_str` NUL-terminates but leaves the
  tail of `tmp[256]` uninitialized; `memcpy(c->epoch_run_id, tmp, 256)`
  copies all of it. Not hashed; latent risk only if the field is ever
  hashed or compared whole.
- **L5. Digests computed over buffers whose build failure is ignored (OOM
  corners).** `pillars.c:337-343` (`pchie_pillars_digest` ignores
  `serialize()`'s return); `state_table.c:157-169` (`pchie_st_digest`
  never checks `b.oom` — and this digest is what `seal_state_table` seals
  as the machine identity); `metacognate.c` ~495-506
  (`stream_pack_verified` ignores `pchie_buf_append` failures building the
  identity preimage). All require malloc failure; in that corner two
  different states can share the "identity" digest of a truncated
  preimage.
- **L6. Multi-record feeds are not atomic.** `feed_vision()` / `feed_text()`
  in `metacognate.c`: the left side is sealed and `fed[side]` set before
  the right side is attempted; a right-side seal failure returns false
  with the left record already in the chain (a retry duplicates it).
- **L7. Live replacement has the same seal-first asymmetry as C1, bounded
  by the journal being memory-only.** `pchie_metacognate_system_replace_interpreter`
  (`metacognate.c:725-748`) validates before sealing (good), then seals
  EV_REPLACE, then destroys the old interpreter, then swaps the slot. A
  crash in the window leaves a journal claiming an uncompleted exchange —
  mitigated by the fact that this module never persists its journal (no
  `fopen`/write in `metacognate.c`); the persisted artefacts that can
  diverge from a lost journal are the pillar files (M9).
- **L8. `-fopenmp` is on by default but no OpenMP exists in the code.**
  `Makefile:8,16-18` (`OPENMP ?= 1`). Grep over `src/ include/ accel/
  tools/ tests/` finds zero `#pragma omp` / `omp_*`. No effect today; a
  latent trap — the first future `#pragma omp … reduction(+:)` would
  silently break the fixed-order guarantee, and nothing guards against it.
- **L9. CUDA backend (opt-in, `CUDA=0` default) uses `sqrtf`.**
  `accel/cuda/pchie_g4_cuda.cu:201`. Its reductions are otherwise
  fixed-order (sequential sum in thread 0; exact int32 warp sums; float
  block terms in block order). CPU↔GPU bit-identity is not claimed/proven
  in-tree.
- **L10. Ternary conversion thread count comes from the machine.**
  `src/ternary/pchie_ternary_convert_util.c:126` uses
  `sysconf(_SC_NPROCESSORS_ONLN)` when count ≤ 0, splitting static ranges.
  Outputs are per-item slots so results should be count-invariant, but the
  partitioning is machine-dependent by design.
- **L11. Parser nits (all theoretical or fail-safe today).**
  `mj_quote` size `len * 6 + 3` unchecked (`minijson.c:486-488`, callers
  bounded); `mj_parse` lacks the NULL-text guard its ternary twin has
  (`minijson.c:443`); `strmap_reserve` doubling loop unguarded
  (`g4_tokenizer.c:43-45`, unreachable via the real GGUF reader, which
  caps at 2^26 strings — though a crafted GGUF claiming 2^26 tokens
  induces a multi-GB calloc attempt, handled as OOM); `bpe` `plen * 3`
  unchecked (`g4_tokenizer.c:206-208`, inputs cannot exist at that size);
  NEML `put_str` in `neml.c:20-24` lacks the NULL check its duplicate in
  `neml_io.c:999-1005` has; `copy_shas` return ignored at
  `neml_io.c:646` (fail-safe, silently loses the per-line hash list);
  atomic-write temp path `snprintf` truncation at `neml_io.c:317` (a path
  at `PCHIE_NEML_PATH_MAX` produces a different, truncated temp name);
  `path_weakly_canonical` silently drops over-long/excess components
  (~`neml_io.c:1395-1405`) — fails closed for the scratch-path gate it
  feeds, but the canonical result is not always the path asked about;
  grow helpers in `gguf.c:214-224` and `pchie_safetensors_json.c:103-122`
  rely on caller-bounded sizes rather than guarding the product
  themselves.
- **L12. NQ2 directory shape fields are not cross-validated.**
  `src/harness/nq2_stream.c:185-193`: open-time checks prove each tensor's
  `coff/cbytes` and `soff/sbytes` ranges lie inside the file, but nothing
  checks `cbytes`/`sbytes` against `rows`/`cols`/`ngr`/`bits`. The
  streamer only reads validated ranges and the generation hash covers the
  actual bytes, so this file is safe; a future sink deriving buffer sizes
  from `rows*cols` instead of `cbytes` would not be.
- **L13. `test_nq2_stream` exits 0 as a SKIP when no .nq2 pack is present**
  ("[NQ2-STREAM] SKIP: no .nq2 pack found on this machine"). On any
  machine without packs the gate is green without testing the streamer.
  By design for the bench (packs are workstation-only), but it is a
  vacuous pass in the suite.
- **Observation (not a finding): one unreproduced thread-gate anomaly.**
  Completing the interrupted 8-thread column manually, the `retry` dump
  hashed `9adb2df5…` once versus the 1/4-thread `b497d6cd…`, in a run
  executed while this bench was under heavy parallel load. Three
  subsequent isolated runs (1, 1, and 8 threads) all reproduced
  `b497d6cd…` exactly, and the other 13 entries matched at all thread
  counts. Recorded as an anomaly to watch, not a convicted determinism
  break.

---

## Docs vs code

- **`include/pchie_c/gguf.h:3-5`** claims every tensor's byte extent is
  checked before allocation — false for unknown ggml types (M7).
- **README's core claim** ("same weights, same inputs and the same seed
  give the same decisions and the same hashes at any thread count") is
  verified for thread count in the in-repo CPU core (thread-gate, below),
  but is falsified in the small when verify-reuse is enabled (M2: mtime
  and local time are sealed), and is unproven at the two real-model seams
  (H3/H4 libm; M8 external Glimmer engine).
- **`docs/notes/SWITCHING-READINESS-2026-12-06.md`** describes the directed
  switch as a proposal (its Q4). The code has since implemented it — the
  doc is stale — but the doc's open questions (outcome record, identity
  update) are exactly what C1 shows the implementation skipped.
- **`metacognate.h:342-348`** documents the switch's seal-first semantics
  honestly. C1 is therefore a design decision to revisit, not a doc lie.
- **PHASE-I-BASELINES-2026-12-06.md** records a `test_research` segfault
  from the Dec 6 switching pass. It did not reproduce here: `test_research`
  passes 113/113 (see below).
- Wall-clock in sealed/signed artefacts outside the metacognate core:
  the anchor STH timestamp is part of the **signed** text
  (`src/anchor/anchor.c:1166-1171`, used at `:1379` — by design for an
  attestation, but the signed head is not input-determined), and every
  NEML receipt carries a `time(NULL)` field
  (`src/neml/neml_io.c:956`). The metacognate journal itself contains no
  clock in its core paths (verified by grep; `pet_seat.c`'s `pet_now_s()`
  is diagnostics only and never sealed).

---

## Verified sound (actually checked)

**Cryptography and chain core**
- Both SHA-256 implementations (`src/sha256.c`, `src/ternary/pj_sha256.c`)
  are correct FIPS 180-4 (K tables, IVs, schedule, padding, big-endian
  length/output); the streaming update is digest-equivalent to
  byte-at-a-time; `pj_sha256_final` wipes its context. No divergence
  between the duplicates.
- HMAC (streaming, long-key handling, pad wiping) and HKDF (zero-salt
  substitution per RFC 5869; the `255*32` Expand cap enforced before the
  counter can wrap) are correct in `src/core/chain.c`.
- Ratchet seal coverage: HMAC over label ‖ prev-head ‖ sequence (u64be) ‖
  record header ‖ full payload — header and payload both covered.
  SHA-256 v1 chain step likewise covers prev-head ‖ header ‖ full
  payload; no field is filled after hashing.
- Detached-ratchet discipline: restore wipes `ck` and sets `detached`;
  appends refuse until `reroot`; anchor-file replay re-derives every seal
  and epoch head and fails closed on any mismatch, including its 4096-byte
  payload cap.
- Pillars seal-first mutations: propose/accept/amend/get journal before
  mutating and fail the act if the seal fails. The pillars file parser
  exact-matches its header, checks entry bounds overflow-safely, and
  validates EMOTION entries at load against the closed 34-category
  vocabulary and canonical U8 form (no sign, no leading zeros, ≤ 255);
  the 34-name table matches `PCHIE_EMOTION_COUNT == 34`. Mood range
  [−100, 100] enforced on set and get. Save/load format is symmetric.
- `pchie_pillars_emotion_file_verify()` parses the file fail-closed into a
  scratch pillar and compares canonical digests — format-valid tampering
  is caught.
- Metacognate event builders check `payload->oom` before appending;
  reading digest = SHA256(text ‖ stream-digest) with an unambiguous split;
  the vision stream digest covers the complete sample struct. State-table
  proposals validate before sealing. Birthmark input validated (exactly
  64 hex) before any journal write. `stream_pack_verified` requires
  `generation_ok` **and** exact byte-count equality before sealing.
- `pchie_bytes_put` / `pchie_buf_reserve` check SIZE_MAX overflow before
  growing; key material is wiped on free/destroy; `pchie_ct_equal` is
  constant-time after the length check.
- No `rand`/`time` calls exist at all in `chain.c`, `sha256.c`,
  `pillars.c`, `metacognate.c`, `state_table.c` (grep-verified).

**Parsers** (0 critical / 0 high in this area — unusually disciplined)
- MiniJson: recursion depth bounded (≤ 64, checked before recursing);
  memory charged before every grow, in subtraction form; every `realloc`
  via a temp pointer; string decode reserves `len + 4` before writing;
  surrogates/escapes/control chars refused; number grammar fully
  validated.
- GGUF (both readers): string lengths refused if > 2^24 or > bytes
  remaining; header counts refused before allocation (`nk > left/12 ||
  nt > left/24 || > 2^20`); array counts capped against remaining bytes
  before growing; shape products and byte extents via division-form
  overflow checks and subtraction-form bounds; every `fread` result
  compared exactly (the `rd()` helper zeroes and flags on short read).
  The ternary reader additionally refuses unknown block types and checks
  tensor overlap via a sorted layout pass.
- Safetensors: header length refused if > file size − 8 or > cap; JSON
  parsed with depth limit 4 and duplicate keys rejected; offsets require
  `begin ≤ end ≤ data_size` **and** `end − begin == bytes`;
  `json_whole_number` accepts only integral doubles in [0, 2^53].
- NQ2 streamer: tensor count refused unless 1 ≤ n ≤ 100000 before the
  header size is computed; every cursor read bounds-checked; names
  length-refused at 128 and NUL-terminated; range checks wrap-safe
  (`coff > sz || cbytes > sz - coff`); `stream_range` compares every
  `fread` exactly — "never a zero-filled success."
- NEML: ring parse accepts only exact sizes and checks magic/capacity
  before any `memcpy`; journal check requires exactly 7 fields, caps
  payload hex before allocating, guards sequence parsing against
  overflow digit-by-digit; file reads reject past 2^30 bytes.
- Global: no `strcpy`/`strcat`/`sprintf`/`gets`/`alloca` in any assigned
  parser file; no `realloc` assigned back to its own pointer anywhere in
  the reviewed files (every site uses a temp and checks it).

**Determinism mechanics**
- Thread pool (`src/runtime/thread_pool.c`): static ranges
  `count*tid/n`; each worker writes only its own slots; `fold_first_error`
  scans in index order. No work-stealing, no completion-order dependence.
- Deterministic join (`src/core/join.c:34-60`): one claim per slot; the
  fold reads slots in index order regardless of deposit order.
- Rollouts (`src/core/spine.c:349-372`): seed per rollout derived purely
  from `base_seed ^ i·φ`; digests folded sequentially in index order.
- G4 CPU matvec/attention (`src/runtime/g4_model.c:526-596, 659-697`):
  each output element is produced by exactly one work item; every sum
  inside an item is a single sequential loop. No cross-thread float
  reduction exists to reorder. (The `sqrtf` exposure is H3 — portability,
  not thread order.)
- `pc_math` itself is sound: transcendentals from `+ - * /` and bit
  manipulation only, hex-float constants, fixed Horner order, Cody-Waite
  reduction. The problem is only the call sites that don't use it (H3/H4).
- Consultation flow: fixed left-then-right order; readings meet only at
  `compose`; no clocks, RNG, or parallelism inside the loop.
- No `rand(`/`random(`/`srand`/`__DATE__`/`__TIME__` anywhere in `src/`
  (grep-verified); all stochastic choice uses explicit-seed splitmix64
  with constant default seeds. OS randomness appears only in key
  generation and temp-file suffixes (`stream_auth.c`, `anchor.c`,
  `anchor_fs.c`), never in inference or decisions.
- Atomic-write exemplars exist and are correct: `anchor_fs.c`,
  `neml_io.c:315-327`, `pet_session.c:129-148`.

---

## Test results (this bench, gcc 13.3.0, MJ_HEMI=none)

**Build:** `make` **fails** — 3 targets (`pchie_pet`, `pchie_playground`,
`test_pet_verify_cache`), all from M1. The other 86 artifacts, including
`libpchie_c.a` and every other test binary, build clean under `-Werror`.
Consequently `make test` cannot run its `core-test` phase as shipped on
this toolchain; the suite below was executed phase by phase and binary by
binary instead.

**Core tests — 39 of 40 built and run individually: ALL PASS.**
Including: `test_hash_chain` PASS (0 failures), `test_ratchet_chain` 16/16,
`test_pillars` PASS, `test_metacognate` PASS, `test_det_math` 13/13,
`test_threadpool` PASS, `test_minijson_limits` 45/45, `test_neml` PASS,
`test_research` 113/113 (the Dec 6 segfault from PHASE-I-BASELINES did
**not** reproduce), `test_ternary` 118/118, `test_ternary_research`
1640/1640, `test_harness_eval` 57/57, `test_visnav_pure` 64/64,
`test_u8_seat_guard` PASS, `test_glimmer_kv_reused` PASS,
`test_pet_session` PASS. `test_pet_verify_cache` could not build (M1).
`test_nq2_stream` exits 0 as SKIP — no .nq2 pack on this bench (L13).

**Remaining gates — ALL PASS:**
`test_tesla_stream` 71 pass / 0 fail; `test_anchor_unit` 89/89;
`test_anchor_verifier` PASS; ternary-measure golden output **identical**
to the C++ oracle; `test_hemispheres` **1590 passed / 0 failed**; parity
`hemi_dump` golden sha256 **OK**; fuzz-smoke: `hemi_set_fuzz` 200,000
inputs and `ternary_manifest_fuzz` 200,000 inputs, no crash, no invariant
broken; g4-test goldens OK and **24/24 generate run hashes match the
original**; `cuda_lane_emu` bit-exact (host only); peachy suites all pass
(json 138, audit 36, ring 10, server 147, game 74, plan 28, dll 13,
host_e2e 43, guard 36, install 28, pm8 stubs 28; fuzz 71,003 inputs, no
failures); mcp stdio 26/26; model-test outputs identical to the C++
oracles across the board.

**Thread-gate (1 / 4 / 8 threads): PASS, with one recorded anomaly.**
The gate exceeded two 280 s timeouts on this loaded bench (slowness, not
failure). The 1-thread and 4-thread columns completed inside the gate and
are **identical across all 14 hashes**. The 8-thread column was completed
manually: 13/14 matched; `retry` diverged once under heavy parallel load
and then matched in 3/3 isolated re-runs (L-observation above).

**Skipped by design:** `test_e2e` and the hemi-g4 run (MJ_HEMI=none — no
`mj_hemi` on this bench); the visnav extract check (needs a `src-orig`
checkout of commit 7227c05, not present).

---

## Bottom line

Ship-shape crypto, honest parsers, and a thread-gate that actually passes
— undermined at four seams, in priority order: (1) the directed switch
seals intent without verifying the pack, recording the outcome, or
updating identity (C1/C2); (2) verify-reuse lets size+mtime stand in for
content and seals the result as verified (H1, M2); (3) session linking
proceeds when the previous journal is missing (H2); (4) platform libm
bypasses `pc_math` in G4 inference and hemisphere scoring, so the
determinism claim is platform-conditional (H3/H4). Separately, the tree
does not build as shipped on gcc 13.3 (M1), which also blocks `make
test`'s core phase on that toolchain.
