/* pchie_anchor CLI: local append-only log, signed tree heads, proofs, file-based witness exchange, verifier.
 * Side tool: reads finished-run artifacts; never linked into a run. No network. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pchie_c/posix_compat.h"

static int die3(const char *m) { fprintf(stderr, "ERROR: %s\n", m); return 3; }
static char *dupstr(const char *s) {
    const size_t n = s ? strlen(s) : 0;
    char *p = malloc(n + 1);
    if (p) { if (s) memcpy(p, s, n + 1); else p[0] = 0; }
    return p;
}
static const char *argk(int argc, char **argv, const char *k, const char *def) {
    for (int i = 1; i + 1 < argc; ++i)
        if (!strcmp(argv[i], k)) return argv[i + 1];
    return def;
}
static int need(int argc, const char *cmd, int n, const char *usage) {
    if (argc < n) {
        char b[256];
        snprintf(b, sizeof b, "usage: pchie_anchor %s %s", cmd, usage);
        return die3(b);
    }
    return 0;
}
static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
/* C1-R05: SHA-256 of a file's bytes, hex. Used to bind the completed receipt and its
 * detached signature into an emitted record by digest. */
static bool hash_file_hex(const char *path, char out_hex[65]) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    pchie_sha256_ctx c;
    pchie_sha256_init(&c);
    uint8_t buf[8192];
    size_t n;
    bool bad = false;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) pchie_sha256_update(&c, buf, n);
    if (ferror(f)) bad = true;
    fclose(f);
    if (bad) return false;
    uint8_t d[32];
    pchie_sha256_final(&c, d);
    pchie_hex(d, 32, out_hex);
    return true;
}
static char *join2(const char *a, const char *b) {
    char *p;
    if (asprintf(&p, "%s/%s", a, b) < 0) return NULL;
    return p;
}
static char *join3(const char *a, const char *b, const char *c) {
    char *p;
    if (asprintf(&p, "%s/%s/%s", a, b, c) < 0) return NULL;
    return p;
}

/* asprintf wrapper: returns the length, or -1 with *out = NULL on failure. Callers must check. */
static int xasprintf(char **out, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vasprintf(out, fmt, ap);
    va_end(ap);
    if (n < 0) *out = NULL;
    return n;
}

typedef struct { pchie_sth old_sth, new_sth; uint8_t (*proof)[32]; size_t n_proof; uint8_t log_pub[48]; bool has_old; } packet;
static void packet_free(packet *p) { pchie_sth_free(&p->old_sth); pchie_sth_free(&p->new_sth); free(p->proof); memset(p, 0, sizeof *p); }

/* local reset */
static void bzero_buf(pchie_buf *b) { if (b) b->len = 0; }

static bool write_packet(const packet *p, pchie_buf *out) {
    bzero_buf(out);
    char lpx[97];
    pchie_hex(p->log_pub, 48, lpx);
    if (!pchie_buf_printf(out, "pchie.witness_packet.v1\nlog_pub=%s\n", lpx)) return false;
    if (p->has_old) {
        pchie_buf ol;
        pchie_buf_init(&ol);
        (void)pchie_sth_line(&p->old_sth, &ol);
        pchie_buf_printf(out, "old_sth=%s\n", pchie_buf_cstr(&ol));
        pchie_buf_free(&ol);
    }
    pchie_buf nl;
    pchie_buf_init(&nl);
    (void)pchie_sth_line(&p->new_sth, &nl);
    pchie_buf_printf(out, "new_sth=%s\nconsistency_proof=", pchie_buf_cstr(&nl));
    pchie_buf_free(&nl);
    for (size_t i = 0; i < p->n_proof; ++i) {
        char hx[65];
        pchie_hex(p->proof[i], 32, hx);
        if (i) pchie_buf_append_str(out, ",");
        pchie_buf_append_str(out, hx);
    }
    pchie_buf_append_str(out, "\n");
    return true;
}

static bool read_kv(const char *path, char ***keys, char ***vals, size_t *n, const char **err) {
    *keys = *vals = NULL;
    *n = 0;
    char *text = NULL;
    size_t tn = 0;
    if (!pchie_anchor_slurp(path, &text, &tn, err)) return false;
    /* split lines */
    char *s = text;
    while (*s) {
        char *nl = strchr(s, '\n');
        if (nl) *nl = 0;
        size_t L = strlen(s);
        if (L && s[L - 1] == '\r') s[L - 1] = 0;
        if (s[0] && s[0] != '#') {
            char *eq = strchr(s, '=');
            if (eq) {
                *eq = 0;
                char **nk = realloc(*keys, (*n + 1) * sizeof *nk);
                char **nv = realloc(*vals, (*n + 1) * sizeof *nv);
                if (!nk || !nv) { free(text); return false; }
                *keys = nk;
                *vals = nv;
                (*keys)[*n] = dupstr(s);
                (*vals)[*n] = dupstr(eq + 1);
                ++*n;
            }
        }
        if (!nl) break;
        s = nl + 1;
    }
    free(text);
    return true;
}
static const char *kvget(char **k, char **v, size_t n, const char *key) {
    for (size_t i = 0; i < n; ++i)
        if (!strcmp(k[i], key)) return v[i];
    return NULL;
}
static void kvfree(char **k, char **v, size_t n) {
    for (size_t i = 0; i < n; ++i) { free(k[i]); free(v[i]); }
    free(k);
    free(v);
}

static bool parse_packet(const char *path, packet *p, const char **err) {
    memset(p, 0, sizeof *p);
    char **k = NULL, **v = NULL;
    size_t n = 0;
    if (!read_kv(path, &k, &v, &n, err)) return false;
    const char *lp = kvget(k, v, n, "log_pub");
    size_t pn = 0;
    if (!lp || !pchie_anchor_unhex(lp, p->log_pub, 48, &pn, err) || pn != 48) { kvfree(k, v, n); return false; }
    const char *os = kvget(k, v, n, "old_sth");
    if (os) {
        if (!pchie_sth_parse(os, &p->old_sth, err)) { kvfree(k, v, n); return false; }
        p->has_old = true;
    }
    const char *ns = kvget(k, v, n, "new_sth");
    if (!ns || !pchie_sth_parse(ns, &p->new_sth, err)) { kvfree(k, v, n); return false; }
    const char *cp = kvget(k, v, n, "consistency_proof");
    if (cp && cp[0]) {
        const char *s = cp;
        while (*s) {
            const char *comma = strchr(s, ',');
            const size_t hl = comma ? (size_t)(comma - s) : strlen(s);
            char hx[80];
            if (hl >= sizeof hx) { kvfree(k, v, n); return false; }
            memcpy(hx, s, hl);
            hx[hl] = 0;
            if (hx[0]) {
                uint8_t (*np)[32] = realloc(p->proof, (p->n_proof + 1) * 32);
                if (!np) { kvfree(k, v, n); return false; }
                p->proof = np;
                if (!pchie_anchor_unhex32(hx, p->proof[p->n_proof], err)) { kvfree(k, v, n); return false; }
                ++p->n_proof;
            }
            s += hl;
            if (*s == ',') ++s;
        }
    }
    kvfree(k, v, n);
    return true;
}

static const char *kTrustedLogPub = "trusted_log_pub.txt";

