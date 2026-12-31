/* Bolt PCHIE (C port) - hash chains and crypto helpers (port of the header-only ChainRecord / IHashChain /
 * Fnv1a64HashChain / Sha256HashChain / HmacSha256 / RatchetHashChain / ChainEpoch / ChainGeneration /
 * ChainVerifier), the C++ originals by Cortana; architecture: Jaydee Wetwork. Byte-level parity with
 * the originals is established by the chain tests, not claimed here. */
#include "pchie_c/chain.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define FNV_OFFSET UINT64_C(14695981039346656037)
#define FNV_PRIME UINT64_C(1099511628211)

/* ---- buffer ---- */
void pchie_bytes_init(pchie_bytebuf *b) { memset(b, 0, sizeof *b); }
void pchie_bytes_free(pchie_bytebuf *b)
{
	if(b->p) pchie_wipe(b->p, b->cap);
	free(b->p);
	pchie_bytes_init(b);
}
void pchie_bytes_put(pchie_bytebuf *b, const void *data, size_t n)
{
	if(b->oom || n == 0) return;
	if(n > SIZE_MAX - b->n)
	{
		b->oom = true;
		return;
	}
	if(b->n + n > b->cap)
	{
		size_t cap = b->cap ? b->cap : PCHIE_CHAIN_MIN_CAP;
		while(cap < b->n + n)
		{
			if(cap > SIZE_MAX / 2)
			{
				cap = b->n + n;
				break;
			}
			cap *= 2;
		}
		uint8_t *q = (uint8_t *)malloc(cap);
		if(!q)
		{
			b->oom = true;
			return;
		}
		if(b->n) memcpy(q, b->p, b->n);
		if(b->p) pchie_wipe(b->p, b->cap);
		free(b->p);
		b->p = q;
		b->cap = cap;
	}
	memcpy(b->p + b->n, data, n);
	b->n += n;
}
void pchie_bytes_put_str(pchie_bytebuf *b, const char *s)
{
	if(!b || !s) return;
	pchie_bytes_put(b, s, strlen(s));
}
void pchie_bytes_put_u8(pchie_bytebuf *b, uint8_t v) { pchie_bytes_put(b, &v, 1); }
void pchie_bytes_put_u32be(pchie_bytebuf *b, uint32_t v)
{
	uint8_t t[4];
	for(int i = 3; i >= 0; --i)
		t[3 - i] = (uint8_t)(v >> (8 * i));
	pchie_bytes_put(b, t, 4);
}
void pchie_bytes_put_u64be(pchie_bytebuf *b, uint64_t v)
{
	uint8_t t[8];
	for(int i = 7; i >= 0; --i)
		t[7 - i] = (uint8_t)(v >> (8 * i));
	pchie_bytes_put(b, t, 8);
}
void pchie_bytes_put_lp(pchie_bytebuf *b, const char *s)
{
	if(!b || !s) return;
	const size_t n = strlen(s);
	if(n > UINT32_MAX)
	{ /* the u32 length prefix cannot hold it; never write a wrapped length */
		b->oom = true;
		return;
	}
	pchie_bytes_put_u32be(b, (uint32_t)n);
	pchie_bytes_put_str(b, s);
}

/* ---- crypto ---- */
void pchie_wipe(void *p, size_t n)
{
	volatile uint8_t *v = (volatile uint8_t *)p;
	for(size_t i = 0; i < n; ++i)
		v[i] = 0;
}

/* Streaming HMAC-SHA256: no allocation, so every seal, tag and commitment below hashes exactly the message the
 * C++ concatenated, and cannot fail part way. */
