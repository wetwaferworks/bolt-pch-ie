/* Bolt PCHIE (C port) - MCP stdio client. See include/pchie_c/mcp_stdio.h.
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
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

static void set_err(pchie_buf *err, const char *s)
{
	if(!err) return;
	err->len = 0;
	pchie_buf_append_str(err, s);
}

/* ---------------------------------------------------------------- monotonic clock and a short sleep */
static uint64_t now_ms(void)
{
#ifdef _WIN32
	return (uint64_t)GetTickCount64();
#else
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}
#ifndef _WIN32
static void sleep_ms(unsigned ms)
{
	struct timespec ts = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
	while(nanosleep(&ts, &ts) != 0 && errno == EINTR)
	{
	}
}
#endif

void pchie_mcp_init(pchie_mcp_client *c)
{
	memset(c, 0, sizeof *c);
#ifndef _WIN32
	c->in_w = c->out_r = -1;
#endif
	pchie_buf_init(&c->buf);
	c->next_id = 1;
}

void pchie_mcp_free(pchie_mcp_client *c)
{
	pchie_mcp_stop(c, 3000);
	pchie_buf_free(&c->buf);
}

long pchie_mcp_pid(const pchie_mcp_client *c) { return (long)c->pid; }
int pchie_mcp_skipped_lines(const pchie_mcp_client *c) { return c->skipped_lines; }

#ifdef _WIN32
/* ================================================================ Win32 */
static wchar_t *widen(const char *s)
{
	if(!s) s = "";
	const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	if(n <= 0) return NULL;
	wchar_t *w = malloc((size_t)n * sizeof *w);
	if(w && MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) != n)
	{
		free(w);
		w = NULL;
	}
	return w;
}
/* One argument quoted the way CommandLineToArgvW reads it back. */
static bool quote_arg(pchie_buf *out, const char *a)
{
	bool ok = pchie_buf_append(out, "\"", 1);
	size_t bs = 0;
	for(const char *p = a; ok && *p; ++p)
	{
		if(*p == '\\')
		{
			++bs;
			continue;
		}
		if(*p == '"') bs = bs * 2 + 1;
		for(; ok && bs; --bs)
			ok = pchie_buf_append(out, "\\", 1);
		ok = ok && pchie_buf_append(out, p, 1);
	}
	for(bs *= 2; ok && bs; --bs)
		ok = pchie_buf_append(out, "\\", 1);
	return ok && pchie_buf_append(out, "\"", 1);
}