/* returns malloc'd reason or NULL on success; *cosig_line malloc'd */
static char *witness_cosign(const char *wdir, const char *wid, const packet *p, char **cosig_line) {
    *cosig_line = NULL;
    if (!pchie_witness_id_ok(wid)) return dupstr("bad witness id");
    if (!pchie_anchor_mkdir_p(wdir)) return dupstr("cannot mkdir");
    char *lockp = join2(wdir, "witness.lock");
    pchie_anchor_lock lk;
    char lerr[160];
    if (!pchie_anchor_lock_acquire(&lk, lockp, lerr, sizeof lerr)) { free(lockp); return dupstr(lerr); }
    free(lockp);
    char *st = join2(wdir, "last_cosigned_sth.txt");
    char *pin = join2(wdir, kTrustedLogPub);
    const bool pinned = exists(pin), held_exists = exists(st);
    const char *err = "";
    if (pinned) {
        char *s = NULL;
        size_t n = 0;
        (void)pchie_anchor_slurp(pin, &s, &n, &err);
        char *t = pchie_anchor_trim_dup(s ? s : "");
        free(s);
        char lpx[97];
        pchie_hex(p->log_pub, 48, lpx);
        if (strcmp(lpx, t) != 0) {
            free(t); free(st); free(pin); pchie_anchor_lock_release(&lk);
            return dupstr("LOG KEY CHANGED: the packet's log key is not the key this witness pinned");
        }
        free(t);
    } else if (held_exists) {
        char *s = NULL;
        size_t n = 0;
        (void)pchie_anchor_slurp(st, &s, &n, &err);
        char *t = pchie_anchor_trim_dup(s ? s : "");
        free(s);
        pchie_sth held;
        if (!pchie_sth_parse(t, &held, &err)) { free(t); free(st); free(pin); pchie_anchor_lock_release(&lk); return dupstr("bad held sth"); }
        free(t);
        pchie_buf tx;
        pchie_buf_init(&tx);
        (void)pchie_sth_signed_text(&held, &tx);
        const bool ok = pchie_hbs_verify(p->log_pub, (const uint8_t *)pchie_buf_cstr(&tx), tx.len, held.sig, held.sig_len);
        pchie_buf_free(&tx);
        pchie_sth_free(&held);
        if (!ok) {
            free(st); free(pin); pchie_anchor_lock_release(&lk);
            return dupstr("LOG KEY CHANGED: the witness-held head was not signed by the packet's log key");
        }
    }
    {
        pchie_buf tx;
        pchie_buf_init(&tx);
        (void)pchie_sth_signed_text(&p->new_sth, &tx);
        const bool ok = pchie_hbs_verify(p->log_pub, (const uint8_t *)pchie_buf_cstr(&tx), tx.len, p->new_sth.sig, p->new_sth.sig_len);
        pchie_buf_free(&tx);
        if (!ok) { free(st); free(pin); pchie_anchor_lock_release(&lk); return dupstr("new STH signature invalid"); }
    }
    if (held_exists) {
        char *s = NULL;
        size_t n = 0;
        (void)pchie_anchor_slurp(st, &s, &n, &err);
        char *t = pchie_anchor_trim_dup(s ? s : "");
        free(s);
        pchie_sth held;
        if (!pchie_sth_parse(t, &held, &err)) { free(t); free(st); free(pin); pchie_anchor_lock_release(&lk); return dupstr("bad held sth"); }
        free(t);
        if (strcmp(held.log_id, p->new_sth.log_id) != 0) {
            char *m;
            if (xasprintf(&m, "LOG ID CHANGED: witness holds log '%s', packet is for '%s'", held.log_id, p->new_sth.log_id) < 0)
                m = dupstr("out of memory");
            pchie_sth_free(&held);
            free(st); free(pin); pchie_anchor_lock_release(&lk);
            return m;
        }
        if (p->new_sth.tree_size < held.tree_size) {
            char *m;
            if (xasprintf(&m, "ROLLBACK: new tree_size %llu < witness-held %llu", (unsigned long long)p->new_sth.tree_size,
                          (unsigned long long)held.tree_size) < 0)
                m = dupstr("out of memory");
            pchie_sth_free(&held);
            free(st); free(pin); pchie_anchor_lock_release(&lk);
            return m;
        }
        if (!pchie_anchor_verify_consistency(held.tree_size, held.root, p->new_sth.tree_size, p->new_sth.root, p->proof,
                                             p->n_proof)) {
            pchie_sth_free(&held);
            free(st); free(pin); pchie_anchor_lock_release(&lk);
            return dupstr("consistency proof from witness-held head FAILED");
        }
        pchie_sth_free(&held);
    } else if (p->has_old) {
        if (!pchie_anchor_verify_consistency(p->old_sth.tree_size, p->old_sth.root, p->new_sth.tree_size, p->new_sth.root,
                                             p->proof, p->n_proof)) {
            free(st); free(pin); pchie_anchor_lock_release(&lk);
            return dupstr("consistency proof FAILED (first contact)");
        }
    }
    if (!pinned) {
        char lpx[97], line[128];
        pchie_hex(p->log_pub, 48, lpx);
        snprintf(line, sizeof line, "%s\n", lpx);
        (void)pchie_anchor_spit(pin, line, &err);
    }
    pchie_buf ct;
    pchie_buf_init(&ct);
    (void)pchie_cosig_text(wid, &p->new_sth, &ct);
    uint8_t sig[PCHIE_HBS_SIG_LEN];
    size_t sl = 0;
    char *kp = join2(wdir, "signing.key");
    if (!pchie_anchor_sign_persist(kp, pchie_buf_cstr(&ct), sig, &sl, &err)) {
        char *m = dupstr(err && err[0] ? err : "sign failed");
        free(kp); pchie_buf_free(&ct); free(st); free(pin); pchie_anchor_lock_release(&lk);
        return m;
    }
    free(kp);
    pchie_buf nl;
    pchie_buf_init(&nl);
    (void)pchie_sth_line(&p->new_sth, &nl);
    pchie_buf_printf(&nl, "\n");
    (void)pchie_anchor_spit(st, pchie_buf_cstr(&nl), &err);
    pchie_buf_free(&nl);
    char hx[2 * PCHIE_HBS_SIG_LEN + 1];
    pchie_hex(sig, sl, hx);
    if (xasprintf(cosig_line, "%s|sig=%s", pchie_buf_cstr(&ct), hx) < 0) {
        pchie_buf_free(&ct); free(st); free(pin); pchie_anchor_lock_release(&lk);
        return dupstr("out of memory");
    }
    pchie_buf_free(&ct);
    free(st);
    free(pin);
    pchie_anchor_lock_release(&lk);
    return NULL;
}

static bool read_salt(const char *path, uint8_t *out, size_t cap, size_t *n, const char **err) {
    *n = 0;
    if (!path || !path[0]) return true;
    char *s = NULL, *t;
    size_t m = 0;
    if (!pchie_anchor_slurp(path, &s, &m, err)) return false;
    t = pchie_anchor_trim_dup(s);
    free(s);
    const bool ok = pchie_anchor_unhex(t, out, cap, n, err);
    free(t);
    return ok;
}