typedef struct
{
	pchie_sha256_ctx in;
	uint8_t okey[64];
} hmac_ctx;
static void hmac_init(hmac_ctx *h, const uint8_t *key, size_t key_len)
{
	uint8_t k[64], pad[64];
	memset(k, 0, sizeof k);
	if(key_len > 64)
		pchie_sha256(key, key_len, k);
	else if(key_len)
		memcpy(k, key, key_len);
	for(int i = 0; i < 64; ++i)
	{
		pad[i] = (uint8_t)(k[i] ^ 0x36);
		h->okey[i] = (uint8_t)(k[i] ^ 0x5c);
	}
	pchie_sha256_init(&h->in);
	pchie_sha256_update(&h->in, pad, 64);
	/* The pads are key material; none of them outlive the context. */
	pchie_wipe(k, sizeof k);
	pchie_wipe(pad, sizeof pad);
}
static void hmac_update(hmac_ctx *h, const void *p, size_t n)
{
	if(n) pchie_sha256_update(&h->in, p, n);
}
static void hmac_final(hmac_ctx *h, uint8_t out[32])
{
	uint8_t ih[32];
	pchie_sha256_final(&h->in, ih);
	pchie_sha256_ctx o;
	pchie_sha256_init(&o);
	pchie_sha256_update(&o, h->okey, 64);
	pchie_sha256_update(&o, ih, 32);
	pchie_sha256_final(&o, out);
	pchie_wipe(ih, sizeof ih);
	pchie_wipe(&o, sizeof o);
	pchie_wipe(h, sizeof *h);
}
static void put_u32be_raw(uint8_t t[4], uint32_t v)
{
	for(int i = 3; i >= 0; --i)
		t[3 - i] = (uint8_t)(v >> (8 * i));
}
static void put_u64be_raw(uint8_t t[8], uint64_t v)
{
	for(int i = 7; i >= 0; --i)
		t[7 - i] = (uint8_t)(v >> (8 * i));
}

void pchie_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32])
{
	hmac_ctx h;
	hmac_init(&h, key, key_len);
	hmac_update(&h, msg, msg_len);
	hmac_final(&h, out);
}

void pchie_hkdf_extract_sha256(
	const uint8_t *salt, size_t salt_len, const uint8_t *ikm, size_t ikm_len, uint8_t prk[32])
{
	static const uint8_t zeros[32] = {0};
	if(salt_len == 0)
		pchie_hmac_sha256(zeros, 32, ikm, ikm_len, prk);
	else
		pchie_hmac_sha256(salt, salt_len, ikm, ikm_len, prk);
}

bool pchie_hkdf_expand_sha256(const uint8_t *prk,
							  size_t prk_len,
							  const uint8_t *info,
							  size_t info_len,
							  uint8_t *okm,
							  size_t len,
							  const char **err)
{
	if(len > PCHIE_HKDF_SHA256_MAX_LEN)
	{
		if(err) *err = PCHIE_CHAIN_ERR_HKDF_EXPAND_SHA256_MORE_THAN_255_32_BYTES_REQUESTED;
		return false;
	}
	uint8_t t[32];
	size_t tlen = 0, done = 0;
	for(unsigned i = 1; done < len; ++i)
	{
		const uint8_t ctr = (uint8_t)i;
		hmac_ctx h;
		hmac_init(&h, prk, prk_len);
		hmac_update(&h, t, tlen);
		hmac_update(&h, info, info_len);
		hmac_update(&h, &ctr, 1);
		hmac_final(&h, t);
		tlen = 32;
		const size_t take = len - done < 32 ? len - done : 32;
		memcpy(okm + done, t, take);
		done += take;
	}
	pchie_wipe(t, sizeof t);
	return true;
}

bool pchie_ct_equal(const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
	if(an != bn) return false;
	volatile uint8_t acc = 0;
	for(size_t i = 0; i < an; ++i)
		acc = (uint8_t)(acc | (a[i] ^ b[i]));
	return acc == 0;
}

/* ---- records ---- */
void pchie_record_header(const pchie_chain_record *r, uint8_t hdr[8])
{
	const uint32_t k = r->kind, n = (uint32_t)r->payload_len;
	hdr[0] = (uint8_t)k;
	hdr[1] = (uint8_t)(k >> 8);
	hdr[2] = (uint8_t)(k >> 16);
	hdr[3] = (uint8_t)(k >> 24);
	hdr[4] = (uint8_t)n;
	hdr[5] = (uint8_t)(n >> 8);
	hdr[6] = (uint8_t)(n >> 16);
	hdr[7] = (uint8_t)(n >> 24);
}

