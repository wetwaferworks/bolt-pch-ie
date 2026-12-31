/* Bolt PCHIE (C port) - hash chains and the shared crypto helpers. Port of ChainRecord.h, IHashChain.h,
 * Fnv1a64HashChain.h, Sha256HashChain.h, HmacSha256.h, RatchetHashChain.h, ChainEpoch.h, ChainGeneration.h and
 * ChainVerifier.h. The virtual IHashChain becomes one tagged struct with the same operations; the C++ exceptions
 * (invalid_argument, logic_error, length_error) become false returns with a static message in *err.
 *   v1  : h_0 = 32 zero bytes; h_n = SHA256(h_{n-1} || canonical_bytes(record_n))
 *   FNV : h_0 = FNV offset;    h_n = FNV1a64_continue(h_{n-1}, canonical_bytes(record_n))
 *   v2  : ratcheted seal chain "pchie.seal.v2-ratchet" (derivation in RatchetHashChain.h, unchanged)
 * Coordinator thread only. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#ifndef PCHIE_C_CHAIN_H
#define PCHIE_C_CHAIN_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_CHAIN_ERR_CHAIN_RECORD_PAYLOAD_IS_4_GIB_OR_MORE_THE_RECORD_HEADER_HOLDS_A                                \
	"chain: record payload is 4 GiB or more; the record header holds a 32-bit length"
#define PCHIE_CHAIN_ERR_CHAIN_RESTORE_A_SNAPSHOT_HEAD_OF_1_TO_32_BYTES_IS_REQUIRED                                     \
	"chain restore: a snapshot head of 1 to 32 bytes is required"
#define PCHIE_CHAIN_ERR_CHAIN_RESTORE_PREPARE_THE_OFFICIAL_CHAIN_ITSELF_NOT_A_WRAPPER                                  \
	"chain restore: prepare the official chain itself, not a wrapper around it"
#define PCHIE_CHAIN_ERR_CHAIN_RESTORE_THE_RESTORED_HEAD_CANNOT_BE_RE_ROOTED_THE_LIVE                                   \
	"chain restore: the restored head cannot be re-rooted; the live chain is untouched"
#define PCHIE_CHAIN_ERR_CHAIN_RESTORE_THE_STAGED_STATE_FAILED_VERIFICATION_THE_LIVE                                    \
	"chain restore: the staged state failed verification; the live chain is untouched"
#define PCHIE_CHAIN_ERR_HKDF_EXPAND_SHA256_MORE_THAN_255_32_BYTES_REQUESTED                                            \
	"hkdf_expand_sha256: more than 255 * 32 bytes requested"
#define PCHIE_CHAIN_ERR_NOT_A_RATCHETED_CHAIN "not a ratcheted chain"
#define PCHIE_CHAIN_ERR_RATCHETED_CHAIN_NEEDS_A_GENESIS "ratcheted chain needs a genesis"
#define PCHIE_CHAIN_ERR_RATCHET_CHAIN_RESTORED_HEAD_MUST_BE_RE_ROOTED_REROOT_BEFORE_THE                                \
	"ratchet chain: restored head must be re-rooted (reroot) before the next append"
#define PCHIE_CHAIN_ERR_RATCHET_GENESIS_C_API_SALT_LIMIT_IS_64_BYTES "ratchet genesis: C API salt limit is 64 bytes"
#define PCHIE_CHAIN_ERR_RATCHET_GENESIS_MISSING_GENERATION_OR_RUN_ID "ratchet genesis: missing generation or run_id"
#define PCHIE_CHAIN_ERR_RATCHET_GENESIS_MISSING_INPUT_OR_C_API_STRING_LIMIT_EXCEEDED                                   \
	"ratchet genesis: missing input or C API string limit exceeded"
#define PCHIE_CHAIN_ERR_RATCHET_GENESIS_OUT_OF_MEMORY "ratchet genesis: out of memory"
#define PCHIE_CHAIN_ERR_RATCHET_GENESIS_RUN_ID_IS_EMPTY "ratchet genesis: run_id is empty"
#define PCHIE_CHAIN_ERR_RATCHET_GENESIS_SECRET_SALT_MUST_BE_AT_LEAST_16_BYTES                                          \
	"ratchet genesis: secret salt must be at least 16 bytes"
#define PCHIE_CHAIN_ERR_RATCHET_GENESIS_THE_SALTED_GENERATION_AND_A_SECRET_SALT_GO                                     \
	"ratchet genesis: the salted generation and a secret salt go together"
#define PCHIE_CHAIN_ERR_RATCHET_GENESIS_WEIGHTS_SHA256_MUST_BE_32_BYTES                                                \
	"ratchet genesis: weights_sha256 must be 32 bytes"
#define PCHIE_CHAIN_ERR_RATCHET_RE_ROOT_DETAIL_SHA256_MUST_BE_32_BYTES "ratchet re-root: detail_sha256 must be 32 bytes"
#define PCHIE_CHAIN_ERR_RATCHET_RE_ROOT_EVENT_AND_EPOCH_RUN_ID_REQUIRED_RUN_ID_LIMIT                                   \
	"ratchet re-root: event and epoch_run_id required; run id limit 255 bytes"
#define PCHIE_CHAIN_ERR_RATCHET_RE_ROOT_MISSING_EVENT_OR_RUN_ID "ratchet re-root: missing event or run id"
#define PCHIE_CHAIN_ERR_UNKNOWN_CHAIN_GENERATION "unknown chain generation"
#define PCHIE_CHAIN_MIN_CAP 64
#include "pchie_c/sha256.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- growable byte buffer (the std::vector<uint8_t> the C++ passed around) ---- */
typedef struct
{
	uint8_t *p;
	size_t n, cap;
	bool oom;
} pchie_bytebuf;
void pchie_bytes_init(pchie_bytebuf *b);
void pchie_bytes_free(pchie_bytebuf *b); /* wipes before freeing */
void pchie_bytes_put(pchie_bytebuf *b, const void *data, size_t n);
void pchie_bytes_put_str(pchie_bytebuf *b, const char *s);
void pchie_bytes_put_u8(pchie_bytebuf *b, uint8_t v);
void pchie_bytes_put_u32be(pchie_bytebuf *b, uint32_t v);
void pchie_bytes_put_u64be(pchie_bytebuf *b, uint64_t v);
void pchie_bytes_put_lp(pchie_bytebuf *b, const char *s); /* u32be(len) | s */

