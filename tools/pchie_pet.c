/* pchie_pet - one honest exchange with a Tensor Pet seated on real weights.
 *
 * Seats a NanoTensor pack in the LEFT hemisphere of the metacognate harness, drives it
 * through NTSE's Glimmer engine (pchie_c/glimmer_process.h), and lets the pet answer one
 * line. Everything goes through the harness's own seams and is sealed in its journal:
 *   1. load_hemisphere_pack   -> event 11 (pack identity: generation, bytes, tensors, bits)
 *   2. feed_tensor            -> event 3  (the pack FILE's SHA-256, computed here, in the source)
 *   3. switch_hemisphere_pack -> event 12 (the direction), then the adapter binds the pack
 *   4. attach_pillars; persona and mood are PROPOSED (0x70); the persona is then ACCEPTED (0x71)
 *   5. remember("user: ...")  -> 0x72 into MEMORY
 *   6. sample_pillar(LEFT, MEMORY) -> event 5 (swap) and event 9 (sample + reading digests);
 *      the reading is the engine's reply, off the weights
 *   7. remember("pet: ...")   -> 0x72, the reply itself sealed as text
 *   8. save the pillars       -> 0x75 per pillar
 * The RIGHT hemisphere and the metacognate's compose are labelled stubs: no weights sit
 * there yet, and nothing here pretends otherwise.
 *
 * Every journal record is captured through the chain's observer and written out, and
 * the head is recomputed from those records alone as a check.
 *
 * usage: pchie_pet --engine EXE --ckpt DIR --pack FILE.nq2 --say "text"
 *                  [--threads N] [--gen N] [--self DIR] [--snapshot FILE.json] [--journal FILE.jsonl]
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _FILE_OFFSET_BITS 64
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include "pchie_c/glimmer_process.h"
#include "pchie_c/metacognate.h"
#include "pchie_c/pillars.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#endif

static const char PERSONA[] =
    "You are a small, friendly Tensor Pet. Reply in one short sentence.";

/* ---- captured journal ---- */
typedef struct {
    uint32_t kind;
    uint8_t *payload;
    size_t len;
    uint8_t head[32];
} rec_copy;
typedef struct {
    rec_copy *v;
    size_t n, cap;
} rec_log;

static void observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    rec_log *log = ctx;
    if (!r) return;
    if (log->n == log->cap) {
        const size_t nc = log->cap ? log->cap * 2 : 64;
        rec_copy *p = realloc(log->v, nc * sizeof *p);
        if (!p) return;
        log->v = p;
        log->cap = nc;
    }
    rec_copy *e = &log->v[log->n++];
    e->kind = r->kind;
    e->len = r->payload_len;
    e->payload = malloc(r->payload_len ? r->payload_len : 1);
    if (e->payload && r->payload_len) memcpy(e->payload, r->payload, r->payload_len);
    pchie_chain_head(c, e->head);
}

static const char *event_name(const rec_copy *e) {
    if (!e->len) return "empty";
    switch (e->payload[0]) {
    case 1: return "QUERY";
    case 2: return "FEED_VISION";
    case 3: return "FEED_TENSOR";
    case 4: return "CONSULT";
    case 5: return "SWAP";
    case 6: return "READING";
    case 7: return "ANSWER";
    case 8: return "FEED_TEXT";
    case 9: return "PILLAR_SAMPLE";
    case 10: return "BIRTHMARK";
    case 11: return "FEED_HEMI";
    case 12: return "LOAD_PACK";
    case 13: return "REPLACE";
    case 14: return "STATE_TABLE";
    case 15: return "STATE_TRANSITION";
    case 16: return "EMOTION_CONTRIB";
    case 17: return "INTERVENTION";
    case 0x70: return "PILLAR_PROPOSE";
    case 0x71: return "PILLAR_ACCEPT";
    case 0x72: return "PILLAR_AMEND";
    case 0x73: return "PILLAR_READ";
    case 0x74: return "PILLAR_LOAD";
    case 0x75: return "PILLAR_SAVE";
    default: return "other";
    }
}

