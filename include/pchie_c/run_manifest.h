/* Bolt PCHIE (C port) - P1 run provenance manifest (schema PCMF/1).
 *
 * A versioned manifest written at run start, before the first event of the run is
 * accepted, binding code identity, build identity, model and fixture identities,
 * seed issuance (agent and environment streams separately), the full effective
 * configuration, platform and hardware identity, the harness generation stamp, and
 * the run's place in the hash-chain machinery. The format, field registry, parser
 * law and completeness rules are specified in docs/Run-Manifest-Schema-v1.md.
 *
 * Wire discipline (packet P1): fixed magic, version, big-endian fixed-width
 * integers, typed length-prefixed fields in ascending tag order, explicit byte
 * lengths, bounded counts. No implicit C padding, no duplicate tags, no unknown
 * tags, no unconsumed bytes. No secret is ever a field: no signing key, no ratchet
 * salt, no private chain state. Signing is P2 and signs the full digest defined
 * here without changing a byte of this format.
 *
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_RUN_MANIFEST_H
#define PCHIE_C_RUN_MANIFEST_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_ARTIFACT_HASH_DOES_NOT_MATCH_THE_MANIFEST                                      \
	"manifest: artifact hash does not match the manifest"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_BAD_MAGIC "manifest: bad magic"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_BUILD_TREE_HASH_MALFORMED "manifest: build tree hash malformed"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_CANNOT_OPEN_ARTIFACT_FILE "manifest: cannot open artifact file"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_CANNOT_OPEN_MANIFEST_FILE "manifest: cannot open manifest file"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_CANNOT_OPEN_OUTPUT_FILE "manifest: cannot open output file"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_DUPLICATE_FIELD_TAG "manifest: duplicate field tag"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_FIELD_COUNT_OUT_OF_BOUNDS "manifest: field count out of bounds"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_FIELD_PAYLOAD_TOO_LARGE "manifest: field payload too large"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_FIELD_TAGS_NOT_STRICTLY_ASCENDING "manifest: field tags not strictly ascending"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_FIXED_SIZE_FIELD_WITH_WRONG_LENGTH                                             \
	"manifest: fixed-size field with wrong length"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_IDENTITY_FIELD_IS_NOT_A_SHA_256 "manifest: identity field is not a SHA-256"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_IDENTITY_FIELD_MISSING_FOR_VERIFICATION                                        \
	"manifest: identity field missing for verification"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_INSTANCE_NONCE_IS_NOT_16_BYTES "manifest: instance nonce is not 16 bytes"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_NOISE_PROBABILITY_OUT_OF_RANGE "manifest: noise probability out of range"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_NO_FIELDS_TO_SERIALIZE "manifest: no fields to serialize"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_NULL_STRING "manifest: NULL string"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_OUT_OF_MEMORY "manifest: out of memory"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_READ_ERROR_ON_ARTIFACT_FILE "manifest: read error on artifact file"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_READ_FAILED_OR_FILE_TOO_LARGE "manifest: read failed or file too large"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_SHORTER_THAN_THE_HEADER "manifest: shorter than the header"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_STRING_FIELD_WITH_EMBEDDED_NUL "manifest: string field with embedded NUL"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_TOO_MANY_FIELDS "manifest: too many fields"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_TRAILING_BYTES_AFTER_THE_LAST_FIELD                                            \
	"manifest: trailing bytes after the last field"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_TRUNCATED_FIELD_HEADER "manifest: truncated field header"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_TRUNCATED_FIELD_PAYLOAD "manifest: truncated field payload"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_UNKNOWN_FIELD_TAG "manifest: unknown field tag"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_UNSUPPORTED_FORMAT_VERSION "manifest: unsupported format version"
#define PCHIE_RUN_MANIFEST_ERR_MANIFEST_WRITE_FAILED "manifest: write failed"
#include "pchie_c/chain.h" /* pchie_bytebuf, pchie_hash_chain */
#include "pchie_c/sha256.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_MANIFEST_VERSION 1
#define PCHIE_MANIFEST_MAX_FIELDS 128
#define PCHIE_MANIFEST_MAX_STR 4096
#define PCHIE_MANIFEST_MAX_BYTES 65536

