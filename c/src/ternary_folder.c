/* Bolt PCHIE (C port) - reading a ternary converter's output folder. Port of TernaryFolder.cpp.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/ternary_folder.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool pchie_read_whole_file(const char *path, uint64_t max_bytes, pchie_buf *out, pchie_err *err) {
    pchie_buf_free(out);
    FILE *f = fopen(path, "rb");
    if (!f) { pchie_err_set(err, "cannot open %s", path); return false; }
    pchie_buf b;
    pchie_buf_init(&b);
    uint8_t *buf = (uint8_t *)malloc((size_t)1 << 16);
    if (!buf) { fclose(f); pchie_err_set(err, "cannot read %s", path); return false; }
    size_t n;
    while ((n = fread(buf, 1, (size_t)1 << 16, f)) > 0) {
        if ((uint64_t)b.len + n > max_bytes) { free(buf); fclose(f); pchie_buf_free(&b); pchie_err_set(err, "%s is larger than expected", path); return false; }
        if (!pchie_buf_append(&b, buf, n)) { free(buf); fclose(f); pchie_buf_free(&b); pchie_err_set(err, "cannot read %s", path); return false; }
    }
    free(buf);
    const bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) { pchie_buf_free(&b); pchie_err_set(err, "cannot read %s", path); return false; }
    *out = b;
    return true;
}

static bool plain_name(const char *f, size_t n) {
    if (n == 0 || n > 255 || (n == 1 && f[0] == '.') || (n == 2 && f[0] == '.' && f[1] == '.')) return false;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = (unsigned char)f[i];
        if (c < 0x20 || c == 0x7F || c == '/' || c == '\\' || c == ':' || c == '"' || c == '<' || c == '>' || c == '|' ||
            c == '?' || c == '*')
            return false;
    }
    for (size_t i = 0; i + 1 < n; ++i)
        if (f[i] == '.' && f[i + 1] == '.') return false;
    return true;
}

static bool hex64(const char *s, size_t n) {
    if (n != 64) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

static char *dup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static void free_entries(pchie_ternary_entry *e, size_t n) {
    for (size_t i = 0; i < n; ++i) { free(e[i].name); free(e[i].file); }
    free(e);
}

void pchie_ternary_folder_init(pchie_ternary_folder *t) { memset(t, 0, sizeof *t); }

void pchie_ternary_folder_free(pchie_ternary_folder *t) {
    free(t->dir);
    free_entries(t->by_name, t->n);
    pchie_ternary_folder_init(t);
}

static void clear_entries(pchie_ternary_folder *t) {
    free_entries(t->by_name, t->n);
    t->by_name = NULL;
    t->n = 0;
    t->manifest_sha256[0] = 0;
}

bool pchie_ternary_folder_open(pchie_ternary_folder *t, const char *d, pchie_err *err) {
    free(t->dir);
    t->dir = dup_n(d, strlen(d));
    clear_entries(t);
    pchie_buf path, raw;
    pchie_buf_init(&path);
    pchie_buf_init(&raw);
    if (!t->dir || !pchie_buf_printf(&path, "%s/manifest.tsv", d)) { pchie_err_set(err, "out of memory"); return false; }
    bool ok = pchie_read_whole_file(pchie_buf_cstr(&path), 16u << 20, &raw, err);
    if (ok) ok = pchie_ternary_folder_parse(t, raw.data, raw.len, err);
    pchie_buf_free(&path);
    pchie_buf_free(&raw);
    return ok;
}

/* Column k of a tab-separated line [s, s+n). */
typedef struct span {
    const char *p;
    size_t n;
} span;

static bool span_is(span s, const char *lit) { return s.n == strlen(lit) && memcmp(s.p, lit, s.n) == 0; }

