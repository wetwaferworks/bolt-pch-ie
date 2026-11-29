/* Bolt PCHIE (C port) - MiniJson size and depth limits. Port of tests/pchie_minijson_limits_test.cpp: the same
 * labeled checks in the same order with the same output, so the two logs diff clean (bar the timing line). */
#include "pchie_c/minijson.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const char *what) {
    printf("[MJLIM] %-84s %s\n", what, ok ? "PASS" : "FAIL");
    if (ok) ++g_pass; else ++g_fail;
    fflush(stdout);
}

/* A growable text buffer for building inputs. */
typedef struct { char *p; size_t n, cap; } sbuf;
static void sb_put(sbuf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 64;
        while (c < b->n + n + 1) c *= 2;
        char *q = realloc(b->p, c);
        if (!q) { fprintf(stderr, "out of memory\n"); exit(2); }
        b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void sb_puts(sbuf *b, const char *s) { sb_put(b, s, strlen(s)); }
static void sb_rep(sbuf *b, char c, size_t n) { for (size_t k = 0; k < n; ++k) sb_put(b, &c, 1); }

static bool okn(const char *t, size_t n, const mj_limits *l) {
    mj_value j; const char *e = NULL;
    const bool r = mj_parse(t, n, &j, &e, l);
    mj_free(&j);
    return r;
}
static bool ok(const char *t, const mj_limits *l) { return okn(t, strlen(t), l); }
static bool ok_sb(const sbuf *b, const mj_limits *l) { return okn(b->p, b->n, l); }
static const char *err_of_n(const char *t, size_t n, const mj_limits *l) {
    mj_value j; const char *e = "";
    if (mj_parse(t, n, &j, &e, l)) e = "";
    mj_free(&j);
    return e;
}
static const char *err_of(const char *t, const mj_limits *l) { return err_of_n(t, strlen(t), l); }
static bool err_is(const char *t, const mj_limits *l, const char *want) { return !strcmp(err_of(t, l), want); }

static sbuf nest(int depth) { sbuf b = {0}; sb_rep(&b, '[', (size_t)depth); sb_rep(&b, ']', (size_t)depth); return b; }
static sbuf arr(size_t n) {
    sbuf b = {0};
    sb_puts(&b, "[");
    for (size_t k = 0; k < n; ++k) sb_puts(&b, k ? ",0" : "0");
    sb_puts(&b, "]");
    return b;
}
static sbuf obj(size_t n) {
    sbuf b = {0};
    char t[48];
    sb_puts(&b, "{");
    for (size_t k = 0; k < n; ++k) { snprintf(t, sizeof t, "%s%zu\":0", k ? ",\"k" : "\"k", k); sb_puts(&b, t); }
    sb_puts(&b, "}");
    return b;
}
static sbuf quoted(char c, size_t n) { sbuf b = {0}; sb_puts(&b, "\""); sb_rep(&b, c, n); sb_puts(&b, "\""); return b; }
#define FREE(b) free((b).p)

static double now_s(void) { /* timing line only (dropped from the diff); mingw lacks timespec_get */
#if defined(TIME_UTC)
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#else
    return (double)clock() / (double)CLOCKS_PER_SEC;
#endif
}

int main(void) {
    const mj_limits def = mj_limits_default();
    check(def.max_bytes == MJ_MAX_BYTES && def.max_depth == 64, "defaults: 16 MiB text, depth 64");

    check(ok("{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"{\\\"x\\\":1}\"}]}}", &def),
          "MCP reply shape still parses with default limits");
    sbuf n65 = nest(65), n66 = nest(66), n4 = nest(4), n5 = nest(5);
    check(ok_sb(&n65, &def) && !ok_sb(&n66, &def), "depth: root + 64 levels ok, one more refused (unchanged)");

    mj_limits l = mj_limits_default();
    l.max_bytes = 16;
    check(ok("[1,2,3,4,5,6,7]", &l), "text: 15 bytes under a 16-byte cap ok");
    check(ok("[1,2,3,4,5,6,77]", &l), "text: exactly 16 bytes ok");
    check(!ok("[1,2,3,4,5,6,777]", &l) && err_is("[1,2,3,4,5,6,777]", &l, "json: input too large"),
          "text: 17 bytes refused with 'input too large'");
    sbuf big_ws = {0};
    sb_rep(&big_ws, ' ', MJ_MAX_BYTES + 1);
    check(!ok_sb(&big_ws, &def), "text: one byte over 16 MiB refused before reading");

    l = mj_limits_default();
    l.max_depth = 3;
    check(ok_sb(&n4, &l), "depth: cap 3 allows root + 3 levels");
    check(!ok_sb(&n5, &l) && !strcmp(err_of_n(n5.p, n5.n, &l), "json: too deep"), "depth: one more refused 'too deep'");

    l = mj_limits_default();
    l.max_string_bytes = 8;
    check(ok("\"12345678\"", &l), "string: 8 bytes at an 8-byte cap ok");
    check(!ok("\"123456789\"", &l) && err_is("\"123456789\"", &l, "json: string too long"), "string: 9 bytes refused");
    check(!ok("{\"123456789\":1}", &l), "string: key over the cap refused too");
    check(ok("\"\\u00e9\\u00e9\\u00e9\\u00e9\"", &l), "string: cap counts decoded bytes (4 x 2-byte chars = 8) ok");
    check(!ok("\"\\u00e9\\u00e9\\u00e9\\u00e9x\"", &l), "string: decoded 9 bytes refused");
    check(!ok("\"12345678", &l), "string: unterminated still refused");

    l = mj_limits_default();
    l.max_items = 4;
    sbuf a4 = arr(4), a5 = arr(5), o4 = obj(4), o5 = obj(5);
    check(ok_sb(&a4, &l), "array: 4 items at a cap of 4 ok");
    check(!ok_sb(&a5, &l) && !strcmp(err_of_n(a5.p, a5.n, &l), "json: too many items in one array"), "array: 5 items refused");
    check(ok_sb(&o4, &l), "object: 4 keys at a cap of 4 ok");
    check(!ok_sb(&o5, &l) && !strcmp(err_of_n(o5.p, o5.n, &l), "json: too many keys in one object"), "object: 5 keys refused");
    check(ok("[[0,0,0,0],[0,0,0,0]]", &l), "array: the cap is per container, not per document");

    l = mj_limits_default();
    l.max_values = 5;
    check(ok("[1,2,3,4]", &l), "values: root + 4 = 5 at a cap of 5 ok");
    check(!ok("[1,2,3,4,5]", &l) && err_is("[1,2,3,4,5]", &l, "json: too many values"), "values: 6 refused");

    l = mj_limits_default();
    l.max_depth = 100000;
    check(!ok_sb(&n66, &l), "clamp: depth 100000 asked, still capped at 64");
    l.max_depth = 0;
    check(ok_sb(&n65, &l) && !ok_sb(&n66, &l), "clamp: zero means the default");
    l = mj_limits_default();
    l.max_bytes = (size_t)1 << 40;
    check(!ok_sb(&big_ws, &l), "clamp: text cap cannot be raised past 16 MiB");
    FREE(big_ws);

    check(ok("{\"a\":1,\"a\":2}", &def), "duplicates: allowed by default (old behavior)");
    l = mj_limits_default();
    l.reject_duplicate_keys = true;
    check(!ok("{\"a\":1,\"a\":2}", &l) && err_is("{\"a\":1,\"a\":2}", &l, "json: duplicate key"),
          "duplicates: refused when asked");
    check(ok("{\"a\":1,\"b\":{\"a\":2}}", &l), "duplicates: same key in a nested object is fine");

    {
        mj_value j; const char *e = NULL;
        l = mj_limits_default();
        l.max_items = 2;
        const bool r = mj_parse("[1,2,3]", 7, &j, &e, &l);
        check(!r && e && e[0], "refusal: returns false with a message");
        mj_free(&j);
        const bool r2 = mj_parse("[1,2]", 5, &j, &e, &l);
        check(r2 && j.type == MJ_ARRAY && j.arr_len == 2, "refusal: the same object parses again");
        mj_free(&j);
    }

    sbuf s1m = quoted('a', (size_t)1 << 20);
    check(ok_sb(&s1m, &def), "default: a 1 MiB string still parses");
    FREE(s1m);

    check(def.max_memory_bytes == MJ_MAX_MEMORY_BYTES && MJ_MAX_MEMORY_BYTES == ((size_t)64 << 20),
          "memory: default ceiling 64 MiB");
    {
        const size_t target = MJ_MAX_BYTES - 8;
        sbuf b = {0};
        sb_puts(&b, "[[");
        size_t n = 0;
        while (b.n + 6 < target) {
            sb_puts(&b, "[],");
            if (++n % 1000000 == 0) {
                b.p[b.n - 1] = ']';
                sb_puts(&b, ",[");
            }
        }
        sb_puts(&b, "[]]]");
        check(b.n <= MJ_MAX_BYTES && !strcmp(err_of_n(b.p, b.n, &def), "json: memory ceiling"),
              "memory: 16 MiB of empty arrays refused at the ceiling, before the value cap");
        FREE(b);
    }
    l = mj_limits_default();
    l.max_memory_bytes = 64 * 1024;
    sbuf a100 = arr(100), a20k = arr(20000), s20k = quoted('a', 20000), s70k = quoted('a', 70000), o5k = obj(5000);
    check(ok_sb(&a100, &l), "memory: 100 numbers fit a 64 KiB budget");
    check(!ok_sb(&a20k, &l) && !strcmp(err_of_n(a20k.p, a20k.n, &l), "json: memory ceiling"), "memory: 20000 numbers do not");
    check(ok_sb(&s20k, &l), "memory: a 20 KB string fits a 64 KiB budget");
    check(!ok_sb(&s70k, &l), "memory: a 70 KB string does not");
    check(!ok_sb(&o5k, &l), "memory: an object's members are charged too");
    FREE(a100); FREE(a20k); FREE(s20k); FREE(s70k); FREE(o5k);
    {
        sbuf t = arr(50);
        size_t lo = 1, hi = (size_t)1 << 20;
        mj_limits e = mj_limits_default();
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            e.max_memory_bytes = mid;
            if (ok_sb(&t, &e)) hi = mid; else lo = mid + 1;
        }
        e.max_memory_bytes = lo;
        const bool at = ok_sb(&t, &e);
        e.max_memory_bytes = lo - 1;
        check(at && !ok_sb(&t, &e), "memory: passes at its edge, refused one byte under");
        FREE(t);
    }
    {
        mj_limits n1 = mj_limits_default();
        n1.max_memory_bytes = 1;
        sbuf t = {0};
        sb_puts(&t, "1.");
        sb_rep(&t, '0', 1000000);
        check(ok_sb(&t, &n1), "memory: a long number token is read in place, not copied");
        FREE(t);
    }
    l = mj_limits_default();
    l.max_memory_bytes = (size_t)1 << 40;
    sbuf a800k = arr(800000), a100k = arr(100000);
    check(!strcmp(err_of_n(a800k.p, a800k.n, &l), "json: memory ceiling"), "clamp: memory ceiling cannot be raised past 64 MiB");
    check(ok_sb(&a100k, &def), "memory: 100000 numbers still parse with the default ceiling");
    FREE(a800k); FREE(a100k);

    {
        l = mj_limits_default();
        l.reject_duplicate_keys = true;
        sbuf big = obj(100000);
        const double t0 = now_s();
        const bool clean = ok_sb(&big, &l);
        big.p[big.n - 1] = ',';
        sb_puts(&big, "\"k12345\":1}");
        const bool dup = !ok_sb(&big, &l) && !strcmp(err_of_n(big.p, big.n, &l), "json: duplicate key");
        const double el = now_s() - t0;
        check(clean, "duplicates: 100000 distinct keys pass with refusal on");
        check(dup, "duplicates: one repeated key at the end of 100000 is found");
        check(el < 20.0, "duplicates: the big-object check finishes in seconds, not hours");
        printf("[MJLIM] 100000-key duplicate checks: %.2f s\n", el);
        FREE(big);
    }
    FREE(n65); FREE(n66); FREE(n4); FREE(n5); FREE(a4); FREE(a5); FREE(o4); FREE(o5);

    printf("[MJLIM] %d PASS / %d FAIL\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
