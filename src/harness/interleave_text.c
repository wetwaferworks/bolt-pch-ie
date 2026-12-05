/* Bolt PCHIE (C port) - interleaved text sampler. See interleave_text.h for the design.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/interleave_text.h"
#include "pchie_c/sha256.h"
#include <stdlib.h>
#include <string.h>

void pchie_it_stream_init(pchie_it_stream *s, int side) {
    memset(s, 0, sizeof *s);
    s->side = side;
}

void pchie_it_stream_free(pchie_it_stream *s) {
    free(s->bytes);
    s->bytes = NULL;
    s->len = s->cap = 0;
}

static bool stream_push(pchie_it_stream *s, uint8_t byte) {
    if (s->len == s->cap) {
        const size_t cap = s->cap ? s->cap * 2 : 32;
        uint8_t *bytes = realloc(s->bytes, cap);
        if (!bytes) return false;
        s->bytes = bytes;
        s->cap = cap;
    }
    s->bytes[s->len++] = byte;
    return true;
}

bool pchie_it_split(const uint8_t *text, size_t len, pchie_it_stream *left, pchie_it_stream *right, pchie_err *err) {
    left->len = 0;
    right->len = 0;
    left->side = 0;  /* PCHIE_IV_LEFT */
    right->side = 1; /* PCHIE_IV_RIGHT */
    for (size_t i = 0; i < len; ++i) {
        /* Position i+1 in JD's 1-based statement: odd positions to the left hemisphere,
         * even positions to the right. */
        if (!stream_push(i % 2 == 0 ? left : right, text[i])) {
            if (err) pchie_err_set(err, "interleave_text: out of memory");
            return false;
        }
    }
    return true;
}

bool pchie_it_rebuild(const pchie_it_stream *left, const pchie_it_stream *right, uint8_t *out, size_t *out_len,
                      pchie_err *err) {
    if (!(left->len == right->len || left->len == right->len + 1)) {
        if (err) pchie_err_set(err, "interleave_text: stream lengths cannot interleave (left must equal right or right + 1)");
        return false;
    }
    size_t o = 0;
    for (size_t i = 0; i < left->len; ++i) {
        out[o++] = left->bytes[i];
        if (i < right->len) out[o++] = right->bytes[i];
    }
    *out_len = o;
    return true;
}

void pchie_it_stream_digest(const pchie_it_stream *s, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    const uint8_t side = (uint8_t)s->side;
    pchie_buf_append(&b, &side, 1);
    uint8_t tmp[8];
    for (int i = 0; i < 8; ++i) tmp[i] = (uint8_t)((uint64_t)s->len >> (56 - 8 * i));
    pchie_buf_append(&b, tmp, 8);
    if (s->len) pchie_buf_append(&b, s->bytes, s->len);
    pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
}
