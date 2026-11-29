/* End-to-end checks for the anchoring side tool. Port of anchoring/tests/anchor_verifier_test.cpp (7227c05).
 * Usage: test_anchor_verifier [tmp-dir] [policy-dir] [pchie_anchor-path]
 * Concurrent sections retry on PCHIE_ANCHOR_BUSY (library refuses instead of waiting; same ruling as NEML). */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int passes = 0, failures = 0;
static void check(bool ok, const char *name) {
    printf("[ANCHOR] %s%s\n", name, ok ? "  PASS" : "  FAIL");
    if (ok) ++passes; else ++failures;
}
typedef struct { int rc; char *text; } Out;
static char *dupstr(const char *s);
static void out_free(Out *o) { free(o->text); o->text = NULL; }
static bool out_has(const Out *o, const char *s) { return o->text && strstr(o->text, s); }
static void show(const char *title, const Out *o) {
    printf("  -- %s (exit %d)\n", title, o->rc);
    if (!o->text) return;
    const char *p = o->text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        const size_t n = nl ? (size_t)(nl - p) : strlen(p);
        printf("     %.*s\n", (int)n, p);
        if (!nl) break;
        p = nl + 1;
    }
}
static char *field(const char *text, const char *key) {
    char pat[80];
    snprintf(pat, sizeof pat, "%s=", key);
    const char *p = text ? strstr(text, pat) : NULL;
    if (!p) return dupstr("");
    p += strlen(pat);
    const char *e = strchr(p, '\n');
    const size_t n = e ? (size_t)(e - p) : strlen(p);
    char *o = malloc(n + 1);
    memcpy(o, p, n); o[n] = 0;
    return o;
}
static char *dupstr(const char *s) {
    const size_t n = s ? strlen(s) : 0;
    char *p = malloc(n + 1);
    if (p) { if (s) memcpy(p, s, n + 1); else p[0] = 0; }
    return p;
}
static Out tool_n(char **args, int n) {
    char **v = malloc((size_t)(n + 2) * sizeof *v);
    v[0] = (char *)"pchie_anchor";
    for (int i = 0; i < n; ++i) v[i + 1] = args[i];
    v[n + 1] = NULL;
    char tmpl[] = "/tmp/pchie-anchor-tool-XXXXXX";
    int tfd = mkstemp(tmpl);
    if (tfd < 0) { free(v); Out o = {2, dupstr("tool capture: mkstemp failed")}; return o; }
    fflush(stdout); fflush(stderr);
    int old_out = dup(STDOUT_FILENO), old_err = dup(STDERR_FILENO);
    dup2(tfd, STDOUT_FILENO); dup2(tfd, STDERR_FILENO);
    const int rc = pchie_anchor_main(n + 1, v);
    fflush(stdout); fflush(stderr);
    dup2(old_out, STDOUT_FILENO); dup2(old_err, STDERR_FILENO);
    close(old_out); close(old_err); free(v);
    off_t sz = lseek(tfd, 0, SEEK_END);
    if (sz < 0) sz = 0;
    lseek(tfd, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    size_t got = 0;
    while (got < (size_t)sz) {
        ssize_t r = read(tfd, buf + got, (size_t)sz - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    buf[got] = 0;
    close(tfd);
    unlink(tmpl);
    Out o = {rc, buf};
    return o;
}
static void rm_rf(const char *path) { char cmd[1400]; snprintf(cmd, sizeof cmd, "rm -rf '%s'", path); if (system(cmd) != 0) { /* best-effort */ } }
static void cp_r(const char *src, const char *dst) { char cmd[1600]; snprintf(cmd, sizeof cmd, "cp -a '%s' '%s'", src, dst); if (system(cmd) != 0) { /* best-effort */ } }
static bool exists_p(const char *p) { struct stat st; return stat(p, &st) == 0; }
static int xasprintf(char **out, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vasprintf(out, fmt, ap);
    va_end(ap);
    if (n < 0) { *out = NULL; fprintf(stderr, "out of memory\n"); exit(1); }
    return n;
}

static char *j2(const char *a, const char *b) { char *p; xasprintf(&p, "%s/%s", a, b); return p; }
static char *slurp(const char *path) {
    char *s = NULL; size_t n = 0; const char *err = "";
    if (!pchie_anchor_slurp(path, &s, &n, &err) || !s) return dupstr("");
    return s;
}
static char *file_sha(const char *path) {
    char *s = slurp(path); uint8_t h[32];
    pchie_sha256((const uint8_t *)s, strlen(s), h); free(s);
    char *hx = malloc(65); pchie_hex(h, 32, hx); return hx;
}
static pchie_chain_record step_record(const char *s, char *store, size_t cap) {
    pchie_chain_record r; memset(&r, 0, sizeof r);
    r.kind = PCHIE_REC_COMMIT;
    snprintf(store, cap, "%s", s);
    r.payload = (const uint8_t *)store; r.payload_len = strlen(store);
    return r;
}
static void gen_init(pchie_ratchet_genesis *g, const char *run, const char *weights_hex) {
    pchie_ratchet_genesis_init(g);
    const char *err = "";
    (void)pchie_anchor_unhex32(weights_hex, g->weights_sha256, &err);
    g->weights_len = 32; g->run_id = run; g->harness_version = "bolt-pchie anchoring test";
}

static char **split_lines(const char *s, size_t *n_out) {
    size_t n = 0, cap = 0;
    char **out = NULL;
    const char *p = s ? s : "";
    while (*p) {
        const char *nl = strchr(p, '\n');
        const size_t k = nl ? (size_t)(nl - p) : strlen(p);
        if (nl || k) {
            if (n == cap) { cap = cap ? cap * 2 : 16; out = realloc(out, cap * sizeof *out); }
            out[n] = malloc(k + 1);
            memcpy(out[n], p, k);
            out[n][k] = 0;
            if (k && out[n][k - 1] == '\r') out[n][k - 1] = 0;
            ++n;
        }
        if (!nl) break;
        p = nl + 1;
    }
    *n_out = n;
    return out;
}
static void free_lines(char **L, size_t n) {
    for (size_t i = 0; i < n; ++i) free(L[i]);
    free(L);
}
static void corpus_walk(pchie_buf *b, const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char *p = j2(dir, e->d_name);
        struct stat st;
        if (stat(p, &st) != 0) { free(p); continue; }
        if (S_ISDIR(st.st_mode)) {
            if (strcmp(e->d_name, "keys") != 0) corpus_walk(b, p);
        } else if (S_ISREG(st.st_mode)) {
            char *s = slurp(p);
            pchie_buf_append(b, s, strlen(s));
            free(s);
        }
        free(p);
    }
    closedir(d);
}
typedef struct { char *k, *v; } kv;
static int split_fields(const char *line, char *tag, size_t tcap, kv **out, size_t *n_out) {
    const char *bar = strchr(line, '|');
    size_t tn = bar ? (size_t)(bar - line) : strlen(line);
    if (tn >= tcap) tn = tcap - 1;
    memcpy(tag, line, tn);
    tag[tn] = 0;
    kv *a = NULL;
    size_t n = 0, cap = 0;
    const char *p = bar ? bar + 1 : line + strlen(line);
    while (*p) {
        const char *nx = strchr(p, '|');
        const size_t klen = nx ? (size_t)(nx - p) : strlen(p);
        char buf[1024];
        const size_t cpy = klen < sizeof buf - 1 ? klen : sizeof buf - 1;
        memcpy(buf, p, cpy);
        buf[cpy] = 0;
        char *eq = strchr(buf, '=');
        if (eq) {
            *eq = 0;
            if (n == cap) { cap = cap ? cap * 2 : 8; a = realloc(a, cap * sizeof *a); }
            a[n].k = dupstr(buf);
            a[n].v = dupstr(eq + 1);
            ++n;
        }
        if (!nx) break;
        p = nx + 1;
    }
    *out = a;
    *n_out = n;
    return 0;
}
static const char *kvget(kv *a, size_t n, const char *k) {
    for (size_t i = 0; i < n; ++i) if (!strcmp(a[i].k, k)) return a[i].v;
    return "";
}
static void kvfree(kv *a, size_t n) {
    for (size_t i = 0; i < n; ++i) { free(a[i].k); free(a[i].v); }
    free(a);
}
static const char *g_log, *g_wprod, *g_W, *g_EMIT, *g_prod_pub;
static Out do_emit(const char *id, const char *f) {
    char *a[] = {(char *)"emit", (char *)g_log, (char *)"--run-id", (char *)id, (char *)"--label", (char *)"Scratch",
                 (char *)"--weights", (char *)g_W, (char *)"--chain-file", (char *)f, (char *)"--witness-dir", (char *)g_wprod,
                 (char *)"--witness-id", (char *)"cortana-producer", (char *)"--emitted", (char *)g_EMIT};
    return tool_n(a, 16);
}
static Out do_verify(size_t i, const char *f, const char *fp, const char *held, const char *logdir, const char *rule) {
    char idx[32];
    snprintf(idx, sizeof idx, "%zu", i);
    char *a[24];
    int n = 0;
    a[n++] = (char *)"verify";
    a[n++] = (char *)logdir;
    a[n++] = (char *)"--anchor-index";
    a[n++] = idx;
    a[n++] = (char *)"--chain-file";
    a[n++] = (char *)f;
    a[n++] = (char *)"--witness-held";
    a[n++] = (char *)held;
    a[n++] = (char *)"--witness-pub";
    a[n++] = (char *)g_prod_pub;
    a[n++] = (char *)"--witness-id";
    a[n++] = (char *)"cortana-producer";
    if (fp && fp[0]) { a[n++] = (char *)"--fingerprint"; a[n++] = (char *)fp; }
    if (rule && rule[0]) { a[n++] = (char *)"--rule"; a[n++] = (char *)rule; }
    return tool_n(a, n);
}
typedef struct {
    const char *kp;
    int t, per;
    uint8_t (*sigs)[PCHIE_HBS_SIG_LEN];
    size_t *slen;
    char **msgs;
    int *n_ok;
    atomic_int *errors;
} sign_job;
static void *sign_worker(void *arg) {
    sign_job *j = arg;
    const char *err = "";
    for (int i = 0; i < j->per; ++i) {
        char *m;
        xasprintf(&m, "concurrent %d/%d", j->t, i);
        bool ok = false;
        for (int tries = 0; tries < 4000; ++tries) {
            size_t sl = 0;
            uint8_t sig[PCHIE_HBS_SIG_LEN];
            if (pchie_anchor_sign_persist(j->kp, m, sig, &sl, &err)) {
                const int k = (*j->n_ok)++;
                memcpy(j->sigs[k], sig, sl);
                j->slen[k] = sl;
                j->msgs[k] = m;
                ok = true;
                break;
            }
            if (err && strstr(err, "exhausted")) break;
            usleep(20000);
        }
        if (!ok) { atomic_fetch_add(j->errors, 1); free(m); }
    }
    return NULL;
}
typedef struct {
    const char *exe, *lc, *W, *EMIT, *T;
    int t, per;
    atomic_int *launched_ok, *dup_ok;
} emit_job;
static int run_emit_exe(const emit_job *j, const char *run_id) {
    uint8_t h[32];
    char head[65], outp[512], cmd[2400];
    pchie_sha256((const uint8_t *)run_id, strlen(run_id), h);
    pchie_hex(h, 32, head);
    snprintf(outp, sizeof outp, "%s/ce-%d-%s.out", j->T, getpid(), run_id);
    for (int tries = 0; tries < 2000; ++tries) {
        snprintf(cmd, sizeof cmd,
                 "\"%s\" emit \"%s\" --run-id %s --label Scratch --weights %s --chain-head %s --chain-length 1 --emitted %s > \"%s\" 2>&1",
                 j->exe, j->lc, run_id, j->W, head, j->EMIT, outp);
        const int rc = system(cmd);
        if (rc == 0) { unlink(outp); return 0; }
        char *txt = slurp(outp);
        const bool busy = txt && strstr(txt, "anchor busy");
        free(txt);
        if (!busy) { unlink(outp); return rc; }
        usleep(10000);
    }
    unlink(outp);
    return 3;
}
static void *emit_worker(void *arg) {
    emit_job *j = arg;
    for (int i = 0; i < j->per; ++i) {
        char id[64];
        snprintf(id, sizeof id, "run-c-%d-%d", j->t, i);
        if (run_emit_exe(j, id) == 0) atomic_fetch_add(j->launched_ok, 1);
    }
    if (j->t < 2 && run_emit_exe(j, "run-c-same") == 0) atomic_fetch_add(j->dup_ok, 1);
    return NULL;
}
typedef struct {
    size_t i0, step, N;
    char **payloads;
    size_t *arrived;
    atomic_size_t *arrival;
} neut_job;
static void *neut_worker(void *arg) {
    neut_job *j = arg;
    for (size_t i = j->i0; i < j->N; i += j->step) {
        char msg[64];
        snprintf(msg, sizeof msg, "step %zu", i);
        uint8_t h[32];
        pchie_sha256((const uint8_t *)msg, strlen(msg), h);
        const size_t rounds = 200 + (i * 37) % 300;
        for (size_t k = 0; k < rounds; ++k) pchie_sha256(h, 32, h);
        char hx[65], *p;
        pchie_hex(h, 32, hx);
        xasprintf(&p, "decide t=%zu value=%.16s", i, hx);
        j->payloads[i] = p;
        j->arrived[i] = atomic_fetch_add(j->arrival, 1);
        sched_yield();
    }
    return NULL;
}

int main(int argc, char **argv) {
    const char *T = argc > 1 ? argv[1] : "anchor-verifier-tmp";
    const char *pdir = argc > 2 ? argv[2] : "tests/golden/anchor_policy";
    const char *exe = argc > 3 ? argv[3] : "";
    const char *err = "";
    rm_rf(T);
    if (mkdir(T, 0700) != 0 && errno != EEXIST) { printf("ERROR cannot mkdir tmp\n"); return 2; }
    uint8_t wh[32], rd[32];
    pchie_sha256((const uint8_t *)"throwaway test weights", 22, wh);
    pchie_sha256((const uint8_t *)"resume after step 20, same weights, same context", 48, rd);
    char W[65];
    pchie_hex(wh, 32, W);
    const char *EMIT = "2026-11-13T06:00:00Z";
    char *log = j2(T, "log"), *wprod = j2(T, "witness-producer"), *wremote = j2(T, "witness-remote-test");
    g_log = log; g_wprod = wprod; g_W = W; g_EMIT = EMIT;

    {
        char *a[] = {(char *)"init", log, (char *)"test-log"};
        Out o = tool_n(a, 3);
        check(o.rc == 0, "setup: throwaway test log and key created in the build temp folder");
        out_free(&o);
    }
    {
        char *a[] = {(char *)"witness-keygen", wprod};
        char *b[] = {(char *)"witness-keygen", wremote};
        Out ow1 = tool_n(a, 2), ow2 = tool_n(b, 2);
        check(ow1.rc == 0 && ow2.rc == 0, "setup: throwaway producer and remote-test witness keys");
        out_free(&ow1); out_free(&ow2);
    }
    char *ppath = j2(wprod, "public.key");
    char *ps = slurp(ppath);
    char *prod_pub = pchie_anchor_trim_dup(ps);
    free(ps); free(ppath);
    g_prod_pub = prod_pub;

    char *v1[3];
    for (int r = 0; r < 3; ++r) {
        char *f; xasprintf(&f, "%s/run-v1-%d.txt", T, r);
        pchie_buf s; pchie_buf_init(&s);
        for (int i = 0; i < 30 + 7 * r; ++i)
            pchie_buf_printf(&s, "obs run=%d t=%d x=%d view=ok\n", r, i, (i * 7 + r) % 13);
        (void)pchie_anchor_spit(f, pchie_buf_cstr(&s), &err);
        pchie_buf_free(&s);
        v1[r] = f;
    }
    char *rf; xasprintf(&rf, "%s/run-ratchet.txt", T);
    {
        pchie_ratchet_genesis g; gen_init(&g, "run-ratchet", W);
        pchie_hash_chain c;
        if (!pchie_chain_init_ratchet(&c, &g, &err)) { printf("ERROR ratchet init %s\n", err); return 2; }
        pchie_ratchet_file_writer w;
        if (!pchie_ratchet_file_writer_open(&w, rf, &c, &err)) { printf("ERROR writer %s\n", err); return 2; }
        char store[80];
        for (int i = 0; i < 20; ++i) {
            char rec[80]; snprintf(rec, sizeof rec, "decide t=%d move=%d", i, i % 4);
            pchie_chain_record r = step_record(rec, store, sizeof store);
            (void)pchie_ratchet_file_writer_append(&w, &r, &err);
        }
        (void)pchie_ratchet_file_writer_reroot(&w, "resume", "run-ratchet", rd, 32, &err);
        for (int i = 20; i < 40; ++i) {
            char rec[80]; snprintf(rec, sizeof rec, "decide t=%d move=%d", i, i % 4);
            pchie_chain_record r = step_record(rec, store, sizeof store);
            (void)pchie_ratchet_file_writer_append(&w, &r, &err);
        }
        pchie_ratchet_file_writer_close(&w);
        pchie_chain_destroy(&c);
    }
    char *before_path[4] = {v1[0], v1[1], v1[2], rf};
    char *before_sha[4];
    for (int i = 0; i < 4; ++i) before_sha[i] = file_sha(before_path[i]);
    const char *ids[4] = {"run-v1-0", "run-v1-1", "run-v1-2", "run-ratchet"};
    char *files[4] = {v1[0], v1[1], v1[2], rf};
    char *emitted_fp[4] = {0};
    bool emits_ok = true;
    for (size_t i = 0; i < 4; ++i) {
        Out o = do_emit(ids[i], files[i]);
        emits_ok &= o.rc == 0;
        emitted_fp[i] = field(o.text, "fingerprint");
        if (i == 3) show("emit of the ratcheted run", &o);
        out_free(&o);
    }
    check(emits_ok, "setup: four anchors emitted (3 v1, 1 ratcheted), each cosigned by the local producer witness");
    char *held4 = j2(T, "witness-held-size4.txt");
    char *held_src = j2(wprod, "last_cosigned_sth.txt");
    cp_r(held_src, held4);
    free(held_src);
    {
        pchie_anchor_log lg;
        if (!pchie_anchor_log_load(&lg, log, &err) || lg.n < 4) { printf("ERROR load log %s\n", err); return 2; }
        pchie_anchor_record a3, a0;
        (void)pchie_anchor_record_parse(lg.recs[3], &a3, &err);
        (void)pchie_anchor_record_parse(lg.recs[0], &a0, &err);
        check(a3.chain_generation && !strcmp(a3.chain_generation, PCHIE_RATCHET_GENERATION_ID) &&
                  (!a0.chain_generation || !a0.chain_generation[0]),
              "anchor fields: ratcheted anchor carries chain_generation and epoch_id; v1 anchors keep the v1 form");
        pchie_anchor_record_free(&a3); pchie_anchor_record_free(&a0); pchie_anchor_log_free(&lg);
    }
    {
        bool ok = true;
        for (size_t i = 0; i < 4; ++i) {
            Out o = do_verify(i, files[i], emitted_fp[i], held4, log, "");
            ok &= o.rc == 0 && out_has(&o, "OVERALL PASS") && out_has(&o, "PASS fingerprint") && out_has(&o, "PASS chain_rederive");
            if (i == 3) show("honest pass, ratcheted run", &o);
            out_free(&o);
        }
        check(ok, "honest pass: 4 untouched runs verify PASS end to end, fingerprint read back from emit matches");
    }
    {
        char *f = j2(T, "rewrite-v1.txt");
        char *s = slurp(v1[1]);
        char *p = strstr(s, "t=5 ");
        if (p) memcpy(p, "t=6 ", 4);
        (void)pchie_anchor_spit(f, s, &err);
        free(s);
        Out o = do_verify(1, f, emitted_fp[1], held4, log, "");
        char *g = j2(T, "rewrite-ratchet.txt");
        char *r = slurp(rf);
        char *step = strstr(r, "step|n=7|");
        char *pay = step ? strstr(step, "payload=") : NULL;
        if (pay) pay[9] = (pay[9] == '0') ? '1' : '0';
        (void)pchie_anchor_spit(g, r, &err);
        free(r);
        Out q = do_verify(3, g, emitted_fp[3], held4, log, "");
        show("rewrite, ratcheted copy", &q);
        check(o.rc == 1 && out_has(&o, "FAIL chain_rederive") && out_has(&o, "FAIL fingerprint") && q.rc == 1 &&
                  out_has(&q, "FAIL chain_rederive") && out_has(&q, "seal of entry 7 does not re-derive"),
              "rewrite test: one altered entry FAILS against its anchor (v1 and ratcheted)");
        out_free(&o); out_free(&q); free(f); free(g);
    }
    char *doctored = j2(T, "recompute-ratchet.txt");
    {
        pchie_ratchet_genesis g; gen_init(&g, "run-ratchet", W);
        pchie_hash_chain c; (void)pchie_chain_init_ratchet(&c, &g, &err);
        pchie_ratchet_file_writer w; (void)pchie_ratchet_file_writer_open(&w, doctored, &c, &err);
        char store[80];
        for (int i = 0; i < 20; ++i) {
            char rec[80]; snprintf(rec, sizeof rec, "decide t=%d move=%d", i, i == 9 ? 3 : i % 4);
            pchie_chain_record r = step_record(rec, store, sizeof store);
            (void)pchie_ratchet_file_writer_append(&w, &r, &err);
        }
        (void)pchie_ratchet_file_writer_reroot(&w, "resume", "run-ratchet", rd, 32, &err);
        for (int i = 20; i < 40; ++i) {
            char rec[80]; snprintf(rec, sizeof rec, "decide t=%d move=%d", i, i % 4);
            pchie_chain_record r = step_record(rec, store, sizeof store);
            (void)pchie_ratchet_file_writer_append(&w, &r, &err);
        }
        pchie_ratchet_file_writer_close(&w); pchie_chain_destroy(&c);
    }
    {
        pchie_ratchet_file_result self = pchie_rederive_ratchet_chain(doctored, NULL, 0);
        Out o = do_verify(3, doctored, emitted_fp[3], held4, log, "");
        show("recompute, doctored but self-consistent", &o);
        check(self.ok && o.rc == 1 && out_has(&o, "FAIL chain_rederive") && out_has(&o, "FAIL fingerprint"),
              "recompute test: self-consistent doctored chain still FAILS (head differs from anchored head)");
        out_free(&o);
    }
    {
        char *la = j2(T, "log-keyholder-attack");
        cp_r(log, la);
        pchie_anchor_log lg; (void)pchie_anchor_log_load(&lg, la, &err);
        pchie_anchor_record a; (void)pchie_anchor_record_parse(lg.recs[3], &a, &err);
        pchie_ratchet_file_result d = pchie_rederive_ratchet_chain(doctored, NULL, 0);
        char hx[65]; pchie_hex(d.head, 32, hx);
        free(a.chain_head_sha256); a.chain_head_sha256 = dupstr(hx);
        pchie_buf can; pchie_buf_init(&can); (void)pchie_anchor_canonical(&a, &can);
        free(lg.recs[3]); lg.recs[3] = dupstr(pchie_buf_cstr(&can));
        pchie_buf_free(&can);
        pchie_buf all; pchie_buf_init(&all);
        for (size_t i = 0; i < lg.n; ++i) pchie_buf_printf(&all, "%s\n", lg.recs[i]);
        char *alp = j2(la, "anchors.log");
        (void)pchie_anchor_spit(alp, pchie_buf_cstr(&all), &err);
        free(alp); pchie_buf_free(&all); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg);
        pchie_anchor_log lg2; (void)pchie_anchor_log_load(&lg2, la, &err);
        pchie_sth sth; (void)pchie_anchor_make_sth(&lg2, 4, &sth, &err);
        pchie_sth_free(&sth); pchie_anchor_log_free(&lg2);
        Out o = do_verify(3, doctored, "", held4, la, "");
        show("keyholder rewrite, re-signed tree head", &o);
        check(o.rc == 1 && out_has(&o, "PASS sth_signature") && out_has(&o, "PASS chain_rederive") &&
                  out_has(&o, "FAIL consistency_vs_witness") && out_has(&o, "FAIL witness_cosig"),
              "recompute test (keyholder): re-signed rewrite FAILS against the witness-held head");
        out_free(&o); free(la);
    }
    {
        char *lr = j2(T, "log-rewound");
        cp_r(log, lr);
        pchie_anchor_log lg; (void)pchie_anchor_log_load(&lg, lr, &err);
        pchie_buf s; pchie_buf_init(&s);
        for (size_t i = 0; i < 2 && i < lg.n; ++i) pchie_buf_printf(&s, "%s\n", lg.recs[i]);
        char *alp = j2(lr, "anchors.log");
        (void)pchie_anchor_spit(alp, pchie_buf_cstr(&s), &err);
        free(alp); pchie_buf_free(&s); pchie_anchor_log_free(&lg);
        pchie_anchor_log lg2; (void)pchie_anchor_log_load(&lg2, lr, &err);
        pchie_sth sth; (void)pchie_anchor_make_sth(&lg2, 2, &sth, &err);
        pchie_sth_free(&sth); pchie_anchor_log_free(&lg2);
        Out o = do_verify(0, v1[0], emitted_fp[0], held4, lr, "");
        show("rewind to 2 entries", &o);
        char *wc = j2(T, "witness-producer-copy");
        cp_r(wprod, wc);
        char *pk = j2(T, "rewind-packet.txt");
        char *cs = j2(T, "rewind-cosig.txt");
        char *ta[] = {(char *)"witness-packet", lr, (char *)"cortana-producer", pk};
        Out tp = tool_n(ta, 4); out_free(&tp);
        char *tb[] = {(char *)"witness-cosign", wc, (char *)"cortana-producer", pk, cs};
        Out w = tool_n(tb, 5);
        check(o.rc == 1 && out_has(&o, "FAIL consistency_vs_witness") && w.rc == 1 && out_has(&w, "ROLLBACK"),
              "rewind test: truncated log FAILS consistency against the witness-held head; witness refuses to cosign");
        out_free(&o); out_free(&w); free(lr); free(wc); free(pk); free(cs);
    }
    /* Backward fabrication */
    {
        char *body = slurp(rf);
        size_t nL = 0;
        char **L = split_lines(body, &nL);
        free(body);
        pchie_ratchet_genesis g; gen_init(&g, "run-ratchet", W);
        uint8_t ck[32], head[32];
        (void)pchie_ratchet_genesis_state(&g, ck, &err);
        pchie_ratchet_genesis_head(ck, head);
        uint8_t keys[200][32];
        size_t nk = 0;
        memcpy(keys[nk++], ck, 32);
        for (size_t i = 2; i < nL; ++i) {
            char tag[32]; kv *m = NULL; size_t nm = 0;
            split_fields(L[i], tag, sizeof tag, &m, &nm);
            if (!strcmp(tag, "step")) {
                pchie_chain_record r; memset(&r, 0, sizeof r);
                r.kind = (pchie_record_kind)strtoul(kvget(m, nm, "kind"), NULL, 10);
                uint8_t pay[4096]; size_t pn = 0;
                (void)pchie_anchor_unhex(kvget(m, nm, "payload"), pay, sizeof pay, &pn, &err);
                r.payload = pay; r.payload_len = pn;
                uint8_t mk[32], s[32];
                pchie_ratchet_step_key(ck, mk);
                pchie_ratchet_seal(mk, head, strtoull(kvget(m, nm, "n"), NULL, 10), &r, s);
                memcpy(keys[nk++], mk, 32);
                pchie_ratchet_advance(ck, s, ck);
                memcpy(head, s, 32);
            } else {
                uint8_t det[32], cmt[32];
                (void)pchie_anchor_unhex32(kvget(m, nm, "detail_sha256"), det, &err);
                (void)pchie_ratchet_epoch_commitment((uint32_t)strtoul(kvget(m, nm, "epoch"), NULL, 10), head,
                                                     strtoull(kvget(m, nm, "parent_length"), NULL, 10), kvget(m, nm, "event"),
                                                     kvget(m, nm, "run_id"), det, 32, cmt, &err);
                pchie_ratchet_reroot_state(head, cmt, ck);
                pchie_ratchet_reroot_head(ck, cmt, head);
            }
            memcpy(keys[nk++], ck, 32);
            kvfree(m, nm);
        }
        free_lines(L, nL);
        pchie_buf corpus; pchie_buf_init(&corpus);
        char *srf = slurp(rf); pchie_buf_append(&corpus, srf, strlen(srf)); free(srf);
        char *alog = j2(log, "anchors.log"); char *sa = slurp(alog); pchie_buf_append(&corpus, sa, strlen(sa)); free(sa); free(alog);
        char *slat = j2(log, "sth_latest.txt"); char *ss = slurp(slat); pchie_buf_append(&corpus, ss, strlen(ss)); free(ss); free(slat);
        corpus_walk(&corpus, log);
        const char *cs = pchie_buf_cstr(&corpus);
        size_t hits = 0;
        for (size_t i = 0; i < nk; ++i) {
            char hx[65]; pchie_hex(keys[i], 32, hx);
            if (strstr(cs, hx)) ++hits;
            if (memmem(cs, corpus.len, keys[i], 32)) ++hits;
        }
        char msg[200];
        snprintf(msg, sizeof msg, "backward fabrication: none of %zu chain states or step keys appear in the chain file or the log (one-way steps tested in pchie_ratchet_chain)", nk);
        check(hits == 0 && nk > 80, msg);
        pchie_buf_free(&corpus);
    }

    /* Epoch confusion */
    char *pf = j2(T, "fork-parent.txt"), *fa = j2(T, "fork-a.txt"), *fb = j2(T, "fork-b.txt");
    uint8_t ph[32]; size_t pl = 0;
    {
        pchie_ratchet_genesis g; gen_init(&g, "fork-parent", W);
        pchie_hash_chain c; (void)pchie_chain_init_ratchet(&c, &g, &err);
        pchie_ratchet_file_writer w; (void)pchie_ratchet_file_writer_open(&w, pf, &c, &err);
        char store[80];
        for (int i = 0; i < 10; ++i) {
            char rec[80]; snprintf(rec, sizeof rec, "parent t=%d", i);
            pchie_chain_record r = step_record(rec, store, sizeof store);
            (void)pchie_ratchet_file_writer_append(&w, &r, &err);
        }
        pchie_ratchet_file_writer_close(&w);
        pchie_chain_head(&c, ph); pl = pchie_chain_length(&c);
        pchie_chain_destroy(&c);
    }
    {
        const char *idsb[2] = {"fork-a", "fork-b"};
        const char *tags[2] = {"branch a", "branch b"};
        char *paths[2] = {fa, fb};
        for (int b = 0; b < 2; ++b) {
            pchie_ratchet_genesis g; gen_init(&g, "fork-parent", W);
            pchie_hash_chain c; (void)pchie_chain_init_ratchet(&c, &g, &err);
            pchie_chain_restore_head(&c, ph, 32, pl);
            pchie_ratchet_file_writer w; (void)pchie_ratchet_file_writer_open(&w, paths[b], &c, &err);
            (void)pchie_ratchet_file_writer_copy_entries(&w, pf, &err);
            char msg[80]; snprintf(msg, sizeof msg, "fork of fork-parent at entry 10 -> %s", idsb[b]);
            uint8_t d[32]; pchie_sha256((const uint8_t *)msg, strlen(msg), d);
            (void)pchie_ratchet_file_writer_reroot(&w, "fork", idsb[b], d, 32, &err);
            char store[80];
            for (int i = 0; i < 8; ++i) {
                char rec[80]; snprintf(rec, sizeof rec, "%s t=%d", tags[b], i);
                pchie_chain_record r = step_record(rec, store, sizeof store);
                (void)pchie_ratchet_file_writer_append(&w, &r, &err);
            }
            pchie_ratchet_file_writer_close(&w); pchie_chain_destroy(&c);
        }
    }
    Out ea = do_emit("fork-a", fa), eb = do_emit("fork-b", fb);
    char *held6 = j2(T, "witness-held-size6.txt");
    char *hs6 = j2(wprod, "last_cosigned_sth.txt");
    cp_r(hs6, held6); free(hs6);
    {
        char *As = slurp(fa), *Bs = slurp(fb);
        size_t nA = 0, nB = 0;
        char **A = split_lines(As, &nA), **B = split_lines(Bs, &nB);
        free(As); free(Bs);
        pchie_buf s1, s2; pchie_buf_init(&s1); pchie_buf_init(&s2);
        for (size_t i = 0; i < nA; ++i) { pchie_buf_printf(&s1, "%s\n", A[i]); pchie_buf_printf(&s2, "%s\n", A[i]); }
        uint64_t st1 = 20, st2 = 20;
        const size_t bsteps = 2 + 10 + 1, bepoch = 2 + 10;
        for (size_t i = bsteps; i < nB; ++i) {
            char *l = dupstr(B[i]);
            char *p = strstr(l, "|n=");
            char *e = p ? strchr(p + 1, '|') : NULL;
            if (p && e) { *p = 0; pchie_buf_printf(&s1, "%s|n=%llu%s\n", l, (unsigned long long)st1++, e); }
            else pchie_buf_printf(&s1, "%s\n", l);
            free(l);
        }
        for (size_t i = bepoch; i < nB; ++i) {
            char *l = dupstr(B[i]);
            char *p = strstr(l, "|n=");
            char *e = p ? strchr(p + 1, '|') : NULL;
            if (p && e) { *p = 0; pchie_buf_printf(&s2, "%s|n=%llu%s\n", l, (unsigned long long)st2++, e); }
            else pchie_buf_printf(&s2, "%s\n", l);
            free(l);
        }
        char *f1 = j2(T, "fork-straight-line.txt"), *f2 = j2(T, "fork-straight-line-with-epoch.txt");
        (void)pchie_anchor_spit(f1, pchie_buf_cstr(&s1), &err);
        (void)pchie_anchor_spit(f2, pchie_buf_cstr(&s2), &err);
        pchie_buf_free(&s1); pchie_buf_free(&s2); free_lines(A, nA); free_lines(B, nB);
        char *fpea = field(ea.text, "fingerprint"), *fpeb = field(eb.text, "fingerprint");
        Out pa = do_verify(4, fa, fpea, held6, log, "");
        Out pb = do_verify(5, fb, fpeb, held6, log, "");
        Out x1 = do_verify(5, f1, "", held6, log, "");
        Out x2 = do_verify(5, f2, "", held6, log, "");
        Out x3 = do_verify(4, f1, "", held6, log, "");
        Out x4 = do_verify(5, fa, "", held6, log, "");
        show("epoch confusion, B steps appended to A", &x1);
        show("epoch confusion, B epoch and steps appended to A", &x2);
        check(pa.rc == 0 && pb.rc == 0, "epoch confusion: each fork branch verifies PASS under its own epoch commitment");
        check(x1.rc == 1 && x2.rc == 1 && x3.rc == 1 && x4.rc == 1 && out_has(&x1, "FAIL chain_rederive") &&
                  out_has(&x2, "not one straight line") && out_has(&x4, "FAIL epoch"),
              "epoch confusion test: two branches of one parent presented as one line FAIL; branch A against B's anchor FAILS");
        out_free(&pa); out_free(&pb); out_free(&x1); out_free(&x2); out_free(&x3); out_free(&x4);
        free(fpea); free(fpeb); free(f1); free(f2);
    }
    out_free(&ea); out_free(&eb);

    /* Generation separation */
    {
        Out a = do_verify(0, v1[0], "", held4, log, "v2");
        Out b = do_verify(3, rf, "", held4, log, "v1");
        Out c = do_verify(3, v1[0], "", held4, log, "");
        Out d = do_verify(0, rf, "", held4, log, "");
        Out ok1 = do_verify(0, v1[0], "", held4, log, "");
        Out ok2 = do_verify(3, rf, "", held4, log, "");
        show("v1 chain under the ratchet rule", &a);
        show("ratcheted chain under the v1 rule", &b);
        check(ok1.rc == 0 && ok2.rc == 0 && a.rc == 1 && b.rc == 1 && c.rc == 1 && d.rc == 1 &&
                  out_has(&a, "not a ratcheted chain file") && out_has(&b, "FAIL chain_generation") &&
                  out_has(&c, "FAIL chain_generation") && out_has(&d, "FAIL chain_generation"),
              "generation separation test: each chain PASSES under its own rule and FAILS cleanly under the other (no crash, exit 1)");
        out_free(&a); out_free(&b); out_free(&c); out_free(&d); out_free(&ok1); out_free(&ok2);
    }
    /* Thread neutrality */
    {
        char seals_by[5][65], heads_by[5][65], roots_by[5][65];
        char *anchors_by[5] = {0};
        const int workers_list[5] = {1, 2, 4, 8, 16};
        const size_t N = 256;
        for (int wi = 0; wi < 5; ++wi) {
            const int workers = workers_list[wi];
            char *payloads[256] = {0};
            size_t arrived[256] = {0};
            atomic_size_t arrival = 0;
            pthread_t pool[16];
            neut_job jobs[16];
            for (int w = 0; w < workers; ++w) {
                jobs[w] = (neut_job){(size_t)w, (size_t)workers, N, payloads, arrived, &arrival};
                pthread_create(&pool[w], NULL, neut_worker, &jobs[w]);
            }
            for (int w = 0; w < workers; ++w) pthread_join(pool[w], NULL);
            size_t ooo = 0;
            for (size_t i = 0; i < N; ++i) ooo += arrived[i] != i;
            char *f, *lw;
            xasprintf(&f, "%s/thread-neutral-%d.txt", T, workers);
            xasprintf(&lw, "%s/log-thread-%d", T, workers);
            pchie_ratchet_genesis g; gen_init(&g, "run-thread-neutral", W);
            pchie_hash_chain c; (void)pchie_chain_init_ratchet(&c, &g, &err);
            pchie_ratchet_file_writer wr; (void)pchie_ratchet_file_writer_open(&wr, f, &c, &err);
            char store[96];
            uint8_t det[32]; memset(det, 0x22, 32);
            for (size_t id = 0; id < N; ++id) {
                if (id == 128) (void)pchie_ratchet_file_writer_reroot(&wr, "resume", "run-thread-neutral", det, 32, &err);
                pchie_chain_record r = step_record(payloads[id], store, sizeof store);
                (void)pchie_ratchet_file_writer_append(&wr, &r, &err);
            }
            pchie_ratchet_file_writer_close(&wr);
            char *body = slurp(f);
            size_t nL = 0;
            char **Ls = split_lines(body, &nL);
            free(body);
            pchie_buf seals; pchie_buf_init(&seals);
            for (size_t i = 0; i < nL; ++i) {
                char *p = strstr(Ls[i], "|seal=");
                if (p) pchie_buf_append(&seals, p + 6, 64);
                else if (!strncmp(Ls[i], "epoch|", 6)) {
                    char *h = strstr(Ls[i], "|head=");
                    if (h) pchie_buf_append_str(&seals, h + 6);
                }
            }
            free_lines(Ls, nL);
            uint8_t sh[32], chead[32];
            pchie_sha256((const uint8_t *)pchie_buf_cstr(&seals), seals.len, sh);
            pchie_hex(sh, 32, seals_by[wi]);
            pchie_chain_head(&c, chead);
            pchie_hex(chead, 32, heads_by[wi]);
            pchie_buf_free(&seals); pchie_chain_destroy(&c);
            for (size_t i = 0; i < N; ++i) free(payloads[i]);
            char *ia[] = {(char *)"init", lw, (char *)"test-log"};
            Out oi = tool_n(ia, 3); out_free(&oi);
            char *ea2[] = {(char *)"emit", lw, (char *)"--run-id", (char *)"run-thread-neutral", (char *)"--label",
                           (char *)"Scratch", (char *)"--weights", (char *)W, (char *)"--chain-file", f, (char *)"--emitted",
                           (char *)EMIT};
            Out e = tool_n(ea2, 12);
            char *alog = j2(lw, "anchors.log");
            char *raw = slurp(alog);
            anchors_by[wi] = pchie_anchor_trim_dup(raw);
            free(raw); free(alog);
            char *rt = field(e.text, "root");
            snprintf(roots_by[wi], 65, "%s", rt);
            free(rt);
            printf("  -- workers=%d arrivals_out_of_canonical_order=%zu seals_sha256=%.16s head=%.16s root=%.16s\n", workers, ooo,
                   seals_by[wi], heads_by[wi], roots_by[wi]);
            out_free(&e); free(f); free(lw);
        }
        bool same = true;
        for (int i = 1; i < 5; ++i)
            same &= !strcmp(seals_by[i], seals_by[0]) && !strcmp(heads_by[i], heads_by[0]) &&
                    !strcmp(anchors_by[i], anchors_by[0]) && !strcmp(roots_by[i], roots_by[0]);
        check(same, "thread neutrality, ratcheted generation: identical seals, head, anchor record and tree root at 1/2/4/8/16 workers");
        for (int i = 0; i < 5; ++i) free(anchors_by[i]);
    }

    /* Witness exchange */
    {
        char *rpath = j2(wremote, "public.key");
        char *rpub_raw = slurp(rpath); free(rpath);
        char *rpub = pchie_anchor_trim_dup(rpub_raw); free(rpub_raw);
        char *reg = j2(log, "witness_registry.txt");
        char *line; xasprintf(&line, "remote-test=%s\n", rpub);
        (void)pchie_anchor_spit(reg, line, &err);
        free(line); free(reg); free(rpub);
        char *p1 = j2(T, "witness-packet-1.txt"), *c1 = j2(T, "witness-cosig-1.txt");
        char *p2 = j2(T, "witness-packet-2.txt"), *c2 = j2(T, "witness-cosig-2.txt");
        char *ta[] = {(char *)"witness-packet", log, (char *)"remote-test", p1};
        Out a = tool_n(ta, 4);
        char *tb[] = {(char *)"witness-cosign", wremote, (char *)"remote-test", p1, c1};
        Out b = tool_n(tb, 5);
        char *tc[] = {(char *)"intake", log, (char *)"remote-test", c1};
        Out c = tool_n(tc, 4);
        char *extra = j2(T, "run-v1-extra.txt");
        char *s = slurp(v1[2]);
        pchie_buf sb; pchie_buf_init(&sb);
        pchie_buf_append_str(&sb, s); pchie_buf_append_str(&sb, "obs extra\n");
        (void)pchie_anchor_spit(extra, pchie_buf_cstr(&sb), &err);
        pchie_buf_free(&sb); free(s);
        Out e = do_emit("run-v1-extra", extra);
        char *td[] = {(char *)"witness-packet", log, (char *)"remote-test", p2};
        Out d = tool_n(td, 4);
        char *tf[] = {(char *)"witness-cosign", wremote, (char *)"remote-test", p2, c2};
        Out f = tool_n(tf, 5);
        char *tg[] = {(char *)"intake", log, (char *)"remote-test", c2};
        Out g = tool_n(tg, 4);
        char *pk1 = slurp(p1), *pk2 = slurp(p2);
        pchie_buf pk; pchie_buf_init(&pk);
        pchie_buf_append_str(&pk, pk1); pchie_buf_append_str(&pk, pk2);
        free(pk1); free(pk2);
        bool leak = false;
        for (int i = 0; i < 4; ++i) leak |= strstr(pchie_buf_cstr(&pk), ids[i]) != NULL;
        leak |= strstr(pchie_buf_cstr(&pk), W) != NULL;
        {
            pchie_anchor_log lg; (void)pchie_anchor_log_load(&lg, log, &err);
            for (size_t i = 0; i < lg.n; ++i) {
                pchie_anchor_record ar; (void)pchie_anchor_record_parse(lg.recs[i], &ar, &err);
                if (ar.chain_head_sha256 && strstr(pchie_buf_cstr(&pk), ar.chain_head_sha256)) leak = true;
                pchie_anchor_record_free(&ar);
            }
            pchie_anchor_log_free(&lg);
        }
        pchie_buf_free(&pk);
        char *c2s = slurp(c2);
        char *bad = pchie_anchor_trim_dup(c2s); free(c2s);
        if (strlen(bad) >= 3) bad[strlen(bad) - 3] = (bad[strlen(bad) - 3] == 'a') ? 'b' : 'a';
        char *badp = j2(T, "witness-cosig-bad.txt");
        pchie_buf bb; pchie_buf_init(&bb); pchie_buf_printf(&bb, "%s\n", bad);
        (void)pchie_anchor_spit(badp, pchie_buf_cstr(&bb), &err);
        pchie_buf_free(&bb); free(bad);
        char *th[] = {(char *)"intake", log, (char *)"remote-test", badp};
        Out h = tool_n(th, 4);
        show("second witness packet", &d);
        show("intake", &g);
        check(a.rc == 0 && b.rc == 0 && out_has(&c, "INTAKE PASS") && e.rc == 0 && out_has(&d, "from=6") && f.rc == 0 &&
                  out_has(&g, "INTAKE PASS") && out_has(&h, "INTAKE FAIL") && !leak,
              "witness exchange: packets carry tree heads and a consistency proof only; remote cosign and intake PASS; tampered cosignature FAILS");
        out_free(&a); out_free(&b); out_free(&c); out_free(&d); out_free(&e); out_free(&f); out_free(&g); out_free(&h);
        free(p1); free(c1); free(p2); free(c2); free(extra); free(badp);
    }
    /* Secret genesis salt */
    {
        uint8_t salt[32], wsalt[32];
        for (size_t i = 0; i < 32; ++i) salt[i] = (uint8_t)(0xA5 ^ (i * 7));
        memcpy(wsalt, salt, 32); wsalt[0] ^= 1;
        char shx[65], whx[65];
        pchie_hex(salt, 32, shx); pchie_hex(wsalt, 32, whx);
        char *sf = j2(T, "throwaway-genesis-salt.txt"), *wrong = j2(T, "wrong-genesis-salt.txt"), *f = j2(T, "run-salted.txt");
        char sfl[80], wfl[80];
        snprintf(sfl, sizeof sfl, "%s\n", shx); snprintf(wfl, sizeof wfl, "%s\n", whx);
        (void)pchie_anchor_spit(sf, sfl, &err); (void)pchie_anchor_spit(wrong, wfl, &err);
        {
            pchie_ratchet_genesis g; gen_init(&g, "run-salted", W);
            (void)pchie_ratchet_genesis_with_secret_salt(&g, salt, 32);
            pchie_hash_chain c; (void)pchie_chain_init_ratchet(&c, &g, &err);
            pchie_ratchet_file_writer w; (void)pchie_ratchet_file_writer_open(&w, f, &c, &err);
            char store[80];
            for (int i = 0; i < 12; ++i) {
                char rec[80]; snprintf(rec, sizeof rec, "salted t=%d", i);
                pchie_chain_record r = step_record(rec, store, sizeof store);
                (void)pchie_ratchet_file_writer_append(&w, &r, &err);
            }
            (void)pchie_ratchet_file_writer_reroot(&w, "resume", "run-salted", rd, 32, &err);
            for (int i = 12; i < 17; ++i) {
                char rec[80]; snprintf(rec, sizeof rec, "salted t=%d", i);
                pchie_chain_record r = step_record(rec, store, sizeof store);
                (void)pchie_ratchet_file_writer_append(&w, &r, &err);
            }
            pchie_ratchet_file_writer_close(&w); pchie_chain_destroy(&c);
        }
        Out nosalt_emit = do_emit("run-salted", f);
        char *ea2[] = {(char *)"emit", (char *)log, (char *)"--run-id", (char *)"run-salted", (char *)"--label", (char *)"Scratch",
                       (char *)"--weights", (char *)W, (char *)"--chain-file", f, (char *)"--genesis-salt-file", sf,
                       (char *)"--witness-dir", (char *)wprod, (char *)"--witness-id", (char *)"cortana-producer",
                       (char *)"--emitted", (char *)EMIT};
        Out e = tool_n(ea2, 18);
        char *idx = field(e.text, "anchor_index"), *fp = field(e.text, "fingerprint");
        char *okv[] = {(char *)"verify", (char *)log, (char *)"--anchor-index", idx, (char *)"--chain-file", f,
                       (char *)"--genesis-salt-file", sf, (char *)"--fingerprint", fp};
        Out ok = tool_n(okv, 10);
        char *nov[] = {(char *)"verify", (char *)log, (char *)"--anchor-index", idx, (char *)"--chain-file", f,
                       (char *)"--fingerprint", fp};
        Out no = tool_n(nov, 8);
        char *badv[] = {(char *)"verify", (char *)log, (char *)"--anchor-index", idx, (char *)"--chain-file", f,
                        (char *)"--genesis-salt-file", wrong, (char *)"--fingerprint", fp};
        Out bad = tool_n(badv, 10);
        show("salted chain, verified with its salt", &ok);
        show("salted chain, verified without the salt", &no);
        char *alogp = j2(log, "anchors.log");
        char *cf = slurp(f), *al = slurp(alogp); free(alogp);
        pchie_buf corpus; pchie_buf_init(&corpus);
        pchie_buf_append_str(&corpus, cf); pchie_buf_append_str(&corpus, al);
        free(cf); free(al);
        char *cgen = field(e.text, "chain_generation");
        char genbuf[80] = {0};
        (void)pchie_ratchet_file_generation_copy(rf, genbuf, sizeof genbuf);
        char *rbody = slurp(rf);
        pchie_ratchet_file_result rr0 = pchie_rederive_ratchet_chain(rf, NULL, 0);
        check(nosalt_emit.rc != 0 && out_has(&nosalt_emit, "salt is required") && e.rc == 0 &&
                  !strcmp(cgen, PCHIE_RATCHET_SALTED_GENERATION_ID) && ok.rc == 0 && out_has(&ok, "OVERALL PASS") && no.rc == 1 &&
                  out_has(&no, "salt is required") && bad.rc == 1 && out_has(&bad, "does not match the chain's salt commitment") &&
                  !strstr(pchie_buf_cstr(&corpus), shx),
              "secret-salt mode: anchors and verifies only with its salt; without it or with a wrong salt FAILS cleanly; salt never written");
        check(!strcmp(genbuf, PCHIE_RATCHET_GENERATION_ID) && !strstr(rbody, "salt_commitment") && rr0.ok,
              "secret-salt mode is off by default: the default ratcheted chain stays recomputable with no salt");
        pchie_buf_free(&corpus); free(rbody); free(cgen); free(idx); free(fp);
        out_free(&nosalt_emit); out_free(&e); out_free(&ok); out_free(&no); out_free(&bad);
        free(sf); free(wrong); free(f);
    }

    /* Fingerprint generations */
    {
        const char *h = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
        char f1[72], f2[72], f3[72];
        (void)pchie_fingerprint_for(h, "golden-run", "", PCHIE_FP_ITERS, f1);
        (void)pchie_fingerprint_for(h, "golden-run", PCHIE_RATCHET_GENERATION_ID, PCHIE_FP_ITERS, f2);
        (void)pchie_fingerprint_for(h, "golden-run", PCHIE_RATCHET_SALTED_GENERATION_ID, PCHIE_FP_ITERS, f3);
        pchie_ratchet_file_result rr = pchie_rederive_ratchet_chain(rf, NULL, 0);
        char hx[65], fv1[72], fv2[72];
        pchie_hex(rr.head, 32, hx);
        (void)pchie_fingerprint(hx, "run-ratchet", PCHIE_FP_ITERS, fv1);
        (void)pchie_fingerprint_for(hx, "run-ratchet", PCHIE_RATCHET_GENERATION_ID, PCHIE_FP_ITERS, fv2);
        Out v1rule = do_verify(3, rf, fv1, held4, log, "");
        Out v2rule = do_verify(3, rf, fv2, held4, log, "");
        printf("  -- same head and run id: v1=%s\n     v2-ratchet=%s\n     v2-ratchet-salted=%s\n", f1, f2, f3);
        check(!strcmp(f1, "10946 64075 96542 49169 15837 49247 60686 95747 96227 50449 55335 59234") && strcmp(f2, f1) != 0 &&
                  strcmp(f3, f1) != 0 && strcmp(f3, f2) != 0 && strlen(f2) == 71 && v2rule.rc == 0 &&
                  out_has(&v2rule, "covers chain_generation") && v1rule.rc == 1 && out_has(&v1rule, "FAIL fingerprint"),
              "fingerprint differs across generations; v1 fingerprint pinned unchanged; a v1-rule number does not pass for a ratcheted anchor");
        out_free(&v1rule); out_free(&v2rule);
    }

    /* Witness policy */
    {
        char *bench = j2(pdir, "bench.txt"), *three = j2(pdir, "three-way.txt");
        char *wjd = j2(T, "witness-jd-local"), *wsrv = j2(T, "witness-server-a");
        char *ka[] = {(char *)"witness-keygen", wjd};
        char *kb[] = {(char *)"witness-keygen", wsrv};
        Out k1 = tool_n(ka, 2), k2 = tool_n(kb, 2); out_free(&k1); out_free(&k2);
        char *jpubp = j2(wjd, "public.key"), *spubp = j2(wsrv, "public.key");
        char *jpub = pchie_anchor_trim_dup(slurp(jpubp)), *spub = pchie_anchor_trim_dup(slurp(spubp));
        free(jpubp); free(spubp);
        char *reg, *regp = j2(log, "witness_registry.txt");
        xasprintf(&reg, "jd-local=%s\ncortana-producer=%s\nelfie=UNREGISTERED\nserver-a=%s\n", jpub, prod_pub, spub);
        (void)pchie_anchor_spit(regp, reg, &err);
        free(reg); free(regp); free(jpub); free(spub);
        char *rp1 = j2(T, "run-policy-1.txt");
        (void)pchie_anchor_spit(rp1, "obs policy t=0\nobs policy t=1\n", &err);
        Out e1 = do_emit("run-policy-1", rp1);
        char *i1 = field(e1.text, "anchor_index");
        char *vm[] = {(char *)"verify", (char *)log, (char *)"--anchor-index", i1, (char *)"--policy", bench};
        Out missing = tool_n(vm, 6);
        show("bench policy, only Cortana has cosigned", &missing);
        char *c1a[] = {(char *)"cosign-local", (char *)log, wjd, (char *)"jd-local"};
        Out c1 = tool_n(c1a, 4);
        char *vp[] = {(char *)"verify", (char *)log, (char *)"--anchor-index", i1, (char *)"--policy", bench};
        Out pass = tool_n(vp, 6);
        char *vt[] = {(char *)"verify", (char *)log, (char *)"--anchor-index", i1, (char *)"--policy", three};
        Out threeway = tool_n(vt, 6);
        show("bench policy after the jd-local cosign", &pass);
        show("three-way policy (Elfie not enrolled)", &threeway);
        char *tsz = field(e1.text, "tree_size");
        char *jc; xasprintf(&jc, "%s/cosigs/%s_jd-local.txt", log, tsz);
        char *keep = slurp(jc);
        char *tkeep = pchie_anchor_trim_dup(keep);
        if (strlen(tkeep) >= 5) tkeep[strlen(tkeep) - 5] = (tkeep[strlen(tkeep) - 5] == 'a') ? 'b' : 'a';
        pchie_buf tb; pchie_buf_init(&tb); pchie_buf_printf(&tb, "%s\n", tkeep);
        (void)pchie_anchor_spit(jc, pchie_buf_cstr(&tb), &err);
        pchie_buf_free(&tb);
        Out tampered = tool_n(vp, 6);
        (void)pchie_anchor_spit(jc, keep, &err);
        free(keep); free(tkeep); free(jc); free(tsz);
        char *rp2 = j2(T, "run-policy-2.txt");
        (void)pchie_anchor_spit(rp2, "obs policy t=2\n", &err);
        Out e2 = do_emit("run-policy-2", rp2);
        char *c2a[] = {(char *)"cosign-local", (char *)log, wjd, (char *)"jd-local"};
        Out c2 = tool_n(c2a, 4);
        char *i2 = field(e2.text, "anchor_index");
        char *v2a[] = {(char *)"verify", (char *)log, (char *)"--anchor-index", i2, (char *)"--policy", bench};
        Out pass2 = tool_n(v2a, 6);
        char *pfour = j2(T, "policy-four-servers.txt");
        (void)pchie_anchor_spit(pfour, "policy=four-servers\nwitnesses=jd-local,cortana-producer,elfie,server-a\nthreshold=3\n", &err);
        char *c3a[] = {(char *)"cosign-local", (char *)log, wsrv, (char *)"server-a"};
        Out c3 = tool_n(c3a, 4);
        char *v4[] = {(char *)"verify", (char *)log, (char *)"--anchor-index", i2, (char *)"--policy", pfour};
        Out four = tool_n(v4, 6);
        check(missing.rc == 1 && out_has(&missing, "FAIL witness_policy") && out_has(&missing, "MISSING jd-local"),
              "witness policy: bench FAILS when the jd-local cosigner is missing");
        check(c1.rc == 0 && pass.rc == 0 && out_has(&pass, "PASS witness_policy") && out_has(&pass, "valid=2/3") &&
                  threeway.rc == 1 && out_has(&threeway, "not signed: elfie"),
              "witness policy: bench 2-of-2 (jd-local + cortana-producer) PASSES; the defined three-way policy still needs Elfie");
        check(tampered.rc == 1 && out_has(&tampered, "FAIL witness_policy") && c2.rc == 0 && out_has(&c2, "tree_size=") &&
                  pass2.rc == 0,
              "witness policy: a tampered jd-local cosignature FAILS; the next cosign checks consistency from its last head and PASSES");
        check(c3.rc == 0 && four.rc == 0 && out_has(&four, "valid=3/4"), "witness policy: open for N witnesses (four listed, threshold 3) PASSES");
        out_free(&e1); out_free(&missing); out_free(&c1); out_free(&pass); out_free(&threeway);
        out_free(&tampered); out_free(&e2); out_free(&c2); out_free(&pass2); out_free(&c3); out_free(&four);
        free(i1); free(i2); free(bench); free(three); free(wjd); free(wsrv); free(rp1); free(rp2); free(pfour);
    }
    /* Key substitution */
    {
        char *log2 = j2(T, "log-substitute");
        char *ia[] = {(char *)"init", log2, (char *)"test-log"};
        Out oi = tool_n(ia, 3);
        check(oi.rc == 0, "setup: a second throwaway log with the same log id and its own key");
        out_free(&oi);
        char *ea2[] = {(char *)"emit", log2, (char *)"--run-id", (char *)"substitute", (char *)"--label", (char *)"Scratch",
                       (char *)"--weights", (char *)W, (char *)"--chain-file", v1[0], (char *)"--emitted", (char *)EMIT};
        Out e2 = tool_n(ea2, 12);
        char *ps = j2(T, "packet-substitute.txt"), *cs = j2(T, "cosig-substitute.txt");
        char *pka[] = {(char *)"witness-packet", log2, (char *)"remote-test", ps};
        Out pk = tool_n(pka, 4);
        char *sa[] = {(char *)"witness-cosign", wremote, (char *)"remote-test", ps, cs};
        Out sub = tool_n(sa, 5);
        show("cosign a packet from a log with a different key", &sub);
        char *tpub = j2(wremote, "trusted_log_pub.txt");
        char *lpubp = j2(log, "keys/public.key");
        char *tp = exists_p(tpub) ? pchie_anchor_trim_dup(slurp(tpub)) : dupstr("");
        char *lp = pchie_anchor_trim_dup(slurp(lpubp));
        const bool pinned = exists_p(tpub) && !strcmp(tp, lp);
        check(e2.rc == 0 && pk.rc == 0 && sub.rc == 1 && out_has(&sub, "LOG KEY CHANGED") && !exists_p(cs) && pinned,
              "key substitution: the witness pinned the log key on first contact and refuses a packet under a different key");
        char *wf = j2(T, "witness-pinned-ahead");
        char *kg[] = {(char *)"witness-keygen", wf};
        Out kgo = tool_n(kg, 2); out_free(&kgo);
        char *tr[] = {(char *)"witness-trust", wf, lp};
        Out tro = tool_n(tr, 3);
        char *pg = j2(T, "packet-pinned-good.txt"), *pb = j2(T, "packet-pinned-bad.txt");
        char *pb1[] = {(char *)"witness-packet", log2, (char *)"pinned-ahead", pb};
        char *pg1[] = {(char *)"witness-packet", log, (char *)"pinned-ahead", pg};
        Out o1 = tool_n(pb1, 4), o2 = tool_n(pg1, 4); out_free(&o1); out_free(&o2);
        char *cbad = j2(T, "cosig-pinned-bad.txt"), *cgood = j2(T, "cosig-pinned-good.txt");
        char *bad[] = {(char *)"witness-cosign", wf, (char *)"pinned-ahead", pb, cbad};
        char *good[] = {(char *)"witness-cosign", wf, (char *)"pinned-ahead", pg, cgood};
        Out bado = tool_n(bad, 5), goodo = tool_n(good, 5);
        char *l2pubp = j2(log2, "keys/public.key");
        char *l2pub = pchie_anchor_trim_dup(slurp(l2pubp)); free(l2pubp);
        char *retr[] = {(char *)"witness-trust", wf, l2pub};
        Out retro = tool_n(retr, 3);
        check(tro.rc == 0 && bado.rc == 1 && out_has(&bado, "LOG KEY CHANGED") && goodo.rc == 0 && retro.rc != 0,
              "key substitution: a key pinned with witness-trust refuses another log on first contact, accepts its own, and cannot be silently re-pinned");
        char *wl = j2(T, "witness-legacy");
        cp_r(wprod, wl);
        char *tpin = j2(wl, "trusted_log_pub.txt"); unlink(tpin); free(tpin);
        char *pl2 = j2(T, "packet-legacy.txt");
        char *pl[] = {(char *)"witness-packet", log2, (char *)"cortana-producer", pl2};
        Out plo = tool_n(pl, 4); out_free(&plo);
        char *cl = j2(T, "cosig-legacy.txt");
        char *leg[] = {(char *)"witness-cosign", wl, (char *)"cortana-producer", pl2, cl};
        Out lego = tool_n(leg, 5);
        check(lego.rc == 1 && out_has(&lego, "LOG KEY CHANGED"),
              "key substitution: a witness with held state but no pin refuses a key that did not sign its held head");
        out_free(&e2); out_free(&pk); out_free(&sub); out_free(&tro); out_free(&bado); out_free(&goodo); out_free(&retro); out_free(&lego);
        free(log2); free(ps); free(cs); free(tpub); free(lpubp); free(tp); free(lp);
        free(wf); free(pg); free(pb); free(cbad); free(cgood); free(l2pub); free(wl); free(pl2); free(cl);
    }

    /* Witness ids */
    {
        char *esc = j2(T, "cosig-escape.txt");
        char *pkt = j2(T, "witness-packet-2.txt");
        char *aa[] = {(char *)"witness-cosign", wremote, (char *)"../escape", pkt, esc};
        Out a = tool_n(aa, 5);
        char *bb[] = {(char *)"emit", (char *)log, (char *)"--run-id", (char *)"bad-id", (char *)"--label", (char *)"Scratch",
                      (char *)"--weights", (char *)W, (char *)"--chain-file", v1[0], (char *)"--witness-dir", (char *)wprod,
                      (char *)"--witness-id", (char *)"a/b", (char *)"--emitted", (char *)EMIT};
        Out b = tool_n(bb, 16);
        char longid[66]; memset(longid, 'w', 65); longid[65] = 0;
        char *pl = j2(T, "packet-long-id.txt");
        char *cc[] = {(char *)"witness-packet", (char *)log, longid, pl};
        Out c = tool_n(cc, 4);
        char *dd[] = {(char *)"cosign-local", (char *)log, (char *)wprod, (char *)".hidden"};
        Out d = tool_n(dd, 4);
        char *escdir = j2(T, "escape");
        check(a.rc != 0 && b.rc != 0 && c.rc != 0 && d.rc != 0 && !exists_p(esc) && !exists_p(escdir),
              "witness ids: path separators, '..', leading dots and over-long ids are refused before any file is touched");
        check(pchie_witness_id_ok("cortana-producer") && pchie_witness_id_ok("jd-local") && pchie_witness_id_ok("server_a.2") &&
                  !pchie_witness_id_ok("") && !pchie_witness_id_ok("a\\b") && !pchie_witness_id_ok("-x") &&
                  !pchie_witness_id_ok("a..b"),
              "witness ids: the allowlist accepts the ids in use and rejects the rest");
        out_free(&a); out_free(&b); out_free(&c); out_free(&d);
        free(esc); free(pkt); free(pl); free(escdir);
    }

    /* Concurrent signing (retry on BUSY so all 32 land; library itself does not wait) */
    {
        char *kd = j2(T, "concurrent-key");
        (void)pchie_anchor_mkdir_p(kd);
        (void)pchie_anchor_keygen(kd, "pchie.anchor.test.concurrent", &err);
        char *kp = j2(kd, "signing.key");
        char *pubp = j2(kd, "public.key");
        char *pubhex = pchie_anchor_trim_dup(slurp(pubp)); free(pubp);
        uint8_t pub[48]; size_t pn = 0;
        (void)pchie_anchor_unhex(pubhex, pub, 48, &pn, &err);
        free(pubhex);
        const int threads = 8, per = 4;
        uint8_t sigs[32][PCHIE_HBS_SIG_LEN];
        size_t slen[32] = {0};
        char *msgs[32] = {0};
        atomic_int errors = 0;
        pthread_t pool[8];
        sign_job jobs[8];
        int starts[8];
        for (int t = 0; t < threads; ++t) {
            starts[t] = t * per;
            jobs[t] = (sign_job){kp, t, per, sigs, slen, msgs, &starts[t], &errors};
            pthread_create(&pool[t], NULL, sign_worker, &jobs[t]);
        }
        for (int t = 0; t < threads; ++t) pthread_join(pool[t], NULL);
        uint32_t qs[32];
        size_t nq = 0, n = 0;
        bool all_verify = true;
        for (int k = 0; k < 32; ++k) {
            if (!msgs[k] || slen[k] == 0) continue;
            const uint8_t *sg = sigs[k];
            uint32_t q = ((uint32_t)sg[0] << 24) | ((uint32_t)sg[1] << 16) | ((uint32_t)sg[2] << 8) | (uint32_t)sg[3];
            qs[nq++] = q;
            ++n;
            all_verify &= pchie_hbs_verify(pub, (const uint8_t *)msgs[k], strlen(msgs[k]), sg, slen[k]);
        }
        size_t nuniq = 0;
        for (size_t i = 0; i < nq; ++i) {
            bool seen = false;
            for (size_t j = 0; j < i; ++j) if (qs[j] == qs[i]) { seen = true; break; }
            if (!seen) ++nuniq;
        }
        pchie_hbs_key after;
        (void)pchie_anchor_load_key(kp, &after, &err);
        const uint32_t next_q = after.next_q;
        pchie_hbs_key_free(&after);
        bool no_temp = true;
        DIR *dd = opendir(kd);
        if (dd) {
            struct dirent *de;
            while ((de = readdir(dd))) if (strstr(de->d_name, ".tmp")) no_temp = false;
            closedir(dd);
        }
        const int ev = atomic_load(&errors);
        printf("  -- concurrent signing: %zu signatures, %zu distinct leaves, next_q=%u, errors=%d\n", n, nuniq, next_q, ev);
        check(ev == 0 && n == (size_t)(threads * per) && nuniq == n && next_q == (uint32_t)n && all_verify && no_temp,
              "concurrent signing: 8 threads x 4 signatures under the key lock use 32 distinct leaves, all verify, next_q = 32, no temp files left");
        for (int k = 0; k < 32; ++k) free(msgs[k]);
        free(kd); free(kp);
    }

    /* Concurrent emit */
    if (exe && exe[0]) {
        char *lc = j2(T, "log-concurrent");
        char *ia[] = {(char *)"init", lc, (char *)"test-log-concurrent"};
        Out oi = tool_n(ia, 3);
        check(oi.rc == 0, "concurrent emit: throwaway log created");
        out_free(&oi);
        const int procs = 8, per = 3;
        atomic_int launched_ok = 0, dup_ok = 0;
        pthread_t pool[8];
        emit_job jobs[8];
        for (int t = 0; t < procs; ++t) {
            jobs[t] = (emit_job){exe, lc, W, EMIT, T, t, per, &launched_ok, &dup_ok};
            pthread_create(&pool[t], NULL, emit_worker, &jobs[t]);
        }
        for (int t = 0; t < procs; ++t) pthread_join(pool[t], NULL);
        pchie_anchor_log after; (void)pchie_anchor_log_load(&after, lc, &err);
        size_t nids = 0;
        char *idlist[64] = {0};
        bool linked = true;
        for (size_t j = 0; j < after.n; ++j) {
            pchie_anchor_record aj; (void)pchie_anchor_record_parse(after.recs[j], &aj, &err);
            bool seen = false;
            for (size_t k = 0; k < nids; ++k) if (aj.run_id && !strcmp(idlist[k], aj.run_id)) seen = true;
            if (!seen && aj.run_id) idlist[nids++] = dupstr(aj.run_id);
            char expect[65];
            if (j == 0) { memset(expect, '0', 64); expect[64] = 0; }
            else {
                uint8_t h[32];
                pchie_sha256((const uint8_t *)after.recs[j - 1], strlen(after.recs[j - 1]), h);
                pchie_hex(h, 32, expect);
            }
            if (!aj.prev_anchor_sha256 || strcmp(aj.prev_anchor_sha256, expect) != 0) linked = false;
            pchie_anchor_record_free(&aj);
        }
        char *latp = j2(lc, "sth_latest.txt");
        char *lat = pchie_anchor_trim_dup(slurp(latp));
        pchie_sth latest; pchie_sth_init(&latest);
        (void)pchie_sth_parse(lat, &latest, &err);
        uint8_t root[32];
        (void)pchie_anchor_log_root(&after, after.n, root, &err);
        printf("  -- concurrent emit: %zu records, %zu run ids, linked=%d, same-id emits accepted=%d\n", after.n, nids, linked,
               atomic_load(&dup_ok));
        check(atomic_load(&launched_ok) == procs * per && atomic_load(&dup_ok) == 1 && after.n == (size_t)(procs * per + 1) &&
                  nids == after.n,
              "concurrent emit: 8 processes x 3 emits all land once, and of two racing emits of one run id exactly one is accepted");
        check(linked && latest.tree_size == after.n && memcmp(latest.root, root, 32) == 0,
              "concurrent emit: the anchor chain stays linked (no fork) and the latest signed head covers every record");
        pchie_sth_free(&latest); pchie_anchor_log_free(&after);
        for (size_t i = 0; i < nids; ++i) free(idlist[i]);
        free(latp); free(lat); free(lc);
    } else
        check(true, "concurrent emit: skipped (no tool path given)");
    /* Short command lines and malformed intake */
    {
        bool all_refused = true;
        char bad[400] = {0};
        const struct { const char *cmd; int min; } cmds[] = {
            {"init", 4}, {"witness-keygen", 3}, {"witness-trust", 4}, {"fingerprint", 4},
            {"emit", 3}, {"witness-packet", 5}, {"cosign-local", 5}, {"witness-cosign", 6},
            {"intake", 5}, {"prove-inclusion", 4}, {"prove-consistency", 5}, {"verify", 3}};
        char *nowhere = j2(T, "short-args-never-created");
        for (size_t ci = 0; ci < sizeof cmds / sizeof cmds[0]; ++ci) {
            for (int n = 2; n < cmds[ci].min; ++n) {
                char *a[12];
                int na = 0;
                a[na++] = (char *)cmds[ci].cmd;
                for (int k = 2; k < n; ++k) a[na++] = nowhere;
                Out o = tool_n(a, na);
                if (o.rc != 2 && o.rc != 3) {
                    all_refused = false;
                    char tmp[64];
                    snprintf(tmp, sizeof tmp, " %s/%d", cmds[ci].cmd, n);
                    strncat(bad, tmp, sizeof bad - strlen(bad) - 1);
                }
                out_free(&o);
            }
        }
        char msg[512];
        snprintf(msg, sizeof msg,
                 "short command lines: every subcommand with too few arguments is refused with a usage error and touches nothing%s",
                 bad);
        check(all_refused && !exists_p(nowhere), msg);
        char *lm = j2(T, "log-malformed");
        char *ia[] = {(char *)"init", lm, (char *)"test-log-malformed"};
        Out oi = tool_n(ia, 3); out_free(&oi);
        char *regp = j2(lm, "witness_registry.txt");
        char reg[128]; memset(reg, 'a', 96); reg[96] = 0;
        char *regline; xasprintf(&regline, "w1=%s\n", reg);
        (void)pchie_anchor_spit(regp, regline, &err);
        free(regline); free(regp);
        char *cn = j2(T, "cosig-nosig.txt"), *cz = j2(T, "cosig-nosize.txt");
        (void)pchie_anchor_spit(cn, "garbage\n", &err);
        (void)pchie_anchor_spit(cz, "pchie.cosig.v1|witness=w1|sig=00\n", &err);
        char *aa[] = {(char *)"intake", lm, (char *)"w1", cn};
        char *bb[] = {(char *)"intake", lm, (char *)"w1", cz};
        Out a = tool_n(aa, 4), b = tool_n(bb, 4);
        check(a.rc == 1 && out_has(&a, "malformed cosignature") && b.rc == 1 && out_has(&b, "malformed cosignature"),
              "intake: a cosignature with no signature field or no tree size is reported as malformed");
        out_free(&a); out_free(&b); free(nowhere); free(lm); free(cn); free(cz);
    }

    /* Exhausted key */
    {
        char *kd = j2(T, "exhausted-key");
        (void)pchie_anchor_mkdir_p(kd);
        (void)pchie_anchor_keygen(kd, "pchie.anchor.test.exhausted", &err);
        char *kp = j2(kd, "signing.key");
        pchie_hbs_key k;
        (void)pchie_anchor_load_key(kp, &k, &err);
        k.next_q = PCHIE_HBS_LEAVES;
        (void)pchie_anchor_save_key(kp, &k, &err);
        pchie_hbs_key_free(&k);
        char *before = file_sha(kp);
        uint8_t sig[PCHIE_HBS_SIG_LEN]; size_t sl = 0;
        const bool threw = !pchie_anchor_sign_persist(kp, "after exhaustion", sig, &sl, &err);
        pchie_hbs_key after;
        (void)pchie_anchor_load_key(kp, &after, &err);
        const uint32_t nq = after.next_q;
        pchie_hbs_key_free(&after);
        char *afters = file_sha(kp);
        check(threw && nq == PCHIE_HBS_LEAVES && !strcmp(afters, before),
              "exhausted key: signing refuses with every leaf used, and the key file is left exactly as it was");
        free(before); free(afters); free(kd); free(kp);
    }

    /* Neutrality */
    {
        bool same = true;
        for (int i = 0; i < 4; ++i) {
            char *now = file_sha(before_path[i]);
            same &= !strcmp(now, before_sha[i]);
            free(now);
        }
        pchie_anchor_record a;
        pchie_anchor_record_init(&a);
        a.run_id = dupstr("golden-run");
        a.label = dupstr("Scratch");
        a.weights_sha256 = dupstr("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        a.chain_head_sha256 = dupstr("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
        a.chain_length = 3;
        a.prev_anchor_sha256 = dupstr("0000000000000000000000000000000000000000000000000000000000000000");
        a.emitted_utc = dupstr("2026-11-13T00:00:00Z");
        uint8_t rh[32];
        char hx[65], fp[72];
        pchie_anchor_record_hash(&a, rh);
        pchie_hex(rh, 32, hx);
        (void)pchie_fingerprint("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", "golden-run", PCHIE_FP_ITERS, fp);
        check(same, "neutrality: run chain files byte-identical after emit and verify");
        check(!strcmp(hx, "3a1cb1fa7e8cf4851771926397e53b40b53e708d66cacd6f85bdd37e49a99606") &&
                  !strcmp(fp, "10946 64075 96542 49169 15837 49247 60686 95747 96227 50449 55335 59234"),
              "neutrality: v1 anchor record hash and fingerprint equal the values from the untouched tree");
        pchie_anchor_record_free(&a);
    }

    printf("ANCHOR-VERIFIER: %d passed, %d failed\n", passes, failures);
    if (!failures) rm_rf(T);
    return failures ? 1 : 0;
}
