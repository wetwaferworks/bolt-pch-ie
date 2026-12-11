/* Bolt PCHIE (C port) - the model metacognate feeding system. See metacognate.h for the
 * design and the independent-feed invariant. The flow is deliberately linear and sealed
 * step by step: nothing is answered that was not journaled first.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _POSIX_C_SOURCE 200809L /* struct stat's st_mtim (nanosecond modification time) */
#include "pchie_c/metacognate.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* A feed port: the opaque binding of ONE hemisphere to ONE stream. Defined only here, so
 * no code outside this file can reach through a port to anything but its bound streams:
 * its vision stream, and its alternating text stream when text has been fed. */
struct pchie_rec_feed {
    int side;
    const pchie_iv_stream *stream;
    pchie_it_stream text; /* owned copy of this side's character stream */
    bool has_text;
};

int pchie_rec_feed_side(const pchie_rec_feed *f) { return f->side; }
const pchie_iv_stream *pchie_rec_feed_stream(const pchie_rec_feed *f) { return f->stream; }
size_t pchie_rec_feed_count(const pchie_rec_feed *f) { return f->stream ? f->stream->n : 0; }
const pchie_it_stream *pchie_rec_feed_text(const pchie_rec_feed *f) { return f->has_text ? &f->text : NULL; }

/* Get the side's port, creating it on first use. Ports persist across feeds so a text
 * feed and a vision feed to the same hemisphere share the one port. */
static pchie_rec_feed *port_for(pchie_metacognate_system *s, int side, pchie_err *err) {
    if (s->feed[side]) return s->feed[side];
    pchie_rec_feed *port = calloc(1, sizeof *port);
    if (!port) {
        if (err) pchie_err_set(err, "metacognate: out of memory binding feed port");
        return NULL;
    }
    port->side = side;
    pchie_it_stream_init(&port->text, side);
    s->feed[side] = port;
    return port;
}

/* ---- readings ---- */
void pchie_rec_reading_init(pchie_rec_reading *r) {
    memset(r, 0, sizeof *r);
    pchie_buf_init(&r->text);
}

void pchie_rec_reading_free(pchie_rec_reading *r) {
    pchie_buf_free(&r->text);
    free(r->samples);
    r->samples = NULL;
    r->n_samples = 0;
}

bool pchie_rec_reading_from_feed(pchie_rec_reading *r, const pchie_rec_feed *feed, const char *text) {
    if (!feed) return false;
    const pchie_iv_stream *st = pchie_rec_feed_stream(feed);
    if (!st) return false; /* no vision stream bound to this port (text-only feed) */
    pchie_rec_reading_free(r);
    pchie_rec_reading_init(r);
    if (st->n > 0) {
        r->samples = malloc(st->n * sizeof *r->samples);
        if (!r->samples) return false;
        memcpy(r->samples, st->items, st->n * sizeof *r->samples);
        r->n_samples = st->n;
    }
    if (!pchie_buf_append_str(&r->text, text ? text : "")) return false;
    /* digest = SHA256(text bytes || the interpreted stream's digest): the reading is
     * sealed to exactly the subset its hemisphere saw, and to nothing else. */
    uint8_t sd[32];
    pchie_iv_stream_digest(st, sd);
    pchie_buf b;
    pchie_buf_init(&b);
    const bool ok = pchie_buf_append(&b, r->text.data, r->text.len) && pchie_buf_append(&b, sd, 32);
    if (ok) pchie_sha256(b.data, b.len, r->digest);
    pchie_buf_free(&b);
    return ok;
}

/* ---- journaling: one PCHIE_REC_CUSTOM record per event, payload tag first ---- */
static bool seal(pchie_metacognate_system *s, pchie_bytebuf *payload, pchie_err *err) {
    if (payload->oom) {
        if (err) pchie_err_set(err, "metacognate: out of memory building journal record");
        return false;
    }
    pchie_chain_record r;
    r.kind = PCHIE_REC_CUSTOM;
    r.payload = payload->p;
    r.payload_len = payload->n;
    const char *cerr = NULL;
    if (!pchie_chain_append(&s->journal, &r, &cerr)) {
        if (err) pchie_err_set(err, "metacognate: journal append failed: %s", cerr ? cerr : "unknown");
        return false;
    }
    return true;
}

static void put_lp_bytes(pchie_bytebuf *b, const void *data, size_t n) {
    if (n > UINT32_MAX) { /* the u32 length prefix cannot hold it */
        b->oom = true;
        return;
    }
    pchie_bytes_put_u32be(b, (uint32_t)n);
    if (n > 0) pchie_bytes_put(b, data, n);
}

static bool seal_query(pchie_metacognate_system *s, const char *query, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_QUERY);
    put_lp_bytes(&b, query, strlen(query));
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_feed_vision(pchie_metacognate_system *s, int side, const pchie_iv_stream *st, pchie_err *err) {
    uint8_t d[32];
    pchie_iv_stream_digest(st, d);
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_FEED_VISION);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put(&b, d, 32);
    pchie_bytes_put_u64be(&b, (uint64_t)st->n);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_feed_tensor(pchie_metacognate_system *s, const char *source, const uint8_t digest[32], size_t n,
                             pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_FEED_TENSOR);
    pchie_bytes_put_lp(&b, source);
    pchie_bytes_put(&b, digest, 32);
    pchie_bytes_put_u64be(&b, (uint64_t)n);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_consult(pchie_metacognate_system *s, int side, const char *name, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_CONSULT);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_lp(&b, name);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_swap(pchie_metacognate_system *s, int side, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_SWAP);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_reading(pchie_metacognate_system *s, int side, const uint8_t digest[32], pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_READING);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put(&b, digest, 32);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_feed_text(pchie_metacognate_system *s, int side, const pchie_it_stream *st, pchie_err *err) {
    uint8_t d[32];
    pchie_it_stream_digest(st, d);
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_FEED_TEXT);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put(&b, d, 32);
    pchie_bytes_put_u64be(&b, (uint64_t)st->len);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_pillar_sample(pchie_metacognate_system *s, int side, int kind, const uint8_t sample_digest[32],
                               const uint8_t reading_digest[32], pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_PILLAR_SAMPLE);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_u8(&b, (uint8_t)kind);
    pchie_bytes_put_u64be(&b, s->swaps[side]); /* the swap state the sample was read under */
    pchie_bytes_put(&b, sample_digest, 32);
    pchie_bytes_put(&b, reading_digest, 32);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_answer(pchie_metacognate_system *s, const pchie_buf *answer, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_ANSWER);
    put_lp_bytes(&b, answer->data, answer->len);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

/* The hemisphere pack record: side-tagged, and carrying the verified identity (path,
 * stream digest, generation) so the sealed history states which pack sits where. */