/* ---- crypto helpers (HmacSha256.h) ---- */
void pchie_wipe(void *p, size_t n); /* volatile writes: never dropped by the compiler */
void pchie_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32]);
void pchie_hkdf_extract_sha256(
	const uint8_t *salt, size_t salt_len, const uint8_t *ikm, size_t ikm_len, uint8_t prk[32]);
#define PCHIE_HKDF_SHA256_MAX_LEN ((size_t)255 * 32)
/* False (and *err) when len exceeds 255 * 32 (the RFC 5869 cap; never wraps the counter). */
bool pchie_hkdf_expand_sha256(const uint8_t *prk,
							  size_t prk_len,
							  const uint8_t *info,
							  size_t info_len,
							  uint8_t *okm,
							  size_t len,
							  const char **err);
bool pchie_ct_equal(const uint8_t *a, size_t an, const uint8_t *b, size_t bn); /* time depends on lengths only */

/* ---- records (ChainRecord.h) ---- */
typedef enum
{
	PCHIE_REC_GENESIS = 0,
	PCHIE_REC_MODEL = 1,
	PCHIE_REC_CONFIG = 2,
	PCHIE_REC_PROMPT = 3,
	PCHIE_REC_EXPANSION = 4,
	PCHIE_REC_SELECTION = 5,
	PCHIE_REC_LEAF_VALUE = 6,
	PCHIE_REC_BACKUP = 7,
	PCHIE_REC_COMMIT = 8,
	PCHIE_REC_HANDSHAKE = 9,
	PCHIE_REC_GATE_VERDICT = 10,
	PCHIE_REC_BUDGET_EXHAUSTED = 11,
	PCHIE_REC_CUSTOM = 255
} pchie_record_kind;
typedef struct
{
	uint32_t kind;
	const uint8_t *payload;
	size_t payload_len;
} pchie_chain_record;
/* kind:u32le | payload_len:u32le (the 8-byte prefix of the canonical bytes; the payload follows). */
void pchie_record_header(const pchie_chain_record *r, uint8_t hdr[8]);

