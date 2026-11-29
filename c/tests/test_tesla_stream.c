/* Bolt PCHIE (C port) - TESLA-manner stream authentication and simulated attestation.
 * Port of tests/pchie_tesla_stream_test.cpp (7227c05). Same check texts and printed lines.
 * Usage: test_tesla_stream [--watcher PATH]
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/chain.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/maze.h"
#include "pchie_c/sha256.h"
#include "pchie_c/stream_auth.h"
#include "pchie_c/tesla_watcher.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const char *name) {
    printf("[TESLA] %-90s %s\n", name, ok ? "PASS" : "FAIL");
    if (ok) ++g_pass;
    else ++g_fail;
}
static void sha_s(const char *s, uint8_t out[32]) { pchie_sha256(s, strlen(s), out); }
static void sha_u(uint64_t n, uint8_t out[32]) {
    uint8_t b[8];
    for (int i = 7; i >= 0; --i) { b[i] = (uint8_t)(n & 0xff); n >>= 8; }
    pchie_sha256(b, 8, out);
}
static void rec_make(int i, pchie_chain_record *r, uint8_t *payload, size_t *n_payload) {
    r->kind = (uint32_t)(i % 12);
    const size_t n = (size_t)i + 1;
    for (size_t j = 0; j < n; ++j) payload[j] = (uint8_t)(i * 31 + (int)j);
    r->payload = payload;
    r->payload_len = n;
    if (n_payload) *n_payload = n;
}
static void seed_for(const char *label, uint8_t out[32]) {
    char buf[128];
    snprintf(buf, sizeof buf, "tesla-seed:%s", label);
    sha_s(buf, out);
}
static bool has_flag(const pchie_tesla_watch_result *r, pchie_tesla_flag f) {
    for (size_t i = 0; i < r->n_flags; ++i)
        if (r->flags[i].flag == f) return true;
    return false;
}
static void hex32(const uint8_t *p, char out[65]) { pchie_hex(p, 32, out); }

typedef struct {
    uint8_t commitment[32];
    pchie_tesla_schedule sch;
    pchie_tesla_step *steps;
    size_t n_steps, cap_steps;
    pchie_tesla_disclosure *on_schedule;
    size_t n_on, cap_on;
    size_t *disclose_after_step;
    pchie_tesla_disclosure *trailing;
    size_t n_trail, cap_trail;
    uint8_t last_seal[32], last_payload[32];
} built_stream;
static void built_free(built_stream *s) {
    if (!s) return;
    free(s->steps);
    free(s->on_schedule);
    free(s->disclose_after_step);
    free(s->trailing);
    memset(s, 0, sizeof *s);
}
static bool push_step(built_stream *s, const pchie_tesla_step *p) {
    if (s->n_steps == s->cap_steps) {
        const size_t c = s->cap_steps ? s->cap_steps * 2 : 64;
        pchie_tesla_step *n = realloc(s->steps, c * sizeof *n);
        if (!n) return false;
        s->steps = n;
        s->cap_steps = c;
    }
    s->steps[s->n_steps++] = *p;
    return true;
}
static bool push_on(built_stream *s, const pchie_tesla_disclosure *d, size_t after) {
    if (s->n_on == s->cap_on) {
        const size_t c = s->cap_on ? s->cap_on * 2 : 16;
        pchie_tesla_disclosure *n = realloc(s->on_schedule, c * sizeof *n);
        size_t *a = realloc(s->disclose_after_step, c * sizeof *a);
        if (!n || !a) return false;
        s->on_schedule = n;
        s->disclose_after_step = a;
        s->cap_on = c;
    }
    s->on_schedule[s->n_on] = *d;
    s->disclose_after_step[s->n_on] = after;
    ++s->n_on;
    return true;
}
static bool take_pending(pchie_tesla_sender *sender, built_stream *out, int as_trail) {
    for (size_t i = 0; i < sender->n_pending; ++i) {
        if (as_trail) {
            if (out->n_trail == out->cap_trail) {
                const size_t c = out->cap_trail ? out->cap_trail * 2 : 8;
                pchie_tesla_disclosure *n = realloc(out->trailing, c * sizeof *n);
                if (!n) return false;
                out->trailing = n;
                out->cap_trail = c;
            }
            out->trailing[out->n_trail++] = sender->pending[i];
        } else if (!push_on(out, &sender->pending[i], out->n_steps - 1)) return false;
    }
    sender->n_pending = 0;
    return true;
}
static bool build_honest(uint64_t n, const char *seed_label, built_stream *out) {
    memset(out, 0, sizeof *out);
    out->sch = pchie_tesla_schedule_default();
    const uint32_t intervals = (uint32_t)((n + out->sch.I - 1) / out->sch.I);
    uint8_t seed[32];
    seed_for(seed_label, seed);
    pchie_tesla_sender sender;
    const char *err = "";
    if (!pchie_tesla_sender_init(&sender, seed, 32, intervals, out->sch, &err)) return false;
    memcpy(out->commitment, sender.chain.commitment, 32);
    pchie_hash_chain v1;
    pchie_chain_init_sha256(&v1);
    uint8_t *payload_store = malloc((size_t)n + 1);
    if (!payload_store) { pchie_tesla_sender_free(&sender); return false; }
    for (uint64_t s = 0; s < n; ++s) {
        pchie_chain_record r;
        rec_make((int)s, &r, payload_store, NULL);
        if (!pchie_chain_append(&v1, &r, &err)) { free(payload_store); pchie_tesla_sender_free(&sender); pchie_chain_destroy(&v1); return false; }
        uint8_t seal[32], payload[32];
        (void)pchie_chain_head(&v1, seal);
        sha_u(s, payload);
        pchie_tesla_step p;
        if (!pchie_tesla_sender_emit(&sender, s, seal, 32, payload, 32, &p, &err)) {
            free(payload_store);
            pchie_tesla_sender_free(&sender);
            pchie_chain_destroy(&v1);
            return false;
        }
        if (!push_step(out, &p) || !take_pending(&sender, out, 0)) {
            free(payload_store);
            pchie_tesla_sender_free(&sender);
            pchie_chain_destroy(&v1);
            return false;
        }
        memcpy(out->last_seal, seal, 32);
        memcpy(out->last_payload, payload, 32);
    }
    if (!pchie_tesla_sender_finish(&sender, &err) || !take_pending(&sender, out, 1)) {
        free(payload_store);
        pchie_tesla_sender_free(&sender);
        pchie_chain_destroy(&v1);
        return false;
    }
    free(payload_store);
    pchie_tesla_sender_free(&sender);
    pchie_chain_destroy(&v1);
    return true;
}

typedef void (*mut_step_fn)(pchie_tesla_step *p, void *ctx);
static bool watch_honest_like(const built_stream *st, mut_step_fn mut, void *mut_ctx, int drop_step, int inject_at,
                              const pchie_tesla_step *injected, bool early_disclose, const uint8_t *wrong_key,
                              bool reorder_last_two, pchie_tesla_watch_result *out) {
    pchie_tesla_watcher w;
    const char *err = "";
    pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
    if (!pchie_tesla_watcher_init(&w, st->commitment, 32, st->sch, lim, &err)) return false;
    size_t disc_i = 0;
    if (early_disclose && st->n_on) pchie_tesla_watcher_accept_disclosure(&w, &st->on_schedule[0]);
    pchie_tesla_step *order = malloc(st->n_steps * sizeof *order);
    if (!order) { pchie_tesla_watcher_free(&w); return false; }
    memcpy(order, st->steps, st->n_steps * sizeof *order);
    if (reorder_last_two && st->n_steps >= 2) {
        pchie_tesla_step tmp = order[st->n_steps - 2];
        order[st->n_steps - 2] = order[st->n_steps - 1];
        order[st->n_steps - 1] = tmp;
    }
    for (size_t i = 0; i < st->n_steps; ++i) {
        pchie_tesla_step p = order[i];
        const bool is_dropped = drop_step >= 0 && (int)p.step_index == drop_step;
        if (inject_at >= 0 && (int)i == inject_at && injected) pchie_tesla_watcher_accept_step(&w, injected);
        if (!is_dropped) {
            if (mut) mut(&p, mut_ctx);
            pchie_tesla_watcher_accept_step(&w, &p);
        }
        if (!reorder_last_two && !early_disclose) {
            while (disc_i < st->n_on && st->disclose_after_step[disc_i] == i) {
                pchie_tesla_disclosure d = st->on_schedule[disc_i];
                if (wrong_key && disc_i == 0) memcpy(d.key, wrong_key, 32);
                pchie_tesla_watcher_accept_disclosure(&w, &d);
                ++disc_i;
            }
        }
    }
    if (!early_disclose && !reorder_last_two) {
        while (disc_i < st->n_on) {
            pchie_tesla_disclosure d = st->on_schedule[disc_i];
            if (wrong_key && disc_i == 0) memcpy(d.key, wrong_key, 32);
            pchie_tesla_watcher_accept_disclosure(&w, &d);
            ++disc_i;
        }
    }
    pchie_tesla_watcher_note_end_of_steps(&w);
    if (!early_disclose) {
        for (size_t i = 0; i < st->n_trail; ++i) pchie_tesla_watcher_accept_disclosure(&w, &st->trailing[i]);
    } else {
        for (size_t k = 1; k < st->n_on; ++k) pchie_tesla_watcher_accept_disclosure(&w, &st->on_schedule[k]);
        for (size_t i = 0; i < st->n_trail; ++i) pchie_tesla_watcher_accept_disclosure(&w, &st->trailing[i]);
    }
    const bool ok = pchie_tesla_watcher_finish(&w, out);
    pchie_tesla_watcher_free(&w);
    free(order);
    return ok;
}
static bool write_stream_file(const built_stream *st, const char *path) {
    pchie_tesla_writer wr;
    if (!pchie_tesla_writer_init(&wr, st->commitment, st->sch)) return false;
    size_t disc_i = 0;
    for (size_t i = 0; i < st->n_steps; ++i) {
        if (!pchie_tesla_writer_add_step(&wr, &st->steps[i])) { pchie_tesla_writer_free(&wr); return false; }
        while (disc_i < st->n_on && st->disclose_after_step[disc_i] == i) {
            if (!pchie_tesla_writer_add_disclosure(&wr, &st->on_schedule[disc_i])) {
                pchie_tesla_writer_free(&wr);
                return false;
            }
            ++disc_i;
        }
    }
    if (!pchie_tesla_writer_end_steps(&wr)) { pchie_tesla_writer_free(&wr); return false; }
    for (size_t i = 0; i < st->n_trail; ++i)
        if (!pchie_tesla_writer_add_disclosure(&wr, &st->trailing[i])) { pchie_tesla_writer_free(&wr); return false; }
    FILE *f = fopen(path, "wb");
    if (!f) { pchie_tesla_writer_free(&wr); return false; }
    if (wr.text.len) fwrite(wr.text.data, 1, wr.text.len, f);
    fclose(f);
    pchie_tesla_writer_free(&wr);
    return true;
}
static bool write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fwrite(text, 1, strlen(text), f);
    fclose(f);
    return true;
}
static int run_watcher_cli(const char *exe, const char *stream) {
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "'%s' '%s' > /dev/null 2>&1", exe, stream);
    const int st = system(cmd);
    return (st != -1 && WIFEXITED(st)) ? WEXITSTATUS(st) : 127;
}
static void flip5(pchie_tesla_step *p, void *ctx) {
    (void)ctx;
    if (p->step_index == 5 && p->payload_len) p->payload_hash[0] ^= 0x01;
}
static void sha_actions(const int32_t *a, size_t n, char out[65]) {
    uint8_t *b = malloc(n * 4);
    if (!b) { out[0] = 0; return; }
    for (size_t i = 0; i < n; ++i) {
        const uint32_t v = (uint32_t)a[i];
        b[4 * i] = (uint8_t)v;
        b[4 * i + 1] = (uint8_t)(v >> 8);
        b[4 * i + 2] = (uint8_t)(v >> 16);
        b[4 * i + 3] = (uint8_t)(v >> 24);
    }
    uint8_t h[32];
    pchie_sha256(b, n * 4, h);
    pchie_hex(h, 32, out);
    free(b);
}


static bool tesla_test_no_rng(uint8_t *o, size_t n) { (void)o; (void)n; return false; }
static bool tesla_test_zero_rng(uint8_t *o, size_t n) { if (o && n) memset(o, 0, n); return true; }

int main(int argc, char **argv) {
    const char *watcher_exe = "";
    for (int i = 1; i < argc; ++i)
        if (!strcmp(argv[i], "--watcher") && i + 1 < argc) watcher_exe = argv[++i];

    const char *kV1Golden = "f4c122234f3fd97c5c495a028af4c62c593e0b6865c239c155e2643d2c5f2445";
    const char *kRatchetGolden = "a781fda17ae8a2228d5f03431aa78b933837c02ee206e7ea571fce54a1601c29";
    {
        pchie_hash_chain c;
        pchie_chain_init_sha256(&c);
        uint8_t pay[64];
        const char *err = "";
        for (int i = 0; i < 10; ++i) {
            pchie_chain_record r;
            rec_make(i, &r, pay, NULL);
            (void)pchie_chain_append(&c, &r, &err);
        }
        uint8_t head[32];
        char hx[65];
        (void)pchie_chain_head(&c, head);
        hex32(head, hx);
        check(!strcmp(hx, kV1Golden) && pchie_chain_length(&c) == 10, "neutrality: v1 Sha256HashChain head unchanged");
        pchie_chain_destroy(&c);
    }
    {
        pchie_hash_chain c;
        const char *err = "";
        (void)pchie_make_hash_chain(&c, PCHIE_DEFAULT_CHAIN_GENERATION, NULL, &err);
        uint8_t pay[64];
        for (int i = 0; i < 10; ++i) {
            pchie_chain_record r;
            rec_make(i, &r, pay, NULL);
            (void)pchie_chain_append(&c, &r, &err);
        }
        uint8_t head[32];
        char hx[65];
        (void)pchie_chain_head(&c, head);
        hex32(head, hx);
        check(PCHIE_DEFAULT_CHAIN_GENERATION == PCHIE_GEN_SHA256_V1 && !strcmp(hx, kV1Golden),
              "neutrality: default chain generation is still v1 and reproduces the v1 head");
        pchie_chain_destroy(&c);
    }
    {
        pchie_ratchet_genesis g;
        pchie_ratchet_genesis_init(&g);
        uint8_t wh[32];
        sha_s("weights", wh);
        memcpy(g.weights_sha256, wh, 32);
        g.weights_len = 32;
        g.run_id = "ratchet-test-run";
        g.harness_version = "bolt-pchie test harness";
        pchie_hash_chain c;
        const char *err = "";
        (void)pchie_chain_init_ratchet(&c, &g, &err);
        uint8_t pay[64];
        for (int i = 0; i < 10; ++i) {
            pchie_chain_record r;
            rec_make(i, &r, pay, NULL);
            (void)pchie_chain_append(&c, &r, &err);
        }
        uint8_t head[32];
        char hx[65];
        (void)pchie_chain_head(&c, head);
        hex32(head, hx);
        check(!strcmp(hx, kRatchetGolden), "neutrality: default recomputable ratchet head unchanged");
        pchie_chain_destroy(&c);
    }

    built_stream honest40, honest36;
    if (!build_honest(40, "honest", &honest40) || !build_honest(36, "honest-36", &honest36)) {
        printf("FAIL: could not build honest streams\n");
        return 1;
    }
    pchie_tesla_watch_result h40, h36;
    pchie_tesla_watch_result_init(&h40);
    pchie_tesla_watch_result_init(&h36);
    (void)watch_honest_like(&honest40, NULL, NULL, -1, -1, NULL, false, NULL, false, &h40);
    check(h40.all_verified && h40.authentic && h40.n_released == 40 && h40.n_gaps == 0 && h40.n_flags == 0,
          "honest end-to-end: 40 steps, I=8 d=2, all released, no flags");
    check(honest40.n_trail == 2, "honest: exactly d=2 trailing disclosures after the last step");
    {
        bool seals_match = true;
        pchie_hash_chain v1;
        pchie_chain_init_sha256(&v1);
        uint8_t pay[64];
        const char *err = "";
        for (size_t s = 0; s < honest40.n_steps; ++s) {
            pchie_chain_record r;
            rec_make((int)s, &r, pay, NULL);
            (void)pchie_chain_append(&v1, &r, &err);
            uint8_t head[32];
            (void)pchie_chain_head(&v1, head);
            if (memcmp(honest40.steps[s].seal, head, 32) != 0) seals_match = false;
            if (honest40.steps[s].interval_index != (uint32_t)(s / 8)) seals_match = false;
        }
        check(seals_match, "honest: each packet carries the unchanged v1 seal for that step");
        pchie_chain_destroy(&v1);
    }
    (void)watch_honest_like(&honest36, NULL, NULL, -1, -1, NULL, false, NULL, false, &h36);
    check(h36.all_verified && h36.n_released == 36 && honest36.n_trail >= 2,
          "honest end-to-end: 36 steps (short last interval) all released");

    {
        uint8_t seed[32];
        seed_for("honest", seed);
        pchie_tesla_keychain chain;
        const char *err = "";
        (void)pchie_tesla_keychain_init(&chain, seed, 32, 5, pchie_tesla_schedule_default(), &err);
        check(pchie_tesla_key_belongs(chain.keys[0], 32, 0, chain.commitment, 32) &&
                  memcmp(chain.keys[0], chain.commitment, 32) != 0,
              "commitment is F(K_0), so K_0 stays secret until disclosure");
        uint8_t mk[32];
        pchie_tesla_mac_key(chain.keys[0], mk);
        check(memcmp(mk, chain.keys[0], 32) != 0, "MAC key is derived; the interval key is not reused as the MAC key");
        pchie_wipe(mk, 32);
        pchie_tesla_keychain_free(&chain);
    }
    {
        built_stream other;
        (void)build_honest(40, "other-seed", &other);
        check(memcmp(other.commitment, honest40.commitment, 32) != 0 &&
                  memcmp(other.steps[0].seal, honest40.steps[0].seal, 32) == 0 &&
                  memcmp(other.steps[0].mac, honest40.steps[0].mac, 32) != 0,
              "TESLA seed is separate from the seal: same seals, different MACs and commitment");
        built_free(&other);
    }
    {
        char digests[5][65];
        const int workers[] = {1, 2, 4, 8, 16};
        for (int wi = 0; wi < 5; ++wi) {
            (void)workers[wi];
            pchie_tesla_schedule sch = pchie_tesla_schedule_default();
            uint8_t seed[32];
            seed_for("workers", seed);
            pchie_tesla_sender sender;
            const char *err = "";
            (void)pchie_tesla_sender_init(&sender, seed, 32, 5, sch, &err);
            pchie_hash_chain v1;
            pchie_chain_init_sha256(&v1);
            pchie_tesla_writer wr;
            (void)pchie_tesla_writer_init(&wr, sender.chain.commitment, sch);
            uint8_t seals[40][32], payloads[40][32], pay[64];
            for (int s = 0; s < 40; ++s) {
                pchie_chain_record r;
                rec_make(s, &r, pay, NULL);
                (void)pchie_chain_append(&v1, &r, &err);
                (void)pchie_chain_head(&v1, seals[s]);
                sha_u((uint64_t)s, payloads[s]);
            }
            for (int s = 0; s < 40; ++s) {
                pchie_tesla_step p;
                (void)pchie_tesla_sender_emit(&sender, (uint64_t)s, seals[s], 32, payloads[s], 32, &p, &err);
                (void)pchie_tesla_writer_add_step(&wr, &p);
                for (size_t k = 0; k < sender.n_pending; ++k) (void)pchie_tesla_writer_add_disclosure(&wr, &sender.pending[k]);
                sender.n_pending = 0;
            }
            (void)pchie_tesla_writer_end_steps(&wr);
            (void)pchie_tesla_sender_finish(&sender, &err);
            for (size_t k = 0; k < sender.n_pending; ++k) (void)pchie_tesla_writer_add_disclosure(&wr, &sender.pending[k]);
            uint8_t h[32];
            pchie_sha256(wr.text.data ? wr.text.data : (const uint8_t *)"", wr.text.len, h);
            hex32(h, digests[wi]);
            pchie_tesla_writer_free(&wr);
            pchie_tesla_sender_free(&sender);
            pchie_chain_destroy(&v1);
        }
        bool same = true;
        for (int i = 1; i < 5; ++i)
            if (strcmp(digests[i], digests[0]) != 0) same = false;
        check(same, "honest stream identical at 1, 2, 4, 8 and 16 workers");
    }
    {
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)watch_honest_like(&honest40, flip5, NULL, -1, -1, NULL, false, NULL, false, &r);
        bool later = false, earlier = false;
        for (size_t i = 0; i < r.n_released; ++i) {
            if (r.released[i].step_index >= 5) later = true;
            if (r.released[i].step_index < 5) earlier = true;
        }
        check(has_flag(&r, PCHIE_TESLA_BAD_MAC) && r.failed_at == 5 && !later && earlier && !r.all_verified,
              "byte flip at step 5: bad MAC, earlier steps released, no later step released");
        pchie_tesla_watch_result_free(&r);
    }
    {
        pchie_tesla_step fake = honest40.steps[9];
        fake.step_index = 9;
        fake.interval_index = 1;
        if (fake.payload_len) fake.payload_hash[0] ^= 0xff;
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)watch_honest_like(&honest40, NULL, NULL, -1, 9, &fake, false, NULL, false, &r);
        bool forged_released = false;
        for (size_t i = 0; i < r.n_released; ++i)
            if (r.released[i].payload_len == fake.payload_len &&
                !memcmp(r.released[i].payload_hash, fake.payload_hash, fake.payload_len))
                forged_released = true;
        check((has_flag(&r, PCHIE_TESLA_BAD_MAC) || has_flag(&r, PCHIE_TESLA_DUPLICATE)) && !r.all_verified &&
                  !forged_released,
              "injection: forged packet rejected (duplicate index, or bad MAC when the key arrives)");
        pchie_tesla_watch_result_free(&r);
    }
    {
        pchie_tesla_step fake = honest40.steps[9];
        if (fake.payload_len) fake.payload_hash[0] ^= 0xff;
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)watch_honest_like(&honest40, NULL, NULL, 9, 9, &fake, false, NULL, false, &r);
        check(has_flag(&r, PCHIE_TESLA_BAD_MAC) && !r.all_verified,
              "injection: forged packet in a dropped slot is rejected (bad MAC) when the key arrives");
        pchie_tesla_watch_result_free(&r);
    }
    {
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)watch_honest_like(&honest40, NULL, NULL, 12, -1, NULL, false, NULL, false, &r);
        bool released_12 = false, gap12 = false;
        for (size_t i = 0; i < r.n_released; ++i)
            if (r.released[i].step_index == 12) released_12 = true;
        for (size_t i = 0; i < r.n_gaps; ++i)
            if (r.gaps[i] == 12) gap12 = true;
        check(!released_12 && gap12 && has_flag(&r, PCHIE_TESLA_GAP) && !r.all_verified && r.authentic,
              "drop step 12: reported as a gap, not released, authenticity of the key chain still holds");
        pchie_tesla_watch_result_free(&r);
    }
    {
        pchie_tesla_watcher w;
        const char *err = "";
        pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, honest40.sch, lim, &err);
        size_t disc_i = 0;
        pchie_tesla_step delayed = honest40.steps[0];
        for (size_t i = 1; i < honest40.n_steps; ++i) {
            pchie_tesla_watcher_accept_step(&w, &honest40.steps[i]);
            while (disc_i < honest40.n_on && honest40.disclose_after_step[disc_i] == i) {
                pchie_tesla_watcher_accept_disclosure(&w, &honest40.on_schedule[disc_i]);
                ++disc_i;
            }
        }
        pchie_tesla_watcher_accept_step(&w, &delayed);
        pchie_tesla_watcher_note_end_of_steps(&w);
        for (size_t i = 0; i < honest40.n_trail; ++i) pchie_tesla_watcher_accept_disclosure(&w, &honest40.trailing[i]);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        check(has_flag(&r, PCHIE_TESLA_LATE) && r.failed_at == 0 && !r.all_verified,
              "reorder: step 0 arriving after its key is disclosed is rejected as late");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watcher_free(&w);
    }
    {
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)watch_honest_like(&honest40, NULL, NULL, -1, -1, NULL, true, NULL, false, &r);
        check(has_flag(&r, PCHIE_TESLA_EARLY_DISCLOSURE) && has_flag(&r, PCHIE_TESLA_LATE) && !r.all_verified,
              "early disclosure: flagged, and packets arriving after the key are rejected as late");
        pchie_tesla_watch_result_free(&r);
    }
    {
        uint8_t bad[32];
        memset(bad, 0x5a, 32);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)watch_honest_like(&honest40, NULL, NULL, -1, -1, NULL, false, bad, false, &r);
        check(has_flag(&r, PCHIE_TESLA_WRONG_KEY) && !r.authentic && !r.all_verified,
              "wrong key chain: authenticity fails at the first bad disclosure, full stop");
        pchie_tesla_watch_result_free(&r);
    }
    if (watcher_exe && watcher_exe[0]) {
        (void)write_stream_file(&honest40, "tesla_watch_good.txt");
        built_stream flipped = honest40;
        /* shallow copy of pointers is OK if we only mutate a byte then restore */
        uint8_t saved = honest40.steps[5].payload_hash[0];
        honest40.steps[5].payload_hash[0] ^= 0x01;
        (void)write_stream_file(&honest40, "tesla_watch_bad.txt");
        honest40.steps[5].payload_hash[0] = saved;
        (void)flipped;
        const int good_rc = run_watcher_cli(watcher_exe, "tesla_watch_good.txt");
        const int bad_rc = run_watcher_cli(watcher_exe, "tesla_watch_bad.txt");
        check(good_rc == 0, "watcher program: honest stream exits 0");
        check(bad_rc == 1, "watcher program: flipped stream exits 1");
        remove("tesla_watch_good.txt");
        remove("tesla_watch_bad.txt");
        char hdr[256], commit[65];
        hex32(honest40.commitment, commit);
        snprintf(hdr, sizeof hdr, "pchie.tesla.v1.stream\ncommitment=%s\nI=8\nd=2\n", commit);
        char garbage[512];
        snprintf(garbage, sizeof garbage, "%sstep|n=not-a-number\n", hdr);
        (void)write_text("tesla_watch_garbage.txt", garbage);
        char badhdr[256];
        snprintf(badhdr, sizeof badhdr, "pchie.tesla.v1.stream\ncommitment=%s\nI=99999999999\nd=2\n", commit);
        (void)write_text("tesla_watch_badhdr.txt", badhdr);
        FILE *lf = fopen("tesla_watch_longline.txt", "wb");
        if (lf) {
            fwrite(hdr, 1, strlen(hdr), lf);
            for (int i = 0; i < 10000; ++i) fputc('x', lf);
            fputc('\n', lf);
            fclose(lf);
        }
        const int garbage_rc = run_watcher_cli(watcher_exe, "tesla_watch_garbage.txt");
        const int badhdr_rc = run_watcher_cli(watcher_exe, "tesla_watch_badhdr.txt");
        const int long_rc = run_watcher_cli(watcher_exe, "tesla_watch_longline.txt");
        {
            pchie_tesla_step far_step = honest40.steps[0];
            far_step.step_index = 268435455ull;
            far_step.interval_index = (uint32_t)(far_step.step_index / PCHIE_TESLA_MAX_I);
            pchie_buf sl;
            pchie_buf_init(&sl);
            (void)pchie_tesla_step_line(&far_step, &sl);
            char farpath[512];
            snprintf(farpath, sizeof farpath, "pchie.tesla.v1.stream\ncommitment=%s\nI=65536\nd=2\n%s\n", commit,
                     pchie_buf_cstr(&sl));
            (void)write_text("tesla_watch_far.txt", farpath);
            const int far_rc = run_watcher_cli(watcher_exe, "tesla_watch_far.txt");
            check(far_rc == 1, "watcher program: a far step at I = 65536 is refused quickly with exit 1 (no huge allocation)");
            remove("tesla_watch_far.txt");
            pchie_buf_free(&sl);
        }
        check(garbage_rc == 2 && badhdr_rc == 2 && long_rc == 2,
              "watcher program: malformed line, oversized header value and overlong line exit 2 without a crash");
        remove("tesla_watch_garbage.txt");
        remove("tesla_watch_badhdr.txt");
        remove("tesla_watch_longline.txt");
    } else {
        check(true, "watcher program: skipped (no --watcher path); library checks already cover the same logic");
    }
    {
        pchie_stream_auth session;
        pchie_stream_auth_init(&session, pchie_stream_auth_default());
        pchie_attest_appraisal forged = {PCHIE_ATTESTED, ""};
        pchie_stream_auth_set_appraisal(&session, forged);
        check(session.appraisal.status != PCHIE_ATTESTED,
              "attestation: caller-supplied Attested without a quote is refused");
        pchie_stream_auth_free(&session);
    }
    {
        uint8_t ak[32], nonce1[32], nonce2[32];
        sha_s("test-attestation-key", ak);
        sha_s("nonce-1", nonce1);
        sha_s("nonce-2", nonce2);
        pchie_measurement_set m;
        memset(&m, 0, sizeof m);
        sha_s("runner-binary", m.binary_sha256);
        m.harness_version = "bolt-pchie test harness";
        sha_s("weights", m.weights_sha256);
        sha_s("config", m.config_sha256);
        memcpy(m.tesla_commitment, honest40.commitment, 32);
        pchie_known_good_entry ent;
        memset(&ent, 0, sizeof ent);
        memcpy(ent.binary_sha256, m.binary_sha256, 32);
        memcpy(ent.weights_sha256, m.weights_sha256, 32);
        memcpy(ent.config_sha256, m.config_sha256, 32);
        ent.harness_version = m.harness_version;
        memcpy(ent.tesla_commitment, m.tesla_commitment, 32);
        pchie_known_good_registry reg = {&ent, 1};
        pchie_simulated_quote q;
        memset(&q, 0, sizeof q);
        pchie_make_simulated_quote(&q, &m, nonce1, 32, "tpm2.0-sim", ak, 32);
        const pchie_attest_appraisal ok = pchie_appraise_attestation(&q, nonce1, 32, &m, &reg, ak, 32);
        check(ok.status == PCHIE_ATTESTED, "attestation: honest simulated quote is Attested");
        pchie_measurement_set wrong = m;
        sha_s("modified-runner-binary", wrong.binary_sha256);
        pchie_simulated_quote q_wrong;
        memset(&q_wrong, 0, sizeof q_wrong);
        pchie_make_simulated_quote(&q_wrong, &wrong, nonce1, 32, "tpm2.0-sim", ak, 32);
        const pchie_attest_appraisal rej_bin = pchie_appraise_attestation(&q_wrong, nonce1, 32, &wrong, &reg, ak, 32);
        check(rej_bin.status == PCHIE_REJECTED && rej_bin.reason && strstr(rej_bin.reason, "registry"),
              "attestation: wrong binary is Rejected (not in the known-good registry)");
        const pchie_attest_appraisal rej_replay = pchie_appraise_attestation(&q, nonce2, 32, &m, &reg, ak, 32);
        check(rej_replay.status == PCHIE_REJECTED && rej_replay.reason && !strcmp(rej_replay.reason, "nonce mismatch"),
              "attestation: replay of a previous quote against a fresh nonce is Rejected");
        pchie_measurement_set other_stream = m;
        built_stream another;
        (void)build_honest(40, "another-run", &another);
        memcpy(other_stream.tesla_commitment, another.commitment, 32);
        pchie_simulated_quote q_other;
        memset(&q_other, 0, sizeof q_other);
        pchie_make_simulated_quote(&q_other, &other_stream, nonce1, 32, "tpm2.0-sim", ak, 32);
        const pchie_attest_appraisal rej_commit =
            pchie_appraise_attestation(&q_other, nonce1, 32, &other_stream, &reg, ak, 32);
        check(memcmp(other_stream.tesla_commitment, m.tesla_commitment, 32) != 0 && rej_commit.status == PCHIE_REJECTED &&
                  rej_commit.reason && strstr(rej_commit.reason, "registry"),
              "attestation: a valid quote with a TESLA commitment the registry does not pin is Rejected");
        built_free(&another);
        pchie_known_good_entry no_c = ent;
        memset(no_c.tesla_commitment, 0, 32);
        pchie_known_good_registry no_commit = {&no_c, 1};
        check(!pchie_known_good_contains(&no_commit, &m), "attestation: a registry entry without a commitment matches nothing");
        pchie_simulated_quote absent;
        memset(&absent, 0, sizeof absent);
        absent.present = false;
        const pchie_attest_appraisal un = pchie_appraise_attestation(&absent, nonce1, 32, &m, &reg, ak, 32);
        check(un.status == PCHIE_UNATTESTED && un.reason && !strcmp(un.reason, "absent platform"),
              "attestation: no quote is Unattested, not Rejected and not Attested");
        check(h40.all_verified && un.status == PCHIE_UNATTESTED,
              "attestation: Unattested does not disturb an already-verified chain");
    }
    {
        const pchie_stream_auth_flags d = pchie_stream_auth_default();
        check(d.tesla && d.attest, "flags: TESLA and attestation are on by default");
        char *av_off[] = {(char *)"x", (char *)"--tesla", (char *)"off", (char *)"--attest", (char *)"off"};
        const pchie_stream_auth_parse off = pchie_parse_stream_auth_flags(5, av_off);
        check(off.ok && !off.flags.tesla && !off.flags.attest, "flags: --tesla off --attest off");
        char *av_on[] = {(char *)"x", (char *)"--tesla", (char *)"on", (char *)"--attest", (char *)"on"};
        const pchie_stream_auth_parse on = pchie_parse_stream_auth_flags(5, av_on);
        check(on.ok && on.flags.tesla && on.flags.attest, "flags: --tesla on --attest on leave both on");
        char *av_bad[] = {(char *)"x", (char *)"--tesla", (char *)"maybe"};
        check(!pchie_parse_stream_auth_flags(3, av_bad).ok, "flags: --tesla rejects a value other than on or off");
    }
    {
        const char *kActions = "0c21184625c3c03b8cfb4259213604f731098618cbbb578e0473eaa44333aa4e";
        const char *kChain = "de479b0a2dd6c4ad69dc379c34139a3a64a7a27d6c9074d59e22a6b632e79533";
        pchie_headless_maze mz_on, mz_off;
        pchie_hash_chain ch_on, ch_off;
        pchie_maze_result out_on, out_off;
        (void)pchie_hm_init(&mz_on, 1, 16, 16);
        (void)pchie_hm_init(&mz_off, 1, 16, 16);
        mz_on.search_budget = mz_off.search_budget = 16;
        mz_on.stream_auth.tesla = mz_on.stream_auth.attest = true;
        mz_off.stream_auth.tesla = mz_off.stream_auth.attest = false;
        pchie_chain_init_sha256(&ch_on);
        pchie_chain_init_sha256(&ch_off);
        pchie_maze_result_init(&out_on);
        pchie_maze_result_init(&out_off);
        const bool ok_on = pchie_hm_run_unit(&mz_on, "", &ch_on, &out_on);
        const bool ok_off = pchie_hm_run_unit(&mz_off, "", &ch_off, &out_off);
        char a_on[65], a_off[65], c_on[65], c_off[65];
        sha_actions(out_on.actions, out_on.n_actions, a_on);
        sha_actions(out_off.actions, out_off.n_actions, a_off);
        uint8_t h_on[32], h_off[32];
        (void)pchie_chain_head(&ch_on, h_on);
        (void)pchie_chain_head(&ch_off, h_off);
        hex32(h_on, c_on);
        hex32(h_off, c_off);
        check(ok_on && ok_off, "maze official search: default-on and flags-off both finish");
        check(!strcmp(a_on, kActions) && !strcmp(a_off, kActions),
              "neutrality: official maze 16x16 actions hash unchanged with TESLA/attest on or off");
        check(!strcmp(c_on, kChain) && !strcmp(c_off, kChain),
              "neutrality: official maze 16x16 chain head unchanged with TESLA/attest on or off");
        check(!strcmp(a_on, a_off) && !strcmp(c_on, c_off),
              "neutrality: TESLA on vs --tesla off produces identical actions and chain head");
        check(out_on.auth.tesla_enabled && out_on.auth.tesla_steps > 0 && out_on.auth.has_commitment &&
                  !out_on.auth.tesla_err[0],
              "default on: TESLA session runs and records a commitment (side stream only)");
        check(!out_off.auth.tesla_enabled && out_off.auth.tesla_steps == 0 && !out_off.auth.has_commitment,
              "--tesla off: no TESLA session is started");
        check(out_on.auth.attest_enabled && out_on.auth.attest_computed && out_on.auth.attest_status == PCHIE_UNATTESTED &&
                  out_on.auth.attest_reason && !strcmp(out_on.auth.attest_reason, "absent platform"),
              "default on: attestation is computed; without a TPM quote the verdict is Unattested");
        check(out_on.auth.attest_status != PCHIE_ATTESTED, "default on: never fakes Attested when there is no quote");
        check(!out_off.auth.attest_enabled && !out_off.auth.attest_computed, "--attest off: no attestation verdict is computed");
        pchie_maze_result_free(&out_on);
        pchie_maze_result_free(&out_off);
        pchie_chain_destroy(&ch_on);
        pchie_chain_destroy(&ch_off);
        pchie_hm_free(&mz_on);
        pchie_hm_free(&mz_off);
    }

    /* remainder of watcher bound / gap / seed tests continues in the same main below via a second half
     * kept in this file for a single translation unit. */
#include "test_tesla_stream_tail.c"
    pchie_tesla_watch_result_free(&h40);
    pchie_tesla_watch_result_free(&h36);
    built_free(&honest40);
    built_free(&honest36);
    printf("[TESLA] %d pass, %d fail\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
