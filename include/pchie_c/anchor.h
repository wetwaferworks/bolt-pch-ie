/* Bolt PCHIE (C port) - transparency anchoring (port of anchoring/ at 7227c05).
 * Hashes are provisional. Additive side log: observes runs, never feeds them. Labels are never upgraded.
 * Nothing here touches any public log or network. Coordinator thread only: no mutex.
 * File lock: the C++ ExclusiveFileLock (flock / LockFileEx) is not used, same ruling as NEML
 * (locks-and-backends.md, reversible). Exclusive writer claim (O_CREAT|O_EXCL, no wait);
 * temp+fsync+rename; O_APPEND appends; a second writer is refused with PCHIE_ANCHOR_BUSY.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_ANCHOR_H
#define PCHIE_C_ANCHOR_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_DID_NOT_REACH_A_COMPLETED_STATE                                               \
	"anchor recovery did not reach a completed state"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_CANNOT_QUARANTINE_A_STALE_LOCK                                         \
	"anchor recovery failed: cannot quarantine a stale lock"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_CANNOT_REMOVE_A_STALE_LOCK                                             \
	"anchor recovery failed: cannot remove a stale lock"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_CANNOT_REMOVE_THE_QUARANTINED_STALE_LOCK                               \
	"anchor recovery failed: cannot remove the quarantined stale lock"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_CANNOT_STAT_A_STALE_LOCK                                               \
	"anchor recovery failed: cannot stat a stale lock"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_PART_WAY_RE_INSPECT_BEFORE_RETRYING                                    \
	"anchor recovery failed part way; re-inspect before retrying"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_A_LOCK_CHANGED_STATE_DURING_RECOVERY                                  \
	"anchor recovery refused: a lock changed state during recovery"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_A_LOCK_FILE_WAS_SWAPPED_DURING_RECOVERY                               \
	"anchor recovery refused: a lock file was swapped during recovery; the foreign "
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_CANNOT_CREATE_A_PRESERVED_COPY_OF_THE                                 \
	"anchor recovery refused: cannot create a preserved copy of the torn log"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_CANNOT_CREATE_THE_PRESERVED_COPIES                                    \
	"anchor recovery refused: cannot create the preserved-copies directory"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_CANNOT_READ_ANCHORS_LOG_TO_PRESERVE_THE                               \
	"anchor recovery refused: cannot read anchors.log to preserve the torn segment"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_CANNOT_WRITE_THE_PRESERVED_COPY_OF_THE                                \
	"anchor recovery refused: cannot write the preserved copy of the torn log"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_THE_LOG_BECAME_BUSY_DURING_RECOVERY                                   \
	"anchor recovery refused: the log became busy during recovery"
#define PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_TORN_TAIL_PRESERVATION_IS_NOT                                         \
	"anchor recovery refused: torn-tail preservation is not implemented on this platform"
#define PCHIE_ANCHOR_ERR_NONE ""
#define PCHIE_ANCHOR_MIN_CAP 64
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PCHIE_ANCHOR_BUSY "anchor busy: another writer already holds this lock"
#define PCHIE_RATCHET_FILE_TAG "pchie.ratchet.v2.chainfile"
#define PCHIE_VISNAV_GENERATION_ID "pchie.visnav.v1-sha256"
#define PCHIE_HBS_H 10
#define PCHIE_HBS_P 67
#define PCHIE_HBS_W 15
#define PCHIE_HBS_LEAVES (1u << PCHIE_HBS_H)
#define PCHIE_HBS_SIG_LEN (4 + 32 + 32 * (PCHIE_HBS_P + PCHIE_HBS_H))
#define PCHIE_FP_ITERS 5200

/* ---- hex / wipe helpers (errors: "bad hex", "bad hash length") ---- */
bool pchie_anchor_unhex(const char *s, uint8_t *out, size_t cap, size_t *n, const char **err);
bool pchie_anchor_unhex32(const char *s, uint8_t out[32], const char **err);

/* ---- crash-safe writes and exclusive writer claim (no flock) ---- */
/* Durable write: temp file, fsync, rename, then a sync of the parent
 * directory. True means a verified durable commit. A failure of the
 * directory sync, including being unable to open the directory at all,
 * returns false with the renamed file left in place for inspection: a
 * completed rename alone is not a durable commit (GZ-001). */
bool pchie_anchor_durable_write(const char *path, const char *data, size_t n, const char **err);
bool pchie_anchor_durable_append(const char *path, const char *data, size_t n, const char **err);
typedef struct
{
	int fd;
	char path[1024];
} pchie_anchor_lock;
bool pchie_anchor_lock_acquire(pchie_anchor_lock *lk, const char *path, char *err, size_t err_cap);
void pchie_anchor_lock_release(pchie_anchor_lock *lk);