static bool seal_feed_hemi(pchie_metacognate_system *s, int side, const char *source, const uint8_t digest[32],
                           uint64_t generation, uint64_t total_bytes, uint32_t tensors, int bits, uint64_t file_bytes,
                           pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_FEED_HEMI);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_lp(&b, source);
    pchie_bytes_put(&b, digest, 32);
    pchie_bytes_put_u64be(&b, generation);
    pchie_bytes_put_u64be(&b, total_bytes);
    pchie_bytes_put_u32be(&b, tensors);
    pchie_bytes_put_u32be(&b, (uint32_t)bits);
    pchie_bytes_put_u64be(&b, file_bytes);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

/* A pack was refused a seat by the seat policy: the refusal is part of the sealed history. */
static bool seal_seat_refused(pchie_metacognate_system *s, int seat, int required, int found, const char *pack_path,
                              pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_SEAT_REFUSED);
    pchie_bytes_put_u8(&b, (uint8_t)seat);
    pchie_bytes_put_u8(&b, (uint8_t)required);
    pchie_bytes_put_u8(&b, (uint8_t)found);
    pchie_bytes_put_lp(&b, pack_path ? pack_path : "");
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_load_pack(pchie_metacognate_system *s, int side, const char *pack_path, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_LOAD_PACK);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_lp(&b, pack_path);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

/* How a directed load ended: u8 side | u8 outcome (1 = bound, 0 = failed) | lp(pack path) |
 * identity digest[32] | u64be generation | u64be total bytes | u32be tensors | u32be bits |
 * u64be file bytes. The identity is the verified pack the switch tried to bind. */
static bool seal_load_pack_done_fields(pchie_metacognate_system *s, int side, const char *pack_path, bool bound,
                                       const uint8_t digest[32], uint64_t generation, uint64_t total_bytes,
                                       uint32_t tensors, int bits, uint64_t file_bytes, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_LOAD_PACK_DONE);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_u8(&b, bound ? 1 : 0);
    pchie_bytes_put_lp(&b, pack_path);
    pchie_bytes_put(&b, digest, 32);
    pchie_bytes_put_u64be(&b, generation);
    pchie_bytes_put_u64be(&b, total_bytes);
    pchie_bytes_put_u32be(&b, tensors);
    pchie_bytes_put_u32be(&b, (uint32_t)bits);
    pchie_bytes_put_u64be(&b, file_bytes);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_replace(pchie_metacognate_system *s, int side, const char *old_name, const char *new_name, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_REPLACE);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_lp(&b, old_name);
    pchie_bytes_put_lp(&b, new_name);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_birthmark(pchie_metacognate_system *s, const char *lineage_hash_hex, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_BIRTHMARK);
    put_lp_bytes(&b, lineage_hash_hex, strlen(lineage_hash_hex));
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

/* The state table's identity record: the machine's name, shape, initial state, its
 * stated sentinel count, and the digest of its cells, so the journal names the exact
 * machine the transitions that follow it ran on. */
static bool seal_state_table(pchie_metacognate_system *s, const pchie_state_table *t, pchie_err *err) {
    pchie_st_report rep;
    pchie_st_coverage(t, &rep);
    uint8_t d[32];
    pchie_st_digest(t, d);
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_STATE_TABLE);
    pchie_bytes_put_lp(&b, t->name ? t->name : "");
    pchie_bytes_put_u32be(&b, t->n_states);
    pchie_bytes_put_u32be(&b, t->n_symbols);
    pchie_bytes_put_u32be(&b, t->initial);
    pchie_bytes_put_u32be(&b, rep.sentinel_pairs);
    pchie_bytes_put(&b, d, 32);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_state_transition(pchie_metacognate_system *s, int side, uint32_t symbol, uint32_t from, uint32_t to,
                                  uint64_t step, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_STATE_TRANSITION);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_u32be(&b, symbol);
    pchie_bytes_put_u32be(&b, from);
    pchie_bytes_put_u32be(&b, to);
    pchie_bytes_put_u64be(&b, step);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

/* A hemisphere's emotion contribution: the side and the full 34-byte vector, sealed
 * before any of it is recorded into the pillar. The pillar journaling (kind, key,
 * value) has no room for the contributing side, so provenance lives in this record;
 * the 34 PROPOSE records that follow it are the recording itself. */
static bool seal_emotion_contrib(pchie_metacognate_system *s, int side, const uint8_t values[PCHIE_EMOTION_COUNT],
                                 pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_EMOTION_CONTRIB);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put(&b, values, PCHIE_EMOTION_COUNT);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

/* A mood-directed intervention: the side and the intent descriptor, and nothing
 * else. Sealing this record is the intervention's whole effect on the harness; it
 * touches no pillar and moves no emotion value. */
static bool seal_intervention(pchie_metacognate_system *s, int side, const char *intent, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_INTERVENTION);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_lp(&b, intent);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

/* ---- the system ---- */
bool pchie_metacognate_system_init(pchie_metacognate_system *s, pchie_rec_interpreter left, pchie_rec_interpreter right,
                           pchie_metacognate meta, pchie_err *err) {
    if (!left.ops || !left.ops->swap || !left.ops->interpret || !right.ops || !right.ops->swap ||
        !right.ops->interpret || !meta.ops || !meta.ops->compose) {
        if (err) pchie_err_set(err, "metacognate: interpreters need swap+interpret, the metacognate needs compose");
        return false;
    }
    memset(s, 0, sizeof *s);
    s->interp[PCHIE_IV_LEFT] = left;
    s->interp[PCHIE_IV_RIGHT] = right;
    s->metacognate = meta;
    pchie_chain_init_sha256(&s->journal);
    return true;
}

bool pchie_metacognate_system_feed_vision(pchie_metacognate_system *s, const pchie_iv_stream *left_stream,
                                  const pchie_iv_stream *right_stream, pchie_err *err) {
    if (!left_stream || !right_stream || left_stream->side != PCHIE_IV_LEFT || right_stream->side != PCHIE_IV_RIGHT) {
        if (err) pchie_err_set(err, "metacognate: vision streams must arrive uncrossed (left slot takes the left stream)");
        return false;
    }
    const pchie_iv_stream *streams[2] = {left_stream, right_stream};
    for (int side = 0; side < 2; ++side) {
        pchie_rec_feed *port = port_for(s, side, err);
        if (!port) return false;
        port->stream = streams[side]; /* bound to this side's stream, and no other */
        if (!seal_feed_vision(s, side, streams[side], err)) return false;
        s->fed[side] = true;
        ++s->feed_events;
    }
    return true;
}