/* ---- ratchet genesis ---- */
bool pchie_is_ratchet_generation(const char *g)
{
	if(!g) return false;
	return strcmp(g, PCHIE_RATCHET_GENERATION_ID) == 0 || strcmp(g, PCHIE_RATCHET_SALTED_GENERATION_ID) == 0;
}
void pchie_ratchet_genesis_init(pchie_ratchet_genesis *g)
{
	memset(g, 0, sizeof *g);
	g->run_id = "";
	g->harness_version = "";
	g->generation = PCHIE_RATCHET_GENERATION_ID;
}
bool pchie_ratchet_genesis_with_secret_salt(pchie_ratchet_genesis *g, const uint8_t *salt, size_t n)
{
	if(n > sizeof g->secret_salt) return false;
	if(n) memcpy(g->secret_salt, salt, n);
	g->salt_len = n;
	g->generation = PCHIE_RATCHET_SALTED_GENERATION_ID;
	return true;
}
bool pchie_ratchet_salt_commitment(const pchie_ratchet_genesis *g, uint8_t out[32])
{
	static const char L[] = "pchie.ratchet.v2.salt-commitment";
	if(g->salt_len > sizeof g->secret_salt) return false;
	pchie_sha256_ctx s;
	pchie_sha256_init(&s);
	pchie_sha256_update(&s, L, sizeof L - 1);
	if(g->salt_len) pchie_sha256_update(&s, g->secret_salt, g->salt_len);
	pchie_sha256_final(&s, out);
	pchie_wipe(&s, sizeof s);
	return true;
}
bool pchie_ratchet_genesis_bytes(const pchie_ratchet_genesis *g, pchie_bytebuf *out, const char **err)
{
	if(!g->generation || !g->run_id)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_MISSING_GENERATION_OR_RUN_ID;
		return false;
	}
	const bool salted = g->salt_len != 0;
	if(g->weights_len != 32)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_WEIGHTS_SHA256_MUST_BE_32_BYTES;
		return false;
	}
	if(!g->run_id || !*g->run_id)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_RUN_ID_IS_EMPTY;
		return false;
	}
	if(salted != (strcmp(g->generation, PCHIE_RATCHET_SALTED_GENERATION_ID) == 0))
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_THE_SALTED_GENERATION_AND_A_SECRET_SALT_GO;
		return false;
	}
	if(g->salt_len > sizeof g->secret_salt)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_C_API_SALT_LIMIT_IS_64_BYTES;
		return false;
	}
	if(salted && g->salt_len < 16)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_SECRET_SALT_MUST_BE_AT_LEAST_16_BYTES;
		return false;
	}
	pchie_bytes_put_str(out, "pchie.ratchet.v2.genesis");
	pchie_bytes_put_lp(out, g->generation);
	pchie_bytes_put(out, g->weights_sha256, 32);
	pchie_bytes_put_lp(out, g->run_id);
	pchie_bytes_put_lp(out, g->harness_version ? g->harness_version : "");
	return !out->oom;
}

static void hmac_tagged(const uint8_t key[32], uint8_t tag, const char *label, uint8_t out[32])
{
	hmac_ctx h;
	hmac_init(&h, key, 32);
	hmac_update(&h, &tag, 1);
	hmac_update(&h, label, strlen(label));
	hmac_final(&h, out);
}