bool pchie_mcp_start(
	pchie_mcp_client *c, const char *const *argv, const char *workdir, const char *stderr_log, pchie_buf *err)
{
	if(c->proc || c->in_w || c->out_r)
	{
		set_err(err, "already started");
		return false;
	}
	if(!argv || !argv[0] || !argv[0][0])
	{
		set_err(err, "the program to start is not a file");
		return false;
	}
	wchar_t *wexe_rel = widen(argv[0]);
	wchar_t exe[MAX_PATH * 4];
	const DWORD fl = wexe_rel ? GetFullPathNameW(wexe_rel, (DWORD)(sizeof exe / sizeof exe[0]), exe, NULL) : 0;
	free(wexe_rel);
	const DWORD attr = fl ? GetFileAttributesW(exe) : INVALID_FILE_ATTRIBUTES;
	if(!fl || fl >= sizeof exe / sizeof exe[0] || attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY))
	{
		set_err(err, "the program to start is not a file");
		return false;
	}
	pchie_buf cl;
	pchie_buf_init(&cl);
	bool ok = true;
	for(size_t i = 0; ok && argv[i]; ++i)
		ok = (i == 0 || pchie_buf_append(&cl, " ", 1)) && quote_arg(&cl, argv[i]);
	wchar_t *wcl = ok ? widen(pchie_buf_cstr(&cl)) : NULL;
	wchar_t *wdir = (workdir && *workdir) ? widen(workdir) : NULL;
	wchar_t *wlog = widen(stderr_log);
	pchie_buf_free(&cl);
	if(!wcl || !wlog || (workdir && *workdir && !wdir))
	{
		free(wcl);
		free(wdir);
		free(wlog);
		set_err(err, "out of memory");
		return false;
	}
	SECURITY_ATTRIBUTES sa = {0};
	sa.nLength = sizeof sa;
	sa.bInheritHandle = TRUE;
	HANDLE in_r = NULL, out_w = NULL, in_w = NULL, out_r = NULL, logh = INVALID_HANDLE_VALUE;
	bool started = false;
	if(!CreatePipe(&in_r, &in_w, &sa, 1 << 16) || !CreatePipe(&out_r, &out_w, &sa, 1 << 20))
	{
		set_err(err, "CreatePipe failed");
		goto fail;
	}
	SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
	logh = CreateFileW(wlog, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if(logh == INVALID_HANDLE_VALUE)
	{
		set_err(err, "cannot create stderr log");
		goto fail;
	}
	{
		HANDLE inherit[3] = {in_r, out_w, logh};
		SIZE_T al_size = 0;
		InitializeProcThreadAttributeList(NULL, 1, 0, &al_size);
		unsigned char *al_buf = malloc(al_size ? al_size : 1);
		LPPROC_THREAD_ATTRIBUTE_LIST al = (LPPROC_THREAD_ATTRIBUTE_LIST)al_buf;
		if(!al_buf || !al_size || !InitializeProcThreadAttributeList(al, 1, 0, &al_size) ||
		   !UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, NULL, NULL))
		{
			free(al_buf);
			set_err(err, "cannot limit the handles the game inherits");
			goto fail;
		}
		STARTUPINFOEXW si = {0};
		si.StartupInfo.cb = sizeof si;
		si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
		si.StartupInfo.hStdInput = in_r;
		si.StartupInfo.hStdOutput = out_w;
		si.StartupInfo.hStdError = logh;
		si.lpAttributeList = al;
		PROCESS_INFORMATION pi = {0};
		const BOOL cok =
			CreateProcessW(exe, wcl, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, wdir, &si.StartupInfo, &pi);
		const DWORD gle = GetLastError();
		DeleteProcThreadAttributeList(al);
		free(al_buf);
		if(!cok)
		{
			if(err)
			{
				err->len = 0;
				pchie_buf_printf(err, "CreateProcess failed (%lu)", (unsigned long)gle);
			}
			goto fail;
		}
		c->proc = pi.hProcess;
		c->pid = pi.dwProcessId;
		CloseHandle(pi.hThread);
		c->in_w = in_w;
		c->out_r = out_r;
		in_w = out_r = NULL;
		started = true;
	}
fail:
	if(in_r) CloseHandle(in_r);
	if(out_w) CloseHandle(out_w);
	if(in_w) CloseHandle(in_w);
	if(out_r) CloseHandle(out_r);
	if(logh != INVALID_HANDLE_VALUE) CloseHandle(logh);
	free(wcl);
	free(wdir);
	free(wlog);
	return started;
}

bool pchie_mcp_alive(pchie_mcp_client *c)
{
	if(!c->proc) return false;
	DWORD code = 0;
	return GetExitCodeProcess(c->proc, &code) && code == STILL_ACTIVE;
}

bool pchie_mcp_send_line(pchie_mcp_client *c, const char *line, pchie_buf *err)
{
	if(!c->in_w)
	{
		set_err(err, "stdin closed");
		return false;
	}
	pchie_buf l;
	pchie_buf_init(&l);
	if(!pchie_buf_append_str(&l, line) || !pchie_buf_append(&l, "\n", 1))
	{
		pchie_buf_free(&l);
		set_err(err, "out of memory");
		return false;
	}
	DWORD n = 0;
	const BOOL ok = WriteFile(c->in_w, l.data, (DWORD)l.len, &n, NULL);
	const bool full = ok && n == l.len;
	pchie_buf_free(&l);
	if(!full)
	{
		set_err(err, "write to game stdin failed");
		return false;
	}
	return true;
}

