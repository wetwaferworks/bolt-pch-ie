/* Bolt PCHIE (C port) - a hemisphere interpreter backed by NTSE's Glimmer engine.
 * See glimmer_process.h for what it does and what it refuses.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/glimmer_process.h"
#include "pchie_c/nq2_stream.h"
#include "pchie_c/pillars.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* Glimmer's chat format (chat_template.jinja in the checkpoint folder):
 *   <|start|>ROLE<|message|>TEXT<|eot|> ... <|start|>assistant to=user<|message|>
 * Ending the prompt with "assistant to=user" asks for the user-facing reply directly,
 * so a short exchange does not spend minutes on the model's private reasoning channel. */
enum
{
	GL_BOS = 200000,
	GL_END_OF_TEXT = 200001,
	GL_EOM = 200007,
	GL_EOT = 200008,
	GL_START = 200022,
	GL_MESSAGE = 200023,
	GL_FIRST_SPECIAL = 200000
};

static double wall_seconds(void)
{ /* mingw lacks timespec_get (the test_minijson_limits.c idiom) */
#if defined(TIME_UTC)
	struct timespec ts;
	timespec_get(&ts, TIME_UTC);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#else
	return (double)clock() / (double)CLOCKS_PER_SEC;
#endif
}

/* Every engine call has one deadline and one output limit (Dec 30, 2026 review): a hung
 * engine is ended and reported instead of holding the conversation, and output past the
 * limit is an error, never a silent cut. PCHIE_GLIMMER_TIMEOUT_MS overrides the deadline. */
#define GL_TIMEOUT_MS_DEFAULT 600000u
#define GL_OUTPUT_MAX (64u * 1024u * 1024u)
#define GL_LINE_MAX (1024u * 1024u)
#define GL_STOP_GRACE_MS 5000u

static uint64_t gl_now_ms(void) { return (uint64_t)(wall_seconds() * 1000.0); }

static uint64_t gl_timeout_ms(void)
{
	const char *e = getenv("PCHIE_GLIMMER_TIMEOUT_MS");
	if(e && *e)
	{
		char *end = NULL;
		const unsigned long v = strtoul(e, &end, 10);
		if(end && !*end && v > 0 && v <= 86400000ul) return (uint64_t)v;
	}
	return GL_TIMEOUT_MS_DEFAULT;
}

/* Appends captured output unless it would pass the limit. */
static bool gl_keep(pchie_buf *out, const char *data, size_t n)
{
	if(out->len + n > GL_OUTPUT_MAX) return false;
	return pchie_buf_append(out, data, n);
}

/* ---- running a child process without a shell ---- */
#if defined(_WIN32)
/* Quote one argument by the rules CommandLineToArgvW and the C runtime use. */
static bool append_quoted(pchie_buf *cmd, const char *a)
{
	if(*a && !strpbrk(a, " \t\n\v\"")) return pchie_buf_append_str(cmd, a);
	if(!pchie_buf_append_str(cmd, "\"")) return false;
	for(const char *p = a;; ++p)
	{
		size_t slashes = 0;
		while(*p == '\\')
		{
			++p;
			++slashes;
		}
		if(!*p)
		{
			for(size_t i = 0; i < slashes * 2; ++i)
				if(!pchie_buf_append_str(cmd, "\\")) return false;
			break;
		}
		if(*p == '"')
		{
			for(size_t i = 0; i < slashes * 2 + 1; ++i)
				if(!pchie_buf_append_str(cmd, "\\")) return false;
		}
		else
		{
			for(size_t i = 0; i < slashes; ++i)
				if(!pchie_buf_append_str(cmd, "\\")) return false;
		}
		if(!pchie_buf_append(cmd, p, 1)) return false;
	}
	return pchie_buf_append_str(cmd, "\"");
}