bool pchie_metacognate_system_feed_tensor(pchie_metacognate_system *s, const char *source, const void *data, size_t n,
                                  pchie_err *err) {
    if (!source || (!data && n > 0)) {
        if (err) pchie_err_set(err, "metacognate: tensor feed needs a source tag and bytes");
        return false;
    }
    uint8_t d[32];
    pchie_sha256(data, n, d);
    if (!seal_feed_tensor(s, source, d, n, err)) return false;
    ++s->feed_events;
    return true;
}

bool pchie_metacognate_system_feed_text(pchie_metacognate_system *s, const pchie_it_stream *left_text,
                                const pchie_it_stream *right_text, pchie_err *err) {
    if (!left_text || !right_text || left_text->side != PCHIE_IV_LEFT || right_text->side != PCHIE_IV_RIGHT) {
        if (err) pchie_err_set(err, "metacognate: text streams must arrive uncrossed (left slot takes the left stream)");
        return false;
    }
    const pchie_it_stream *streams[2] = {left_text, right_text};
    for (int side = 0; side < 2; ++side) {
        pchie_rec_feed *port = port_for(s, side, err);
        if (!port) return false;
        /* The port holds its own copy of its side's characters, and no others. */
        pchie_it_stream_free(&port->text);
        pchie_it_stream_init(&port->text, side);
        if (streams[side]->len > 0) {
            port->text.bytes = malloc(streams[side]->len);
            if (!port->text.bytes) {
                if (err) pchie_err_set(err, "metacognate: out of memory binding text feed");
                return false;
            }
            memcpy(port->text.bytes, streams[side]->bytes, streams[side]->len);
            port->text.len = port->text.cap = streams[side]->len;
        }
        port->has_text = true;
        if (!seal_feed_text(s, side, streams[side], err)) return false;
        s->text_fed[side] = true;
        ++s->feed_events;
    }
    return true;
}

bool pchie_metacognate_system_rebuild_text(pchie_metacognate_system *s, pchie_buf *out, pchie_err *err) {
    if (!s->text_fed[PCHIE_IV_LEFT] || !s->text_fed[PCHIE_IV_RIGHT] || !s->feed[PCHIE_IV_LEFT] ||
        !s->feed[PCHIE_IV_RIGHT]) {
        if (err) pchie_err_set(err, "metacognate: text not fed to both hemispheres yet");
        return false;
    }
    const pchie_it_stream *l = &s->feed[PCHIE_IV_LEFT]->text, *r = &s->feed[PCHIE_IV_RIGHT]->text;
    const size_t total = l->len + r->len;
    if (!pchie_buf_reserve(out, out->len + total + 1)) {
        if (err) pchie_err_set(err, "metacognate: out of memory rebuilding text");
        return false;
    }
    uint8_t *tmp = malloc(total ? total : 1);
    if (!tmp) {
        if (err) pchie_err_set(err, "metacognate: out of memory rebuilding text");
        return false;
    }
    size_t n = 0;
    const bool ok = pchie_it_rebuild(l, r, tmp, &n, err) && pchie_buf_append(out, tmp, n);
    free(tmp);
    return ok;
}

/* The pack feed's sink: the harness counts what flowed past and hashes it, in
 * stream order; the reader verifies. The resulting body digest binds a
 * verification memo to the tensor bytes themselves, not only to the header
 * that describes them (B13 repair, Dec 11, 2026). */
typedef struct {
    uint64_t flowed;
    pchie_sha256_ctx hash;
} pack_hash_sink;
static bool pack_count_sink(void *vctx, uint32_t tensor, int part, uint64_t offset, const uint8_t *bytes, size_t len) {
    (void)tensor;
    (void)part;
    (void)offset;
    pack_hash_sink *ctx = vctx;
    if (len && !bytes) return false;
    if (len) pchie_sha256_update(&ctx->hash, bytes, len);
    ctx->flowed += len;
    return true;
}

/* Stream a pack through the reader and verify it end to end (generation chain and
 * byte counts). On success *out carries the verified identity and the journal digest
 * of the stream. Shared by the plain pack feed and the metacognate slot loader: one
 * feed interface for every slot in the harness. */
typedef struct {
    uint64_t generation, total_bytes, file_bytes;
    uint32_t tensors;
    int bits;
    uint8_t digest[32];
    uint8_t body_digest[32];
} pack_feed_result;

/* The journaled identity of a verified stream: SHA-256 over the pack's generation hash,
 * its byte total, and its bit width (20 bytes, big-endian). */
static void pack_identity_digest(uint64_t generation, uint64_t total_bytes, int bits, uint8_t out[32]) {
    uint8_t pre[20];
    for (int i = 0; i < 8; ++i) pre[i] = (uint8_t)(generation >> (56 - 8 * i));
    for (int i = 0; i < 8; ++i) pre[8 + i] = (uint8_t)(total_bytes >> (56 - 8 * i));
    const uint32_t b = (uint32_t)bits;
    for (int i = 0; i < 4; ++i) pre[16 + i] = (uint8_t)(b >> (24 - 8 * i));
    pchie_sha256(pre, sizeof pre, out);
}

static bool seal_load_pack_done(pchie_metacognate_system *s, int side, const char *pack_path, bool bound,
                                const pack_feed_result *r, pchie_err *err) {
    return seal_load_pack_done_fields(s, side, pack_path, bound, r->digest, r->generation, r->total_bytes, r->tensors,
                                      r->bits, r->file_bytes, err);
}

static bool stream_pack_verified(const char *pack_path, pack_feed_result *out, pchie_err *err) {
    pchie_nq2_pack *pack = NULL;
    if (!pchie_nq2_open(pack_path, &pack, err)) return false;
    uint64_t expected = 0;
    for (uint32_t i = 0; i < pchie_nq2_count(pack); ++i) {
        const pchie_nq2_tensor *t = pchie_nq2_tensor_at(pack, i);
        expected += t->cbytes + t->sbytes;
    }
    pack_hash_sink sink;
    sink.flowed = 0;
    pchie_sha256_init(&sink.hash);
    pchie_nq2_receipt receipt;
    const bool ok = pchie_nq2_stream_all(pack, pack_count_sink, &sink, NULL, NULL, &receipt, err);
    const bool verified = ok && receipt.generation_ok && receipt.total_bytes == expected && sink.flowed == expected;
    if (ok && !verified && err)
        pchie_err_set(err, "metacognate: pack stream failed verification (generation or byte count)");
    if (!verified) {
        pchie_nq2_close(pack);
        return false;
    }
    out->generation = receipt.generation_recomputed;
    out->total_bytes = receipt.total_bytes;
    out->tensors = pchie_nq2_count(pack);
    out->bits = pchie_nq2_bits(pack);
    out->file_bytes = pchie_nq2_file_bytes(pack);
    pack_identity_digest(out->generation, out->total_bytes, out->bits, out->digest);
    pchie_sha256_final(&sink.hash, out->body_digest);
    pchie_nq2_close(pack);
    return true;
}

