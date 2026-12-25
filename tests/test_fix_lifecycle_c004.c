/* C-004 fixture: a trust policy with duplicate key_id entries (and duplicate
 * profile requirements) in permuted input orders yields one digest. */
#include "pchie_c/receipt.h"
#include <stdio.h>
#include <string.h>

static int g_pass = 0, g_fail = 0;
static void check(int ok, const char *what)
{
	printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
	if(ok)
		++g_pass;
	else
		++g_fail;
}

static void fill_key(pchie_trust_key *k, const char *id, const char *role, uint8_t seed, bool revoked)
{
	pchie_trust_key v = {0};
	snprintf(v.key_id, sizeof v.key_id, "%s", id);
	snprintf(v.role, sizeof v.role, "%s", role);
	for(int i = 0; i < 32; ++i)
		v.pub[i] = (uint8_t)(seed + i);
	v.revoked = revoked;
	*k = v;
}

int main(void)
{
	/* Policy A: duplicates in one order. Policy B: the same entries permuted.
	 * Policy C: no duplicates (digest stability is covered by test_receipt). */
	pchie_trust_key ka[3] = {0};
	fill_key(&ka[0], "aaaaaaaaaaaaaaaa", "producer", 1, false);
	fill_key(&ka[1], "aaaaaaaaaaaaaaaa", "auditor", 9, true);
	fill_key(&ka[2], "bbbbbbbbbbbbbbbb", "producer", 40, false);
	pchie_trust_key kb[3] = {0};
	kb[0] = ka[2];
	kb[1] = ka[1];
	kb[2] = ka[0];
	pchie_trust_require ra[2] = {0};
	snprintf(ra[0].profile, sizeof ra[0].profile, "PCRC-BUNDLE/1");
	snprintf(ra[0].role, sizeof ra[0].role, "producer");
	snprintf(ra[1].profile, sizeof ra[1].profile, "PCRC-BUNDLE/1");
	snprintf(ra[1].role, sizeof ra[1].role, "auditor");
	pchie_trust_require rb[2] = {0};
	rb[0] = ra[1];
	rb[1] = ra[0];

	pchie_trust_policy pa = {0};
	snprintf(pa.policy_id, sizeof pa.policy_id, "dup-policy");
	pa.keys = ka;
	pa.nkeys = 3;
	pa.reqs = ra;
	pa.nreqs = 2;
	pchie_trust_policy pb = {0};
	snprintf(pb.policy_id, sizeof pb.policy_id, "dup-policy");
	pb.keys = kb;
	pb.nkeys = 3;
	pb.reqs = rb;
	pb.nreqs = 2;

	uint8_t da[32] = {0}, db[32] = {0};
	check(pchie_trust_policy_digest(&pa, da), "digest of duplicate policy A computed");
	check(pchie_trust_policy_digest(&pb, db), "digest of permuted duplicate policy B computed");
	check(memcmp(da, db, 32) == 0, "duplicate key_id/profile policy digest is input-order independent");
	printf("test_fix_lifecycle_c004: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