int pchie_run_capture(const char *const *argv, pchie_buf *out, pchie_err *err)
{
	pchie_buf cmd;
	pchie_buf_init(&cmd);
	bool ok = true;
	for(size_t i = 0; argv[i] && ok; ++i)
	{
		if(i) ok = pchie_buf_append_str(&cmd, " ");
		if(ok) ok = append_quoted(&cmd, argv[i]);
	}
	if(!ok || !pchie_buf_cstr(&cmd))
	{
		pchie_buf_free(&cmd);
		if(err) pchie_err_set(err, "glimmer: out of memory building the command line");
		return -1;
	}
	SECURITY_ATTRIBUTES sa = {0};
	sa.nLength = sizeof sa;
	sa.bInheritHandle = TRUE;
	HANDLE rd = NULL, wr = NULL;
	if(!CreatePipe(&rd, &wr, &sa, 0))
	{
		pchie_buf_free(&cmd);
		if(err) pchie_err_set(err, "glimmer: could not create the output pipe");
		return -1;
	}
	SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
	STARTUPINFOA si = {0};
	si.cb = sizeof si;
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdOutput = wr;
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	PROCESS_INFORMATION pi = {0};
	const BOOL started = CreateProcessA(NULL, (char *)cmd.data, NULL, NULL, TRUE,
										BELOW_NORMAL_PRIORITY_CLASS | CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
	CloseHandle(wr);
	if(!started)
	{
		CloseHandle(rd);
		if(err) pchie_err_set(err, "glimmer: could not start %s (Windows error %lu)", argv[0], GetLastError());
		pchie_buf_free(&cmd);
		return -1;
	}
	const uint64_t deadline = gl_now_ms() + gl_timeout_ms();
	char chunk[4096];
	const char *why = NULL;
	bool eof = false;
	while(!eof && !why)
	{
		DWORD avail = 0;
		if(!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL))
		{
			eof = true; /* the engine closed its output */
			break;
		}
		if(avail == 0)
		{
			if(WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0)
			{
				/* Exited: take whatever is still buffered, then stop. */
				if(!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) || avail == 0) break;
			}
			else
			{
				if(gl_now_ms() >= deadline) why = "glimmer: the engine did not finish before the deadline";
				else Sleep(5);
				continue;
			}
		}
		DWORD got = 0;
		if(!ReadFile(rd, chunk, avail < sizeof chunk ? avail : (DWORD)sizeof chunk, &got, NULL) || got == 0) break;
		if(!gl_keep(out, chunk, got)) why = "glimmer: the engine output passed the size limit or ran out of memory";
	}
	if(why) TerminateProcess(pi.hProcess, 1);
	CloseHandle(rd);
	{
		/* The engine can close its output and keep running. Wait only until the
		 * deadline, then stop it. */
		const uint64_t now = gl_now_ms();
		const DWORD left = now >= deadline ? 0 : (DWORD)(deadline - now);
		if(WaitForSingleObject(pi.hProcess, left) != WAIT_OBJECT_0)
		{
			why = "glimmer: the engine did not finish before the deadline";
			TerminateProcess(pi.hProcess, 1);
			WaitForSingleObject(pi.hProcess, GL_STOP_GRACE_MS);
		}
	}
	DWORD code = 1;
	GetExitCodeProcess(pi.hProcess, &code);
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
	pchie_buf_free(&cmd);
	if(why)
	{
		if(err) pchie_err_set(err, "%s", why);
		return -1;
	}
	return (int)code;
}
#else
int pchie_run_capture(const char *const *argv, pchie_buf *out, pchie_err *err)
{
	int fds[2];
	if(pipe(fds) != 0)
	{
		if(err) pchie_err_set(err, "glimmer: could not create the output pipe");
		return -1;
	}
	const pid_t pid = fork();
	if(pid < 0)
	{
		close(fds[0]);
		close(fds[1]);
		if(err) pchie_err_set(err, "glimmer: could not start %s", argv[0]);
		return -1;
	}
	if(pid == 0)
	{
		dup2(fds[1], 1);
		close(fds[0]);
		close(fds[1]);
		if(setpriority(PRIO_PROCESS, 0, 10) != 0)
		{ /* best effort */
		}
		execv(argv[0], (char *const *)argv);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL, 0) | O_NONBLOCK);
	const uint64_t deadline = gl_now_ms() + gl_timeout_ms();
	char chunk[4096];
	const char *why = NULL;
	for(;;)
	{
		const uint64_t now = gl_now_ms();
		if(now >= deadline)
		{
			why = "glimmer: the engine did not finish before the deadline";
			break;
		}
		struct pollfd pf = {fds[0], POLLIN, 0};
		const uint64_t left = deadline - now;
		const int pr = poll(&pf, 1, left > 200 ? 200 : (int)left);
		if(pr < 0 && errno == EINTR) continue;
		if(pr <= 0) continue;
		const ssize_t got = read(fds[0], chunk, sizeof chunk);
		if(got == 0) break;
		if(got < 0)
		{
			if(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
			break;
		}
		if(!gl_keep(out, chunk, (size_t)got))
		{
			why = "glimmer: the engine output passed the size limit or ran out of memory";
			break;
		}
	}
	close(fds[0]);
	if(why) kill(pid, SIGKILL);
	int status = 0;
	bool reaped = false;
	if(!why)
	{
		/* The engine can close its output and keep running. Wait only until the
		 * deadline, then stop it, so the call cannot hang past the deadline. */
		for(;;)
		{
			const pid_t w = waitpid(pid, &status, WNOHANG);
			if(w == pid)
			{
				reaped = true;
				break;
			}
			if(w < 0 && errno != EINTR) return -1;
			if(gl_now_ms() >= deadline)
			{
				why = "glimmer: the engine did not finish before the deadline";
				kill(pid, SIGKILL);
				break;
			}
			const struct timespec pause = {0, 5 * 1000 * 1000};
			nanosleep(&pause, NULL);
		}
	}
	if(!reaped)
		while(waitpid(pid, &status, 0) < 0)
			if(errno != EINTR) return -1;
	if(why)
	{
		if(err) pchie_err_set(err, "%s", why);
		return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
#endif

/* ---- token ids ---- */
typedef struct
{
	int *v;
	size_t n, cap;
} id_list;

static bool ids_push(id_list *l, int id)
{
	if(l->n == l->cap)
	{
		const size_t nc = l->cap ? l->cap * 2 : PCHIE_GLIMMER_PROCESS_MIN_CAP;
		int *p = realloc(l->v, nc * sizeof *p);
		if(!p) return false;
		l->v = p;
		l->cap = nc;
	}
	l->v[l->n++] = id;
	return true;
}

/* Tokenize text with the engine's own tokenizer ("tokenize" mode), appending the ids
 * without the BOS the tokenizer adds. Any other special id in the result is refused:
 * pillar text is untrusted and must never become a control token. */
static bool tokenize_into(pchie_glimmer_process *g, const char *text, id_list *ids, pchie_err *err)
{
	const char *argv[] = {g->engine, "--ckpt", g->ckpt, "tokenize", text, NULL};
	pchie_buf out;
	pchie_buf_init(&out);
	const int rc = pchie_run_capture(argv, &out, err);
	const char *s = pchie_buf_cstr(&out);
	const char *line = s ? strstr(s, "\nids (") : NULL;
	if(rc != 0 || !line)
	{
		if(err && rc >= 0) pchie_err_set(err, "glimmer: tokenize failed (exit %d)", rc);
		pchie_buf_free(&out);
		return false;
	}
	const char *p = strchr(line, ':');
	bool ok = p != NULL, first = true;
	if(p) ++p;
	while(ok && p && *p && *p != '\n' && *p != '\r')
	{
		char *e = NULL;
		const long v = strtol(p, &e, 10);
		if(e == p) break;
		p = e;
		if(first && v == GL_BOS)
		{
			first = false;
			continue;
		}
		first = false;
		if(v >= GL_FIRST_SPECIAL)
		{
			if(err) pchie_err_set(err, "glimmer: refused, pillar text tokenized to a control token (%ld)", v);
			ok = false;
			break;
		}
		ok = ids_push(ids, (int)v);
	}
	pchie_buf_free(&out);
	return ok;
}

static bool push_turn(pchie_glimmer_process *g, id_list *ids, const char *role, const char *text, pchie_err *err)
{
	if(!ids_push(ids, GL_START) || !tokenize_into(g, role, ids, err) || !ids_push(ids, GL_MESSAGE)) return false;
	if(!tokenize_into(g, text, ids, err)) return false;
	return ids_push(ids, GL_EOT);
}

/* ---- the memory sample: u32be key length | key | u32be value length | value, repeated ---- */
typedef struct
{
	const char *val;
	uint32_t len;
} mem_entry;

static size_t parse_sample(const uint8_t *s, size_t len, mem_entry *out, size_t cap)
{
	size_t n = 0, i = 0;
	while(i + 4 <= len)
	{
		const uint32_t kl = (uint32_t)s[i] << 24 | (uint32_t)s[i + 1] << 16 | (uint32_t)s[i + 2] << 8 | s[i + 3];
		i += 4;
		if(kl > len - i) break;
		i += kl;
		if(i + 4 > len) break;
		const uint32_t vl = (uint32_t)s[i] << 24 | (uint32_t)s[i + 1] << 16 | (uint32_t)s[i + 2] << 8 | s[i + 3];
		i += 4;
		if(vl > len - i) break;
		if(n < cap)
		{
			out[n].val = (const char *)s + i;
			out[n].len = vl;
		}
		else
		{ /* keep the most recent cap entries */
			memmove(out, out + 1, (cap - 1) * sizeof *out);
			out[cap - 1].val = (const char *)s + i;
			out[cap - 1].len = vl;
		}
		if(n < cap) ++n;
		i += vl;
	}
	return n;
}

/* ---- interpreter ops ---- */
/* ---- the engine run: one-shot or resident ----
 * One-shot (resident = false): a fresh engine process per interpretation, as before.
 * Resident (the default for the pet): one engine process per bound pack, started on the
 * first interpretation and kept until the pack changes or the adapter is destroyed. It
 * keeps the model open, the GPU-resident weights loaded, and the last chat's keys and
 * values, so a reply does not pay for start-up or for re-reading a prompt prefix it has
 * already processed. The engine's reply is the same either way: greedy decoding, and the
 * cache only skips positions whose token ids match exactly (checked bit for bit). */
static int gl_build_argv(const pchie_glimmer_process *g, const char **argv, char *threads, char *gen, char *spec)
{
	int n = 0;
	snprintf(threads, 16, "%d", g->threads);
	snprintf(gen, 16, "%d", g->max_new);
	snprintf(spec, 16, "%d", g->spec);
	argv[n++] = g->engine;
	argv[n++] = "--ckpt";
	argv[n++] = g->ckpt;
	argv[n++] = "--pack";
	argv[n++] = g->pack;
	argv[n++] = "--threads";
	argv[n++] = threads;
	if(g->mirror[0])
	{
		argv[n++] = "--mirror";
		argv[n++] = g->mirror;
	}
	if(g->kv[0])
	{
		argv[n++] = "--kv";
		argv[n++] = g->kv;
	}
	if(!g->gpu) argv[n++] = "--no-gpu";
	/* -1 leaves the engine's default and adds nothing: the original nq2_glimmer_infer knows
	 * neither --spec nor --no-spec, and must get exactly its old arguments. */
	if(g->spec > 0)
	{
		argv[n++] = "--spec";
		argv[n++] = spec;
	}
	else if(g->spec == 0)
		argv[n++] = "--no-spec";
	return n;
}
/* How many prompt positions the engine reused from its saved keys and values, read from its
 * "kv: reused N of M prompt positions" line; -1 when the run printed no such line. */
int pchie_glimmer_kv_reused(const char *engine_output)
{
	const char *k = engine_output ? strstr(engine_output, "kv: reused ") : NULL;
	if(!k) return -1;
	const int n = atoi(k + strlen("kv: reused "));
	return n < 0 ? -1 : n;
}

/* The own-turn classification of one MEMORY entry (the speaker tag ratified in
 * pchie_c/pet_session.h, Dec 11, 2026): the canonical tag is "being: " (7 bytes);
 * the historical tag is "pet: " (5 bytes), carried by every entry sealed before
 * the ratification and never rewritten. Both mark the being's own earlier turn.
 * Anything else is not an own turn and *body is left untouched. */
bool pchie_glimmer_entry_is_own(const char *entry, const char **body)
{
	if(!entry) return false;
	if(strncmp(entry, "being: ", 7) == 0)
	{
		if(body) *body = entry + 7;
		return true;
	}
	if(strncmp(entry, "pet: ", 5) == 0)
	{
		if(body) *body = entry + 5;
		return true;
	}
	return false;
}

int pchie_glimmer_process_argv(const pchie_glimmer_process *g, const char **argv, char bufs[3][16])
{
	return gl_build_argv(g, argv, bufs[0], bufs[1], bufs[2]);
}

#if defined(_WIN32)
/* A timed read of whatever the resident engine has written. 1 = bytes, 0 = nothing yet,
 * -1 = the engine closed its output or the read failed. */
static int gl_child_read(HANDLE rd, HANDLE proc, char *chunk, DWORD cap, DWORD *got, uint64_t deadline, const char **why)
{
	for(;;)
	{
		DWORD avail = 0;
		if(!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL)) return -1;
		if(avail > 0)
		{
			if(!ReadFile(rd, chunk, avail < cap ? avail : cap, got, NULL) || *got == 0) return -1;
			return 1;
		}
		if(WaitForSingleObject(proc, 0) == WAIT_OBJECT_0)
		{
			if(!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) || avail == 0) return -1;
			continue;
		}
		if(gl_now_ms() >= deadline)
		{
			*why = "glimmer: the resident engine did not answer before the deadline";
			return -1;
		}
		Sleep(5);
	}
}