static void hex(const uint8_t *b, size_t n, char *out) {
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        out[2 * i] = d[b[i] >> 4];
        out[2 * i + 1] = d[b[i] & 15];
    }
    out[2 * n] = '\0';
}

/* A short human line for each record: the readable parts of its payload. */
static void describe(const rec_copy *e, char *out, size_t cap) {
    const uint8_t *p = e->payload;
    const size_t n = e->len;
    out[0] = '\0';
    if (n < 1) return;
    const uint8_t tag = p[0];
    size_t i = 1;
    char h[65];
    if (tag == 11 && n >= 2) {
        const int side = p[i++];
        uint32_t l = 0;
        for (int k = 0; k < 4 && i < n; ++k) l = l << 8 | p[i++];
        const char *src = (const char *)p + i;
        i += l;
        if (i + 32 + 8 + 8 + 4 + 4 > n) return;
        hex(p + i, 32, h);
        i += 32;
        uint64_t gen = 0, bytes = 0;
        uint32_t tensors = 0, bits = 0;
        for (int k = 0; k < 8; ++k) gen = gen << 8 | p[i++];
        for (int k = 0; k < 8; ++k) bytes = bytes << 8 | p[i++];
        for (int k = 0; k < 4; ++k) tensors = tensors << 8 | p[i++];
        for (int k = 0; k < 4; ++k) bits = bits << 8 | p[i++];
        snprintf(out, cap, "side=%s source=%.*s identity=%s generation=%016llx bytes=%llu tensors=%u bits=%u",
                 side ? "right" : "left", (int)l, src, h, (unsigned long long)gen, (unsigned long long)bytes, tensors,
                 bits);
    } else if (tag == 3) {
        uint32_t l = 0;
        for (int k = 0; k < 4 && i < n; ++k) l = l << 8 | p[i++];
        const char *src = (const char *)p + i;
        i += l;
        if (i + 32 + 8 > n) return;
        hex(p + i, 32, h);
        i += 32;
        uint64_t cnt = 0;
        for (int k = 0; k < 8; ++k) cnt = cnt << 8 | p[i++];
        snprintf(out, cap, "source=%.*s data_digest=%s count=%llu", (int)l, src, h, (unsigned long long)cnt);
    } else if (tag == 12 && n >= 6) {
        const int side = p[i++];
        uint32_t l = 0;
        for (int k = 0; k < 4; ++k) l = l << 8 | p[i++];
        snprintf(out, cap, "side=%s pack=%.*s", side ? "right" : "left", (int)l, (const char *)p + i);
    } else if (tag == 5 && n >= 2) {
        snprintf(out, cap, "side=%s", p[1] ? "right" : "left");
    } else if (tag == 9 && n >= 1 + 1 + 1 + 8 + 32 + 32) {
        const int side = p[1], kind = p[2];
        uint64_t swaps = 0;
        for (int k = 0; k < 8; ++k) swaps = swaps << 8 | p[3 + k];
        char h2[65];
        hex(p + 11, 32, h);
        hex(p + 43, 32, h2);
        snprintf(out, cap, "side=%s pillar=%d swaps=%llu sample_digest=%s reading_digest=%s", side ? "right" : "left",
                 kind, (unsigned long long)swaps, h, h2);
    } else if (tag >= 0x70 && tag <= 0x73 && n >= 6) {
        const int kind = p[1];
        i = 2;
        uint32_t kl = 0;
        for (int k = 0; k < 4; ++k) kl = kl << 8 | p[i++];
        if (i + kl > n) return;
        const char *key = (const char *)p + i;
        i += kl;
        if ((tag == 0x70 || tag == 0x72) && i + 4 <= n) {
            uint32_t vl = 0;
            for (int k = 0; k < 4; ++k) vl = vl << 8 | p[i++];
            if (i + vl > n) vl = (uint32_t)(n - i);
            snprintf(out, cap, "pillar=%d key=%.*s value=%.*s", kind, (int)kl, key, (int)vl, (const char *)p + i);
        } else {
            snprintf(out, cap, "pillar=%d key=%.*s", kind, (int)kl, key);
        }
    } else if ((tag == 0x74 || tag == 0x75) && n >= 10) {
        uint64_t cnt = 0;
        for (int k = 0; k < 8; ++k) cnt = cnt << 8 | p[2 + k];
        snprintf(out, cap, "pillar=%d entries=%llu", p[1], (unsigned long long)cnt);
    }
}

