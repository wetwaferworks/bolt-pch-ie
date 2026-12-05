/* Bolt PCHIE (C port) - the model recombinant feeding system. See recombinant.h for the
 * design and the independent-feed invariant. The flow is deliberately linear and sealed
 * step by step: nothing is answered that was not journaled first.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/recombinant.h"
#include "pchie_c/sha256.h"
#include <stdlib.h>
#include <string.h>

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
static pchie_rec_feed *port_for(pchie_rec_system *s, int side, pchie_err *err) {
    if (s->feed[side]) return s->feed[side];
    pchie_rec_feed *port = calloc(1, sizeof *port);
    if (!port) {
        if (err) pchie_err_set(err, "recombinant: out of memory binding feed port");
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
static bool seal(pchie_rec_system *s, pchie_bytebuf *payload, pchie_err *err) {
    if (payload->oom) {
        if (err) pchie_err_set(err, "recombinant: out of memory building journal record");
        return false;
    }
    pchie_chain_record r;
    r.kind = PCHIE_REC_CUSTOM;
    r.payload = payload->p;
    r.payload_len = payload->n;
    const char *cerr = NULL;
    if (!pchie_chain_append(&s->journal, &r, &cerr)) {
        if (err) pchie_err_set(err, "recombinant: journal append failed: %s", cerr ? cerr : "unknown");
        return false;
    }
    return true;
}

static void put_lp_bytes(pchie_bytebuf *b, const void *data, size_t n) {
    pchie_bytes_put_u32be(b, (uint32_t)n);
    if (n > 0) pchie_bytes_put(b, data, n);
}

static bool seal_query(pchie_rec_system *s, const char *query, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_QUERY);
    put_lp_bytes(&b, query, strlen(query));
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_feed_vision(pchie_rec_system *s, int side, const pchie_iv_stream *st, pchie_err *err) {
    uint8_t d[32];
    pchie_iv_stream_digest(st, d);
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_FEED_VISION);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put(&b, d, 32);
    pchie_bytes_put_u64be(&b, (uint64_t)st->n);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_feed_tensor(pchie_rec_system *s, const char *source, const uint8_t digest[32], size_t n,
                             pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_FEED_TENSOR);
    pchie_bytes_put_lp(&b, source);
    pchie_bytes_put(&b, digest, 32);
    pchie_bytes_put_u64be(&b, (uint64_t)n);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_consult(pchie_rec_system *s, int side, const char *name, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_CONSULT);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_lp(&b, name);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_swap(pchie_rec_system *s, int side, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_SWAP);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_reading(pchie_rec_system *s, int side, const uint8_t digest[32], pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_READING);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put(&b, digest, 32);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_feed_text(pchie_rec_system *s, int side, const pchie_it_stream *st, pchie_err *err) {
    uint8_t d[32];
    pchie_it_stream_digest(st, d);
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_FEED_TEXT);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put(&b, d, 32);
    pchie_bytes_put_u64be(&b, (uint64_t)st->len);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_pillar_sample(pchie_rec_system *s, int side, int kind, const uint8_t sample_digest[32],
                               const uint8_t reading_digest[32], pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_PILLAR_SAMPLE);
    pchie_bytes_put_u8(&b, (uint8_t)side);
    pchie_bytes_put_u8(&b, (uint8_t)kind);
    pchie_bytes_put_u64be(&b, s->swaps[side]); /* the swap state the sample was read under */
    pchie_bytes_put(&b, sample_digest, 32);
    pchie_bytes_put(&b, reading_digest, 32);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_answer(pchie_rec_system *s, const pchie_buf *answer, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_ANSWER);
    put_lp_bytes(&b, answer->data, answer->len);
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

static bool seal_birthmark(pchie_rec_system *s, const char *lineage_hash_hex, pchie_err *err) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_REC_EV_BIRTHMARK);
    put_lp_bytes(&b, lineage_hash_hex, strlen(lineage_hash_hex));
    const bool ok = seal(s, &b, err);
    pchie_bytes_free(&b);
    return ok;
}

/* ---- the system ---- */
bool pchie_rec_system_init(pchie_rec_system *s, pchie_rec_interpreter left, pchie_rec_interpreter right,
                           pchie_rec_recombinant recomb, pchie_err *err) {
    if (!left.ops || !left.ops->swap || !left.ops->interpret || !right.ops || !right.ops->swap ||
        !right.ops->interpret || !recomb.ops || !recomb.ops->compose) {
        if (err) pchie_err_set(err, "recombinant: interpreters need swap+interpret, the recombinant needs compose");
        return false;
    }
    memset(s, 0, sizeof *s);
    s->interp[PCHIE_IV_LEFT] = left;
    s->interp[PCHIE_IV_RIGHT] = right;
    s->recomb = recomb;
    pchie_chain_init_sha256(&s->journal);
    return true;
}