/* ---- verify once, seat many ---- */
bool pchie_pack_file_stamp(const char *path, uint64_t *bytes, uint64_t *mtime_ns) {
    if (!path || !bytes || !mtime_ns) return false;
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fa)) return false;
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    *bytes = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    /* FILETIME counts 100 ns ticks since 1601; the memo keeps nanoseconds since 1970. */
    const uint64_t ticks = ((uint64_t)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime;
    const uint64_t epoch = 116444736000000000ull;
    *mtime_ns = ticks >= epoch ? (ticks - epoch) * 100u : 0;
#else
    struct stat st;
    if (stat(path, &st) != 0) return false;
    *bytes = (uint64_t)st.st_size;
    *mtime_ns = (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec;
#endif
    return true;
}

/* The content check behind every reuse (code review H1, Dec 7, 2026). Size and modification
 * time only say the file was probably not rewritten; this reads the pack's header again and
 * requires the identity it carries to be the identity that was verified: the same generation
 * hash (which the full stream proved covers every tensor byte), the same bit width, tensor
 * count, tensor byte total and file size, and an identity digest recomputed from those that
 * equals the memo's. A pack whose bytes changed keeps none of that unless its header was
 * forged to match, and that header would then fail the next full verification. */
static bool memo_matches_pack(const pchie_pack_verify_memo *m, const char *path, const char **why) {
    pchie_nq2_pack *pack = NULL;
    pchie_err e;
    pchie_err_clear(&e);
    if (!pchie_nq2_open(path, &pack, &e)) {
        *why = "its header no longer reads as a .nq2 pack";
        return false;
    }
    uint64_t tensor_bytes = 0;
    for (uint32_t i = 0; i < pchie_nq2_count(pack); ++i) {
        const pchie_nq2_tensor *t = pchie_nq2_tensor_at(pack, i);
        tensor_bytes += t->cbytes + t->sbytes;
    }
    const bool same = pchie_nq2_generation(pack) == m->generation && pchie_nq2_bits(pack) == m->bits &&
                      pchie_nq2_count(pack) == m->tensors && tensor_bytes == m->total_bytes &&
                      pchie_nq2_file_bytes(pack) == m->file_bytes;
    pchie_nq2_close(pack);
    if (!same) {
        *why = "its header names a different pack (generation, width, tensors or bytes)";
        return false;
    }
    uint8_t d[32];
    pack_identity_digest(m->generation, m->total_bytes, m->bits, d);
    if (memcmp(d, m->digest, 32) != 0) {
        *why = "the recorded identity digest does not match the pack's header";
        return false;
    }
    return true;
}
void pchie_metacognate_system_reuse_verification(pchie_metacognate_system *s, bool on) {
    if (!s) return;
    s->reuse_verification = on;
    if (!on) memset(&s->verify_memo, 0, sizeof s->verify_memo);
}
const pchie_pack_verify_memo *pchie_metacognate_system_verify_memo(const pchie_metacognate_system *s) {
    return s && s->verify_memo.valid ? &s->verify_memo : NULL;
}
bool pchie_metacognate_system_trust_verified(pchie_metacognate_system *s, const pchie_pack_verify_memo *m, pchie_err *err) {
    uint64_t sz = 0, mt = 0;
    if (!s || !m || !m->valid) {
        if (err) pchie_err_set(err, "metacognate: no verification to trust");
        return false;
    }
    if (!pchie_pack_file_stamp(m->path, &sz, &mt) || sz != m->file_bytes || mt != m->mtime_ns) {
        if (err) pchie_err_set(err, "metacognate: %s changed since it was verified (size or modification time), so it is streamed again", m->path);
        return false;
    }
    const char *why = NULL;
    if (!memo_matches_pack(m, m->path, &why)) {
        if (err) pchie_err_set(err, "metacognate: %s is not the pack that was verified (%s), so it is streamed again", m->path, why);
        return false;
    }
    /* The trust boundary (B13 repair, Dec 11, 2026): a verification handed in
     * from an earlier sitting is not granted on the header alone. The pack is
     * streamed again here and every field the memo claims, including the
     * digest of the tensor body itself, must be re-derived from the file as
     * it stands. A body replaced under a preserved header fails this even
     * when its size, stamp and header identity were all restored. */
    pack_feed_result r;
    pchie_err stream_err;
    pchie_err_clear(&stream_err);
    if (!stream_pack_verified(m->path, &r, &stream_err)) {
        if (err)
            pchie_err_set(err, "metacognate: %s failed body verification (%s), so it is streamed again", m->path,
                          stream_err.msg[0] ? stream_err.msg : "the stream did not verify");
        return false;
    }
    if (r.generation != m->generation || r.total_bytes != m->total_bytes || r.file_bytes != m->file_bytes ||
        r.tensors != m->tensors || r.bits != m->bits || memcmp(r.body_digest, m->body_digest, 32) != 0) {
        if (err)
            pchie_err_set(err, "metacognate: %s is not the pack that was verified (its body does not match the recorded body digest), so it is streamed again",
                          m->path);
        return false;
    }
    s->verify_memo = *m;
    s->verify_memo.how = 2;
    s->reuse_verification = true;
    return true;
}
static bool seal_verify_reused(pchie_metacognate_system *s, int seat, const pchie_pack_verify_memo *m, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_VERIFY_REUSED);
    pchie_bytes_put_u8(&b, (uint8_t)seat);
    pchie_bytes_put_u8(&b, (uint8_t)m->how);
    pchie_bytes_put_u64be(&b, m->file_bytes);
    /* No modification time: a clock reading is not part of what was verified, and sealing
     * it would make the journal depend on when the file was saved (code review M2). */
    pchie_bytes_put(&b, m->digest, 32);
    pchie_bytes_put_lp(&b, m->path);
    pchie_bytes_put_lp(&b, m->where);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}
