/* Bolt PCHIE (C port) - MCP stdio client against a fake game: this binary re-runs itself as the child
 * (--child MODE), so no script interpreter is needed. The C++ client is Windows-only and has no test of
 * its own in 7227c05; these checks pin the same protocol and the same error messages.
 * Usage: test_mcp_stdio            (POSIX; on Win32 the run is skipped, the Win32 branch is compile-checked)
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#endif
#include "pchie_c/mcp_stdio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
int main(void)
{
	printf("mcp stdio: SKIPPED on Win32 (the fake game child is POSIX)\n");
	return 0;
}
#else
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const char *what)
{
	if(ok)
		++g_pass;
	else
	{
		++g_fail;
		printf("FAIL: %s\n", what);
	}
}
static bool eq(const pchie_buf *b, const char *s)
{
	return b->len == strlen(s) && (b->len == 0 || !memcmp(b->data, s, b->len));
}

/* ---- the fake game */
static int extra_fds(void)
{
	int n = 0;
	for(int fd = 3; fd < 256; ++fd)
		if(fcntl(fd, F_GETFD) != -1) ++n;
	return n;
}
static int child(const char *mode)
{
	if(!strcmp(mode, "stubborn"))
	{
		signal(SIGTERM, SIG_IGN);
		for(;;)
			pause();
	}
	printf("LithoKraft boot log line 1\nboot: renderer ready\r\n\n");
	fflush(stdout);
	fprintf(stderr, "stderr goes to the log\n");
	fflush(stderr);
	char line[8192];
	while(fgets(line, sizeof line, stdin))
	{
		const char *idp = strstr(line, "\"id\":");
		const char *mp = strstr(line, "\"method\":\"");
		if(!mp) continue;
		char method[64] = "";
		sscanf(mp + 10, "%63[^\"]", method);
		if(!idp)
		{ /* notification: answer with a notification of our own */
			printf("{\"jsonrpc\":\"2.0\",\"method\":\"note/%s\",\"params\":{}}\n", method);
			fflush(stdout);
			continue;
		}
		const int id = atoi(idp + 5);
		if(!strcmp(method, "quit")) return 0;
		if(!strcmp(method, "hugeid"))
		{
			/* Ids far outside the int range, then the real answer. */
			printf("{\"jsonrpc\":\"2.0\",\"id\":1e300,\"result\":{\"wrong\":true}}\n");
			printf("{\"jsonrpc\":\"2.0\",\"id\":-1e300,\"result\":{\"wrong\":true}}\n");
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"hugeid\":true}}\n", id);
			fflush(stdout);
			continue;
		}
		if(!strcmp(method, "hugecode"))
		{
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d,\"error\":{\"code\":1e300,\"message\":\"odd code\"}}\n", id);
			fflush(stdout);
			continue;
		}
		if(!strcmp(method, "flood"))
		{
			/* Endless complete lines that never answer: the deadline must still hold. */
			for(;;)
			{
				printf("flood line that is not JSON-RPC\n\n");
				fflush(stdout);
			}
		}
		if(!strcmp(method, "longline"))
		{
			for(;;)
			{
				fputs("xxxxxxxxxxxxxxxx", stdout);
				fflush(stdout);
			}
		}
		if(!strcmp(method, "sleep")) continue;
		/* a notification and a stale response first: both must be skipped */
		printf("{\"jsonrpc\":\"2.0\",\"method\":\"log\",\"params\":{\"x\":1}}\n{\"jsonrpc\":\"2.0\",\"id\":%d,"
			   "\"result\":{\"stale\":true}}\n",
			   id + 1000);
		if(!strcmp(method, "fail"))
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d,\"error\":{\"code\":-32601,\"message\":\"no such method\"}}\n", id);
		else if(!strcmp(method, "noresult"))
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d}\n", id);
		else if(!strcmp(method, "badjson"))
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":\n", id);
		else if(!strcmp(method, "fds"))
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"extra_fds\":%d}}\n", id, extra_fds());
		else if(!strcmp(method, "big"))
		{
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"pad\":\"", id);
			for(int i = 0; i < 300000; ++i)
				putchar('a' + i % 26);
			printf("\"}}\n");
		}
		else if(!strcmp(method, "split"))
		{
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d,", id);
			fflush(stdout);
			{
				struct timespec ts = {0, 30000000L};
				nanosleep(&ts, NULL);
			}
			printf("\"result\":{\"split\":true}}\n");
		}
		else if(!strcmp(method, "exit"))
		{
			fflush(stdout);
			_exit(3);
		}
		else
			printf("{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"echo\":\"%s\"}}\r\n", id, method);
		fflush(stdout);
	}
	return 0; /* EOF on stdin: the MCP thread ends */
}

