/* Bolt PCHIE (C port) - TESLA-manner stream authentication and simulated attestation. Ports OsRandom, TeslaKeyChain,
 * TeslaStream (packets, lines, sender, writer), AttestationVerdict and StreamAuth (flags, session, wrapping chain).
 * Side-only: nothing here changes a seal, a sim hash or an official chain head. No locks. Errors that the C++
 * threw come back as false with a message. */
#ifndef PCHIE_C_STREAM_AUTH_H
#define PCHIE_C_STREAM_AUTH_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_STREAM_AUTH_ERR_BAD_TESLA_DISCLOSE_FIELD "bad TESLA disclose field"
#define PCHIE_STREAM_AUTH_ERR_BAD_TESLA_STEP_FIELD "bad TESLA step field"
#define PCHIE_STREAM_AUTH_ERR_NONE ""
#define PCHIE_STREAM_AUTH_ERR_NON_CANONICAL_TESLA_DISCLOSE_LINE "non-canonical TESLA disclose line"
#define PCHIE_STREAM_AUTH_ERR_NON_CANONICAL_TESLA_STEP_LINE "non-canonical TESLA step line"
#define PCHIE_STREAM_AUTH_ERR_NOT_A_TESLA_DISCLOSE_LINE "not a TESLA disclose line"
#define PCHIE_STREAM_AUTH_ERR_NOT_A_TESLA_STEP_LINE "not a TESLA step line"
#define PCHIE_STREAM_AUTH_ERR_OUT_OF_MEMORY "out of memory"
#define PCHIE_STREAM_AUTH_ERR_TESLA_DISCLOSE_KEY_MUST_BE_32_BYTES "TESLA disclose: key must be 32 bytes"
#define PCHIE_STREAM_AUTH_ERR_TESLA_HEX_BAD_DIGIT "TESLA hex: bad digit"
#define PCHIE_STREAM_AUTH_ERR_TESLA_HEX_ODD_LENGTH "TESLA hex: odd length"
#define PCHIE_STREAM_AUTH_ERR_TESLA_HEX_TOO_LONG "TESLA hex: too long"
#define PCHIE_STREAM_AUTH_ERR_TESLA_KEY_CHAIN_NEED_AT_LEAST_ONE_INTERVAL "TESLA key chain: need at least one interval"
#define PCHIE_STREAM_AUTH_ERR_TESLA_KEY_CHAIN_OUT_OF_MEMORY "TESLA key chain: out of memory"
#define PCHIE_STREAM_AUTH_ERR_TESLA_KEY_CHAIN_SEED_MUST_BE_AT_LEAST_32_BYTES                                           \
	"TESLA key chain: seed must be at least 32 bytes"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SCHEDULE_D_IS_TOO_LARGE "TESLA schedule: d is too large"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SCHEDULE_D_MUST_BE_AT_LEAST_2 "TESLA schedule: d must be at least 2"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SCHEDULE_I_IS_TOO_LARGE "TESLA schedule: I is too large"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SCHEDULE_I_MUST_BE_AT_LEAST_1 "TESLA schedule: I must be at least 1"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SENDER_DISCLOSURE_INDEX_OUT_OF_RANGE "TESLA sender: disclosure index out of range"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SENDER_FINISH_ALREADY_CALLED "TESLA sender: finish already called"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SENDER_NO_STEPS_TO_FINISH "TESLA sender: no steps to finish"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SENDER_STEPS_MUST_BE_EMITTED_IN_CANONICAL_ORDER                                    \
	"TESLA sender: steps must be emitted in canonical order"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SENDER_STEP_NEEDS_MORE_INTERVALS_THAN_THE_CHAIN_WAS_BUILT                          \
	"TESLA sender: step needs more intervals than the chain was built with"
