/* Bolt PCHIE (C port) - TESLA key chain, packets, sender, simulated attestation and the StreamAuth session. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "pchie_c/stream_auth.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/random.h>
#endif
#endif

bool pchie_os_random_bytes(uint8_t *out, size_t n) {
    if (n == 0) return true;
    if (!out) return false;
#if defined(_WIN32)
    while (n > 0) {
        const ULONG chunk = n > 0x10000000u ? 0x10000000u : (ULONG)n;
        if (BCryptGenRandom(NULL, out, chunk, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return false;
        out += chunk;
        n -= chunk;
    }
    return true;
#else
    size_t got = 0;
#if defined(__linux__)
    while (got < n) {
        const ssize_t r = getrandom(out + got, n - got, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        got += (size_t)r;
    }
    if (got == n) return true;
#endif
    const int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    while (got < n) {
        const ssize_t r = read(fd, out + got, n - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    return got == n;
#endif
}

/* ---- key chain ---- */
bool pchie_tesla_schedule_check(pchie_tesla_schedule s, const char **err) {
    if (s.I == 0) { *err = "TESLA schedule: I must be at least 1"; return false; }
    if (s.d < 2) { *err = "TESLA schedule: d must be at least 2"; return false; }
    if (s.I > PCHIE_TESLA_MAX_I) { *err = "TESLA schedule: I is too large"; return false; }
    if (s.d > PCHIE_TESLA_MAX_D) { *err = "TESLA schedule: d is too large"; return false; }
    return true;
}
void pchie_tesla_chain_step(const uint8_t key[32], uint8_t out[32]) {
    uint8_t b[52];
    memcpy(b, "pchie.tesla.v1.chain", 20);
    memcpy(b + 20, key, 32);
    pchie_sha256(b, sizeof b, out);
    pchie_wipe(b, sizeof b);
}
void pchie_tesla_mac_key(const uint8_t interval_key[32], uint8_t out[32]) {
    pchie_hmac_sha256(interval_key, 32, (const uint8_t *)"pchie.tesla.v1.mac", 18, out);
}
void pchie_tesla_commitment_id(const uint8_t commitment[32], uint8_t out[32]) {
    uint8_t b[60];
    memcpy(b, "pchie.tesla.v1.commitment-id", 28);
    memcpy(b + 28, commitment, 32);
    pchie_sha256(b, sizeof b, out);
}
bool pchie_tesla_keychain_init(pchie_tesla_keychain *c, const uint8_t *seed, size_t seed_len, uint32_t n,
                               pchie_tesla_schedule sch, const char **err) {
    memset(c, 0, sizeof *c);
    if (!pchie_tesla_schedule_check(sch, err)) return false;
    if (seed_len < 32) { *err = "TESLA key chain: seed must be at least 32 bytes"; return false; }
    if (n == 0) { *err = "TESLA key chain: need at least one interval"; return false; }
    c->keys = malloc((size_t)n * 32);
    if (!c->keys) { *err = "TESLA key chain: out of memory"; return false; }
    c->sch = sch;
    c->n = n;
    memcpy(c->keys[n - 1], seed, 32);
    for (uint32_t i = n - 1; i > 0; --i) pchie_tesla_chain_step(c->keys[i], c->keys[i - 1]);
    pchie_tesla_chain_step(c->keys[0], c->commitment);
    return true;
}
void pchie_tesla_keychain_free(pchie_tesla_keychain *c) {
    if (c->keys) pchie_wipe(c->keys, (size_t)c->n * 32);
    free(c->keys);
    memset(c, 0, sizeof *c);
}
bool pchie_tesla_key_belongs(const uint8_t *disclosed, size_t dlen, uint32_t i, const uint8_t *commitment, size_t clen) {
    if (dlen != 32 || clen != 32) return false;
    uint8_t x[32], y[32];
    memcpy(x, disclosed, 32);
    const uint64_t steps = (uint64_t)i + 1;
    for (uint64_t k = 0; k < steps; ++k) { pchie_tesla_chain_step(x, y); memcpy(x, y, 32); }
    const bool ok = memcmp(x, commitment, 32) == 0;
    pchie_wipe(x, 32);
    pchie_wipe(y, 32);
    return ok;
}
bool pchie_tesla_derive_earlier(const uint8_t later[32], uint32_t later_i, uint32_t earlier_i, uint8_t out[32]) {
    if (earlier_i > later_i) return false;
    uint8_t x[32], y[32];
    memcpy(x, later, 32);
    for (uint32_t k = 0; k < later_i - earlier_i; ++k) { pchie_tesla_chain_step(x, y); memcpy(x, y, 32); }
    memcpy(out, x, 32);
    pchie_wipe(x, 32);
    pchie_wipe(y, 32);
    return true;
}

