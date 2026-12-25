/* Bolt PCHIE (C port) - C1 run close protocol and atomic evidence publication.
 *
 * Two halves:
 *
 * 1. The run session (the packet close protocol, as a library). A session owns
 *    one ratchet-chain journal file: open writes the genesis, bind appends the
 *    kind-255 manifest binding record, append adds run records, and close
 *    appends exactly one terminal commit record (kind PCHIE_REC_COMMIT,
 *    payload "PCLOSE/1"), freezes the journal, and produces the signed
 *    completed-experiment receipt (P2, with the C1 trust-policy digest binding
 *    when a parsed policy is supplied). The terminal record commits to the
 *    pre-close head and length, the completion status, the manifest full
 *    digest, and the source-diff digest, so the verifier can check the close
 *    from the bundle alone.
 *
 *    Dirty-tree rule (P2-PROV-DIRTYTREE): when the bound manifest declares
 *    CODE_DIRTY, close REFUSES unless a source diff was supplied with
 *    pchie_run_session_set_source_diff; the diff's SHA-256 is committed in the
 *    terminal record and the file is published as the bundle member
 *    source-diff.patch. Supplying a diff for a clean-tree run is likewise
 *    refused: the provenance claim must match the evidence. Capturing the
 *    diff is the caller's environment step (for a git tree: `git diff HEAD`
 *    plus the untracked file list); the session hashes whatever file it is
 *    given at close time.
 *
 *    Salt custody (inherited P2 question, answered here as policy): salts for
 *    certified runs are held by the signing and verifying OPERATOR, outside
 *    models and outside repositories, and are passed by path or memory at
 *    sign and verify time only. A salt is never serialized into any bundle
 *    member (the receipt schema carries no salt by construction), never
 *    committed, and never written next to the bundle it protects.
 *
 *    Scope note (honest): production journals in this tree that are not
 *    ratchet chainfiles (pet-session JSONL over a SHA-256 chain, the
 *    hemispheres journal, the PchStack FNV kv_chain) cannot be closed by
 *    this protocol, and receipts refuse non-ratchet journals by design.
 *    Unifying those journals is E1's work in the packet's delivery map; this
 *    library is the harness-side close protocol every ratchet-journal run
 *    path uses, wired into the receipt producer tool.
 *
 *    Concurrency contract (D-005): the publication root is SINGLE-WRITER.
 *    One process at a time may publish or adopt generations against a
 *    given root; concurrent publishers or adopters against one root are
 *    out of contract. (The promotion transaction is the serialized path:
 *    pchie_promotion_commit_tx holds the incumbent claim across publish.)
 *    Within one process the staging nonce counter is atomic, so two
 *    threads staging different generations never draw the same staging
 *    directory; that removes the in-process nonce race only, and does
 *    not widen the contract: the duplicate check and the CURRENT write
 *    remain a check-then-act pair that the single-writer contract, not a
 *    lock, protects.
 *
 * 2. Generation-directory publication (C1-A02, adopted, not optional).
 *    pchie_bundle_publish_generation stages the bundle members into
 *    <root>/.staging-<id>-<nonce>, verifies the STAGED copy with
 *    pchie_verify_bundle, re-reads every staged member and compares its
 *    SHA-256 against the source member, then renames the staging directory
 *    to <root>/generations/<id> and records the id in <root>/CURRENT, with
 *    directory metadata synchronized at each step. A generation id is
 *    published at most once: a duplicate or conflicting publication under
 *    the same id is refused. An interrupted publication leaves only an
 *    orphaned staging directory, which is never resolvable as a completed
 *    generation; pchie_bundle_orphaned_staging counts them.
 *
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_RUN_CLOSE_H
#define PCHIE_C_RUN_CLOSE_H

#include "pchie_c/anchor.h"
#include "pchie_c/chain.h"
#include "pchie_c/receipt.h"
#include "pchie_c/run_manifest.h"
#include "pchie_c/source_capture.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_PCLOSE_MAGIC "PCLOSE/1"
#define PCHIE_PCLOSE_PAYLOAD_LEN                                                                                       \
	116 /* magic 8 | pre-head 32 | pre-length 8 | status 4 | manifest digest 32 | diff digest 32 */

typedef struct
{
	pchie_hash_chain chain;
	pchie_ratchet_file_writer writer;
	pchie_manifest manifest; /* owned copy, valid when bound */
	uint8_t manifest_full_digest[32];
	uint8_t genesis_head[32];
	char chainfile_path[1024];
	char source_diff_path[1024]; /* "" when none supplied */
	/* C1-R01 provenance registration (owned copies; see set_source_provenance) */
	char prov_capture_path[1024];
	char prov_diff_path[1024];
	char prov_executable_path[1024];
	pchie_source_file *prov_untracked; /* owned array; strings owned */
	size_t prov_n_untracked;
	int prov_registered;
	int writer_open;
	int bound;
	int closed;
} pchie_run_session;

/* Open a session: initialize the ratchet chain from the genesis and create
 * the chain file (the genesis line is written immediately). The genesis head
 * is then available via pchie_run_session_genesis_head so the caller can
 * build the manifest with JOURNAL_GENESIS_HEAD set before binding. */
