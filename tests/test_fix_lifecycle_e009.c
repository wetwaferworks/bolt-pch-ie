/* E-009 fixture: present-day authorization on the publication and adoption
 * paths. A bundle whose signer is valid in the archived policy but REVOKED
 * in the current policy: the v1 entry points publish it (the documented
 * historical-only basis, and the before-fix behavior, since on the base
 * tree v1 was the only path), while the *2 entry points refuse it when the
 * current policy is supplied. Helpers are copied from
 * tests/test_c1_integration.c (manifest builder, policy text, and the run
 * session driver) so this fixture drives the real close and publication
 * code. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/common.h"
#include "pchie_c/receipt.h"
#include "pchie_c/run_close.h"
#include "pchie_c/run_manifest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pchie_c/posix_compat.h"

static const char *tmp_root(void)
{
	const char *t = getenv("TMPDIR");
	return t && *t ? t : "/tmp";
}

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[E-009] %-74s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

static bool write_file(const char *path, const char *content)
{
	FILE *f = fopen(path, "wb");
	if(!f) return false;
	size_t n = strlen(content);
	bool ok = fwrite(content, 1, n, f) == n;
	fclose(f);
	return ok;
}
static bool read_bytes(const char *path, uint8_t **out, size_t *n)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	uint8_t *buf = (uint8_t *)malloc(1 << 22);
	if(!buf)
	{
		fclose(f);
		return false;
	}
	size_t got = fread(buf, 1, 1 << 22, f);
	bool bad = ferror(f) != 0;
	fclose(f);
	if(bad)
	{
		free(buf);
		return false;
	}
	*out = buf;
	*n = got;
	return true;
}
static bool write_bytes(const char *path, const uint8_t *data, size_t n)
{
	FILE *f = fopen(path, "wb");
	if(!f) return false;
	bool ok = fwrite(data, 1, n, f) == n;
	fclose(f);
	return ok;
}
static bool copy_file(const char *src, const char *dst)
{
	uint8_t *buf = NULL;
	size_t n = 0;
	if(!read_bytes(src, &buf, &n)) return false;
	bool ok = write_bytes(dst, buf, n);
	free(buf);
	return ok;
}
static void make_dir(const char *path) { mkdir(path, 0755); }
static bool dir_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}
static void pathf(char *out, size_t cap, const char *dir, const char *rel) { snprintf(out, cap, "%s/%s", dir, rel); }

static bool
build_manifest_c1(pchie_manifest *m, const uint8_t model_hash[32], const uint8_t genesis_head[32], const char *run_id)
{
	const char *err = NULL;
	static const uint8_t fixture_hash[32] = {0xF1};
	static const uint8_t nonce[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
	pchie_manifest_init(m);
	bool ok = pchie_manifest_fill_build_identity(m, &err) && pchie_manifest_fill_platform(m, "cpu-test", 4, &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_PROFILE, "PCRC-BUNDLE/1", &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_RUN_ID, run_id, &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_BRANCH_ID, "main", &err) &&
			  pchie_manifest_set_u64(m, PCHIE_MF_EPOCH, 0, &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_PRODUCER_ID, "test_fix_lifecycle_e009", &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_MODEL_ID, "model-a.bin", &err) &&
			  pchie_manifest_set_sha256(m, PCHIE_MF_MODEL_SHA256, model_hash, &err) &&
			  pchie_manifest_set_u64(m, PCHIE_MF_MODEL_BYTES, 64, &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_FIXTURE_ID, "fixture-b.bin", &err) &&
			  pchie_manifest_set_sha256(m, PCHIE_MF_FIXTURE_SHA256, fixture_hash, &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_OBSERVATION_SCHEMA, "test-schema", &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_QUANTIZATION, "none", &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_LOADER_VERSION, "test loader 1", &err) &&
			  pchie_manifest_set_u64(m, PCHIE_MF_SEED_AGENT, 12345, &err) &&
			  pchie_manifest_set_u64(m, PCHIE_MF_SEED_ENVIRONMENT, 67890, &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_RNG_SCHEDULE,
									 "agent stream consumed by the sampler; environment stream declared, not consumed",
									 &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_SAMPLING_ALGORITHM, "greedy", &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_NOISE_TYPE, "NONE", &err) &&
			  pchie_manifest_set_bytes(m, PCHIE_MF_CONFIG_CANONICAL, "alpha=1\nbeta=two\n", 16, &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_CHAIN_MODE, "journal: ratchet v2 (test chain)", &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_SIGNER_ROLE, "producer", &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_TRUST_POLICY_ID, "c1-test-policy", &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_JOURNAL_ID, "c1-test-journal", &err) &&
			  pchie_manifest_set_sha256(m, PCHIE_MF_JOURNAL_GENESIS_HEAD, genesis_head, &err) &&
			  pchie_manifest_set_bytes(m, PCHIE_MF_INSTANCE_NONCE, nonce, 16, &err) &&
			  pchie_manifest_set_u64(m, PCHIE_MF_START_UNIX_SECONDS, 1766500000ull, &err) &&
			  pchie_manifest_set_str(m, PCHIE_MF_HOST_ID, "test-host", &err);
	if(ok)
	{
		int found = 0;
		for(size_t i = 0; i < m->n; ++i)
		{
			if(m->fields[i].tag == PCHIE_MF_CODE_DIRTY && m->fields[i].len == 1)
			{
				m->fields[i].data[0] = 0;
				found = 1;
			}
		}
		ok = found != 0;
	}
	return ok;
}

static void make_policy_text(char *out, size_t cap, const pchie_ed_key *a, const char *a_status)
{
	char puba[65];
	pchie_hex(a->pub, 32, puba);
	snprintf(out, cap,
			 "pchie-trust/1\npolicy-id: c1-test-policy\nkey: id=%s role=producer pub=%s status=%s\nrequire: "
			 "profile=PCRC-BUNDLE/1 role=producer\n",
			 a->key_id, puba, a_status);
}

typedef struct
{
	char src[1200];
	int closed;
} run_out;

static int
run_session(const char *base, const char *run_id, const pchie_ed_key *key, const pchie_trust_policy *pol, run_out *out)
{
	const char *err = NULL;
	memset(out, 0, sizeof *out);
	char model_path[1200], result_path[1200], journal_path[1200], manifest_path[1200], p[1200];
	pathf(model_path, sizeof model_path, base, "model.bin");
	pathf(result_path, sizeof result_path, base, "result.bin");
	pathf(journal_path, sizeof journal_path, base, "run.chainfile");
	pathf(manifest_path, sizeof manifest_path, base, "manifest.pcmf");
	if(!write_file(model_path, "e009 model weights, fixed test content 0123456789abcdef") ||
	   !write_file(result_path, "e009 result artifact"))
		return 0;
	uint8_t model_hash[32];
	uint64_t msz = 0;
	if(!pchie_manifest_hash_file(model_path, model_hash, &msz, &err)) return 0;
	uint8_t result_digest[32];
	uint64_t rsz = 0;
	if(!pchie_manifest_hash_file(result_path, result_digest, &rsz, &err)) return 0;
	pchie_ratchet_genesis gen;
	pchie_ratchet_genesis_init(&gen);
	memcpy(gen.weights_sha256, model_hash, 32);
	gen.weights_len = 32;
	gen.run_id = run_id;
	gen.harness_version = PCHIE_HARNESS_VERSION_STR;
	pchie_run_session s;
	if(!pchie_run_session_open(&s, journal_path, &gen, &err)) return 0;
	uint8_t ghead[32];
	pchie_run_session_genesis_head(&s, ghead);
	pchie_manifest m;
	if(!build_manifest_c1(&m, model_hash, ghead, run_id))
	{
		pchie_run_session_free(&s);
		return 0;
	}
	if(!pchie_run_session_bind(&s, &m, &err))
	{
		pchie_manifest_free(&m);
		pchie_run_session_free(&s);
		return 0;
	}
	for(int i = 0; i < 3; ++i)
	{
		uint8_t payload[4] = {(uint8_t)i, 0xE9, 0x00, 0x01};
		pchie_chain_record rec = {PCHIE_REC_MODEL, payload, 4};
		if(!pchie_run_session_append(&s, &rec, &err))
		{
			pchie_manifest_free(&m);
			pchie_run_session_free(&s);
			return 0;
		}
	}
	pchie_receipt r;
	uint8_t sig[64];
	if(!pchie_run_session_close(&s, NULL, 0, false, result_digest, "result.bin", PCHIE_RC_STATUS_CLEAN, key, "producer",
								pol, 1766500100ull, &r, sig, &err))
	{
		pchie_manifest_free(&m);
		pchie_run_session_free(&s);
		return 0;
	}
	out->closed = 1;
	pathf(out->src, sizeof out->src, base, "src");
	make_dir(out->src);
	int ok = pchie_manifest_write_file(&m, manifest_path, &err);
	if(ok)
	{
		pathf(p, sizeof p, out->src, "manifest.pcmf");
		ok = copy_file(manifest_path, p);
	}
	if(ok)
	{
		pathf(p, sizeof p, out->src, "journal.chainfile");
		ok = copy_file(journal_path, p);
	}
	if(ok)
	{
		pathf(p, sizeof p, out->src, "result.bin");
		ok = copy_file(result_path, p);
	}
	pchie_bytebuf ser;
	pchie_bytes_init(&ser);
	if(ok && !pchie_receipt_serialize(&r, &ser, &err)) ok = 0;
	if(ok)
	{
		pathf(p, sizeof p, out->src, "receipt.pcrc");
		ok = write_bytes(p, ser.p, ser.n);
	}
	pchie_bytes_free(&ser);
	if(ok)
	{
		pathf(p, sizeof p, out->src, "receipt.sig");
		ok = write_bytes(p, sig, 64);
	}
	pchie_receipt_free(&r);
	pchie_manifest_free(&m);
	pchie_run_session_free(&s);
	return ok;
}

int main(void)
{
	const char *err = NULL;
	pchie_ed_key key_a;
	if(!pchie_ed_key_generate(&key_a, &err))
	{
		printf("keygen failed\n");
		return 2;
	}
	char archived_text[4096], current_text[4096];
	make_policy_text(archived_text, sizeof archived_text, &key_a, "active");
	make_policy_text(current_text, sizeof current_text, &key_a, "revoked");
	pchie_trust_policy archived, current;
	if(!pchie_trust_policy_parse(archived_text, &archived, &err) ||
	   !pchie_trust_policy_parse(current_text, &current, &err))
	{
		printf("policy parse failed: %s\n", err ? err : "?");
		return 2;
	}
	char base[1200];
	snprintf(base, sizeof base, "%s/pchie-e009-XXXXXX", tmp_root());
	if(!mkdtemp(base))
	{
		printf("mkdtemp failed\n");
		return 2;
	}
	run_out ro;
	check(run_session(base, "e009-run-revoked", &key_a, &archived, &ro) && ro.closed,
		  "setup: run closes and signs under the archived (active) policy");

	/* The scenario itself, at the verifier level: historical stands,
	 * present-day fails, and the overall verdict fails with it. */
	pchie_verify_result vr;
	check(pchie_verify_bundle2(ro.src, &archived, &current, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
			  vr.historical_authorization == PCHIE_VC_PASS && vr.current_authorization == PCHIE_VC_FAIL &&
			  strcmp(vr.verdict, "FAIL") == 0,
		  "scenario: verify_bundle2 reports historical PASS, current FAIL, verdict FAIL");
	check(pchie_verify_bundle(ro.src, &archived, "PCRC-BUNDLE/1", NULL, 0, false, false, &vr, &err) &&
			  strcmp(vr.verdict, "PASS") == 0 && vr.current_authorization == PCHIE_VC_NA,
		  "scenario: verify_bundle (historical only) passes the same bundle, current NA");

	/* (a) publish via v1 succeeds on the historical-only basis. */
	char root_a[1200], gen_a[1200];
	pathf(root_a, sizeof root_a, base, "pub-a");
	pathf(gen_a, sizeof gen_a, root_a, "generations/rev-1");
	pchie_publish_report rep_a = {0};
	check(pchie_bundle_publish_generation(root_a, ro.src, "rev-1", &archived, "PCRC-BUNDLE/1", NULL, 0, false, &rep_a,
										  &err),
		  "(a) publish via v1 succeeds despite the present-day revocation");
	check(rep_a.current_authorization == PCHIE_VC_NA,
		  "(a) v1 report records current_authorization NA (historical-only basis)");
	char cur[256] = "";
	check(dir_exists(gen_a) && pchie_bundle_read_current(root_a, cur, sizeof cur, &err) && strcmp(cur, "rev-1") == 0,
		  "(a) the generation is published and CURRENT names it");

	/* (b) publish via v2 with the current policy refuses and publishes
	 * nothing. */
	char root_b[1200], gen_b[1200];
	pathf(root_b, sizeof root_b, base, "pub-b");
	pathf(gen_b, sizeof gen_b, root_b, "generations/rev-1");
	pchie_publish_report rep_b = {0};
	check(!pchie_bundle_publish_generation2(root_b, ro.src, "rev-1", &archived, &current, "PCRC-BUNDLE/1", NULL, 0,
											false, &rep_b, &err),
		  "(b) publish via v2 with the revoked current policy is refused");
	check(rep_b.current_authorization == PCHIE_VC_FAIL && rep_b.verify.current_authorization == PCHIE_VC_FAIL &&
			  strcmp(rep_b.verify.verdict, "FAIL") == 0,
		  "(b) the report records current_authorization FAIL");
	check(!dir_exists(gen_b) && !pchie_bundle_read_current(root_b, cur, sizeof cur, &err),
		  "(b) nothing was published: no generation directory, no CURRENT");

	/* (c) adopt via v2 with the current policy refuses. Root A holds the
	 * generation (published by v1 above); remove CURRENT so adoption is
	 * the only path back, then show v2 adoption cannot restore it under
	 * the revoked current policy. */
	char cur_path[1200];
	pathf(cur_path, sizeof cur_path, root_a, "CURRENT");
	check(unlink(cur_path) == 0 && !pchie_bundle_read_current(root_a, cur, sizeof cur, &err),
		  "(c) setup: CURRENT removed from the v1-published root");
	pchie_publish_report rep_c = {0};
	check(!pchie_bundle_adopt_generation2(root_a, "rev-1", &archived, &current, "PCRC-BUNDLE/1", NULL, 0, false, &rep_c,
										  &err),
		  "(c) adopt via v2 with the revoked current policy is refused");
	check(rep_c.current_authorization == PCHIE_VC_FAIL && !pchie_bundle_read_current(root_a, cur, sizeof cur, &err),
		  "(c) the report records current_authorization FAIL and CURRENT stays absent");

	/* Control: v2 with a NULL current policy is the v1 behavior. */
	pchie_publish_report rep_d = {0};
	check(pchie_bundle_adopt_generation2(root_a, "rev-1", &archived, NULL, "PCRC-BUNDLE/1", NULL, 0, false, &rep_d,
										 &err) &&
			  rep_d.current_authorization == PCHIE_VC_NA && pchie_bundle_read_current(root_a, cur, sizeof cur, &err) &&
			  strcmp(cur, "rev-1") == 0,
		  "control: adopt via v2 with NULL current policy adopts on the historical basis, report NA");

	pchie_trust_policy_free(&archived);
	pchie_trust_policy_free(&current);
	pchie_ed_key_free(&key_a);
	printf("test_fix_lifecycle_e009: %s\n", g_fail ? "FAIL" : "PASS");
	return g_fail ? 1 : 0;
}
