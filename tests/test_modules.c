
/* Tests for modules that had no dedicated test: anchor_cli, harness_core, skill_checks,
 * hemi_driver, neml_io, research_layers, research_map, the ternary converter helpers,
 * ternary SIMD dots, and research SIMD kernels.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/harness.h"
#include "pchie_c/game_plug.h"
#include "pchie_c/hemi_driver.h"
#include "pchie_c/neml.h"
#include "pchie_c/research.h"
#include "pchie_c/ternary.h"
#include "pchie_c/ternary_research.h"
#include "../src/ternary/pchie_ternary_convert_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#ifdef _WIN32
#include <windows.h>
#endif

static int g_fail = 0;
static void check(int ok, const char *what)
{
	printf("[MODULES] %-78s %s\n", what, ok ? "PASS" : "FAIL");
	if(!ok) ++g_fail;
}

static int run_anchor(const char *exe, const char *args)
{
	char cmd[2600];
#ifdef _WIN32
	snprintf(cmd, sizeof cmd, "cmd /c \"\"%s\" %s > NUL 2>&1\"", exe, args);
#else
	snprintf(cmd, sizeof cmd, "'%s' %s > /dev/null 2>&1", exe, args);
#endif
	const int rc = system(cmd);
#ifndef _WIN32
	if(rc != -1 && WIFEXITED(rc)) return WEXITSTATUS(rc);
#endif
	return rc;
}

static const char *anchor_beside(const char *self, char *buf, size_t n)
{
	const char *slash = strrchr(self, '/');
#ifdef _WIN32
	const char *back = strrchr(self, '\\');
	if(back && (!slash || back > slash)) slash = back;
#endif
	const char *names[] = {"pchie_anchor", "pchie_anchor.exe"};
	for(int i = 0; i < 2; ++i)
	{
		if(slash) snprintf(buf, n, "%.*s/%s", (int)(slash - self), self, names[i]);
		else snprintf(buf, n, "%s", names[i]);
		FILE *f = fopen(buf, "rb");
		if(f) { fclose(f); return buf; }
	}
	return "";
}

int main(int argc, char **argv)
{
	char anchor_buf[1200];
	const char *anchor = argc > 1 ? argv[1] : anchor_beside(argv[0], anchor_buf, sizeof anchor_buf);
	if(anchor[0])
	{
		const int rc = run_anchor(anchor, "");
		check(rc == 2, "anchor_cli: no command prints usage and exits 2");
		const int bad = run_anchor(anchor, "not-a-command");
		check(bad != 0, "anchor_cli: an unknown command is refused");
	}
	else check(false, "anchor_cli: the anchor program path was given");

	{
		char hex[8];
		const uint8_t b[] = {0x0a, 0xff};
		pchie_hex_lower(b, 2, hex);
		check(strcmp(hex, "0aff") == 0, "harness_core: bytes become lowercase hex");
		char digest[65];
		pchie_sha256_hex("abc", 3, digest);
		check(strcmp(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
			  "harness_core: SHA-256 hex of abc matches the known digest");
		pchie_buf esc;
		pchie_buf_init(&esc);
		check(pchie_json_escape(&esc, "a\"b", 3) && strstr(pchie_buf_cstr(&esc), "\\\"") != NULL,
			  "harness_core: a quote is escaped in JSON");
		pchie_buf_free(&esc);
		pchie_transcript tr;
		pchie_transcript_init(&tr);
		check(pchie_transcript_add_str(&tr, PCHIE_EV_NOTE, 1, "hello"), "harness_core: a transcript accepts an event");
		pchie_buf canon;
		pchie_buf_init(&canon);
		check(pchie_transcript_canonical(&tr, &canon) && pchie_buf_cstr(&canon) && strstr(pchie_buf_cstr(&canon), "hello"),
			  "harness_core: the canonical transcript contains the event text");
		pchie_buf_free(&canon);
		pchie_transcript_free(&tr);
	}

	{
		pchie_skill_suite s;
		pchie_skill_suite_init(&s);
		check(strcmp(s.ids[0], "opp_north") == 0 && strcmp(s.targets[0], "south") == 0,
			  "skill_checks: the first compass sample asks for the opposite of north");
		check(s.tasks[0].name && strcmp(s.tasks[0].name, "compass") == 0, "skill_checks: the first task is compass");
	}

	{
		pchie_hemi_options o;
		memset(&o, 0xff, sizeof o);
		pchie_hemi_options_default(&o);
		check(o.tail_from == 38 && o.train_mazes == 6 && o.holdout_mazes == 10 && o.size == 7 && o.seed == 1 &&
				  !o.save_model && o.cmd && o.cmd[0] == 0,
			  "hemi_driver: default options match the documented defaults");
	}

	{
		check(pchie_neml_type_name(0) != NULL && pchie_neml_dir_name(0) != NULL,
			  "neml_io: event type and direction names are available");
		pchie_neml_ring ring;
		pchie_neml_ring_clear(&ring);
		check(pchie_neml_ring_total(&ring) == 0, "neml_io: a cleared ring is empty");
		uint8_t bytes[PCHIE_NEML_RING_BYTES];
		pchie_neml_ring_bytes(&ring, bytes);
		pchie_neml_ring again;
		check(pchie_neml_ring_parse(&again, bytes, sizeof bytes) && pchie_neml_ring_total(&again) == 0,
			  "neml_io: an empty ring round-trips through its bytes");
	}

	{
		char hx[65];
		pchie_rule_step_sha256(hx);
		check(strlen(hx) == 64, "research_layers: the rule step has a SHA-256 digest");
		pchie_run_trace tr;
		memset(&tr, 0, sizeof tr);
		pchie_lessons lessons;
		memset(&lessons, 0, sizeof lessons);
		check(pchie_reflect(&tr, &lessons), "research_layers: reflecting on an empty trace succeeds");
		pchie_lessons_free(&lessons);
		pchie_run_trace_free(&tr);
	}

	{
		pchie_kmap m;
		pchie_kmap_init(&m, sizeof(int));
		bool created = false;
		const ptrdiff_t a = pchie_kmap_upsert(&m, 1, 2, &created);
		check(a >= 0 && created, "research_map: a new key is inserted");
		created = true;
		const ptrdiff_t b = pchie_kmap_upsert(&m, 1, 2, &created);
		check(b == a && !created, "research_map: the same key is found, not inserted again");
		check(pchie_kmap_find(&m, 1, 2) == a && pchie_kmap_find(&m, 9, 9) == -1,
			  "research_map: find returns the stored key and -1 when absent");
		pchie_kmap_free(&m);
		pchie_expmap em;
		pchie_expmap_init(&em);
		check(pchie_expmap_ok(&em), "research_map: a new exploration map is usable");
		pchie_expmap_sense(&em, 0, 0, 0x0f);
		pchie_expmap_free(&em);
	}

	{
		uint64_t out = 0;
		check(ternary_multiply_overflows(3, 4, &out) == 0 && out == 12, "convert util: a small product does not overflow");
		check(ternary_multiply_overflows(UINT64_MAX, 2, &out) != 0, "convert util: a product past 64 bits is reported");
		check(ternary_pick_thread_count(0, 10) >= 1, "convert util: a thread count is chosen");
		char *dup = ternary_duplicate_string("abcd", 4);
		check(dup && strcmp(dup, "abcd") == 0, "convert util: a string is duplicated");
		free(dup);
		FILE *w = ternary_open_file_write_new("convert-util.bin");
		check(w != NULL, "convert util: a new file can be created");
		if(w)
		{
			fwrite("xyz", 1, 3, w);
			fclose(w);
		}
		FILE *r = ternary_open_file_read_only("convert-util.bin");
		check(r && ternary_file_length(r) == 3, "convert util: the file length is read");
		if(r) fclose(r);
		FILE *again = ternary_open_file_write_new("convert-util.bin");
		check(again == NULL, "convert util: creating an existing file is refused");
		if(again) fclose(again);
		remove("convert-util.bin");
	}

	{
		float W[256];
		float x[128]; for(int i = 0; i < 128; ++i) x[i] = (float)((i % 5) - 2) * 0.25f;
		for(int i = 0; i < 256; ++i) W[i] = (float)((i % 3) - 1);
		pt_tensor t;
		pt_tensor_init(&t);
		const pt_status qs = pt_quantize_absmean(W, 2, 128, PT_PER_TENSOR, PT_I2, &t, NULL);
		pt_act_row act;
		pt_act_init(&act);
		const pt_status as = pt_quantize_activations(x, 128, &act);
		check(qs == PT_OK && as == PT_OK, "ternary_simd: a small tensor and activations quantize");
		if(qs == PT_OK && as == PT_OK)
		{
			pt_view v;
			memset(&v, 0, sizeof v);
			/* The public dot uses the SIMD path when the CPU has it, and the reference is scalar. */
			pt_view view; pt_view_of(&t, &view); const float ref = pt_dot_row_reference(&view, 0, &act);
			const float got = pt_dot_row(&view, 0, &act, (pt_tier)0);
			check(ref == got, "ternary_simd: the dispatched row dot matches the scalar reference");
			(void)v;
		}
		pt_act_free(&act);
		pt_tensor_free(&t);
	}

	{
		check(ptr_kernel_name(0) != NULL, "ternary_research_simd: kernel names are available");
		float W[256];
		float xr[128]; for(int i = 0; i < 128; ++i) xr[i] = (float)((i % 5) - 2) * 0.25f; 
		for(int i = 0; i < 256; ++i) W[i] = (float)((i % 3) - 1);
		pt_tensor t;
		pt_tensor_init(&t);
		if(pt_quantize_absmean(W, 2, 128, PT_PER_TENSOR, PT_I2, &t, NULL) == PT_OK)
		{
			pt_act_row act;
			pt_act_init(&act);
			if(pt_quantize_activations(xr, 128, &act) == PT_OK)
			{
				pt_view view2; pt_view_of(&t, &view2); float y0[2] = {0}, y1[2] = {0};
				const pt_status s0 = ptr_matvec_i2(&view2, &act, (ptr_kernel)0, y0, 2);
				ptr_kernel k1 = (ptr_kernel)1;
				if(!ptr_kernel_available(k1)) k1 = (ptr_kernel)0;
				const pt_status s1 = ptr_matvec_i2(&view2, &act, k1, y1, 2);
				check(s0 == PT_OK && s1 == PT_OK && memcmp(y0, y1, sizeof y0) == 0,
					  "ternary_research_simd: scalar and SIMD kernels agree when SIMD is available");
			}
			pt_act_free(&act);
		}
		pt_tensor_free(&t);
	}

	printf("[MODULES] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
