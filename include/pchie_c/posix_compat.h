/* Bolt PCHIE (C port) - small POSIX shims for MinGW-w64 on Windows.
 * Included after the system headers by the few files that use these POSIX calls.
 * On every other platform this header is empty.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_POSIX_COMPAT_H
#define PCHIE_C_POSIX_COMPAT_H
#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0 /* Windows handles are not inherited unless asked for */
#endif
#define fsync(fd) _commit(fd)
#define mkdir(path, mode) _mkdir(path)

static inline struct tm *pchie_gmtime_r(const time_t *t, struct tm *out) { return gmtime_s(out, t) == 0 ? out : NULL; }
#define gmtime_r(t, out) pchie_gmtime_r((t), (out))

static inline int pchie_vasprintf(char **out, const char *fmt, va_list ap) {
    va_list cp;
    va_copy(cp, ap);
    const int n = vsnprintf(NULL, 0, fmt, cp);
    va_end(cp);
    *out = NULL;
    if (n < 0) return -1;
    char *p = (char *)malloc((size_t)n + 1);
    if (!p) return -1;
    vsnprintf(p, (size_t)n + 1, fmt, ap);
    *out = p;
    return n;
}
static inline int pchie_asprintf(char **out, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int n = pchie_vasprintf(out, fmt, ap);
    va_end(ap);
    return n;
}
#define vasprintf pchie_vasprintf
#define asprintf pchie_asprintf

/* getline: reads one line including the newline; returns its length or -1 at end of file. */
static inline ssize_t pchie_getline(char **line, size_t *cap, FILE *f) {
    if (!line || !cap || !f) return -1;
    if (!*line || *cap == 0) {
        *cap = 256;
        *line = (char *)malloc(*cap);
        if (!*line) return -1;
    }
    size_t n = 0;
    int c;
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > *cap) {
            const size_t nc = *cap * 2;
            char *p = (char *)realloc(*line, nc);
            if (!p) return -1;
            *line = p;
            *cap = nc;
        }
        (*line)[n++] = (char)c;
        if (c == '\n') break;
    }
    if (n == 0 && c == EOF) return -1;
    (*line)[n] = '\0';
    return (ssize_t)n;
}
#define getline pchie_getline
#endif
#endif