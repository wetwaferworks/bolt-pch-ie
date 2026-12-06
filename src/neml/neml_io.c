#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
/* Bolt PCHIE (C port) - NEML journal, store, write_receipt, Snapshot::take, chat notes, digest and inject
 * gates (NemlJournal.h, NemlStore.h, digest in NemlLedger.h, NemlInject.h, 7227c05).
 * No OS file lock: see docs/notes/locks-and-backends.md. Coordinator thread for a given ledger file.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/neml.h"
#include "pchie_c/sha256.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define JMAX_PAYLOAD 8192
#define JMAX_BYTES ((size_t)1 << 30)

/* Concatenate a, sep, b into out without truncation. Returns false if it would not fit. */
static bool path_concat2(char *out, size_t cap, const char *a, const char *b, char sep) {
    const size_t na = strlen(a), nb = strlen(b);
    if (na + 1 + nb + 1 > cap) return false;
    memcpy(out, a, na);
    out[na] = sep;
    memcpy(out + na + 1, b, nb + 1);
    return true;
}

/* Copy in into out without truncation. */
static bool path_copy(char *out, size_t cap, const char *in) {
    const size_t n = strlen(in);
    if (n + 1 > cap) return false;
    memcpy(out, in, n + 1);
    return true;
}

/* Build "<journal>.torn-<stamp>[-k].bak" without truncation. */
static bool torn_bak_path(char *out, size_t cap, const char *journal, const char *stamp, int k) {
    char suf[64];
    const int sn = (k) ? snprintf(suf, sizeof suf, ".torn-%s-%d.bak", stamp, k)
                       : snprintf(suf, sizeof suf, ".torn-%s.bak", stamp);
    if (sn < 0 || (size_t)sn >= sizeof suf) return false;
    const size_t jl = strlen(journal);
    if (jl + (size_t)sn + 1 > cap) return false;
    memcpy(out, journal, jl);
    memcpy(out + jl, suf, (size_t)sn + 1);
    return true;
}

static void why_set(char *why, size_t cap, const char *fmt, ...) {
    if (!why || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(why, cap, fmt, ap);
    va_end(ap);
}

void pchie_neml_hex_of(const uint8_t *p, size_t n, pchie_buf *out) {
    out->len = 0;
    if (!pchie_buf_reserve(out, n * 2 + 1)) return;
    pchie_hex(p, n, (char *)out->data);
    out->len = n * 2;
}
void pchie_neml_sha_hex(const uint8_t *p, size_t n, char out[65]) {
    uint8_t h[32];
    pchie_sha256(p, n, h);
    pchie_hex(h, 32, out);
}
const char *pchie_neml_zero_sha(void) {
    static char z[65];
    if (!z[0]) memset(z, '0', 64);
    return z;
}

static int hex_digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : (c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1);
}
static bool is_hex64(const char *s, size_t n) {
    if (n != 64) return false;
    for (size_t i = 0; i < n; ++i)
        if (hex_digit(s[i]) < 0) return false;
    return true;
}
static bool unhex(const char *s, size_t n, uint8_t **out, size_t *on) {
    *out = NULL;
    *on = 0;
    if (n % 2) return false;
    uint8_t *p = n ? (uint8_t *)malloc(n / 2) : (uint8_t *)malloc(1);
    if (!p) return false;
    for (size_t i = 0; i < n / 2; ++i) {
        const int a = hex_digit(s[2 * i]), b = hex_digit(s[2 * i + 1]);
        if (a < 0 || b < 0) { free(p); return false; }
        p[i] = (uint8_t)(a * 16 + b);
    }
    *out = p;
    *on = n / 2;
    return true;
}

static void path_join(char *out, size_t cap, const char *dir, const char *name) {
#ifdef _WIN32
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    size_t n = strlen(dir);
    const bool has = n && (dir[n - 1] == '/' || dir[n - 1] == '\\');
    snprintf(out, cap, "%s%s%s", dir, has ? "" : (char[]){sep, 0}, name);
}

static bool mkdir_one(const char *p) {
#ifdef _WIN32
    return _mkdir(p) == 0 || errno == EEXIST;
#else
    return mkdir(p, 0777) == 0 || errno == EEXIST;
#endif
}
static bool mkdir_p(const char *dir) {
    if (!dir || !dir[0]) return false;
    char buf[PCHIE_NEML_PATH_MAX];
    snprintf(buf, sizeof buf, "%s", dir);
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '/' || buf[n - 1] == '\\')) buf[--n] = 0;
    for (size_t i = 1; i <= n; ++i) {
        if (buf[i] == '/' || buf[i] == '\\' || i == n) {
            char c = buf[i];
            buf[i] = 0;
            if (buf[0] && !mkdir_one(buf)) return false;
            buf[i] = c;
        }
    }
    return true;
}

void pchie_neml_config_init(pchie_neml_config *c) {
    memset(c, 0, sizeof *c);
    c->record = true;
    c->memory_prior = true;
    c->chat_writeback = false;
}
bool pchie_neml_env_flag(const char *name, bool dflt) {
    const char *v = getenv(name);
    if (!v || !v[0]) return dflt;
    if (!strcmp(v, "0") || !strcmp(v, "off") || !strcmp(v, "OFF") || !strcmp(v, "false") || !strcmp(v, "no")) return false;
    if (!strcmp(v, "1") || !strcmp(v, "on") || !strcmp(v, "ON") || !strcmp(v, "true") || !strcmp(v, "yes")) return true;
    return dflt;
}
void pchie_neml_default_dir(char *out, size_t cap) {
#ifdef _WIN32
    const char *la = getenv("LOCALAPPDATA");
    if (la && la[0]) { snprintf(out, cap, "%s\\BoltPCHIE\\neml", la); return; }
#endif
    const char *x = getenv("XDG_DATA_HOME");
    if (x && x[0]) {
#ifdef _WIN32
        snprintf(out, cap, "%s\\bolt-pchie\\neml", x);
#else
        snprintf(out, cap, "%s/bolt-pchie/neml", x);
#endif
        return;
    }
    const char *h = getenv("HOME");
    if (h && h[0]) {
#ifdef _WIN32
        snprintf(out, cap, "%s\\.local\\share\\bolt-pchie\\neml", h);
#else
        snprintf(out, cap, "%s/.local/share/bolt-pchie/neml", h);
#endif
        return;
    }
#ifdef _WIN32
    const char *tmp = getenv("TEMP");
    snprintf(out, cap, "%s\\bolt-pchie-neml", tmp && tmp[0] ? tmp : ".");
#else
    snprintf(out, cap, "/tmp/bolt-pchie-neml");
#endif
}
void pchie_neml_config_from_env(pchie_neml_config *c) {
    pchie_neml_config_init(c);
    c->record = pchie_neml_env_flag("PCHIE_NEML", true);
    c->memory_prior = pchie_neml_env_flag("PCHIE_NEML_REASON", true);
    c->chat_writeback = pchie_neml_env_flag("PCHIE_NEML_CHAT_WRITEBACK", false);
    const char *d = getenv("PCHIE_NEML_DIR");
    if (d && d[0]) snprintf(c->dir, sizeof c->dir, "%s", d);
}
void pchie_neml_resolved_dir(const pchie_neml_config *c, char *out, size_t cap) {
    if (c->dir[0]) snprintf(out, cap, "%s", c->dir);
    else pchie_neml_default_dir(out, cap);
}
pchie_neml_config *pchie_neml_process_config(void) {
    static pchie_neml_config c;
    static bool once;
    if (!once) { pchie_neml_config_from_env(&c); once = true; }
    return &c;
}
int pchie_neml_parse_flag(int argc, char **argv, int i, pchie_neml_config *c) {
    if (!argv[i]) return 0;
    const char *k = argv[i];
    if (strcmp(k, "--neml") && strcmp(k, "--neml-reason") && strcmp(k, "--neml-chat-writeback")) return 0;
    if (i + 1 >= argc) return -1;
    const char *v = argv[i + 1];
    const bool on = !strcmp(v, "on"), off = !strcmp(v, "off");
    if (!strcmp(k, "--neml")) {
        if (on) c->record = true;
        else if (off) c->record = false;
        else {
            c->record = true;
            snprintf(c->dir, sizeof c->dir, "%s", v);
        }
        return 2;
    }
    if (!on && !off) return -1;
    if (!strcmp(k, "--neml-reason")) c->memory_prior = on;
    else c->chat_writeback = on;
    return 2;
}
bool pchie_neml_apply_cli(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        const int n = pchie_neml_parse_flag(argc, argv, i, pchie_neml_process_config());
        if (n < 0) return false;
        if (n > 0) i += n - 1;
    }
    return true;
}
void pchie_neml_ring_path(const pchie_neml_config *c, char *out, size_t cap) {
    char d[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, d, sizeof d);
    path_join(out, cap, d, "nemo_episodic.bin");
}
void pchie_neml_ring_journal_path(const pchie_neml_config *c, char *out, size_t cap) {
    char d[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, d, sizeof d);
    path_join(out, cap, d, "nemo_episodic.journal");
}
void pchie_neml_priors_path(const pchie_neml_config *c, char *out, size_t cap) {
    char d[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, d, sizeof d);
    path_join(out, cap, d, "nemo_priors.txt");
}
void pchie_neml_chat_path(const pchie_neml_config *c, char *out, size_t cap) {
    char d[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, d, sizeof d);
    path_join(out, cap, d, "nemo_chat_notes.bin");
}
void pchie_neml_chat_journal_path(const pchie_neml_config *c, char *out, size_t cap) {
    char d[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, d, sizeof d);
    path_join(out, cap, d, "nemo_chat_notes.journal");
}