typedef struct { char *name; char **witnesses, **required; size_t n_w, n_r, threshold; } policy;
static void policy_free(policy *P) {
    free(P->name);
    for (size_t i = 0; i < P->n_w; ++i) free(P->witnesses[i]);
    for (size_t i = 0; i < P->n_r; ++i) free(P->required[i]);
    free(P->witnesses);
    free(P->required);
    memset(P, 0, sizeof *P);
}
static void split_list(const char *s, char ***out, size_t *n) {
    *out = NULL;
    *n = 0;
    if (!s) return;
    const char *p = s;
    while (*p) {
        while (*p == ' ' || *p == ',') ++p;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != ',') ++e;
        const char *ee = e;
        while (ee > p && (ee[-1] == ' ' || ee[-1] == '\r')) --ee;
        if (ee > p) {
            char *x = malloc((size_t)(ee - p) + 1);
            memcpy(x, p, (size_t)(ee - p));
            x[ee - p] = 0;
            char **np = realloc(*out, (*n + 1) * sizeof *np);
            *out = np;
            (*out)[(*n)++] = x;
        }
        p = e;
    }
}
static void seterr_local(const char **err, const char *m) { if (err) *err = m; }
static bool load_policy(const char *f, policy *P, const char **err) {
    memset(P, 0, sizeof *P);
    char **k = NULL, **v = NULL;
    size_t n = 0;
    if (!read_kv(f, &k, &v, &n, err)) return false;
    P->name = dupstr(kvget(k, v, n, "policy") ? kvget(k, v, n, "policy") : "");
    split_list(kvget(k, v, n, "witnesses"), &P->witnesses, &P->n_w);
    split_list(kvget(k, v, n, "required"), &P->required, &P->n_r);
    const char *th = kvget(k, v, n, "threshold");
    P->threshold = th ? (size_t)strtoul(th, NULL, 10) : 0;
    kvfree(k, v, n);
    if (!P->n_w || P->threshold == 0 || P->threshold > P->n_w) {
        seterr_local(err, "witness policy: need witnesses and 1 <= threshold <= number of witnesses");
        policy_free(P);
        return false;
    }
    for (size_t i = 0; i < P->n_w; ++i)
        if (!pchie_witness_id_ok(P->witnesses[i])) { policy_free(P); *err = "bad witness id"; return false; }
    for (size_t i = 0; i < P->n_r; ++i) {
        bool found = false;
        for (size_t j = 0; j < P->n_w; ++j)
            if (!strcmp(P->required[i], P->witnesses[j])) found = true;
        if (!found) { policy_free(P); *err = "required witness is not listed"; return false; }
    }
    return true;
}
static bool join_ids(char **v, size_t n, char *out, size_t cap) {
    out[0] = 0;
    if (!n) { snprintf(out, cap, "none"); return true; }
    for (size_t i = 0; i < n; ++i) {
        if (i) strncat(out, ",", cap - strlen(out) - 1);
        strncat(out, v[i], cap - strlen(out) - 1);
    }
    return true;
}
static bool check_policy(const pchie_anchor_log *lg, const pchie_sth *s, const policy *P, char *det, size_t dcap, const char **err) {
    char *regp = join2(lg->dir, "witness_registry.txt");
    char **rk = NULL, **rv = NULL;
    size_t rn = 0;
    (void)read_kv(regp, &rk, &rv, &rn, err);
    free(regp);
    char **ok = NULL, **missing = NULL;
    size_t n_ok = 0, n_miss = 0;
    for (size_t i = 0; i < P->n_w; ++i) {
        const char *w = P->witnesses[i];
        bool good = false;
        const char *pub = kvget(rk, rv, rn, w);
        char *cpath;
        if (xasprintf(&cpath, "%s/cosigs/%llu_%s.txt", lg->dir, (unsigned long long)s->tree_size, w) < 0) {
            kvfree(rk, rv, rn); free(ok); free(missing); *err = "out of memory"; return false;
        }
        if (pub && strcmp(pub, "UNREGISTERED") != 0 && exists(cpath)) {
            char *sline = NULL;
            size_t n = 0;
            if (pchie_anchor_slurp(cpath, &sline, &n, err)) {
                char *t = pchie_anchor_trim_dup(sline);
                free(sline);
                const char *found = NULL;
                for (const char *q = t; (q = strstr(q, "|sig=")); ++q) found = q;
                if (found) {
                    char *text = dupstr(t);
                    text[found - t] = 0;
                    pchie_buf want;
                    pchie_buf_init(&want);
                    (void)pchie_cosig_text(w, s, &want);
                    uint8_t pubb[64], sigb[PCHIE_HBS_SIG_LEN + 8];
                    size_t pn = 0, sn = 0;
                    if (!strcmp(pchie_buf_cstr(&want), text) && pchie_anchor_unhex(pub, pubb, sizeof pubb, &pn, err) &&
                        pn == 48 && pchie_anchor_unhex(found + 5, sigb, sizeof sigb, &sn, err))
                        good = pchie_hbs_verify(pubb, (const uint8_t *)text, strlen(text), sigb, sn);
                    pchie_buf_free(&want);
                    free(text);
                }
                free(t);
            }
        }
        free(cpath);
        char ***dest = good ? &ok : &missing;
        size_t *nn = good ? &n_ok : &n_miss;
        char **np = realloc(*dest, (*nn + 1) * sizeof *np);
        *dest = np;
        (*dest)[(*nn)++] = dupstr(w);
    }
    bool req = true;
    char req_missing[256] = {0};
    for (size_t i = 0; i < P->n_r; ++i) {
        bool found = false;
        for (size_t j = 0; j < n_ok; ++j)
            if (!strcmp(ok[j], P->required[i])) found = true;
        if (!found) {
            req = false;
            if (req_missing[0]) strncat(req_missing, ",", sizeof req_missing - 1);
            strncat(req_missing, P->required[i], sizeof req_missing - 1);
        }
    }
    char jok[512], jmiss[512], jreq[512];
    join_ids(ok, n_ok, jok, sizeof jok);
    join_ids(missing, n_miss, jmiss, sizeof jmiss);
    join_ids(P->required, P->n_r, jreq, sizeof jreq);
    snprintf(det, dcap, "policy=%s tree_size=%llu valid=%zu/%zu [%s] need %zu%s not signed: %s", P->name,
             (unsigned long long)s->tree_size, n_ok, P->n_w, jok, P->threshold,
             P->n_r ? (req ? (char[128]){0} /* filled below */ : (char[128]){0}) : "", jmiss);
    /* rebuild det with required clause like C++ */
    if (P->n_r) {
        snprintf(det, dcap,
                 "policy=%s tree_size=%llu valid=%zu/%zu [%s] need %zu required=%s%s not signed: %s", P->name,
                 (unsigned long long)s->tree_size, n_ok, P->n_w, jok, P->threshold, jreq, req ? " present" : "",
                 jmiss);
        if (!req) {
            snprintf(det, dcap,
                     "policy=%s tree_size=%llu valid=%zu/%zu [%s] need %zu required=%s MISSING %s not signed: %s",
                     P->name, (unsigned long long)s->tree_size, n_ok, P->n_w, jok, P->threshold, jreq, req_missing, jmiss);
        }
    }
    const bool pass = n_ok >= P->threshold && req;
    for (size_t i = 0; i < n_ok; ++i) free(ok[i]);
    for (size_t i = 0; i < n_miss; ++i) free(missing[i]);
    free(ok);
    free(missing);
    kvfree(rk, rv, rn);
    return pass;
}

static int Rline(int *fails, const char *name, bool ok, const char *det) {
    printf("%s %s  %s\n", ok ? "PASS" : "FAIL", name, det);
    if (!ok) ++*fails;
    return ok;
}

