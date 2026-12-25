/* Bolt PCHIE (C port) - P2 completed-experiment receipts and offline verification
 * (schema PCRC/1).
 *
 * P1's manifest declares what a run was configured to be. A receipt closes the
 * run: it binds the manifest digest to the terminal journal head, the journal
 * record count, the completion status, and the result digest, in one record
 * signed once at close with Ed25519 (RFC 8032). The format, field registry,
 * signing payload, bundle layout, trust policy format, and verifier contract
 * are specified in docs/Receipt-Schema-v1.md.
 *
 * The Ed25519 implementation is Monocypher 4.0.2, vendored byte-for-byte under
 * third_party/monocypher/ (see its UPSTREAM.md for provenance). No homegrown
 * curve code. No secret is ever a receipt field: no signing key, no ratchet
 * salt, no private chain state; the signature lives in a detached sidecar.
 *
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_RECEIPT_H
#define PCHIE_C_RECEIPT_H
#include "pchie_c/chain.h" /* pchie_bytebuf */
#include "pchie_c/run_manifest.h"
#include "pchie_c/sha256.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_RECEIPT_VERSION 1
#define PCHIE_RECEIPT_MAX_FIELDS 64
#define PCHIE_RECEIPT_MAX_STR 1024
#define PCHIE_RECEIPT_MAX_BYTES 4096
/* E-005 (audit fixes round): caps for pchie_receipt_analyze_journal, sized in
 * the family of the tree's existing caps and modeled on the bolt-vsr CONF-3
 * caps (CITED). Past any cap the analysis fails closed with the cap named. */
#define PCHIE_RECEIPT_JOURNAL_MAX_LINES 20000
#define PCHIE_RECEIPT_JOURNAL_MAX_LINE_BYTES 8192
#define PCHIE_RECEIPT_JOURNAL_MAX_BYTES 16777216
#define PCHIE_RECEIPT_PROFILE_BUNDLE "PCRC-BUNDLE/1"
/* The certified research profile (packet Amendment 1): a manifest profile from
 * docs/Run-Manifest-Schema-v1.md that the producer carries into the receipt's PROFILE
 * field. Bundles under it use the same PCRC/1 format; the name identifies the research
 * profile the run was executed under and must be verified under, and it activates the
 * certified-profile rules (complete source provenance at the manifest layer, C1-R01;
 * mandatory trust-policy digest binding, C1-R03). */
#define PCHIE_RECEIPT_PROFILE_CERTIFIED "KEEN-COMPAT-1"

/* Field tags (docs/Receipt-Schema-v1.md, Section 1). */
enum
{
	PCHIE_RC_PROFILE = 0x0001,
	PCHIE_RC_RUN_ID = 0x0002,
	PCHIE_RC_BRANCH_ID = 0x0003,
	PCHIE_RC_MANIFEST_FULL_DIGEST = 0x0010,
	PCHIE_RC_MANIFEST_CONFIG_DIGEST = 0x0011,
	PCHIE_RC_JOURNAL_ID = 0x0020,
	PCHIE_RC_JOURNAL_GENESIS_HEAD = 0x0021,
	PCHIE_RC_TERMINAL_JOURNAL_HEAD = 0x0022,
	PCHIE_RC_RECORD_COUNT = 0x0023,
	PCHIE_RC_COMPLETION_STATUS = 0x0030,
	PCHIE_RC_RESULT_DIGEST = 0x0031,
	PCHIE_RC_RESULT_ID = 0x0032,
	PCHIE_RC_SIGNER_ROLE = 0x0040,
	PCHIE_RC_KEY_ID = 0x0041,
	PCHIE_RC_TRUST_POLICY_ID = 0x0042,
	PCHIE_RC_SIGNED_UNIX_SECONDS = 0x0043,
	/* C1 (C1-A04): SHA-256 over the canonical rendering of the trust policy the receipt was
	 * signed under. Optional: receipts issued before C1 do not carry it, and their signing
	 * payload is unchanged byte for byte. When present, the digest is part of the signed
	 * payload (appended after KEY_ID) and the verifier recomputes it from the supplied
	 * policy: a policy altered under the same policy id fails authorization. */
	PCHIE_RC_TRUST_POLICY_DIGEST = 0x0044,
	PCHIE_RC_CHAIN_MODE = 0x0050
};

/* Completion status values (the packet's terminal reasons). */
enum
{
	PCHIE_RC_STATUS_CLEAN = 1,
	PCHIE_RC_STATUS_ABORTED = 2,
	PCHIE_RC_STATUS_INCOMPLETE = 3
};

typedef enum
{
	PCHIE_RT_STR = 1,
	PCHIE_RT_U64 = 2,
	PCHIE_RT_U32 = 3,
	PCHIE_RT_SHA256 = 5
} pchie_receipt_type;