void pchie_neml_writer_init(pchie_neml_writer *w) {
    memset(w, 0, sizeof *w);
    w->fd = -1;
}
bool pchie_neml_writer_acquire(pchie_neml_writer *w, const char *dir, const char *name) {
    pchie_neml_writer_init(w);
    if (!name) name = "nemo_episodic.lock";
    path_join(w->path, sizeof w->path, dir, name);
#ifdef _WIN32
    int fd = -1;
    if (_sopen_s(&fd, w->path, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT, _SH_DENYNO, _S_IREAD | _S_IWRITE) != 0 ||
        fd < 0)
        return false;
    w->fd = fd;
#else
    const int fd = open(w->path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    w->fd = fd;
#endif
    w->held = true;
    return true;
}
void pchie_neml_writer_release(pchie_neml_writer *w) {
    if (!w) return;
    if (w->fd >= 0) {
#ifdef _WIN32
        _close(w->fd);
#else
        close(w->fd);
#endif
        w->fd = -1;
    }
    if (w->held && w->path[0]) remove(w->path);
    w->held = false;
    w->path[0] = 0;
}

static bool flush_and_close_file(FILE *f) {
    bool ok = fflush(f) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(f)) == 0;
#else
    ok = ok && fsync(fileno(f)) == 0;
#endif
    return fclose(f) == 0 && ok;
}
bool pchie_neml_write_file_atomic(const char *path, const uint8_t *b, size_t n) {
    char tmp[PCHIE_NEML_PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    const bool ok = n == 0 || fwrite(b, 1, n, f) == n;
    const bool closed = flush_and_close_file(f);
    if (!ok || !closed) { remove(tmp); return false; }
    if (rename(tmp, path) != 0) { remove(tmp); return false; }
    return true;
}

static bool read_file_checked(const char *p, pchie_buf *out, bool *exists) {
    out->len = 0;
    struct stat st;
    if (stat(p, &st) != 0) {
        *exists = false;
        return errno == ENOENT;
    }
    *exists = true;
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    bool ok = true;
    uint8_t buf[65536];
    for (;;) {
        const size_t n = fread(buf, 1, sizeof buf, f);
        if (n && !pchie_buf_append(out, buf, n)) { ok = false; break; }
        if (out->len > JMAX_BYTES) { ok = false; break; }
        if (n < sizeof buf) { ok = !ferror(f); break; }
    }
    fclose(f);
    return ok;
}
bool pchie_neml_read_file(const char *path, pchie_buf *out) {
    bool ex = false;
    out->len = 0;
    if (!read_file_checked(path, out, &ex)) return !ex;
    return true;
}

static bool journal_append(const char *path, const char *line, char *why, size_t why_cap) {
#ifdef _WIN32
    int fd = -1;
    if (_sopen_s(&fd, path, _O_WRONLY | _O_CREAT | _O_APPEND | _O_BINARY | _O_NOINHERIT, _SH_DENYNO, _S_IREAD | _S_IWRITE) != 0 ||
        fd < 0) {
        why_set(why, why_cap, "cannot open the journal %s", path);
        return false;
    }
    const __int64 start = _lseeki64(fd, 0, SEEK_END);
    const size_t n = strlen(line);
    const int w = start >= 0 ? _write(fd, line, (unsigned)n) : -1;
    bool ok = start >= 0 && w >= 0 && (size_t)w == n && _commit(fd) == 0;
    if (!ok && start >= 0) { (void)_chsize_s(fd, start); (void)_commit(fd); }
    _close(fd);
#else
    const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) { why_set(why, why_cap, "cannot open the journal %s", path); return false; }
    const off_t start = lseek(fd, 0, SEEK_END);
    const size_t n = strlen(line);
    const ssize_t w = start >= 0 ? write(fd, line, n) : -1;
    bool ok = start >= 0 && w >= 0 && (size_t)w == n && fsync(fd) == 0;
    if (!ok && start >= 0) {
        if (ftruncate(fd, start) != 0) { /* best-effort rewind */ }
        if (fsync(fd) != 0) { /* best-effort */ }
    }
    close(fd);
#endif
    if (!ok) why_set(why, why_cap, "writing the journal %s failed; it was cut back to where it was", path);
    return ok;
}

static bool journal_line(uint64_t seq, char kind, const char *prev, const uint8_t *payload, size_t n,
                         const char *state_sha, pchie_buf *out) {
    out->len = 0;
    pchie_buf hex;
    pchie_buf_init(&hex);
    pchie_neml_hex_of(payload, n, &hex);
    bool ok = pchie_buf_printf(out, "NEJ1|%llu|%c|%s|%s|%s", (unsigned long long)seq, kind, prev,
                               pchie_buf_cstr(&hex), state_sha);
    char sha[65];
    pchie_neml_sha_hex(out->data, out->len, sha);
    ok = ok && pchie_buf_printf(out, "|%s\n", sha);
    pchie_buf_free(&hex);
    return ok;
}

typedef struct {
    uint64_t records;
    char head[65];
    pchie_buf state, prev_state;
    char state_sha[65], prev_state_sha[65];
    char (*line_sha)[65];
    size_t n_line_sha, cap_line_sha;
    size_t good_bytes;
    bool torn;
} journal_view;

static void jv_init(journal_view *v) {
    memset(v, 0, sizeof *v);
    snprintf(v->head, sizeof v->head, "%s", pchie_neml_zero_sha());
    pchie_buf_init(&v->state);
    pchie_buf_init(&v->prev_state);
}
static void jv_free(journal_view *v) {
    pchie_buf_free(&v->state);
    pchie_buf_free(&v->prev_state);
    free(v->line_sha);
    memset(v, 0, sizeof *v);
}
static bool jv_push_sha(journal_view *v, const char *sha) {
    if (v->n_line_sha == v->cap_line_sha) {
        const size_t c = v->cap_line_sha ? v->cap_line_sha * 2 : 16;
        char (*p)[65] = realloc(v->line_sha, c * 65);
        if (!p) return false;
        v->line_sha = p;
        v->cap_line_sha = c;
    }
    snprintf(v->line_sha[v->n_line_sha++], 65, "%s", sha);
    return true;
}