/* ---- packets ---- */
void pchie_tesla_put_u32(pchie_bytebuf *b, uint32_t v) {
    for (int i = 3; i >= 0; --i) pchie_bytes_put_u8(b, (uint8_t)(v >> (8 * i)));
}
void pchie_tesla_put_u64(pchie_bytebuf *b, uint64_t v) {
    for (int i = 7; i >= 0; --i) pchie_bytes_put_u8(b, (uint8_t)(v >> (8 * i)));
}
void pchie_tesla_step_mac(const uint8_t mac_key[32], const pchie_tesla_step *p, uint8_t out[32]) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_str(&b, "pchie.tesla.v1.step");
    pchie_tesla_put_u64(&b, p->step_index);
    pchie_tesla_put_u32(&b, p->interval_index);
    pchie_tesla_put_u32(&b, (uint32_t)p->seal_len);
    pchie_bytes_put(&b, p->seal, p->seal_len);
    pchie_tesla_put_u32(&b, (uint32_t)p->payload_len);
    pchie_bytes_put(&b, p->payload_hash, p->payload_len);
    pchie_hmac_sha256(mac_key, 32, b.p, b.n, out);
    pchie_bytes_free(&b);
}
static bool put_hex(pchie_buf *o, const uint8_t *p, size_t n) {
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        const char t[2] = {d[p[i] >> 4], d[p[i] & 15]};
        if (!pchie_buf_append(o, t, 2)) return false;
    }
    return true;
}
bool pchie_tesla_step_line(const pchie_tesla_step *p, pchie_buf *o) {
    return pchie_buf_printf(o, "step|n=%llu|i=%u|seal=", (unsigned long long)p->step_index, p->interval_index) &&
           put_hex(o, p->seal, p->seal_len) && pchie_buf_append_str(o, "|payload=") &&
           put_hex(o, p->payload_hash, p->payload_len) && pchie_buf_append_str(o, "|mac=") && put_hex(o, p->mac, p->mac_len);
}
bool pchie_tesla_disclose_line(const pchie_tesla_disclosure *d, pchie_buf *o) {
    return pchie_buf_printf(o, "disclose|i=%u|key=", d->interval_index) && put_hex(o, d->key, 32);
}
bool pchie_tesla_stream_header(const uint8_t commitment[32], pchie_tesla_schedule sch, pchie_buf *o) {
    const char *err;
    if (!pchie_tesla_schedule_check(sch, &err)) return false;
    return pchie_buf_append_str(o, "pchie.tesla.v1.stream\ncommitment=") && put_hex(o, commitment, 32) &&
           pchie_buf_printf(o, "\nI=%u\nd=%u\n", sch.I, sch.d);
}

/* ---- sender ---- */
bool pchie_tesla_sender_init(pchie_tesla_sender *s, const uint8_t *seed, size_t seed_len, uint32_t max_intervals,
                             pchie_tesla_schedule sch, const char **err) {
    memset(s, 0, sizeof *s);
    if (!pchie_tesla_keychain_init(&s->chain, seed, seed_len, max_intervals, sch, err)) return false;
    s->sch = sch;
    s->closed_through = ~0u;
    return true;
}
void pchie_tesla_sender_free(pchie_tesla_sender *s) {
    pchie_tesla_keychain_free(&s->chain);
    if (s->pending) pchie_wipe(s->pending, s->cap_pending * sizeof *s->pending);
    free(s->pending);
    free(s->disclosed);
    memset(s, 0, sizeof *s);
}
static bool queue_disclosure(pchie_tesla_sender *s, uint32_t j, const char **err) {
    if (j >= s->chain.n) { *err = "TESLA sender: disclosure index out of range"; return false; }
    if (s->n_disclosed <= j) {
        uint8_t *p = realloc(s->disclosed, (size_t)j + 1);
        if (!p) { *err = "out of memory"; return false; }
        memset(p + s->n_disclosed, 0, (size_t)j + 1 - s->n_disclosed);
        s->disclosed = p;
        s->n_disclosed = (size_t)j + 1;
    }
    if (s->disclosed[j]) return true;
    if (s->n_pending == s->cap_pending) {
        const size_t c = s->cap_pending ? s->cap_pending * 2 : 8;
        pchie_tesla_disclosure *p = realloc(s->pending, c * sizeof *p);
        if (!p) { *err = "out of memory"; return false; }
        s->pending = p;
        s->cap_pending = c;
    }
    s->pending[s->n_pending].interval_index = j;
    memcpy(s->pending[s->n_pending].key, s->chain.keys[j], 32);
    ++s->n_pending;
    s->disclosed[j] = 1;
    return true;
}
static bool queue_on_schedule(pchie_tesla_sender *s, uint32_t closed, const char **err) {
    s->closed_through = closed;
    if (closed >= s->sch.d) return queue_disclosure(s, closed - s->sch.d, err);
    return true;
}
bool pchie_tesla_sender_emit(pchie_tesla_sender *s, uint64_t step_index, const uint8_t *seal, size_t seal_len,
                             const uint8_t *payload, size_t payload_len, pchie_tesla_step *p, const char **err) {
    if (s->finished) { *err = "TESLA sender: stream already finished"; return false; }
    if (step_index != s->next_step) { *err = "TESLA sender: steps must be emitted in canonical order"; return false; }
    const uint64_t iw = step_index / s->sch.I;
    if (iw >= s->chain.n) { *err = "TESLA sender: step needs more intervals than the chain was built with"; return false; }
    const uint32_t i = (uint32_t)iw;
    memset(p, 0, sizeof *p);
    p->step_index = step_index;
    p->interval_index = i;
    p->seal_len = seal_len > 32 ? 32 : seal_len;
    memcpy(p->seal, seal, p->seal_len);
    p->payload_len = payload_len > 32 ? 32 : payload_len;
    memcpy(p->payload_hash, payload, p->payload_len);
    uint8_t mk[32];
    pchie_tesla_mac_key(s->chain.keys[i], mk);
    pchie_tesla_step_mac(mk, p, p->mac);
    p->mac_len = 32;
    pchie_wipe(mk, 32);
    s->last_interval = i;
    ++s->next_step;
    if ((step_index % s->sch.I) == (s->sch.I - 1)) return queue_on_schedule(s, i, err);
    return true;
}
bool pchie_tesla_sender_finish(pchie_tesla_sender *s, const char **err) {
    if (s->finished) { *err = "TESLA sender: finish already called"; return false; }
    if (s->next_step == 0) { *err = "TESLA sender: no steps to finish"; return false; }
    s->finished = true;
    const uint32_t L = s->last_interval;
    if (s->closed_through != L && !queue_on_schedule(s, L, err)) return false;
    const uint32_t first_trail = (L + 1 >= s->sch.d) ? (L + 1 - s->sch.d) : 0;
    for (uint32_t j = first_trail; j <= L; ++j)
        if (!queue_disclosure(s, j, err)) return false;
    return true;
}