/* ---- Merkle tree, RFC 9162 s2.1 ---- */
void pchie_anchor_sha(const uint8_t *p, size_t n, uint8_t out[32]);
void pchie_anchor_leaf_hash(const uint8_t *d, size_t n, uint8_t out[32]);
void pchie_anchor_node_hash(const uint8_t l[32], const uint8_t r[32], uint8_t out[32]);
/* False and *err = "merkle range past the end of the log" / inclusion / consistency messages. */
bool pchie_anchor_mth(const uint8_t (*L)[32], size_t nL, size_t a, size_t b, uint8_t out[32], const char **err);
bool pchie_anchor_inclusion_proof(
	const uint8_t (*L)[32], size_t nL, size_t m, size_t n, uint8_t (**out)[32], size_t *n_out, const char **err);
bool pchie_anchor_consistency_proof(
	const uint8_t (*L)[32], size_t nL, size_t m, size_t n, uint8_t (**out)[32], size_t *n_out, const char **err);
bool pchie_anchor_verify_inclusion(
	const uint8_t leaf[32], uint64_t index, uint64_t size, const uint8_t (*p)[32], size_t np, const uint8_t root[32]);
bool pchie_anchor_verify_consistency(uint64_t first,
									 const uint8_t first_hash[32],
									 uint64_t second,
									 const uint8_t second_hash[32],
									 const uint8_t (*p)[32],
									 size_t np);

/* ---- Hash-based signature (modeled on RFC 8554 LMS/LM-OTS; SHA-256, n=32, w=4, p=67, ls=4, h=10) ---- */
typedef struct
{
	uint8_t I[16], seed[32];
	uint32_t next_q;
	uint8_t (*T)[32]; /* 2 * PCHIE_HBS_LEAVES, malloc'd */
} pchie_hbs_key;
void pchie_hbs_key_wipe(pchie_hbs_key *k);
void pchie_hbs_key_free(pchie_hbs_key *k);
bool pchie_hbs_key_generate(pchie_hbs_key *k, const char *label, const char **err);
bool pchie_hbs_key_from_seed(
	pchie_hbs_key *k, const uint8_t *I, size_t I_len, const uint8_t seed[32], uint32_t next_q, const char **err);
void pchie_hbs_pub(const pchie_hbs_key *k, uint8_t pub[48]);
/* False if the key is exhausted ("HBS key exhausted (1024 signatures)"). Caller persists next_q before releasing sig.
 */
bool pchie_hbs_sign(pchie_hbs_key *k, const uint8_t *msg, size_t n, uint8_t *sig, size_t *sig_len, const char **err);
bool pchie_hbs_verify(const uint8_t pub[48], const uint8_t *msg, size_t n, const uint8_t *sig, size_t sig_len);

/* ---- Anchor record, STH, fingerprint ---- */
typedef struct
{
	char *run_id, *label, *weights_sha256, *chain_head_sha256, *prev_anchor_sha256, *emitted_utc;
	uint64_t chain_length;
	char *chain_generation, *epoch_id; /* empty/NULL for v1 */
	/* C1-R05: exact receipt binding. When either is set the record takes the v3
	 * canonical form and the transparency leaf commits to the completed receipt's
	 * digest and the detached signature's digest in addition to the journal head:
	 * two receipts sharing a journal head but differing anywhere produce distinct
	 * leaves. The receipt and signature live in the published bundle, so the leaf
	 * commits to their digests without any circular dependency (nothing in the
	 * receipt names the anchor). Empty/NULL for v1/v2 records, whose canonical
	 * forms are unchanged. */
	char *receipt_sha256, *receipt_sig_sha256;
} pchie_anchor_record;
void pchie_anchor_record_init(pchie_anchor_record *a);
void pchie_anchor_record_free(pchie_anchor_record *a);
bool pchie_anchor_label_ok(const char *l);
bool pchie_anchor_canonical(const pchie_anchor_record *a, pchie_buf *out);
void pchie_anchor_record_hash(const pchie_anchor_record *a, uint8_t out[32]);
bool pchie_anchor_record_parse(const char *line, pchie_anchor_record *out, const char **err);

typedef struct
{
	char *log_id, *timestamp_utc;
	uint64_t tree_size;
	uint8_t root[32], *sig;
	size_t sig_len;
} pchie_sth;
void pchie_sth_init(pchie_sth *s);
void pchie_sth_free(pchie_sth *s);
bool pchie_sth_signed_text(const pchie_sth *s, pchie_buf *out);
bool pchie_sth_line(const pchie_sth *s, pchie_buf *out);
bool pchie_sth_parse(const char *line, pchie_sth *out, const char **err);
bool pchie_cosig_text(const char *witness, const pchie_sth *s, pchie_buf *out);