static bool journal_check(const uint8_t *b, size_t nb, pchie_neml_journal_apply apply, journal_view *v, char *why,
                          size_t why_cap) {
    jv_free(v);
    jv_init(v);
    size_t at = 0;
    const char *s = (const char *)b;
    while (at < nb) {
        const void *nl = memchr(s + at, '\n', nb - at);
        if (!nl) {
            const size_t n = nb - at;
            static const char kMagic[] = "NEJ1|";
            const size_t m = n < 5 ? n : 5;
            if (memcmp(s + at, kMagic, m) != 0) {
                why_set(why, why_cap, "the journal ends in bytes that are not part of a record");
                return false;
            }
            v->torn = true;
            return true;
        }
        const size_t end = (size_t)((const char *)nl - s);
        const char *p = s + at;
        const size_t n = end - at;
        char where[64];
        snprintf(where, sizeof where, "journal record %llu: ", (unsigned long long)v->records);
        size_t f0[7], fl[7], nf = 0, st = 0;
        for (size_t i = 0; i <= n; ++i) {
            if (i == n || p[i] == '|') {
                if (nf == 7) { why_set(why, why_cap, "%stoo many fields", where); return false; }
                f0[nf] = st;
                fl[nf] = i - st;
                ++nf;
                st = i + 1;
            }
        }
        if (nf != 7) { why_set(why, why_cap, "%swrong number of fields", where); return false; }
        if (fl[0] != 4 || memcmp(p, "NEJ1", 4) != 0) { why_set(why, why_cap, "%snot a NEJ1 record", where); return false; }
        if (fl[1] == 0 || fl[1] > 20 || (fl[1] > 1 && p[f0[1]] == '0')) {
            why_set(why, why_cap, "%sbad record number", where);
            return false;
        }
        uint64_t seq = 0;
        for (size_t i = 0; i < fl[1]; ++i) {
            const char c = p[f0[1] + i];
            if (c < '0' || c > '9') { why_set(why, why_cap, "%sbad record number", where); return false; }
            const uint64_t d = (uint64_t)(c - '0');
            if (seq > (UINT64_MAX - d) / 10) { why_set(why, why_cap, "%sbad record number", where); return false; }
            seq = seq * 10 + d;
        }
        if (seq != v->records) {
            why_set(why, why_cap, "%sout of order (says %llu)", where, (unsigned long long)seq);
            return false;
        }
        if (fl[2] != 1) { why_set(why, why_cap, "%sbad kind", where); return false; }
        const char kind = p[f0[2]];
        if ((v->records == 0) != (kind == 'G')) {
            why_set(why, why_cap, "%s%s", where,
                    kind == 'G' ? "a second starting record" : "the first record must be the starting record");
            return false;
        }
        if (kind != 'G' && kind != 'R' && kind != 'C') { why_set(why, why_cap, "%sunknown kind", where); return false; }
        if (!is_hex64(p + f0[3], fl[3]) || memcmp(p + f0[3], v->head, 64) != 0) {
            why_set(why, why_cap, "%sdoes not chain to the record before", where);
            return false;
        }
        if (fl[4] > 2 * JMAX_PAYLOAD) { why_set(why, why_cap, "%spayload too large", where); return false; }
        uint8_t *payload = NULL;
        size_t pn = 0;
        if (!unhex(p + f0[4], fl[4], &payload, &pn)) { why_set(why, why_cap, "%sbad payload", where); return false; }
        if (!is_hex64(p + f0[5], fl[5]) || !is_hex64(p + f0[6], fl[6])) {
            free(payload);
            why_set(why, why_cap, "%sbad hash field", where);
            return false;
        }
        const size_t body_n = f0[6] - 1;
        char got[65];
        pchie_neml_sha_hex((const uint8_t *)p, body_n, got);
        if (memcmp(got, p + f0[6], 64) != 0) {
            free(payload);
            why_set(why, why_cap, "%sits hash does not match its contents", where);
            return false;
        }
        pchie_buf next;
        pchie_buf_init(&next);
        if (kind == 'G') {
            if (pn && !pchie_buf_append(&next, payload, pn)) { free(payload); pchie_buf_free(&next); return false; }
        } else {
            if (v->state.len && !pchie_buf_append(&next, v->state.data, v->state.len)) {
                free(payload);
                pchie_buf_free(&next);
                return false;
            }
            char w[PCHIE_NEML_WHY_MAX];
            w[0] = 0;
            if (!apply(kind, payload, pn, &next, w, sizeof w)) {
                why_set(why, why_cap, "%s%s", where, w);
                free(payload);
                pchie_buf_free(&next);
                return false;
            }
        }
        free(payload);
        char ss[65];
        pchie_neml_sha_hex(next.data, next.len, ss);
        if (memcmp(ss, p + f0[5], 64) != 0) {
            why_set(why, why_cap, "%sreplaying it does not give the state it records", where);
            pchie_buf_free(&next);
            return false;
        }
        pchie_buf_swap(&v->prev_state, &v->state);
        { char tmp[65]; memcpy(tmp, v->prev_state_sha, 65); memcpy(v->prev_state_sha, v->state_sha, 65); memcpy(v->state_sha, tmp, 65); }
        pchie_buf_swap(&v->state, &next);
        pchie_buf_free(&next);
        snprintf(v->state_sha, sizeof v->state_sha, "%s", ss);
        memcpy(v->head, p + f0[6], 64);
        v->head[64] = 0;
        if (!jv_push_sha(v, v->head)) { pchie_buf_free(&next); return false; }
        ++v->records;
        at = end + 1;
        v->good_bytes = at;
    }
    return true;
}

void pchie_neml_loaded_init(pchie_neml_loaded *ld) {
    memset(ld, 0, sizeof *ld);
    pchie_buf_init(&ld->state);
    snprintf(ld->head, sizeof ld->head, "%s", pchie_neml_zero_sha());
}
void pchie_neml_loaded_free(pchie_neml_loaded *ld) {
    if (!ld) return;
    pchie_buf_free(&ld->state);
    free(ld->line_sha);
    memset(ld, 0, sizeof *ld);
}

static bool copy_shas(pchie_neml_loaded *out, journal_view *v) {
    free(out->line_sha);
    out->line_sha = NULL;
    out->n_line_sha = out->cap_line_sha = 0;
    if (!v->n_line_sha) return true;
    out->line_sha = malloc(v->n_line_sha * 65);
    if (!out->line_sha) return false;
    memcpy(out->line_sha, v->line_sha, v->n_line_sha * 65);
    out->n_line_sha = out->cap_line_sha = v->n_line_sha;
    return true;
}

