/* E-014 fixture: the signing key loader refuses next_q > PCHIE_HBS_LEAVES.
 * Key files with next_q 1025 and 4294967295 are refused at load with a named
 * error; next_q == PCHIE_HBS_LEAVES (an exhausted but honest key) still
 * loads, and pchie_hbs_key_from_seed refuses the same out-of-range values
 * directly. The inspection-side flag from the register is not part of this
 * fixture. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "pchie_c/posix_compat.h"

static const char *tmp_root(void)
{
	const char *t = getenv("TMPDIR");
	return t && *t ? t : "/tmp";
}

static int fails = 0;
static void check(int ok, const char *what)
{
	printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
	if(!ok) ++fails;
}

static int write_key_file(const char *path, unsigned long next_q)
{
	FILE *f = fopen(path, "w");
	if(!f) return 0;
	fprintf(f, "I=000102030405060708090a0b0c0d0e0f\n");
	fprintf(f, "seed=000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f\n");
	fprintf(f, "next_q=%lu\n", next_q);
	fclose(f);
	return 1;
}

int main(void)
{
	char dir[192];
	snprintf(dir, sizeof dir, "%s/pchie-fix-e014-XXXXXX", tmp_root());
	if(!mkdtemp(dir)) return 2;
	char path[1024] = {0};
	const char *err = NULL;
	pchie_hbs_key k;
	/* Direct from_seed refusals. */
	uint8_t I[16] = {0}, seed[32] = {0};
	for(int i = 0; i < 16; ++i)
		I[i] = (uint8_t)i;
	for(int i = 0; i < 32; ++i)
		seed[i] = (uint8_t)i;
	err = NULL;
	check(!pchie_hbs_key_from_seed(&k, I, 16, seed, 1025, &err) && err && strstr(err, "next_q"),
		  "from_seed refuses next_q 1025 with a named error");
	err = NULL;
	check(!pchie_hbs_key_from_seed(&k, I, 16, seed, 4294967295u, &err) && err && strstr(err, "next_q"),
		  "from_seed refuses next_q 4294967295 with a named error");
	err = NULL;
	check(pchie_hbs_key_from_seed(&k, I, 16, seed, PCHIE_HBS_LEAVES, &err),
		  "from_seed still loads next_q == PCHIE_HBS_LEAVES (exhausted, honest)");
	pchie_hbs_key_free(&k);
	/* Key-file load refusals. */
	snprintf(path, sizeof path, "%s/key-1025.txt", dir);
	if(!write_key_file(path, 1025)) return 2;
	err = NULL;
	check(!pchie_anchor_load_key(path, &k, &err) && err && strstr(err, "next_q"),
		  "load_key refuses a key file with next_q 1025");
	snprintf(path, sizeof path, "%s/key-max.txt", dir);
	if(!write_key_file(path, 4294967295UL)) return 2;
	err = NULL;
	check(!pchie_anchor_load_key(path, &k, &err) && err && strstr(err, "next_q"),
		  "load_key refuses a key file with next_q 4294967295");
	snprintf(path, sizeof path, "%s/key-ok.txt", dir);
	if(!write_key_file(path, 7)) return 2;
	err = NULL;
	check(pchie_anchor_load_key(path, &k, &err) && k.next_q == 7, "load_key still loads an in-range key file");
	pchie_hbs_key_free(&k);
	printf("test_fix_anchor_e014: %s\n", fails ? "FAIL" : "PASS");
	return fails ? 1 : 0;
}
