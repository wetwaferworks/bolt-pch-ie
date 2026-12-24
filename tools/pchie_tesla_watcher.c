#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
/* Bolt PCHIE (C port) - TESLA-manner stream watcher. Port of tools/pchie_tesla_watcher.cpp (7227c05).
 * Usage: pchie_tesla_watcher <stream.txt>
 * Exit 0 only when the stream is authentic, every step 0..last is released, and there are no flags.
 * Exit 1 for a stream that does not verify, 2 for a file that cannot be read as a stream.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/tesla_watcher.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "pchie_c/posix_compat.h"

static const unsigned long long kMaxStreamBytes = 64ull << 20;
static const size_t kMaxLineBytes = 4096;

static int fail_open(const char *path)
{
	fprintf(stderr, "cannot open %s\n", path);
	return 2;
}
static bool parse_u32_digits(const char *v, uint32_t *out)
{
	if(!v || !*v || strlen(v) > 9) return false;
	for(const char *p = v; *p; ++p)
		if(*p < '0' || *p > '9') return false;
	*out = (uint32_t)strtoul(v, NULL, 10);
	return true;
}

static int run(int argc, char **argv)
{
	if(argc != 2)
	{
		fprintf(stderr, "usage: pchie_tesla_watcher <stream.txt>\n");
		return 2;
	}
	struct stat st;
	if(stat(argv[1], &st) != 0) return fail_open(argv[1]);
	if((unsigned long long)st.st_size > kMaxStreamBytes)
	{
		fprintf(stderr, "stream file is too large (%llu bytes)\n", (unsigned long long)st.st_size);
		return 2;
	}
	FILE *in = fopen(argv[1], "rb");
	if(!in) return fail_open(argv[1]);
	char *line = NULL;
	size_t cap = 0;
	ssize_t n = getline(&line, &cap, in);
	if(n < 0)
	{
		fclose(in);
		free(line);
		fprintf(stderr, "not a TESLA stream file\n");
		return 2;
	}
	if(n > 0 && line[n - 1] == '\n') line[--n] = 0;
	if(n > 0 && line[n - 1] == '\r') line[--n] = 0;
	if(strcmp(line, "pchie.tesla.v1.stream") != 0)
	{
		fclose(in);
		free(line);
		fprintf(stderr, "not a TESLA stream file\n");
		return 2;
	}
	char *commitment_hex = NULL, *i_line = NULL, *d_line = NULL;
	size_t c1 = 0, c2 = 0, c3 = 0;
	if(getline(&commitment_hex, &c1, in) < 0 || getline(&i_line, &c2, in) < 0 || getline(&d_line, &c3, in) < 0)
	{
		fclose(in);
		free(line);
		free(commitment_hex);
		free(i_line);
		free(d_line);
		fprintf(stderr, "missing stream header\n");
		return 2;
	}
	/* strip helpers inline */
