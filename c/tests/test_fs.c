/* Bolt PCHIE (C port) - small file helpers shared by the NanoQuant tests. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "test_fs.h"
#include "pchie_c/common.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

unsigned char *tf_read_all(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    const long len = ftell(f);
    if (len < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    unsigned char *p = malloc((size_t)len + 1);
    if (!p) { fclose(f); return NULL; }
    const int ok = fread(p, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    if (!ok) { free(p); return NULL; }
    *n = (size_t)len;
    return p;
}

int tf_sha256_file(const char *path, char hex[65]) {
    size_t n = 0;
    unsigned char *p = tf_read_all(path, &n);
    if (!p) { hex[0] = 0; return 0; }
    uint8_t d[32];
    pchie_sha256(p, n, d);
    pchie_hex(d, 32, hex);
    free(p);
    return 1;
}

void tf_make_dir(const char *path) {
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0755);
#endif
}

void tf_rm_tree(const char *path) {
    char c[2048];
#ifdef _WIN32
    char spec[2048];
    snprintf(spec, sizeof spec, "%s\\*", path);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(spec, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            snprintf(c, sizeof c, "%s\\%s", path, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) tf_rm_tree(c);
            else DeleteFileA(c);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(path);
#else
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            snprintf(c, sizeof c, "%s/%s", path, e->d_name);
            tf_rm_tree(c);
            unlink(c);
        }
        closedir(d);
    }
    rmdir(path);
#endif
}

void tf_test_root(const char *leaf, char *out, size_t cap) {
#ifdef _WIN32
    char buf[MAX_PATH];
    const DWORD n = GetTempPathA(MAX_PATH, buf);
    snprintf(out, cap, "%.*s%s", (int)n, buf, leaf);
#else
    snprintf(out, cap, "/tmp/%s", leaf);
#endif
    tf_make_dir(out);
}
