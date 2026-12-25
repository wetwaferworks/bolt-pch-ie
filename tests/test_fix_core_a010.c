/* A-010 fixture: mj_quote must refuse a len whose escaped size would
 * overflow size_t, returning NULL without touching the input buffer. */
#include "pchie_c/minijson.h"
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>

static int g_fail = 0;
static void check(bool ok, const char *what)
{
	printf("[FIX-A010] %-60s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

int main(void)
{
	const char *s = "short";
	size_t out_len = 12345;
	char *q = mj_quote(s, SIZE_MAX / 6 + 1, &out_len);
	check(q == NULL, "len == SIZE_MAX/6 + 1 returns NULL");
	q = mj_quote(s, 5, &out_len);
	check(q != NULL && out_len == 7, "ordinary quote still works");
	free(q);
	printf("[FIX-A010] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