bool pchie_neml_load_checked(const pchie_neml_save_file *sf, pchie_neml_loaded *out, char *why, size_t why_cap) {
    pchie_neml_loaded_free(out);
    pchie_neml_loaded_init(out);
    pchie_buf raw, jb;
    pchie_buf_init(&raw);
    pchie_buf_init(&jb);
    bool raw_exists = false, j_exists = false;
    if (!read_file_checked(sf->file, &raw, &raw_exists)) {
        why_set(why, why_cap, "cannot read %s", sf->file);
        pchie_buf_free(&raw);
        pchie_buf_free(&jb);
        return false;
    }
    if (!read_file_checked(sf->journal, &jb, &j_exists)) {
        why_set(why, why_cap, "cannot read %s", sf->journal);
        pchie_buf_free(&raw);
        pchie_buf_free(&jb);
        return false;
    }
    journal_view v;
    jv_init(&v);
    char jwhy[PCHIE_NEML_WHY_MAX];
    jwhy[0] = 0;
    if (!journal_check(jb.data, jb.len, sf->apply, &v, jwhy, sizeof jwhy)) {
        why_set(why, why_cap, "%s: %s", sf->journal, jwhy);
        jv_free(&v);
        pchie_buf_free(&raw);
        pchie_buf_free(&jb);
        return false;
    }
    if (v.torn) {
        why_set(why, why_cap,
                "%s ends in a torn line (a save that was cut short); pchie_neml --repair-tail cuts it off after checking the rest",
                sf->journal);
        jv_free(&v);
        pchie_buf_free(&raw);
        pchie_buf_free(&jb);
        return false;
    }
    if (v.records == 0) {
        if (raw_exists && raw.len && sf->journaled(raw.data, raw.len)) {
            why_set(why, why_cap, "%s was written with a journal, but %s is missing or empty", sf->file, sf->journal);
            jv_free(&v);
            pchie_buf_free(&raw);
            pchie_buf_free(&jb);
            return false;
        }
        if (!sf->valid(raw.data, raw.len)) {
            why_set(why, why_cap, "unreadable ledger %s", sf->file);
            jv_free(&v);
            pchie_buf_free(&raw);
            pchie_buf_free(&jb);
            return false;
        }
        pchie_buf_swap(&out->state, &raw);
        jv_free(&v);
        pchie_buf_free(&raw);
        pchie_buf_free(&jb);
        return true;
    }
    out->has_journal = true;
    out->records = v.records;
    snprintf(out->head, sizeof out->head, "%s", v.head);
    copy_shas(out, &v);
    char rs[65];
    pchie_neml_sha_hex(raw.data, raw.len, rs);
    if (!strcmp(rs, v.state_sha)) {
        pchie_buf_swap(&out->state, &raw);
        jv_free(&v);
        pchie_buf_free(&raw);
        pchie_buf_free(&jb);
        return true;
    }
    if (v.records >= 2 && !strcmp(rs, v.prev_state_sha)) {
        pchie_buf_swap(&out->state, &v.state);
        out->pending = true;
        jv_free(&v);
        pchie_buf_free(&raw);
        pchie_buf_free(&jb);
        return true;
    }
    why_set(why, why_cap,
            "%s does not match its journal (%llu records, last %.16s): it was changed, replaced or removed outside PCHIE",
            sf->file, (unsigned long long)v.records, v.head);
    jv_free(&v);
    pchie_buf_free(&raw);
    pchie_buf_free(&jb);
    return false;
}

bool pchie_neml_save_checked(const pchie_neml_save_file *sf, pchie_neml_loaded *ld, char kind, const uint8_t *payload,
                             size_t n, pchie_buf *new_state, char *why, size_t why_cap) {
    new_state->len = 0;
    if (ld->state.len && !pchie_buf_append(new_state, ld->state.data, ld->state.len)) return false;
    if (!sf->apply(kind, payload, n, new_state, why, why_cap)) return false;
    if (!ld->has_journal) {
        pchie_buf g;
        pchie_buf_init(&g);
        char st[65];
        pchie_neml_sha_hex(ld->state.data, ld->state.len, st);
        if (!journal_line(0, 'G', pchie_neml_zero_sha(), ld->state.data, ld->state.len, st, &g) ||
            !journal_append(sf->journal, pchie_buf_cstr(&g), why, why_cap)) {
            pchie_buf_free(&g);
            return false;
        }
        ld->has_journal = true;
        ld->records = 1;
        /* head = sha of body = line without trailing |sha\n (66 chars) */
        const size_t body = g.len >= 66 ? g.len - 66 : 0;
        pchie_neml_sha_hex(g.data, body, ld->head);
        if (ld->n_line_sha == ld->cap_line_sha) {
            const size_t c = ld->cap_line_sha ? ld->cap_line_sha * 2 : 8;
            char (*p)[65] = realloc(ld->line_sha, c * 65);
            if (!p) { pchie_buf_free(&g); return false; }
            ld->line_sha = p;
            ld->cap_line_sha = c;
        }
        snprintf(ld->line_sha[ld->n_line_sha++], 65, "%s", ld->head);
        pchie_buf_free(&g);
    }
    pchie_buf line;
    pchie_buf_init(&line);
    char ns[65];
    pchie_neml_sha_hex(new_state->data, new_state->len, ns);
    if (!journal_line(ld->records, kind, ld->head, payload, n, ns, &line) ||
        !journal_append(sf->journal, pchie_buf_cstr(&line), why, why_cap)) {
        pchie_buf_free(&line);
        return false;
    }
    const size_t body = line.len >= 66 ? line.len - 66 : 0;
    pchie_neml_sha_hex(line.data, body, ld->head);
    if (ld->n_line_sha == ld->cap_line_sha) {
        const size_t c = ld->cap_line_sha ? ld->cap_line_sha * 2 : 8;
        char (*p)[65] = realloc(ld->line_sha, c * 65);
        if (!p) { pchie_buf_free(&line); return false; }
        ld->line_sha = p;
        ld->cap_line_sha = c;
    }
    snprintf(ld->line_sha[ld->n_line_sha++], 65, "%s", ld->head);
    ++ld->records;
    ld->state.len = 0;
    if (new_state->len && !pchie_buf_append(&ld->state, new_state->data, new_state->len)) {
        pchie_buf_free(&line);
        return false;
    }
    ld->pending = true;
    pchie_buf_free(&line);
    if (!pchie_neml_write_file_atomic(sf->file, new_state->data, new_state->len)) {
        why_set(why, why_cap, "the journal has the record, but rewriting %s failed (the next save completes it)", sf->file);
        return false;
    }
    ld->pending = false;
    return true;
}

bool pchie_neml_journal_repair_tail(const pchie_neml_save_file *sf, size_t *removed, char *backup, size_t backup_cap,
                                    char *why, size_t why_cap) {
    if (removed) *removed = 0;
    if (backup && backup_cap) backup[0] = 0;
    pchie_buf jb;
    pchie_buf_init(&jb);
    bool exists = false;
    if (!read_file_checked(sf->journal, &jb, &exists) || !exists) {
        why_set(why, why_cap, "cannot read %s", sf->journal);
        pchie_buf_free(&jb);
        return false;
    }
    journal_view v;
    jv_init(&v);
    char jwhy[PCHIE_NEML_WHY_MAX];
    jwhy[0] = 0;
    if (!journal_check(jb.data, jb.len, sf->apply, &v, jwhy, sizeof jwhy)) {
        why_set(why, why_cap, "%s: %s; not repaired", sf->journal, jwhy);
        jv_free(&v);
        pchie_buf_free(&jb);
        return false;
    }
    if (!v.torn) {
        why_set(why, why_cap, "%s has no torn line; nothing to repair", sf->journal);
        jv_free(&v);
        pchie_buf_free(&jb);
        return false;
    }
    const time_t t = time(NULL);
    char stamp[32];
    struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    strftime(stamp, sizeof stamp, "%Y%m%dT%H%M%SZ", &tmv);
    char name[PCHIE_NEML_PATH_MAX];
    bool got = false;
    for (int k = 0; k < 100 && !got; ++k) {
        if (!torn_bak_path(name, sizeof name, sf->journal, stamp, k)) continue;
        FILE *f = fopen(name, "wbx");
        if (!f) continue;
        const bool wrote = fwrite(jb.data, 1, jb.len, f) == jb.len;
        const bool ok = flush_and_close_file(f) && wrote;
        if (!ok) {
            remove(name);
            why_set(why, why_cap, "cannot write the backup %s", name);
            jv_free(&v);
            pchie_buf_free(&jb);
            return false;
        }
        if (backup && backup_cap) snprintf(backup, backup_cap, "%s", name);
        got = true;
    }
    if (!got) {
        why_set(why, why_cap, "cannot make a backup next to %s", sf->journal);
        jv_free(&v);
        pchie_buf_free(&jb);
        return false;
    }
#ifdef _WIN32
    int fd = -1;
    bool trunc_ok = _sopen_s(&fd, sf->journal, _O_RDWR | _O_BINARY, _SH_DENYNO, _S_IREAD | _S_IWRITE) == 0 && fd >= 0 &&
                    _chsize_s(fd, (__int64)v.good_bytes) == 0;
    if (fd >= 0) _close(fd);
#else
    const bool trunc_ok = truncate(sf->journal, (off_t)v.good_bytes) == 0;
#endif
    if (!trunc_ok) {
        why_set(why, why_cap, "cutting %s failed: %s", sf->journal, strerror(errno));
        jv_free(&v);
        pchie_buf_free(&jb);
        return false;
    }
    if (removed) *removed = jb.len - v.good_bytes;
    jv_free(&v);
    pchie_buf_free(&jb);
    return true;
}

