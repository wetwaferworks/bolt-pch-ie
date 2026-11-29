/* Bolt PCHIE (C port) - idle runner for a NanoQuant reconstruct job. C port of
 * tools/pchie_nq_idle.cpp (same arguments, messages and exit codes).
 *
 * Watches a directory for a job file. If the machine is idle, the GPU is free,
 * and a reconstruct journal is present, it continues that job. An empty watch
 * directory is a no-op: this runner will not invent or start a new model run.
 * Original model files are never opened for write.
 *
 *   pchie_nq_idle --watch DIR [--exe PATH] [--idle-ms 2000] [--poll-ms 500]
 *
 * job.txt in DIR is a single line: the reconstruct output directory (which must
 * already contain journal.nqj). Optional job.args holds extra flags, one per line.
 *
 * One intended difference: without --exe, the C runner starts pchie_nanoquant_c.exe from its own
 * folder (the C++ runner started pchie_nanoquant.exe), so it never drives the C++ build. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie/pchie_nanoquant_recon.h"
#include "pchie_c/common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static void usage(void) {
    fprintf(stderr, "usage: pchie_nq_idle --watch DIR [--exe PATH] [--idle-ms 2000] [--poll-ms 500]\n"
                    "  Continues a reconstruct job when the machine is idle and the GPU is free.\n"
                    "  An empty watch directory, or one without a journal, is a no-op.\n");
}

static void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) {
        fprintf(stderr, "pchie_nq_idle: out of memory\n");
        exit(1);
    }
    return p;
}

static char *xstrdup(const char *s) {
    const size_t n = strlen(s) + 1;
    char *p = xmalloc(n);
    memcpy(p, s, n);
    return p;
}

static int file_exists(const char *p) {
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

/* a + "/" + b, without a second separator (malloc'd). */
static char *join(const char *a, const char *b) {
    const size_t na = strlen(a), nb = strlen(b);
    const int sep = na && a[na - 1] != '/' && a[na - 1] != '\\';
    char *s = xmalloc(na + (size_t)sep + nb + 1);
    memcpy(s, a, na);
    if (sep) s[na] = '/';
    memcpy(s + na + (size_t)sep, b, nb + 1);
    return s;
}

#ifdef _WIN32
static char *default_exe(void) {
    char buf[MAX_PATH];
    const DWORD n = GetModuleFileNameA(NULL, buf, MAX_PATH);
    size_t cut = 0;
    int found = 0;
    for (DWORD i = 0; i < n; ++i)
        if (buf[i] == '/' || buf[i] == '\\') cut = i, found = 1;
    char dir[MAX_PATH + 1];
    if (found) {
        memcpy(dir, buf, cut);
        dir[cut] = 0;
    } else {
        strcpy(dir, ".");
    }
    char cand[MAX_PATH + 64];
    snprintf(cand, sizeof cand, "%s\\pchie_nanoquant_c.exe", dir);
    if (file_exists(cand)) return xstrdup(cand);
    return xstrdup("pchie_nanoquant_c.exe");
}
#else
static char *default_exe(void) {
    return xstrdup("pchie_nanoquant_c");
}
#endif

/* One line (up to '\n', which is dropped), as std::getline reads it; NULL at end of file. */
static char *read_line(FILE *f) {
    size_t n = 0, cap = 128;
    char *s = xmalloc(cap);
    int c, any = 0;
    while ((c = fgetc(f)) != EOF) {
        any = 1;
        if (c == '\n') break;
        if (n + 1 >= cap) {
            cap *= 2;
            char *t = realloc(s, cap);
            if (!t) {
                free(s);
                fprintf(stderr, "pchie_nq_idle: out of memory\n");
                exit(1);
            }
            s = t;
        }
        s[n++] = (char)c;
    }
    if (!any) {
        free(s);
        return NULL;
    }
    s[n] = 0;
    return s;
}

/* Trims spaces, tabs and carriage returns at both ends, in place. */
static char *trim(char *s) {
    size_t a = 0, b = strlen(s);
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    memmove(s, s + a, b - a);
    s[b - a] = 0;
    return s;
}

typedef struct strv { char **v; size_t n, cap; } strv;

static void strv_push(strv *a, char *s) {
    if (a->n == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 8;
        char **t = realloc(a->v, a->cap * sizeof *t);
        if (!t) {
            fprintf(stderr, "pchie_nq_idle: out of memory\n");
            exit(1);
        }
        a->v = t;
    }
    a->v[a->n++] = s;
}

static void strv_free(strv *a) {
    for (size_t i = 0; i < a->n; ++i) free(a->v[i]);
    free(a->v);
    memset(a, 0, sizeof *a);
}

static int read_job(const char *watch, char **out_dir, strv *extra) {
    char *job = join(watch, "job.txt");
    FILE *in = file_exists(job) ? fopen(job, "rb") : NULL;
    free(job);
    if (!in) return 0;
    char *line, *chosen = NULL;
    while ((line = read_line(in)) != NULL) {
        trim(line);
        if (!line[0] || line[0] == '#') {
            free(line);
            continue;
        }
        chosen = line;
        break;
    }
    fclose(in);
    if (!chosen) return 0;
    *out_dir = chosen;
    char *args = join(watch, "job.args");
    if (file_exists(args)) {
        FILE *af = fopen(args, "rb");
        if (af) {
            while ((line = read_line(af)) != NULL) {
                trim(line);
                if (!line[0] || line[0] == '#') {
                    free(line);
                    continue;
                }
                strv_push(extra, line);
            }
            fclose(af);
        }
    }
    free(args);
    return 1;
}

