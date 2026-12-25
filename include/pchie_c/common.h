/* Bolt PCHIE (C port) - shared helpers: error text, growable byte buffers.
 * Pure C11. No locks. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Port of Cortana's C++ implementation; architecture by Jaydee Wetwork. */
#ifndef PCHIE_C_COMMON_H
#define PCHIE_C_COMMON_H
#define PCHIE_COMMON_MIN_CAP 64
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
#error "pchie_c is a C11 code base; compile it as C"
#endif

#define PCHIE_ERR_CAP 1200

/* Error text, the same wording as the C++ std::string err out-parameters. */
typedef struct pchie_err
{
	char msg[PCHIE_ERR_CAP];
} pchie_err;

#if defined(__MINGW32__)
#define PCHIE_PRINTF(a, b) __attribute__((format(gnu_printf, a, b))) /* C99 stdio (__USE_MINGW_ANSI_STDIO) */
#elif defined(__GNUC__)
#define PCHIE_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define PCHIE_PRINTF(a, b)
#endif

void pchie_err_set(pchie_err *e, const char *fmt, ...) PCHIE_PRINTF(2, 3);
void pchie_err_clear(pchie_err *e);

/* The const char **err convention used across the public headers: err is always optional
 * and a caller may pass NULL; no function dereferences it unguarded (each write is guarded
 * directly, routed through a guarded helper, or covered by an entry sink that redirects a
 * NULL err). When err is non-NULL and a function fails, *err points at static storage
 * holding the diagnostic text; the text stays valid for the life of the program and must
 * not be freed or modified by the caller. On success, *err is set to "" by the functions
 * that clear it on entry and is left unchanged by the rest, so success is always judged by
 * the return value, never by *err alone. The documented exception is a function whose own
 * header states that err is accepted for signature uniformity and never written; such a
 * function reports its outcomes through its result struct instead. */

/* A growable byte buffer (std::vector<uint8_t> / std::string stand-in). */
typedef struct pchie_buf
{
	uint8_t *data;
	size_t len, cap;
} pchie_buf;

void pchie_buf_init(pchie_buf *b);
void pchie_buf_free(pchie_buf *b);
bool pchie_buf_reserve(pchie_buf *b, size_t cap);
bool pchie_buf_append(pchie_buf *b, const void *p, size_t n);
bool pchie_buf_append_str(pchie_buf *b, const char *s);
bool pchie_buf_printf(pchie_buf *b, const char *fmt, ...) PCHIE_PRINTF(2, 3);
/* Keeps a NUL after the bytes (not counted in len) so data can be read as text. */
const char *pchie_buf_cstr(pchie_buf *b);
void pchie_buf_swap(pchie_buf *a, pchie_buf *b);

/* Windows: replace argc/argv with UTF-8 copies of GetCommandLineW() split by CommandLineToArgvW, once per
 * process (later calls, e.g. a pchie_c sub-tool, change nothing). Elsewhere a no-op. A deliberate
 * difference from the C++ tools, whose narrow main() saw ANSI code-page arguments (emoji became "?"). */
void pchie_utf8_args(int *argc, char ***argv);

/* Lowercase hex of n bytes into out (2n + 1 bytes with the NUL). */
void pchie_hex(const uint8_t *p, size_t n, char *out);

#endif
