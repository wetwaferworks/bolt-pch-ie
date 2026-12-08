# Release notes

## Unreleased

### Security fixes from Elfie's code review of the C port (7 December 2026)

Elfie reviewed the pure C port at `5b6ca9a`. The review is in [docs/reviews/CODE-REVIEW-2026-12-07.md](docs/reviews/CODE-REVIEW-2026-12-07.md). These notes cover what the fixes change for you. The full list, with commit hashes, is in [CHANGELOG.md](CHANGELOG.md).

### What changed for you

- **Switching packs is all or nothing.** If a directed hemisphere switch fails, the hemisphere keeps the pack it had, and the failure is recorded. A successful switch records a completion entry with the new pack's identity.
- **Reused verifications check the pack header.** A cached verification is reused only if the pack's header still matches, not just its size and time. For a full re-check of the whole pack, use `--reverify`.
- **A missing previous journal is recorded.** When a pet session links to a previous sitting whose journal is missing, it writes an "unverified link" entry instead of linking silently.
- **Inference math is deterministic.** G4 inference and the hemisphere decisions use pc_math, so results do not depend on the platform's math library.
- **Pillar files are safer.** A save or load whose journal record cannot be sealed fails with a plain message. An existing pillar file that cannot be read fails instead of loading an empty pillar. Each saved pillar file is synced to the disk before it replaces the old one.
- **Malformed inputs are refused.** A chain record longer than 4 GiB is refused, and so is a GGUF tensor of an unknown type.
- **Tests run reliably in parallel.** thread-gate and test_research now use their own folders, so a parallel `make test` no longer has them race on shared files.

### Journal change

The pet session journal now has a load-completion entry for each switch and no longer puts a clock value in the reuse entry. Because of that, the `test_pet_session` goldens changed. This was intended.

### Open

- **M5.** A restored SHA-256 or FNV chain is not marked as restored.
- **M8.** The external engine's context and KV reset on a Glimmer swap is a stated duty, not an enforced one.
- **M9 (the rest).** The five pillar files are saved one file at a time, so a crash between files can leave a mix of old and new pillars.
- **M10.** Some non-pillar outputs are still written directly.