/* "@@tok TEXT" lines go to on_piece (unescaped) in full; a piece is never cut short. */
static bool gl_piece(const pchie_glimmer_process *g, const char *line, size_t n)
{
	char *t = malloc(n + 1);
	if(!t) return false;
	size_t k = 0;
	for(size_t i = 6; i < n; ++i)
	{
		char c = line[i];
		if(c == '\\' && i + 1 < n)
		{
			const char e = line[++i];
			c = e == 'n' ? '\n' : e == 'r' ? '\r' : e;
		}
		t[k++] = c;
	}
	t[k] = '\0';
	if(g->on_piece) g->on_piece(g->on_piece_ctx, t);
	free(t);
	return true;
}
/* Reads until "@@end". Lines are kept whole up to GL_LINE_MAX; a longer line, output past
 * GL_OUTPUT_MAX, or silence past the deadline is an error rather than a truncated reply. */
static bool gl_read_until_end(const pchie_glimmer_process *g, HANDLE rd, pchie_buf *out, const char **why)
{
	char chunk[4096];
	pchie_buf line;
	pchie_buf_init(&line);
	const size_t start_len = out->len;
	const uint64_t deadline = gl_now_ms() + gl_timeout_ms();
	bool ok = false;
	for(;;)
	{
		DWORD got = 0;
		const int r = gl_child_read(rd, (HANDLE)g->child_proc, chunk, sizeof chunk, &got, deadline, why);
		if(r < 0) break;
		bool done = false, bad = false;
		for(DWORD i = 0; i < got && !bad; ++i)
		{
			if(!pchie_buf_append(&line, chunk + i, 1))
			{
				*why = "glimmer: out of memory reading the engine";
				bad = true;
				break;
			}
			if(line.len > GL_LINE_MAX)
			{
				*why = "glimmer: an engine output line is longer than the limit";
				bad = true;
				break;
			}
			if(chunk[i] != '\n') continue;
			const size_t n = line.len;
			const char *lp = (const char *)line.data;
			if(n >= 6 && !memcmp(lp, "@@tok ", 6))
			{
				size_t e = n;
				while(e > 6 && (lp[e - 1] == '\n' || lp[e - 1] == '\r'))
					--e;
				if(!gl_piece(g, lp, e))
				{
					*why = "glimmer: out of memory reading the engine";
					bad = true;
				}
				line.len = 0;
				continue;
			}
			if(out->len - start_len + n > GL_OUTPUT_MAX || !pchie_buf_append(out, lp, n))
			{
				*why = "glimmer: the engine output passed the size limit or ran out of memory";
				bad = true;
				line.len = 0;
				continue;
			}
			line.len = 0;
			if((n == 6 && !memcmp(lp, "@@end\n", 6)) || (n == 7 && !memcmp(lp, "@@end\r\n", 7)))
			{
				done = true;
				break;
			}
		}
		if(bad) break;
		if(done)
		{
			ok = true;
			break;
		}
	}
	if(!ok && !*why) *why = "glimmer: the resident engine stopped answering";
	pchie_buf_free(&line);
	return ok;
}
typedef struct
{
	HANDLE h;
	const char *data;
	DWORD len;
	DWORD wrote;
	BOOL ok;
} gl_write_job;