#define PCHIE_STREAM_AUTH_ERR_TESLA_SENDER_STREAM_ALREADY_FINISHED "TESLA sender: stream already finished"
#define PCHIE_STREAM_AUTH_ERR_UNKNOWN_TESLA_DISCLOSE_FIELD "unknown TESLA disclose field"
#define PCHIE_STREAM_AUTH_ERR_UNKNOWN_TESLA_STEP_FIELD "unknown TESLA step field"
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* OsRandom: getrandom/urandom (POSIX), BCryptGenRandom (Windows). False when no OS generator answers. */
bool pchie_os_random_bytes(uint8_t *out, size_t n);

/* ---- TESLA key chain ---- */
#define PCHIE_TESLA_MAX_I (1u << 16)
#define PCHIE_TESLA_MAX_D (1u << 10)
typedef struct
{
	uint32_t I, d;
} pchie_tesla_schedule; /* default {8, 2} */
static inline pchie_tesla_schedule pchie_tesla_schedule_default(void)
{
	pchie_tesla_schedule s = {8, 2};
	return s;
}
bool pchie_tesla_schedule_check(pchie_tesla_schedule s, const char **err);
void pchie_tesla_chain_step(const uint8_t key[32], uint8_t out[32]);
void pchie_tesla_mac_key(const uint8_t interval_key[32], uint8_t out[32]);
void pchie_tesla_commitment_id(const uint8_t commitment[32], uint8_t out[32]);
typedef struct
{
	pchie_tesla_schedule sch;
	uint8_t (*keys)[32];
	uint32_t n;
	uint8_t commitment[32];
} pchie_tesla_keychain;
/* seed: at least 32 bytes (the first 32 are K_{n-1}). */
bool pchie_tesla_keychain_init(pchie_tesla_keychain *c,
							   const uint8_t *seed,
							   size_t seed_len,
							   uint32_t n,
							   pchie_tesla_schedule sch,
							   const char **err);
void pchie_tesla_keychain_free(pchie_tesla_keychain *c); /* wipes */
bool pchie_tesla_key_belongs(const uint8_t *disclosed, size_t dlen, uint32_t i, const uint8_t *commitment, size_t clen);
bool pchie_tesla_derive_earlier(const uint8_t later[32], uint32_t later_i, uint32_t earlier_i, uint8_t out[32]);

/* ---- packets and lines ---- */
void pchie_tesla_put_u32(pchie_bytebuf *b, uint32_t v); /* big-endian */
void pchie_tesla_put_u64(pchie_bytebuf *b, uint64_t v);
typedef struct
{
	uint64_t step_index;
	uint32_t interval_index;
	uint8_t seal[32];
	size_t seal_len;
	uint8_t payload_hash[32];
	size_t payload_len;
	uint8_t mac[32];
	size_t mac_len;
} pchie_tesla_step;
typedef struct
{
	uint32_t interval_index;
	uint8_t key[32];
} pchie_tesla_disclosure;
void pchie_tesla_step_mac(const uint8_t mac_key[32], const pchie_tesla_step *p, uint8_t out[32]);
bool pchie_tesla_step_line(const pchie_tesla_step *p, pchie_buf *out); /* appends, no newline */
bool pchie_tesla_disclose_line(const pchie_tesla_disclosure *d, pchie_buf *out);
bool pchie_tesla_stream_header(const uint8_t commitment[32], pchie_tesla_schedule sch, pchie_buf *out);

/* ---- sender ---- */
typedef struct
{
	pchie_tesla_keychain chain;
	pchie_tesla_schedule sch;
	uint64_t next_step;
	uint32_t last_interval, closed_through;
	bool finished;
	pchie_tesla_disclosure *pending;
	size_t n_pending, cap_pending;
	uint8_t *disclosed;
	size_t n_disclosed;
} pchie_tesla_sender;
bool pchie_tesla_sender_init(pchie_tesla_sender *s,
							 const uint8_t *seed,
							 size_t seed_len,
							 uint32_t max_intervals,
							 pchie_tesla_schedule sch,
							 const char **err);
void pchie_tesla_sender_free(pchie_tesla_sender *s);
bool pchie_tesla_sender_emit(pchie_tesla_sender *s,
							 uint64_t step_index,
							 const uint8_t *seal,
							 size_t seal_len,
							 const uint8_t *payload,
							 size_t payload_len,
							 pchie_tesla_step *out,
							 const char **err);