bool pchie_ratchet_genesis_state(const pchie_ratchet_genesis *g, uint8_t ck0[32], const char **err)
{
	pchie_bytebuf gb = {0};
	if(!pchie_ratchet_genesis_bytes(g, &gb, err))
	{
		if(err && gb.oom) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_OUT_OF_MEMORY;
		pchie_bytes_free(&gb);
		return false;
	}
	if(g->salt_len)
	{ /* HKDF-Extract(salt, "pchie.ratchet.v2.secret-genesis" || genesis bytes), streamed */
		static const char L[] = "pchie.ratchet.v2.secret-genesis";
		hmac_ctx h;
		hmac_init(&h, g->secret_salt, g->salt_len);
		hmac_update(&h, L, sizeof L - 1);
		hmac_update(&h, gb.p, gb.n);
		hmac_final(&h, ck0);
	}
	else
	{
		static const uint8_t salt[16] = {'p', 'c', 'h', 'i', 'e', '.', 'r', 'a',
										 't', 'c', 'h', 'e', 't', '.', 'v', '2'};
		pchie_hkdf_extract_sha256(salt, 16, gb.p, gb.n, ck0);
	}
	pchie_bytes_free(&gb);
	return true;
}
void pchie_ratchet_genesis_head(const uint8_t ck0[32], uint8_t head[32]) { hmac_tagged(ck0, 0x00, "genesis", head); }
void pchie_ratchet_step_key(const uint8_t ck[32], uint8_t mk[32]) { hmac_tagged(ck, 0x01, "seal", mk); }
void pchie_ratchet_seal(
	const uint8_t mk[32], const uint8_t head_prev[32], uint64_t n, const pchie_chain_record *r, uint8_t out[32])
{
	static const char L[] = "pchie.ratchet.v2.step";
	uint8_t nb[8], hdr[8];
	put_u64be_raw(nb, n);
	pchie_record_header(r, hdr);
	hmac_ctx h;
	hmac_init(&h, mk, 32);
	hmac_update(&h, L, sizeof L - 1);
	hmac_update(&h, head_prev, 32);
	hmac_update(&h, nb, 8);
	hmac_update(&h, hdr, 8);
	hmac_update(&h, r->payload, r->payload_len);
	hmac_final(&h, out);
}
void pchie_ratchet_advance(const uint8_t ck[32], const uint8_t seal_n[32], uint8_t out[32])
{
	uint8_t m[33];
	m[0] = 0x02;
	memcpy(m + 1, seal_n, 32);
	pchie_hmac_sha256(ck, 32, m, 33, out);
}
static void sha_lp(pchie_sha256_ctx *s, const char *str)
{
	uint8_t t[4];
	const size_t n = strlen(str);
	put_u32be_raw(t, (uint32_t)n);
	pchie_sha256_update(s, t, 4);
	if(n) pchie_sha256_update(s, str, n);
}
bool pchie_ratchet_epoch_commitment(uint32_t epoch,
									const uint8_t parent_head[32],
									uint64_t parent_length,
									const char *event,
									const char *epoch_run_id,
									const uint8_t *detail,
									size_t detail_len,
									uint8_t out[32],
									const char **err)
{
	if(detail_len != 32)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_RE_ROOT_DETAIL_SHA256_MUST_BE_32_BYTES;
		return false;
	}
	if(!event || !epoch_run_id)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_RE_ROOT_MISSING_EVENT_OR_RUN_ID;
		return false;
	}
	static const char L[] = "pchie.ratchet.v2.epoch";
	uint8_t eb[4], lb8[8];
	put_u32be_raw(eb, epoch);
	put_u64be_raw(lb8, parent_length);
	pchie_sha256_ctx s;
	pchie_sha256_init(&s);
	pchie_sha256_update(&s, L, sizeof L - 1);
	pchie_sha256_update(&s, eb, 4);
	pchie_sha256_update(&s, parent_head, 32);
	pchie_sha256_update(&s, lb8, 8);
	sha_lp(&s, event);
	sha_lp(&s, epoch_run_id);
	pchie_sha256_update(&s, detail, 32);
	pchie_sha256_final(&s, out);
	return true;
}
void pchie_ratchet_reroot_state(const uint8_t parent_head[32], const uint8_t c[32], uint8_t ck[32])
{
	pchie_hkdf_extract_sha256(parent_head, 32, c, 32, ck);
}
void pchie_ratchet_reroot_head(const uint8_t ck[32], const uint8_t c[32], uint8_t head[32])
{
	uint8_t m[33];
	m[0] = 0x03;
	memcpy(m + 1, c, 32);
	pchie_hmac_sha256(ck, 32, m, 33, head);
}

/* ---- chains ---- */
static void copy_str(char *dst, size_t cap, const char *s)
{
	const size_t n = strlen(s ? s : "");
	const size_t k = n < cap - 1 ? n : cap - 1;
	memcpy(dst, s ? s : "", k);
	dst[k] = 0;
}

void pchie_chain_init_fnv(pchie_hash_chain *c)
{
	memset(c, 0, sizeof *c);
	c->type = PCHIE_CHAIN_FNV;
	c->fnv = FNV_OFFSET;
}
void pchie_chain_init_sha256(pchie_hash_chain *c)
{
	memset(c, 0, sizeof *c);
	c->type = PCHIE_CHAIN_SHA256;
}
bool pchie_chain_init_ratchet(pchie_hash_chain *c, const pchie_ratchet_genesis *g, const char **err)
{
	if(!g || !g->run_id || !g->generation || strlen(g->run_id) >= sizeof c->run_id ||
	   strlen(g->generation) >= sizeof c->generation ||
	   (g->harness_version && strlen(g->harness_version) >= sizeof c->harness_version))
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_MISSING_INPUT_OR_C_API_STRING_LIMIT_EXCEEDED;
		return false;
	}
	memset(c, 0, sizeof *c);
	c->type = PCHIE_CHAIN_RATCHET;
	c->genesis = *g;
	copy_str(c->run_id, sizeof c->run_id, g->run_id);
	copy_str(c->harness_version, sizeof c->harness_version, g->harness_version);
	copy_str(c->generation, sizeof c->generation, g->generation);
	c->genesis.run_id = c->run_id;
	c->genesis.harness_version = c->harness_version;
	c->genesis.generation = c->generation;
	return pchie_chain_reset(c, err);
}
void pchie_chain_destroy(pchie_hash_chain *c)
{
	pchie_wipe(c->ck, sizeof c->ck);
	pchie_wipe(c->genesis.secret_salt, sizeof c->genesis.secret_salt);
}
size_t pchie_chain_head_bytes(const pchie_hash_chain *c) { return c->type == PCHIE_CHAIN_FNV ? 8 : 32; }