bool pchie_metacognate_system_note_shared_reading(pchie_metacognate_system *s, int from, int to, const uint8_t digest[32],
                                                  const char *why, pchie_err *err) {
    if (!s || !digest || (from != PCHIE_IV_LEFT && from != PCHIE_IV_RIGHT) || (to != PCHIE_IV_LEFT && to != PCHIE_IV_RIGHT) || from == to) {
        if (err) pchie_err_set(err, "metacognate: a shared reading needs two different hemispheres and a digest");
        return false;
    }
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_READING_SHARED);
    pchie_bytes_put_u8(&b, (uint8_t)from);
    pchie_bytes_put_u8(&b, (uint8_t)to);
    pchie_bytes_put(&b, digest, 32);
    pchie_bytes_put_lp(&b, why ? why : "");
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}
bool pchie_metacognate_system_note_unverified_link(pchie_metacognate_system *s, uint64_t prev_sitting,
                                                   const uint8_t claimed_head[32], const char *why, pchie_err *err) {
    if (!s || !claimed_head) {
        if (err) pchie_err_set(err, "metacognate: an unverified link needs a system and the claimed head");
        return false;
    }
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_META_EV_LINK_UNVERIFIED);
    pchie_bytes_put_u64be(&b, prev_sitting);
    pchie_bytes_put(&b, claimed_head, 32);
    pchie_bytes_put_lp(&b, why ? why : "");
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}
/* A seat's verified identity: the memo when reuse is on and the file is unchanged
 * (journaled as reused), otherwise a full stream, which then becomes the memo. */
static bool verified_for_seat(pchie_metacognate_system *s, int seat, const char *pack_path, pack_feed_result *r, pchie_err *err) {
    uint64_t sz = 0, mt = 0;
    const bool stamped = pchie_pack_file_stamp(pack_path, &sz, &mt);
    pchie_pack_verify_memo *m = &s->verify_memo;
    const char *why = NULL;
    if (s->reuse_verification && m->valid && stamped && !strcmp(m->path, pack_path) && m->file_bytes == sz &&
        m->mtime_ns == mt && memo_matches_pack(m, pack_path, &why)) {
        r->generation = m->generation;
        r->total_bytes = m->total_bytes;
        r->file_bytes = m->file_bytes;
        r->tensors = m->tensors;
        r->bits = m->bits;
        memcpy(r->digest, m->digest, 32);
        memcpy(r->body_digest, m->body_digest, 32);
        return seal_verify_reused(s, seat, m, err);
    }
    if (!stream_pack_verified(pack_path, r, err)) return false;
    if (s->reuse_verification && stamped && r->file_bytes == sz && strlen(pack_path) < sizeof m->path) {
        memset(m, 0, sizeof *m);
        m->valid = true;
        m->how = 1;
        snprintf(m->path, sizeof m->path, "%s", pack_path);
        m->file_bytes = sz;
        m->mtime_ns = mt;
        m->generation = r->generation;
        m->total_bytes = r->total_bytes;
        m->tensors = r->tensors;
        m->bits = r->bits;
        memcpy(m->digest, r->digest, 32);
        memcpy(m->body_digest, r->body_digest, 32);
        snprintf(m->where, sizeof m->where, "streamed and verified earlier in this sitting, by the %s seat",
                 seat == PCHIE_SEAT_LEFT ? "left hemisphere" : seat == PCHIE_SEAT_RIGHT ? "right hemisphere" : "metacognate");
    }
    return true;
}

/* The seat guard (see pchie_metacognate_system_check_seat_pack in metacognate.h): reads only
 * the pack header, so it is cheap and runs before anything is streamed or bound. */
int pchie_metacognate_system_check_seat_pack(pchie_metacognate_system *s, int seat, const char *pack_path, pchie_err *err) {
    if (!s || !pack_path || seat < PCHIE_SEAT_LEFT || seat > PCHIE_SEAT_METACOGNATE) {
        if (err) pchie_err_set(err, "metacognate: seat check needs a seat (left, right or metacognate) and a pack path");
        return PCHIE_SEAT_ERR_BAD_SEAT;
    }
    if (s->required_pack_bits == 0) return PCHIE_SEAT_OK;
    const char *seat_name = seat == PCHIE_SEAT_LEFT ? "left hemisphere" : seat == PCHIE_SEAT_RIGHT ? "right hemisphere" : "metacognate";
    pchie_nq2_pack *pack = NULL;
    pchie_err open_err;
    pchie_err_clear(&open_err);
    if (!pchie_nq2_open(pack_path, &pack, &open_err)) {
        if (err) pchie_err_set(err, "metacognate: the %s seat could not read %s as a .nq2 pack, so it is refused", seat_name, pack_path);
        seal_seat_refused(s, seat, s->required_pack_bits, 0, pack_path, NULL);
        return PCHIE_SEAT_ERR_UNREADABLE;
    }
    const int bits = pchie_nq2_bits(pack);
    pchie_nq2_close(pack);
    if (bits == s->required_pack_bits) return PCHIE_SEAT_OK;
    if (err)
        pchie_err_set(err, "metacognate: the %s seat takes U%d packs only, and %s is a U%d pack", seat_name,
                      s->required_pack_bits, pack_path, bits);
    seal_seat_refused(s, seat, s->required_pack_bits, bits, pack_path, NULL);
    return PCHIE_SEAT_ERR_WIDTH;
}
bool pchie_metacognate_system_require_pack_bits(pchie_metacognate_system *s, int bits, pchie_err *err) {
    if (!s || (bits != 0 && bits != 4 && bits != 6 && bits != 8)) {
        if (err) pchie_err_set(err, "metacognate: a required pack width is 4, 6, 8, or 0 for any");
        return false;
    }
    s->required_pack_bits = bits;
    return true;
}

bool pchie_metacognate_system_feed_pack(pchie_metacognate_system *s, const char *pack_path, pchie_err *err) {
    pack_feed_result r;
    if (!stream_pack_verified(pack_path, &r, err)) return false;
    if (!seal_feed_tensor(s, pack_path, r.digest, (size_t)r.total_bytes, err)) return false;
    ++s->feed_events;
    return true;
}

bool pchie_metacognate_system_load_metacognate_pack(pchie_metacognate_system *s, const char *pack_path, pchie_err *err) {
    if (pchie_metacognate_system_check_seat_pack(s, PCHIE_SEAT_METACOGNATE, pack_path, err) != PCHIE_SEAT_OK) return false;
    pack_feed_result r;
    if (!verified_for_seat(s, PCHIE_SEAT_METACOGNATE, pack_path, &r, err)) return false;
    if (!seal_feed_tensor(s, pack_path, r.digest, (size_t)r.total_bytes, err)) return false;
    ++s->feed_events;
    /* The child takes its seat: the slot now carries the pack's verified identity. */
    s->metacognate_pack.generation = r.generation;
    s->metacognate_pack.total_bytes = r.total_bytes;
    s->metacognate_pack.file_bytes = r.file_bytes;
    s->metacognate_pack.tensors = r.tensors;
    s->metacognate_pack.bits = r.bits;
    s->metacognate_pack.loaded = true;
    return true;
}

