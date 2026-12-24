/* Port of pchie_ratchet_chain_test.cpp: v1 untouched, ratchet off by default, one-way derivation, resume/fork
 * must re-root, head depends on canonical order. Both pinned heads (v1 and the default ratchet) are checked. */
#include "pchie_c/chain.h"
#include "test_chain_common.h"
static int passes = 0, fails = 0;
static void check(bool ok, const char *name)
{
	printf("[RATCHET] %-86s %s\n", name, ok ? "PASS" : "FAIL");
	ok ? ++passes : ++fails;
}
typedef struct
{
	uint8_t h[32];
	bool ok;
} head_t;
static head_t run(const pchie_ratchet_genesis *g, int n)
{
	head_t out;
	memset(&out, 0, sizeof out);
	pchie_hash_chain c;
	test_rec t;
	if(!pchie_chain_init_ratchet(&c, g, NULL)) return out;
	for(int i = 0; i < n; ++i)
		pchie_chain_append(&c, rec(&t, i), NULL);
	pchie_chain_head(&c, out.h);
	out.ok = true;
	pchie_chain_destroy(&c);
	return out;
}
static bool heq(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 32) == 0; }
/* set of 32-byte values (linear: 30 entries) */
int main(void)
{
	const char *kV1Golden = "f4c122234f3fd97c5c495a028af4c62c593e0b6865c239c155e2643d2c5f2445";
	char s[65];
	uint8_t hb[32];
	test_rec t;
	const char *err = NULL;
	{
		pchie_hash_chain c;
		pchie_chain_init_sha256(&c);
		for(int i = 0; i < 10; ++i)
			pchie_chain_append(&c, rec(&t, i), NULL);
		pchie_chain_head(&c, hb);
		hx(hb, 32, s);
		check(strcmp(s, kV1Golden) == 0 && pchie_chain_length(&c) == 10,
			  "v1 Sha256HashChain head unchanged from the untouched tree");
	}
	{
		pchie_hash_chain c;
		pchie_make_hash_chain(&c, PCHIE_DEFAULT_CHAIN_GENERATION, NULL, NULL);
		for(int i = 0; i < 10; ++i)
			pchie_chain_append(&c, rec(&t, i), NULL);
		pchie_chain_head(&c, hb);
		hx(hb, 32, s);
		check(PCHIE_DEFAULT_CHAIN_GENERATION == PCHIE_GEN_SHA256_V1 && strcmp(s, kV1Golden) == 0,
			  "default chain generation is v1 (ratchet off) and reproduces the v1 head");
	}
	{
		pchie_hash_chain c;
		check(!pchie_make_hash_chain(&c, PCHIE_GEN_RATCHET_V2, NULL, &err),
			  "ratchet generation refuses to start without a genesis");
	}
	pchie_ratchet_genesis g0 = genesis();
	const head_t h = run(&g0, 10);
	check(h.ok && heq(h.h, run(&g0, 10).h), "same genesis and records give the same ratcheted head");
	{
		pchie_ratchet_genesis g = genesis();
		sha_str("other weights", g.weights_sha256);
		pchie_ratchet_genesis r = genesis_run("other-run"), v = genesis(), gen = genesis();
		v.harness_version = "other harness";
		gen.generation = "pchie.seal.v2-other";
		check(!heq(h.h, run(&g, 10).h) && !heq(h.h, run(&r, 10).h) && !heq(h.h, run(&v, 10).h) &&
				  !heq(h.h, run(&gen, 10).h),
			  "head changes with weights, run id, harness version, and generation id");
	}
	hx(h.h, 32, s);
	check(strcmp(s, kV1Golden) != 0,
		  "ratcheted head differs from the v1 head over the same records (generations apart)");
	check(strcmp(s, "a781fda17ae8a2228d5f03431aa78b933837c02ee206e7ea571fce54a1601c29") == 0,
		  "default recomputable ratchet head unchanged (pinned before the salt mode was added)");
	{
		uint8_t s1[32], s2[32], s8[8];
		memset(s1, 0x5a, 32);
		memset(s2, 0x5b, 32);
		memset(s8, 1, 8);
		pchie_ratchet_genesis ga = genesis(), gc = genesis();
		pchie_ratchet_genesis_with_secret_salt(&ga, s1, 32);
		pchie_ratchet_genesis_with_secret_salt(&gc, s2, 32);
		const head_t a = run(&ga, 10), b = run(&ga, 10), c = run(&gc, 10);
		check(a.ok && heq(a.h, b.h) && !heq(a.h, h.h) && !heq(a.h, c.h),
			  "secret-salt mode: deterministic, differs from the default chain, and differs per salt");
		pchie_ratchet_genesis g1 = genesis();
		memcpy(g1.secret_salt, s1, 32);
		g1.salt_len = 32;
		pchie_ratchet_genesis g2 = genesis();
		g2.generation = PCHIE_RATCHET_SALTED_GENERATION_ID;
		pchie_ratchet_genesis g3 = genesis();
		pchie_ratchet_genesis_with_secret_salt(&g3, s8, 8);
		check(
			!run(&g1, 1).ok && !run(&g2, 1).ok && !run(&g3, 1).ok,
			"secret-salt mode refuses a salt without its generation, the generation without a salt, and a short salt");
	}
	uint8_t cks[11][32], mks[10][32], seals[10][32];
	{
		uint8_t ck[32], head[32];
		pchie_ratchet_genesis_state(&g0, ck, NULL);
		pchie_ratchet_genesis_head(ck, head);
		memcpy(cks[0], ck, 32);
		for(int i = 0; i < 10; ++i)
		{
			uint8_t mk[32], sl[32];
			pchie_ratchet_step_key(ck, mk);
			pchie_ratchet_seal(mk, head, (uint64_t)i + 1, rec(&t, i), sl);
			pchie_ratchet_advance(ck, sl, ck);
			memcpy(head, sl, 32);
			memcpy(mks[i], mk, 32);
			memcpy(seals[i], sl, 32);
			memcpy(cks[i + 1], ck, 32);
		}
		check(heq(head, h.h), "chain object matches the documented step-by-step derivation");
	}
	{
		uint8_t ck[32], head[32];
		bool clash = false;
		memcpy(ck, cks[10], 32);
		memcpy(head, seals[9], 32);
		for(int i = 0; i < 256; ++i)
		{
			uint8_t mk[32], sl[32];
			pchie_ratchet_step_key(ck, mk);
			pchie_ratchet_seal(mk, head, (uint64_t)i + 11, rec(&t, i % 7), sl);
			const uint8_t *bs[3] = {ck, mk, sl};
			for(int q = 0; q < 3; ++q)
				for(int e = 0; e < 10; ++e)
					clash |= heq(bs[q], cks[e]) || heq(bs[q], mks[e]) || heq(bs[q], seals[e]);
			pchie_ratchet_advance(ck, sl, ck);
			memcpy(head, sl, 32);
		}
		uint8_t mk[32], forged[32];
		pchie_ratchet_step_key(cks[10], mk);
		pchie_ratchet_seal(mk, seals[1], 3, rec(&t, 2), forged);
		check(!clash && !heq(forged, seals[2]),
			  "backward fabrication: a late state reaches no earlier state, key, or seal");
	}
	{
		pchie_hash_chain c, d, e, fa, fb, fw;
		uint8_t ph[32], dh[32], eh[32], ch[32], ah[32], bh[32], wh[32], det[32];
		pchie_chain_init_ratchet(&c, &g0, NULL);
		for(int i = 0; i < 5; ++i)
			pchie_chain_append(&c, rec(&t, i), NULL);
		pchie_chain_head(&c, ph);
		const size_t pl = pchie_chain_length(&c);
		pchie_chain_init_ratchet(&d, &g0, NULL);
		pchie_chain_restore_head(&d, ph, 32, pl);
		const bool refused = !pchie_chain_append(&d, rec(&t, 5), &err);
		check(refused && d.detached,
			  "restored head refuses to append until re-rooted (no silent straight-line resume)");
		sha_str("resume at step 5", det);
		pchie_chain_reroot(&d, "resume", "ratchet-test-run", det, 32, NULL);
		pchie_chain_append(&d, rec(&t, 5), NULL);
		pchie_chain_init_ratchet(&e, &g0, NULL);
		pchie_chain_restore_head(&e, ph, 32, pl);
		pchie_chain_reroot(&e, "resume", "ratchet-test-run", det, 32, NULL);
		pchie_chain_append(&e, rec(&t, 5), NULL);
		pchie_chain_append(&c, rec(&t, 5), NULL);
		pchie_chain_head(&d, dh);
		pchie_chain_head(&e, eh);
		pchie_chain_head(&c, ch);
		check(heq(dh, eh) && d.epoch == 1 && !heq(dh, ch),
			  "re-root is deterministic and differs from the unbroken line");
		pchie_chain_init_ratchet(&fa, &g0, NULL);
		pchie_chain_init_ratchet(&fb, &g0, NULL);
		pchie_chain_restore_head(&fa, ph, 32, pl);
		pchie_chain_restore_head(&fb, ph, 32, pl);
		sha_str("branch a", det);
		pchie_chain_reroot(&fa, "fork", "child-a", det, 32, NULL);
		sha_str("branch b", det);
		pchie_chain_reroot(&fb, "fork", "child-b", det, 32, NULL);
		pchie_chain_append(&fa, rec(&t, 5), NULL);
		pchie_chain_append(&fb, rec(&t, 5), NULL);
		pchie_chain_head(&fa, ah);
		pchie_chain_head(&fb, bh);
		check(!heq(ah, bh) && !heq(fa.epoch_commitment, fb.epoch_commitment),
			  "two forks of one parent get different epoch commitments and heads");
		pchie_chain_init_ratchet(&fw, &g0, NULL);
		pchie_chain_restore_head(&fw, ph, 32, pl);
		sha_str("branch a, changed weights hash", det);
		pchie_chain_reroot(&fw, "fork", "child-a", det, 32, NULL);
		pchie_chain_append(&fw, rec(&t, 5), NULL);
		pchie_chain_head(&fw, wh);
		check(!heq(wh, ah), "epoch commitment covers changed weights or context detail");
	}
	{
		pchie_hash_chain a, b;
		uint8_t ha[32], hb2[32];
		pchie_chain_init_ratchet(&a, &g0, NULL);
		pchie_chain_init_ratchet(&b, &g0, NULL);
		for(int i = 0; i < 10; ++i)
			pchie_chain_append(&a, rec(&t, i), NULL);
		for(int i = 9; i >= 0; --i)
			pchie_chain_append(&b, rec(&t, i), NULL);
		pchie_chain_head(&a, ha);
		pchie_chain_head(&b, hb2);
		check(!heq(ha, hb2), "record order changes the head (canonical order law has teeth)");
	}
	printf("RATCHET-CHAIN: %d passed, %d failed\n", passes, fails);
	return fails ? 1 : 0;
}