/* ---- ratchet genesis (RatchetHashChain.h) ---- */
#define PCHIE_RATCHET_GENERATION_ID "pchie.seal.v2-ratchet"
#define PCHIE_RATCHET_SALTED_GENERATION_ID "pchie.seal.v2-ratchet-salted"
bool pchie_is_ratchet_generation(const char *g);
typedef struct
{
	uint8_t weights_sha256[32];
	size_t weights_len; /* must be 32 (the C++ vector size) */
	const char *run_id;
	const char *harness_version;
	const char *generation;	 /* PCHIE_RATCHET_GENERATION_ID by default */
	uint8_t secret_salt[64]; /* empty (salt_len 0) = recomputable, the default. Never logged. */
	size_t salt_len;
} pchie_ratchet_genesis;
void pchie_ratchet_genesis_init(pchie_ratchet_genesis *g);
/* Switch into secret-salt mode (salt at least 16 bytes, at most 64 in this port). */
bool pchie_ratchet_genesis_with_secret_salt(pchie_ratchet_genesis *g, const uint8_t *salt, size_t n);
bool pchie_ratchet_salt_commitment(const pchie_ratchet_genesis *g, uint8_t out[32]); /* false if salt_len > 64 */
bool pchie_ratchet_genesis_bytes(const pchie_ratchet_genesis *g, pchie_bytebuf *out, const char **err);

/* Pure derivation steps (the chain and any verifier use exactly these). */
bool pchie_ratchet_genesis_state(const pchie_ratchet_genesis *g, uint8_t ck0[32], const char **err);
void pchie_ratchet_genesis_head(const uint8_t ck0[32], uint8_t head[32]);
void pchie_ratchet_step_key(const uint8_t ck[32], uint8_t mk[32]);
void pchie_ratchet_seal(
	const uint8_t mk[32], const uint8_t head_prev[32], uint64_t n, const pchie_chain_record *r, uint8_t out[32]);
void pchie_ratchet_advance(const uint8_t ck[32], const uint8_t seal_n[32], uint8_t out[32]);
bool pchie_ratchet_epoch_commitment(uint32_t epoch,
									const uint8_t parent_head[32],
									uint64_t parent_length,
									const char *event,
									const char *epoch_run_id,
									const uint8_t *detail,
									size_t detail_len,
									uint8_t out[32],
									const char **err);
void pchie_ratchet_reroot_state(const uint8_t parent_head[32], const uint8_t c[32], uint8_t ck[32]);
void pchie_ratchet_reroot_head(const uint8_t ck[32], const uint8_t c[32], uint8_t head[32]);

/* ---- chains (IHashChain and its three implementations) ---- */
typedef enum
{
	PCHIE_CHAIN_FNV = 0,
	PCHIE_CHAIN_SHA256 = 1,
	PCHIE_CHAIN_RATCHET = 2
} pchie_chain_type;
typedef struct pchie_hash_chain
{
	pchie_chain_type type;
	uint8_t head[32];
	uint64_t fnv;
	size_t length;
	/* ratchet only */
	pchie_ratchet_genesis genesis;
	char run_id[256], harness_version[256], generation[64], epoch_run_id[256];
	uint8_t ck[32];
	uint32_t epoch;
	uint8_t epoch_commitment[32];
	bool detached;
	/* Set by a restore (restore_head or a committed prepared restore) for every chain type,
	 * so a restored SHA-256 or FNV chain is distinguishable from one that continued
	 * normally (JD: restored chains are marked restored). Cleared by reset. Not hashed. */
	bool restored;
	/* a side wrapper (TESLA etc.) points at its official inner chain; NULL means this one */
	struct pchie_hash_chain *official;
	/* optional append observer (the C++ IHashChain decorators: recording chains, side streams). Called after a
	 * successful append (r != NULL) and after a restore_head (r == NULL); never hashed. Set after init. */
	void (*observer)(void *ctx, const struct pchie_hash_chain *c, const pchie_chain_record *r);
	void *observer_ctx;
} pchie_hash_chain;