bool pchie_rec_system_feed_vision(pchie_rec_system *s, const pchie_iv_stream *left_stream,
                                  const pchie_iv_stream *right_stream, pchie_err *err) {
    if (!left_stream || !right_stream || left_stream->side != PCHIE_IV_LEFT || right_stream->side != PCHIE_IV_RIGHT) {
        if (err) pchie_err_set(err, "recombinant: vision streams must arrive uncrossed (left slot takes the left stream)");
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

bool pchie_rec_system_feed_tensor(pchie_rec_system *s, const char *source, const void *data, size_t n,
                                  pchie_err *err) {
    if (!source || (!data && n > 0)) {
        if (err) pchie_err_set(err, "recombinant: tensor feed needs a source tag and bytes");
        return false;
    }
    uint8_t d[32];
    pchie_sha256(data, n, d);
    if (!seal_feed_tensor(s, source, d, n, err)) return false;
    ++s->feed_events;
    return true;
}

bool pchie_rec_system_feed_text(pchie_rec_system *s, const pchie_it_stream *left_text,
                                const pchie_it_stream *right_text, pchie_err *err) {
    if (!left_text || !right_text || left_text->side != PCHIE_IV_LEFT || right_text->side != PCHIE_IV_RIGHT) {
        if (err) pchie_err_set(err, "recombinant: text streams must arrive uncrossed (left slot takes the left stream)");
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
                if (err) pchie_err_set(err, "recombinant: out of memory binding text feed");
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

bool pchie_rec_system_rebuild_text(pchie_rec_system *s, pchie_buf *out, pchie_err *err) {
    if (!s->text_fed[PCHIE_IV_LEFT] || !s->text_fed[PCHIE_IV_RIGHT] || !s->feed[PCHIE_IV_LEFT] ||
        !s->feed[PCHIE_IV_RIGHT]) {
        if (err) pchie_err_set(err, "recombinant: text not fed to both hemispheres yet");
        return false;
    }
    const pchie_it_stream *l = &s->feed[PCHIE_IV_LEFT]->text, *r = &s->feed[PCHIE_IV_RIGHT]->text;
    const size_t total = l->len + r->len;
    if (!pchie_buf_reserve(out, out->len + total + 1)) {
        if (err) pchie_err_set(err, "recombinant: out of memory rebuilding text");
        return false;
    }
    uint8_t *tmp = malloc(total ? total : 1);
    if (!tmp) {
        if (err) pchie_err_set(err, "recombinant: out of memory rebuilding text");
        return false;
    }
    size_t n = 0;
    const bool ok = pchie_it_rebuild(l, r, tmp, &n, err) && pchie_buf_append(out, tmp, n);
    free(tmp);
    return ok;
}

/* The pack feed's sink: the harness counts what flowed past; the reader verifies. */
static bool pack_count_sink(void *ctx, uint32_t tensor, int part, uint64_t offset, const uint8_t *bytes, size_t len) {
    (void)tensor;
    (void)part;
    (void)offset;
    (void)bytes;
    *(uint64_t *)ctx += len;
    return true;
}

/* Stream a pack through the reader and verify it end to end (generation chain and
 * byte counts). On success *out carries the verified identity and the journal digest
 * of the stream. Shared by the plain pack feed and the recombinant slot loader: one
 * feed interface for every slot in the harness. */
typedef struct {
    uint64_t generation, total_bytes;
    uint32_t tensors;
    int bits;
    uint8_t digest[32];
} pack_feed_result;

static bool stream_pack_verified(const char *pack_path, pack_feed_result *out, pchie_err *err) {
    pchie_nq2_pack *pack = NULL;
    if (!pchie_nq2_open(pack_path, &pack, err)) return false;
    uint64_t expected = 0;
    for (uint32_t i = 0; i < pchie_nq2_count(pack); ++i) {
        const pchie_nq2_tensor *t = pchie_nq2_tensor_at(pack, i);
        expected += t->cbytes + t->sbytes;
    }
    uint64_t flowed = 0;
    pchie_nq2_receipt receipt;
    const bool ok = pchie_nq2_stream_all(pack, pack_count_sink, &flowed, NULL, NULL, &receipt, err);
    const bool verified = ok && receipt.generation_ok && receipt.total_bytes == expected && flowed == expected;
    if (ok && !verified && err)
        pchie_err_set(err, "recombinant: pack stream failed verification (generation or byte count)");
    if (!verified) {
        pchie_nq2_close(pack);
        return false;
    }
    out->generation = receipt.generation_recomputed;
    out->total_bytes = receipt.total_bytes;
    out->tensors = pchie_nq2_count(pack);
    out->bits = pchie_nq2_bits(pack);
    /* The journaled identity of the verified stream: SHA-256 over the pack's generation
     * hash, its byte total, and its bit width. */
    pchie_buf b;
    pchie_buf_init(&b);
    uint8_t tmp[8];
    for (int i = 0; i < 8; ++i) tmp[i] = (uint8_t)(out->generation >> (56 - 8 * i));
    pchie_buf_append(&b, tmp, 8);
    for (int i = 0; i < 8; ++i) tmp[i] = (uint8_t)(out->total_bytes >> (56 - 8 * i));
    pchie_buf_append(&b, tmp, 8);
    const uint32_t bits = (uint32_t)out->bits;
    for (int i = 0; i < 4; ++i) tmp[i] = (uint8_t)(bits >> (24 - 8 * i));
    pchie_buf_append(&b, tmp, 4);
    pchie_sha256(b.data, b.len, out->digest);
    pchie_buf_free(&b);
    pchie_nq2_close(pack);
    return true;
}

bool pchie_rec_system_feed_pack(pchie_rec_system *s, const char *pack_path, pchie_err *err) {
    pack_feed_result r;
    if (!stream_pack_verified(pack_path, &r, err)) return false;
    if (!seal_feed_tensor(s, pack_path, r.digest, (size_t)r.total_bytes, err)) return false;
    ++s->feed_events;
    return true;
}

bool pchie_rec_system_load_recombinant_pack(pchie_rec_system *s, const char *pack_path, pchie_err *err) {
    pack_feed_result r;
    if (!stream_pack_verified(pack_path, &r, err)) return false;
    if (!seal_feed_tensor(s, pack_path, r.digest, (size_t)r.total_bytes, err)) return false;
    ++s->feed_events;
    /* The child takes its seat: the slot now carries the pack's verified identity. */
    s->recomb_pack.generation = r.generation;
    s->recomb_pack.total_bytes = r.total_bytes;
    s->recomb_pack.tensors = r.tensors;
    s->recomb_pack.bits = r.bits;
    s->recomb_pack.loaded = true;
    return true;
}

const pchie_rec_pack_identity *pchie_rec_system_recombinant_pack(const pchie_rec_system *s) { return &s->recomb_pack; }

bool pchie_rec_system_seal_birthmark(pchie_rec_system *sys, const char *lineage_hash_hex) {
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

void pchie_rec_system_attach_pillars(pchie_rec_system *s, pchie_pillars *pp) {
    s->pillars = pp;
    if (pp) pchie_pillars_bind_journal(pp, &s->journal);
}

bool pchie_rec_system_sample_pillar(pchie_rec_system *s, int side, pchie_pillar_kind kind, size_t max_entries,
                                    pchie_rec_reading *out, pchie_err *err) {
    if (!s->pillars) {
        if (err) pchie_err_set(err, "recombinant: no pillars attached (the self is not home)");
        return false;
    }
    if (side != PCHIE_IV_LEFT && side != PCHIE_IV_RIGHT) {
        if (err) pchie_err_set(err, "recombinant: bad hemisphere side");
        return false;
    }
    pchie_rec_interpreter *it = &s->interp[side];
    if (!it->ops->interpret_sample) {
        if (err) pchie_err_set(err, "recombinant: this interpreter does not take pillar samples");
        return false;
    }
    /* The recombinant extracts the sample. Only these bytes cross to the hemisphere. */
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

bool pchie_rec_system_answer(pchie_rec_system *s, const char *query, pchie_buf *answer, pchie_err *err) {
    if (!query || !answer) {
        if (err) pchie_err_set(err, "recombinant: answer needs a query and an answer buffer");
        return false;
    }
    if (!s->fed[PCHIE_IV_LEFT] || !s->fed[PCHIE_IV_RIGHT]) {
        if (err) pchie_err_set(err, "recombinant: vision not fed to both hemispheres yet");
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
        /* Consultation: the recombinant asks this hemisphere. The swap runs exactly once,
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
    }
    /* The two readings meet here, at the recombinant, for the first time: this is the
     * only place the full picture can be reconstructed. */
    if (ok) ok = s->recomb.ops->compose(s->recomb.self, query, &readings[PCHIE_IV_LEFT], &readings[PCHIE_IV_RIGHT],
                                        answer, err);
    if (ok) ok = seal_answer(s, answer, err);
    pchie_rec_reading_free(&readings[PCHIE_IV_LEFT]);
    pchie_rec_reading_free(&readings[PCHIE_IV_RIGHT]);
    return ok;
}

void pchie_rec_system_journal_head(const pchie_rec_system *s, uint8_t out[32]) {
    pchie_chain_head(&s->journal, out);
}

size_t pchie_rec_system_journal_length(const pchie_rec_system *s) { return pchie_chain_length(&s->journal); }

void pchie_rec_system_destroy(pchie_rec_system *s) {
    for (int side = 0; side < 2; ++side) {
        if (s->interp[side].ops && s->interp[side].ops->destroy) s->interp[side].ops->destroy(s->interp[side].self);
        if (s->feed[side]) {
            pchie_it_stream_free(&s->feed[side]->text);
            free(s->feed[side]);
            s->feed[side] = NULL;
        }
    }
    if (s->recomb.ops && s->recomb.ops->destroy) s->recomb.ops->destroy(s->recomb.self);
    pchie_chain_destroy(&s->journal);
}