bool pchie_run_session_open(pchie_run_session *s,
							const char *chainfile_path,
							const pchie_ratchet_genesis *genesis,
							const char **err);
void pchie_run_session_genesis_head(const pchie_run_session *s, uint8_t out[32]);

/* Bind the manifest: its JOURNAL_GENESIS_HEAD must equal the session genesis
 * head and it must be complete; appends the kind-255 binding record and keeps
 * an owned copy for the close. Appends are refused before binding. */
bool pchie_run_session_bind(pchie_run_session *s, const pchie_manifest *m, const char **err);

/* Append one run record through the file writer. Refused before binding and
 * after closing: a closed journal is frozen. */
bool pchie_run_session_append(pchie_run_session *s, const pchie_chain_record *r, const char **err);

/* Record the source-diff path for a dirty-tree run (see the header's
 * dirty-tree rule). The file is hashed at close time. */
bool pchie_run_session_set_source_diff(pchie_run_session *s, const char *path, const char **err);

/* C1-R01 complete source provenance. Register, BEFORE execution, the source capture and
 * the executable the run will use: the PCSC/1 archive written by pchie_source_capture_write
 * (its digest must already be the manifest's SOURCE_CAPTURE_SHA256, committed at binding),
 * the diff file and untracked set the archive was built from, and the executable file
 * (whose digest must already be the manifest's EXECUTABLE_SHA256). The session copies the
 * registration; at close it refuses to close when any of it fails to re-verify: the
 * archive no longer hashes to the committed digest, the archive is internally
 * inconsistent, a rebuild from the registered inputs yields a different digest (the
 * source moved after capture), or the executable no longer hashes to the committed
 * digest. A manifest that carries SOURCE_CAPTURE_SHA256 without this registration cannot
 * close at all: provenance is fail-closed, not caller-optional. The archive is published
 * as the bundle member source-capture.bin when a capture path sits next to the other
 * source members at publication time. */
typedef struct
{
	const char *capture_path;			/* the PCSC/1 archive file written before execution */
	const char *diff_path;				/* the tracked-diff file the archive was built from */
	const pchie_source_file *untracked; /* the untracked set the archive was built from */
	size_t n_untracked;					/* may be 0 with untracked == NULL */
	const char *executable_path;		/* the executable file the run executes */
} pchie_source_provenance;
bool pchie_run_session_set_source_provenance(pchie_run_session *s,
											 const pchie_source_provenance *prov,
											 const char **err);

/* Close the run: enforce the dirty-tree rule, append the terminal commit
 * record, freeze the journal, and produce the signed receipt. When pol is
 * non-NULL the receipt binds the trust-policy digest (C1-A04) via
 * pchie_receipt_close_and_sign2; otherwise the P2 producer is used with the
 * manifest's trust policy id. On success out_receipt and sig are filled and
 * the session is closed; the receipt's bundle members are the manifest (the
 * caller's file), this session's chain file, the result artifact, and the
 * serialized receipt plus signature, ready for generation publication. */
bool pchie_run_session_close(pchie_run_session *s,
							 const uint8_t *salt,
							 size_t salt_len,
							 bool have_salt,
							 const uint8_t result_digest[32],
							 const char *result_id,
							 uint32_t completion_status,
							 const pchie_ed_key *key,
							 const char *role,
							 const pchie_trust_policy *pol,
							 uint64_t signed_unix,
							 pchie_receipt *out_receipt,
							 uint8_t sig[64],
							 const char **err);

/* The "closed, receipt pending" state (fix run 2026-12-22, review M2). Close is
 * not atomic across its two halves: it appends the PCLOSE record and freezes the
 * journal FIRST, then produces and signs the receipt. If receipt production then
 * fails (bad key file, policy mismatch, a journal re-derivation mismatch at
 * signing time), close returns false with the session permanently closed and no
 * receipt, and close cannot be retried in process: the session object offers no
 * way to complete the receipt afterward. This state is fail-closed, never false
 * evidence: the frozen journal is complete and self-describing. The out-of-band
 * recovery procedure is: leave the journal untouched, and produce the receipt
 * with the standalone receipt producer (the P2 receipt tool over the frozen
 * chain file and the run's manifest), then publish the bundle by generation as
 * usual. Operators running a campaign should treat a false return from close as
 * this named state, not as a lost run. */

/* Release the session. Safe at any point; an unclosed session simply has no
 * receipt (the file on disk is an incomplete journal, and no bundle may be
 * published from it as a completed experiment). */
void pchie_run_session_free(pchie_run_session *s);

/* ---- generation publication (C1-A02) ---- */

/* The canonical maximum generation id length, enforced identically by
 * publication, adoption, resolution, and the CURRENT reader (GZ-002).
 * 254 is the largest id the CURRENT writer can ever emit: its content
 * buffer holds the id, one newline, and the terminator in 256 bytes, so
 * every CURRENT written by any version of this code stays within it.
 * The CURRENT file's format is exactly one generation id followed by
 * one newline; anything else is malformed state and fails closed. */