static DWORD WINAPI gl_write_thread(LPVOID arg)
{
	gl_write_job *j = arg;
	j->ok = WriteFile(j->h, j->data, j->len, &j->wrote, NULL);
	return 0;
}

/* Writes to the resident engine within the deadline. The write runs on its own thread so a
 * child that stops reading cannot block the caller; on timeout the child is ended, which
 * releases the write. */
static bool gl_child_write(pchie_glimmer_process *g, const char *data, size_t len, uint64_t timeout_ms)
{
	if(len > 0xffffffffu) return false;
	gl_write_job *j = calloc(1, sizeof *j);
	if(!j) return false;
	j->h = (HANDLE)g->child_in;
	j->data = data;
	j->len = (DWORD)len;
	HANDLE th = CreateThread(NULL, 0, gl_write_thread, j, 0, NULL);
	if(!th)
	{
		free(j);
		return false;
	}
	bool ok;
	if(WaitForSingleObject(th, (DWORD)timeout_ms) == WAIT_OBJECT_0)
		ok = j->ok && j->wrote == j->len;
	else
	{
		TerminateProcess((HANDLE)g->child_proc, 1);
		WaitForSingleObject(th, INFINITE);
		ok = false;
	}
	CloseHandle(th);
	free(j);
	return ok;
}