int pchie_anchor_main(int argc, char **argv) {
    const char *err = "";
    if (argc < 2) {
        fprintf(stderr, "usage: pchie_anchor <init|emit|witness-keygen|witness-trust|cosign-local|witness-cosign|witness-packet|intake|verify|fingerprint|prove-inclusion|prove-consistency|recover> ...\n");
        return 2;
    }
    const char *cmd = argv[1];
    int nr;
    if (!strcmp(cmd, "init")) {
        if ((nr = need(argc, cmd, 4, "<dir> <log_id>"))) return nr;
        char *idp = join2(argv[2], "log_id.txt");
        if (exists(idp)) { free(idp); return die3("log exists; append-only, refusing re-init"); }
        char *keys = join2(argv[2], "keys");
        if (!pchie_anchor_mkdir_p(keys)) { free(idp); free(keys); return die3("cannot mkdir"); }
        char *idline = NULL;
        if (xasprintf(&idline, "%s\n", argv[3]) < 0) { free(idp); free(keys); return die3("out of memory"); }
        if (!pchie_anchor_spit(idp, idline, &err)) { free(idp); free(keys); free(idline); return die3(err); }
        free(idline);
        free(idp);
        if (!pchie_anchor_keygen(keys, "pchie.anchor.logkey.v1", &err)) { free(keys); return die3(err); }
        free(keys);
        char *alp = join2(argv[2], "anchors.log");
        if (!pchie_anchor_spit(alp, "", &err)) { free(alp); return die3(err); }
        free(alp);
        char *pp = join3(argv[2], "keys", "public.key");
        char *s = NULL;
        size_t n = 0;
        if (!pchie_anchor_slurp(pp, &s, &n, &err)) { free(pp); return die3(err); }
        char *t = pchie_anchor_trim_dup(s);
        free(s);
        free(pp);
        printf("log_pub=%s\n", t);
        free(t);
        return 0;
    }
    if (!strcmp(cmd, "witness-keygen")) {
        if ((nr = need(argc, cmd, 3, "<witness_dir>"))) return nr;
        char *kp = join2(argv[2], "signing.key");
        if (exists(kp)) { free(kp); return die3("witness key exists"); }
        free(kp);
        if (!pchie_anchor_mkdir_p(argv[2])) return die3("cannot mkdir");
        if (!pchie_anchor_keygen(argv[2], "pchie.anchor.witnesskey.v1", &err)) return die3(err);
        char *pp = join2(argv[2], "public.key");
        char *s = NULL;
        size_t n = 0;
        if (!pchie_anchor_slurp(pp, &s, &n, &err)) { free(pp); return die3(err); }
        char *t = pchie_anchor_trim_dup(s);
        free(s);
        free(pp);
        printf("witness_pub=%s\n", t);
        free(t);
        return 0;
    }
    if (!strcmp(cmd, "witness-trust")) {
        if (argc < 4) return die3("usage: witness-trust <witness_dir> <log_pub_hex>");
        uint8_t raw[64];
        size_t rn = 0;
        if (!pchie_anchor_unhex(argv[3], raw, sizeof raw, &rn, &err) || rn != 48) return die3("log_pub must be 48 bytes (96 hex digits)");
        char want[97];
        pchie_hex(raw, 48, want);
        if (!pchie_anchor_mkdir_p(argv[2])) return die3("cannot mkdir");
        char *lockp = join2(argv[2], "witness.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lockp, lerr, sizeof lerr)) { free(lockp); return die3(lerr); }
        free(lockp);
        char *pin = join2(argv[2], kTrustedLogPub);
        if (exists(pin)) {
            char *s = NULL;
            size_t n = 0;
            (void)pchie_anchor_slurp(pin, &s, &n, &err);
            char *t = pchie_anchor_trim_dup(s ? s : "");
            free(s);
            const int same = !strcmp(t, want);
            free(t);
            free(pin);
            pchie_anchor_lock_release(&lk);
            if (!same) { printf("WITNESS REFUSED: a different log key is already pinned\n"); return 1; }
            printf("log key already pinned\n");
            return 0;
        }
        char *heldp = join2(argv[2], "last_cosigned_sth.txt");
        if (exists(heldp)) {
            char *s = NULL;
            size_t n = 0;
            (void)pchie_anchor_slurp(heldp, &s, &n, &err);
            char *t = pchie_anchor_trim_dup(s ? s : "");
            free(s);
            pchie_sth held;
            if (!pchie_sth_parse(t, &held, &err)) { free(t); free(heldp); free(pin); pchie_anchor_lock_release(&lk); return die3(err); }
            free(t);
            pchie_buf tx;
            pchie_buf_init(&tx);
            (void)pchie_sth_signed_text(&held, &tx);
            const bool ok = pchie_hbs_verify(raw, (const uint8_t *)pchie_buf_cstr(&tx), tx.len, held.sig, held.sig_len);
            pchie_buf_free(&tx);
            pchie_sth_free(&held);
            if (!ok) {
                free(heldp); free(pin); pchie_anchor_lock_release(&lk);
                printf("WITNESS REFUSED: the witness-held head was not signed by that key\n");
                return 1;
            }
        }
        free(heldp);
        char line[128];
        snprintf(line, sizeof line, "%s\n", want);
        if (!pchie_anchor_spit(pin, line, &err)) { free(pin); pchie_anchor_lock_release(&lk); return die3(err); }
        free(pin);
        pchie_anchor_lock_release(&lk);
        printf("pinned log key %.16s...\n", want);
        return 0;
    }
    if (!strcmp(cmd, "fingerprint")) {
        if ((nr = need(argc, cmd, 4, "<head> <run_id> [chain_generation]"))) return nr;
        char fp[72];
        if (!pchie_fingerprint_for(argv[2], argv[3], argc > 4 ? argv[4] : "", PCHIE_FP_ITERS, fp)) return die3("bad fingerprint input");
        printf("%s\n", fp);
        return 0;
    }
    if (!strcmp(cmd, "emit")) {
        if ((nr = need(argc, cmd, 3, "<dir> --run-id ID --label L --weights W (--chain-file F | --chain-head H --chain-length N)")))
            return nr;
        pchie_anchor_log lg;
        if (!pchie_anchor_log_load(&lg, argv[2], &err)) return die3(err);
        pchie_anchor_record a;
        pchie_anchor_record_init(&a);
        a.run_id = dupstr(argk(argc, argv, "--run-id", ""));
        a.label = dupstr(argk(argc, argv, "--label", ""));
        a.weights_sha256 = dupstr(argk(argc, argv, "--weights", ""));
        if (!a.run_id[0] || strchr(a.run_id, '|')) { pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3("bad run_id"); }
        if (!pchie_anchor_label_ok(a.label)) { pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3("label must be Official|Scratch|Provisional"); }
        uint8_t wtmp[32];
        if (!pchie_anchor_unhex32(a.weights_sha256, wtmp, &err)) { pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
        /* C1-R05: --receipt FILE and --receipt-sig FILE bind the completed experiment
         * receipt and its detached signature into the record by digest (v3 form), so
         * the transparency leaf commits to the exact receipt, not just the journal
         * head. The files themselves stay in the published bundle; the inclusion
         * proof remains external, and nothing in the receipt names the anchor, so
         * there is no circular dependency. */
        const char *rcf = argk(argc, argv, "--receipt", "");
        const char *rsf = argk(argc, argv, "--receipt-sig", "");
        if (rcf[0]) {
            char hx[65];
            if (!hash_file_hex(rcf, hx)) { pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3("cannot read the --receipt file"); }
            a.receipt_sha256 = dupstr(hx);
        }
        if (rsf[0]) {
            char hx[65];
            if (!hash_file_hex(rsf, hx)) { pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3("cannot read the --receipt-sig file"); }
            a.receipt_sig_sha256 = dupstr(hx);
        }
        const char *cf = argk(argc, argv, "--chain-file", "");
        if (cf[0] && pchie_is_ratchet_chain_file(cf)) {
            uint8_t salt[64];
            size_t sl = 0;
            if (!read_salt(argk(argc, argv, "--genesis-salt-file", ""), salt, sizeof salt, &sl, &err)) {
                pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err);
            }
            pchie_ratchet_file_result rr = pchie_rederive_ratchet_chain(cf, sl ? salt : NULL, sl);
            if (!rr.ok) {
                char m[400];
                snprintf(m, sizeof m, "ratcheted chain file does not re-derive: %s (refusing to anchor)", rr.error);
                pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(m);
            }
            if (strcmp(rr.epoch_run_id, a.run_id) != 0) {
                char m[400];
                snprintf(m, sizeof m, "chain file belongs to run %s, not %s (refusing to anchor)", rr.epoch_run_id, a.run_id);
                pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(m);
            }
            if (strcmp(rr.weights_sha256, a.weights_sha256) != 0) {
                pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg);
                return die3("chain file genesis weights differ from --weights (refusing to anchor)");
            }
            char hx[65];
            pchie_hex(rr.head, 32, hx);
            a.chain_head_sha256 = dupstr(hx);
            a.chain_length = rr.length;
            a.chain_generation = dupstr(rr.generation);
            a.epoch_id = dupstr(rr.epoch_id);
            const char *expect = argk(argc, argv, "--expect-head", "");
            if (expect[0] && strcmp(expect, a.chain_head_sha256) != 0) {
                char m[400];
                snprintf(m, sizeof m, "chain file head %s != run-reported head %s (refusing to anchor)", a.chain_head_sha256, expect);
                pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(m);
            }
        } else if (cf[0]) {
            uint8_t h[32];
            uint64_t n = 0;
            if (!pchie_rederive_visnav_chain(cf, h, &n)) { pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3("cannot read chain file"); }
            char hx[65];
            pchie_hex(h, 32, hx);
            a.chain_head_sha256 = dupstr(hx);
            a.chain_length = n;
            const char *expect = argk(argc, argv, "--expect-head", "");
            if (expect[0] && strcmp(expect, a.chain_head_sha256) != 0) {
                char m[400];
                snprintf(m, sizeof m, "chain file head %s != run-reported head %s (refusing to anchor)", a.chain_head_sha256, expect);
                pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(m);
            }
        } else {
            uint8_t h[32];
            const char *ch = argk(argc, argv, "--chain-head", "");
            const char *cl = argk(argc, argv, "--chain-length", "");
            if (!pchie_anchor_unhex32(ch, h, &err)) { pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
            char hx[65];
            pchie_hex(h, 32, hx);
            a.chain_head_sha256 = dupstr(hx);
            a.chain_length = cl[0] ? strtoull(cl, NULL, 10) : 0;
        }
        char *lockp = join2(lg.dir, "anchors.lock");
        pchie_anchor_lock lk;
        char lerr[160];
        if (!pchie_anchor_lock_acquire(&lk, lockp, lerr, sizeof lerr)) {
            free(lockp); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(lerr);
        }
        free(lockp);
        /* re-read the log under the claim */
        char *dir = dupstr(lg.dir);
        pchie_anchor_log_free(&lg);
        if (!pchie_anchor_log_load(&lg, dir, &err)) { free(dir); pchie_anchor_lock_release(&lk); pchie_anchor_record_free(&a); return die3(err); }
        free(dir);
        for (size_t i = 0; i < lg.n; ++i) {
            pchie_anchor_record ex;
            if (pchie_anchor_record_parse(lg.recs[i], &ex, &err) && ex.run_id && !strcmp(ex.run_id, a.run_id)) {
                char m[200];
                snprintf(m, sizeof m, "run_id already anchored: %s", a.run_id);
                pchie_anchor_record_free(&ex);
                pchie_anchor_lock_release(&lk);
                pchie_anchor_record_free(&a);
                pchie_anchor_log_free(&lg);
                return die3(m);
            }
            pchie_anchor_record_free(&ex);
        }
        if (lg.n == 0) a.prev_anchor_sha256 = dupstr("0000000000000000000000000000000000000000000000000000000000000000");
        else {
            uint8_t ph[32];
            char hx[65];
            pchie_sha256((const uint8_t *)lg.recs[lg.n - 1], strlen(lg.recs[lg.n - 1]), ph);
            pchie_hex(ph, 32, hx);
            a.prev_anchor_sha256 = dupstr(hx);
        }
        const char *em = argk(argc, argv, "--emitted", "");
        if (em[0]) a.emitted_utc = dupstr(em);
        else {
            char ts[32];
            pchie_anchor_now_utc(ts);
            a.emitted_utc = dupstr(ts);
        }
        pchie_buf line;
        pchie_buf_init(&line);
        (void)pchie_anchor_canonical(&a, &line);
        char *alp = join2(lg.dir, "anchors.log");
        pchie_buf_printf(&line, "\n");
        if (!pchie_anchor_durable_append(alp, pchie_buf_cstr(&line), line.len, &err)) {
            free(alp); pchie_buf_free(&line); pchie_anchor_lock_release(&lk);
            pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err);
        }
        free(alp);
        /* drop the trailing newline from the stored record */
        line.len--;
        char *rec = dupstr(pchie_buf_cstr(&line));
        pchie_buf_free(&line);
        char **nrrecs = realloc(lg.recs, (lg.n + 1) * sizeof *lg.recs);
        uint8_t (*nL)[32] = realloc(lg.L, (lg.n + 1) * 32);
        lg.recs = nrrecs;
        lg.L = nL;
        lg.recs[lg.n] = rec;
        pchie_anchor_leaf_hash((const uint8_t *)rec, strlen(rec), lg.L[lg.n]);
        lg.n++;
        pchie_sth s;
        if (!pchie_anchor_make_sth(&lg, lg.n, &s, &err)) {
            pchie_anchor_lock_release(&lk);
            pchie_anchor_record_free(&a);
            pchie_anchor_log_free(&lg);
            return die3(err);
        }
        uint8_t rh[32];
        char rhx[65], fp[72];
        pchie_anchor_record_hash(&a, rh);
        pchie_hex(rh, 32, rhx);
        pchie_fingerprint_for(a.chain_head_sha256, a.run_id, a.chain_generation ? a.chain_generation : "", PCHIE_FP_ITERS, fp);
        printf("anchor_index=%zu\nrecord_sha256=%s\nchain_head_sha256=%s\nchain_length=%llu", lg.n - 1, rhx, a.chain_head_sha256,
               (unsigned long long)a.chain_length);
        if (a.chain_generation && a.chain_generation[0])
            printf("\nchain_generation=%s\nepoch_id=%s", a.chain_generation, a.epoch_id ? a.epoch_id : "");
        if (a.receipt_sha256 && a.receipt_sha256[0])
            printf("\nreceipt_sha256=%s\nreceipt_sig_sha256=%s", a.receipt_sha256,
                   a.receipt_sig_sha256 ? a.receipt_sig_sha256 : "");
        char root[65];
        pchie_hex(s.root, 32, root);
        printf("\ntree_size=%llu\nroot=%s\nfingerprint=%s\n", (unsigned long long)s.tree_size, root, fp);
        const char *wd = argk(argc, argv, "--witness-dir", "");
        const char *wid = argk(argc, argv, "--witness-id", "");
        if (wd[0]) {
            if (!pchie_require_witness_id(wid, &err)) {
                pchie_sth_free(&s); pchie_anchor_lock_release(&lk);
                pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err);
            }
            packet p;
            memset(&p, 0, sizeof p);
            if (!pchie_anchor_log_pub(&lg, p.log_pub, &err)) {
                pchie_sth_free(&s); pchie_anchor_lock_release(&lk);
                pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err);
            }
            /* copy new_sth */
            p.new_sth.log_id = dupstr(s.log_id);
            p.new_sth.timestamp_utc = dupstr(s.timestamp_utc);
            p.new_sth.tree_size = s.tree_size;
            memcpy(p.new_sth.root, s.root, 32);
            p.new_sth.sig = malloc(s.sig_len);
            memcpy(p.new_sth.sig, s.sig, s.sig_len);
            p.new_sth.sig_len = s.sig_len;
            char *stp = join2(wd, "last_cosigned_sth.txt");
            if (exists(stp)) {
                char *txt = NULL;
                size_t tn = 0;
                (void)pchie_anchor_slurp(stp, &txt, &tn, &err);
                char *tt = pchie_anchor_trim_dup(txt ? txt : "");
                free(txt);
                if (!pchie_sth_parse(tt, &p.old_sth, &err)) { free(tt); free(stp); packet_free(&p); pchie_sth_free(&s);
                    pchie_anchor_lock_release(&lk); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
                free(tt);
                p.has_old = true;
                if (!pchie_anchor_consistency_proof(lg.L, lg.n, (size_t)p.old_sth.tree_size, (size_t)s.tree_size, &p.proof,
                                                    &p.n_proof, &err)) {
                    free(stp); packet_free(&p); pchie_sth_free(&s);
                    pchie_anchor_lock_release(&lk); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err);
                }
            }
            free(stp);
            char *cl = NULL;
            char *why = witness_cosign(wd, wid, &p, &cl);
            if (why) {
                char m[400];
                snprintf(m, sizeof m, "local witness refused: %s", why);
                free(why); free(cl); packet_free(&p); pchie_sth_free(&s);
                pchie_anchor_lock_release(&lk); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(m);
            }
            char *cp, *body;
            if (xasprintf(&cp, "%s/cosigs/%llu_%s.txt", lg.dir, (unsigned long long)s.tree_size, wid) < 0 ||
                xasprintf(&body, "%s\n", cl) < 0) {
                free(cp); free(body); free(cl); packet_free(&p); pchie_sth_free(&s);
                pchie_anchor_lock_release(&lk); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg);
                return die3("out of memory");
            }
            if (!pchie_anchor_spit(cp, body, &err)) { free(cp); free(body); free(cl); packet_free(&p); pchie_sth_free(&s);
                pchie_anchor_lock_release(&lk); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
            free(cp); free(body); free(cl);
            packet_free(&p);
            printf("cosigned_by=%s\n", wid);
        }
        pchie_sth_free(&s);
        pchie_anchor_lock_release(&lk);
        pchie_anchor_record_free(&a);
        pchie_anchor_log_free(&lg);
        return 0;
    }
    if (!strcmp(cmd, "witness-packet")) {
        if ((nr = need(argc, cmd, 5, "<dir> <witness_id> <outfile>"))) return nr;
        if (!pchie_require_witness_id(argv[3], &err)) return die3(err);
        pchie_anchor_log lg;
        if (!pchie_anchor_log_load(&lg, argv[2], &err)) return die3(err);
        packet p;
        memset(&p, 0, sizeof p);
        if (!pchie_anchor_log_pub(&lg, p.log_pub, &err)) { pchie_anchor_log_free(&lg); return die3(err); }
        char *latest = join2(lg.dir, "sth_latest.txt");
        char *s = NULL;
        size_t n = 0;
        if (!pchie_anchor_slurp(latest, &s, &n, &err)) { free(latest); pchie_anchor_log_free(&lg); return die3(err); }
        free(latest);
        char *t = pchie_anchor_trim_dup(s);
        free(s);
        if (!pchie_sth_parse(t, &p.new_sth, &err)) { free(t); pchie_anchor_log_free(&lg); return die3(err); }
        free(t);
        char *held;
        if (xasprintf(&held, "%s/witness_held/%s.txt", lg.dir, argv[3]) < 0) {
            packet_free(&p); pchie_anchor_log_free(&lg); return die3("out of memory");
        }
        if (exists(held)) {
            char *hs = NULL;
            size_t hn = 0;
            (void)pchie_anchor_slurp(held, &hs, &hn, &err);
            char *ht = pchie_anchor_trim_dup(hs ? hs : "");
            free(hs);
            if (!pchie_sth_parse(ht, &p.old_sth, &err)) { free(ht); free(held); packet_free(&p); pchie_anchor_log_free(&lg); return die3(err); }
            free(ht);
            p.has_old = true;
            if (!pchie_anchor_consistency_proof(lg.L, lg.n, (size_t)p.old_sth.tree_size, (size_t)p.new_sth.tree_size, &p.proof,
                                                &p.n_proof, &err)) {
                free(held); packet_free(&p); pchie_anchor_log_free(&lg); return die3(err);
            }
        }
        free(held);
        pchie_buf txt;
        pchie_buf_init(&txt);
        (void)write_packet(&p, &txt);
        if (!pchie_anchor_spit(argv[4], pchie_buf_cstr(&txt), &err)) {
            pchie_buf_free(&txt); packet_free(&p); pchie_anchor_log_free(&lg); return die3(err);
        }
        pchie_buf_free(&txt);
        if (p.has_old)
            printf("packet=%s new_tree_size=%llu from=%llu proof_nodes=%zu\n", argv[4],
                   (unsigned long long)p.new_sth.tree_size, (unsigned long long)p.old_sth.tree_size, p.n_proof);
        else
            printf("packet=%s new_tree_size=%llu first-contact proof_nodes=%zu\n", argv[4],
                   (unsigned long long)p.new_sth.tree_size, p.n_proof);
        packet_free(&p);
        pchie_anchor_log_free(&lg);
        return 0;
    }
    if (!strcmp(cmd, "cosign-local")) {
        if ((nr = need(argc, cmd, 5, "<dir> <witness_dir> <witness_id>"))) return nr;
        if (!pchie_require_witness_id(argv[4], &err)) return die3(err);
        pchie_anchor_log lg;
        if (!pchie_anchor_log_load(&lg, argv[2], &err)) return die3(err);
        packet p;
        memset(&p, 0, sizeof p);
        if (!pchie_anchor_log_pub(&lg, p.log_pub, &err)) { pchie_anchor_log_free(&lg); return die3(err); }
        char *latest = join2(lg.dir, "sth_latest.txt");
        char *s = NULL;
        size_t n = 0;
        if (!pchie_anchor_slurp(latest, &s, &n, &err)) { free(latest); pchie_anchor_log_free(&lg); return die3(err); }
        free(latest);
        char *t = pchie_anchor_trim_dup(s);
        free(s);
        if (!pchie_sth_parse(t, &p.new_sth, &err)) { free(t); pchie_anchor_log_free(&lg); return die3(err); }
        free(t);
        char *stp = join2(argv[3], "last_cosigned_sth.txt");
        if (exists(stp)) {
            char *hs = NULL;
            size_t hn = 0;
            (void)pchie_anchor_slurp(stp, &hs, &hn, &err);
            char *ht = pchie_anchor_trim_dup(hs ? hs : "");
            free(hs);
            if (!pchie_sth_parse(ht, &p.old_sth, &err)) { free(ht); free(stp); packet_free(&p); pchie_anchor_log_free(&lg); return die3(err); }
            free(ht);
            p.has_old = true;
            if (p.old_sth.tree_size <= p.new_sth.tree_size) {
                if (!pchie_anchor_consistency_proof(lg.L, lg.n, (size_t)p.old_sth.tree_size, (size_t)p.new_sth.tree_size, &p.proof,
                                                    &p.n_proof, &err)) {
                    free(stp); packet_free(&p); pchie_anchor_log_free(&lg); return die3(err);
                }
            }
        }
        free(stp);
        char *cl = NULL;
        char *why = witness_cosign(argv[3], argv[4], &p, &cl);
        if (why) { printf("WITNESS REFUSED: %s\n", why); free(why); free(cl); packet_free(&p); pchie_anchor_log_free(&lg); return 1; }
        char *cp = NULL, *hp = NULL, *body = NULL, *hline = NULL;
        pchie_buf nl;
        pchie_buf_init(&nl);
        (void)pchie_sth_line(&p.new_sth, &nl);
        if (xasprintf(&cp, "%s/cosigs/%llu_%s.txt", lg.dir, (unsigned long long)p.new_sth.tree_size, argv[4]) < 0 ||
            xasprintf(&hp, "%s/witness_held/%s.txt", lg.dir, argv[4]) < 0 ||
            xasprintf(&body, "%s\n", cl) < 0 ||
            xasprintf(&hline, "%s\n", pchie_buf_cstr(&nl)) < 0) {
            pchie_buf_free(&nl); free(cp); free(hp); free(body); free(hline); free(cl);
            packet_free(&p); pchie_anchor_log_free(&lg); return die3("out of memory");
        }
        pchie_buf_free(&nl);
        if (!pchie_anchor_spit(cp, body, &err) || !pchie_anchor_spit(hp, hline, &err)) {
            free(cp); free(hp); free(body); free(hline); free(cl); packet_free(&p); pchie_anchor_log_free(&lg); return die3(err);
        }
        printf("cosigned_by=%s tree_size=%llu\n", argv[4], (unsigned long long)p.new_sth.tree_size);
        free(cp); free(hp); free(body); free(hline); free(cl);
        packet_free(&p);
        pchie_anchor_log_free(&lg);
        return 0;
    }
    if (!strcmp(cmd, "witness-cosign")) {
        if ((nr = need(argc, cmd, 6, "<witness_dir> <witness_id> <packet> <out_cosig>"))) return nr;
        if (!pchie_require_witness_id(argv[3], &err)) return die3(err);
        packet p;
        if (!parse_packet(argv[4], &p, &err)) { packet_free(&p); return die3(err); }
        char *cl = NULL;
        char *why = witness_cosign(argv[2], argv[3], &p, &cl);
        if (why) { printf("WITNESS REFUSED: %s\n", why); free(why); free(cl); packet_free(&p); return 1; }
        char *body;
        if (xasprintf(&body, "%s\n", cl) < 0) { free(cl); packet_free(&p); return die3("out of memory"); }
        if (!pchie_anchor_spit(argv[5], body, &err)) { free(body); free(cl); packet_free(&p); return die3(err); }
        printf("cosigned tree_size=%llu\n", (unsigned long long)p.new_sth.tree_size);
        free(body); free(cl);
        packet_free(&p);
        return 0;
    }
    if (!strcmp(cmd, "intake")) {
        if ((nr = need(argc, cmd, 5, "<dir> <witness_id> <cosig_file>"))) return nr;
        if (!pchie_require_witness_id(argv[3], &err)) return die3(err);
        pchie_anchor_log lg;
        if (!pchie_anchor_log_load(&lg, argv[2], &err)) return die3(err);
        char *regp = join2(lg.dir, "witness_registry.txt");
        char **rk = NULL, **rv = NULL;
        size_t rn = 0;
        (void)read_kv(regp, &rk, &rv, &rn, &err);
        free(regp);
        const char *pub = kvget(rk, rv, rn, argv[3]);
        if (!pub || !strcmp(pub, "UNREGISTERED")) {
            printf("INTAKE FAIL: witness '%s' has no registered public key (slot open)\n", argv[3]);
            kvfree(rk, rv, rn); pchie_anchor_log_free(&lg); return 1;
        }
        char *s = NULL;
        size_t n = 0;
        if (!pchie_anchor_slurp(argv[4], &s, &n, &err)) { kvfree(rk, rv, rn); pchie_anchor_log_free(&lg); return die3(err); }
        char *l = pchie_anchor_trim_dup(s);
        free(s);
        const char *found = NULL;
        for (const char *q = l; (q = strstr(q, "|sig=")); ++q) found = q;
        if (!found) {
            printf("INTAKE FAIL: malformed cosignature (no signature field)\n");
            free(l); kvfree(rk, rv, rn); pchie_anchor_log_free(&lg); return 1;
        }
        char *text = dupstr(l);
        text[found - l] = 0;
        uint8_t sig[PCHIE_HBS_SIG_LEN + 8];
        size_t sl = 0;
        if (!pchie_anchor_unhex(found + 5, sig, sizeof sig, &sl, &err)) {
            printf("INTAKE FAIL: malformed cosignature (no signature field)\n");
            free(text); free(l); kvfree(rk, rv, rn); pchie_anchor_log_free(&lg); return 1;
        }
        const char *ts = strstr(text, "|tree_size=");
        if (!ts) {
            printf("INTAKE FAIL: malformed cosignature (no tree size)\n");
            free(text); free(l); kvfree(rk, rv, rn); pchie_anchor_log_free(&lg); return 1;
        }
        const uint64_t tn = strtoull(ts + 11, NULL, 10);
        pchie_sth sth;
        if (!pchie_anchor_log_sth(&lg, (size_t)tn, &sth, &err)) {
            free(text); free(l); kvfree(rk, rv, rn); pchie_anchor_log_free(&lg); return die3(err);
        }
        pchie_buf want;
        pchie_buf_init(&want);
        (void)pchie_cosig_text(argv[3], &sth, &want);
        if (strcmp(text, pchie_buf_cstr(&want)) != 0) {
            printf("INTAKE FAIL: cosignature does not match our STH at size %llu\n", (unsigned long long)tn);
            pchie_buf_free(&want); pchie_sth_free(&sth); free(text); free(l); kvfree(rk, rv, rn); pchie_anchor_log_free(&lg);
            return 1;
        }
        uint8_t pubb[64];
        size_t pn = 0;
        if (!pchie_anchor_unhex(pub, pubb, sizeof pubb, &pn, &err) || pn != 48 ||
            !pchie_hbs_verify(pubb, (const uint8_t *)text, strlen(text), sig, sl)) {
            printf("INTAKE FAIL: bad signature\n");
            pchie_buf_free(&want); pchie_sth_free(&sth); free(text); free(l); kvfree(rk, rv, rn); pchie_anchor_log_free(&lg);
            return 1;
        }
        char *cp = NULL, *hp = NULL, *body = NULL, *hline = NULL;
        pchie_buf nl;
        pchie_buf_init(&nl);
        (void)pchie_sth_line(&sth, &nl);
        if (xasprintf(&cp, "%s/cosigs/%llu_%s.txt", lg.dir, (unsigned long long)tn, argv[3]) < 0 ||
            xasprintf(&hp, "%s/witness_held/%s.txt", lg.dir, argv[3]) < 0 ||
            xasprintf(&body, "%s\n", l) < 0 ||
            xasprintf(&hline, "%s\n", pchie_buf_cstr(&nl)) < 0) {
            pchie_buf_free(&nl); pchie_buf_free(&want); pchie_sth_free(&sth); free(text); free(l); kvfree(rk, rv, rn);
            free(cp); free(hp); free(body); free(hline); pchie_anchor_log_free(&lg); return die3("out of memory");
        }
        pchie_buf_free(&nl);
        if (!pchie_anchor_spit(cp, body, &err) || !pchie_anchor_spit(hp, hline, &err)) {
            pchie_buf_free(&want); pchie_sth_free(&sth); free(text); free(l); kvfree(rk, rv, rn);
            free(cp); free(hp); free(body); free(hline); pchie_anchor_log_free(&lg); return die3(err);
        }
        printf("INTAKE PASS: %s cosigned tree_size=%llu\n", argv[3], (unsigned long long)tn);
        pchie_buf_free(&want); pchie_sth_free(&sth); free(text); free(l); kvfree(rk, rv, rn);
        free(cp); free(hp); free(body); free(hline);
        pchie_anchor_log_free(&lg);
        return 0;
    }
    if (!strcmp(cmd, "prove-inclusion")) {
        if ((nr = need(argc, cmd, 4, "<dir> <index> [tree_size]"))) return nr;
        pchie_anchor_log lg;
        if (!pchie_anchor_log_load(&lg, argv[2], &err)) return die3(err);
        const size_t i = (size_t)strtoul(argv[3], NULL, 10);
        const size_t n = argc > 4 ? (size_t)strtoul(argv[4], NULL, 10) : lg.n;
        uint8_t (*pr)[32] = NULL;
        size_t np = 0;
        if (!pchie_anchor_inclusion_proof(lg.L, lg.n, i, n, &pr, &np, &err)) { pchie_anchor_log_free(&lg); return die3(err); }
        for (size_t k = 0; k < np; ++k) { char hx[65]; pchie_hex(pr[k], 32, hx); printf("%s\n", hx); }
        free(pr);
        pchie_anchor_log_free(&lg);
        return 0;
    }
    if (!strcmp(cmd, "prove-consistency")) {
        if ((nr = need(argc, cmd, 5, "<dir> <old_size> <new_size>"))) return nr;
        pchie_anchor_log lg;
        if (!pchie_anchor_log_load(&lg, argv[2], &err)) return die3(err);
        uint8_t (*pr)[32] = NULL;
        size_t np = 0;
        if (!pchie_anchor_consistency_proof(lg.L, lg.n, (size_t)strtoul(argv[3], NULL, 10), (size_t)strtoul(argv[4], NULL, 10), &pr,
                                            &np, &err)) {
            pchie_anchor_log_free(&lg); return die3(err);
        }
        for (size_t k = 0; k < np; ++k) { char hx[65]; pchie_hex(pr[k], 32, hx); printf("%s\n", hx); }
        free(pr);
        pchie_anchor_log_free(&lg);
        return 0;
    }
    if (!strcmp(cmd, "verify")) {
        if ((nr = need(argc, cmd, 3, "<dir> --anchor-index i [options]"))) return nr;
        pchie_anchor_log lg;
        if (!pchie_anchor_log_load(&lg, argv[2], &err)) return die3(err);
        const size_t i = (size_t)strtoul(argk(argc, argv, "--anchor-index", "0"), NULL, 10);
        int fails = 0;
        if (i >= lg.n) { Rline(&fails, "anchor_present", false, "index out of range"); pchie_anchor_log_free(&lg); return 1; }
        pchie_anchor_record a;
        if (!pchie_anchor_record_parse(lg.recs[i], &a, &err)) { pchie_anchor_log_free(&lg); return die3(err); }
        char *latest = join2(lg.dir, "sth_latest.txt");
        char *ss = NULL;
        size_t sn = 0;
        if (!pchie_anchor_slurp(latest, &ss, &sn, &err)) { free(latest); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
        free(latest);
        char *st = pchie_anchor_trim_dup(ss);
        free(ss);
        pchie_sth s;
        if (!pchie_sth_parse(st, &s, &err)) { free(st); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
        free(st);
        uint8_t pub[48];
        char det[1024], root16[17];
        if (!pchie_anchor_log_pub(&lg, pub, &err)) { pchie_sth_free(&s); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
        pchie_hex(s.root, 8, root16); /* first 16 hex chars = 8 bytes */
        /* wait, hex of 8 bytes is 16 chars. C++ uses hex(s.root).substr(0, 16) */
        {
            char full[65];
            pchie_hex(s.root, 32, full);
            snprintf(det, sizeof det, "tree_size=%llu root=%.16s", (unsigned long long)s.tree_size, full);
            pchie_buf tx;
            pchie_buf_init(&tx);
            (void)pchie_sth_signed_text(&s, &tx);
            Rline(&fails, "sth_signature", pchie_hbs_verify(pub, (const uint8_t *)pchie_buf_cstr(&tx), tx.len, s.sig, s.sig_len), det);
            pchie_buf_free(&tx);
        }
        uint8_t recroot[32];
        const bool rrok = s.tree_size <= lg.n && pchie_anchor_log_root(&lg, (size_t)s.tree_size, recroot, &err) && memcmp(recroot, s.root, 32) == 0;
        Rline(&fails, "sth_root_recompute", rrok, "log entries reproduce STH root");
        uint8_t (*inc)[32] = NULL;
        size_t ni = 0;
        bool inc_ok = false;
        if (i < s.tree_size && s.tree_size <= lg.n && pchie_anchor_inclusion_proof(lg.L, lg.n, i, (size_t)s.tree_size, &inc, &ni, &err))
            inc_ok = pchie_anchor_verify_inclusion(lg.L[i], i, s.tree_size, inc, ni, s.root);
        free(inc);
        snprintf(det, sizeof det, "anchor %zu in tree %llu", i, (unsigned long long)s.tree_size);
        Rline(&fails, "inclusion", inc_ok, det);
        {
            bool ok = true;
            for (size_t j = 0; j < lg.n; ++j) {
                pchie_anchor_record aj;
                if (!pchie_anchor_record_parse(lg.recs[j], &aj, &err)) { ok = false; pchie_anchor_record_free(&aj); break; }
                char expect[65];
                if (j == 0) memset(expect, '0', 64), expect[64] = 0;
                else {
                    uint8_t h[32];
                    pchie_sha256((const uint8_t *)lg.recs[j - 1], strlen(lg.recs[j - 1]), h);
                    pchie_hex(h, 32, expect);
                }
                if (!aj.prev_anchor_sha256 || strcmp(aj.prev_anchor_sha256, expect) != 0) ok = false;
                pchie_anchor_record_free(&aj);
            }
            snprintf(det, sizeof det, "prev_anchor_sha256 chain over %zu records", lg.n);
            Rline(&fails, "anchor_link", ok, det);
        }
        const char *wh = argk(argc, argv, "--witness-held", "");
        if (wh[0]) {
            char *hs = NULL;
            size_t hn = 0;
            if (!pchie_anchor_slurp(wh, &hs, &hn, &err)) { pchie_sth_free(&s); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
            char *ht = pchie_anchor_trim_dup(hs);
            free(hs);
            pchie_sth h;
            if (!pchie_sth_parse(ht, &h, &err)) { free(ht); pchie_sth_free(&s); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
            free(ht);
            uint8_t (*pr)[32] = NULL;
            size_t np = 0;
            bool ok = false;
            if (h.tree_size <= lg.n && s.tree_size <= lg.n) {
                if (h.tree_size <= s.tree_size)
                    (void)pchie_anchor_consistency_proof(lg.L, lg.n, (size_t)h.tree_size, (size_t)s.tree_size, &pr, &np, &err);
                ok = pchie_anchor_verify_consistency(h.tree_size, h.root, s.tree_size, s.root, pr, np);
            }
            free(pr);
            snprintf(det, sizeof det, "witness-held size=%llu -> log size=%llu", (unsigned long long)h.tree_size,
                     (unsigned long long)s.tree_size);
            Rline(&fails, "consistency_vs_witness", ok, det);
            pchie_sth_free(&h);
        }
        const char *wp = argk(argc, argv, "--witness-pub", "");
        const char *wid = argk(argc, argv, "--witness-id", "");
        if (wp[0] && !pchie_require_witness_id(wid, &err)) {
            pchie_sth_free(&s); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err);
        }
        if (wp[0]) {
            char *cpath;
            if (xasprintf(&cpath, "%s/cosigs/%llu_%s.txt", lg.dir, (unsigned long long)s.tree_size, wid) < 0) {
                pchie_sth_free(&s); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3("out of memory");
            }
            bool ok = false;
            if (exists(cpath)) {
                char *ls = NULL;
                size_t ln = 0;
                if (pchie_anchor_slurp(cpath, &ls, &ln, &err)) {
                    char *t = pchie_anchor_trim_dup(ls);
                    free(ls);
                    const char *found = NULL;
                    for (const char *q = t; (q = strstr(q, "|sig=")); ++q) found = q;
                    if (found) {
                        char *text = dupstr(t);
                        text[found - t] = 0;
                        pchie_buf want;
                        pchie_buf_init(&want);
                        (void)pchie_cosig_text(wid, &s, &want);
                        uint8_t pubb[64], sigb[PCHIE_HBS_SIG_LEN + 8];
                        size_t pn = 0, sln = 0;
                        if (!strcmp(pchie_buf_cstr(&want), text) && pchie_anchor_unhex(wp, pubb, sizeof pubb, &pn, &err) && pn == 48 &&
                            pchie_anchor_unhex(found + 5, sigb, sizeof sigb, &sln, &err))
                            ok = pchie_hbs_verify(pubb, (const uint8_t *)text, strlen(text), sigb, sln);
                        pchie_buf_free(&want);
                        free(text);
                    }
                    free(t);
                }
            }
            free(cpath);
            snprintf(det, sizeof det, "%s on tree_size=%llu", wid, (unsigned long long)s.tree_size);
            Rline(&fails, "witness_cosig", ok, det);
        }
        const char *pol = argk(argc, argv, "--policy", "");
        if (pol[0]) {
            policy P;
            if (!load_policy(pol, &P, &err)) { pchie_sth_free(&s); pchie_anchor_record_free(&a); pchie_anchor_log_free(&lg); return die3(err); }
            char pdet[4096];
            const bool pok = check_policy(&lg, &s, &P, pdet, sizeof pdet, &err);
            Rline(&fails, "witness_policy", pok, pdet);
            policy_free(&P);
        }
        const char *cf = argk(argc, argv, "--chain-file", "");
        char head[65];
        snprintf(head, sizeof head, "%s", a.chain_head_sha256 ? a.chain_head_sha256 : "");
        if (cf[0]) {
            const char *anchored_gen = (a.chain_generation && a.chain_generation[0]) ? a.chain_generation : PCHIE_VISNAV_GENERATION_ID;
            const char *rule_in = argk(argc, argv, "--rule", anchored_gen);
            char rule[80];
            snprintf(rule, sizeof rule, "%s", rule_in);
            if (!strcmp(rule, "v1")) snprintf(rule, sizeof rule, "%s", PCHIE_VISNAV_GENERATION_ID);
            else if (!strcmp(rule, "v2")) {
                if (pchie_is_ratchet_generation(anchored_gen)) snprintf(rule, sizeof rule, "%s", anchored_gen);
                else snprintf(rule, sizeof rule, "%s", PCHIE_RATCHET_GENERATION_ID);
            }
            char file_gen[80] = {0};
            if (!pchie_ratchet_file_generation_copy(cf, file_gen, sizeof file_gen) || !file_gen[0])
                snprintf(file_gen, sizeof file_gen, "%s", PCHIE_VISNAV_GENERATION_ID);
            snprintf(det, sizeof det, "anchor=%s file=%s rule=%s", anchored_gen, file_gen, rule);
            Rline(&fails, "chain_generation", !strcmp(rule, anchored_gen) && !strcmp(file_gen, anchored_gen), det);
            if (pchie_is_ratchet_generation(rule)) {
                uint8_t salt[64];
                size_t sl = 0;
                (void)read_salt(argk(argc, argv, "--genesis-salt-file", ""), salt, sizeof salt, &sl, &err);
                pchie_ratchet_file_result rr = pchie_rederive_ratchet_chain(cf, sl ? salt : NULL, sl);
                if (rr.ok) pchie_hex(rr.head, 32, head);
                else snprintf(head, sizeof head, "%s", "0000000000000000000000000000000000000000000000000000000000000000");
                if (rr.ok)
                    snprintf(det, sizeof det, "file head=%.16s len=%llu vs anchored head=%.16s len=%llu", head,
                             (unsigned long long)rr.length, a.chain_head_sha256, (unsigned long long)a.chain_length);
                else snprintf(det, sizeof det, "%s", rr.error);
                Rline(&fails, "chain_rederive", rr.ok && !strcmp(head, a.chain_head_sha256) && rr.length == a.chain_length, det);
                if (rr.ok) {
                    snprintf(det, sizeof det, "chain run=%s (genesis run=%s) weights=%.16s", rr.epoch_run_id, rr.genesis_run_id,
                             rr.weights_sha256);
                    Rline(&fails, "genesis_binding", !strcmp(rr.epoch_run_id, a.run_id) && !strcmp(rr.weights_sha256, a.weights_sha256),
                          det);
                    char fep[32], aep[32];
                    snprintf(fep, sizeof fep, "%.18s", rr.epoch_id);
                    snprintf(aep, sizeof aep, "%.18s", a.epoch_id && a.epoch_id[0] ? a.epoch_id : "(none)");
                    snprintf(det, sizeof det, "file epoch=%s anchored epoch=%s", fep, aep);
                    Rline(&fails, "epoch", !strcmp(rr.epoch_id, a.epoch_id ? a.epoch_id : ""), det);
                }
            } else if (!strcmp(rule, PCHIE_VISNAV_GENERATION_ID)) {
                uint8_t h[32];
                uint64_t nlen = 0;
                const bool rd = pchie_rederive_visnav_chain(cf, h, &nlen);
                pchie_hex(h, 32, head);
                snprintf(det, sizeof det, "file head=%.16s len=%llu vs anchored head=%.16s len=%llu", head, (unsigned long long)nlen,
                         a.chain_head_sha256, (unsigned long long)a.chain_length);
                Rline(&fails, "chain_rederive", rd && !strcmp(head, a.chain_head_sha256) && nlen == a.chain_length, det);
            } else {
                snprintf(det, sizeof det, "unknown rule %s", rule);
                Rline(&fails, "chain_rederive", false, det);
            }
        }
        const char *fpw = argk(argc, argv, "--fingerprint", "");
        if (fpw[0]) {
            char got[72];
            pchie_fingerprint_for(head, a.run_id, a.chain_generation ? a.chain_generation : "", PCHIE_FP_ITERS, got);
            snprintf(det, sizeof det, "presented-chain fp=%s%s", got,
                     (!a.chain_generation || !a.chain_generation[0]) ? " (v1 rule)" : " (v2 rule, covers chain_generation)");
            Rline(&fails, "fingerprint", !strcmp(got, fpw), det);
        }
        if (a.chain_generation && a.chain_generation[0])
            printf("%s run_id=%s label=%s generation=%s (anchoring never upgrades a label)\n",
                   fails ? "OVERALL FAIL" : "OVERALL PASS", a.run_id, a.label, a.chain_generation);
        else
            printf("%s run_id=%s label=%s (anchoring never upgrades a label)\n",
                   fails ? "OVERALL FAIL" : "OVERALL PASS", a.run_id, a.label);
        pchie_sth_free(&s);
        pchie_anchor_record_free(&a);
        pchie_anchor_log_free(&lg);
        return fails ? 1 : 0;
    }
    if (!strcmp(cmd, "recover")) {
        if ((nr = need(argc, cmd, 3, "<dir> [--force-unstamped]"))) return nr;
        pchie_anchor_recover_opts opts;
        opts.allow_unstamped = 0;
        for (int i = 3; i < argc; ++i)
            if (!strcmp(argv[i], "--force-unstamped")) opts.allow_unstamped = 1;
        pchie_anchor_report before;
        const char *err = NULL;
        (void)pchie_anchor_inspect(argv[2], &before, &err);
        printf("state before: %s (records=%zu covered=%zu conditions=0x%x)\n", pchie_anchor_state_name(before.state),
               before.records, before.covered, before.conditions);
        if (before.detail[0]) printf("detail: %s\n", before.detail);
        pchie_anchor_report after;
        if (!pchie_anchor_recover(argv[2], &opts, &after, &err)) {
            printf("state after: %s\n", pchie_anchor_state_name(after.state));
            if (after.detail[0]) printf("detail: %s\n", after.detail);
            return die3(err ? err : "recovery refused");
        }
        printf("state after: %s (records=%zu covered=%zu conditions=0x%x)\n", pchie_anchor_state_name(after.state),
               after.records, after.covered, after.conditions);
        if (after.detail[0]) printf("detail: %s\n", after.detail);
        return after.state == PCHIE_ANCHOR_STATE_COMPLETED ? 0 : 1;
    }
    { char m[160]; snprintf(m, sizeof m, "unknown command %s", cmd); return die3(m); }
}