const pchie_metacognate_pack_identity *pchie_metacognate_system_metacognate_pack(const pchie_metacognate_system *s) { return &s->metacognate_pack; }

static bool bad_side(int side) { return side != PCHIE_IV_LEFT && side != PCHIE_IV_RIGHT; }

bool pchie_metacognate_system_load_hemisphere_pack(pchie_metacognate_system *s, int side, const char *pack_path, pchie_err *err) {
    if (bad_side(side)) {
        if (err) pchie_err_set(err, "metacognate: bad hemisphere side");
        return false;
    }
    if (!pack_path) {
        if (err) pchie_err_set(err, "metacognate: hemisphere pack load needs a pack path");
        return false;
    }
    if (pchie_metacognate_system_check_seat_pack(s, side, pack_path, err) != PCHIE_SEAT_OK) return false;
    pack_feed_result r;
    if (!verified_for_seat(s, side, pack_path, &r, err)) return false;
    if (!seal_feed_hemi(s, side, pack_path, r.digest, r.generation, r.total_bytes, r.tensors, r.bits, r.file_bytes, err))
        return false;
    ++s->feed_events;
    /* The seat is recorded only after the feed is sealed: this hemisphere, this pack. */
    s->hemi_pack[side].generation = r.generation;
    s->hemi_pack[side].total_bytes = r.total_bytes;
    s->hemi_pack[side].file_bytes = r.file_bytes;
    s->hemi_pack[side].tensors = r.tensors;
    s->hemi_pack[side].bits = r.bits;
    s->hemi_pack[side].loaded = true;
    return true;
}

const pchie_metacognate_pack_identity *pchie_metacognate_system_hemisphere_pack(const pchie_metacognate_system *s, int side) {
    if (bad_side(side)) return NULL;
    return &s->hemi_pack[side];
}

bool pchie_metacognate_system_switch_hemisphere_pack(pchie_metacognate_system *s, int side, const char *pack_path, pchie_err *err) {
    if (bad_side(side)) {
        if (err) pchie_err_set(err, "metacognate: bad hemisphere side");
        return false;
    }
    if (!pack_path) {
        if (err) pchie_err_set(err, "metacognate: directed pack load needs a pack path");
        return false;
    }
    pchie_rec_interpreter *it = &s->interp[side];
    if (!it->ops->load_pack) {
        if (err) pchie_err_set(err, "metacognate: this interpreter does not take directed pack loads");
        return false;
    }
    if (pchie_metacognate_system_check_seat_pack(s, side, pack_path, err) != PCHIE_SEAT_OK) return false;
    /* The same order as load_hemisphere_pack: verify the pack first (the whole stream, or a
     * reuse whose content check passed), and only then seal and bind. A pack that does not
     * verify is refused before the journal or the interpreter is touched. */
    pack_feed_result r;
    if (!verified_for_seat(s, side, pack_path, &r, err)) return false;
    /* The direction is sealed before the adapter is invoked (the same order as a
     * consultation, which is sealed before interpret runs). */
    if (!seal_load_pack(s, side, pack_path, err)) return false;
    pchie_err load_err;
    pchie_err_clear(&load_err);
    const bool bound = it->ops->load_pack(it->self, pack_path, &load_err);
    /* The outcome is sealed too, success or failure, so a replay can tell a completed
     * switch from a failed one. */
    if (!seal_load_pack_done(s, side, pack_path, bound, &r, err)) {
        /* The adapter acted but the journal could not say how it ended: the harness no
         * longer knows what this side holds, so it records nothing rather than a guess. */
        memset(&s->hemi_pack[side], 0, sizeof s->hemi_pack[side]);
        return false;
    }
    if (!bound) {
        /* The adapter refused or failed. Its contract is to keep the pack it had, so the
         * side's recorded identity stays as it was. */
        if (err) *err = load_err;
        return false;
    }
    /* Only a bound and sealed switch changes the side's recorded identity. */
    s->hemi_pack[side].generation = r.generation;
    s->hemi_pack[side].total_bytes = r.total_bytes;
    s->hemi_pack[side].file_bytes = r.file_bytes;
    s->hemi_pack[side].tensors = r.tensors;
    s->hemi_pack[side].bits = r.bits;
    s->hemi_pack[side].loaded = true;
    return true;
}

bool pchie_metacognate_system_replace_interpreter(pchie_metacognate_system *s, int side, pchie_rec_interpreter new_interp,
                                          pchie_err *err) {
    if (bad_side(side)) {
        if (err) pchie_err_set(err, "metacognate: bad hemisphere side");
        return false;
    }
    if (!new_interp.ops || !new_interp.ops->swap || !new_interp.ops->interpret) {
        if (err) pchie_err_set(err, "metacognate: a replacement interpreter needs swap+interpret");
        return false;
    }
    pchie_rec_interpreter *slot = &s->interp[side];
    const char *old_name = (slot->ops && slot->ops->name) ? slot->ops->name(slot->self) : "";
    const char *new_name = new_interp.ops->name ? new_interp.ops->name(new_interp.self) : "";
    /* Seal first, mutate second: the exchange is in the chain before anything moves,
     * so the journal that persists through the replacement also accounts for it. */
    if (!seal_replace(s, side, old_name ? old_name : "", new_name ? new_name : "", err)) return false;
    if (slot->ops && slot->ops->destroy) slot->ops->destroy(slot->self);
    *slot = new_interp;
    /* The new interpreter's pack is unknown to the harness until a load names it. */
    memset(&s->hemi_pack[side], 0, sizeof s->hemi_pack[side]);
    return true;
}

bool pchie_metacognate_system_seal_birthmark(pchie_metacognate_system *sys, const char *lineage_hash_hex) {
    if (!sys || !lineage_hash_hex) return false;
    /* The mark is a SHA-256 digest in hex: exactly 64 hex characters. Anything else is
     * refused before the journal is touched, so a malformed mark leaves no trace. */
    if (strlen(lineage_hash_hex) != 64) return false;
    for (int i = 0; i < 64; ++i) {
        const char c = lineage_hash_hex[i];
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex) return false;
    }
    return seal_birthmark(sys, lineage_hash_hex, NULL);
}

void pchie_metacognate_system_attach_pillars(pchie_metacognate_system *s, pchie_pillars *pp) {
    s->pillars = pp;
    if (pp) pchie_pillars_bind_journal(pp, &s->journal);
}

