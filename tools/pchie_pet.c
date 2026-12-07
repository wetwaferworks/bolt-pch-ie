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
 * Both hemispheres and the metacognate seat are seated on the SAME U8 pack (JD, Dec 6, 2026:
 * the pet runs on Glimmer U8 only, never U4). The harness is told to take U8 packs only, and
 * the adapter refuses any other width on its own as well. The right hemisphere reads the same
 * memory sample as the left, so both seats are shown live. The metacognate's compose is still
 * a labelled passthrough stub: no child pack exists yet, and nothing here pretends otherwise.
 *
 * Every journal record is captured through the chain's observer and written out, and
 * the head is recomputed from those records alone as a check.
 *
 * usage: pchie_pet --engine EXE --ckpt DIR --pack FILE.nq2 --say "text"
 *                  [--threads N] [--gen N] [--self DIR] [--snapshot FILE.json] [--journal FILE.jsonl]
 *                  [--no-right-read] [--thread-check N,M,...]
 * --thread-check re-runs the same memory sample through the left engine at the listed
 * thread counts after the journal head is sealed (nothing is journaled) and compares the
 * reply digests with the sealed reply. --no-right-read skips the right hemisphere's read.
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
    case 18: return "SEAT_REFUSED";
    case 19: return "VERIFY_REUSED";
    case 20: return "READING_SHARED";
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
        uint64_t file_bytes = 0;
        if (i + 8 <= n)
            for (int k = 0; k < 8; ++k) file_bytes = file_bytes << 8 | p[i++];
        snprintf(out, cap,
                 "side=%s source=%.*s identity=%s generation=%016llx payload_bytes=%llu file_bytes=%llu tensors=%u bits=%u",
                 side ? "right" : "left", (int)l, src, h, (unsigned long long)gen, (unsigned long long)bytes,
                 (unsigned long long)file_bytes, tensors, bits);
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
    } else if (tag == 18 && n >= 8) {
        const int seat = p[1], req = p[2], found = p[3];
        uint32_t l = 0;
        i = 4;
        for (int k = 0; k < 4; ++k) l = l << 8 | p[i++];
        if (i + l > n) return;
        snprintf(out, cap, "seat=%s required=U%d found=U%d pack=%.*s", seat == 0 ? "left" : seat == 1 ? "right" : "metacognate",
                 req, found, (int)l, (const char *)p + i);
    } else if (tag == 19 && n >= 3 + 16 + 32 + 4) {
        const int seat = p[1], how = p[2];
        uint64_t fb = 0, mt = 0;
        i = 3;
        for (int k = 0; k < 8; ++k) fb = fb << 8 | p[i++];
        for (int k = 0; k < 8; ++k) mt = mt << 8 | p[i++];
        hex(p + i, 32, h);
        i += 32;
        uint32_t l = 0, l2 = 0;
        for (int k = 0; k < 4 && i < n; ++k) l = l << 8 | p[i++];
        if (i + l > n) return;
        const char *path = (const char *)p + i;
        i += l;
        for (int k = 0; k < 4 && i < n; ++k) l2 = l2 << 8 | p[i++];
        if (i + l2 > n) l2 = (uint32_t)(n - i);
        snprintf(out, cap, "seat=%s how=%s file_bytes=%llu mtime=%llu identity=%s pack=%.*s where=%.*s",
                 seat == 0 ? "left" : seat == 1 ? "right" : "metacognate", how == 2 ? "verify-cache" : "this-sitting",
                 (unsigned long long)fb, (unsigned long long)mt, h, (int)l, path, (int)l2, (const char *)p + i);
    } else if (tag == 20 && n >= 3 + 32 + 4) {
        uint32_t l = 0;
        hex(p + 3, 32, h);
        i = 35;
        for (int k = 0; k < 4; ++k) l = l << 8 | p[i++];
        if (i + l > n) l = (uint32_t)(n - i);
        snprintf(out, cap, "from=%s to=%s reading_digest=%s why=%.*s", p[1] ? "right" : "left", p[2] ? "right" : "left", h,
                 (int)l, (const char *)p + i);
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

/* ---- the metacognate's compose: a labelled stub until a child pack exists ---- */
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

/* ---- the verify cache: one plain-text file in the self folder ----
 * It remembers a pack that was streamed and verified, plus its file SHA-256, keyed by the
 * path, the size and the modification time. A later sitting reuses it only while all three
 * still match, and the journal records each reuse (VERIFY_REUSED). --reverify ignores it. */
static bool cache_hex(const char *s, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned v = 0;
        if (sscanf(s + 2 * i, "%2x", &v) != 1) return false;
        out[i] = (uint8_t)v;
    }
    return true;
}
static bool cache_read(const char *file, pchie_pack_verify_memo *m, uint8_t fsha[32], char *when, size_t wl) {
    FILE *f = fopen(file, "rb");
    if (!f) return false;
    char line[1400], dig[80] = "", sha[80] = "";
    memset(m, 0, sizeof *m);
    unsigned long long fb = 0, mt = 0, gen = 0, tb = 0;
    unsigned tens = 0;
    int bits = 0, got = 0;
    when[0] = '\0';
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "path ", 5)) { snprintf(m->path, sizeof m->path, "%s", line + 5); ++got; }
        else if (sscanf(line, "file_bytes %llu", &fb) == 1) ++got;
        else if (sscanf(line, "mtime %llu", &mt) == 1) ++got;
        else if (sscanf(line, "generation %llx", &gen) == 1) ++got;
        else if (sscanf(line, "tensor_bytes %llu", &tb) == 1) ++got;
        else if (sscanf(line, "tensors %u", &tens) == 1) ++got;
        else if (sscanf(line, "bits %d", &bits) == 1) ++got;
        else if (sscanf(line, "identity %64s", dig) == 1) ++got;
        else if (sscanf(line, "file_sha256 %64s", sha) == 1) ++got;
        else if (!strncmp(line, "verified ", 9)) snprintf(when, wl, "%s", line + 9);
    }
    fclose(f);
    if (got != 9 || strlen(dig) != 64 || strlen(sha) != 64 || !cache_hex(dig, m->digest, 32) || !cache_hex(sha, fsha, 32)) return false;
    m->file_bytes = fb;
    m->mtime = mt;
    m->generation = gen;
    m->total_bytes = tb;
    m->tensors = tens;
    m->bits = bits;
    m->valid = true;
    m->how = 2;
    snprintf(m->where, sizeof m->where, "the verify cache %s, written %s", file, when[0] ? when : "(no date)");
    return true;
}
static void cache_write(const char *file, const pchie_pack_verify_memo *m, const char *fhex) {
    char dh[65];
    static const char d[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        dh[2 * i] = d[m->digest[i] >> 4];
        dh[2 * i + 1] = d[m->digest[i] & 15];
    }
    dh[64] = '\0';
    char when[64];
    time_t now = time(NULL);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S local time", localtime(&now));
    FILE *f = fopen(file, "wb");
    if (!f) return;
    fprintf(f, "Tensor Pets verify cache: this pack was streamed and verified end to end, and its file hashed.\n");
    fprintf(f, "path %s\nfile_bytes %llu\nmtime %llu\ngeneration %016llx\ntensor_bytes %llu\ntensors %u\nbits %d\nidentity %s\nfile_sha256 %s\nverified %s\n",
            m->path, (unsigned long long)m->file_bytes, (unsigned long long)m->mtime, (unsigned long long)m->generation,
            (unsigned long long)m->total_bytes, m->tensors, m->bits, dh, fhex, when);
    fclose(f);
}