#define STRIP(s)                                                                                                       \
	do                                                                                                                 \
	{                                                                                                                  \
		size_t L = strlen(s);                                                                                          \
		if(L && s[L - 1] == '\n') s[--L] = 0;                                                                          \
		if(L && s[L - 1] == '\r') s[--L] = 0;                                                                          \
	} while(0)
	STRIP(commitment_hex);
	STRIP(i_line);
	STRIP(d_line);
	if(strncmp(commitment_hex, "commitment=", 11) != 0 || strncmp(i_line, "I=", 2) != 0 ||
	   strncmp(d_line, "d=", 2) != 0)
	{
		fclose(in);
		free(line);
		free(commitment_hex);
		free(i_line);
		free(d_line);
		fprintf(stderr, "bad stream header\n");
		return 2;
	}
	pchie_tesla_schedule sch = pchie_tesla_schedule_default();
	if(!parse_u32_digits(i_line + 2, &sch.I) || !parse_u32_digits(d_line + 2, &sch.d))
	{
		fclose(in);
		free(line);
		free(commitment_hex);
		free(i_line);
		free(d_line);
		fprintf(stderr, "bad stream header\n");
		return 2;
	}
	uint8_t commitment[32];
	size_t cn = 0;
	const char *err = "";
	if(!pchie_tesla_unhex(commitment_hex + 11, commitment, 32, &cn, &err) || cn != 32)
	{
		fclose(in);
		free(line);
		free(commitment_hex);
		free(i_line);
		free(d_line);
		fprintf(stderr, "malformed stream: %s\n", err && err[0] ? err : "bad commitment");
		return 2;
	}
	pchie_tesla_watcher w;
	pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
	if(!pchie_tesla_watcher_init(&w, commitment, 32, sch, lim, &err))
	{
		fclose(in);
		free(line);
		free(commitment_hex);
		free(i_line);
		free(d_line);
		fprintf(stderr, "malformed stream: %s\n", err && err[0] ? err : "init");
		return 2;
	}
	int rc = 0;
	while((n = getline(&line, &cap, in)) >= 0)
	{
		if((size_t)n > kMaxLineBytes)
		{
			fprintf(stderr, "stream line is too long\n");
			rc = 2;
			break;
		}
		if(n > 0 && line[n - 1] == '\n') line[--n] = 0;
		if(n > 0 && line[n - 1] == '\r') line[--n] = 0;
		if(!line[0] || line[0] == '#') continue;
		if(!strcmp(line, "end-steps"))
			pchie_tesla_watcher_note_end_of_steps(&w);
		else if(!strncmp(line, "step|", 5))
		{
			pchie_tesla_step p;
			if(!pchie_tesla_parse_step_line(line, &p, &err))
			{
				fprintf(stderr, "malformed stream: %s\n", err && err[0] ? err : "step");
				rc = 2;
				break;
			}
			pchie_tesla_watcher_accept_step(&w, &p);
		}
		else if(!strncmp(line, "disclose|", 9))
		{
			pchie_tesla_disclosure d;
			if(!pchie_tesla_parse_disclose_line(line, &d, &err))
			{
				fprintf(stderr, "malformed stream: %s\n", err && err[0] ? err : "disclose");
				rc = 2;
				break;
			}
			pchie_tesla_watcher_accept_disclosure(&w, &d);
		}
		else
		{
			fprintf(stderr, "unknown stream line: %s\n", line);
			rc = 2;
			break;
		}
	}
	fclose(in);
	free(line);
	if(rc)
	{
		pchie_tesla_watcher_free(&w);
		free(commitment_hex);
		free(i_line);
		free(d_line);
		return rc;
	}
	pchie_tesla_watch_result r;
	pchie_tesla_watch_result_init(&r);
	(void)pchie_tesla_watcher_finish(&w, &r);
	printf("TESLA watcher\n");
	printf("commitment=%s\n", commitment_hex + 11);
	printf("I=%u d=%u\n", sch.I, sch.d);
	char fail[32];
	if(r.failed_at == ~0ull)
		snprintf(fail, sizeof fail, "none");
	else
		snprintf(fail, sizeof fail, "%llu", (unsigned long long)r.failed_at);
	printf("released=%zu gaps=%llu flags=%zu failed_at=%s\n", r.n_released, (unsigned long long)r.gap_count, r.n_flags,
		   fail);
	for(size_t i = 0; i < r.n_flags; ++i)
		printf("  flag %s step=%llu interval=%u\n", pchie_tesla_flag_name(r.flags[i].flag),
			   (unsigned long long)r.flags[i].step_index, r.flags[i].interval_index);
	printf("authentic=%s all_verified=%s\n", r.authentic ? "PASS" : "FAIL", r.all_verified ? "PASS" : "FAIL");
	const int out = (r.all_verified && r.authentic) ? 0 : 1;
	pchie_tesla_watch_result_free(&r);
	pchie_tesla_watcher_free(&w);
	free(commitment_hex);
	free(i_line);
	free(d_line);
	return out;
}

int main(int argc, char **argv) { return run(argc, argv); }