static void gl_child_stop(pchie_glimmer_process *g)
{
	if(!g->child_up) return;
	gl_child_write(g, "quit\n", 5, GL_STOP_GRACE_MS);
	CloseHandle((HANDLE)g->child_in);
	if(WaitForSingleObject((HANDLE)g->child_proc, GL_STOP_GRACE_MS) != WAIT_OBJECT_0)
	{
		TerminateProcess((HANDLE)g->child_proc, 1);
		WaitForSingleObject((HANDLE)g->child_proc, GL_STOP_GRACE_MS);
	}
	CloseHandle((HANDLE)g->child_out);
	CloseHandle((HANDLE)g->child_proc);
	if(g->child_job) CloseHandle((HANDLE)g->child_job); /* ends the engine if it is somehow still running */
	g->child_job = NULL;
	g->child_up = false;
}
static bool gl_child_start(pchie_glimmer_process *g, pchie_err *err)
{
	const char *argv[24];
	char threads[16], gen[16], spec[16];
	int n = gl_build_argv(g, argv, threads, gen, spec);
	if(g->on_piece) argv[n++] = "--stream";
	argv[n++] = "serve";
	argv[n] = NULL;
	pchie_buf cmd;
	pchie_buf_init(&cmd);
	bool ok = true;
	for(int i = 0; argv[i] && ok; ++i)
	{
		if(i) ok = pchie_buf_append_str(&cmd, " ");
		if(ok) ok = append_quoted(&cmd, argv[i]);
	}
	SECURITY_ATTRIBUTES sa = {0};
	sa.nLength = sizeof sa;
	sa.bInheritHandle = TRUE;
	HANDLE ord = NULL, owr = NULL, ird = NULL, iwr = NULL;
	if(!ok || !pchie_buf_cstr(&cmd) || !CreatePipe(&ord, &owr, &sa, 0))
	{
		pchie_buf_free(&cmd);
		if(err) pchie_err_set(err, "glimmer: could not set up the resident engine's pipes");
		return false;
	}
	if(!CreatePipe(&ird, &iwr, &sa, 0))
	{
		CloseHandle(ord);
		CloseHandle(owr);
		pchie_buf_free(&cmd);
		if(err) pchie_err_set(err, "glimmer: could not set up the resident engine's pipes");
		return false;
	}
	SetHandleInformation(ord, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(iwr, HANDLE_FLAG_INHERIT, 0);
	STARTUPINFOA si = {0};
	si.cb = sizeof si;
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdOutput = owr;
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	si.hStdInput = ird;
	PROCESS_INFORMATION pi = {0};
	const double t0 = wall_seconds();
	const BOOL started = CreateProcessA(NULL, (char *)cmd.data, NULL, NULL, TRUE,
										BELOW_NORMAL_PRIORITY_CLASS | CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
	CloseHandle(owr);
	CloseHandle(ird);
	pchie_buf_free(&cmd);
	if(!started)
	{
		CloseHandle(ord);
		CloseHandle(iwr);
		if(err)
			pchie_err_set(err, "glimmer: could not start the resident engine %s (Windows error %lu)", g->engine,
						  GetLastError());
		return false;
	}
	CloseHandle(pi.hThread);
	g->child_proc = pi.hProcess;
	g->child_in = iwr;
	g->child_out = ord;
	g->child_up = true;
	/* A job that ends the engine when this process exits, so no engine is left behind. */
	g->child_job = NULL;
	{
		HANDLE job = CreateJobObjectA(NULL, NULL);
		if(job)
		{
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
			memset(&li, 0, sizeof li);
			li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			if(SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li) &&
			   AssignProcessToJobObject(job, pi.hProcess))
				g->child_job = job;
			else
				CloseHandle(job);
		}
	}
	pchie_buf_free(&g->start_raw);
	pchie_buf_init(&g->start_raw);
	const char *why = NULL;
	if(!gl_read_until_end(g, ord, &g->start_raw, &why))
	{
		gl_child_stop(g);
		if(err) pchie_err_set(err, "%s", why ? why : "glimmer: the resident engine stopped while starting");
		return false;
	}
	g->start_seconds = wall_seconds() - t0;
	++g->starts;
	return true;
}
static int gl_run(pchie_glimmer_process *g, const char *ids, pchie_buf *out, pchie_err *err)
{
	if(!g->resident)
	{
		const char *argv[24];
		char threads[16], gen[16], spec[16];
		int n = gl_build_argv(g, argv, threads, gen, spec);
		argv[n++] = "--gen";
		argv[n++] = gen;
		argv[n++] = "runids";
		argv[n++] = ids;
		argv[n] = NULL;
		return pchie_run_capture(argv, out, err);
	}
	if(!g->child_up && !gl_child_start(g, err)) return -1;
	pchie_buf req;
	pchie_buf_init(&req);
	bool ok = pchie_buf_printf(&req, "runids %d %s\n", g->max_new, ids) && pchie_buf_cstr(&req);
	if(ok) ok = gl_child_write(g, (const char *)req.data, req.len, gl_timeout_ms());
	pchie_buf_free(&req);
	const char *why = NULL;
	if(ok) ok = gl_read_until_end(g, (HANDLE)g->child_out, out, &why);
	if(!ok)
	{
		gl_child_stop(g);
		if(err) pchie_err_set(err, "%s", why ? why : "glimmer: the resident engine stopped answering");
		return -1;
	}
	const char *s = pchie_buf_cstr(out);
	return s && strstr(s, "serve: ") ? 1 : 0;
}
#else
static void gl_child_stop(pchie_glimmer_process *g) { (void)g; }
static int gl_run(pchie_glimmer_process *g, const char *ids, pchie_buf *out, pchie_err *err)
{
	/* The resident engine is Windows-only so far; elsewhere every run is one-shot. */
	const char *argv[24];
	char threads[16], gen[16], spec[16];
	int n = gl_build_argv(g, argv, threads, gen, spec);
	argv[n++] = "--gen";
	argv[n++] = gen;
	argv[n++] = "runids";
	argv[n++] = ids;
	argv[n] = NULL;
	return pchie_run_capture(argv, out, err);
}
#endif

static bool gl_swap(void *self, pchie_err *err)
{
	(void)err;
	pchie_glimmer_process *g = self;
	/* M8: a swap starts a new context. Stop the resident engine so its keys and
	 * values cannot carry into the next hemisphere, and drop the last prompt and
	 * reply so a twin cannot reuse a reading from before the swap. */
#if defined(_WIN32)
	gl_child_stop(g);
#endif
	pchie_buf_free(&g->last_ids);
	pchie_buf_init(&g->last_ids);
	pchie_buf_free(&g->last_reply);
	pchie_buf_init(&g->last_reply);
	g->last_reused = false;
	++g->resets;
	return true;
}

static bool gl_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err)
{
	(void)self;
	(void)feed;
	(void)out;
	if(err) pchie_err_set(err, "glimmer: vision and text feeds are not wired to Glimmer yet (pillar samples only)");
	return false;
}