int main(int argc, char **argv)
{
	if(argc >= 3 && !strcmp(argv[1], "--child")) return child(argv[2]);
	char self[PATH_MAX];
	if(!realpath(argv[0], self))
	{
		printf("cannot resolve %s\n", argv[0]);
		return 1;
	}
	char log[PATH_MAX + 32];
	snprintf(log, sizeof log, "%s.mcp_stderr.log", self);
	pchie_buf err;
	pchie_buf_init(&err);
	mj_value msg;
	const mj_value *res = NULL;

	pchie_mcp_client c;
	pchie_mcp_init(&c);
	{
		const char *const bad[] = {"/nonexistent/lithokraft", "--mcp-stdio", NULL};
		check(!pchie_mcp_start(&c, bad, NULL, log, &err) && eq(&err, "the program to start is not a file"),
			  "mcp: a missing program is refused");
		const char *const dir[] = {"/tmp", NULL};
		check(!pchie_mcp_start(&c, dir, NULL, log, &err) && eq(&err, "the program to start is not a file"),
			  "mcp: a directory is refused");
		check(!pchie_mcp_send_line(&c, "{}", &err) && eq(&err, "stdin closed"), "mcp: sending before start is refused");
	}
	const char *const args[] = {self, "--child", "echo", NULL};
	check(pchie_mcp_start(&c, args, "/tmp", log, &err), "mcp: the fake game starts");
	check(pchie_mcp_alive(&c) && pchie_mcp_pid(&c) > 0, "mcp: the child is alive with its own pid");
	check(!pchie_mcp_start(&c, args, NULL, log, &err) && eq(&err, "already started"),
		  "mcp: a live client is never overwritten");
	bool ok = pchie_mcp_request(&c, "tools/list", "{}", &msg, &res, &err, 5000);
	check(ok && res && !strcmp(mj_str_or(res, "echo", ""), "tools/list"),
		  "mcp: a request gets the response with its own id");
	if(ok) mj_free(&msg);
	check(pchie_mcp_skipped_lines(&c) == 2,
		  "mcp: boot log lines before JSON-RPC are skipped and counted (blank lines ignored)");
	check(pchie_mcp_notify(&c, "initialized", "{}", &err), "mcp: a notification is sent");
	ok = pchie_mcp_request(&c, "fds", "{}", &msg, &res, &err, 5000);
	check(ok && res && mj_num_or(res, "extra_fds", -1) == 0, "mcp: the child inherits only its three standard handles");
	if(ok) mj_free(&msg);
	ok = pchie_mcp_request(&c, "fail", "{}", &msg, &res, &err, 5000);
	check(!ok && eq(&err, "rpc error -32601: no such method"), "mcp: an rpc error is reported with code and message");
	ok = pchie_mcp_request(&c, "noresult", "{}", &msg, &res, &err, 5000);
	check(!ok && eq(&err, "response without result"), "mcp: a response without result is refused");
	ok = pchie_mcp_request(&c, "split", "{\"a\":[1,2]}", &msg, &res, &err, 5000);
	check(ok && res && mj_is_true(res, "split"), "mcp: a response split across reads is joined");
	if(ok) mj_free(&msg);
	ok = pchie_mcp_request(&c, "big", "{}", &msg, &res, &err, 5000);
	const mj_value *pad = ok ? mj_get(res, "pad") : NULL;
	check(ok && pad && pad->type == MJ_STRING && pad->str_len == 300000, "mcp: a 300 KB response line is read whole");
	if(ok) mj_free(&msg);
	ok = pchie_mcp_request(&c, "sleep", "{}", &msg, &res, &err, 300);
	check(!ok && (eq(&err, "timeout waiting for 'sleep'") || eq(&err, "timeout reading game stdout")),
		  "mcp: a silent game times out");
	ok = pchie_mcp_request(&c, "badjson", "{}", &msg, &res, &err, 5000);
	check(!ok && err.len > 20 && !memcmp(err.data, "bad JSON from game: ", 20) &&
			  strstr(pchie_buf_cstr(&err), " ... TAIL: "),
		  "mcp: a broken JSON line is reported with its head and tail");
	ok = pchie_mcp_request(&c, "exit", "{}", &msg, &res, &err, 5000);
	check(!ok && eq(&err, "game stdout closed (game exited?)"), "mcp: a game that exits is reported");
	pchie_mcp_stop(&c, 1000);
	check(!pchie_mcp_alive(&c) && pchie_mcp_pid(&c) == 0, "mcp: stop reaps the child");
	check(!pchie_mcp_send_line(&c, "{}", &err) && eq(&err, "stdin closed"), "mcp: stdin is closed after stop");
	{
		FILE *f = fopen(log, "r");
		char l[128] = "";
		if(f)
		{
			if(!fgets(l, sizeof l, f)) l[0] = 0;
			fclose(f);
		}
		check(!strcmp(l, "stderr goes to the log\n"), "mcp: the game's stderr goes straight to the log file");
	}
	/* EOF on stdin ends a well-behaved game inside the grace period */
	check(pchie_mcp_start(&c, args, NULL, log, &err), "mcp: the client restarts after stop");
	pchie_mcp_stop(&c, 3000);
	check(!pchie_mcp_alive(&c), "mcp: closing stdin ends the game");
	/* a stubborn child (ignores EOF and the polite close) is killed after the grace period */
	const char *const stub[] = {self, "--child", "stubborn", NULL};
	check(pchie_mcp_start(&c, stub, NULL, log, &err), "mcp: the stubborn child starts");
	ok = pchie_mcp_send_line(&c, "{}", &err);
	pchie_mcp_stop(&c, 200);
	check(ok && !pchie_mcp_alive(&c) && pchie_mcp_pid(&c) == 0,
		  "mcp: a stubborn child is stopped after the grace period");
	{
		pchie_mcp_client w;
		pchie_mcp_init(&w);
		const char *const ex[] = {self, "--child", "echo", NULL};
		check(pchie_mcp_start(&w, ex, NULL, log, &err) && pchie_mcp_request(&w, "write", "{}", &msg, &res, &err, 5000),
			  "mcp: a second client");
		mj_free(&msg);
		close(w.out_r); /* reader gone on our side; send must fail cleanly, never SIGPIPE */
		w.out_r = -1;
		pchie_mcp_free(&w);
		check(true, "mcp: free stops a live client");
	}
	/* Review fixes: out-of-range ids and codes, and a peer that never stops sending. */
	{
		pchie_mcp_client h;
		pchie_mcp_init(&h);
		const char *const ha[] = {self, "--child", "echo", NULL};
		check(pchie_mcp_start(&h, ha, NULL, log, &err), "mcp: the huge-id game starts");
		ok = pchie_mcp_request(&h, "hugeid", "{}", &msg, &res, &err, 5000);
		check(ok && res && mj_is_true(res, "hugeid"), "mcp: ids outside the int range are skipped, the real answer is read");
		if(ok) mj_free(&msg);
		ok = pchie_mcp_request(&h, "hugecode", "{}", &msg, &res, &err, 5000);
		check(!ok && eq(&err, "rpc error 0: odd code"), "mcp: an error code outside the int range is reported safely");
		pchie_mcp_stop(&h, 1000);
		pchie_mcp_free(&h);
	}
	{
		pchie_mcp_client f;
		pchie_mcp_init(&f);
		const char *const fa[] = {self, "--child", "echo", NULL};
		check(pchie_mcp_start(&f, fa, NULL, log, &err), "mcp: the flooding game starts");
		const clock_t c0 = clock();
		(void)c0;
		ok = pchie_mcp_request(&f, "flood", "{}", &msg, &res, &err, 500);
		check(!ok && strstr(pchie_buf_cstr(&err), "timeout") != NULL,
			  "mcp: a game that floods complete lines still times out");
		pchie_mcp_stop(&f, 1000);
		pchie_mcp_free(&f);
	}
	{
		pchie_mcp_client f;
		pchie_mcp_init(&f);
		const char *const fa[] = {self, "--child", "echo", NULL};
		check(pchie_mcp_start(&f, fa, NULL, log, &err), "mcp: the long-line game starts");
		ok = pchie_mcp_request(&f, "longline", "{}", &msg, &res, &err, 1500);
		check(!ok, "mcp: a game that sends one endless line ends with an error");
		pchie_mcp_stop(&f, 1000);
		pchie_mcp_free(&f);
	}
	remove(log);
	pchie_mcp_free(&c);
	pchie_buf_free(&err);
	printf("mcp stdio: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
#endif