/* Field tags (docs/Run-Manifest-Schema-v1.md, Section 3). */
enum
{
	PCHIE_MF_PROFILE = 0x0001,
	PCHIE_MF_RUN_ID = 0x0002,
	PCHIE_MF_BRANCH_ID = 0x0003,
	PCHIE_MF_EPOCH = 0x0004,
	PCHIE_MF_PARENT_RUN_ID = 0x0005,
	PCHIE_MF_CHECKPOINT_ID = 0x0006,
	PCHIE_MF_LOGICAL_CLOCK_START = 0x0007,
	PCHIE_MF_PRODUCER_ID = 0x0008,
	PCHIE_MF_ADAPTER_BUILD_SHA256 = 0x0009,
	PCHIE_MF_CODE_TREE_SHA256 = 0x0010,
	PCHIE_MF_CODE_COMMIT = 0x0011,
	PCHIE_MF_CODE_DIRTY = 0x0012,
	PCHIE_MF_COMPILER_ID = 0x0013,
	PCHIE_MF_BUILD_FLAGS = 0x0014,
	PCHIE_MF_HARNESS_VERSION = 0x0015,
	PCHIE_MF_HARNESS_GENERATION = 0x0016,
	/* C1-R (Gizmo C1 review, C1-R01): complete source provenance. The executable digest and
	 * the build configuration identify what ran; SOURCE_CAPTURE_SHA256 commits to the PCSC/1
	 * source-capture archive (include/pchie_c/source_capture.h) that preserves the tracked
	 * diff and the contents of the relevant untracked source files. All three are captured
	 * BEFORE execution and are required when PROFILE is the certified research profile
	 * (KEEN-COMPAT-1); the close protocol re-verifies them at completion. */
	PCHIE_MF_EXECUTABLE_SHA256 = 0x0017,
	PCHIE_MF_BUILD_CONFIG = 0x0018,
	PCHIE_MF_SOURCE_CAPTURE_SHA256 = 0x0019,
	PCHIE_MF_SOURCE_CAPTURE_UNIX = 0x001A,
	PCHIE_MF_MODEL_ID = 0x0020,
	PCHIE_MF_MODEL_SHA256 = 0x0021,
	PCHIE_MF_MODEL_BYTES = 0x0022,
	PCHIE_MF_FIXTURE_ID = 0x0023,
	PCHIE_MF_FIXTURE_SHA256 = 0x0024,
	PCHIE_MF_OBSERVATION_SCHEMA = 0x0025,
	PCHIE_MF_QUANTIZATION = 0x0026,
	PCHIE_MF_LOADER_VERSION = 0x0027,
	PCHIE_MF_PLATFORM = 0x0030,
	PCHIE_MF_BYTE_ORDER = 0x0031,
	PCHIE_MF_NUMERIC_MODE = 0x0032,
	PCHIE_MF_BACKEND = 0x0033,
	PCHIE_MF_THREAD_COUNT = 0x0034,
	PCHIE_MF_HARDWARE_ID = 0x0035,
	PCHIE_MF_HARDWARE_GENERATION = 0x0036,
	PCHIE_MF_SEED_AGENT = 0x0040,
	PCHIE_MF_SEED_ENVIRONMENT = 0x0041,
	PCHIE_MF_RNG_SCHEDULE = 0x0042,
	PCHIE_MF_SAMPLING_ALGORITHM = 0x0043,
	PCHIE_MF_NOISE_TYPE = 0x0050,
	PCHIE_MF_NOISE_PROBABILITY_PPM = 0x0051,
	PCHIE_MF_NOISE_APPLICATION_LEVEL = 0x0052,
	PCHIE_MF_NOISE_SEED = 0x0053,
	PCHIE_MF_CONFIG_CANONICAL = 0x0060,
	PCHIE_MF_CONTROL_POLICY = 0x0061,
	PCHIE_MF_RESOURCE_LIMITS = 0x0062,
	PCHIE_MF_SUITE_ID = 0x0063,
	PCHIE_MF_ENV_ID = 0x0070,
	PCHIE_MF_ENV_BUILD = 0x0071,
	PCHIE_MF_ENV_DATA_SHA256 = 0x0072,
	PCHIE_MF_ENV_MAP = 0x0073,
	PCHIE_MF_ENV_DIFFICULTY = 0x0074,
	PCHIE_MF_LEARN_PARENT_SHA256 = 0x0080,
	PCHIE_MF_LEARN_CANDIDATE_SHA256 = 0x0081,
	PCHIE_MF_LEARN_OBJECTIVE = 0x0082,
	PCHIE_MF_LEARN_OPERATOR = 0x0083,
	PCHIE_MF_LEARN_RATE_TEXT = 0x0084,
	PCHIE_MF_LEARN_UPDATE_NORM_TEXT = 0x0085,
	PCHIE_MF_CHAIN_MODE = 0x0090,
	PCHIE_MF_SIGNER_ROLE = 0x0091,
	PCHIE_MF_TRUST_POLICY_ID = 0x0092,
	PCHIE_MF_JOURNAL_ID = 0x0093,
	PCHIE_MF_JOURNAL_GENESIS_HEAD = 0x0094,
	PCHIE_MF_INSTANCE_NONCE = 0x00F0,
	PCHIE_MF_START_UNIX_SECONDS = 0x00F1,
	PCHIE_MF_HOST_ID = 0x00F2
};