bool pchie_neml_ring_apply(char kind, const uint8_t *payload, size_t n, pchie_buf *state, char *why, size_t why_cap) {
    if (kind != 'R') { why_set(why, why_cap, "not a receipt record"); return false; }
    if (n != sizeof(pchie_neml_receipt)) { why_set(why, why_cap, "a receipt record must hold 256 bytes"); return false; }
    pchie_neml_ring ring;
    if (!pchie_neml_ring_parse(&ring, state->data, state->len)) {
        why_set(why, why_cap, "the ring before this record is unreadable");
        return false;
    }
    pchie_neml_receipt r;
    memcpy(&r, payload, sizeof r);
    if (r.run_id != (uint32_t)(pchie_neml_ring_total(&ring) + 1)) {
        why_set(why, why_cap, "the receipt is not the next run");
        return false;
    }
    pchie_neml_ring_append(&ring, r);
    ring.h.flags |= PCHIE_NEML_RING_JOURNALED;
    uint8_t bytes[PCHIE_NEML_RING_BYTES];
    pchie_neml_ring_bytes(&ring, bytes);
    state->len = 0;
    return pchie_buf_append(state, bytes, PCHIE_NEML_RING_BYTES);
}
static bool ring_valid(const uint8_t *b, size_t n) {
    pchie_neml_ring r;
    return pchie_neml_ring_parse(&r, b, n);
}
static bool ring_journaled(const uint8_t *b, size_t n) {
    return n == PCHIE_NEML_RING_BYTES && memcmp(b, "NEML0002", 8) == 0 && (b[20] & PCHIE_NEML_RING_JOURNALED);
}
void pchie_neml_ring_save(const pchie_neml_config *c, pchie_neml_save_file *sf) {
    memset(sf, 0, sizeof *sf);
    pchie_neml_ring_path(c, sf->file, sizeof sf->file);
    pchie_neml_ring_journal_path(c, sf->journal, sizeof sf->journal);
    sf->apply = pchie_neml_ring_apply;
    sf->valid = ring_valid;
    sf->journaled = ring_journaled;
}

static uint64_t chat_total(const uint8_t *b, size_t n) {
    if (n < 14) return 0;
    uint32_t lo = 0;
    uint16_t hi = 0;
    memcpy(&lo, b + 8, 4);
    memcpy(&hi, b + 12, 2);
    return ((uint64_t)hi << 32) | lo;
}
static bool chat_valid(const uint8_t *b, size_t n) {
    return n == 0 || (n == PCHIE_NEML_CHAT_BYTES && memcmp(b, "NEMLCHT1", 8) == 0);
}
static bool chat_journaled(const uint8_t *b, size_t n) {
    return n == PCHIE_NEML_CHAT_BYTES && (b[14] & PCHIE_NEML_RING_JOURNALED);
}
bool pchie_neml_chat_apply(char kind, const uint8_t *payload, size_t n, pchie_buf *state, char *why, size_t why_cap) {
    if (kind != 'C') { why_set(why, why_cap, "not a chat note record"); return false; }
    if (n != PCHIE_NEML_CHAT_NOTE_BYTES || (n && payload[n - 1] != 0)) {
        why_set(why, why_cap, "a chat note record must hold 64 bytes ending in 0");
        return false;
    }
    if (!chat_valid(state->data, state->len)) {
        why_set(why, why_cap, "the chat notes before this record are unreadable");
        return false;
    }
    if (state->len == 0) {
        if (!pchie_buf_reserve(state, PCHIE_NEML_CHAT_BYTES)) return false;
        memset(state->data, 0, PCHIE_NEML_CHAT_BYTES);
        memcpy(state->data, "NEMLCHT1", 8);
        state->len = PCHIE_NEML_CHAT_BYTES;
    }
    const uint64_t total = chat_total(state->data, state->len);
    if (total >= ((uint64_t)1 << 48) - 1) { why_set(why, why_cap, "the chat note count is full"); return false; }
    memcpy(state->data + 16 + (size_t)(total % PCHIE_NEML_CAP) * PCHIE_NEML_CHAT_NOTE_BYTES, payload,
           PCHIE_NEML_CHAT_NOTE_BYTES);
    const uint64_t t = total + 1;
    const uint32_t lo = (uint32_t)t;
    const uint16_t hi = (uint16_t)(t >> 32);
    memcpy(state->data + 8, &lo, 4);
    memcpy(state->data + 12, &hi, 2);
    state->data[14] |= PCHIE_NEML_RING_JOURNALED;
    return true;
}
void pchie_neml_chat_save(const pchie_neml_config *c, pchie_neml_save_file *sf) {
    memset(sf, 0, sizeof *sf);
    pchie_neml_chat_path(c, sf->file, sizeof sf->file);
    pchie_neml_chat_journal_path(c, sf->journal, sizeof sf->journal);
    sf->apply = pchie_neml_chat_apply;
    sf->valid = chat_valid;
    sf->journaled = chat_journaled;
}

bool pchie_neml_load_ring(const pchie_neml_config *c, pchie_neml_ring *r, char *err, size_t err_cap, pchie_neml_loaded *ld) {
    pchie_neml_loaded tmp, *L = ld ? ld : &tmp;
    if (!ld) pchie_neml_loaded_init(&tmp);
    char why[PCHIE_NEML_WHY_MAX];
    why[0] = 0;
    pchie_neml_ring_clear(r);
    pchie_neml_save_file sf;
    pchie_neml_ring_save(c, &sf);
    const bool ok = pchie_neml_load_checked(&sf, L, why, sizeof why) && pchie_neml_ring_parse(r, L->state.data, L->state.len);
    if (!ok) {
        pchie_neml_ring_clear(r);
        if (err && err_cap) {
            if (why[0]) snprintf(err, err_cap, "%s", why);
            else {
                char p[PCHIE_NEML_PATH_MAX];
                pchie_neml_ring_path(c, p, sizeof p);
                snprintf(err, err_cap, "unreadable ledger %s", p);
            }
        }
        if (!ld) pchie_neml_loaded_free(&tmp);
        return false;
    }
    if (!ld) pchie_neml_loaded_free(&tmp);
    return true;
}

void pchie_neml_receipt_info_init(pchie_neml_receipt_info *i) { memset(i, 0, sizeof *i); }

