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
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_AN_ENTRY_S_CONTENT_HASH_DOES_NOT_RECOMPUTE                             \
	"source capture: an entry's content hash does not recompute"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_ARCHIVE_DIGEST_DOES_NOT_MATCH_THE_COMMITTED                            \
	"source capture: archive digest does not match the committed digest"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_ARCHIVE_EXCEEDS_THE_SIZE_BOUND                                         \
	"source capture: archive exceeds the size bound"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_BAD_UNTRACKED_RELATIVE_PATH                                            \
	"source capture: bad untracked relative path"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_CANNOT_OPEN_AN_INPUT_FILE "source capture: cannot open an input file"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_DUPLICATE_UNTRACKED_RELATIVE_PATH                                      \
	"source capture: duplicate untracked relative path"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_ENTRY_CONTENT_OUT_OF_BOUNDS                                            \
	"source capture: entry content out of bounds"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_ENTRY_COUNT_OUT_OF_RANGE "source capture: entry count out of range"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_ENTRY_PATH_OUT_OF_BOUNDS "source capture: entry path out of bounds"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_INPUT_EXCEEDS_THE_ARCHIVE_SIZE_BOUND                                   \
	"source capture: input exceeds the archive size bound"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_NOT_A_PCSC_1_ARCHIVE "source capture: not a PCSC/1 archive"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_OUT_OF_MEMORY "source capture: out of memory"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_THE_FIRST_ENTRY_IS_NOT_THE_TRACKED_DIFF                                \
	"source capture: the first entry is not the tracked diff"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_TOO_MANY_UNTRACKED_FILES "source capture: too many untracked files"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_TRAILING_BYTES_AFTER_THE_FINAL_ENTRY                                   \
	"source capture: trailing bytes after the final entry"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_TRUNCATED_ENTRY_HEADER "source capture: truncated entry header"
#define PCHIE_SOURCE_CAPTURE_ERR_SOURCE_CAPTURE_UNTRACKED_ENTRIES_ARE_NOT_IN_CANONICAL_ORDER                           \
	"source capture: untracked entries are not in canonical order"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_SOURCE_CAPTURE_MAX_BYTES (64u * 1024u * 1024u)
#define PCHIE_SOURCE_CAPTURE_MAX_ENTRIES 4096

/* One untracked source file to preserve: rel_path is its path relative to the tree root
 * (the identity inside the archive); abs_path is where its contents are read from. */
typedef struct
{
	const char *rel_path;
	const char *abs_path;
} pchie_source_file;

/* Build the canonical archive from the tracked diff file and the untracked set, write it
 * durably to out_path, and return its SHA-256 in digest_out. The untracked set is sorted
 * by rel_path internally; duplicate or malformed relative paths are refused. */
bool pchie_source_capture_write(const char *out_path,
								const char *diff_abs_path,
								const pchie_source_file *untracked,
								size_t n_untracked,
								uint8_t digest_out[32],
								const char **err);

/* Rebuild the canonical archive in memory from the same inputs and return its digest,
 * without writing anything. At completion this is compared against the digest committed
 * before execution: any change to the diff or to an untracked file since capture changes
 * the digest. */
bool pchie_source_capture_rebuild_digest(const char *diff_abs_path,
										 const pchie_source_file *untracked,
										 size_t n_untracked,
										 uint8_t digest_out[32],
										 const char **err);

/* Verify an archive file: its whole-archive SHA-256 must equal expected_digest (when
 * expected_digest is non-NULL), it must parse under the PCSC/1 rules, and every entry's
 * stored content hash must recompute from the entry's content bytes. */
bool pchie_source_capture_verify(const char *path, const uint8_t expected_digest[32], const char **err);

#endif