/* finish queues the trailing disclosures; take them with pending/n_pending, then clear n_pending. */
bool pchie_tesla_sender_finish(pchie_tesla_sender *s, const char **err);

/* ---- attestation (simulated quote, known-good registry) ---- */
typedef enum
{
	PCHIE_ATTESTED = 0,
	PCHIE_UNATTESTED = 1,
	PCHIE_REJECTED = 2
} pchie_attest_status;
const char *pchie_attest_status_name(pchie_attest_status s);
typedef struct
{
	uint8_t binary_sha256[32];
	const char *harness_version;
	uint8_t weights_sha256[32], config_sha256[32], tesla_commitment[32];
} pchie_measurement_set;
void pchie_measurement_set_hash(const pchie_measurement_set *m, uint8_t out[32]);
typedef struct
{
	uint8_t binary_sha256[32], weights_sha256[32], config_sha256[32];
	const char *harness_version;
	uint8_t tesla_commitment[32];
} pchie_known_good_entry;
typedef struct
{
	const pchie_known_good_entry *entries;
	size_t n;
} pchie_known_good_registry;
bool pchie_known_good_contains(const pchie_known_good_registry *r, const pchie_measurement_set *m);
typedef struct
{
	bool present;
	const char *platform_id;
	const uint8_t *nonce;
	size_t nonce_len;
	uint8_t measurement_set_hash[32];
	size_t msh_len;
	uint8_t signature[32];
	size_t sig_len;
} pchie_simulated_quote;
void pchie_simulated_quote_sign(pchie_simulated_quote *q, const uint8_t *ak, size_t ak_len);
void pchie_make_simulated_quote(pchie_simulated_quote *q,
								const pchie_measurement_set *m,
								const uint8_t *nonce,
								size_t nonce_len,
								const char *platform_id,
								const uint8_t *ak,
								size_t ak_len);
void pchie_simulated_quote_hash(const pchie_simulated_quote *q, uint8_t out[32]);
typedef struct
{
	pchie_attest_status status;
	const char *reason;
} pchie_attest_appraisal;
pchie_attest_appraisal pchie_appraise_attestation(const pchie_simulated_quote *q,
												  const uint8_t *expected_nonce,
												  size_t nonce_len,
												  const pchie_measurement_set *m,
												  const pchie_known_good_registry *reg,
												  const uint8_t *ak,
												  size_t ak_len);

/* ---- StreamAuth flags / session ---- */
typedef struct
{
	bool tesla, attest, tesla_dev_insecure_seed;
} pchie_stream_auth_flags;
pchie_stream_auth_flags pchie_stream_auth_default(void); /* tesla on, attest on, OS seed */
pchie_stream_auth_flags pchie_stream_auth_dev_insecure(void);
pchie_stream_auth_flags pchie_stream_auth_off(void);
typedef struct
{
	pchie_stream_auth_flags flags;
	bool ok;
	char err[64];
} pchie_stream_auth_parse;
pchie_stream_auth_parse pchie_parse_stream_auth_flags(int argc, char **argv);
void pchie_tesla_derived_seed(uint64_t maze_seed, uint8_t out[32]);
typedef enum
{
	PCHIE_SEED_NONE = 0,
	PCHIE_SEED_OS_RANDOM,
	PCHIE_SEED_INSTALLED,
	PCHIE_SEED_DEV_INSECURE
} pchie_seed_kind;
const char *pchie_seed_kind_name(pchie_seed_kind k);
bool pchie_tesla_seed_acceptable(const uint8_t *seed, size_t n, uint64_t maze_seed, const char **why);