static BOOL CALLBACK close_own_windows(HWND h, LPARAM pid)
{
	DWORD p = 0;
	GetWindowThreadProcessId(h, &p);
	if(p == (DWORD)pid) PostMessageW(h, WM_CLOSE, 0, 0);
	return TRUE;
}
static BOOL CALLBACK focus_own_window(HWND h, LPARAM pid)
{
	DWORD p = 0;
	GetWindowThreadProcessId(h, &p);
	if(p == (DWORD)pid && IsWindowVisible(h))
	{
		SetForegroundWindow(h);
		return FALSE;
	}
	return TRUE;
}

void pchie_mcp_stop(pchie_mcp_client *c, uint32_t grace_ms)
{
	if(c->in_w)
	{
		CloseHandle(c->in_w);
		c->in_w = NULL;
	}
	if(c->proc)
	{
		if(pchie_mcp_alive(c))
		{
			EnumWindows(close_own_windows, (LPARAM)c->pid);
			if(WaitForSingleObject(c->proc, grace_ms) == WAIT_TIMEOUT) TerminateProcess(c->proc, 1);
			WaitForSingleObject(c->proc, 5000);
		}
		CloseHandle(c->proc);
		c->proc = NULL;
	}
	if(c->out_r)
	{
		CloseHandle(c->out_r);
		c->out_r = NULL;
	}
}

void pchie_mcp_focus_window(const pchie_mcp_client *c) { EnumWindows(focus_own_window, (LPARAM)c->pid); }