bool pchie_fingerprint(const char *chain_head_hex, const char *run_id, int iterations, char out[72]);
bool pchie_fingerprint_for(
	const char *chain_head_hex, const char *run_id, const char *chain_generation, int iterations, char out[72]);

/* ---- Chain file re-derivation ---- */
bool pchie_rederive_visnav_chain(const char *path, uint8_t head[32], uint64_t *len);
const char *pchie_ratchet_file_generation(
	const char *path); /* "" if not a ratchet file; pointer is static/owned? returned via buf */
bool pchie_is_ratchet_chain_file(const char *path);
bool pchie_ratchet_file_generation_copy(const char *path, char *out, size_t cap);
void pchie_ratchet_epoch_id(uint32_t epoch, const uint8_t *commit, size_t n, char *out, size_t cap);

typedef struct
{
	bool ok;
	char error[320];
	uint8_t head[32];
	uint64_t length;
	char generation[80], genesis_run_id[256], epoch_run_id[256], weights_sha256[65], harness[256], epoch_id[96];
} pchie_ratchet_file_result;
/* secret_salt NULL or n=0: recomputable (the default). */
pchie_ratchet_file_result pchie_rederive_ratchet_chain(const char *path, const uint8_t *secret_salt, size_t salt_len);

typedef struct
{
	FILE *f;
	pchie_hash_chain *c;
} pchie_ratchet_file_writer;
bool pchie_ratchet_file_writer_open(pchie_ratchet_file_writer *w,
									const char *path,
									pchie_hash_chain *c,
									const char **err);
bool pchie_ratchet_file_writer_copy_entries(pchie_ratchet_file_writer *w, const char *parent_path, const char **err);
bool pchie_ratchet_file_writer_append(pchie_ratchet_file_writer *w, const pchie_chain_record *r, const char **err);
bool pchie_ratchet_file_writer_reroot(pchie_ratchet_file_writer *w,
									  const char *event,
									  const char *run_id,
									  const uint8_t *detail,
									  size_t detail_len,
									  const char **err);
/* Closes the writer: flush, fsync of the chain file, checked fclose.
 * Returns false when any of those fail, so a caller that re-reads the file
 * (for example to sign a receipt over it) can refuse to proceed (E-004). */
bool pchie_ratchet_file_writer_close(pchie_ratchet_file_writer *w);

/* ---- Log, keys, STH (used by the tool and the verifier test) ---- */
typedef struct
{
	char *dir, *log_id;
	char **recs;
	uint8_t (*L)[32];
	size_t n, cap;
} pchie_anchor_log;
bool pchie_anchor_log_load(pchie_anchor_log *lg, const char *dir, const char **err);
void pchie_anchor_log_free(pchie_anchor_log *lg);
bool pchie_anchor_log_pub(const pchie_anchor_log *lg, uint8_t pub[48], const char **err);
bool pchie_anchor_log_root(const pchie_anchor_log *lg, size_t n, uint8_t out[32], const char **err);
bool pchie_anchor_log_sth(const pchie_anchor_log *lg, size_t n, pchie_sth *out, const char **err);

bool pchie_anchor_mkdir_p(const char *path);
bool pchie_anchor_slurp(const char *path, char **out, size_t *n, const char **err);
bool pchie_anchor_spit(const char *path, const char *data, const char **err);
char *pchie_anchor_trim_dup(const char *s); /* malloc, strips trailing \n\r space */
bool pchie_anchor_now_utc(char out[32]);
bool pchie_witness_id_ok(const char *id);
const char *pchie_require_witness_id(const char *id, const char **err);

bool pchie_anchor_keygen(const char *dir, const char *label, const char **err);
bool pchie_anchor_load_key(const char *path, pchie_hbs_key *k, const char **err);
bool pchie_anchor_save_key(const char *path, const pchie_hbs_key *k, const char **err);
/* Reserves next_q durably under the exclusive claim, then signs. */
bool pchie_anchor_sign_persist(const char *key_path, const char *text, uint8_t *sig, size_t *sig_len, const char **err);
bool pchie_anchor_make_sth(const pchie_anchor_log *lg, size_t n, pchie_sth *out, const char **err);