void pchie_chain_init_fnv(pchie_hash_chain *c);
void pchie_chain_init_sha256(pchie_hash_chain *c);
bool pchie_chain_init_ratchet(pchie_hash_chain *c, const pchie_ratchet_genesis *g, const char **err);
void pchie_chain_destroy(pchie_hash_chain *c);			  /* wipes the ratchet state and salt */
size_t pchie_chain_head_bytes(const pchie_hash_chain *c); /* 8 for FNV, 32 otherwise */
bool pchie_chain_reset(pchie_hash_chain *c, const char **err);
/* False only for a detached ratchet chain ("restored head must be re-rooted"). */
bool pchie_chain_append(pchie_hash_chain *c, const pchie_chain_record *r, const char **err);
size_t pchie_chain_head(const pchie_hash_chain *c, uint8_t out[32]);
size_t pchie_chain_length(const pchie_hash_chain *c);
/* Restores head and length. The head must have exactly the chain type's head size
 * (8 bytes for FNV, 32 otherwise); otherwise the chain is left unchanged.
 * Marks the chain restored. */
void pchie_chain_restore_head(pchie_hash_chain *c, const uint8_t *head, size_t head_len, size_t length);
bool pchie_chain_restored(const pchie_hash_chain *c);
/* Save or reload the restored mark beside the chain. Load succeeds only when the saved head and length match. */
bool pchie_chain_save_restored(const pchie_hash_chain *c, const char *path);
bool pchie_chain_load_restored(pchie_hash_chain *c, const char *path);
bool pchie_chain_reroot(pchie_hash_chain *c,
						const char *event,
						const char *epoch_run_id,
						const uint8_t *detail,
						size_t detail_len,
						const char **err);
uint64_t pchie_chain_fnv_head_u64(const pchie_hash_chain *c);
/* ChainEpoch.h: re-root a ratcheted chain at a fork/resume point; no-op (false) for every other chain. */
bool pchie_reroot_if_ratcheted(
	pchie_hash_chain *c, const char *event, const char *site, const uint64_t *where, size_t n_where);

/* ---- prepared (transactional) restore: C1, closing T1-ATOMIC ----
 * Gizmo's five-step transaction sequence, chain half. Prepare validates the inputs and stages the
 * restored state (for a ratchet chain: restored, then re-rooted) on a private copy of the chain;
 * the staged head, length and detached flag are read back into the prep record so the caller can
 * verify them before publishing. Commit publishes the staged state in one struct copy and fires
 * the restore notification (the observer call pchie_chain_restore_head used to make). A failed
 * prepare leaves the live chain bit-for-bit untouched: in particular it is never left detached by
 * a restore whose re-root then failed, which is the state the pre-C1 stepback rollback could
 * strand. Prepare the official chain itself, not a wrapper pointing at it (official must be NULL
 * or the chain itself); commit preserves the live chain's official link and observer. */
typedef struct
{
	pchie_hash_chain staged; /* private working copy; valid only while valid is true */
	uint8_t head[32];		 /* staged head, read back after staging */
	size_t head_len;
	size_t length; /* staged length (snapshot length + 1 for a ratchet chain) */
	bool detached; /* staged detached flag (always false in a valid prep) */
	bool valid;
} pchie_chain_restore_prep;
bool pchie_chain_prepare_restore(pchie_chain_restore_prep *prep,
								 const pchie_hash_chain *chain,
								 const uint8_t *head,
								 size_t head_len,
								 size_t length,
								 const char *event,
								 const char *site,
								 const uint64_t *where,
								 size_t n_where,
								 const char **err);
void pchie_chain_commit_restore(pchie_hash_chain *chain, pchie_chain_restore_prep *prep);
void pchie_chain_restore_prep_dispose(pchie_chain_restore_prep *prep);

/* ChainGeneration.h */
typedef enum
{
	PCHIE_GEN_SHA256_V1 = 1,
	PCHIE_GEN_RATCHET_V2 = 2
} pchie_chain_generation;
#define PCHIE_DEFAULT_CHAIN_GENERATION PCHIE_GEN_SHA256_V1
const char *pchie_chain_generation_id(pchie_chain_generation g);
bool pchie_parse_chain_generation(const char *s, pchie_chain_generation *out, const char **err);
bool pchie_make_hash_chain(pchie_hash_chain *c,
						   pchie_chain_generation g,
						   const pchie_ratchet_genesis *genesis,
						   const char **err);

/* ChainVerifier.h: replay records and compare the final head (index of a divergence stays unknown). */
typedef struct
{
	bool ok;
	size_t first_bad_index;
	bool first_bad_index_unknown;
	const char *message;
} pchie_chain_verify_result;
pchie_chain_verify_result pchie_chain_verify(pchie_hash_chain *scratch,
											 const pchie_chain_record *records,
											 size_t n,
											 const uint8_t *expected_head,
											 size_t expected_len);
#endif
