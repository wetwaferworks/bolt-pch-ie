/* Bolt PCHIE (C port) - C1-R01 complete source provenance: the PCSC/1 source-capture archive.
 *
 * Gizmo's C1 review (C1-R01): a dirty-tree run's `git diff HEAD` plus a list of untracked
 * filenames does not preserve the source that produced an executable. A list of names does
 * not preserve contents, and a patch hashed after execution establishes the patch's
 * integrity, not that it produced the executable. The capture answers both halves:
 *
 *   - WHAT is preserved: one archive holding the complete tracked source diff AND the full
 *     contents (with per-entry SHA-256) of every relevant untracked source file, in a
 *     canonical order, so the archive digest is a source identity.
 *   - WHEN it binds: the archive is written BEFORE execution and its digest is committed
 *     into the run manifest (SOURCE_CAPTURE_SHA256) at binding time, before the run's first
 *     event. The run session re-verifies at completion (the archive file still hashes to
 *     the committed digest, the archive is internally consistent, a rebuild from the same
 *     inputs reproduces the digest, and the executable still hashes to EXECUTABLE_SHA256),
 *     so the identity that was captured is the identity the run is closed under.
 *
 * Format (PCSC/1), all integers big-endian, no padding:
 *   "PCSC" | version u16 = 1 | entry_count u32
 *   per entry: kind u8 (0 = tracked diff, 1 = untracked file) | path_len u32 | path bytes
 *              (relative, '/'-separated, no NUL) | content_len u64 | content_sha256 32
 *              | content bytes
 * Exactly one kind-0 entry, first, path "tracked.diff"; kind-1 entries follow in ascending
 * path order with unique paths. The archive digest is SHA-256 over the whole archive.
 *
 * Capturing the inputs (running git, choosing the relevant untracked files) remains the
 * caller's environment step, as with the C1 source diff; this module assembles, digests,
 * and verifies. What the protocol guarantees is that the capture, once committed, cannot
 * be altered or substituted without detection, and that the run cannot close if the
 * source inputs or the executable changed after capture.
 *
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_SOURCE_CAPTURE_H
#define PCHIE_C_SOURCE_CAPTURE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_SOURCE_CAPTURE_MAX_BYTES (64u * 1024u * 1024u)
#define PCHIE_SOURCE_CAPTURE_MAX_ENTRIES 4096

/* One untracked source file to preserve: rel_path is its path relative to the tree root
 * (the identity inside the archive); abs_path is where its contents are read from. */
typedef struct {
    const char *rel_path;
    const char *abs_path;
} pchie_source_file;

/* Build the canonical archive from the tracked diff file and the untracked set, write it
 * durably to out_path, and return its SHA-256 in digest_out. The untracked set is sorted
 * by rel_path internally; duplicate or malformed relative paths are refused. */
bool pchie_source_capture_write(const char *out_path, const char *diff_abs_path,
                                const pchie_source_file *untracked, size_t n_untracked,
                                uint8_t digest_out[32], const char **err);

/* Rebuild the canonical archive in memory from the same inputs and return its digest,
 * without writing anything. At completion this is compared against the digest committed
 * before execution: any change to the diff or to an untracked file since capture changes
 * the digest. */
bool pchie_source_capture_rebuild_digest(const char *diff_abs_path,
                                         const pchie_source_file *untracked, size_t n_untracked,
                                         uint8_t digest_out[32], const char **err);

/* Verify an archive file: its whole-archive SHA-256 must equal expected_digest (when
 * expected_digest is non-NULL), it must parse under the PCSC/1 rules, and every entry's
 * stored content hash must recompute from the entry's content bytes. */
bool pchie_source_capture_verify(const char *path, const uint8_t expected_digest[32], const char **err);

#endif