typedef struct
{
	uint16_t tag;
	pchie_receipt_type type;
	uint8_t *data; /* owned payload bytes, exactly len */
	size_t len;
} pchie_receipt_field;

typedef struct
{
	pchie_receipt_field *fields; /* kept in ascending tag order */
	size_t n, cap;
	bool oom;
} pchie_receipt;

void pchie_receipt_init(pchie_receipt *r);
void pchie_receipt_free(pchie_receipt *r);

bool pchie_receipt_field_info(uint16_t tag, pchie_receipt_type *type, const char **name);
const char *pchie_receipt_field_name(uint16_t tag);

/* Setters mirror the manifest builder: order-independent, canonical result. */
bool pchie_receipt_set_str(pchie_receipt *r, uint16_t tag, const char *s, const char **err);
/* Length-exact setter (fix run 2026-12-22, review M1): receipt string fields are
 * stored length-delimited with NO NUL terminator, so copying a parsed field through
 * pchie_receipt_set_str reads past its end. Use this setter with the field's length
 * whenever the source is field data rather than a C string. Mirrors
 * pchie_manifest_set_bytes. */
bool pchie_receipt_set_bytes(pchie_receipt *r, uint16_t tag, const void *data, size_t len, const char **err);
bool pchie_receipt_set_u64(pchie_receipt *r, uint16_t tag, uint64_t v, const char **err);
bool pchie_receipt_set_u32(pchie_receipt *r, uint16_t tag, uint32_t v, const char **err);
bool pchie_receipt_set_sha256(pchie_receipt *r, uint16_t tag, const uint8_t digest[32], const char **err);

/* Field data returned by the getters below is length-delimited and is NOT
 * NUL-terminated (fix run 2026-12-22, review M1): always use the returned length,
 * never a string function, on get_str data. */
const pchie_receipt_field *pchie_receipt_get(const pchie_receipt *r, uint16_t tag);
bool pchie_receipt_get_u64(const pchie_receipt *r, uint16_t tag, uint64_t *out);
bool pchie_receipt_get_u32(const pchie_receipt *r, uint16_t tag, uint32_t *out);
bool pchie_receipt_get_str(const pchie_receipt *r, uint16_t tag, const char **out, size_t *len);
bool pchie_receipt_get_sha256(const pchie_receipt *r, uint16_t tag, uint8_t out[32]);

/* Canonical serialization (framing magic "PCRC") and its strict inverse. */
bool pchie_receipt_serialize(const pchie_receipt *r, pchie_bytebuf *out, const char **err);
bool pchie_receipt_parse(const uint8_t *bytes, size_t n, pchie_receipt *out, const char **err);

/* Receipt digest: SHA-256 over the serialized receipt, framed "PCRC". */
bool pchie_receipt_digest(const pchie_receipt *r, uint8_t out[32], const char **err);

/* Completeness per schema Section 1: every required field present and well
 * formed; the journal pair (JOURNAL_ID, JOURNAL_GENESIS_HEAD) both present or
 * both absent; COMPLETION_STATUS in range; KEY_ID is 16 lowercase hex. */
bool pchie_receipt_check_complete(const pchie_receipt *r, const char **err);

/* The domain-separated canonical signing payload (schema Section 2), rebuilt
 * from the parsed fields. This is the only byte string a receipt signature
 * ever covers. */
bool pchie_receipt_signing_payload(const pchie_receipt *r, pchie_bytebuf *out, const char **err);

/* ---- Ed25519 keys (Monocypher-backed) ---- */
typedef struct
{
	uint8_t seed[32];
	uint8_t secret[64]; /* Monocypher expanded secret key; wiped on free */
	uint8_t pub[32];
	char key_id[17]; /* first 16 hex of SHA-256(pub) */
} pchie_ed_key;

void pchie_ed_key_id(const uint8_t pub[32], char out[17]);
bool pchie_ed_key_from_seed(pchie_ed_key *k, const uint8_t seed[32]);
bool pchie_ed_key_generate(pchie_ed_key *k, const char **err);
void pchie_ed_key_free(pchie_ed_key *k);
bool pchie_ed_sign(const pchie_ed_key *k, const uint8_t *msg, size_t n, uint8_t sig[64]);
bool pchie_ed_verify(const uint8_t pub[32], const uint8_t *msg, size_t n, const uint8_t sig[64]);

/* Key files (schema Section 4). The secret file refuses a path whose
 * existing parent chain cannot be created. The git-tree refusal lives in
 * the keygen tool, not here.
 * Permissions and sync, per platform (E-013): on POSIX the secret file is
 * created mode 0600 and fsynced before close. On Windows the file is
 * created exclusively and _commit is called before close, but NO
 * restrictive ACL is applied: the file inherits the containing
 * directory's default ACL, so the 0600 guarantee does NOT hold on
 * Windows and operators must place secret keys in a directory whose ACL
 * they control. Windows verification is BLOCKED (no Windows host). */
