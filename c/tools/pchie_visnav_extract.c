/* Bolt PCHIE (C port) - extract the VISNAV_PURE regions of pchie_lk_visnav.cpp into pure.inc for
 * visnav_pure_test.cpp (port of vision/scripts/extract.py). Usage: pchie_visnav_extract IN OUT
 * A region is "// VISNAV_PURE_BEGIN <name>\n" ... "// VISNAV_PURE_END <name>\n" (name = [A-Za-z0-9_]+, the same
 * name at both ends, non-greedy, regions do not nest). Each becomes "// ---- region <name> ----\n" + body; the
 * regions are joined with "\n". Prints "regions N". MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/common.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const char BEGIN[] = "// VISNAV_PURE_BEGIN ";
static const char END[] = "// VISNAV_PURE_END ";
int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: pchie_visnav_extract IN OUT\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
    pchie_buf in, out;
    pchie_buf_init(&in); pchie_buf_init(&out);
    char tmp[65536];
    size_t r;
    while ((r = fread(tmp, 1, sizeof tmp, f)) > 0) if (!pchie_buf_append(&in, tmp, r)) { fclose(f); return 1; }
    fclose(f);
    const char *s = pchie_buf_cstr(&in);
    const size_t n = in.len;
    size_t pos = 0;
    int regions = 0;
    while (pos < n) {
        const char *b = strstr(s + pos, BEGIN); /* re.finditer: scan forward for the next match */
        if (!b) break;
        size_t i = (size_t)(b - s) + sizeof BEGIN - 1, name0 = i;
        while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '_')) ++i;
        if (i == name0 || i >= n || s[i] != '\n') { pos = (size_t)(b - s) + 1; continue; }
        const size_t name_len = i - name0, body0 = i + 1;
        /* non-greedy: the first "// VISNAV_PURE_END <name>\n" after the body start */
        size_t q = body0;
        const char *e = NULL;
        while ((e = strstr(s + q, END)) != NULL) {
            const size_t en = (size_t)(e - s) + sizeof END - 1;
            if (en + name_len < n + 1 && strncmp(s + en, s + name0, name_len) == 0 && s[en + name_len] == '\n') break;
            q = (size_t)(e - s) + 1;
        }
        if (!e) { pos = (size_t)(b - s) + 1; continue; }
        if (regions && !pchie_buf_append_str(&out, "\n")) return 1;
        if (!pchie_buf_printf(&out, "// ---- region %.*s ----\n", (int)name_len, s + name0) ||
            !pchie_buf_append(&out, s + body0, (size_t)(e - s) - body0)) return 1;
        ++regions;
        pos = (size_t)(e - s) + sizeof END - 1 + name_len + 1;
    }
    FILE *o = fopen(argv[2], "wb");
    if (!o || fwrite(out.data, 1, out.len, o) != out.len || fclose(o) != 0) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    printf("regions %d\n", regions);
    pchie_buf_free(&in); pchie_buf_free(&out);
    return 0;
}
