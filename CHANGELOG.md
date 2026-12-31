# Changelog

All notable changes to Bolt PCHIE are listed here, newest first.

## Unreleased

### Fixes from the December 30, 2026 code review

- **Windows anchor locks are released.** The lock file is opened for reading and writing, so release can read its own nonce back and remove the lock. A parent folder path longer than the buffer is refused instead of truncated.
- **Pet session recovery.** A crash between writing the new sitting record and the checkpoint no longer leaves the self unopenable: a sitting record that is exactly the next uncommitted sitting is treated as uncommitted and the committed checkpoint is used. A retry after a failed checkpoint keeps the retained previous generation when it matches the checkpoint and the live files do not. Snapshot and recovery copies are written through a temp file and rename, and file offsets are 64-bit on Windows. A failed load frees its earlier partial state on retry. A missing checkpoint falls back to the legacy load only when no retained generation exists.
- **Pillars.** A load parses into a scratch set and swaps only when all five files parse. Pillar files are limited to 64 MiB, and data after END, duplicate keys and embedded NUL bytes are refused. Temp files are unique and created exclusively. A group manifest records the saved generation.
- **Restored chains are marked restored (M5).** SHA-256 and FNV chains record a restored mark, readable with pchie_chain_restored, and a restored head must have exactly the length of its chain type.
- **Planning never stalls.** When the primary planning attempt finds no plan, a bounded fallback plan of the domain's primitive tasks is proposed.
- **U8 seats.** The width of the verified stream is checked again after streaming, and a direct feed of another width is refused when a required width is set. Verification reuse within a sitting now streams the pack again and compares the body digest.
- **Glimmer engine calls** have a deadline (PCHIE_GLIMMER_TIMEOUT_MS, default 10 minutes) and an output limit; long lines are reported instead of cut; stopping waits at most 5 seconds; the resident engine is placed in a Windows job that ends it if this process exits; a failed second pipe no longer leaks the first.
- **MCP client.** The read deadline holds even while data keeps arriving, lines and skipped output are bounded, request writes have the same deadline, and out-of-range numeric ids and error codes are handled without undefined conversion.
- **Other fixes.** avatar.pchie is written through a synced temp file and rename. Idle Windows thread-pool workers sleep instead of spinning. .gitattributes checks text out with LF on every platform. Golden checks and the recorded build flags no longer depend on the build directory path. core-test runs test_research in its own folder, and the pet session and speaker tag tests write to a private temporary folder.
- **Tests.** Crash-injection recovery tests in test_pet_session, test_review_fixes (restored chains, pillar refusals, engine deadline), MCP bound and id tests, and test_ternary_convert for the ternary converter, its readers and the serial dispatcher.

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

- **M5.** Closed December 30, 2026: restored SHA-256 and FNV chains are marked restored.
- **M8.** Closed December 30, 2026: a Glimmer swap stops the resident engine and drops the cached prompt and reply.
- **M9 (the rest).** Closed December 30, 2026: pillar saves write a generation manifest last, and a load rolls a mixed set back to the committed generation.
- **M10.** Closed December 30, 2026: the remaining non-pillar outputs are written through a temp file and rename.