bool pchie_ed_key_write(const char *path, const pchie_ed_key *k, const char *role, const char **err);
bool pchie_ed_key_read(const char *path, pchie_ed_key *k, char *role_out, size_t role_cap, const char **err);
bool pchie_ed_pub_write(const char *path, const uint8_t pub[32], const char *role, const char **err);
bool pchie_ed_pub_read(const char *path, uint8_t pub[32], char *role_out, size_t role_cap, const char **err);

/* ---- Trust policy (schema Section 4) ---- */
typedef struct
{
	char key_id[17];
	char role[32];
	uint8_t pub[32];
	bool revoked;
	uint64_t valid_from, valid_to; /* unix seconds; 0 = unbounded on that side */
} pchie_trust_key;

typedef struct
{
	char profile[64];
	char role[32];
} pchie_trust_require;

typedef struct
{
	char policy_id[64];
	pchie_trust_key *keys;
	size_t nkeys, capkeys;
	pchie_trust_require *reqs;
	size_t nreqs, capreqs;
} pchie_trust_policy;

bool pchie_trust_policy_parse(const char *text, pchie_trust_policy *out, const char **err);
bool pchie_trust_policy_read_file(const char *path, pchie_trust_policy *out, const char **err);
void pchie_trust_policy_free(pchie_trust_policy *p);
const pchie_trust_key *pchie_trust_find(const pchie_trust_policy *p, const char *key_id);
/* The role the policy requires for a profile, or NULL when the policy does not
 * cover the profile at all. */
const char *pchie_trust_required_role(const pchie_trust_policy *p, const char *profile);
/* Canonical trust-policy digest (C1, C1-A04): SHA-256 over a canonical rendering of the
 * policy (header, policy id, keys sorted by key id, requirements sorted by profile, every
 * variable-length field length-prefixed). File formatting (whitespace, line order) cannot
 * change the digest; any semantic change (a key, a role, a status, a window, a requirement)
 * does. False only on allocation failure. */
bool pchie_trust_policy_digest(const pchie_trust_policy *p, uint8_t out[32]);

/* ---- Journal analysis (shared by the producer and the verifier) ---- */
typedef struct
{
	bool ok;		   /* the journal re-derived cleanly */
	char error[320];   /* first re-derivation error, when !ok */
	bool salted;	   /* the genesis is the secret-salt generation */
	bool salt_missing; /* salted, and no salt was supplied */
	uint8_t genesis_head[32];
	bool have_genesis_head;
	uint8_t final_head[32];
	uint64_t length;	 /* entries after genesis, as re-derived */
	bool manifest_bound; /* a kind-255 entry carries the manifest digest */
	char generation[80];
	char genesis_run_id[256];
	/* C1 close protocol: the final entry, when it is a PCLOSE/1 commit record
	 * (kind PCHIE_REC_COMMIT) written by pchie_run_session_close. The record
	 * commits to the pre-close head and length, the completion status, the
	 * manifest full digest, and the source-diff digest (all-zero when the run
	 * used a clean tree), so a truncated journal, a status rewritten after
	 * signing, or a swapped source diff is detectable from the bundle alone. */
	bool has_terminal;
	uint32_t terminal_status;
	uint8_t terminal_manifest_digest[32];
	uint8_t terminal_pre_head[32];
	uint64_t terminal_pre_length;
	uint8_t terminal_diff_digest[32];
	bool terminal_diff_nonzero;
} pchie_journal_analysis;

/* Re-derive the ratchet chain file at chainfile, recompute its genesis head,
 * and scan its entries for the kind-255 manifest binding record. When the
 * journal is salted and have_salt is false, ok is false, salt_missing is true,
 * and the caller reports UNVERIFIED rather than FAIL. */
bool pchie_receipt_analyze_journal(const char *chainfile,
								   const uint8_t *salt,
								   size_t salt_len,
								   bool have_salt,
								   const uint8_t manifest_digest[32],
								   pchie_journal_analysis *out,
								   const char **err);

/* ---- Producer: close a run and sign its receipt ----
 * Fills *r from the manifest and the journal, then signs the canonical payload
 * into sig. Refuses (false, *err) when the manifest is not journal-bound to
 * this chain file, when the journal does not re-derive, when the manifest's
 * genesis head disagrees with the journal's, or when the chain mode is not a
 * ratchet mode (a completion is never signed over a non-evidence journal). */