/* ---- Transactional anchor recovery (C1, amendment C1-A01) ----
 * Before C1, an emit interrupted mid-signing left stale O_EXCL claim files behind and every
 * later emit failed "anchor busy" forever; the only recovery was deleting the lock files by
 * hand (register claim P2-ANCHOR-STALELOCK). Recovery is now an explicit state machine.
 * Lock files are stamped at acquisition with the holder's pid and host (anchor_fs.c), so a
 * lock left by a verified-dead holder on this host is distinguishable from a live writer's.
 * The five operation states:
 *   COMPLETED    no lock is held, the newest STH verifies and covers every record, and the
 *                signing key is consistent with every persisted STH.
 *   ACTIVE       a lock is held by a live holder, or by a holder whose liveness cannot be
 *                verified (another host, an unstamped pre-C1 lock): recovery refuses.
 *   INTERRUPTED  stale locks (verified-dead holder) and/or records appended beyond STH
 *                coverage and/or a torn final record, with signing state consistent:
 *                recovery removes the stale locks, truncates a torn tail (only when it is the
 *                final line, unparseable, and beyond STH coverage: it was never acknowledged),
 *                and issues the covering STH.
 *   INCONSISTENT the signing state or the log itself is in doubt: the key file is unreadable,
 *                a record or STH does not verify, or the key's next_q does not exceed every
 *                leaf index already used by a persisted STH (a one-time index may already have
 *                been reused, or the key file was rolled back after signatures were issued).
 *                Recovery refuses; this state requires an operator, and no code path in this
 *                module ever advances next_q past a suspected reuse to "repair" it.
 *   MISSING      the directory is not an anchor log.
 * The signing order is what makes recovery safe: sign_persist durably saves the ADVANCED key
 * (next_q + 1) before signing with leaf next_q, and the key save is an atomic rename, so an
 * interruption can burn a leaf (reported as a note) but can never leave next_q at or below a
 * leaf whose signature was persisted. The recovery tests fault-inject exactly these windows. */
typedef enum
{
	PCHIE_ANCHOR_STATE_MISSING = 0,
	PCHIE_ANCHOR_STATE_COMPLETED,
	PCHIE_ANCHOR_STATE_ACTIVE,
	PCHIE_ANCHOR_STATE_INTERRUPTED,
	PCHIE_ANCHOR_STATE_INCONSISTENT
} pchie_anchor_state;
#define PCHIE_ANCHOR_C_STALE_ANCHORS_LOCK (1u << 0)
#define PCHIE_ANCHOR_C_STALE_KEY_LOCK (1u << 1)
#define PCHIE_ANCHOR_C_UNACKED_RECORDS (1u << 2) /* appended beyond STH coverage */
#define PCHIE_ANCHOR_C_TORN_TAIL (1u << 3)
#define PCHIE_ANCHOR_C_BURNED_LEAVES (1u << 4) /* note only: reserved leaves never signed with */
#define PCHIE_ANCHOR_C_KEY_UNREADABLE (1u << 5)
#define PCHIE_ANCHOR_C_Q_REUSE_RISK (1u << 6)
#define PCHIE_ANCHOR_C_RECORD_CORRUPT (1u << 7)
#define PCHIE_ANCHOR_C_STH_INVALID (1u << 8)
#define PCHIE_ANCHOR_C_LIVE_LOCK (1u << 9)
#define PCHIE_ANCHOR_C_UNSTAMPED_LOCK (1u << 10)
typedef struct
{
	pchie_anchor_state state;
	uint32_t conditions;
	size_t records;		 /* parseable records in anchors.log */
	size_t covered;		 /* tree size of the newest verified STH (0 when none) */
	int key_read;		 /* the signing key file parsed */
	uint32_t key_next_q; /* valid when key_read */
	int have_used_q;	 /* at least one persisted STH signature was read */
	uint32_t max_used_q; /* highest one-time leaf index in any persisted STH */
	uint32_t burned_leaves;
	char detail[512];
} pchie_anchor_report;
const char *pchie_anchor_state_name(pchie_anchor_state s);
/* Classify a log directory without changing anything. False only when the directory cannot
 * be read at all; the classification is in *rep either way. err is accepted for signature
 * uniformity and never written; outcomes are reported through the result struct. */
bool pchie_anchor_inspect(const char *dir, pchie_anchor_report *rep, const char **err);
typedef struct
{
	/* Permit reclaiming lock files that carry no holder stamp. Such files predate C1 (or were
	 * left by a writer that died before stamping); reclaiming one is an operator decision,
	 * never the default, because a live pre-C1 writer cannot be distinguished from a dead one. */
	int allow_unstamped;
} pchie_anchor_recover_opts;
/* Recover an INTERRUPTED log to COMPLETED. Refuses (false, *err, rep filled) for ACTIVE,
 * INCONSISTENT and MISSING. On success *rep describes the final, re-inspected state. */
bool pchie_anchor_recover(const char *dir,
						  const pchie_anchor_recover_opts *opts,
						  pchie_anchor_report *rep,
						  const char **err);

int pchie_anchor_main(int argc, char **argv);
#endif