/* 0 = got bytes or nothing yet (*got tells), -1 = closed/failed (err set). */
static int pump(pchie_mcp_client *c, bool *got, pchie_buf *err)
{
	*got = false;
	DWORD avail = 0;
	if(!c->out_r || !PeekNamedPipe(c->out_r, NULL, 0, NULL, &avail, NULL))
	{
		set_err(err, "game stdout closed (game exited?)");
		return -1;
	}
	if(!avail) return 0;
	if(!pchie_buf_reserve(&c->buf, c->buf.len + avail + 1))
	{
		set_err(err, "out of memory");
		return -1;
	}
	DWORD n = 0;
	if(!ReadFile(c->out_r, c->buf.data + c->buf.len, avail, &n, NULL))
	{
		set_err(err, "read from game stdout failed");
		return -1;
	}
	c->buf.len += n;
	c->buf.data[c->buf.len] = 0;
	*got = true;
	return 0;
}
static void wait_readable(pchie_mcp_client *c, uint32_t ms)
{
	(void)c;
	(void)ms;
	Sleep(2);
}
#else
/* ================================================================ POSIX */
bool pchie_mcp_start(
	pchie_mcp_client *c, const char *const *argv, const char *workdir, const char *stderr_log, pchie_buf *err)
{
	if(c->pid || c->in_w >= 0 || c->out_r >= 0)
	{
		set_err(err, "already started");
		return false;
	}
	char exe[PATH_MAX];
	struct stat stt;
	if(!argv || !argv[0] || !argv[0][0] || !realpath(argv[0], exe) || stat(exe, &stt) != 0 || !S_ISREG(stt.st_mode))
	{
		set_err(err, "the program to start is not a file");
		return false;
	}
	int in_sv[2] = {-1, -1}, out_p[2] = {-1, -1}, logfd = -1;
	/* stdin is a socket so a reader that went away is EPIPE on send(MSG_NOSIGNAL), never a process-wide SIGPIPE. */
	if(socketpair(AF_UNIX, SOCK_STREAM, 0, in_sv) != 0 || pipe(out_p) != 0)
	{
		set_err(err, "CreatePipe failed");
		goto fail;
	}
	for(int i = 0; i < 2; ++i)
	{
		fcntl(in_sv[i], F_SETFD, FD_CLOEXEC);
		fcntl(out_p[i], F_SETFD, FD_CLOEXEC);
	}
	shutdown(in_sv[1], SHUT_RD); /* our end only writes */
	logfd = open(stderr_log ? stderr_log : "", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if(logfd < 0)
	{
		set_err(err, "cannot create stderr log");
		goto fail;
	}
	long maxfd = sysconf(_SC_OPEN_MAX);
	if(maxfd < 0 || maxfd > 65536) maxfd = 65536;
	const char *dir = (workdir && *workdir) ? workdir : NULL;
	const pid_t pid = fork();
	if(pid < 0)
	{
		if(err)
		{
			err->len = 0;
			pchie_buf_printf(err, "CreateProcess failed (%d)", errno);
		}
		goto fail;
	}
	if(pid == 0)
	{
		/* child: async-signal-safe calls only. Exactly fds 0, 1 and 2 survive the exec. */
		if(dup2(in_sv[0], 0) < 0 || dup2(out_p[1], 1) < 0 || dup2(logfd, 2) < 0) _exit(127);
		for(int fd = 3; fd < (int)maxfd; ++fd)
			close(fd);
		if(dir && chdir(dir) != 0) _exit(127);
		execv(exe, (char *const *)argv);
		_exit(127);
	}
	close(in_sv[0]);
	close(out_p[1]);
	close(logfd);
	c->pid = (int)pid;
	c->reaped = false;
	c->exit_status = 0;
	c->in_w = in_sv[1];
	c->out_r = out_p[0];
	return true;
fail:
	for(int i = 0; i < 2; ++i)
	{
		if(in_sv[i] >= 0) close(in_sv[i]);
		if(out_p[i] >= 0) close(out_p[i]);
	}
	if(logfd >= 0) close(logfd);
	return false;
}

bool pchie_mcp_alive(pchie_mcp_client *c)
{
	if(!c->pid || c->reaped) return false;
	int st = 0;
	const pid_t r = waitpid((pid_t)c->pid, &st, WNOHANG);
	if(r == (pid_t)c->pid)
	{
		c->reaped = true;
		c->exit_status = st;
		return false;
	}
	return r == 0;
}

bool pchie_mcp_send_line(pchie_mcp_client *c, const char *line, pchie_buf *err)
{
	if(c->in_w < 0)
	{
		set_err(err, "stdin closed");
		return false;
	}
	pchie_buf l;
	pchie_buf_init(&l);
	if(!pchie_buf_append_str(&l, line) || !pchie_buf_append(&l, "\n", 1))
	{
		pchie_buf_free(&l);
		set_err(err, "out of memory");
		return false;
	}
	size_t off = 0;
	while(off < l.len)
	{
		const ssize_t n = send(c->in_w, l.data + off, l.len - off, MSG_NOSIGNAL);
		if(n < 0 && errno == EINTR) continue;
		if(n <= 0) break;
		off += (size_t)n;
	}
	const bool full = off == l.len;
	pchie_buf_free(&l);
	if(!full)
	{
		set_err(err, "write to game stdin failed");
		return false;
	}
	return true;
}

void pchie_mcp_stop(pchie_mcp_client *c, uint32_t grace_ms)
{
	if(c->in_w >= 0)
	{
		close(c->in_w);
		c->in_w = -1;
	}
	if(c->pid)
	{
		if(pchie_mcp_alive(c))
		{
			kill((pid_t)c->pid, SIGTERM); /* the polite close, to his own pid only */
			const uint64_t t0 = now_ms();
			while(pchie_mcp_alive(c) && now_ms() - t0 < grace_ms)
				sleep_ms(2);
			if(pchie_mcp_alive(c)) kill((pid_t)c->pid, SIGKILL);
		}
		if(!c->reaped)
		{
			int st = 0;
			while(waitpid((pid_t)c->pid, &st, 0) < 0 && errno == EINTR)
			{
			}
			c->reaped = true;
			c->exit_status = st;
		}
		c->pid = 0;
	}
	if(c->out_r >= 0)
	{
		close(c->out_r);
		c->out_r = -1;
	}
}

void pchie_mcp_focus_window(const pchie_mcp_client *c) { (void)c; }

static int pump(pchie_mcp_client *c, bool *got, pchie_buf *err)
{
	*got = false;
	if(c->out_r < 0)
	{
		set_err(err, "game stdout closed (game exited?)");
		return -1;
	}
	struct pollfd p = {c->out_r, POLLIN, 0};
	const int pr = poll(&p, 1, 0);
	if(pr < 0) return errno == EINTR ? 0 : (set_err(err, "read from game stdout failed"), -1);
	if(pr == 0) return 0;
	if(!pchie_buf_reserve(&c->buf, c->buf.len + 65536 + 1))
	{
		set_err(err, "out of memory");
		return -1;
	}
	const ssize_t n = read(c->out_r, c->buf.data + c->buf.len, 65536);
	if(n < 0) return errno == EINTR ? 0 : (set_err(err, "read from game stdout failed"), -1);
	if(n == 0)
	{
		set_err(err, "game stdout closed (game exited?)");
		return -1;
	}
	c->buf.len += (size_t)n;
	c->buf.data[c->buf.len] = 0;
	*got = true;
	return 0;
}
static void wait_readable(pchie_mcp_client *c, uint32_t ms)
{
	struct pollfd p = {c->out_r, POLLIN, 0};
	(void)poll(&p, 1, (int)(ms > 50 ? 50 : ms)); /* a wait, not a spin; re-checks the deadline every 50 ms */
}
#endif

/* ================================================================ shared */
/* Bounds (Dec 30, 2026 review): one line may be at most PCHIE_MCP_LINE_MAX bytes,
 * and the lines skipped while waiting for a response (boot logs, other ids) may
 * total at most PCHIE_MCP_SKIP_MAX bytes. */
#define PCHIE_MCP_LINE_MAX (16u * 1024u * 1024u)
#define PCHIE_MCP_SKIP_MAX (64u * 1024u * 1024u)

static bool read_line(pchie_mcp_client *c, pchie_buf *line, uint32_t timeout_ms, size_t *skipped, pchie_buf *err)
{
	const uint64_t t0 = now_ms();
	for(;;)
	{
		/* The deadline holds on every pass, including passes that received data
		 * or an empty line, so a peer that keeps sending cannot hold the read. */
		if(now_ms() - t0 >= timeout_ms)
		{
			set_err(err, "timeout reading game stdout");
			return false;
		}
		const uint8_t *nl = c->buf.len ? memchr(c->buf.data, '\n', c->buf.len) : NULL;
		if(!nl && c->buf.len > PCHIE_MCP_LINE_MAX)
		{
			set_err(err, "game stdout line is longer than the limit");
			return false;
		}
		if(nl)
		{
			if((size_t)(nl - c->buf.data) > PCHIE_MCP_LINE_MAX)
			{
				set_err(err, "game stdout line is longer than the limit");
				return false;
			}
			const size_t n = (size_t)(nl - c->buf.data);
			line->len = 0;
			if(!pchie_buf_append(line, c->buf.data, n))
			{
				set_err(err, "out of memory");
				return false;
			}
			memmove(c->buf.data, c->buf.data + n + 1, c->buf.len - n - 1);
			c->buf.len -= n + 1;
			c->buf.data[c->buf.len] = 0;
			if(line->len && line->data[line->len - 1] == '\r') line->data[--line->len] = 0;
			if(line->len == 0)
			{
				*skipped += 1;
				if(*skipped > PCHIE_MCP_SKIP_MAX)
				{
					set_err(err, "too much skipped output from game stdout");
					return false;
				}
				continue;
			}
			return true;
		}
		bool got = false;
		if(pump(c, &got, err) < 0) return false;
		if(got) continue;
		const uint64_t el = now_ms() - t0;
		wait_readable(c, (uint32_t)(timeout_ms - el));
	}
}

/* Sends one line within timeout_ms. A game that stops reading its stdin cannot hold the
 * caller past the deadline (Dec 30, 2026 review). */
#ifdef _WIN32
typedef struct
{
	HANDLE h;
	const char *data;
	DWORD len;
	DWORD off;
	bool ok;
} mcp_write_job;

static DWORD WINAPI mcp_write_thread(LPVOID arg)
{
	mcp_write_job *j = arg;
	j->ok = true;
	while(j->off < j->len)
	{
		DWORD n = 0;
		if(!WriteFile(j->h, j->data + j->off, j->len - j->off, &n, NULL) || n == 0)
		{
			j->ok = false;
			break;
		}
		j->off += n;
	}
	return 0;
}
#endif

static bool send_line_timed(pchie_mcp_client *c, const char *line, uint32_t timeout_ms, pchie_buf *err)
{
	pchie_buf l;
	pchie_buf_init(&l);
	if(!pchie_buf_append_str(&l, line) || !pchie_buf_append(&l, "\n", 1))
	{
		pchie_buf_free(&l);
		set_err(err, "out of memory");
		return false;
	}
	bool ok = false;
#ifdef _WIN32
	if(!c->in_w)
	{
		pchie_buf_free(&l);
		set_err(err, "stdin closed");
		return false;
	}
	mcp_write_job *j = calloc(1, sizeof *j);
	HANDLE th = NULL;
	if(j)
	{
		j->h = c->in_w;
		j->data = (const char *)l.data;
		j->len = (DWORD)l.len;
		th = CreateThread(NULL, 0, mcp_write_thread, j, 0, NULL);
	}
	if(!th)
	{
		free(j);
		pchie_buf_free(&l);
		set_err(err, "write to game stdin failed");
		return false;
	}
	if(WaitForSingleObject(th, timeout_ms) == WAIT_OBJECT_0)
		ok = j->ok;
	else
	{
		/* End the game so the blocked write returns, then release the thread. */
		if(c->proc) TerminateProcess(c->proc, 1);
		WaitForSingleObject(th, INFINITE);
		CloseHandle(th);
		free(j);
		pchie_buf_free(&l);
		set_err(err, "timeout writing to game stdin");
		return false;
	}
	CloseHandle(th);
	free(j);
#else
	if(c->in_w < 0)
	{
		pchie_buf_free(&l);
		set_err(err, "stdin closed");
		return false;
	}
	const int flags = fcntl(c->in_w, F_GETFL, 0);
	fcntl(c->in_w, F_SETFL, flags | O_NONBLOCK);
	const uint64_t t0 = now_ms();
	size_t off = 0;
	bool timed_out = false;
	while(off < l.len)
	{
		const ssize_t n = send(c->in_w, l.data + off, l.len - off, MSG_NOSIGNAL);
		if(n > 0)
		{
			off += (size_t)n;
			continue;
		}
		if(n < 0 && errno == EINTR) continue;
		if(!(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) break;
		const uint64_t el = now_ms() - t0;
		if(el >= timeout_ms)
		{
			timed_out = true;
			break;
		}
		struct pollfd pf = {c->in_w, POLLOUT, 0};
		poll(&pf, 1, (int)(timeout_ms - el));
	}
	fcntl(c->in_w, F_SETFL, flags);
	ok = off == l.len;
	if(timed_out)
	{
		pchie_buf_free(&l);
		set_err(err, "timeout writing to game stdin");
		return false;
	}
#endif
	pchie_buf_free(&l);
	if(!ok) set_err(err, "write to game stdin failed");
	return ok;
}

static bool
send_rpc(pchie_mcp_client *c, int id, bool with_id, const char *method, const char *params_json, pchie_buf *err,
		 uint32_t timeout_ms)
{
	size_t qn = 0;
	char *q = mj_quote(method, strlen(method), &qn);
	if(!q)
	{
		set_err(err, "out of memory");
		return false;
	}
	pchie_buf l;
	pchie_buf_init(&l);
	bool ok = with_id ? pchie_buf_printf(&l, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":", id)
					  : pchie_buf_append_str(&l, "{\"jsonrpc\":\"2.0\",\"method\":");
	ok = ok && pchie_buf_append(&l, q, qn) && pchie_buf_append_str(&l, ",\"params\":") &&
		 pchie_buf_append_str(&l, params_json) && pchie_buf_append(&l, "}", 1);
	free(q);
	if(!ok)
	{
		pchie_buf_free(&l);
		set_err(err, "out of memory");
		return false;
	}
	ok = send_line_timed(c, pchie_buf_cstr(&l), timeout_ms, err);
	pchie_buf_free(&l);
	return ok;
}

bool pchie_mcp_notify(pchie_mcp_client *c, const char *method, const char *params_json, pchie_buf *err)
{
	return send_rpc(c, 0, false, method, params_json, err, 30000);
}

bool pchie_mcp_request(pchie_mcp_client *c,
					   const char *method,
					   const char *params_json,
					   mj_value *msg,
					   const mj_value **result,
					   pchie_buf *err,
					   uint32_t timeout_ms)
{
	memset(msg, 0, sizeof *msg);
	*result = NULL;
	const int id = c->next_id++;
	if(!send_rpc(c, id, true, method, params_json, err, timeout_ms)) return false;
	const uint64_t t0 = now_ms();
	pchie_buf line;
	pchie_buf_init(&line);
	bool ok = false;
	size_t skipped = 0;
	for(;;)
	{
		const uint64_t el = now_ms() - t0;
		if(el >= timeout_ms)
		{
			if(err)
			{
				err->len = 0;
				pchie_buf_printf(err, "timeout waiting for '%s'", method);
			}
			break;
		}
		if(!read_line(c, &line, (uint32_t)(timeout_ms - el), &skipped, err)) break;
		/* Boot log lines printed before --mcp-stdio moves logging to stderr are not JSON-RPC: skipped, counted. */
		if(line.data[0] != '{')
		{
			++c->skipped_lines;
			skipped += line.len;
			if(skipped > PCHIE_MCP_SKIP_MAX)
			{
				set_err(err, "too much skipped output from game stdout");
				break;
			}
			continue;
		}
		mj_value m;
		const char *perr = NULL;
		if(!mj_parse((const char *)line.data, line.len, &m, &perr, NULL))
		{
			if(err)
			{
				err->len = 0;
				pchie_buf_printf(err, "bad JSON from game: %s (line length %zu) in: ", perr ? perr : "", line.len);
				pchie_buf_append(err, line.data, line.len < 400 ? line.len : 400);
				pchie_buf_append_str(err, " ... TAIL: ");
				if(line.len > 400)
				{
					const size_t from = line.len > 1200 ? line.len - 800 : 400;
					pchie_buf_append(err, line.data + from, line.len - from);
				}
			}
			break;
		}
		const mj_value *mid = mj_get(&m, "id");
		/* Compared as a double: converting an out-of-range double to int is undefined. */
		if(!mid || mid->type != MJ_NUMBER || !(mid->number == (double)id))
		{
			mj_free(&m);
			skipped += line.len;
			continue;
		}
		const mj_value *e = mj_get(&m, "error");
		if(e)
		{
			if(err)
			{
				err->len = 0;
				const double code = mj_num_or(e, "code", 0);
				const bool code_ok = code >= -2147483648.0 && code <= 2147483647.0;
				pchie_buf_printf(err, "rpc error %d: %s", code_ok ? (int)code : 0, mj_str_or(e, "message", ""));
			}
			mj_free(&m);
			break;
		}
		const mj_value *r = mj_get(&m, "result");
		if(!r)
		{
			set_err(err, "response without result");
			mj_free(&m);
			break;
		}
		*msg = m;
		*result = mj_get(msg, "result");
		ok = true;
		break;
	}
	pchie_buf_free(&line);
	return ok;
}