/* Splits on tabs into a growable array of spans. */
static bool split_tabs(const char *line, size_t n, span **cols, size_t *ncol, size_t *cap) {
    *ncol = 0;
    size_t p = 0;
    for (;;) {
        size_t q = p;
        while (q < n && line[q] != '\t') ++q;
        if (*ncol == *cap) {
            const size_t nc = *cap ? *cap * 2 : 8;
            span *s = (span *)realloc(*cols, nc * sizeof *s);
            if (!s) return false;
            *cols = s;
            *cap = nc;
        }
        (*cols)[(*ncol)++] = (span){line + p, q - p};
        if (q >= n) break;
        p = q + 1;
    }
    return true;
}

/* Open-addressing set of entry indices keyed by name (the std::map emplace check, in line order). */
typedef struct name_set {
    size_t *slot; /* index + 1, 0 = empty */
    size_t cap;   /* power of two */
} name_set;

static uint64_t fnv1a(const char *s) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (; *s; ++s) h = (h ^ (uint8_t)*s) * 0x100000001b3ull;
    return h;
}

/* 1 inserted, 0 already there, -1 out of memory. */
static int name_set_insert(name_set *s, const pchie_ternary_entry *e, size_t i) {
    if ((i + 1) * 2 > s->cap) {
        const size_t nc = s->cap ? s->cap * 2 : 64;
        size_t *ns = (size_t *)calloc(nc, sizeof *ns);
        if (!ns) return -1;
        for (size_t k = 0; k < s->cap; ++k)
            if (s->slot[k]) {
                size_t h = (size_t)fnv1a(e[s->slot[k] - 1].name) & (nc - 1);
                while (ns[h]) h = (h + 1) & (nc - 1);
                ns[h] = s->slot[k];
            }
        free(s->slot);
        s->slot = ns;
        s->cap = nc;
    }
    size_t h = (size_t)fnv1a(e[i].name) & (s->cap - 1);
    while (s->slot[h]) {
        if (strcmp(e[s->slot[h] - 1].name, e[i].name) == 0) return 0;
        h = (h + 1) & (s->cap - 1);
    }
    s->slot[h] = i + 1;
    return 1;
}

static int entry_cmp(const void *a, const void *b) {
    return strcmp(((const pchie_ternary_entry *)a)->name, ((const pchie_ternary_entry *)b)->name);
}