static void strip_reply(char *s)
{
	char *cut = strstr(s, "<|");
	if(cut) *cut = '\0';
	size_t n = strlen(s);
	while(n && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == '\t'))
		s[--n] = '\0';
	size_t lead = 0;
	while(s[lead] == ' ' || s[lead] == '\n')
		++lead;
	if(lead) memmove(s, s + lead, n - lead + 1);
}

static bool
gl_interpret_sample(void *self, int pillar, const uint8_t *sample, size_t len, pchie_rec_reading *out, pchie_err *err)
{
	pchie_glimmer_process *g = self;
	if(pillar != PCHIE_PILLAR_MEMORY)
	{
		if(err) pchie_err_set(err, "glimmer: only MEMORY samples (the conversation) are interpreted so far");
		return false;
	}
	if(!g->pack[0])
	{
		if(err) pchie_err_set(err, "glimmer: no pack bound (seat one with switch_hemisphere_pack first)");
		return false;
	}
	mem_entry ent[16];
	const size_t cap = g->history < 16 ? (size_t)g->history : 16;
	const size_t n = parse_sample(sample, len, ent, cap);
	if(n == 0)
	{
		if(err) pchie_err_set(err, "glimmer: the memory sample is empty, nothing to reply to");
		return false;
	}
	id_list ids = {0};
	bool ok = ids_push(&ids, GL_BOS) && push_turn(g, &ids, "system", g->persona, err);
	for(size_t i = 0; i < n && ok; ++i)
	{
		char *t = malloc((size_t)ent[i].len + 1);
		if(!t)
		{
			ok = false;
			break;
		}
		memcpy(t, ent[i].val, ent[i].len);
		t[ent[i].len] = '\0';
		const char *own_body = NULL;
		const bool mine = pchie_glimmer_entry_is_own(t, &own_body);
		const char *body = mine ? own_body : (strncmp(t, "user: ", 6) == 0 ? t + 6 : t);
		ok = push_turn(g, &ids, mine ? "assistant to=user" : "user", body, err);
		free(t);
	}
	if(ok)
		ok = ids_push(&ids, GL_START) && tokenize_into(g, "assistant to=user", &ids, err) && ids_push(&ids, GL_MESSAGE);
	if(ok && ids.n > (size_t)g->prompt_room)
	{
		/* The engine sizes its sequence at 80 positions plus the reply; a longer prompt
		 * would leave no room to answer. */
		if(err)
			pchie_err_set(err, "glimmer: the chat is %zu tokens, over the engine's %d-token prompt room", ids.n,
						  g->prompt_room);
		ok = false;
	}
	pchie_buf idstr;
	pchie_buf_init(&idstr);
	for(size_t i = 0; i < ids.n && ok; ++i)
		ok = pchie_buf_printf(&idstr, i ? ",%d" : "%d", ids.v[i]);
	g->last_prompt_tokens = (int)ids.n;
	free(ids.v);
	if(!ok || !pchie_buf_cstr(&idstr))
	{
		pchie_buf_free(&idstr);
		return false;
	}
	/* The twin: the other hemisphere's adapter, on the same pack, persona and settings. If it
	 * just answered exactly these token ids, a second greedy run could only repeat it. */
	pchie_glimmer_process *tw = g->twin;
	g->last_reused = false;
	if(tw && tw->runs > 0 && !strcmp(tw->pack, g->pack) && !strcmp(tw->persona, g->persona) &&
	   !strcmp(tw->ckpt, g->ckpt) && tw->max_new == g->max_new && tw->last_ids.len == idstr.len && idstr.len &&
	   !memcmp(tw->last_ids.data, idstr.data, idstr.len) && pchie_buf_cstr(&tw->last_reply))
	{
		pchie_buf_free(&idstr);
		pchie_rec_reading_free(out);
		pchie_rec_reading_init(out);
		if(!pchie_buf_append_str(&out->text, pchie_buf_cstr(&tw->last_reply))) return false;
		pchie_sha256(out->text.data, out->text.len, out->digest);
		g->last_reused = true;
		++g->reused;
		g->last_seconds = 0;
		g->last_prefill = 0;
		g->last_kv_reused = -1;
		g->last_prompt_tokens = tw->last_prompt_tokens;
		snprintf(g->last_stop, sizeof g->last_stop, "%s", tw->last_stop);
		return true;
	}
	pchie_buf_free(&g->last_raw);
	pchie_buf_init(&g->last_raw);
	const double t0 = wall_seconds();
	const int rc = gl_run(g, (const char *)idstr.data, &g->last_raw, err);
	g->last_seconds = wall_seconds() - t0;
	pchie_buf_free(&g->last_ids);
	pchie_buf_init(&g->last_ids);
	pchie_buf_append(&g->last_ids, idstr.data, idstr.len);
	pchie_buf_free(&idstr);
	const char *s = pchie_buf_cstr(&g->last_raw);
	const char *pf = s ? strstr(s, "prefill: ") : NULL;
	g->last_prefill = pf ? atof(pf + 9) : 0.0;
	g->last_kv_reused = pchie_glimmer_kv_reused(s);
	const char *gt = s ? strstr(s, "generated text: \"") : NULL;
	if(rc != 0 || !gt)
	{
		if(err && rc >= 0) pchie_err_set(err, "glimmer: the engine run failed (exit %d)", rc);
		return false;
	}
	gt += strlen("generated text: \"");
	const char *end = strrchr(gt, '"');
	if(!end || end < gt) end = gt + strlen(gt);
	char *reply = malloc((size_t)(end - gt) + 1);
	if(!reply) return false;
	memcpy(reply, gt, (size_t)(end - gt));
	reply[end - gt] = '\0';
	snprintf(g->last_stop, sizeof g->last_stop, "%s",
			 strstr(s, "[eos at step") ? "eot" : (strstr(reply, "<|eom|>") ? "eom" : "cap"));
	strip_reply(reply);
	++g->runs;
	pchie_rec_reading_free(out);
	pchie_rec_reading_init(out);
	ok = pchie_buf_append_str(&out->text, reply);
	free(reply);
	if(!ok) return false;
	pchie_sha256(out->text.data, out->text.len, out->digest);
	pchie_buf_free(&g->last_reply);
	pchie_buf_init(&g->last_reply);
	pchie_buf_append_str(&g->last_reply, pchie_buf_cstr(&out->text));
	return true;
}