/* The harness version and generation vocabulary introduced by P1. The generation
 * stamp is the harness half of the KEEN-COMPAT-1 generation binding; the hardware
 * half is PCHIE_MF_HARDWARE_GENERATION, filled by the platform probe. */
#define PCHIE_HARNESS_VERSION_STR "bolt-pchie-c11/1"
#define PCHIE_HARNESS_GENERATION_STR "BOLT-C11-GEN1"

typedef enum
{
	PCHIE_MT_STR = 1,
	PCHIE_MT_U64 = 2,
	PCHIE_MT_U32 = 3,
	PCHIE_MT_U8 = 4,
	PCHIE_MT_SHA256 = 5,
	PCHIE_MT_BYTES = 6
} pchie_manifest_type;
typedef enum
{
	PCHIE_MV_DETERMINISTIC = 0,
	PCHIE_MV_INSTANCE = 1
} pchie_manifest_volatility;

typedef struct
{
	uint16_t tag;
	pchie_manifest_type type;
	pchie_manifest_volatility volatility;
	uint8_t *data; /* owned payload bytes, exactly len */
	size_t len;
} pchie_manifest_field;

typedef struct
{
	pchie_manifest_field *fields; /* kept in ascending tag order */
	size_t n, cap;
	bool oom;
} pchie_manifest;

void pchie_manifest_init(pchie_manifest *m);
void pchie_manifest_free(pchie_manifest *m);

/* Registry: false (and *err) for an unknown tag. */
bool pchie_manifest_field_info(uint16_t tag,
							   pchie_manifest_type *type,
							   pchie_manifest_volatility *vol,
							   const char **name);
const char *pchie_manifest_field_name(uint16_t tag);

/* Setters: false (and *err) on unknown tag, wrong type, duplicate tag, oversize
 * payload, embedded NUL in a string, or OOM. Fields are stored in ascending tag
 * order, so the builder is order-independent and the serialization is canonical. */
bool pchie_manifest_set_bytes(pchie_manifest *m, uint16_t tag, const void *data, size_t len, const char **err);
bool pchie_manifest_set_str(pchie_manifest *m, uint16_t tag, const char *s, const char **err);
bool pchie_manifest_set_u64(pchie_manifest *m, uint16_t tag, uint64_t v, const char **err);
bool pchie_manifest_set_u32(pchie_manifest *m, uint16_t tag, uint32_t v, const char **err);
bool pchie_manifest_set_u8(pchie_manifest *m, uint16_t tag, uint8_t v, const char **err);
bool pchie_manifest_set_sha256(pchie_manifest *m, uint16_t tag, const uint8_t digest[32], const char **err);

