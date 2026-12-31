
/* Real-engine check: a reply reused from the twin cache must match an uncached reply.
 * Skips cleanly when the engine, checkpoint or pack is not present.
 * Paths can be overridden with PCHIE_GLIMMER_ENGINE, PCHIE_GLIMMER_CKPT and PCHIE_GLIMMER_PACK.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/glimmer_process.h"
#include "pchie_c/metacognate.h"
#include "pchie_c/pillars.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *pick(const char *env, const char *fallback)
{
	const char *v = getenv(env);
	return v && *v ? v : fallback;
}

static bool exists(const char *path)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	fclose(f);
	return true;
}

static void put_u32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

int main(void)
{
	const char *engine = pick("PCHIE_GLIMMER_ENGINE",
							  "D:/scratch/data-tensorpets-eval-2026-12-06/runs-20261206-235326/bin/nq2_glimmer_infer.exe");
	const char *ckpt = pick("PCHIE_GLIMMER_CKPT", "D:/models/muse-glimmer-30b-bf16/original");
	const char *pack = pick("PCHIE_GLIMMER_PACK",
							"D:/scratch/sync-check-2026-12-05/bolt-pch-ie/1/t1/glimmer30b-u8.nq2");
	if(!exists(engine) || !exists(pack))
	{
		printf("[ENGINE-CACHE] SKIP engine or pack not present\n");
		return 0;
	}
	pchie_glimmer_process left, right;
	pchie_err err = {0};
	if(!pchie_glimmer_process_init(&left, engine, ckpt, NULL, "left", 4, 8, 4, &err) ||
	   !pchie_glimmer_process_init(&right, engine, ckpt, NULL, "right", 4, 8, 4, &err))
	{
		printf("[ENGINE-CACHE] SKIP could not set up the engine adapter: %s\n", err.msg);
		return 0;
	}
	pchie_rec_interpreter li = pchie_glimmer_process_interpreter(&left);
	pchie_rec_interpreter ri = pchie_glimmer_process_interpreter(&right);
	if(!li.ops->load_pack || !li.ops->load_pack(li.self, pack, &err) || !ri.ops->load_pack(ri.self, pack, &err))
	{
		printf("[ENGINE-CACHE] SKIP pack could not be bound: %s\n", err.msg);
		pchie_glimmer_process_free(&left);
		pchie_glimmer_process_free(&right);
		return 0;
	}
	const char *text = "user: Say hello in one word.";
	uint8_t sample[128];
	const uint32_t kl = 1, vl = (uint32_t)strlen(text);
	put_u32(sample, kl);
	sample[4] = 'k';
	put_u32(sample + 5, vl);
	memcpy(sample + 9, text, vl);
	const size_t slen = 9 + vl;
	pchie_rec_reading a, b;
	pchie_rec_reading_init(&a);
	pchie_rec_reading_init(&b);
	right.twin = &left;
	const bool ok1 = li.ops->interpret_sample(li.self, PCHIE_PILLAR_MEMORY, sample, slen, &a, &err);
	const bool ok2 = ri.ops->interpret_sample(ri.self, PCHIE_PILLAR_MEMORY, sample, slen, &b, &err);
	const char *ta = pchie_buf_cstr(&a.text);
	const char *tb = pchie_buf_cstr(&b.text);
	int fail = 0;
	if(!ok1 || !ok2 || !ta || !tb)
	{
		printf("[ENGINE-CACHE] FAIL engine run failed: %s\n", err.msg);
		fail = 1;
	}
	else
	{
		const bool same = strcmp(ta, tb) == 0;
		printf("[ENGINE-CACHE] uncached reply: %s\n", ta);
		printf("[ENGINE-CACHE] cached reply: %s\n", tb);
		printf("[ENGINE-CACHE] cached reading reused=%d\n", right.last_reused ? 1 : 0);
		if(!same || !right.last_reused)
		{
			printf("[ENGINE-CACHE] FAIL cached and uncached replies differ or the cache was not used\n");
			fail = 1;
		}
		else printf("[ENGINE-CACHE] PASS cached reply matches the uncached reply\n");
	}
	pchie_rec_reading_free(&a);
	pchie_rec_reading_free(&b);
	pchie_glimmer_process_free(&left);
	pchie_glimmer_process_free(&right);
	return fail;
}