static const char *gl_name(const void *self) { return ((const pchie_glimmer_process *)self)->label; }

static void gl_destroy(void *self)
{
	pchie_glimmer_process *g = self;
	gl_child_stop(g);
	pchie_buf_free(&g->last_raw);
	pchie_buf_init(&g->last_raw);
	pchie_buf_free(&g->last_ids);
	pchie_buf_free(&g->last_reply);
	pchie_buf_free(&g->start_raw);
}

/* A directed rebind. Everything that can refuse the new pack is checked first, while the
 * adapter still holds the old one: the path, the file, the header and its width. Only then
 * does the adapter let go. With a resident engine already running on another pack, the new
 * engine is started here rather than lazily at the next run, so a start failure is a load
 * failure: the adapter goes back to the old pack (and restarts its engine) and the harness
 * records the switch as failed. The harness has already streamed and verified the pack
 * before calling this (pchie_metacognate_system_switch_hemisphere_pack). */
static bool gl_load_pack(void *self, const char *pack_path, pchie_err *err)
{
	pchie_glimmer_process *g = self;
	if(!pack_path || strlen(pack_path) >= sizeof g->pack)
	{
		if(err) pchie_err_set(err, "glimmer: pack path missing or too long");
		return false;
	}
	FILE *f = fopen(pack_path, "rb");
	if(!f)
	{
		if(err) pchie_err_set(err, "glimmer: cannot open pack %s", pack_path);
		return false;
	}
	fclose(f);
	/* The Tensor Pets rule (JD, Dec 6, 2026): this adapter runs on Glimmer U8 packs only.
	 * A U4 pack lets one pack dominate the weights from the first load. The header says
	 * the width, so the check costs nothing and happens before any pack is bound. */
	pchie_nq2_pack *hdr = NULL;
	if(!pchie_nq2_open(pack_path, &hdr, err)) return false;
	const int bits = pchie_nq2_bits(hdr);
	pchie_nq2_close(hdr);
	if(bits != 8)
	{
		if(err)
			pchie_err_set(
				err,
				"glimmer: refusing %s: it is a U%d pack, and the Tensor Pets seat takes Glimmer U8 packs only "
				"(a U4 pack lets one pack dominate the weights from the first load)",
				pack_path, bits);
		return false;
	}
	const bool changing = g->pack[0] != '\0' && strcmp(g->pack, pack_path) != 0;
#if defined(_WIN32)
	if(g->child_up && changing)
	{
		/* A new pack gets a new engine. Start it now, so a failure can be undone. */
		char old_pack[PCHIE_GLIMMER_PATH_CAP], old_mirror[PCHIE_GLIMMER_PATH_CAP];
		snprintf(old_pack, sizeof old_pack, "%s", g->pack);
		snprintf(old_mirror, sizeof old_mirror, "%s", g->mirror);
		gl_child_stop(g);
		snprintf(g->pack, sizeof g->pack, "%s", pack_path);
		g->mirror[0] = '\0'; /* the mirror is a copy of the old pack, not of this one */
		pchie_err start_err;
		pchie_err_clear(&start_err);
		if(!gl_child_start(g, &start_err))
		{
			snprintf(g->pack, sizeof g->pack, "%s", old_pack);
			snprintf(g->mirror, sizeof g->mirror, "%s", old_mirror);
			pchie_err again;
			pchie_err_clear(&again);
			const bool back = gl_child_start(g, &again); /* if this fails too, the next run starts it */
			if(err)
				pchie_err_set(err, "glimmer: the engine did not start on %s (%s); kept %s%s", pack_path, start_err.msg,
							  old_pack, back ? " and restarted its engine" : ", whose engine starts at the next run");
			return false;
		}
		++g->resets; /* the P5 duty: a rebind starts with a clean context */
		return true;
	}
#endif
	/* A byte-identical mirror of the old pack is not a mirror of a different one. */
	if(changing) g->mirror[0] = '\0';
	snprintf(g->pack, sizeof g->pack, "%s", pack_path);
	++g->resets; /* the P5 duty: a rebind starts with a clean context */
	return true;
}

