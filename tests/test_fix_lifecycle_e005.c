/* E-005 fixture: journal analysis caps. A synthetic journal past each cap is
 * refused with the cap named; a normal journal still analyzes cleanly. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/anchor.h"
#include "pchie_c/chain.h"
#include "pchie_c/receipt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#include "pchie_c/posix_compat.h"

static const char *tmp_root(void)
{
	const char *t = getenv("TMPDIR");
	return t && *t ? t : "/tmp";
}

static int g_pass = 0, g_fail = 0;
static void check(int ok, const char *what)
{
	printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
	if(ok)
		++g_pass;
	else
		++g_fail;
}

static bool write_repeat(const char *path, int ch, size_t count)
{
	FILE *f = fopen(path, "wb");
	if(!f) return false;
	for(size_t i = 0; i < count; ++i)
		fputc(ch, f);
	return fclose(f) == 0;
}

static bool analyze(const char *path, const char **err, pchie_journal_analysis *out)
{
	uint8_t md[32] = {0};
	return pchie_receipt_analyze_journal(path, NULL, 0, false, md, out, err);
}

int main(void)
{
	char dir[192];
	snprintf(dir, sizeof dir, "%s/lifecycle-e005-XXXXXX", tmp_root());
	if(!mkdtemp(dir))
	{
		printf("mkdtemp failed\n");
		return 1;
	}
	char path[512] = {0};

	/* Normal journal: ratchet chain file with a few records analyzes cleanly. */
	snprintf(path, sizeof path, "%s/normal.chainfile", dir);
	{
		const char *err = NULL;
		uint8_t model[32] = {0};
		for(int i = 0; i < 32; ++i)
			model[i] = (uint8_t)i;
		pchie_ratchet_genesis gen = {0};
		pchie_ratchet_genesis_init(&gen);
		memcpy(gen.weights_sha256, model, 32);
		gen.weights_len = 32;
		gen.run_id = "e005-run";
		gen.harness_version = PCHIE_HARNESS_VERSION_STR;
		pchie_hash_chain chain = {0};
		bool ok = pchie_chain_init_ratchet(&chain, &gen, &err);
		pchie_ratchet_file_writer w = {0};
		ok = ok && pchie_ratchet_file_writer_open(&w, path, &chain, &err);
		for(int i = 0; ok && i < 3; ++i)
		{
			uint8_t payload[4] = {(uint8_t)i, 0xAA, 0xBB, 0xCC};
			pchie_chain_record rec = {PCHIE_REC_MODEL, payload, 4};
			ok = pchie_ratchet_file_writer_append(&w, &rec, &err);
		}
		pchie_ratchet_file_writer_close(&w);
		pchie_chain_destroy(&chain);
		check(ok, "fixture journal built");
		const char *aerr = NULL;
		pchie_journal_analysis out = {0};
		check(analyze(path, &aerr, &out) && out.ok, "normal journal analyzes cleanly");
	}

	/* Line length cap. */
	snprintf(path, sizeof path, "%s/longline.chainfile", dir);
	write_repeat(path, 'a', (size_t)PCHIE_RECEIPT_JOURNAL_MAX_LINE_BYTES + 64);
	{
		const char *aerr = NULL;
		pchie_journal_analysis out = {0};
		check(!analyze(path, &aerr, &out) && !out.ok && aerr && strstr(aerr, "MAX_LINE_BYTES") != NULL,
			  "line over PCHIE_RECEIPT_JOURNAL_MAX_LINE_BYTES refused with the cap named");
	}

	/* Line count cap. */
	snprintf(path, sizeof path, "%s/manylines.chainfile", dir);
	{
		FILE *f = fopen(path, "wb");
		for(int i = 0; i < PCHIE_RECEIPT_JOURNAL_MAX_LINES + 5; ++i)
			fputs("x\n", f);
		fclose(f);
		const char *aerr = NULL;
		pchie_journal_analysis out = {0};
		check(!analyze(path, &aerr, &out) && !out.ok && aerr && strstr(aerr, "MAX_LINES") != NULL,
			  "journal over PCHIE_RECEIPT_JOURNAL_MAX_LINES refused with the cap named");
	}

	/* Total bytes cap: lines just under the line cap, summing past the total. */
	snprintf(path, sizeof path, "%s/big.chainfile", dir);
	{
		char chunk[8001] = {0};
		memset(chunk, 'b', 8000);
		chunk[8000] = '\n';
		FILE *f = fopen(path, "wb");
		int lines = (int)(PCHIE_RECEIPT_JOURNAL_MAX_BYTES / 8001) + 2;
		for(int i = 0; i < lines; ++i)
			fwrite(chunk, 1, 8001, f);
		fclose(f);
		const char *aerr = NULL;
		pchie_journal_analysis out = {0};
		check(!analyze(path, &aerr, &out) && !out.ok && aerr && strstr(aerr, "MAX_BYTES") != NULL,
			  "journal over PCHIE_RECEIPT_JOURNAL_MAX_BYTES refused with the cap named");
	}

	printf("test_fix_lifecycle_e005: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