bool pchie_metacognate_system_sample_pillar(pchie_metacognate_system *s, int side, pchie_pillar_kind kind, size_t max_entries,
                                    pchie_rec_reading *out, pchie_err *err) {
    if (!s->pillars) {
        if (err) pchie_err_set(err, "metacognate: no pillars attached (the self is not home)");
        return false;
    }
    if (side != PCHIE_IV_LEFT && side != PCHIE_IV_RIGHT) {
        if (err) pchie_err_set(err, "metacognate: bad hemisphere side");
        return false;
    }
    pchie_rec_interpreter *it = &s->interp[side];
    if (!it->ops->interpret_sample) {
        if (err) pchie_err_set(err, "metacognate: this interpreter does not take pillar samples");
        return false;
    }
    /* The metacognate extracts the sample. Only these bytes cross to the hemisphere. */
    pchie_buf sample;
    pchie_buf_init(&sample);
    bool ok = pchie_pillars_sample(s->pillars, kind, max_entries, &sample, err);
    uint8_t sample_digest[32];
    if (ok) pchie_sha256(sample.data, sample.len, sample_digest);
    /* The hemisphere swaps, then interprets the sample it was handed. */
    if (ok) ok = it->ops->swap(it->self, err);
    if (ok) {
        ++s->swaps[side];
        ok = seal_swap(s, side, err);
    }
    if (ok) ok = it->ops->interpret_sample(it->self, (int)kind, sample.data, sample.len, out, err);
    if (ok) ok = seal_pillar_sample(s, side, (int)kind, sample_digest, out->digest, err);
    pchie_buf_free(&sample);
    return ok;
}

bool pchie_metacognate_system_update_emotion(pchie_metacognate_system *s, const uint8_t values[PCHIE_EMOTION_COUNT],
                                     pchie_err *err) {
    if (!s->pillars) {
        if (err) pchie_err_set(err, "metacognate: no pillars attached (the self is not home)");
        return false;
    }
    if (!values) {
        if (err) pchie_err_set(err, "metacognate: emotion update needs a full 34-category vector");
        return false;
    }
    /* Every category, in vocabulary order, through the typed pillar API: the write is
     * 34 ordinary pillar proposals, each sealed by the bound journal as it lands. */
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i)
        if (!pchie_pillars_emotion_set(s->pillars, pchie_pillars_emotion_name((size_t)i), values[i], err))
            return false;
    return true;
}

/* The integrated emotion vector, read from the top-level emotion pillar. Shared by
 * the metacognate's own read and the hemisphere-facing read of the exception: there
 * is one integrated record, and every reader of it reads the same bytes. */
static bool read_emotion_vector(pchie_pillars *pp, uint8_t out[PCHIE_EMOTION_COUNT]) {
    if (!pp || !out) return false;
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
        uint8_t v = 0;
        /* An unset category is an intensity of 0, not an error: the vector is the
         * whole state, and most of it is quiet most of the time. A stored value the
         * typed read refuses (unparseable, out of range) also reads as 0 here; the
         * single-category typed API is where that refusal is stated precisely. */
        if (pchie_pillars_emotion_get(pp, pchie_pillars_emotion_name((size_t)i), &v)) out[i] = v;
        else out[i] = 0;
    }
    return true;
}

bool pchie_metacognate_system_emotion(const pchie_metacognate_system *s, uint8_t out[PCHIE_EMOTION_COUNT]) {
    if (!s || !s->pillars || !out) return false;
    return read_emotion_vector(s->pillars, out);
}

/* The recording half of the exception, shared by the public entry point and the
 * consultation path: seal the contribution (side + vector) FIRST, then write the
 * vector through the typed pillar API, so the journal states who felt this before
 * the record of the self changes, and each category lands as an ordinary sealed
 * pillar proposal. */
static bool record_emotion_contribution(pchie_metacognate_system *s, int side, const uint8_t values[PCHIE_EMOTION_COUNT],
                                        pchie_err *err) {
    if (!seal_emotion_contrib(s, side, values, err)) return false;
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i)
        if (!pchie_pillars_emotion_set(s->pillars, pchie_pillars_emotion_name((size_t)i), values[i], err))
            return false;
    return true;
}

bool pchie_metacognate_system_contribute_emotion(pchie_metacognate_system *s, int side,
                                         const uint8_t values[PCHIE_EMOTION_COUNT], pchie_err *err) {
    if (bad_side(side)) {
        if (err) pchie_err_set(err, "metacognate: bad hemisphere side");
        return false;
    }
    if (!s->pillars) {
        if (err) pchie_err_set(err, "metacognate: no pillars attached (the self is not home)");
        return false;
    }
    if (!values) {
        if (err) pchie_err_set(err, "metacognate: an emotion contribution needs a full 34-category vector");
        return false;
    }
    return record_emotion_contribution(s, side, values, err);
}

bool pchie_metacognate_system_hemisphere_emotion(const pchie_metacognate_system *s, int side,
                                         uint8_t out[PCHIE_EMOTION_COUNT]) {
    if (!s || bad_side(side) || !s->pillars || !out) return false;
    /* Read-only, by construction: the vector is copied out of the one integrated
     * record. There is no path from this side of the API back into the file. */
    return read_emotion_vector(s->pillars, out);
}

bool pchie_metacognate_system_verify_emotion_mood(pchie_metacognate_system *s, const char *dir,
                                          uint8_t emotion_out[PCHIE_EMOTION_COUNT], pchie_buf *mood_out,
                                          pchie_err *err) {
    if (!s->pillars) {
        if (err) pchie_err_set(err, "metacognate: no pillars attached (the self is not home)");
        return false;
    }
    if (!dir || !emotion_out || !mood_out) {
        if (err) pchie_err_set(err, "metacognate: emotion verification needs a directory and both outputs");
        return false;
    }
    /* Integrity first: the persisted top-level emotion record must be the state the
     * harness holds (fail-closed parse, canonical digest equality). Only a verified
     * record is presented, and it is presented as a PAIR: the welled-up emotion
     * vector and the metacognate's current mood entries, side by side, for the
     * interpretation step. No congruence between the two is computed or implied:
     * verification means the record is intact and the pair is whole, never that the
     * mood fits the emotion... that judgment is the model's, not the harness's. */
    if (!pchie_pillars_emotion_file_verify(s->pillars, dir, err)) return false;
    if (!read_emotion_vector(s->pillars, emotion_out)) return false;
    return pchie_pillars_sample(s->pillars, PCHIE_PILLAR_MOOD, (size_t)-1, mood_out, err);
}

bool pchie_metacognate_system_intervene(pchie_metacognate_system *s, int side, const char *intent, pchie_err *err) {
    if (bad_side(side)) {
        if (err) pchie_err_set(err, "metacognate: bad hemisphere side");
        return false;
    }
    if (!s->pillars) {
        if (err) pchie_err_set(err, "metacognate: no pillars attached (the self is not home)");
        return false;
    }
    if (!intent || strlen(intent) > PCHIE_META_INTERVENTION_INTENT_MAX) {
        if (err)
            pchie_err_set(err, "metacognate: an intervention needs an intent descriptor of at most %d bytes",
                          PCHIE_META_INTERVENTION_INTENT_MAX);
        return false;
    }
    /* The seal is the whole act. Nothing is written to the emotion file, no emotion
     * value is read or moved: what wells up next changes only when the hemisphere's
     * next contribution arrives through the contribution path. */
    return seal_intervention(s, side, intent, err);
}