bool pchie_receipt_close_and_sign(pchie_receipt *r,
								  uint8_t sig[64],
								  const pchie_manifest *m,
								  const char *chainfile,
								  const uint8_t *salt,
								  size_t salt_len,
								  bool have_salt,
								  const uint8_t result_digest[32],
								  const char *result_id,
								  uint32_t completion_status,
								  const pchie_ed_key *key,
								  const char *role,
								  const char *trust_policy_id,
								  uint64_t signed_unix,
								  const char **err);
/* As close_and_sign, and additionally binds the canonical digest of the parsed trust policy
 * pol into the receipt (field TRUST_POLICY_DIGEST, covered by the signature). pol's policy
 * id must equal the policy id the receipt carries, from the argument or the manifest;
 * a mismatch is refused rather than signed over. */
bool pchie_receipt_close_and_sign2(pchie_receipt *r,
								   uint8_t sig[64],
								   const pchie_manifest *m,
								   const char *chainfile,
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
								   const char **err);

/* ---- Verifier core (the pchie_verify tool is a thin shell over this) ---- */
typedef enum
{
	PCHIE_VC_PASS = 0,
	PCHIE_VC_FAIL = 1,
	PCHIE_VC_UNVERIFIED = 2,
	PCHIE_VC_NA = 3
} pchie_vcheck;

typedef struct
{
	pchie_vcheck structure, completeness, authorization, authenticity, inner_chain, replay, evaluation;
	int exit_code;			  /* packet codes: 0, 2, 3, 4, 5, 6 */
	char verdict[16];		  /* PASS, FAIL, UNVERIFIED, LEGACY */
	char first_failed[24];	  /* name of the first failed check, "" when none */
	long first_failed_record; /* journal record implicated, -1 when none */
	char detail[512];		  /* first failure's explanation, or a summary */
	/* identified values, for the report (hex, NUL-terminated) */
	char manifest_full_digest[65], receipt_digest[65], terminal_head[65], key_id[17], signer_role[32];
	uint64_t record_count;
	/* C1 (C1-A04): hex of the trust-policy digest bound into the receipt, "" when the
	 * receipt predates digest binding. */
	char trust_policy_digest[65];
	/* C1-R (C1-R03): historical trust vs current authorization. historical_authorization
	 * is the authorization verdict under the policy the receipt was signed under (the
	 * archived policy, identified by the bound digest); it mirrors `authorization`
	 * whenever the historical check ran. current_authorization is the present-day
	 * verdict under a separately supplied current policy (pchie_verify_bundle2 only);
	 * it is NA when no current policy was supplied. When the current check fails,
	 * `authorization` and the verdict fail with it: historical standing does not
	 * restore present-day authorization. */
	pchie_vcheck historical_authorization, current_authorization;
	/* C1 (C1-A03): the four verification levels, computed from the seven checks and reported
	 * separately because they are different accomplishments. Authenticity: an authorized key
	 * signed this receipt. Evidence integrity: the supplied artifacts match the signed
	 * record. Execution reproducibility and scientific validity are UNVERIFIED by this tool
	 * by construction: it does not re-execute the experiment, and no signature or chain
	 * check can establish that reported conclusions are supported. */
	pchie_vcheck level_authenticity, level_integrity, level_reproducibility, level_scientific;
	/* C1 (C1-A04): set when a receipt was examined. The receipt's SIGNED_UNIX_SECONDS is
	 * signer-provided; nothing in the bundle independently verifies it. */
	char timestamp_caveat[192];
} pchie_verify_result;

/* Verify the bundle at bundle_dir under trust policy pol for the required
 * profile. salt/have_salt carry the journal salt when the caller holds it.
 * legacy_ok implements the packet's opt-in legacy handling. err is accepted
 * for signature uniformity and never written; outcomes are reported through
 * the result struct. */
bool pchie_verify_bundle(const char *bundle_dir,
						 const pchie_trust_policy *pol,
						 const char *profile,
						 const uint8_t *salt,
						 size_t salt_len,
						 bool have_salt,
						 bool legacy_ok,
						 pchie_verify_result *out,
						 const char **err);

/* C1-R03: as pchie_verify_bundle, and additionally judge present-day authorization under
 * current_pol (the CURRENT trust policy) when it is non-NULL. Historical verification
 * still runs against pol, the archived policy the receipt was signed under; the two
 * verdicts are reported separately in the result, and a failure of the current check
 * fails the overall verdict. The receipt's bound trust-policy digest is checked against
 * pol only: it identifies the archived policy by design, and is never required to match
 * the current policy. err is accepted for signature uniformity and never written;
 * outcomes are reported through the result struct. */
bool pchie_verify_bundle2(const char *bundle_dir,
						  const pchie_trust_policy *pol,
						  const pchie_trust_policy *current_pol,
						  const char *profile,
						  const uint8_t *salt,
						  size_t salt_len,
						  bool have_salt,
						  bool legacy_ok,
						  pchie_verify_result *out,
						  const char **err);

#endif