bool pchie_chain_reset(pchie_hash_chain *c, const char **err)
{
	c->length = 0;
	c->restored = false;
	if(c->type == PCHIE_CHAIN_FNV)
	{
		c->fnv = FNV_OFFSET;
		return true;
	}
	if(c->type == PCHIE_CHAIN_SHA256)
	{
		memset(c->head, 0, 32);
		return true;
	}
	pchie_wipe(c->ck, 32);
	if(!pchie_ratchet_genesis_state(&c->genesis, c->ck, err))
	{
		memset(c->head, 0, 32);
		c->detached = true;
		return false;
	}
	pchie_ratchet_genesis_head(c->ck, c->head);
	c->epoch = 0;
	pchie_bytebuf gb = {0};
	if(!pchie_ratchet_genesis_bytes(&c->genesis, &gb, err))
	{ /* cannot fail after genesis_state succeeded unless OOM */
		pchie_bytes_free(&gb);
		pchie_wipe(c->ck, 32);
		memset(c->head, 0, 32);
		c->detached = true; /* refuse appends until a successful reset */
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_GENESIS_OUT_OF_MEMORY;
		return false;
	}
	pchie_sha256(gb.p, gb.n, c->epoch_commitment);
	pchie_bytes_free(&gb);
	copy_str(c->epoch_run_id, sizeof c->epoch_run_id, c->genesis.run_id);
	c->detached = false;
	return true;
}

static bool chain_append_inner(pchie_hash_chain *c, const pchie_chain_record *r, const char **err);
bool pchie_chain_append(pchie_hash_chain *c, const pchie_chain_record *r, const char **err)
{
	if(!chain_append_inner(c, r, err)) return false;
	if(c->observer) c->observer(c->observer_ctx, c, r);
	return true;
}
static bool chain_append_inner(pchie_hash_chain *c, const pchie_chain_record *r, const char **err)
{
	/* The canonical record header holds a 32-bit payload length. A longer payload would be
	 * hashed with a wrapped length, so it is refused rather than sealed ambiguously. */
	if(r->payload_len > UINT32_MAX)
	{
		if(err) *err = PCHIE_CHAIN_ERR_CHAIN_RECORD_PAYLOAD_IS_4_GIB_OR_MORE_THE_RECORD_HEADER_HOLDS_A;
		return false;
	}
	if(c->type == PCHIE_CHAIN_FNV)
	{
		uint8_t hdr[8];
		pchie_record_header(r, hdr);
		uint64_t h = c->fnv;
		for(int i = 0; i < 8; ++i)
		{
			h ^= (uint64_t)hdr[i];
			h *= FNV_PRIME;
		}
		for(size_t i = 0; i < r->payload_len; ++i)
		{
			h ^= (uint64_t)r->payload[i];
			h *= FNV_PRIME;
		}
		c->fnv = h;
		++c->length;
		return true;
	}
	if(c->type == PCHIE_CHAIN_SHA256)
	{
		uint8_t hdr[8];
		pchie_record_header(r, hdr);
		pchie_sha256_ctx s;
		pchie_sha256_init(&s);
		pchie_sha256_update(&s, c->head, 32);
		pchie_sha256_update(&s, hdr, 8);
		pchie_sha256_update(&s, r->payload, r->payload_len);
		pchie_sha256_final(&s, c->head);
		++c->length;
		return true;
	}
	if(c->detached)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_CHAIN_RESTORED_HEAD_MUST_BE_RE_ROOTED_REROOT_BEFORE_THE;
		return false;
	}
	uint8_t mk[32], s[32], next[32];
	pchie_ratchet_step_key(c->ck, mk);
	pchie_ratchet_seal(mk, c->head, (uint64_t)c->length + 1, r, s);
	pchie_ratchet_advance(c->ck, s, next);
	pchie_wipe(mk, 32);
	pchie_wipe(c->ck, 32);
	memcpy(c->ck, next, 32);
	pchie_wipe(next, 32);
	memcpy(c->head, s, 32);
	++c->length;
	return true;
}