/* ---- attestation ---- */
const char *pchie_attest_status_name(pchie_attest_status s) {
    switch (s) {
        case PCHIE_ATTESTED: return "Attested";
        case PCHIE_UNATTESTED: return "Unattested";
        case PCHIE_REJECTED: return "Rejected";
    }
    return "Unknown";
}
void pchie_measurement_set_hash(const pchie_measurement_set *m, uint8_t out[32]) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    const char *hv = m->harness_version ? m->harness_version : "";
    pchie_bytes_put_str(&b, "pchie.attest.sim.v1.measurements");
    pchie_bytes_put(&b, m->binary_sha256, 32);
    pchie_tesla_put_u32(&b, (uint32_t)strlen(hv));
    pchie_bytes_put_str(&b, hv);
    pchie_bytes_put(&b, m->weights_sha256, 32);
    pchie_bytes_put(&b, m->config_sha256, 32);
    pchie_bytes_put(&b, m->tesla_commitment, 32);
    pchie_sha256(b.p, b.n, out);
    pchie_bytes_free(&b);
}
bool pchie_known_good_contains(const pchie_known_good_registry *r, const pchie_measurement_set *m) {
    for (size_t i = 0; i < r->n; ++i) {
        const pchie_known_good_entry *e = &r->entries[i];
        if (memcmp(e->binary_sha256, m->binary_sha256, 32) == 0 && memcmp(e->weights_sha256, m->weights_sha256, 32) == 0 &&
            memcmp(e->config_sha256, m->config_sha256, 32) == 0 &&
            strcmp(e->harness_version ? e->harness_version : "", m->harness_version ? m->harness_version : "") == 0 &&
            memcmp(e->tesla_commitment, m->tesla_commitment, 32) == 0)
            return true;
    }
    return false;
}
static void quote_tbs(const pchie_simulated_quote *q, pchie_bytebuf *b) {
    const char *pid = q->platform_id ? q->platform_id : "";
    pchie_bytes_put_str(b, "pchie.attest.sim.v1.quote");
    pchie_tesla_put_u32(b, (uint32_t)strlen(pid));
    pchie_bytes_put_str(b, pid);
    pchie_tesla_put_u32(b, (uint32_t)q->nonce_len);
    pchie_bytes_put(b, q->nonce, q->nonce_len);
    pchie_tesla_put_u32(b, (uint32_t)q->msh_len);
    pchie_bytes_put(b, q->measurement_set_hash, q->msh_len);
}
void pchie_simulated_quote_sign(pchie_simulated_quote *q, const uint8_t *ak, size_t ak_len) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    quote_tbs(q, &b);
    pchie_hmac_sha256(ak, ak_len, b.p, b.n, q->signature);
    q->sig_len = 32;
    pchie_bytes_free(&b);
}
void pchie_make_simulated_quote(pchie_simulated_quote *q, const pchie_measurement_set *m, const uint8_t *nonce,
                                size_t nonce_len, const char *platform_id, const uint8_t *ak, size_t ak_len) {
    memset(q, 0, sizeof *q);
    q->present = true;
    q->platform_id = platform_id;
    q->nonce = nonce;
    q->nonce_len = nonce_len;
    pchie_measurement_set_hash(m, q->measurement_set_hash);
    q->msh_len = 32;
    pchie_simulated_quote_sign(q, ak, ak_len);
}
void pchie_simulated_quote_hash(const pchie_simulated_quote *q, uint8_t out[32]) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    quote_tbs(q, &b);
    pchie_bytes_put(&b, q->signature, q->sig_len);
    pchie_sha256(b.p, b.n, out);
    pchie_bytes_free(&b);
}
pchie_attest_appraisal pchie_appraise_attestation(const pchie_simulated_quote *q, const uint8_t *expected_nonce,
                                                  size_t nonce_len, const pchie_measurement_set *m,
                                                  const pchie_known_good_registry *reg, const uint8_t *ak, size_t ak_len) {
    pchie_attest_appraisal a = {PCHIE_UNATTESTED, ""};
    if (!q->present) { a.reason = "absent platform"; return a; }
    if (q->nonce_len != nonce_len || (nonce_len && memcmp(q->nonce, expected_nonce, nonce_len) != 0)) {
        a.status = PCHIE_REJECTED; a.reason = "nonce mismatch"; return a;
    }
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    quote_tbs(q, &b);
    uint8_t want[32];
    pchie_hmac_sha256(ak, ak_len, b.p, b.n, want);
    pchie_bytes_free(&b);
    if (!pchie_ct_equal(want, 32, q->signature, q->sig_len)) { a.status = PCHIE_REJECTED; a.reason = "bad signature"; return a; }
    uint8_t msh[32];
    pchie_measurement_set_hash(m, msh);
    if (q->msh_len != 32 || memcmp(msh, q->measurement_set_hash, 32) != 0) {
        a.status = PCHIE_REJECTED; a.reason = "measurement set does not match the quote"; return a;
    }
    if (!pchie_known_good_contains(reg, m)) {
        a.status = PCHIE_REJECTED; a.reason = "measurement not in the known-good registry"; return a;
    }
    a.status = PCHIE_ATTESTED;
    a.reason = "quote valid, fresh, and every measurement matches the registry";
    return a;
}

