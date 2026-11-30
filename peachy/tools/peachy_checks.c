/* Peachy build checks as one C tool (replaces cmake/check_no_locks.cmake and cmake/check_exports.cmake).
 *   peachy_checks no-locks FILE...   fail if a lock primitive appears in any file (same patterns as the CMake check)
 *   peachy_checks exports < nm-or-dumpbin-output   fail unless the only export is peachy_get_api
 * For exports, feed `nm -D --defined-only LIB` (ELF) or `objdump -p LIB.dll` / `dumpbin /exports` output.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int has_lock(const char *l) {
    static const char *const pats[] = {"utex", "MUTEX", "lock_guard", "unique_lock", "CRITICAL_SECTION", "EnterCriticalSection",
                                       "SRWLOCK", "AcquireSRW", "pthread_rwlock", "pthread_spin", "sem_wait", "std::lock"};
    for (size_t i = 0; i < sizeof pats / sizeof pats[0]; ++i) {
        const char *p = strstr(l, pats[i]);
        if (!p) continue;
        if (i == 0 && !(p > l && (p[-1] == 'M' || p[-1] == 'm'))) continue; /* [Mm]utex */
        return 1;
    }
    return 0; /* WaitForSingleObject(.*[Mm]utex is covered by [Mm]utex */
}

static int no_locks(int n, char **files) {
    int bad = 0;
    char line[8192];
    for (int i = 0; i < n; ++i) {
        FILE *f = fopen(files[i], "rb");
        if (!f) {
            fprintf(stderr, "cannot open %s\n", files[i]);
            return 2;
        }
        while (fgets(line, sizeof line, f))
            if (has_lock(line)) {
                fprintf(stderr, "lock primitive in %s: %s", files[i], line);
                bad = 1;
            }
        fclose(f);
    }
    if (bad) return 1;
    printf("no locks in %d files\n", n);
    return 0;
}

static int exports(void) {
    char line[4096], syms[64][128];
    int ns = 0, pe_table = 0;
    while (fgets(line, sizeof line, stdin)) {
        char a[128], t[8], s[128];
        if (strstr(line, "[Ordinal/Name Pointer] Table")) { pe_table = 1; continue; }
        if (pe_table) { /* objdump -p: "\t[   0] peachy_get_api" */
            if (!strchr(line, ']')) { pe_table = strstr(line, "Ordinal") != NULL; continue; } /* header row */
            char *e = line + strlen(line);
            while (e > line && isspace((unsigned char)e[-1])) *--e = 0;
            char *b = e;
            while (b > line && !isspace((unsigned char)b[-1])) --b; /* the name is the last field */
            if (*b && ns < 64) snprintf(syms[ns++], 128, "%s", b);
            continue;
        }
        if (sscanf(line, "%127s %7s %127s", a, t, s) == 3 && strlen(t) == 1 && strchr("TDBRW", t[0]) && isxdigit((unsigned char)a[0])) {
            if (strncmp(s, "__", 2) == 0 || !strcmp(s, "_init") || !strcmp(s, "_fini") || !strcmp(s, "_edata") ||
                !strcmp(s, "_end") || !strcmp(s, "_bss_start"))
                continue;
            if (ns < 64) snprintf(syms[ns++], 128, "%s", s);
        }
    }
    if (ns != 1 || strcmp(syms[0], "peachy_get_api") != 0) {
        fprintf(stderr, "exports are '");
        for (int i = 0; i < ns; ++i) fprintf(stderr, "%s%s", i ? ";" : "", syms[i]);
        fprintf(stderr, "', expected exactly peachy_get_api\n");
        return 1;
    }
    printf("exports: peachy_get_api\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "no-locks")) return no_locks(argc - 2, argv + 2);
    if (argc == 2 && !strcmp(argv[1], "exports")) return exports();
    fprintf(stderr, "usage: peachy_checks no-locks FILE... | exports < symbol-listing\n");
    return 2;
}
