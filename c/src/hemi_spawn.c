/* Bolt PCHIE (C port) - starting a helper program without a shell. Port of Spawn.cpp.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/hemi_spawn.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
extern char **environ;
#endif

typedef struct u16buf {
    uint16_t *v;
    size_t n, cap;
} u16buf;

static bool u16_push(u16buf *b, uint16_t c) {
    if (b->n + 1 >= b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 64;
        uint16_t *p = (uint16_t *)realloc(b->v, nc * sizeof *p);
        if (!p) return false;
        b->v = p;
        b->cap = nc;
    }
    b->v[b->n++] = c;
    b->v[b->n] = 0;
    return true;
}

/* UTF-8 to UTF-16, strict: a malformed sequence or a NUL fails. Appends to w. */
static bool widen(const char *s, size_t len, u16buf *w) {
    size_t i = 0;
    while (i < len) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp, need;
        if (c == 0) return false;
        if (c < 0x80) { cp = c; need = 0; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1Fu; need = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0Fu; need = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07u; need = 3; }
        else return false;
        if (need && i + need >= len) return false; /* the sequence runs past the end */
        for (uint32_t k = 1; k <= need; ++k) {
            const unsigned char d = (unsigned char)s[i + k];
            if ((d & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (d & 0x3Fu);
        }
        if ((need == 1 && cp < 0x80) || (need == 2 && cp < 0x800) || (need == 3 && cp < 0x10000) || cp > 0x10FFFF ||
            (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            if (!u16_push(w, (uint16_t)(0xD800 + (cp >> 10))) || !u16_push(w, (uint16_t)(0xDC00 + (cp & 0x3FF)))) return false;
        } else if (!u16_push(w, (uint16_t)cp)) {
            return false;
        }
        i += need + 1;
    }
    return true;
}

/* One argument, always quoted, with backslashes doubled only where the C runtime would
 * otherwise read them as escaping a quote. */
static bool append_arg(u16buf *cl, const uint16_t *a, size_t n) {
    bool ok = true;
    if (cl->n) ok = u16_push(cl, ' ');
    ok = ok && u16_push(cl, '"');
    size_t bs = 0;
    for (size_t i = 0; ok && i < n; ++i) {
        const uint16_t c = a[i];
        if (c == '\\') { ++bs; continue; }
        if (c == '"') {
            for (size_t k = 0; ok && k < bs * 2 + 1; ++k) ok = u16_push(cl, '\\');
            ok = ok && u16_push(cl, '"');
            bs = 0;
            continue;
        }
        for (size_t k = 0; ok && k < bs; ++k) ok = u16_push(cl, '\\');
        bs = 0;
        ok = ok && u16_push(cl, c);
    }
    for (size_t k = 0; ok && k < bs * 2; ++k) ok = u16_push(cl, '\\');
    return ok && u16_push(cl, '"');
}

bool pchie_windows_command_line_n(const char *const *argv, const size_t *lens, size_t argc, uint16_t **out, size_t *out_len) {
    u16buf cl = {NULL, 0, 0}, w = {NULL, 0, 0};
    bool ok = argc != 0;
    *out = NULL;
    *out_len = 0;
    for (size_t i = 0; i < argc; ++i) {
        w.n = 0;
        if (!widen(argv[i], lens ? lens[i] : strlen(argv[i]), &w) || !append_arg(&cl, w.v, w.n)) {
            free(cl.v);
            free(w.v);
            return false;
        }
    }
    free(w.v);
    if (!cl.v) {
        cl.v = (uint16_t *)calloc(1, sizeof *cl.v);
        if (!cl.v) return false;
    }
    *out = cl.v;
    *out_len = cl.n;
    return ok;
}

bool pchie_windows_command_line(const char *const *argv, size_t argc, uint16_t **out, size_t *out_len) {
    return pchie_windows_command_line_n(argv, NULL, argc, out, out_len);
}

int pchie_run_program(const char *const *argv, size_t argc) {
    if (argc == 0 || !argv[0] || !argv[0][0]) return 127;
    fflush(stdout);
    fflush(stderr);
#ifdef _WIN32
    uint16_t *cl = NULL;
    size_t cn = 0;
    u16buf exe = {NULL, 0, 0};
    const bool ok = pchie_windows_command_line(argv, argc, &cl, &cn);
    if (!ok || !widen(argv[0], strlen(argv[0]), &exe) || !exe.v) { free(cl); free(exe.v); return 127; }
    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    const BOOL started = CreateProcessW((LPCWSTR)exe.v, (LPWSTR)cl, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    free(exe.v);
    free(cl);
    if (!started) return 127;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 127;
    if (!GetExitCodeProcess(pi.hProcess, &code)) code = 127;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
#else
    char **av = (char **)calloc(argc + 1, sizeof *av);
    if (!av) return 127;
    for (size_t i = 0; i < argc; ++i) av[i] = (char *)argv[i];
    pid_t pid;
    const int rc = posix_spawn(&pid, av[0], NULL, NULL, av, environ);
    free(av);
    if (rc != 0) return 127;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0)
        if (errno != EINTR) return 127;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 127;
#endif
}

bool pchie_path_ok(const char *p, size_t len, pchie_err *why) {
    if (len == 0) { pchie_err_set(why, "the path is empty"); return false; }
    if (len > 1024) { pchie_err_set(why, "the path is longer than 1024 bytes"); return false; }
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = (unsigned char)p[i];
        if (c < 0x20 || c == 0x7F) { pchie_err_set(why, "the path has a control character"); return false; }
        if (c == '"' || c == '<' || c == '>' || c == '|' || c == '?' || c == '*') {
            pchie_err_set(why, "the path has a character Windows does not allow in paths: %c", (char)c);
            return false;
        }
    }
    u16buf w = {NULL, 0, 0};
    const bool ok = widen(p, len, &w);
    free(w.v);
    if (!ok) { pchie_err_set(why, "the path is not valid UTF-8"); return false; }
    return true;
}
