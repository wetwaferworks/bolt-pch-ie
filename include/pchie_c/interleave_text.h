/* Bolt PCHIE (C port) - JD's interleaved text sampler: the interleaving law applied to reading.
 *
 * The harness does not read the way other harnesses read. Just as interleaving vision
 * splits an image between two spirals (see pchie_c/interleave_vision.h), text input is
 * split between the hemispheres in an every-other pattern: the LEFT hemisphere receives
 * characters at positions 1, 3, 5, ... (1-based), the RIGHT hemisphere receives positions
 * 2, 4, 6, .... Neither hemisphere ever sees the full text; neither stream alone is the
 * text. The full text exists only where the two streams are recombined, at the
 * METACOGNATE model (see pchie_c/metacognate.h). Vision and text are two modalities of
 * ONE interleaved-feed mechanism under the same invariants: independent hemisphere
 * feeds, reconstruction only at the metacognate.
 *
 * Bytes, not glyphs: the split is over raw bytes, so any encoding (ASCII, UTF-8, binary)
 * round-trips byte-exactly. Deterministic: identical input gives identical streams.
 *
 * Readability limit (Dec 18, 2026 review): the split guarantees separation and
 * byte-exact reassembly, nothing more. A lone stream is not readable text: no
 * tokenizer reads every second byte, and multibyte characters are torn across the
 * two streams. Vision has a measured acceptance test for model hookup (the
 * foveation signature); text has none yet. A real model is not to be wired to a
 * text feed until a meaningful acceptance test for text exists, or the split
 * moves to token or chunk level. See docs/notes/METACOGNATE.md, review targets
 * (December 18, 2026).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Architecture by Jaydee Wetwork. */
#ifndef PCHIE_C_INTERLEAVE_TEXT_H
#define PCHIE_C_INTERLEAVE_TEXT_H
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One hemisphere's share of a text: the bytes at its alternating positions, in order.
 * side is PCHIE_IV_LEFT or PCHIE_IV_RIGHT (the same side numbering as the vision
 * streams, pchie_c/interleave_vision.h). The stream carries no positions: position is
 * implicit in the interleave, which is exactly why a lone stream cannot be read as the
 * text. */
typedef struct {
    uint8_t *bytes;
    size_t len, cap;
    int side;
} pchie_it_stream;

void pchie_it_stream_init(pchie_it_stream *s, int side);
void pchie_it_stream_free(pchie_it_stream *s);

/* Split text[0..len) into the two hemisphere streams: left takes the bytes at even
 * 0-based indices (positions 1, 3, 5, ... in JD's 1-based statement), right takes the
 * bytes at odd indices. Empty and single-byte inputs are valid (right may be empty).
 * False (and *err set, when err is not NULL) only on OOM. */
bool pchie_it_split(const uint8_t *text, size_t len, pchie_it_stream *left, pchie_it_stream *right, pchie_err *err);

/* Recombine the two streams into the original text: the metacognate's operation, and
 * the only place the full text is reassembled. Requires left->len == right->len or
 * left->len == right->len + 1 (the interleave's only two shapes). out must have room
 * for left->len + right->len bytes; *out_len receives the total. */
bool pchie_it_rebuild(const pchie_it_stream *left, const pchie_it_stream *right, uint8_t *out, size_t *out_len,
                      pchie_err *err);

/* SHA-256 over the stream's canonical bytes (side, length, bytes): the stream's
 * identity for journals and determinism checks. */
void pchie_it_stream_digest(const pchie_it_stream *s, uint8_t out[32]);

#endif