static const pchie_rec_interp_ops glimmer_ops = {gl_swap, gl_interpret, gl_interpret_sample,
												 gl_name, gl_destroy,	gl_load_pack};

bool pchie_glimmer_process_init(pchie_glimmer_process *g,
								const char *engine,
								const char *ckpt,
								const char *persona,
								const char *label,
								int threads,
								int max_new,
								int history,
								pchie_err *err)
{
	if(!g || !engine || !ckpt || strlen(engine) >= sizeof g->engine || strlen(ckpt) >= sizeof g->ckpt)
	{
		if(err) pchie_err_set(err, "glimmer: engine and checkpoint paths are required");
		return false;
	}
	memset(g, 0, sizeof *g);
	g->last_kv_reused = -1;
	snprintf(g->engine, sizeof g->engine, "%s", engine);
	snprintf(g->ckpt, sizeof g->ckpt, "%s", ckpt);
	snprintf(g->persona, sizeof g->persona, "%s", persona ? persona : "You are a helpful AI assistant.");
	snprintf(g->label, sizeof g->label, "%s", label ? label : "glimmer");
	g->threads = threads > 0 ? threads : 4;
	g->max_new = max_new > 0 ? max_new : 16;
	g->history = history > 0 ? history : 4;
	pchie_buf_init(&g->last_raw);
	pchie_buf_init(&g->last_ids);
	pchie_buf_init(&g->last_reply);
	pchie_buf_init(&g->start_raw);
	g->prompt_room = 78;
	g->gpu = -1;
	g->spec = -1;
	return true;
}

pchie_rec_interpreter pchie_glimmer_process_interpreter(pchie_glimmer_process *g)
{
	pchie_rec_interpreter it;
	it.ops = &glimmer_ops;
	it.self = g;
	return it;
}

void pchie_glimmer_process_free(pchie_glimmer_process *g)
{
	if(g) gl_destroy(g);
}