/* Streaming: the left hemisphere's reply is shown as it grows, one piece per kept token,
 * with the time since the reply started, so the first words appear long before the end. */
typedef struct { double t0; int pieces; } live_view;
static double now_s(void);
static void on_piece(void *ctx, const char *text) {
    live_view *v = (live_view *)ctx;
    if (v->pieces++ == 0) printf("  live (first token at %.1f s): ", now_s() - v->t0);
    fputs(text, stdout);
    fflush(stdout);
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
    int threads = 8, gen = 16, right_read = 1, resident = 1, gpu = 1, spec = 0, reverify = 0, twin = 1, stream = 1, prefix_kv = 1;
    const char *tcheck = NULL, *mirror = NULL, *kvfile = NULL, *vcache = NULL;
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
        else if (!strcmp(a, "--thread-check") && v) tcheck = argv[++i];
        else if (!strcmp(a, "--no-right-read")) right_read = 0;
        else if (!strcmp(a, "--mirror") && v) mirror = argv[++i];
        else if (!strcmp(a, "--kv") && v) kvfile = argv[++i];
        else if (!strcmp(a, "--verify-cache") && v) vcache = argv[++i];
        else if (!strcmp(a, "--spec") && v) spec = atoi(argv[++i]);
        else if (!strcmp(a, "--no-spec")) spec = 0;
        else if (!strcmp(a, "--no-gpu")) gpu = 0;
        else if (!strcmp(a, "--one-shot")) resident = 0;
        else if (!strcmp(a, "--reverify")) reverify = 1;
        else if (!strcmp(a, "--right-own-read")) twin = 0;
        else if (!strcmp(a, "--no-stream")) stream = 0;
        else if (!strcmp(a, "--no-kv")) prefix_kv = 0;
        else {
            fprintf(stderr, "pchie_pet: unexpected argument %s\n", a);
            return 2;
        }
    }
    if (!engine || !ckpt || !pack || !say) {
        fprintf(stderr, "usage: pchie_pet --engine EXE --ckpt DIR --pack FILE.nq2 --say \"text\" [--threads N] [--gen N]"
                        " [--self DIR] [--snapshot FILE.json] [--journal FILE.jsonl] [--no-right-read]"
                        " [--thread-check N,M,...] [--mirror FILE] [--kv FILE] [--verify-cache FILE] [--spec K | --no-spec]"
                        " [--no-gpu] [--one-shot] [--reverify] [--right-own-read] [--no-stream] [--no-kv]\n");
        return 2;
    }
    pchie_err err;
    pchie_err_clear(&err);
    static pchie_glimmer_process left, right;
    if (!pchie_glimmer_process_init(&left, engine, ckpt, PERSONA, "glimmer-left (NTSE Glimmer engine)", threads,
                                    gen, 4, &err) ||
        !pchie_glimmer_process_init(&right, engine, ckpt, PERSONA, "glimmer-right (NTSE Glimmer engine)", threads,
                                    gen, 4, &err))
        return fail("adapter", &err);
    /* The speed-ups (Dec 6, 2026), each on by default with a switch to turn it off. They
     * need the live engine (nq2_glimmer_live); --one-shot --no-gpu --no-spec with no
     * --mirror or --kv gives the original engine exactly its old arguments. The original
     * engine (nq2_glimmer_infer) knows none of them, so with it they are all off. */
    const int legacy = strstr(engine, "nq2_glimmer_infer") != NULL;
    if (legacy) {
        resident = 0; gpu = 0; spec = 0; stream = 0; prefix_kv = 0;
        printf("engine: the original nq2_glimmer_infer, so the speed-ups are off (one run per reply, no GPU, no drafts, no KV file)\n");
    }
    pchie_glimmer_process *both[2] = {&left, &right};
    for (int k = 0; k < 2 && !legacy; ++k) {
        both[k]->resident = resident != 0;
        if (resident || !gpu) both[k]->gpu = gpu ? -1 : 0;
        if (resident || spec != 0) both[k]->spec = spec;
        if (resident) both[k]->prompt_room = 2000;
        if (mirror) snprintf(both[k]->mirror, sizeof both[k]->mirror, "%s", mirror);
    }
    /* Prefix KV: the keys and values of the fixed persona and earlier turns are kept in
     * the self folder and reused for the longest matching start of the token ids, so a
     * reply only prefills what is new. --no-kv turns it off. */
    if (kvfile && !legacy) snprintf(left.kv, sizeof left.kv, "%s", kvfile);
    else if (prefix_kv && self_dir) snprintf(left.kv, sizeof left.kv, "%s/kv-left.bin", self_dir);
    if (twin) right.twin = &left;
    static live_view lv;
    if (stream && resident) { left.on_piece = on_piece; left.on_piece_ctx = &lv; }
    char vcache_buf[1200] = "";
    if (!vcache && self_dir) {
        snprintf(vcache_buf, sizeof vcache_buf, "%s/pack-verified.txt", self_dir);
        vcache = vcache_buf;
    }
    pchie_metacognate meta = {&meta_ops, NULL};
    static pchie_metacognate_system sys;
    if (!pchie_metacognate_system_init(&sys, pchie_glimmer_process_interpreter(&left),
                                       pchie_glimmer_process_interpreter(&right), meta, &err))
        return fail("harness init", &err);
    /* The pet runs on U8 packs only: the seats refuse any other width before they stream it. */
    if (!pchie_metacognate_system_require_pack_bits(&sys, 8, &err)) return fail("seat policy", &err);
    /* Verify once, seat many: the left seat streams and verifies; the right and metacognate
     * seats reuse that verification while the file is unchanged (journaled as VERIFY_REUSED).
     * A verify cache from an earlier sitting skips the stream and the file hash as well. */
    pchie_metacognate_system_reuse_verification(&sys, !reverify);
    uint8_t cached_sha[32];
    bool sha_cached = false;
    if (!reverify && vcache) {
        pchie_pack_verify_memo cm;
        char when[80];
        if (cache_read(vcache, &cm, cached_sha, when, sizeof when) && !strcmp(cm.path, pack)) {
            pchie_err ce;
            pchie_err_clear(&ce);
            if (pchie_metacognate_system_trust_verified(&sys, &cm, &ce)) {
                sha_cached = true;
                printf("verify cache: %s matches (same path, %llu bytes, same modification time; verified %s)\n", vcache,
                       (unsigned long long)cm.file_bytes, when);
            } else
                printf("verify cache: not used (%s)\n", ce.msg);
        }
    }
    rec_log log = {0};
    sys.journal.observer = observe;
    sys.journal.observer_ctx = &log;
    const double t_start = now_s();

    /* 1. the seating records: each seat reads the pack header first (U8 only), then the
     * harness streams and verifies the pack itself. Both hemispheres and the metacognate
     * seat take the same U8 pack. */
    static const int sides[2] = {PCHIE_IV_LEFT, PCHIE_IV_RIGHT};
    static const char *const side_names[2] = {"left hemisphere", "right hemisphere"};
    const pchie_metacognate_pack_identity *seat_id[2] = {NULL, NULL};
    double t, t_verify = 0;
    for (int k = 0; k < 2; ++k) {
        printf("seating %s in the %s (harness stream + verify)...\n", pack, side_names[k]);
        fflush(stdout);
        t = now_s();
        if (!pchie_metacognate_system_load_hemisphere_pack(&sys, sides[k], pack, &err))
            return fail("load_hemisphere_pack", &err);
        const double dt = now_s() - t;
        t_verify += dt;
        seat_id[k] = pchie_metacognate_system_hemisphere_pack(&sys, sides[k]);
        printf("  verified: generation %016llx, %llu tensor bytes + %llu header/directory/padding = %llu byte file, %u tensors, U%d (%.1f s)\n",
               (unsigned long long)seat_id[k]->generation, (unsigned long long)seat_id[k]->total_bytes,
               (unsigned long long)(seat_id[k]->file_bytes - seat_id[k]->total_bytes),
               (unsigned long long)seat_id[k]->file_bytes, seat_id[k]->tensors, seat_id[k]->bits, dt);
    }
    printf("seating %s in the metacognate seat (harness stream + verify)...\n", pack);
    fflush(stdout);
    t = now_s();
    if (!pchie_metacognate_system_load_metacognate_pack(&sys, pack, &err)) return fail("load_metacognate_pack", &err);
    const double dt_meta = now_s() - t;
    t_verify += dt_meta;
    const pchie_metacognate_pack_identity *meta_id = pchie_metacognate_system_metacognate_pack(&sys);
    printf("  verified: generation %016llx, %llu tensor bytes + %llu header/directory/padding = %llu byte file, %u tensors, U%d (%.1f s)\n",
           (unsigned long long)meta_id->generation, (unsigned long long)meta_id->total_bytes,
           (unsigned long long)(meta_id->file_bytes - meta_id->total_bytes), (unsigned long long)meta_id->file_bytes,
           meta_id->tensors, meta_id->bits, dt_meta);
    const pchie_metacognate_pack_identity *id = seat_id[0];
    /* 2. the file's SHA-256, sealed through the existing tensor-feed seam */
    t = now_s();
    uint8_t fsha[32];
    unsigned long long fbytes = 0;
    if (sha_cached) {
        memcpy(fsha, cached_sha, 32);
        fbytes = seat_id[0]->file_bytes;
    } else if (!file_sha256(pack, fsha, &fbytes)) {
        fprintf(stderr, "pchie_pet: could not hash %s\n", pack);
        return 1;
    }
    const double t_sha = now_s() - t;
    if (fbytes != seat_id[0]->file_bytes || fbytes != seat_id[1]->file_bytes || fbytes != meta_id->file_bytes) {
        fprintf(stderr, "pchie_pet: the file read here is %llu bytes but a seat recorded %llu; refusing to go on\n", fbytes,
                (unsigned long long)seat_id[0]->file_bytes);
        return 1;
    }
    char fhex[65];
    hex(fsha, 32, fhex);
    char source[1400];
    if (sha_cached)
        snprintf(source, sizeof source, "pack file sha256 %s (%llu bytes) %s, from the verify cache %s (file unchanged: same size and modification time)",
                 fhex, fbytes, pack, vcache);
    else
        snprintf(source, sizeof source, "pack file sha256 %s (%llu bytes) %s", fhex, fbytes, pack);
    if (!sha_cached && !reverify && vcache && pchie_metacognate_system_verify_memo(&sys))
        cache_write(vcache, pchie_metacognate_system_verify_memo(&sys), fhex);
    if (!pchie_metacognate_system_feed_tensor(&sys, source, fsha, 32, &err)) return fail("feed_tensor", &err);
    printf("  file sha256 %s (%.1f s%s)\n", fhex, t_sha, sha_cached ? ", from the verify cache" : "");

    /* 3. direct each live interpreter to bind this pack */
    for (int k = 0; k < 2; ++k)
        if (!pchie_metacognate_system_switch_hemisphere_pack(&sys, sides[k], pack, &err))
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
    /* The thread check re-reads exactly this memory later, outside the journal: build the
     * same sample now, in a second pillars object that is not attached to the journal. */
    pchie_buf tc_sample;
    pchie_buf_init(&tc_sample);
    if (tcheck) {
        pchie_pillars *pp2 = pchie_pillars_new();
        if (!pp2) return 1;
        if (self_dir) {
            pchie_err le;
            pchie_err_clear(&le);
            pchie_pillars_load(pp2, self_dir, &le);
        }
        char id2[32];
        if (!pchie_pillars_remember(pp2, told, id2, sizeof id2, &err) ||
            !pchie_pillars_sample(pp2, PCHIE_PILLAR_MEMORY, (size_t)-1, &tc_sample, &err))
            return fail("thread-check sample", &err);
        pchie_pillars_free(pp2);
    }
    printf("the pet is thinking on real weights (slow on this CPU; expect minutes)...\n");
    fflush(stdout);
    pchie_rec_reading reading;
    pchie_rec_reading_init(&reading);
    t = now_s();
    lv.t0 = t;
    lv.pieces = 0;
    if (!pchie_metacognate_system_sample_pillar(&sys, PCHIE_IV_LEFT, PCHIE_PILLAR_MEMORY, (size_t)-1, &reading, &err))
        return fail("sample_pillar", &err);
    const double t_reply = now_s() - t;
    if (lv.pieces) printf("\n  (streamed %d pieces in %.1f s)\n", lv.pieces, t_reply);
    left.on_piece = NULL;
    const char *reply = pchie_buf_cstr(&reading.text);
    /* The right hemisphere reads the very same memory (before the pet's own reply is added). */
    pchie_rec_reading rreading;
    pchie_rec_reading_init(&rreading);
    double t_right = 0;
    bool right_same = false;
    if (right_read) {
        printf("the right hemisphere reads the same memory on the same pack...\n");
        fflush(stdout);
        t = now_s();
        if (!pchie_metacognate_system_sample_pillar(&sys, PCHIE_IV_RIGHT, PCHIE_PILLAR_MEMORY, (size_t)-1, &rreading, &err))
            return fail("sample_pillar (right)", &err);
        t_right = now_s() - t;
        right_same = memcmp(rreading.digest, reading.digest, 32) == 0;
        if (right.last_reused &&
            !pchie_metacognate_system_note_shared_reading(&sys, PCHIE_IV_LEFT, PCHIE_IV_RIGHT, rreading.digest,
                                                          "same pack identity, persona, settings and prompt token ids: a second greedy run could only repeat the left's reply",
                                                          &err))
            return fail("note shared reading", &err);
        if (right.last_reused) printf("  (the right hemisphere took the left's reading: same pack, same prompt ids; no second engine run)\n");
        printf("right hemisphere says (off the weights): %s\n  same reply as the left: %s; engine run %.1f s, stop=%s\n",
               pchie_buf_cstr(&rreading.text), right_same ? "YES (digests equal)" : "NO", right.last_seconds, right.last_stop);
    }
    char *said = malloc(strlen(reply) + 8);
    if (!said) return 1;
    sprintf(said, "pet: %s", reply);
    char reply_id[32];
    if (!pchie_pillars_remember(pp, said, reply_id, sizeof reply_id, &err)) return fail("remember reply", &err);
    printf("pet says (%s, off the weights): %s\n", reply_id, reply);
    /* Keep the exchange's own numbers: the thread check below runs the left engine again. */
    const int ex_tokens = left.last_prompt_tokens;
    const double ex_prefill = left.last_prefill, ex_seconds = left.last_seconds;
    char ex_stop[sizeof left.last_stop];
    snprintf(ex_stop, sizeof ex_stop, "%s", left.last_stop);
    printf("  prompt %d tokens, engine prefill %.1f s, engine run %.1f s, stop=%s\n", ex_tokens, ex_prefill, ex_seconds,
           ex_stop);
    if (left.starts) printf("  resident engine start-up %.1f s (once per sitting)\n", left.start_seconds);
    {
        const char *raw = pchie_buf_cstr(&left.last_raw), *dl = raw ? strstr(raw, "decode: ") : NULL, *dr = raw ? strstr(raw, "drafts: ") : NULL;
        const char *gl = pchie_buf_cstr(&left.start_raw);
        const char *gp = gl ? strstr(gl, "gpu: ") : NULL, *mr = gl ? strstr(gl, "mirror: ") : NULL;
        if (gp) printf("  engine %.*s\n", (int)strcspn(gp, "\r\n"), gp);
        if (mr) printf("  engine %.*s\n", (int)strcspn(mr, "\r\n"), mr);
        if (dl) printf("  engine %.*s\n", (int)strcspn(dl, "\r\n"), dl);
        if (dr) printf("  engine %.*s\n", (int)strcspn(dr, "\r\n"), dr);
    }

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
    const double t_total = now_s() - t_start;
    printf("total %.1f s (verify %.1f s across three seats, file hash %.1f s, left reply %.1f s, right read %.1f s)\n",
           t_total, t_verify, t_sha, t_reply, t_right);

    /* Thread check: the same memory sample, the same pack, other thread counts. Run after the
     * head is sealed, straight through the adapter, so nothing here touches the journal. */
    enum { TC_MAX = 8 };
    int tc_threads[TC_MAX], tc_n = 0;
    bool tc_match[TC_MAX];
    double tc_secs[TC_MAX];
    bool tc_sample_ok = false;
    if (tcheck) {
        uint8_t sd[32], jd[32];
        pchie_sha256(tc_sample.data, tc_sample.len, sd);
        for (size_t i = log.n; i-- > 0;)
            if (log.v[i].len >= 75 && log.v[i].payload[0] == 9 && log.v[i].payload[1] == PCHIE_IV_LEFT) {
                memcpy(jd, log.v[i].payload + 11, 32);
                tc_sample_ok = memcmp(sd, jd, 32) == 0;
                break;
            }
        printf("\nthread check (left engine, same memory; sample digest %s the sealed one):\n",
               tc_sample_ok ? "equals" : "DIFFERS FROM");
        char list[128];
        snprintf(list, sizeof list, "%s", tcheck);
        const pchie_rec_interpreter li = pchie_glimmer_process_interpreter(&left);
        for (char *tok = strtok(list, ","); tok && tc_n < TC_MAX; tok = strtok(NULL, ",")) {
            const int n = atoi(tok);
            if (n < 1) continue;
            left.threads = n;
            pchie_rec_reading rd;
            pchie_rec_reading_init(&rd);
            t = now_s();
            const bool ok = li.ops->interpret_sample(li.self, PCHIE_PILLAR_MEMORY, tc_sample.data, tc_sample.len, &rd, &err);
            const double secs = now_s() - t;
            tc_threads[tc_n] = n;
            tc_match[tc_n] = ok && memcmp(rd.digest, reading.digest, 32) == 0;
            tc_secs[tc_n] = secs;
            printf("  %2d threads: %s (%.1f s real-world, reply digest %.16s)\n", n,
                   ok ? (tc_match[tc_n] ? "reply identical to the sealed reply" : "REPLY DIFFERS") : "run failed", secs,
                   ok ? (hex(rd.digest, 32, desc), desc) : "-");
            ++tc_n;
            pchie_rec_reading_free(&rd);
        }
        left.threads = threads;
    }
    pchie_buf_free(&tc_sample);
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
            fprintf(f, ", \"generation\": \"%016llx\", \"bits\": %d, \"tensors\": %u, \"bytes\": %llu, \"file_bytes\": %llu, \"file_sha256\": \"%s\"},\n",
                    (unsigned long long)id->generation, id->bits, id->tensors, (unsigned long long)id->total_bytes,
                    (unsigned long long)id->file_bytes, fhex);
            fprintf(f, "  \"pack_policy\": \"U8 only (JD, Dec 6, 2026)\",\n");
            fprintf(f, "  \"right\": {\"interpreter\": ");
            json_str(f, right.label, strlen(right.label));
            fprintf(f, ", \"pack\": ");
            json_str(f, pack, strlen(pack));
            fprintf(f, ", \"generation\": \"%016llx\", \"bits\": %d, \"tensors\": %u, \"bytes\": %llu, \"file_bytes\": %llu, \"file_sha256\": \"%s\"",
                    (unsigned long long)seat_id[1]->generation, seat_id[1]->bits, seat_id[1]->tensors,
                    (unsigned long long)seat_id[1]->total_bytes, (unsigned long long)seat_id[1]->file_bytes, fhex);
            if (right_read) {
                fprintf(f, ", \"reply\": ");
                json_str(f, pchie_buf_cstr(&rreading.text), rreading.text.len);
                fprintf(f, ", \"same_as_left\": %s, \"engine_seconds\": %.1f, \"reading_reused_from_left\": %s", right_same ? "true" : "false",
                        right.last_seconds, right.last_reused ? "true" : "false");
            }
            fprintf(f, "},\n  \"metacognate_seat\": {\"pack\": ");
            json_str(f, pack, strlen(pack));
            fprintf(f, ", \"generation\": \"%016llx\", \"bits\": %d, \"tensors\": %u, \"bytes\": %llu, \"file_bytes\": %llu, \"compose\": \"stub passthrough, no child pack yet\"},\n",
                    (unsigned long long)meta_id->generation, meta_id->bits, meta_id->tensors,
                    (unsigned long long)meta_id->total_bytes, (unsigned long long)meta_id->file_bytes);
            fprintf(f, "  \"thread_check\": [");
            for (int i = 0; i < tc_n; ++i)
                fprintf(f, "%s{\"threads\": %d, \"identical\": %s, \"seconds\": %.1f}", i ? ", " : "", tc_threads[i],
                        tc_match[i] ? "true" : "false", tc_secs[i]);
            fprintf(f, "],\n  \"metacognate\": \"%s\",\n", meta_name(NULL));
            fprintf(f, "  \"exchange\": {\"said\": ");
            json_str(f, say, strlen(say));
            fprintf(f, ", \"reply\": ");
            json_str(f, reply, strlen(reply));
            fprintf(f, ", \"source\": \"off the weights\", \"prompt_tokens\": %d, \"max_new\": %d, \"threads\": %d, "
                       "\"stop\": \"%s\", \"engine_seconds\": %.1f, \"prefill_seconds\": %.1f, \"resident\": %s, \"engine_start_seconds\": %.1f, "
                       "\"seat_verify_seconds\": %.1f, \"file_hash_seconds\": %.1f, \"file_hash_from_cache\": %s, \"total_seconds\": %.1f},\n",
                    ex_tokens, gen, threads, ex_stop, ex_seconds, ex_prefill, resident ? "true" : "false", left.start_seconds,
                    t_verify, t_sha, sha_cached ? "true" : "false", t_total);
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
    pchie_rec_reading_free(&rreading);
    pchie_metacognate_system_destroy(&sys);
    pchie_pillars_free(pp);
    free(told);
    free(said);
    pchie_glimmer_process_free(&left);
    pchie_glimmer_process_free(&right);
    return recomputed ? 0 : 3;
}