/* Field data returned by the getters below is length-delimited and is NOT
 * NUL-terminated (fix run 2026-12-22, review M1): always use the returned length,
 * never a string function, on get_str data. */
const pchie_manifest_field *pchie_manifest_get(const pchie_manifest *m, uint16_t tag);
bool pchie_manifest_get_u64(const pchie_manifest *m, uint16_t tag, uint64_t *out);
bool pchie_manifest_get_str(const pchie_manifest *m, uint16_t tag, const char **out, size_t *len);

/* Canonical serialization (framing magic "PCMF") and its inverse. Parse is strict:
 * see the parser law in the schema document. */
bool pchie_manifest_serialize(const pchie_manifest *m, pchie_bytebuf *out, const char **err);
bool pchie_manifest_parse(const uint8_t *bytes, size_t n, pchie_manifest *out, const char **err);

/* Full digest: SHA-256 over the serialized manifest. Configuration digest:
 * SHA-256 over the deterministic fields only, framed "PCMC" (schema Section 2). */
bool pchie_manifest_digest_full(const pchie_manifest *m, uint8_t out[32], const char **err);
bool pchie_manifest_digest_config(const pchie_manifest *m, uint8_t out[32], const char **err);

/* Completeness per schema Section 6. False (and *err naming the first missing or
 * invalid required field) when the manifest does not meet the P1 bar. */
bool pchie_manifest_check_complete(const pchie_manifest *m, const char **err);

/* File identity: streaming SHA-256 of a file, with its length. */
bool pchie_manifest_hash_file(const char *path, uint8_t out[32], uint64_t *size_out, const char **err);
/* True when the named sha256 field equals the recomputed hash of the file at path:
 * the tamper, swapped-fixture and wrong-artifact detection primitive. */
bool pchie_manifest_verify_file(const pchie_manifest *m, uint16_t tag, const char *path, const char **err);
/* True when the named sha256 field equals the expected digest (code identity check). */
bool pchie_manifest_field_equals(const pchie_manifest *m, uint16_t tag, const uint8_t expected[32]);

/* Whole-file write and read of the serialized manifest. Write is a plain write of
 * the canonical bytes; atomic generation-directory publication is P2. */
bool pchie_manifest_write_file(const pchie_manifest *m, const char *path, const char **err);
bool pchie_manifest_read_file(const char *path, pchie_manifest *out, const char **err);

/* Fill the code and build identity fields from the build-time generated header
 * (CODE_TREE_SHA256, CODE_COMMIT, CODE_DIRTY, COMPILER_ID, BUILD_FLAGS) and the
 * harness version and generation constants. */
bool pchie_manifest_fill_build_identity(pchie_manifest *m, const char **err);
/* Fill PLATFORM, BYTE_ORDER, NUMERIC_MODE, BACKEND, THREAD_COUNT, HARDWARE_ID and
 * HARDWARE_GENERATION from the host this process is running on. */
bool pchie_manifest_fill_platform(pchie_manifest *m, const char *backend, uint32_t threads, const char **err);
/* A fresh 16-byte instance nonce (OS randomness where available; the field is
 * instance class, so its source is not part of any deterministic claim). */
void pchie_manifest_nonce(uint8_t out[16]);

/* Journal binding, direction 2 (schema Section 7): append one CUSTOM record
 * carrying the manifest full digest to the run's chain. Call at run start, before
 * the run's first event record. Direction 1 is the caller's: read the chain head
 * at genesis into PCHIE_MF_JOURNAL_GENESIS_HEAD before binding. */
bool pchie_manifest_bind_to_chain(const pchie_manifest *m, struct pchie_hash_chain *chain, const char **err);

#endif