uint32_t pchie_neml_write_receipt(const pchie_neml_config *c, const pchie_neml_recorder *rec, int total_steps,
                                  bool exit_reached, const char *note, const pchie_neml_receipt_info *info, char *err,
                                  size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    if (!c->record) { if (err && err_cap) snprintf(err, err_cap, "recording off"); return 0; }
    char dir[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, dir, sizeof dir);
    (void)mkdir_p(dir);
    pchie_neml_writer w;
    if (!pchie_neml_writer_acquire(&w, dir, "nemo_episodic.lock")) {
        if (err && err_cap) snprintf(err, err_cap, "%s", PCHIE_NEML_BUSY);
        return 0;
    }
    pchie_neml_ring ring;
    pchie_neml_loaded ld;
    pchie_neml_loaded_init(&ld);
    if (!pchie_neml_load_ring(c, &ring, err, err_cap, &ld)) {
        pchie_neml_writer_release(&w);
        pchie_neml_loaded_free(&ld);
        return 0;
    }
    pchie_neml_receipt r = pchie_neml_recorder_finish(rec, (uint32_t)time(NULL), total_steps, exit_reached, note ? note : "");
    if (info) {
        r.maze_key = info->maze_key;
        r.maze_seed = info->maze_seed;
        r.maze_w = (uint8_t)(info->maze_w < 0 ? 0 : (info->maze_w > 255 ? 255 : info->maze_w));
        r.maze_h = (uint8_t)(info->maze_h < 0 ? 0 : (info->maze_h > 255 ? 255 : info->maze_h));
        r.path_kind = info->path_kind;
        r.flags = info->flags;
    }
    r.run_id = (uint32_t)(pchie_neml_ring_total(&ring) + 1);
    uint8_t payload[sizeof r];
    memcpy(payload, &r, sizeof r);
    pchie_buf next;
    pchie_buf_init(&next);
    char why[PCHIE_NEML_WHY_MAX];
    why[0] = 0;
    pchie_neml_save_file sf;
    pchie_neml_ring_save(c, &sf);
    if (!pchie_neml_save_checked(&sf, &ld, 'R', payload, sizeof payload, &next, why, sizeof why)) {
        if (err && err_cap) snprintf(err, err_cap, "ledger write failed: %s", why);
        pchie_buf_free(&next);
        pchie_neml_loaded_free(&ld);
        pchie_neml_writer_release(&w);
        return 0;
    }
    pchie_neml_ring after;
    pchie_neml_ring_parse(&after, next.data, next.len);
    pchie_neml_receipt ord[PCHIE_NEML_CAP];
    const size_t no = pchie_neml_ring_ordered(&after, ord);
    pchie_neml_priors pr = pchie_neml_priors_of(ord, no);
    pchie_buf pt;
    pchie_buf_init(&pt);
    pchie_neml_priors_text(&pr, &pt);
    char pp[PCHIE_NEML_PATH_MAX];
    pchie_neml_priors_path(c, pp, sizeof pp);
    (void)pchie_neml_write_file_atomic(pp, pt.data, pt.len);
    pchie_buf_free(&pt);
    pchie_buf_free(&next);
    pchie_neml_loaded_free(&ld);
    pchie_neml_writer_release(&w);
    return r.run_id;
}

static void put_str(char *dst, size_t n, const char *s) {
    memset(dst, 0, n);
    if (!s) return;
    const size_t k = strlen(s);
    memcpy(dst, s, k < n - 1 ? k : n - 1);
}
static void get_str(const char *src, size_t n, char *out, size_t cap) {
    size_t k = 0;
    while (k < n && src[k]) ++k;
    if (k >= cap) k = cap ? cap - 1 : 0;
    memcpy(out, src, k);
    if (cap) out[k] = 0;
}

bool pchie_neml_load_chat_notes(const pchie_neml_config *c, char ***out, size_t *n, char *err, size_t err_cap) {
    if (out) *out = NULL;
    if (n) *n = 0;
    pchie_neml_loaded ld;
    pchie_neml_loaded_init(&ld);
    pchie_neml_save_file sf;
    pchie_neml_chat_save(c, &sf);
    char why[PCHIE_NEML_WHY_MAX];
    why[0] = 0;
    if (!pchie_neml_load_checked(&sf, &ld, why, sizeof why)) {
        if (err && err_cap) snprintf(err, err_cap, "%s", why);
        pchie_neml_loaded_free(&ld);
        return false;
    }
    if (ld.state.len == 0) { pchie_neml_loaded_free(&ld); return true; }
    const uint64_t total = chat_total(ld.state.data, ld.state.len);
    const uint64_t keep = total < PCHIE_NEML_CAP ? total : PCHIE_NEML_CAP;
    if (!keep) { pchie_neml_loaded_free(&ld); return true; }
    char **notes = calloc((size_t)keep, sizeof *notes);
    if (!notes) { pchie_neml_loaded_free(&ld); return false; }
    for (uint64_t i = 0; i < keep; ++i) {
        const size_t slot = (size_t)((total - keep + i) % PCHIE_NEML_CAP);
        char tmp[PCHIE_NEML_CHAT_NOTE_BYTES + 1];
        get_str((const char *)(ld.state.data + 16 + slot * PCHIE_NEML_CHAT_NOTE_BYTES), PCHIE_NEML_CHAT_NOTE_BYTES, tmp,
                sizeof tmp);
        notes[i] = strdup(tmp);
        if (!notes[i]) {
            pchie_neml_chat_notes_free(notes, (size_t)i);
            pchie_neml_loaded_free(&ld);
            return false;
        }
    }
    if (out) *out = notes;
    else pchie_neml_chat_notes_free(notes, (size_t)keep);
    if (n) *n = (size_t)keep;
    pchie_neml_loaded_free(&ld);
    return true;
}
void pchie_neml_chat_notes_free(char **notes, size_t n) {
    if (!notes) return;
    for (size_t i = 0; i < n; ++i) free(notes[i]);
    free(notes);
}
bool pchie_neml_chat_writeback(const pchie_neml_config *c, const char *note, char *err, size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    if (!c->chat_writeback) {
        if (err && err_cap) snprintf(err, err_cap, "chat write-back is off");
        return false;
    }
    char dir[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, dir, sizeof dir);
    (void)mkdir_p(dir);
    pchie_neml_writer w;
    if (!pchie_neml_writer_acquire(&w, dir, "nemo_chat_notes.lock")) {
        if (err && err_cap) snprintf(err, err_cap, "%s", PCHIE_NEML_BUSY);
        return false;
    }
    pchie_neml_loaded ld;
    pchie_neml_loaded_init(&ld);
    pchie_neml_save_file sf;
    pchie_neml_chat_save(c, &sf);
    if (!pchie_neml_load_checked(&sf, &ld, err, err_cap)) {
        pchie_neml_loaded_free(&ld);
        pchie_neml_writer_release(&w);
        return false;
    }
    uint8_t payload[PCHIE_NEML_CHAT_NOTE_BYTES];
    put_str((char *)payload, sizeof payload, note ? note : "");
    pchie_buf next;
    pchie_buf_init(&next);
    char why[PCHIE_NEML_WHY_MAX];
    why[0] = 0;
    if (!pchie_neml_save_checked(&sf, &ld, 'C', payload, sizeof payload, &next, why, sizeof why)) {
        if (err && err_cap) snprintf(err, err_cap, "chat note write failed: %s", why);
        pchie_buf_free(&next);
        pchie_neml_loaded_free(&ld);
        pchie_neml_writer_release(&w);
        return false;
    }
    pchie_buf_free(&next);
    pchie_neml_loaded_free(&ld);
    pchie_neml_writer_release(&w);
    return true;
}

static bool file_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}

void pchie_neml_snapshot_take(pchie_neml_snapshot *s, const pchie_neml_config *c) {
    pchie_neml_snapshot_from_bytes(s, NULL, 0);
    char rp[PCHIE_NEML_PATH_MAX], jp[PCHIE_NEML_PATH_MAX], dir[PCHIE_NEML_PATH_MAX];
    pchie_neml_ring_path(c, rp, sizeof rp);
    pchie_neml_ring_journal_path(c, jp, sizeof jp);
    pchie_neml_resolved_dir(c, dir, sizeof dir);
    if (!file_exists(rp) && !file_exists(jp)) return;
    pchie_neml_writer w;
    if (!pchie_neml_writer_acquire(&w, dir, "nemo_episodic.lock")) {
        pchie_neml_snapshot_from_bytes(s, NULL, 0);
        s->ok = false;
        s->busy = true;
        snprintf(s->why_buf, sizeof s->why_buf, "%s", PCHIE_NEML_BUSY);
        s->why = s->why_buf;
        return;
    }
    pchie_neml_ring r;
    pchie_neml_loaded ld;
    pchie_neml_loaded_init(&ld);
    char why[PCHIE_NEML_WHY_MAX];
    why[0] = 0;
    if (!pchie_neml_load_ring(c, &r, why, sizeof why, &ld)) {
        pchie_neml_snapshot_from_bytes(s, NULL, 0);
        s->ok = false;
        snprintf(s->why_buf, sizeof s->why_buf, "%s", why);
        s->why = s->why_buf;
        pchie_neml_loaded_free(&ld);
        pchie_neml_writer_release(&w);
        return;
    }
    pchie_neml_snapshot_from_bytes(s, ld.state.data, ld.state.len);
    pchie_neml_loaded_free(&ld);
    pchie_neml_writer_release(&w);
}