/* ---- flags / session ---- */
pchie_stream_auth_flags pchie_stream_auth_default(void) { pchie_stream_auth_flags f = {true, true, false}; return f; }
pchie_stream_auth_flags pchie_stream_auth_dev_insecure(void) { pchie_stream_auth_flags f = {true, true, true}; return f; }
pchie_stream_auth_flags pchie_stream_auth_off(void) { pchie_stream_auth_flags f = {false, false, false}; return f; }
pchie_stream_auth_parse pchie_parse_stream_auth_flags(int argc, char **argv) {
    pchie_stream_auth_parse p;
    memset(&p, 0, sizeof p);
    p.flags = pchie_stream_auth_default();
    p.ok = true;
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        if (strcmp(argv[i], "--tesla-seed") == 0) {
            const char *v = i + 1 < argc ? argv[i + 1] : NULL;
            if (!v || (strcmp(v, "os") != 0 && strcmp(v, "dev-insecure") != 0)) {
                p.ok = false;
                snprintf(p.err, sizeof p.err, "--tesla-seed takes os or dev-insecure");
                return p;
            }
            p.flags.tesla_dev_insecure_seed = strcmp(v, "dev-insecure") == 0;
            ++i;
            continue;
        }
        const bool is_tesla = strcmp(argv[i], "--tesla") == 0, is_attest = strcmp(argv[i], "--attest") == 0;
        if (!is_tesla && !is_attest) continue;
        const char *msg = is_tesla ? "--tesla takes on or off" : "--attest takes on or off";
        if (i + 1 >= argc) { p.ok = false; snprintf(p.err, sizeof p.err, "%s", msg); return p; }
        const char *v = argv[++i];
        const bool on = strcmp(v, "on") == 0, off = strcmp(v, "off") == 0;
        if (!on && !off) { p.ok = false; snprintf(p.err, sizeof p.err, "%s", msg); return p; }
        if (is_tesla) p.flags.tesla = on; else p.flags.attest = on;
    }
    return p;
}
void pchie_tesla_derived_seed(uint64_t maze_seed, uint8_t out[32]) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_str(&b, "pchie.tesla.v1.derived-seed");
    pchie_tesla_put_u64(&b, maze_seed);
    pchie_sha256(b.p, b.n, out);
    pchie_bytes_free(&b);
}
const char *pchie_seed_kind_name(pchie_seed_kind k) {
    switch (k) {
        case PCHIE_SEED_NONE: return "none";
        case PCHIE_SEED_OS_RANDOM: return "os-random";
        case PCHIE_SEED_INSTALLED: return "installed-secret";
        case PCHIE_SEED_DEV_INSECURE: return "dev-insecure";
    }
    return "unknown";
}
bool pchie_tesla_seed_acceptable(const uint8_t *seed, size_t n, uint64_t maze_seed, const char **why) {
    if (n != 32) { if (why) *why = "secret seed must be 32 bytes"; return false; }
    bool all_same = true;
    for (size_t i = 0; i < n; ++i) all_same = all_same && seed[i] == seed[0];
    if (all_same) { if (why) *why = "secret seed is one repeated byte"; return false; }
    uint8_t d[32];
    pchie_tesla_derived_seed(maze_seed, d);
    const bool predictable = memcmp(d, seed, 32) == 0;
    pchie_wipe(d, 32);
    if (predictable) { if (why) *why = "secret seed equals the public maze-seed derivation"; return false; }
    return true;
}
void pchie_stream_auth_init(pchie_stream_auth *s, pchie_stream_auth_flags f) {
    memset(s, 0, sizeof *s);
    s->flags = f;
    pchie_buf_init(&s->packets);
    s->appraisal.status = PCHIE_UNATTESTED;
    s->appraisal.reason = "";
}
static void wipe_secret(pchie_stream_auth *s) {
    if (s->secret_seed) pchie_wipe(s->secret_seed, s->secret_len);
    free(s->secret_seed);
    s->secret_seed = NULL;
    s->secret_len = 0;
}
void pchie_stream_auth_free(pchie_stream_auth *s) {
    wipe_secret(s);
    if (s->sender) { pchie_tesla_sender_free(s->sender); free(s->sender); }
    pchie_buf_free(&s->packets);
    memset(s, 0, sizeof *s);
}
bool pchie_stream_auth_set_secret_seed(pchie_stream_auth *s, const uint8_t *seed, size_t n) {
    wipe_secret(s);
    s->secret_seed = malloc(n ? n : 1);
    if (!s->secret_seed) return false;
    if (n) memcpy(s->secret_seed, seed, n);
    s->secret_len = n;
    s->seed_installed = true;
    return true;
}
void pchie_stream_auth_start_tesla(pchie_stream_auth *s, uint64_t maze_seed, uint32_t max_intervals) {
    if (!s->flags.tesla) return;
    s->tesla_ok = false;
    s->seed_kind = PCHIE_SEED_NONE;
    uint8_t seed[32];
    if (s->flags.tesla_dev_insecure_seed) {
        pchie_tesla_derived_seed(maze_seed, seed);
        s->seed_kind = PCHIE_SEED_DEV_INSECURE;
    } else if (s->seed_installed) {
        const char *why = "";
        if (!pchie_tesla_seed_acceptable(s->secret_seed, s->secret_len, maze_seed, &why)) {
            wipe_secret(s);
            snprintf(s->tesla_err, sizeof s->tesla_err, "TESLA refused to start: %s (no stream emitted)", why);
            return;
        }
        memcpy(seed, s->secret_seed, 32);
        s->seed_kind = PCHIE_SEED_INSTALLED;
    } else {
        memset(seed, 0, 32);
        const bool got = s->random_source ? s->random_source(seed, 32) : pchie_os_random_bytes(seed, 32);
        const char *why = "";
        if (!got || !pchie_tesla_seed_acceptable(seed, 32, maze_seed, &why)) {
            pchie_wipe(seed, 32);
            snprintf(s->tesla_err, sizeof s->tesla_err, "TESLA refused to start: %s (no stream emitted)",
                     got ? why : "no secret seed from the OS random generator");
            return;
        }
        s->seed_kind = PCHIE_SEED_OS_RANDOM;
    }
    wipe_secret(s);
    if (s->sender) { pchie_tesla_sender_free(s->sender); free(s->sender); s->sender = NULL; }
    s->sender = malloc(sizeof *s->sender);
    const char *err = "";
    if (s->sender && pchie_tesla_sender_init(s->sender, seed, 32, max_intervals, pchie_tesla_schedule_default(), &err)) {
        s->tesla_ok = true;
    } else {
        free(s->sender);
        s->sender = NULL;
        s->tesla_ok = false;
        s->seed_kind = PCHIE_SEED_NONE;
        snprintf(s->tesla_err, sizeof s->tesla_err, "TESLA sender failed to start");
    }
    pchie_wipe(seed, 32);
}
static bool flush_disclosures(pchie_stream_auth *s) {
    bool ok = true;
    for (size_t i = 0; i < s->sender->n_pending; ++i)
        ok = ok && pchie_tesla_disclose_line(&s->sender->pending[i], &s->packets) && pchie_buf_append(&s->packets, "\n", 1);
    s->sender->n_pending = 0;
    return ok;
}
void pchie_stream_auth_on_append(pchie_stream_auth *s, const uint8_t *seal, size_t seal_len, const pchie_chain_record *r) {
    if (!s->flags.tesla || !s->tesla_ok || !s->sender || s->tesla_stopped) return;
    uint8_t hdr[8], payload[32];
    pchie_record_header(r, hdr);
    pchie_sha256_ctx c;
    pchie_sha256_init(&c);
    pchie_sha256_update(&c, hdr, 8);
    pchie_sha256_update(&c, r->payload, r->payload_len);
    pchie_sha256_final(&c, payload);
    pchie_tesla_step p;
    const char *err = "";
    const bool ok = pchie_tesla_sender_emit(s->sender, s->sender->next_step, seal, seal_len, payload, 32, &p, &err) &&
                    pchie_tesla_step_line(&p, &s->packets) && pchie_buf_append(&s->packets, "\n", 1) && flush_disclosures(s);
    if (!ok) {
        s->tesla_stopped = true;
        snprintf(s->tesla_err, sizeof s->tesla_err, "TESLA emit stopped (does not affect the official chain)");
    }
}
void pchie_stream_auth_on_action_seals(pchie_stream_auth *s, const int32_t *actions, size_t n) {
    if (!s->flags.tesla || !s->tesla_ok || !s->sender || s->tesla_stopped) return;
    pchie_hash_chain side;
    pchie_chain_init_sha256(&side);
    for (size_t i = 0; i < n && !s->tesla_stopped; ++i) {
        const uint32_t a = (uint32_t)actions[i];
        const uint8_t payload[4] = {(uint8_t)a, (uint8_t)(a >> 8), (uint8_t)(a >> 16), (uint8_t)(a >> 24)};
        const pchie_chain_record r = {PCHIE_REC_CUSTOM, payload, 4};
        pchie_chain_append(&side, &r, NULL);
        uint8_t h[32];
        const size_t hl = pchie_chain_head(&side, h);
        pchie_stream_auth_on_append(s, h, hl, &r);
    }
}
void pchie_stream_auth_on_restore(pchie_stream_auth *s) {
    s->tesla_stopped = true;
    if (!s->tesla_err[0]) snprintf(s->tesla_err, sizeof s->tesla_err, "TESLA stopped after a chain restore");
}
void pchie_stream_auth_finish_tesla(pchie_stream_auth *s) {
    if (!s->flags.tesla || !s->tesla_ok || !s->sender || s->tesla_finished) return;
    s->tesla_finished = true;
    if (s->sender->next_step == 0) return;
    const char *err = "";
    if (!(pchie_buf_append_str(&s->packets, "end-steps\n") && pchie_tesla_sender_finish(s->sender, &err) &&
          flush_disclosures(s)))
        snprintf(s->tesla_err, sizeof s->tesla_err, "TESLA finish failed (does not affect the official chain)");
}
void pchie_stream_auth_record_unattested_absent(pchie_stream_auth *s) {
    if (!s->flags.attest) return;
    s->attest_computed = true;
    pchie_simulated_quote q;
    memset(&q, 0, sizeof q);
    q.present = false;
    pchie_measurement_set m;
    memset(&m, 0, sizeof m);
    m.harness_version = "";
    if (s->sender) memcpy(m.tesla_commitment, s->sender->chain.commitment, 32);
    const pchie_known_good_registry empty = {NULL, 0};
    const uint8_t ak[32] = {0}, nonce[32] = {0};
    s->appraisal = pchie_appraise_attestation(&q, nonce, 32, &m, &empty, ak, 32);
}
void pchie_stream_auth_set_appraisal(pchie_stream_auth *s, pchie_attest_appraisal a) {
    if (!s->flags.attest) return;
    s->attest_computed = true;
    if (a.status == PCHIE_ATTESTED) {
        a.status = PCHIE_REJECTED;
        a.reason = "caller-supplied Attested verdict has no verified quote";
    }
    s->appraisal = a;
}
bool pchie_stream_auth_commitment(const pchie_stream_auth *s, uint8_t out[32]) {
    if (!s->sender) return false;
    memcpy(out, s->sender->chain.commitment, 32);
    return true;
}
uint64_t pchie_stream_auth_steps(const pchie_stream_auth *s) { return s->sender ? s->sender->next_step : 0; }
void pchie_stream_auth_result_init(pchie_stream_auth_result *r) {
    memset(r, 0, sizeof *r);
    r->tesla_enabled = r->attest_enabled = true;
    r->attest_status = PCHIE_UNATTESTED;
    r->attest_reason = "";
}
void pchie_stream_auth_publish(pchie_stream_auth *s, pchie_stream_auth_result *out) {
    pchie_stream_auth_finish_tesla(s);
    if (s->flags.attest && !s->attest_computed) pchie_stream_auth_record_unattested_absent(s);
    out->tesla_enabled = s->flags.tesla;
    out->attest_enabled = s->flags.attest;
    out->has_commitment = pchie_stream_auth_commitment(s, out->tesla_commitment);
    if (out->has_commitment) pchie_tesla_commitment_id(out->tesla_commitment, out->tesla_commitment_id);
    out->tesla_steps = pchie_stream_auth_steps(s);
    snprintf(out->tesla_err, sizeof out->tesla_err, "%s", s->tesla_err);
    out->tesla_seed_kind = s->seed_kind;
    out->attest_computed = s->attest_computed;
    if (s->attest_computed) {
        out->attest_status = s->appraisal.status;
        out->attest_reason = s->appraisal.reason;
    }
}

