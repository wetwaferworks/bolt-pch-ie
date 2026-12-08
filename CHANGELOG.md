# Changelog

All notable changes to Bolt PCHIE are listed here, newest first.

## Unreleased

### Security: Elfie's code review of the C port (7 December 2026)

These fixes come from Elfie's code review of the pure C port at `5b6ca9a`, kept in the repository as [docs/reviews/CODE-REVIEW-2026-12-07.md](docs/reviews/CODE-REVIEW-2026-12-07.md). Each finding was checked against the code. Every fix is pure C, adds no locks, and leaves outputs identical across thread counts. The only golden change is the intended one in `test_pet_session`, described below.

- **The directed hemisphere switch is transactional (C1, `9d4f858`).** A switch checks the seat and verifies the pack, seals the load request, asks the adapter to load the pack, and then seals a new load-completion record (event 21) with the outcome and the pack's identity. The hemisphere's pack identity changes only after a successful load whose completion was sealed. A failed load is recorded as a failure and leaves the old identity in place. If the completion record itself cannot be sealed, the identity is cleared rather than left saying something the journal does not show.
- **The Glimmer adapter checks everything before letting go of the old pack (C2, `7b3eb71`).** `gl_load_pack` runs all of its checks first. On Windows, with the child process running and the pack changing, it starts the new engine at once. If that fails, it restores the old pack, its mirror and the old engine, and returns false.
- **Verify reuse checks the pack's content, not only its size and time (H1, `9c3f203`).** A reused verification now also requires the pack header to match what was verified: generation, bits, tensor count, tensor bytes, file bytes and an identity digest. The memo stores the file time in nanoseconds. Old verify cache files are rejected once. This is a header-level check, not a full re-hash; `--reverify` still streams the whole pack.
- **A missing previous journal no longer links silently (H2, `2c34b7c`).** When the previous sitting's journal is missing, the pet session seals a new "unverified link" record (event 22) before the linked load. Any other error opening that journal refuses the link.
- **Inference and hemisphere decisions use the deterministic math (H3 and H4, `f93b85f`).** pc_math gains `pc_sin` and `pc_sqrtf`. The G4 model (RMSNorm, RoPE and the embedding, PLE and projection scales), the hemisphere set (exp), the hemisphere driver (log) and maze reinforcement learning (exp) now call pc_math instead of the C library's math.
- **The verify cache builds with every warning an error on Linux gcc 13 (M1, `c5a1e80`).** A path too long for the memo now rejects the cache instead of being cut short, and the result of writing the time stamp is checked.
- **No clocks in the verify-reuse journal record (M2, `3ea540b`).** The reuse record (event 19) no longer carries a file time or a date, so the journal does not depend on wall clocks.
- **Pillar save and plain load fail when their record cannot be sealed (M3, `8525124`).** They used to ignore the result of the journal append and report success, which could leave a gap in the self's history.
- **A pillar file that is there but unreadable is not a missing pillar (M4, `a6e0060`).** Only a missing file loads as an empty pillar. An existing file that cannot be read now fails the load and the emotion file check, with a plain message.
- **Record lengths cannot wrap (M6, `f0506e5`).** A chain record whose payload is 4 GiB or more is refused, and the length-prefixed writers mark the buffer failed instead of writing a wrapped 32-bit length.
- **The GGUF reader refuses tensors of unknown type (M7, `506a686`).** The reader now knows the block sizes of the importance quants, the ternary quants and MXFP4, and refuses any other unknown type, so every tensor's byte extent is checked against the file as its header promises.
- **Each saved pillar file reaches the disk before it replaces the old one (M9, partial, `a5de773`).** The temp file is flushed and synced before the rename, and on POSIX systems the folder is synced after it.

**Test-setup fixes found along the way:**

- **thread-gate has its own fixture folder (`ae18077`).** Under `make -j`, thread-gate and model-test both wrote `build/tg/tiny.gguf`. This is the likely cause of the thread-gate anomaly in the review that could not be reproduced.
- **test_research can write to its own folder (`7dfa630`).** core-test and model-test both ran it in the repository root under `make -j`, where it raced on its side logs. model-test now runs it with `--dir build/model-research`.
- **test_stageb_door builds on Linux (`687a89c`).** It asks for POSIX `clock_gettime`.

**Golden change:** the `test_pet_session` goldens changed on purpose. Each switch now seals a load-completion record (C1), and the reuse record dropped its clock (M2), so the journal bytes differ. The changed goldens are TURN1_HEAD, TURN1_STATE, MEM_END, SIT1 and SIT2_STATE, and the reuse counts, now 4 and 5. No other golden changed on any platform.

**Open, waiting on a design decision:**

- **M5.** `pchie_chain_restore_head` does not mark a restored SHA-256 or FNV chain as restored.
- **M8.** The Glimmer swap does not enforce the external engine's context and KV reset duty.
- **M9 (the rest).** A crash between two pillar files can still leave some pillars from the new save and some from the old one. Closing that needs a manifest or a generation stamp.
- **M10.** Some non-pillar outputs are still written directly, without a temp file and rename.