size_t pchie_chain_head(const pchie_hash_chain *c, uint8_t out[32])
{
	if(c->type == PCHIE_CHAIN_FNV)
	{
		for(int i = 0; i < 8; ++i)
			out[i] = (uint8_t)((c->fnv >> (8 * i)) & 0xFFu);
		return 8;
	}
	memcpy(out, c->head, 32);
	return 32;
}
size_t pchie_chain_length(const pchie_hash_chain *c) { return c->length; }
uint64_t pchie_chain_fnv_head_u64(const pchie_hash_chain *c) { return c->fnv; }

static void chain_restore_inner(pchie_hash_chain *c, const uint8_t *head, size_t head_len, size_t length);
void pchie_chain_restore_head(pchie_hash_chain *c, const uint8_t *head, size_t head_len, size_t length)
{
	if(!c || !head || head_len != pchie_chain_head_bytes(c)) return; /* refused: chain unchanged */
	chain_restore_inner(c, head, head_len, length);
	if(c->observer) c->observer(c->observer_ctx, c, NULL); /* NULL record: a restore (TeslaWrappingChain::on_restore) */
}
bool pchie_chain_restored(const pchie_hash_chain *c) { return c && c->restored; }

static void chain_restore_inner(pchie_hash_chain *c, const uint8_t *head, size_t head_len, size_t length)
{
	/* Exactly the type's head size: a shorter head used to be zero-padded and a
	 * longer one truncated, which restored a head nobody recorded. */
	if(!head || head_len != pchie_chain_head_bytes(c)) return;
	c->restored = true;
	if(c->type == PCHIE_CHAIN_FNV)
	{
		c->fnv = 0;
		for(size_t i = 0; i < head_len && i < 8; ++i)
			c->fnv |= ((uint64_t)head[i] << (8 * i));
		c->length = length;
		return;
	}
	memset(c->head, 0, 32);
	memcpy(c->head, head, head_len < 32 ? head_len : 32);
	c->length = length;
	if(c->type == PCHIE_CHAIN_RATCHET)
	{
		pchie_wipe(c->ck, 32);
		c->detached = true;
	}
}

bool pchie_chain_reroot(pchie_hash_chain *c,
						const char *event,
						const char *epoch_run_id,
						const uint8_t *detail,
						size_t detail_len,
						const char **err)
{
	if(c->type != PCHIE_CHAIN_RATCHET)
	{
		if(err) *err = PCHIE_CHAIN_ERR_NOT_A_RATCHETED_CHAIN;
		return false;
	}
	if(!event || !*event || !epoch_run_id || !*epoch_run_id || strlen(epoch_run_id) >= sizeof c->epoch_run_id)
	{
		if(err) *err = PCHIE_CHAIN_ERR_RATCHET_RE_ROOT_EVENT_AND_EPOCH_RUN_ID_REQUIRED_RUN_ID_LIMIT;
		return false;
	}
	const uint32_t e = c->epoch + 1;
	uint8_t com[32];
	if(!pchie_ratchet_epoch_commitment(e, c->head, (uint64_t)c->length, event, epoch_run_id, detail, detail_len, com,
									   err))
		return false;
	pchie_wipe(c->ck, 32);
	pchie_ratchet_reroot_state(c->head, com, c->ck);
	pchie_ratchet_reroot_head(c->ck, com, c->head);
	++c->length;
	c->epoch = e;
	memcpy(c->epoch_commitment, com, 32);
	char tmp[256];
	copy_str(tmp, sizeof tmp, epoch_run_id);
	memcpy(c->epoch_run_id, tmp, sizeof tmp);
	c->detached = false;
	return true;
}

