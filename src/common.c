/* Bolt PCHIE (C port) - shared helpers. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/common.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void pchie_err_set(pchie_err *e, const char *fmt, ...)
{
	if(!e) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(e->msg, sizeof e->msg, fmt, ap);
	va_end(ap);
}

void pchie_err_clear(pchie_err *e)
{
	if(e) e->msg[0] = 0;
}

void pchie_buf_init(pchie_buf *b)
{
	b->data = NULL;
	b->len = b->cap = 0;
}

void pchie_buf_free(pchie_buf *b)
{
	free(b->data);
	pchie_buf_init(b);
}

bool pchie_buf_reserve(pchie_buf *b, size_t cap)
{
	if(cap + 1 <= b->cap) return true;
	if(cap == SIZE_MAX) return false;
	size_t nc = b->cap ? b->cap : PCHIE_COMMON_MIN_CAP;
	while(nc < cap + 1)
	{
		if(nc > SIZE_MAX / 2)
		{
			nc = cap + 1;
			break;
		}
		nc *= 2;
	}
	uint8_t *p = (uint8_t *)realloc(b->data, nc);
	if(!p) return false;
	b->data = p;
	b->cap = nc;
	return true;
}

bool pchie_buf_append(pchie_buf *b, const void *p, size_t n)
{
	if(n > SIZE_MAX - b->len - 1) return false;
	if(!pchie_buf_reserve(b, b->len + n)) return false;
	if(n) memcpy(b->data + b->len, p, n);
	b->len += n;
	b->data[b->len] = 0;
	return true;
}

bool pchie_buf_append_str(pchie_buf *b, const char *s) { return pchie_buf_append(b, s, strlen(s)); }

bool pchie_buf_printf(pchie_buf *b, const char *fmt, ...)
{
	va_list ap, ap2;
	va_start(ap, fmt);
	va_copy(ap2, ap);
	const int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if(n < 0)
	{
		va_end(ap2);
		return false;
	}
	if(!pchie_buf_reserve(b, b->len + (size_t)n))
	{
		va_end(ap2);
		return false;
	}
	vsnprintf((char *)b->data + b->len, (size_t)n + 1, fmt, ap2);
	va_end(ap2);
	b->len += (size_t)n;
	return true;
}

const char *pchie_buf_cstr(pchie_buf *b)
{
	if(!b->data && !pchie_buf_reserve(b, 0)) return "";
	b->data[b->len] = 0;
	return (const char *)b->data;
}

void pchie_buf_swap(pchie_buf *a, pchie_buf *b)
{
	pchie_buf t = *a;
	*a = *b;
	*b = t;
}

void pchie_hex(const uint8_t *p, size_t n, char *out)
{
	static const char d[] = "0123456789abcdef";
	for(size_t i = 0; i < n; ++i)
	{
		out[2 * i] = d[p[i] >> 4];
		out[2 * i + 1] = d[p[i] & 15];
	}
	out[2 * n] = 0;
}

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
void pchie_utf8_args(int *argc, char ***argv)
{
	static int done = 0;
	if(done) return;
	done = 1;
	int n = 0;
	LPWSTR *w = CommandLineToArgvW(GetCommandLineW(), &n);
	if(!w || n < 0) return; /* keep the narrow arguments */
	char **out = (char **)calloc((size_t)n + 1, sizeof(char *));
	if(!out)
	{
		LocalFree(w);
		return;
	}
	for(int i = 0; i < n; ++i)
	{
		const int len = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
		out[i] = len > 0 ? (char *)malloc((size_t)len) : NULL;
		if(!out[i] || WideCharToMultiByte(CP_UTF8, 0, w[i], -1, out[i], len, NULL, NULL) <= 0)
		{
			for(int j = 0; j <= i; ++j)
				free(out[j]);
			free(out);
			LocalFree(w);
			return;
		}
	}
	LocalFree(w);
	*argc = n;
	*argv = out; /* lives for the whole process */
}
#else
void pchie_utf8_args(int *argc, char ***argv)
{
	(void)argc;
	(void)argv;
}
#endif

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
/* Golden files and checksums are written with LF. Windows would otherwise turn each
 * newline written to stdout or stderr into CRLF, so text comparisons fail there. */
__attribute__((constructor)) static void pchie_binary_std_streams(void)
{
	_setmode(_fileno(stdout), _O_BINARY);
	_setmode(_fileno(stderr), _O_BINARY);
}
#endif