/* ---- TeslaWrappingChain ---- */
static void wrap_observer(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    pchie_tesla_wrap *w = ctx;
    if (w->prev_observer) w->prev_observer(w->prev_ctx, c, r);
    if (!w->session) return;
    if (!r) {
        pchie_stream_auth_on_restore(w->session);
        return;
    }
    uint8_t h[32];
    const size_t hl = pchie_chain_head(c, h);
    pchie_stream_auth_on_append(w->session, h, hl, r);
}
void pchie_tesla_wrap_bind(pchie_tesla_wrap *w, pchie_hash_chain *inner, pchie_stream_auth *session) {
    memset(w, 0, sizeof *w);
    w->inner = inner;
    w->session = session;
    if (!inner) return;
    w->prev_observer = inner->observer;
    w->prev_ctx = inner->observer_ctx;
    inner->observer = wrap_observer;
    inner->observer_ctx = w;
}
void pchie_tesla_wrap_unbind(pchie_tesla_wrap *w) {
    if (w->inner && w->inner->observer == wrap_observer && w->inner->observer_ctx == w) {
        w->inner->observer = w->prev_observer;
        w->inner->observer_ctx = w->prev_ctx;
    }
    memset(w, 0, sizeof *w);
}

/* ---- hex / parse / writer ---- */
bool pchie_tesla_unhex(const char *s, uint8_t *out, size_t cap, size_t *n, const char **err) {
    if (!s) { if (err) *err = "TESLA hex: odd length"; if (n) *n = 0; return false; }
    const size_t len = strlen(s);
    if (len % 2) { if (err) *err = "TESLA hex: odd length"; if (n) *n = 0; return false; }
    const size_t need = len / 2;
    if (need > cap) { if (err) *err = "TESLA hex: too long"; if (n) *n = 0; return false; }
    for (size_t i = 0; i < need; ++i) {
        int hi, lo;
        const char a = s[2 * i], b = s[2 * i + 1];
        if (a >= '0' && a <= '9') hi = a - '0';
        else if (a >= 'a' && a <= 'f') hi = a - 'a' + 10;
        else if (a >= 'A' && a <= 'F') hi = a - 'A' + 10;
        else { if (err) *err = "TESLA hex: bad digit"; if (n) *n = 0; return false; }
        if (b >= '0' && b <= '9') lo = b - '0';
        else if (b >= 'a' && b <= 'f') lo = b - 'a' + 10;
        else if (b >= 'A' && b <= 'F') lo = b - 'A' + 10;
        else { if (err) *err = "TESLA hex: bad digit"; if (n) *n = 0; return false; }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    if (n) *n = need;
    if (err) *err = "";
    return true;
}
static bool parse_u64_field(const char *v, uint64_t *out) {
    if (!v || !*v) return false;
    char *end = NULL;
    const unsigned long long x = strtoull(v, &end, 10);
    if (!end || *end) return false;
    *out = (uint64_t)x;
    return true;
}
static bool parse_u32_field(const char *v, uint32_t *out) {
    uint64_t x;
    if (!parse_u64_field(v, &x) || x > 0xFFFFFFFFull) return false;
    *out = (uint32_t)x;
    return true;
}
bool pchie_tesla_parse_step_line(const char *line, pchie_tesla_step *out, const char **err) {
    if (!line || strncmp(line, "step|", 5) != 0) { if (err) *err = "not a TESLA step line"; return false; }
    memset(out, 0, sizeof *out);
    const char *p = line + 5;
    while (*p) {
        const char *bar = strchr(p, '|');
        const size_t fl = bar ? (size_t)(bar - p) : strlen(p);
        const char *eq = memchr(p, '=', fl);
        if (!eq) { if (err) *err = "bad TESLA step field"; return false; }
        const size_t kl = (size_t)(eq - p);
        char key[16], val[4096];
        if (kl >= sizeof key || fl - kl - 1 >= sizeof val) { if (err) *err = "bad TESLA step field"; return false; }
        memcpy(key, p, kl); key[kl] = 0;
        memcpy(val, eq + 1, fl - kl - 1); val[fl - kl - 1] = 0;
        if (!strcmp(key, "n")) {
            if (!parse_u64_field(val, &out->step_index)) { if (err) *err = "bad TESLA step field"; return false; }
        } else if (!strcmp(key, "i")) {
            if (!parse_u32_field(val, &out->interval_index)) { if (err) *err = "bad TESLA step field"; return false; }
        } else if (!strcmp(key, "seal")) {
            if (!pchie_tesla_unhex(val, out->seal, 32, &out->seal_len, err)) return false;
        } else if (!strcmp(key, "payload")) {
            if (!pchie_tesla_unhex(val, out->payload_hash, 32, &out->payload_len, err)) return false;
        } else if (!strcmp(key, "mac")) {
            if (!pchie_tesla_unhex(val, out->mac, 32, &out->mac_len, err)) return false;
        } else {
            if (err) *err = "unknown TESLA step field";
            return false;
        }
        p = bar ? bar + 1 : p + fl;
        if (!bar) break;
    }
    pchie_buf can;
    pchie_buf_init(&can);
    const bool ok = pchie_tesla_step_line(out, &can) && can.len == strlen(line) && can.data && !memcmp(can.data, line, can.len);
    pchie_buf_free(&can);
    if (!ok) { if (err) *err = "non-canonical TESLA step line"; return false; }
    if (err) *err = "";
    return true;
}
bool pchie_tesla_parse_disclose_line(const char *line, pchie_tesla_disclosure *out, const char **err) {
    if (!line || strncmp(line, "disclose|", 9) != 0) { if (err) *err = "not a TESLA disclose line"; return false; }
    memset(out, 0, sizeof *out);
    const char *p = line + 9;
    while (*p) {
        const char *bar = strchr(p, '|');
        const size_t fl = bar ? (size_t)(bar - p) : strlen(p);
        const char *eq = memchr(p, '=', fl);
        if (!eq) { if (err) *err = "bad TESLA disclose field"; return false; }
        const size_t kl = (size_t)(eq - p);
        char key[16], val[4096];
        if (kl >= sizeof key || fl - kl - 1 >= sizeof val) { if (err) *err = "bad TESLA disclose field"; return false; }
        memcpy(key, p, kl); key[kl] = 0;
        memcpy(val, eq + 1, fl - kl - 1); val[fl - kl - 1] = 0;
        if (!strcmp(key, "i")) {
            if (!parse_u32_field(val, &out->interval_index)) { if (err) *err = "bad TESLA disclose field"; return false; }
        } else if (!strcmp(key, "key")) {
            size_t n = 0;
            if (!pchie_tesla_unhex(val, out->key, 32, &n, err) || n != 32) {
                if (err && (!*err || !(*err)[0])) *err = "TESLA disclose: key must be 32 bytes";
                return false;
            }
        } else {
            if (err) *err = "unknown TESLA disclose field";
            return false;
        }
        p = bar ? bar + 1 : p + fl;
        if (!bar) break;
    }
    pchie_buf can;
    pchie_buf_init(&can);
    const bool ok = pchie_tesla_disclose_line(out, &can) && can.len == strlen(line) && can.data && !memcmp(can.data, line, can.len);
    pchie_buf_free(&can);
    if (!ok) { if (err) *err = "non-canonical TESLA disclose line"; return false; }
    if (err) *err = "";
    return true;
}
bool pchie_tesla_writer_init(pchie_tesla_writer *w, const uint8_t commitment[32], pchie_tesla_schedule sch) {
    memset(w, 0, sizeof *w);
    pchie_buf_init(&w->text);
    return pchie_tesla_stream_header(commitment, sch, &w->text);
}
void pchie_tesla_writer_free(pchie_tesla_writer *w) {
    if (!w) return;
    pchie_buf_free(&w->text);
    memset(w, 0, sizeof *w);
}
bool pchie_tesla_writer_add_step(pchie_tesla_writer *w, const pchie_tesla_step *p) {
    return pchie_tesla_step_line(p, &w->text) && pchie_buf_append(&w->text, "\n", 1);
}
bool pchie_tesla_writer_add_disclosure(pchie_tesla_writer *w, const pchie_tesla_disclosure *d) {
    return pchie_tesla_disclose_line(d, &w->text) && pchie_buf_append(&w->text, "\n", 1);
}
bool pchie_tesla_writer_end_steps(pchie_tesla_writer *w) { return pchie_buf_append_str(&w->text, "end-steps\n"); }
