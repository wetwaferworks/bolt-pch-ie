/* Bolt PCHIE (C port) - tiny test helpers. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "test_util.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

int g_pass = 0, g_fail = 0;

static const char *temp_root(void) {
#ifdef _WIN32
    const char *t = getenv("TEMP");
    if (!t) t = getenv("TMP");
    return t ? t : ".";
#else
    const char *t = getenv("TMPDIR");
    return t && *t ? t : "/tmp";
#endif
}

void tu_remove_dir(const char *dir) {
#ifdef _WIN32
    char pat[1200];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            char p[1200];
            snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
            DeleteFileA(p);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    _rmdir(dir);
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char p[1200];
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            unlink(p);
        }
        closedir(d);
    }
    rmdir(dir);
#endif
}

bool tu_temp_dir(const char *leaf, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", temp_root(), leaf);
    tu_remove_dir(out);
#ifdef _WIN32
    return _mkdir(out) == 0;
#else
    return mkdir(out, 0700) == 0;
#endif
}

bool tu_write_bytes(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const bool ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

bool tu_write_str(const char *path, const char *s) { return tu_write_bytes(path, s, strlen(s)); }

bool tu_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) { fclose(f); return true; }
#ifdef _WIN32
    return _access(path, 0) == 0;
#else
    return access(path, F_OK) == 0;
#endif
}
