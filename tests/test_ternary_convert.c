/* Bolt PCHIE (C port) - tests for the ternary converter modules that had no automated test of their own:
 * the I2 row packing and PTN1 serializer (pchie_ternary_convert.c), the safetensors and GGUF readers
 * (pchie_safetensors_json.c, pchie_gguf_reader.c), and the serial job dispatcher (dispatch.c).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie/pchie_ternary_convert.h"
#include "pchie_c/dispatch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(int ok, const char *what)
{
	printf("[TERNARY-CONVERT] %-80s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

static void pack_tests(void)
{
	int8_t codes[256], back[256];
	for(int i = 0; i < 256; ++i)
		codes[i] = (int8_t)((i % 3) - 1);
	const uint64_t bytes = ternary_i2_row_bytes(256);
	uint8_t *packed = calloc(1, (size_t)bytes);
	check(packed && ternary_pack_row_i2(codes, 256, packed) == TERNARY_CONVERT_OK, "I2: a row of 256 ternary codes packs");
	check(packed && ternary_unpack_row_i2(packed, 256, back) == TERNARY_CONVERT_OK && memcmp(codes, back, 256) == 0,
		  "I2: unpacking gives back the same codes");
	int8_t bad[128];
	memset(bad, 0, sizeof bad);
	bad[5] = 2;
	check(ternary_pack_row_i2(bad, 128, packed) != TERNARY_CONVERT_OK, "I2: a code outside {-1, 0, 1} is refused");
	check(ternary_pack_row_i2(codes, 100, packed) != TERNARY_CONVERT_OK, "I2: a row that is not a multiple of 128 is refused");
	free(packed);
}

static void reader_tests(void)
{
	ternary_source_file f;
	char err[TERNARY_CONVERT_ERROR_CAPACITY];
	memset(&f, 0, sizeof f);
	const char *json = "{\"w\":{\"dtype\":\"F32\",\"shape\":[2,128],\"data_offsets\":[0,1024]}}";
	const uint64_t hl = strlen(json);
	int rc = ternary_parse_safetensors_header(json, hl, 8 + hl + 1024, "memory", &f, err, sizeof err);
	check(rc == 1 && f.tensor_count == 1, "safetensors: a well-formed header parses");
	if(rc == 1)
		check(strcmp(f.tensors[0].name, "w") == 0 && f.tensors[0].rows == 2 && f.tensors[0].columns == 128,
			  "safetensors: the tensor name and shape are read");
	ternary_source_file_clear(&f);

	memset(&f, 0, sizeof f);
	const char *over = "{\"w\":{\"dtype\":\"F32\",\"shape\":[2,128],\"data_offsets\":[0,4096]}}";
	rc = ternary_parse_safetensors_header(over, strlen(over), 8 + strlen(over) + 1024, "memory", &f, err, sizeof err);
	check(rc == 0, "safetensors: a tensor that runs past the end of the file is refused");
	ternary_source_file_clear(&f);

	memset(&f, 0, sizeof f);
	const char *overlap = "{\"a\":{\"dtype\":\"F32\",\"shape\":[1,128],\"data_offsets\":[0,512]},"
						  "\"b\":{\"dtype\":\"F32\",\"shape\":[1,128],\"data_offsets\":[256,768]}}";
	rc = ternary_parse_safetensors_header(overlap, strlen(overlap), 8 + strlen(overlap) + 768, "memory", &f, err, sizeof err);
	check(rc == 0, "safetensors: overlapping tensors are refused");
	ternary_source_file_clear(&f);

	memset(&f, 0, sizeof f);
	rc = ternary_parse_safetensors_header("{not json", 9, 100, "memory", &f, err, sizeof err);
	check(rc == 0, "safetensors: a malformed header is refused");
	ternary_source_file_clear(&f);

	memset(&f, 0, sizeof f);
	check(ternary_open_gguf("no-such-model.gguf", &f, err, sizeof err) == 0,
		  "gguf: a missing model file is refused");
	ternary_source_file_clear(&f);
	memset(&f, 0, sizeof f);
	check(ternary_open_source("no-such-model.safetensors", &f, err, sizeof err) == 0,
		  "source: a missing file is refused");
	ternary_source_file_clear(&f);
}

static int g_order[8];
static int g_seen = 0;
static bool record_index(void *ctx, int i)
{
	(void)ctx;
	if(g_seen < 8) g_order[g_seen++] = i;
	return true;
}
static bool fail_at_two(void *ctx, int i)
{
	(void)ctx;
	return i != 2;
}

static void dispatch_tests(void)
{
	pchie_dispatcher d = pchie_serial_dispatcher();
	g_seen = 0;
	check(pchie_dispatch(&d, 5, record_index, NULL) && g_seen == 5 && g_order[0] == 0 && g_order[4] == 4,
		  "dispatch: the serial dispatcher runs every index in order");
	check(!pchie_dispatch(&d, 5, fail_at_two, NULL), "dispatch: a failing job fails the phase");
	check(d.size && d.size(d.self) == 1, "dispatch: the serial dispatcher reports one worker");
}

int main(void)
{
	pack_tests();
	reader_tests();
	dispatch_tests();
	printf("[TERNARY-CONVERT] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