static void json_str(FILE *f, const char *s, size_t n) {
    fputc('"', f);
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\r') fputs("\\r", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

/* ---- the stubs, labelled as such ---- */
static bool stub_swap(void *self, pchie_err *err) {
    (void)self;
    (void)err;
    return true;
}
static bool stub_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    (void)self;
    (void)feed;
    (void)out;
    if (err) pchie_err_set(err, "right hemisphere: empty seat, no weights loaded");
    return false;
}
static const char *stub_right_name(const void *self) {
    (void)self;
    return "right-empty-seat (stub, no weights)";
}
static const pchie_rec_interp_ops right_ops = {stub_swap, stub_interpret, NULL, stub_right_name, NULL, NULL};

static bool meta_compose(void *self, const char *query, const pchie_rec_reading *l, const pchie_rec_reading *r,
                         pchie_buf *answer, pchie_err *err) {
    (void)self;
    (void)query;
    (void)r;
    (void)err;
    return pchie_buf_append(answer, l->text.data, l->text.len);
}
static const char *meta_name(const void *self) {
    (void)self;
    return "metacognate-passthrough (stub, no weights)";
}
static const pchie_metacognate_ops meta_ops = {meta_compose, meta_name, NULL};

static bool file_sha256(const char *path, uint8_t out[32], unsigned long long *bytes) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    pchie_sha256_ctx s;
    pchie_sha256_init(&s);
    const size_t B = 8u << 20;
    unsigned char *buf = malloc(B);
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t got;
    *bytes = 0;
    while ((got = fread(buf, 1, B, f)) > 0) {
        pchie_sha256_update(&s, buf, got);
        *bytes += got;
    }
    const bool ok = !ferror(f);
    fclose(f);
    free(buf);
    pchie_sha256_final(&s, out);
    return ok;
}

