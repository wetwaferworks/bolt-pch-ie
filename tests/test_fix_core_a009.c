/* A-009 fixture: a failed pchie_g4_tok_load must free its own allocations.
 * Loads a GGUF image whose bos id is out of range, then drops the tokenizer
 * WITHOUT pchie_g4_tok_free: under LeakSanitizer no block from the load may
 * be reported, and the tokenizer must already be back in its init state. */
#include "pchie_c/common.h"
#include "pchie_c/gemma4.h"
#include "pchie_c/gguf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[FIX-A009] %-60s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}
static pchie_bytes bytes_of(const char *s)
{
	pchie_bytes b = {(char *)s, strlen(s)};
	return b;
}

int main(void)
{
	static pchie_bytes toks[3];
	toks[0] = bytes_of("a");
	toks[1] = bytes_of("b");
	toks[2] = bytes_of("c");
	static pchie_bytes merges[1];
	merges[0] = bytes_of("a b");
	pchie_gguf_key keys[3] = {0};
	keys[0].key = bytes_of("tokenizer.ggml.tokens");
	keys[0].has_str_arr = true;
	keys[0].str_arr = toks;
	keys[0].n_str_arr = 3;
	keys[1].key = bytes_of("tokenizer.ggml.merges");
	keys[1].has_str_arr = true;
	keys[1].str_arr = merges;
	keys[1].n_str_arr = 1;
	keys[2].key = bytes_of("tokenizer.ggml.bos_token_id");
	keys[2].has_num = true;
	keys[2].num = 999.0; /* outside the 3-token vocabulary */
	pchie_gguf g = {0};
	g.keys = keys;
	g.n_keys = 3;
	pchie_g4_tokenizer *t = (pchie_g4_tokenizer *)malloc(sizeof *t);
	if(!t) return 1;
	pchie_g4_tok_init(t);
	pchie_err err = {0};
	check(!pchie_g4_tok_load(t, &g, &err), "load with out-of-range bos id fails");
	check(t->index.slots == NULL && t->merge_rank.slots == NULL && t->specials == NULL && t->special_mask == NULL,
		  "failed load left the tokenizer in its init state");
	/* Deliberately drop the tokenizer without pchie_g4_tok_free: any block
	 * the failed load still owned would now be unreachable and LSan-visible. */
	free(t);
	printf("[FIX-A009] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