typedef bool (*pchie_random_source)(uint8_t *out, size_t n);
typedef struct
{
	pchie_stream_auth_flags flags;
	uint8_t *secret_seed;
	size_t secret_len;
	bool seed_installed;
	pchie_random_source random_source;
	pchie_seed_kind seed_kind;
	pchie_tesla_sender *sender;
	pchie_buf packets;
	char tesla_err[160];
	bool tesla_ok, tesla_stopped, tesla_finished, attest_computed;
	pchie_attest_appraisal appraisal;
} pchie_stream_auth;
void pchie_stream_auth_init(pchie_stream_auth *s, pchie_stream_auth_flags f);
void pchie_stream_auth_free(pchie_stream_auth *s);
bool pchie_stream_auth_set_secret_seed(pchie_stream_auth *s, const uint8_t *seed, size_t n);
void pchie_stream_auth_start_tesla(pchie_stream_auth *s, uint64_t maze_seed, uint32_t max_intervals); /* 4096 */
void pchie_stream_auth_on_append(pchie_stream_auth *s,
								 const uint8_t *seal,
								 size_t seal_len,
								 const pchie_chain_record *r);
void pchie_stream_auth_on_action_seals(pchie_stream_auth *s, const int32_t *actions, size_t n);
void pchie_stream_auth_on_restore(pchie_stream_auth *s);
void pchie_stream_auth_finish_tesla(pchie_stream_auth *s);
void pchie_stream_auth_record_unattested_absent(pchie_stream_auth *s);
void pchie_stream_auth_set_appraisal(pchie_stream_auth *s, pchie_attest_appraisal a);
bool pchie_stream_auth_commitment(const pchie_stream_auth *s, uint8_t out[32]); /* false: no sender */
uint64_t pchie_stream_auth_steps(const pchie_stream_auth *s);
static inline bool pchie_stream_auth_tesla_ok(const pchie_stream_auth *s) { return s->tesla_ok && !s->tesla_err[0]; }

/* StreamAuthResultFields, filled by publish. */
typedef struct
{
	bool tesla_enabled, attest_enabled;
	uint8_t tesla_commitment[32];
	bool has_commitment;
	uint8_t tesla_commitment_id[32];
	uint64_t tesla_steps;
	char tesla_err[160];
	pchie_seed_kind tesla_seed_kind;
	bool attest_computed;
	pchie_attest_status attest_status;
	const char *attest_reason;
} pchie_stream_auth_result;
void pchie_stream_auth_result_init(pchie_stream_auth_result *r);
void pchie_stream_auth_publish(pchie_stream_auth *s, pchie_stream_auth_result *out);

/* TeslaWrappingChain: binds the session to an official chain as its append observer (the previous observer is kept
 * and still called). unbind restores it. Restores are reported through pchie_chain_restore_head. */
typedef struct
{
	pchie_hash_chain *inner;
	pchie_stream_auth *session;
	void (*prev_observer)(void *, const pchie_hash_chain *, const pchie_chain_record *);
	void *prev_ctx;
} pchie_tesla_wrap;
void pchie_tesla_wrap_bind(pchie_tesla_wrap *w, pchie_hash_chain *inner, pchie_stream_auth *session);
void pchie_tesla_wrap_unbind(pchie_tesla_wrap *w);

/* ---- hex, parse, stream writer (TeslaStream text format) ---- */
bool pchie_tesla_unhex(const char *s, uint8_t *out, size_t cap, size_t *n, const char **err);
bool pchie_tesla_parse_step_line(const char *line, pchie_tesla_step *out, const char **err);
bool pchie_tesla_parse_disclose_line(const char *line, pchie_tesla_disclosure *out, const char **err);

typedef struct
{
	pchie_buf text;
} pchie_tesla_writer;
bool pchie_tesla_writer_init(pchie_tesla_writer *w, const uint8_t commitment[32], pchie_tesla_schedule sch);
void pchie_tesla_writer_free(pchie_tesla_writer *w);
bool pchie_tesla_writer_add_step(pchie_tesla_writer *w, const pchie_tesla_step *p);
bool pchie_tesla_writer_add_disclosure(pchie_tesla_writer *w, const pchie_tesla_disclosure *d);
bool pchie_tesla_writer_end_steps(pchie_tesla_writer *w);
#endif