#ifdef _WIN32
static int spawn_and_watch(const char *exe, const strv *args, int idle_ms, int poll_ms, char *error, size_t cap) {
    /* The same command line as the C++ runner: the program in quotes, and each argument quoted
     * only when it holds a space. */
    pchie_buf cmd;
    pchie_buf_init(&cmd);
    pchie_buf_printf(&cmd, "\"%s\"", exe);
    for (size_t i = 0; i < args->n; ++i) {
        if (strchr(args->v[i], ' ')) pchie_buf_printf(&cmd, " \"%s\"", args->v[i]);
        else pchie_buf_printf(&cmd, " %s", args->v[i]);
    }
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    memset(&pi, 0, sizeof pi);
    char *line = (char *)pchie_buf_cstr(&cmd);
    if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, CREATE_NEW_PROCESS_GROUP, NULL, NULL, &si, &pi)) {
        pchie_buf_free(&cmd);
        snprintf(error, cap, "could not start %s", exe);
        return 1;
    }
    pchie_buf_free(&cmd);
    CloseHandle(pi.hThread);
    int rc = 0;
    for (;;) {
        const DWORD w = WaitForSingleObject(pi.hProcess, poll_ms > 0 ? (DWORD)poll_ms : 500);
        if (w == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(pi.hProcess, &code);
            rc = (int)code;
            break;
        }
        const uint32_t age = pchie_nq_last_input_age_ms();
        if ((int)age < idle_ms) {
            /* The child also pauses itself; if it has not exited shortly, stop it.
             * Checkpoints are atomic, so a mid-block stop is safe to resume. */
            const DWORD grace = WaitForSingleObject(pi.hProcess, 3000);
            if (grace != WAIT_OBJECT_0) {
                TerminateProcess(pi.hProcess, 4); /* PAUSED-like */
                WaitForSingleObject(pi.hProcess, 5000);
            }
            snprintf(error, cap, "paused: user input %u ms ago", (unsigned)age);
            rc = 0; /* idle runner itself succeeds; the job will resume later */
            break;
        }
    }
    CloseHandle(pi.hProcess);
    return rc;
}
#else
static int spawn_and_watch(const char *exe, const strv *args, int idle_ms, int poll_ms, char *error, size_t cap) {
    (void)exe, (void)args, (void)idle_ms, (void)poll_ms;
    snprintf(error, cap, "the idle runner is implemented for Windows Task Scheduler");
    return 2;
}
#endif

int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    const char *watch = NULL, *exe_arg = NULL;
    int idle_ms = 2000, poll_ms = 500;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--watch") == 0 && i + 1 < argc) watch = argv[++i];
        else if (strcmp(argv[i], "--exe") == 0 && i + 1 < argc) exe_arg = argv[++i];
        else if (strcmp(argv[i], "--idle-ms") == 0 && i + 1 < argc) idle_ms = atoi(argv[++i]);
        else if (strcmp(argv[i], "--poll-ms") == 0 && i + 1 < argc) poll_ms = atoi(argv[++i]);
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else {
            usage();
            return 2;
        }
    }
    if (!watch || !watch[0]) {
        usage();
        return 2;
    }
    if (idle_ms < 500) idle_ms = 500;
    if (poll_ms < 100) poll_ms = 100;

    const uint32_t age = pchie_nq_last_input_age_ms();
    if ((int)age < idle_ms) {
        printf("idle runner: user input %u ms ago, nothing to do\n", (unsigned)age);
        return 0;
    }
    char why[PCHIE_NQ_ERROR_CAPACITY];
    if (pchie_nq_gpu_is_busy(why, sizeof why)) {
        printf("idle runner: GPU or another job is busy (%s)\n", why);
        return 0;
    }
    char *out_dir = NULL;
    strv extra = {0};
    if (!read_job(watch, &out_dir, &extra)) {
        printf("idle runner: no job in %s, nothing to do\n", watch);
        return 0;
    }
    char *journal = join(out_dir, "journal.nqj");
    const int has_journal = file_exists(journal);
    free(journal);
    if (!has_journal) {
        printf("idle runner: %s has no reconstruct journal; will not start a new job\n", out_dir);
        free(out_dir);
        strv_free(&extra);
        return 0;
    }
    char *exe = exe_arg ? xstrdup(exe_arg) : default_exe();
    strv args = {0};
    strv_push(&args, xstrdup("reconstruct"));
    strv_push(&args, xstrdup("--out"));
    strv_push(&args, xstrdup(out_dir));
    strv_push(&args, xstrdup("--pause-input-ms"));
    {
        char buf[32];
        snprintf(buf, sizeof buf, "%d", idle_ms);
        strv_push(&args, xstrdup(buf));
    }
    strv_push(&args, xstrdup("--respect-gpu-busy"));
    for (size_t i = 0; i < extra.n; ++i) strv_push(&args, xstrdup(extra.v[i]));

    printf("idle runner: continuing %s\n", out_dir);
    char error[PCHIE_NQ_ERROR_CAPACITY] = {0};
    const int rc = spawn_and_watch(exe, &args, idle_ms, poll_ms, error, sizeof error);
    if (error[0]) printf("%s\n", error);
    free(exe);
    free(out_dir);
    strv_free(&args);
    strv_free(&extra);
    return rc;
}