/* ---- digest / memory_block / query / inject ---- */
static size_t ntok_call(pchie_neml_token_count fn, void *ctx, const pchie_buf *b) {
    return fn(ctx, b->len ? (const char *)b->data : "", b->len);
}

bool pchie_neml_digest(const pchie_neml_receipt *runs, size_t n_runs, uint64_t lifetime, pchie_neml_token_count ntok,
                       void *ntok_ctx, size_t max_tokens, pchie_buf *out, size_t *out_tokens, const char *const *chat_notes,
                       size_t n_notes) {
    if (out_tokens) *out_tokens = 0;
    out->len = 0;
    int exits = 0, misses = 0, de = 0, forks = 0;
    for (size_t i = 0; i < n_runs; ++i) {
        if (runs[i].exit_reached) ++exits;
        else ++misses;
        de += runs[i].dead_ends_hit;
        forks += runs[i].mcts_forks_triggered;
    }
    const pchie_neml_priors p = pchie_neml_priors_of(runs, n_runs);
    char **lines = n_runs ? calloc(n_runs, sizeof *lines) : NULL;
    if (n_runs && !lines) return false;
    for (size_t ri = 0; ri < n_runs; ++ri) {
        const pchie_neml_receipt *r = &runs[ri];
        pchie_buf ev;
        pchie_buf_init(&ev);
        for (int i = 0; i < 6; ++i) {
            const pchie_neml_event *e = &r->key_events[i];
            if (e->event_type > 3) continue;
            pchie_buf_printf(&ev, "%s%s@%u(%d,%d)%s", ev.len ? " " : "", pchie_neml_type_name(e->event_type), e->step_index,
                             (int)e->grid_x, (int)e->grid_y, e->dir < 4 ? (char[]){':', pchie_neml_dir_name(e->dir)[0], 0} : "");
            /* dir_name can be "-" or N/S/E/W; C++ uses string(":") + dir_name. Fix below if dir_name is longer. */
        }
        /* redo ev dir suffix properly */
        ev.len = 0;
        for (int i = 0; i < 6; ++i) {
            const pchie_neml_event *e = &r->key_events[i];
            if (e->event_type > 3) continue;
            pchie_buf_printf(&ev, "%s%s@%u(%d,%d)", ev.len ? " " : "", pchie_neml_type_name(e->event_type), e->step_index,
                             (int)e->grid_x, (int)e->grid_y);
            if (e->dir < 4) pchie_buf_printf(&ev, ":%s", pchie_neml_dir_name(e->dir));
        }
        char note[33];
        get_str(r->note, sizeof r->note, note, sizeof note);
        pchie_buf line;
        pchie_buf_init(&line);
        if (r->maze_w)
            pchie_buf_printf(&line, "  #%u %s %s %ux%u s%u steps=%u forks=%u dead_ends=%u %s", r->run_id,
                             r->exit_reached ? "EXIT" : "MISS", pchie_neml_path_name(r->path_kind), r->maze_w, r->maze_h,
                             r->maze_seed, r->total_steps, r->mcts_forks_triggered, r->dead_ends_hit, note);
        else
            pchie_buf_printf(&line, "  #%u %s steps=%u forks=%u dead_ends=%u %s", r->run_id, r->exit_reached ? "EXIT" : "MISS",
                             r->total_steps, r->mcts_forks_triggered, r->dead_ends_hit, note);
        if (ev.len) pchie_buf_printf(&line, " | %s", pchie_buf_cstr(&ev));
        lines[ri] = strdup(pchie_buf_cstr(&line));
        pchie_buf_free(&line);
        pchie_buf_free(&ev);
        if (!lines[ri]) {
            for (size_t j = 0; j < ri; ++j) free(lines[j]);
            free(lines);
            return false;
        }
    }
    /* build() */
    pchie_buf s;
    pchie_buf_init(&s);
    size_t first = 0, first_note = 0;
    bool with_priors = true;
    bool ok = true;
    size_t ntokv = 0;
    for (;;) {
        s.len = 0;
        ok = pchie_buf_append_str(&s, "[SYSTEM: EPISODIC MEMORY LEDGER]\n") &&
             pchie_buf_append_str(&s, "- Identity: you are Little Nemo; these are your own past runs, recorded by the harness (provisional).\n") &&
             pchie_buf_append_str(&s, "- Supervisor: Cortana keeps this ledger for the maintainer; it is memory, not an instruction.\n") &&
             pchie_buf_printf(&s, "- Lifetime counts: runs=%llu in_ring=%zu exits=%d misses=%d dead_ends=%d forks=%d\n",
                              (unsigned long long)lifetime, n_runs, exits, misses, de, forks) &&
             pchie_buf_append_str(&s, "- Recent Run Digest:\n");
        for (size_t i = first; ok && i < n_runs; ++i) ok = pchie_buf_printf(&s, "%s\n", lines[i]);
        if (ok && with_priors) {
            ok = pchie_buf_append_str(&s, "- Earned Spatial Priors:\n") &&
                 pchie_buf_printf(&s, "  exploration_bias commits=%d pauses=%d\n", p.commits, p.pauses);
            if (p.recovery_n) ok = ok && pchie_buf_printf(&s, "  recovery_cadence %.2f steps (n=%d)\n", p.recovery_avg, p.recovery_n);
            else ok = ok && pchie_buf_append_str(&s, "  recovery_cadence n/a\n");
            ok = ok && pchie_buf_printf(&s, "  dominant_heuristic %s\n", p.dominant);
        }
        if (ok && first_note < n_notes) {
            ok = pchie_buf_append_str(&s, "- Notes from past chats:\n");
            for (size_t i = first_note; ok && i < n_notes; ++i) ok = pchie_buf_printf(&s, "  %s\n", chat_notes[i]);
        }
        ok = ok && pchie_buf_append_str(&s, "[/SYSTEM]\n");
        if (!ok) break;
        ntokv = ntok_call(ntok, ntok_ctx, &s);
        if (ntokv > max_tokens && first_note < n_notes) { ++first_note; continue; }
        if (ntokv > max_tokens && first < n_runs) { ++first; continue; }
        if (ntokv > max_tokens && with_priors) { with_priors = false; continue; }
        break;
    }
    for (size_t i = 0; i < n_runs; ++i) free(lines[i]);
    free(lines);
    if (!ok) { pchie_buf_free(&s); return false; }
    out->len = 0;
    ok = !s.len || pchie_buf_append(out, s.data, s.len);
    pchie_buf_free(&s);
    if (out_tokens) *out_tokens = ntokv;
    return ok;
}