bool pchie_metacognate_system_attach_state_table(pchie_metacognate_system *s, pchie_state_table *t, pchie_err *err) {
    if (!t) {
        s->state_table = NULL; /* detach: no transition is proposed, so nothing is sealed */
        return true;
    }
    if (!t->cells) {
        if (err) pchie_err_set(err, "metacognate: cannot attach an unbuilt state table");
        return false;
    }
    /* The identity is sealed before the table takes its seat: a failed seal leaves
     * the previous attachment (or none) in place. */
    if (!seal_state_table(s, t, err)) return false;
    s->state_table = t;
    return true;
}

const pchie_state_table *pchie_metacognate_system_state_table(const pchie_metacognate_system *s) { return s->state_table; }

bool pchie_metacognate_system_state_propose(pchie_metacognate_system *s, int side, uint32_t symbol, uint32_t *to_out,
                                    pchie_err *err) {
    if (bad_side(side)) {
        if (err) pchie_err_set(err, "metacognate: bad hemisphere side");
        return false;
    }
    pchie_state_table *t = s->state_table;
    if (!t) {
        if (err) pchie_err_set(err, "metacognate: no state table attached (exact state is not home)");
        return false;
    }
    /* Fail closed, cleanly, before the journal is touched: the proposal is validated
     * against the table first, so a symbol the machine cannot answer for (out of
     * range, or a SENTINEL cell) refuses with state and journal exactly as they were,
     * the same refusal semantics as an unverified pack feed or a malformed birthmark. */
    const uint32_t from = pchie_st_state(t);
    const uint32_t to = pchie_st_peek(t, from, symbol);
    if (to == PCHIE_ST_SENTINEL) {
        if (err) {
            if (symbol >= t->n_symbols)
                pchie_err_set(err, "metacognate: proposed symbol %u is not a symbol of the state table", symbol);
            else
                pchie_err_set(err, "metacognate: the state table has no transition from state %u on symbol %u; "
                                   "the proposal fails closed",
                              from, symbol);
        }
        return false;
    }
    /* Seal first, mutate second (the replacement discipline): the transition is in
     * the chain before the state moves. The step below re-checks the same cell the
     * peek just validated, on the coordinator thread, so it cannot fail here. */
    if (!seal_state_transition(s, side, symbol, from, to, pchie_st_steps(t) + 1, err)) return false;
    uint32_t stepped_to = 0;
    if (!pchie_st_step(t, symbol, NULL, &stepped_to, err)) return false; /* unreachable: validated above */
    if (to_out) *to_out = stepped_to;
    return true;
}

bool pchie_metacognate_system_answer(pchie_metacognate_system *s, const char *query, pchie_buf *answer, pchie_err *err) {
    if (!query || !answer) {
        if (err) pchie_err_set(err, "metacognate: answer needs a query and an answer buffer");
        return false;
    }
    if (!s->fed[PCHIE_IV_LEFT] || !s->fed[PCHIE_IV_RIGHT]) {
        if (err) pchie_err_set(err, "metacognate: vision not fed to both hemispheres yet");
        return false;
    }
    answer->len = 0;
    if (!seal_query(s, query, err)) return false;

    pchie_rec_reading readings[2];
    pchie_rec_reading_init(&readings[PCHIE_IV_LEFT]);
    pchie_rec_reading_init(&readings[PCHIE_IV_RIGHT]);
    bool ok = true;
    for (int side = 0; side < 2 && ok; ++side) {
        pchie_rec_interpreter *it = &s->interp[side];
        const char *name = it->ops->name ? it->ops->name(it->self) : "";
        /* Consultation: the metacognate asks this hemisphere. The swap runs exactly once,
         * then the hemisphere interprets its own stream through its own port. */
        ok = seal_consult(s, side, name ? name : "", err);
        if (ok) ok = it->ops->swap(it->self, err);
        if (ok) {
            ++s->swaps[side];
            ok = seal_swap(s, side, err);
        }
        if (ok) ok = it->ops->interpret(it->self, s->feed[side], &readings[side], err);
        if (ok) {
            ++s->consultations[side];
            ok = seal_reading(s, side, readings[side].digest, err);
        }
        /* The EMOTION EXCEPTION in the flow: a reading that carries this side's
         * emotion vector is recorded as its contribution, under its own provenance,
         * before the readings meet at compose. A hemisphere that reports emotion to
         * a system with no self attached has reported into a void; the answer is
         * refused rather than let the report vanish unrecorded. */
        if (ok && readings[side].has_emotion) {
            if (!s->pillars) {
                if (err)
                    pchie_err_set(err, "metacognate: a hemisphere reported emotion but no pillars are attached "
                                       "(the self is not home)");
                ok = false;
            } else {
                ok = record_emotion_contribution(s, side, readings[side].emotion, err);
            }
        }
    }
    /* The two readings meet here, at the metacognate, for the first time: this is the
     * only place the full picture can be reconstructed. */
    if (ok) ok = s->metacognate.ops->compose(s->metacognate.self, query, &readings[PCHIE_IV_LEFT], &readings[PCHIE_IV_RIGHT],
                                        answer, err);
    if (ok) ok = seal_answer(s, answer, err);
    pchie_rec_reading_free(&readings[PCHIE_IV_LEFT]);
    pchie_rec_reading_free(&readings[PCHIE_IV_RIGHT]);
    return ok;
}

void pchie_metacognate_system_journal_head(const pchie_metacognate_system *s, uint8_t out[32]) {
    pchie_chain_head(&s->journal, out);
}

size_t pchie_metacognate_system_journal_length(const pchie_metacognate_system *s) { return pchie_chain_length(&s->journal); }

void pchie_metacognate_system_destroy(pchie_metacognate_system *s) {
    for (int side = 0; side < 2; ++side) {
        if (s->interp[side].ops && s->interp[side].ops->destroy) s->interp[side].ops->destroy(s->interp[side].self);
        if (s->feed[side]) {
            pchie_it_stream_free(&s->feed[side]->text);
            free(s->feed[side]);
            s->feed[side] = NULL;
        }
    }
    if (s->metacognate.ops && s->metacognate.ops->destroy) s->metacognate.ops->destroy(s->metacognate.self);
    pchie_chain_destroy(&s->journal);
}