static double now_s(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int fail(const char *what, const pchie_err *err) {
    fprintf(stderr, "pchie_pet: %s: %s\n", what, err && err->msg[0] ? err->msg : "failed");
    return 1;
}

int main(int argc, char **argv) {
    const char *engine = NULL, *ckpt = NULL, *pack = NULL, *say = NULL, *self_dir = NULL, *snap = NULL,
               *journal_out = NULL;
    int threads = 12, gen = 16;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--engine") && v) engine = argv[++i];
        else if (!strcmp(a, "--ckpt") && v) ckpt = argv[++i];
        else if (!strcmp(a, "--pack") && v) pack = argv[++i];
        else if (!strcmp(a, "--say") && v) say = argv[++i];
        else if (!strcmp(a, "--self") && v) self_dir = argv[++i];
        else if (!strcmp(a, "--snapshot") && v) snap = argv[++i];
        else if (!strcmp(a, "--journal") && v) journal_out = argv[++i];
        else if (!strcmp(a, "--threads") && v) threads = atoi(argv[++i]);
        else if (!strcmp(a, "--gen") && v) gen = atoi(argv[++i]);
        else {
            fprintf(stderr, "pchie_pet: unexpected argument %s\n", a);
            return 2;
        }
    }
    if (!engine || !ckpt || !pack || !say) {
        fprintf(stderr, "usage: pchie_pet --engine EXE --ckpt DIR --pack FILE.nq2 --say \"text\" [--threads N] [--gen N]"
                        " [--self DIR] [--snapshot FILE.json] [--journal FILE.jsonl]\n");
        return 2;
    }
    pchie_err err;
    pchie_err_clear(&err);
    static pchie_glimmer_process left;
    if (!pchie_glimmer_process_init(&left, engine, ckpt, PERSONA, "glimmer-left (NTSE nq2_glimmer_infer)", threads,
                                    gen, 4, &err))
        return fail("adapter", &err);
    pchie_rec_interpreter right = {&right_ops, NULL};
    pchie_metacognate meta = {&meta_ops, NULL};
    static pchie_metacognate_system sys;
    if (!pchie_metacognate_system_init(&sys, pchie_glimmer_process_interpreter(&left), right, meta, &err))
        return fail("harness init", &err);
    rec_log log = {0};
    sys.journal.observer = observe;
    sys.journal.observer_ctx = &log;
    const double t_start = now_s();

    /* 1. the seating record: the harness streams and verifies the pack itself */
    printf("seating %s in the left hemisphere (harness stream + verify)...\n", pack);
    fflush(stdout);
    double t = now_s();
    if (!pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_LEFT, pack, &err))
        return fail("load_hemisphere_pack", &err);
    const double t_verify = now_s() - t;
    const pchie_metacognate_pack_identity *id = pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT);
    printf("  verified: generation %016llx, %llu bytes, %u tensors, U%d (%.1f s)\n",
           (unsigned long long)id->generation, (unsigned long long)id->total_bytes, id->tensors, id->bits, t_verify);

    /* 2. the file's SHA-256, sealed through the existing tensor-feed seam */
    t = now_s();
    uint8_t fsha[32];
    unsigned long long fbytes = 0;
    if (!file_sha256(pack, fsha, &fbytes)) {
        fprintf(stderr, "pchie_pet: could not hash %s\n", pack);
        return 1;
    }
    const double t_sha = now_s() - t;
    char fhex[65];
    hex(fsha, 32, fhex);
    char source[1400];
    snprintf(source, sizeof source, "pack file sha256 %s (%llu bytes) %s", fhex, fbytes, pack);
    if (!pchie_metacognate_system_feed_tensor(&sys, source, fsha, 32, &err)) return fail("feed_tensor", &err);
    printf("  file sha256 %s (%.1f s)\n", fhex, t_sha);

    /* 3. direct the live interpreter to bind this pack */
    if (!pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_LEFT, pack, &err))
        return fail("switch_hemisphere_pack", &err);

    /* 4. the self comes home */
    pchie_pillars *pp = pchie_pillars_new();
    if (!pp) return 1;
    pchie_metacognate_system_attach_pillars(&sys, pp);
    if (self_dir) {
        pchie_err le;
        pchie_err_clear(&le);
        pchie_pillars_load(pp, self_dir, &le); /* a missing folder loads empty pillars */
    }
    const char *v = NULL;
    if (!pchie_pillars_get(pp, PCHIE_PILLAR_PERSONALITY, "voice", &v, NULL)) {
        if (!pchie_pillars_propose(pp, PCHIE_PILLAR_PERSONALITY, "voice", PERSONA, &err) ||
            !pchie_pillars_accept(pp, PCHIE_PILLAR_PERSONALITY, "voice", &err))
            return fail("personality", &err);
    }
    int mv = 0;
    if (!pchie_pillars_mood_get(pp, "valence", &mv)) {
        /* Neutral, and only PROPOSED: nothing has decided the pet's mood yet. */
        if (!pchie_pillars_propose(pp, PCHIE_PILLAR_MOOD, "valence", "0", &err) ||
            !pchie_pillars_propose(pp, PCHIE_PILLAR_MOOD, "arousal", "0", &err))
            return fail("mood", &err);
    }

    /* 5-7. one exchange through the memory pillar */
    char *told = malloc(strlen(say) + 8);
    if (!told) return 1;
    sprintf(told, "user: %s", say);
    char mem_id[32];
    if (!pchie_pillars_remember(pp, told, mem_id, sizeof mem_id, &err)) return fail("remember", &err);
    printf("you said (%s): %s\n", mem_id, say);
    printf("the pet is thinking on real weights (slow on this CPU; expect minutes)...\n");
    fflush(stdout);
    pchie_rec_reading reading;
    pchie_rec_reading_init(&reading);
    t = now_s();
    if (!pchie_metacognate_system_sample_pillar(&sys, PCHIE_IV_LEFT, PCHIE_PILLAR_MEMORY, (size_t)-1, &reading, &err))
        return fail("sample_pillar", &err);
    const double t_reply = now_s() - t;
    const char *reply = pchie_buf_cstr(&reading.text);
    char *said = malloc(strlen(reply) + 8);
    if (!said) return 1;
    sprintf(said, "pet: %s", reply);
    char reply_id[32];
    if (!pchie_pillars_remember(pp, said, reply_id, sizeof reply_id, &err)) return fail("remember reply", &err);
    printf("pet says (%s, off the weights): %s\n", reply_id, reply);
    printf("  prompt %d tokens, engine prefill %.1f s, engine run %.1f s, stop=%s\n", left.last_prompt_tokens,
           left.last_prefill, left.last_seconds, left.last_stop);

    /* 8. keep the self */
    if (self_dir) {
#if defined(_WIN32)
        _mkdir(self_dir);
#else
        mkdir(self_dir, 0700);
#endif
        if (!pchie_pillars_save(pp, self_dir, &err)) return fail("save pillars", &err);
    }

    /* Read the state the seat file shows BEFORE taking the head: pillar reads are
     * journaled acts, so they belong inside the sealed record. */
    int val = 0, aro = 0, vstate = 0, astate = 0;
    const char *sv = NULL;
    const bool hv = pchie_pillars_get(pp, PCHIE_PILLAR_MOOD, "valence", &sv, &vstate);
    if (hv) val = atoi(sv);
    const bool ha = pchie_pillars_get(pp, PCHIE_PILLAR_MOOD, "arousal", &sv, &astate);
    if (ha) aro = atoi(sv);
    uint8_t emo_v[PCHIE_EMOTION_COUNT];
    bool emo_has[PCHIE_EMOTION_COUNT];
    for (size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
        emo_has[i] = pchie_pillars_emotion_get(pp, pchie_pillars_emotion_name(i), &emo_v[i]);

    uint8_t head[32];
    pchie_metacognate_system_journal_head(&sys, head);
    char hh[65];
    hex(head, 32, hh);

    /* Recompute the head from the captured records alone. */
    uint8_t h[32] = {0};
    for (size_t i = 0; i < log.n; ++i) {
        pchie_chain_record r = {log.v[i].kind, log.v[i].payload, log.v[i].len};
        uint8_t hdr[8];
        pchie_record_header(&r, hdr);
        pchie_sha256_ctx s;
        pchie_sha256_init(&s);
        pchie_sha256_update(&s, h, 32);
        pchie_sha256_update(&s, hdr, 8);
        pchie_sha256_update(&s, r.payload, r.payload_len);
        pchie_sha256_final(&s, h);
    }
    const bool recomputed = memcmp(h, head, 32) == 0 && log.n == pchie_metacognate_system_journal_length(&sys);

    printf("\njournal (%zu records, SHA-256 chain from 32 zero bytes):\n", log.n);
    char desc[2048];
    for (size_t i = 0; i < log.n; ++i) {
        char rh[65];
        hex(log.v[i].head, 32, rh);
        describe(&log.v[i], desc, sizeof desc);
        printf("  #%02zu %-15s head %.16s  %s\n", i + 1, event_name(&log.v[i]), rh, desc);
    }
    printf("journal head %s\n", hh);
    printf("head recomputed from the records alone: %s\n", recomputed ? "MATCH" : "MISMATCH");
    printf("total %.1f s (verify %.1f s, file hash %.1f s, reply %.1f s)\n", now_s() - t_start, t_verify, t_sha, t_reply);

    if (journal_out) {
        FILE *f = fopen(journal_out, "wb");
        if (f) {
            for (size_t i = 0; i < log.n; ++i) {
                char rh[65];
                hex(log.v[i].head, 32, rh);
                char *ph = malloc(log.v[i].len * 2 + 1);
                if (!ph) break;
                hex(log.v[i].payload, log.v[i].len, ph);
                describe(&log.v[i], desc, sizeof desc);
                fprintf(f, "{\"seq\":%zu,\"kind\":%u,\"event\":\"%s\",\"head\":\"%s\",\"what\":", i + 1, log.v[i].kind,
                        event_name(&log.v[i]), rh);
                json_str(f, desc, strlen(desc));
                fprintf(f, ",\"payload_hex\":\"%s\"}\n", ph);
                free(ph);
            }
            fclose(f);
        }
    }
    if (snap) {
        FILE *f = fopen(snap, "wb");
        if (f) {
            fprintf(f, "{\n  \"format\": \"tensor-pet-seat-v1\",\n  \"journal_head\": \"%s\",\n  \"journal_records\": %zu,\n",
                    hh, log.n);
            fprintf(f, "  \"head_recomputed\": %s,\n", recomputed ? "true" : "false");
            fprintf(f, "  \"left\": {\"interpreter\": ");
            json_str(f, left.label, strlen(left.label));
            fprintf(f, ", \"pack\": ");
            json_str(f, pack, strlen(pack));
            fprintf(f, ", \"generation\": \"%016llx\", \"bits\": %d, \"tensors\": %u, \"bytes\": %llu, \"file_sha256\": \"%s\"},\n",
                    (unsigned long long)id->generation, id->bits, id->tensors, (unsigned long long)id->total_bytes, fhex);
            fprintf(f, "  \"right\": {\"interpreter\": \"%s\"},\n  \"metacognate\": \"%s\",\n", stub_right_name(NULL),
                    meta_name(NULL));
            fprintf(f, "  \"exchange\": {\"said\": ");
            json_str(f, say, strlen(say));
            fprintf(f, ", \"reply\": ");
            json_str(f, reply, strlen(reply));
            fprintf(f, ", \"source\": \"off the weights\", \"prompt_tokens\": %d, \"max_new\": %d, \"threads\": %d, "
                       "\"stop\": \"%s\", \"engine_seconds\": %.1f, \"prefill_seconds\": %.1f},\n",
                    left.last_prompt_tokens, gen, threads, left.last_stop, left.last_seconds, left.last_prefill);
            fprintf(f, "  \"mood\": {\"valence\": %d, \"arousal\": %d, \"valence_decided\": %s, \"arousal_decided\": %s},\n",
                    val, aro, hv && vstate == PCHIE_ENTRY_DECIDED ? "true" : "false",
                    ha && astate == PCHIE_ENTRY_DECIDED ? "true" : "false");
            fprintf(f, "  \"emotion\": {");
            int first = 1;
            for (size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
                if (emo_has[i]) {
                    fprintf(f, "%s\"%s\": %u", first ? "" : ", ", pchie_pillars_emotion_name(i), emo_v[i]);
                    first = 0;
                }
            }
            fprintf(f, "},\n  \"emotion_names\": [");
            for (size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
                fprintf(f, "%s\"%s\"", i ? ", " : "", pchie_pillars_emotion_name(i));
            fprintf(f, "],\n  \"memory_entries\": %zu,\n", pchie_pillars_count(pp, PCHIE_PILLAR_MEMORY));
            /* The records themselves, so a reader can recompute the head without trusting us. */
            fprintf(f, "  \"records\": [\n");
            for (size_t i = 0; i < log.n; ++i) {
                char rh[65];
                hex(log.v[i].head, 32, rh);
                char *ph = malloc(log.v[i].len * 2 + 1);
                if (!ph) break;
                hex(log.v[i].payload, log.v[i].len, ph);
                describe(&log.v[i], desc, sizeof desc);
                fprintf(f, "    {\"seq\": %zu, \"kind\": %u, \"event\": \"%s\", \"head\": \"%s\", \"what\": ", i + 1,
                        log.v[i].kind, event_name(&log.v[i]), rh);
                json_str(f, desc, strlen(desc));
                fprintf(f, ", \"payload_hex\": \"%s\"}%s\n", ph, i + 1 < log.n ? "," : "");
                free(ph);
            }
            fprintf(f, "  ]\n}\n");
            fclose(f);
        }
    }
    pchie_rec_reading_free(&reading);
    pchie_metacognate_system_destroy(&sys);
    pchie_pillars_free(pp);
    free(told);
    free(said);
    pchie_glimmer_process_free(&left);
    return recomputed ? 0 : 3;
}