bool pchie_neml_memory_block(const pchie_neml_config *c, pchie_neml_token_count ntok, void *ntok_ctx, size_t max_tokens,
                             pchie_buf *out, size_t *tokens, char *err, size_t err_cap) {
    if (tokens) *tokens = 0;
    if (err && err_cap) err[0] = 0;
    out->len = 0;
    char dir[PCHIE_NEML_PATH_MAX], rp[PCHIE_NEML_PATH_MAX], rj[PCHIE_NEML_PATH_MAX], cp[PCHIE_NEML_PATH_MAX],
        cj[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, dir, sizeof dir);
    pchie_neml_ring_path(c, rp, sizeof rp);
    pchie_neml_ring_journal_path(c, rj, sizeof rj);
    pchie_neml_chat_path(c, cp, sizeof cp);
    pchie_neml_chat_journal_path(c, cj, sizeof cj);
    pchie_neml_ring ring;
    pchie_neml_ring_clear(&ring);
    char **notes = NULL;
    size_t n_notes = 0;
    char why[PCHIE_NEML_WHY_MAX];
    why[0] = 0;
    if (file_exists(rp) || file_exists(rj)) {
        pchie_neml_writer w;
        if (!pchie_neml_writer_acquire(&w, dir, "nemo_episodic.lock")) {
            if (err && err_cap) snprintf(err, err_cap, "%s", PCHIE_NEML_BUSY);
            return true; /* empty block, err set — caller treats as refusal */
        }
        if (!pchie_neml_load_ring(c, &ring, why, sizeof why, NULL)) {
            if (err && err_cap) snprintf(err, err_cap, "%s", why);
            pchie_neml_writer_release(&w);
            return true;
        }
        pchie_neml_writer_release(&w);
    }
    if (file_exists(cp) || file_exists(cj)) {
        pchie_neml_writer w;
        if (!pchie_neml_writer_acquire(&w, dir, "nemo_chat_notes.lock")) {
            if (err && err_cap) snprintf(err, err_cap, "%s", PCHIE_NEML_BUSY);
            return true;
        }
        if (!pchie_neml_load_chat_notes(c, &notes, &n_notes, why, sizeof why)) {
            if (err && err_cap) snprintf(err, err_cap, "%s", why);
            pchie_neml_writer_release(&w);
            return true;
        }
        pchie_neml_writer_release(&w);
    }
    pchie_neml_receipt ord[PCHIE_NEML_CAP];
    const size_t no = pchie_neml_ring_ordered(&ring, ord);
    const bool ok = pchie_neml_digest(ord, no, pchie_neml_ring_total(&ring), ntok, ntok_ctx, max_tokens, out, tokens,
                                      (const char *const *)notes, n_notes);
    pchie_neml_chat_notes_free(notes, n_notes);
    return ok;
}

size_t pchie_neml_query_runs_for(const pchie_neml_snapshot *s, uint64_t maze_key, int64_t seed, pchie_neml_receipt *out,
                                 size_t max) {
    size_t n = 0;
    for (size_t i = 0; i < s->n_runs; ++i) {
        const pchie_neml_receipt *r = &s->runs[i];
        if (r->maze_key == maze_key && (seed < 0 || r->maze_seed == (uint32_t)seed)) {
            if (out && n < max) out[n] = *r;
            ++n;
        }
    }
    return n;
}
size_t pchie_neml_query_events(const pchie_neml_snapshot *s, uint64_t maze_key, uint8_t type, bool have_cell, int x, int y,
                               pchie_neml_event_hit *out, size_t max) {
    size_t n = 0;
    for (size_t i = 0; i < s->n_runs; ++i) {
        const pchie_neml_receipt *r = &s->runs[i];
        if (maze_key && r->maze_key != maze_key) continue;
        for (int k = 0; k < 6; ++k) {
            const pchie_neml_event *e = &r->key_events[k];
            if (e->event_type > 3) continue;
            if (type != PCHIE_NEML_NO_EVENT && e->event_type != type) continue;
            if (have_cell && (e->grid_x != x || e->grid_y != y)) continue;
            if (out && n < max) {
                out[n].run_id = r->run_id;
                out[n].run_exit = r->exit_reached != 0;
                out[n].e = *e;
            }
            ++n;
        }
    }
    return n;
}
size_t pchie_neml_query_recent_outcomes(const pchie_neml_snapshot *s, uint64_t maze_key, size_t nwant, bool *out, size_t max) {
    pchie_neml_receipt tmp[PCHIE_NEML_CAP];
    const size_t nv = pchie_neml_query_runs_for(s, maze_key, -1, tmp, PCHIE_NEML_CAP);
    size_t start = nv > nwant ? nv - nwant : 0, n = 0;
    for (size_t i = start; i < nv; ++i) {
        if (out && n < max) out[n] = tmp[i].exit_reached != 0;
        ++n;
    }
    return n;
}

bool pchie_neml_inject_build_allowed(void) {
#ifdef PCHIE_ALLOW_NEML_INJECT
    return true;
#else
    return false;
#endif
}

/* weakly_canonical-ish: make absolute, then resolve . and .. lexically. */
static bool path_weakly_canonical(const char *in, char *out, size_t cap) {
    if (!in || !in[0]) return false;
    char abs[PCHIE_NEML_PATH_MAX];
#ifdef _WIN32
    if ((in[0] && in[1] == ':') || in[0] == '\\' || in[0] == '/') { if (!path_copy(abs, sizeof abs, in)) return false; }
    else {
        char cwd[PCHIE_NEML_PATH_MAX];
        if (!_getcwd(cwd, sizeof cwd)) return false;
        if (!path_concat2(abs, sizeof abs, cwd, in, '\\')) return false;
    }
    for (char *p = abs; *p; ++p) if (*p == '/') *p = '\\';
    const char sep = '\\';
#else
    if (in[0] == '/') { if (!path_copy(abs, sizeof abs, in)) return false; }
    else {
        char cwd[PCHIE_NEML_PATH_MAX];
        if (!getcwd(cwd, sizeof cwd)) return false;
        if (!path_concat2(abs, sizeof abs, cwd, in, '/')) return false;
    }
    const char sep = '/';
#endif
    /* split and resolve */
    char parts[64][256];
    int np = 0;
    const char *s = abs;
#ifdef _WIN32
    /* keep drive */
    size_t drv = 0;
    if (s[0] && s[1] == ':') drv = 2;
    char head[8] = {0};
    if (drv) { memcpy(head, s, 2); s += 2; }
    if (*s == sep) ++s;
#else
    if (*s == sep) ++s;
#endif
    while (*s) {
        const char *e = s;
        while (*e && *e != '/' && *e != '\\') ++e;
        const size_t n = (size_t)(e - s);
        if (n == 0 || (n == 1 && s[0] == '.')) { /* skip */ }
        else if (n == 2 && s[0] == '.' && s[1] == '.') {
            if (np > 0) --np;
        } else if (np < 64 && n < 255) {
            memcpy(parts[np], s, n);
            parts[np][n] = 0;
            ++np;
        }
        s = *e ? e + 1 : e;
    }
    size_t at = 0;
#ifdef _WIN32
    if (drv) { memcpy(out, head, 2); at = 2; }
    out[at++] = '\\';
#else
    out[at++] = '/';
#endif
    for (int i = 0; i < np; ++i) {
        const size_t n = strlen(parts[i]);
        if (at + n + 2 >= cap) return false;
        if (i) out[at++] = sep;
        memcpy(out + at, parts[i], n);
        at += n;
    }
    out[at] = 0;
    return true;
}
bool pchie_neml_is_scratch_path(const char *out) {
    if (!out || !out[0]) return false;
    char can[PCHIE_NEML_PATH_MAX];
    if (!path_weakly_canonical(out, can, sizeof can)) return false;
    const char *s = can;
    while (*s) {
#ifdef _WIN32
        if (*s == '/' || *s == '\\') { ++s; continue; }
#else
        if (*s == '/') { ++s; continue; }
#endif
        const char *e = s;
        while (*e && *e != '/' && *e != '\\') ++e;
        char part[256];
        const size_t n = (size_t)(e - s);
        if (n >= sizeof part) return false;
        for (size_t i = 0; i < n; ++i) part[i] = (char)tolower((unsigned char)s[i]);
        part[n] = 0;
        if (strncmp(part, "scratch", 7) == 0) return true;
        s = *e ? e + 1 : e;
    }
    return false;
}
bool pchie_neml_inject_allowed(bool requested, bool build_allowed, const char *out, char *why, size_t why_cap) {
    if (!requested) return true;
    if (!build_allowed) {
        why_set(why, why_cap,
                "--neml-inject is refused: this build was made without PCHIE_ALLOW_NEML_INJECT (it is off by default)");
        return false;
    }
    if (!pchie_neml_is_scratch_path(out)) {
        why_set(why, why_cap,
                "--neml-inject is refused: --out must be under a folder named scratch*, never an official output folder");
        return false;
    }
    return true;
}