bool pchie_ternary_folder_parse(pchie_ternary_folder *t, const uint8_t *data, size_t n, pchie_err *err) {
    clear_entries(t);
    if (data == NULL && n != 0) { pchie_err_set(err, "no manifest"); return false; }
    if (n > (16u << 20)) { pchie_err_set(err, "manifest.tsv is larger than 16 MB"); return false; }
    uint8_t sha[32];
    pchie_sha256(data, n, sha);
    const char *text = (const char *)data;
    pchie_ternary_entry *entries = NULL; /* moved into by_name only when everything checks out */
    size_t ne = 0, cape = 0;
    span *col = NULL;
    size_t ncol = 0, capc = 0;
    size_t name_col = SIZE_MAX, sha_col = SIZE_MAX, file_col = SIZE_MAX, width = 0, line_no = 0, p = 0;
    name_set seen = {NULL, 0};
    bool ok = true;
    while (ok && p < n) {
        size_t e = p;
        while (e < n && text[e] != '\n') ++e;
        const char *line = text + p;
        size_t ln = e - p;
        p = e + 1;
        ++line_no;
        if (ln && line[ln - 1] == '\r') --ln;
        if (ln == 0) continue;
        if (memchr(line, 0, ln)) { pchie_err_set(err, "manifest.tsv has a NUL byte"); ok = false; break; }
        if (!split_tabs(line, ln, &col, &ncol, &capc)) { pchie_err_set(err, "out of memory"); ok = false; break; }
        if (name_col == SIZE_MAX) { /* the header row */
            for (size_t k = 0; k < ncol; ++k) {
                if (span_is(col[k], "name")) name_col = k;
                else if (span_is(col[k], "sha256")) sha_col = k;
                else if (span_is(col[k], "file")) file_col = k;
            }
            if (name_col == SIZE_MAX || sha_col == SIZE_MAX || file_col == SIZE_MAX) {
                pchie_err_set(err, "manifest.tsv has no name, sha256 and file columns");
                ok = false;
                break;
            }
            width = ncol;
            continue;
        }
        if (ncol != width) { pchie_err_set(err, "manifest.tsv line %zu has the wrong number of columns", line_no); ok = false; break; }
        const span nm = col[name_col], fl = col[file_col], sh = col[sha_col];
        if (nm.n == 0) { pchie_err_set(err, "manifest.tsv line %zu has no tensor name", line_no); ok = false; break; }
        if (!plain_name(fl.p, fl.n)) { pchie_err_set(err, "manifest.tsv line %zu names a file outside its folder", line_no); ok = false; break; }
        if (!hex64(sh.p, sh.n)) { pchie_err_set(err, "manifest.tsv line %zu has no valid sha256", line_no); ok = false; break; }
        if (ne == cape) {
            const size_t nc = cape ? cape * 2 : 16;
            pchie_ternary_entry *x = (pchie_ternary_entry *)realloc(entries, nc * sizeof *x);
            if (!x) { pchie_err_set(err, "out of memory"); ok = false; break; }
            entries = x;
            cape = nc;
        }
        pchie_ternary_entry *en = &entries[ne];
        en->name = dup_n(nm.p, nm.n);
        en->file = dup_n(fl.p, fl.n);
        memcpy(en->sha256, sh.p, 64);
        en->sha256[64] = 0;
        ++ne;
        if (!en->name || !en->file) { pchie_err_set(err, "out of memory"); ok = false; break; }
        const int ins = name_set_insert(&seen, entries, ne - 1);
        if (ins < 0) { pchie_err_set(err, "out of memory"); ok = false; break; }
        if (ins == 0) { pchie_err_set(err, "manifest.tsv names a tensor twice"); ok = false; break; }
    }
    free(col);
    free(seen.slot);
    if (ok && ne == 0) { pchie_err_set(err, "empty manifest"); ok = false; }
    if (ok) {
        qsort(entries, ne, sizeof *entries, entry_cmp); /* std::map order */
    }
    if (!ok) { free_entries(entries, ne); return false; }
    t->by_name = entries;
    t->n = ne;
    pchie_hex(sha, 32, t->manifest_sha256);
    return true;
}

const pchie_ternary_entry *pchie_ternary_folder_find(const pchie_ternary_folder *t, const char *name) {
    size_t lo = 0, hi = t->n;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const int c = strcmp(t->by_name[mid].name, name);
        if (c == 0) return &t->by_name[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

bool pchie_ternary_folder_read_verified(const pchie_ternary_folder *t, const char *name, uint64_t max_bytes,
                                        pchie_buf *out, pchie_err *err) {
    pchie_buf_free(out);
    const pchie_ternary_entry *it = pchie_ternary_folder_find(t, name);
    if (!it) { pchie_err_set(err, "the ternary folder has no %s", name); return false; }
    pchie_buf path, raw;
    pchie_buf_init(&path);
    pchie_buf_init(&raw);
    if (!pchie_buf_printf(&path, "%s/%s", t->dir ? t->dir : "", it->file)) { pchie_err_set(err, "out of memory"); return false; }
    const bool rd = pchie_read_whole_file(pchie_buf_cstr(&path), max_bytes, &raw, err);
    pchie_buf_free(&path);
    if (!rd) return false;
    uint8_t got[32];
    char gh[65];
    pchie_sha256(raw.data, raw.len, got);
    pchie_hex(got, 32, gh);
    if (strcmp(gh, it->sha256) != 0) { pchie_buf_free(&raw); pchie_err_set(err, "%s: SHA-256 differs from manifest.tsv", it->file); return false; }
    *out = raw;
    return true;
}