#define PCHIE_GENERATION_ID_MAX_LEN 254

typedef struct
{
	char generation_dir[1200];	/* <root>/generations/<id> after success */
	char staging_dir[1200];		/* the staging directory used (renamed away on success) */
	pchie_verify_result verify; /* verification of the staged bundle */
	/* E-009: the present-day authorization verdict when a current policy was
	 * supplied to a *2 entry point; PCHIE_VC_NA when authorization was judged
	 * historically only (the v1 entry points, or a *2 call with a NULL
	 * current policy). Appended at the end: no existing field moved. */
	pchie_vcheck current_authorization;
} pchie_publish_report;

/* Publish the bundle in src_dir (manifest.pcmf, journal.chainfile,
 * result.bin, receipt.pcrc, receipt.sig, and source-diff.patch when present)
 * as generation `generation_id` under `root`. See the header for the
 * sequence and the refusal rules. rep may be NULL.
 * Authorization basis (E-009): this entry point judges HISTORICAL
 * authorization only, under pol, the archived policy the receipt was signed
 * under. A signer revoked after issuance still passes here; use
 * pchie_bundle_publish_generation2 to enforce present-day authorization. */
bool pchie_bundle_publish_generation(const char *root,
									 const char *src_dir,
									 const char *generation_id,
									 const pchie_trust_policy *pol,
									 const char *profile,
									 const uint8_t *salt,
									 size_t salt_len,
									 bool have_salt,
									 pchie_publish_report *rep,
									 const char **err);

/* E-009: as pchie_bundle_publish_generation, and additionally enforce
 * PRESENT-DAY authorization when current_pol is non-NULL: the staged bundle
 * is verified with pchie_verify_bundle2 under pol (archived) and
 * current_pol (current), and publication is refused when the current check
 * fails, even when historical verification passes. When current_pol is
 * NULL the call behaves exactly like the v1 entry point. The report's
 * current_authorization field records the present-day verdict, or
 * PCHIE_VC_NA when no current policy was supplied. */
bool pchie_bundle_publish_generation2(const char *root,
									  const char *src_dir,
									  const char *generation_id,
									  const pchie_trust_policy *pol,
									  const pchie_trust_policy *current_pol,
									  const char *profile,
									  const uint8_t *salt,
									  size_t salt_len,
									  bool have_salt,
									  pchie_publish_report *rep,
									  const char **err);

/* Read <root>/CURRENT: the id of the most recently published generation. */
bool pchie_bundle_read_current(const char *root, char *out, size_t cap, const char **err);

/* C1-R06 publication crash recovery. pchie_bundle_resolve_current validates CURRENT
 * beyond parsing it: the identifier must be well-formed, generations/<id> must exist,
 * and its full path is returned in out_dir. pchie_bundle_adopt_generation is the recovery
 * path for a complete generation that reached disk but never became the incumbent (the
 * crash window between the rename and the CURRENT write): it refuses unless the
 * generation verifies PASS under the supplied policy and profile, and it never displaces
 * a generation that CURRENT already names and that verifies PASS. An incomplete
 * generation can never be adopted, so it can never become the incumbent through
 * recovery; a CURRENT that is missing, malformed, or names a generation that fails
 * verification is repairable by adoption. rep may be NULL. */
bool pchie_bundle_resolve_current(const char *root, char *out_dir, size_t cap, const char **err);
/* Adoption (C1-R06, see above). Authorization basis (E-009): this entry
 * point judges HISTORICAL authorization only, under pol, the archived
 * policy the receipts were signed under. A signer revoked after issuance
 * still passes here; use pchie_bundle_adopt_generation2 to enforce
 * present-day authorization. */
bool pchie_bundle_adopt_generation(const char *root,
								   const char *generation_id,
								   const pchie_trust_policy *pol,
								   const char *profile,
								   const uint8_t *salt,
								   size_t salt_len,
								   bool have_salt,
								   pchie_publish_report *rep,
								   const char **err);

/* E-009: as pchie_bundle_adopt_generation, and additionally enforce
 * PRESENT-DAY authorization when current_pol is non-NULL: both the
 * incumbent check and the candidate check verify with
 * pchie_verify_bundle2 under pol (archived) and current_pol (current), and
 * adoption is refused when the candidate's current check fails, even when
 * historical verification passes. When current_pol is NULL the call
 * behaves exactly like the v1 entry point. The report's
 * current_authorization field records the candidate's present-day verdict,
 * or PCHIE_VC_NA when no current policy was supplied. */
bool pchie_bundle_adopt_generation2(const char *root,
									const char *generation_id,
									const pchie_trust_policy *pol,
									const pchie_trust_policy *current_pol,
									const char *profile,
									const uint8_t *salt,
									size_t salt_len,
									bool have_salt,
									pchie_publish_report *rep,
									const char **err);

/* Count orphaned staging directories under root (interrupted publications).
 * Returns -1 when the root cannot be listed. */
int pchie_bundle_orphaned_staging(const char *root);

#endif