bool pchie_reroot_if_ratcheted(
	pchie_hash_chain *c, const char *event, const char *site, const uint64_t *where, size_t n_where)
{
	pchie_hash_chain *r = c ? (c->official ? c->official : c) : NULL;
	if(!r || r->type != PCHIE_CHAIN_RATCHET) return false;
	static const char L[] = "pchie.epoch.detail";
	pchie_sha256_ctx s; /* streamed: no allocation, nothing partial to hash */
	pchie_sha256_init(&s);
	pchie_sha256_update(&s, L, sizeof L - 1);
	sha_lp(&s, site ? site : "");
	for(size_t i = 0; i < n_where; ++i)
	{
		uint8_t t[8];
		put_u64be_raw(t, where[i]);
		pchie_sha256_update(&s, t, 8);
	}
	uint8_t h[32];
	pchie_sha256_final(&s, h);
	char run[256];
	memcpy(run, r->epoch_run_id, sizeof run);
	return pchie_chain_reroot(r, event, run, h, 32, NULL);
}

/* ---- prepared (transactional) restore (C1, T1-ATOMIC) ---- */
bool pchie_chain_prepare_restore(pchie_chain_restore_prep *prep,
								 const pchie_hash_chain *chain,
								 const uint8_t *head,
								 size_t head_len,
								 size_t length,
								 const char *event,
								 const char *site,
								 const uint64_t *where,
								 size_t n_where,
								 const char **err)
{
	memset(prep, 0, sizeof *prep);
	if(!chain || !head || head_len != pchie_chain_head_bytes(chain))
	{
		if(err) *err = PCHIE_CHAIN_ERR_CHAIN_RESTORE_A_SNAPSHOT_HEAD_OF_1_TO_32_BYTES_IS_REQUIRED;
		return false;
	}
	if(chain->official && chain->official != chain)
	{
		if(err) *err = PCHIE_CHAIN_ERR_CHAIN_RESTORE_PREPARE_THE_OFFICIAL_CHAIN_ITSELF_NOT_A_WRAPPER;
		return false;
	}
	prep->staged = *chain;
	/* The staged copy must be self-contained: its genesis pointers name its own arrays, and the
	 * re-root below must land on the copy, never on the live chain. */
	if(prep->staged.genesis.run_id == chain->run_id) prep->staged.genesis.run_id = prep->staged.run_id;
	if(prep->staged.genesis.harness_version == chain->harness_version)
		prep->staged.genesis.harness_version = prep->staged.harness_version;
	if(prep->staged.genesis.generation == chain->generation) prep->staged.genesis.generation = prep->staged.generation;
	prep->staged.official = NULL;
	prep->staged.observer = NULL; /* staging is silent; commit fires the one notification */
	prep->staged.observer_ctx = NULL;
	chain_restore_inner(&prep->staged, head, head_len, length);
	if(prep->staged.type == PCHIE_CHAIN_RATCHET &&
	   !pchie_reroot_if_ratcheted(&prep->staged, event, site, where, n_where))
	{
		pchie_chain_destroy(&prep->staged);
		memset(prep, 0, sizeof *prep);
		if(err) *err = PCHIE_CHAIN_ERR_CHAIN_RESTORE_THE_RESTORED_HEAD_CANNOT_BE_RE_ROOTED_THE_LIVE;
		return false;
	}
	/* Verify the staged state before it may be published. */
	prep->head_len = pchie_chain_head(&prep->staged, prep->head);
	prep->length = prep->staged.length;
	prep->detached = prep->staged.detached;
	const size_t want = length + (prep->staged.type == PCHIE_CHAIN_RATCHET ? 1u : 0u);
	if(prep->detached || prep->length != want)
	{
		pchie_chain_destroy(&prep->staged);
		memset(prep, 0, sizeof *prep);
		if(err) *err = PCHIE_CHAIN_ERR_CHAIN_RESTORE_THE_STAGED_STATE_FAILED_VERIFICATION_THE_LIVE;
		return false;
	}
	prep->valid = true;
	return true;
}
void pchie_chain_commit_restore(pchie_hash_chain *chain, pchie_chain_restore_prep *prep)
{
	if(!chain || !prep || !prep->valid) return;
	pchie_hash_chain *official = chain->official;
	void (*observer)(void *, const pchie_hash_chain *, const pchie_chain_record *) = chain->observer;
	void *observer_ctx = chain->observer_ctx;
	*chain = prep->staged;
	chain->official = official;
	chain->observer = observer;
	chain->observer_ctx = observer_ctx;
	/* Genesis pointers must name THIS struct's arrays, not the staging copy's. */
	if(chain->genesis.run_id == prep->staged.run_id) chain->genesis.run_id = chain->run_id;
	if(chain->genesis.harness_version == prep->staged.harness_version)
		chain->genesis.harness_version = chain->harness_version;
	if(chain->genesis.generation == prep->staged.generation) chain->genesis.generation = chain->generation;
	if(chain->observer) chain->observer(chain->observer_ctx, chain, NULL); /* the restore notification */
	pchie_chain_destroy(&prep->staged); /* wipe the duplicate staged secrets; the live copy stays */
	prep->valid = false;
}
void pchie_chain_restore_prep_dispose(pchie_chain_restore_prep *prep)
{
	if(!prep) return;
	pchie_chain_destroy(&prep->staged);
	prep->valid = false;
}

const char *pchie_chain_generation_id(pchie_chain_generation g)
{
	return g == PCHIE_GEN_RATCHET_V2 ? PCHIE_RATCHET_GENERATION_ID : "pchie.seal.v1-sha256";
}
bool pchie_parse_chain_generation(const char *s, pchie_chain_generation *out, const char **err)
{
	if(!s || !*s || strcmp(s, "v1") == 0 || strcmp(s, "pchie.seal.v1-sha256") == 0)
	{
		*out = PCHIE_GEN_SHA256_V1;
		return true;
	}
	if(strcmp(s, "v2") == 0 || pchie_is_ratchet_generation(s))
	{
		*out = PCHIE_GEN_RATCHET_V2;
		return true;
	}
	if(err) *err = PCHIE_CHAIN_ERR_UNKNOWN_CHAIN_GENERATION;
	return false;
}
bool pchie_make_hash_chain(pchie_hash_chain *c,
						   pchie_chain_generation g,
						   const pchie_ratchet_genesis *genesis,
						   const char **err)
{
	if(g == PCHIE_GEN_RATCHET_V2)
	{
		if(!genesis)
		{
			if(err) *err = PCHIE_CHAIN_ERR_RATCHETED_CHAIN_NEEDS_A_GENESIS;
			return false;
		}
		return pchie_chain_init_ratchet(c, genesis, err);
	}
	pchie_chain_init_sha256(c);
	return true;
}

pchie_chain_verify_result pchie_chain_verify(pchie_hash_chain *scratch,
											 const pchie_chain_record *records,
											 size_t n,
											 const uint8_t *expected_head,
											 size_t expected_len)
{
	pchie_chain_verify_result out = {false, (size_t)-1, true, ""};
	if(!pchie_chain_reset(scratch, &out.message)) return out;
	for(size_t i = 0; i < n; ++i)
		if(!pchie_chain_append(scratch, &records[i], &out.message)) return out;
	uint8_t h[32];
	const size_t hn = pchie_chain_head(scratch, h);
	if(expected_len > 0 && !expected_head)
	{
		out.message = "final head mismatch";
		return out;
	}
	if(hn == expected_len && memcmp(h, expected_head, hn) == 0)
	{
		out.ok = true;
		out.message = "ok";
		return out;
	}
	out.message = "final head mismatch";
	return out;
}
/* The restored mark, saved beside a chain so a reload can tell a restored head
 * from one that continued normally. The file holds the head and length it
 * belongs to; a mark for a different head or length is ignored. The chain head
 * itself is not changed. */
bool pchie_chain_save_restored(const pchie_hash_chain *c, const char *path)
{
	if(!c || !path) return false;
	uint8_t head[32];
	const size_t hn = pchie_chain_head(c, head);
	FILE *f = fopen(path, "wb");
	if(!f) return false;
	fprintf(f, "pchie-restored %d\n%zu\n", c->restored ? 1 : 0, pchie_chain_length(c));
	for(size_t i = 0; i < hn; ++i) fprintf(f, "%02x", head[i]);
	fputc('\n', f);
	return fclose(f) == 0;
}

bool pchie_chain_load_restored(pchie_hash_chain *c, const char *path)
{
	if(!c || !path) return false;
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	int flag = 0;
	unsigned long long length = 0;
	char hex[80] = {0};
	const int got = fscanf(f, "pchie-restored %d %llu %79s", &flag, &length, hex);
	fclose(f);
	if(got != 3) return false;
	uint8_t head[32];
	const size_t hn = pchie_chain_head(c, head);
	if(strlen(hex) != hn * 2 || length != (unsigned long long)pchie_chain_length(c)) return false;
	for(size_t i = 0; i < hn; ++i)
	{
		unsigned v = 0;
		if(sscanf(hex + 2 * i, "%2x", &v) != 1 || head[i] != (uint8_t)v) return false;
	}
	c->restored = flag == 1;
	return true;
}
