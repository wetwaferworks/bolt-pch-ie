/* Bolt PCHIE (C port) - Tensor Pets seating helpers, shared by the pet tools.
 *
 * Extracted from tools/pchie_pet.c so that the one-shot pet (pchie_pet) and the live loop
 * (pchie_playground, over pchie_c/pet_session.h) seat a pack the same way and print and
 * write the journal the same way. Nothing here adds a journal event or changes a payload:
 * it calls the harness's own seams in the order pchie_pet always used.
 *
 *   - a captured copy of every journal record (the chain's observer), with the running head
 *     after each record, and a recompute of the head from those records alone;
 *   - short human names and descriptions for the records the pet journals;
 *   - JSON Lines output of the captured records (one object per record, payload in hex);
 *   - the pack file's SHA-256 (streamed in 8 MiB reads);
 *   - pchie_pet_seat_all: seat ONE pack in the left hemisphere, the right hemisphere and the
 *     metacognate seat (events 11, 11, 3), check that the file hashed here is the size every
 *     seat recorded, seal the file hash through feed_tensor (event 3), then direct both live
 *     interpreters to bind the pack (event 12, twice).
 *
 * The seat policy (pchie_metacognate_system_require_pack_bits) stays the caller's choice.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_PET_SEAT_H
#define PCHIE_C_PET_SEAT_H
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include "pchie_c/metacognate.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* ---- captured journal ---- */
typedef struct {
    uint32_t kind;
    uint8_t *payload;
    size_t len;
    uint8_t head[32]; /* the chain head right after this record */
} pchie_pet_rec;
typedef struct {
    pchie_pet_rec *v;
    size_t n, cap;
    bool oom; /* a record could not be copied; the recompute then fails on the count */
} pchie_pet_rec_log;

/* The chain observer: set c->observer = pchie_pet_rec_log_observe, c->observer_ctx = &log. */
void pchie_pet_rec_log_observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r);
void pchie_pet_rec_log_free(pchie_pet_rec_log *log);
/* Recompute the SHA-256 v1 head over records [from, log->n) starting from start (32 zero
 * bytes for a fresh chain). */
void pchie_pet_rec_log_recompute(const pchie_pet_rec_log *log, size_t from, const uint8_t start[32], uint8_t out[32]);
/* True when the captured records alone recompute to the system's head and none is missing. */
bool pchie_pet_rec_log_matches(const pchie_pet_rec_log *log, const pchie_metacognate_system *sys);

/* ---- naming and output ---- */
const char *pchie_pet_event_name(const pchie_pet_rec *e);
void pchie_pet_describe(const pchie_pet_rec *e, char *out, size_t cap);
void pchie_pet_hex(const uint8_t *b, size_t n, char *out); /* out holds 2n+1 */
void pchie_pet_json_str(FILE *f, const char *s, size_t n);
/* One JSON object per record: seq, kind, event, head, what, payload_hex. False on OOM or a
 * write error. */
bool pchie_pet_write_jsonl(FILE *f, const pchie_pet_rec_log *log);

/* ---- the pack file ---- */
bool pchie_pet_file_sha256(const char *path, uint8_t out[32], unsigned long long *bytes);

/* ---- seating ---- */
typedef struct {
    const pchie_metacognate_pack_identity *left, *right, *meta; /* point into the system */
    uint8_t file_sha256[32];
    char file_hex[65];
    unsigned long long file_bytes;
    double seconds_seat[3]; /* left, right, metacognate: stream + verify, real-world */
    double seconds_sha;     /* the file hash, real-world */
    bool sha_from_cache;    /* file_sha256 came from a verify cache, not from reading the file */
} pchie_pet_seating;

/* Optional seating inputs (all may be NULL or zero). */
typedef struct {
    /* The pack file's SHA-256 from a verify cache the CALLER already trusted (it called
     * pchie_metacognate_system_trust_verified, which checked path, size, modification
     * time and the pack header's identity). Then the file is not read again; its size comes
     * from the seat. */
    const uint8_t *cached_sha;
    const char *cache_path; /* named in the sealed source text, with the file-unchanged reason */
} pchie_pet_seat_opts;

/* Seat pack in all three seats and bind it to both interpreters, as described above.
 * progress (may be NULL) receives the same lines pchie_pet has always printed. On a
 * failure err says which step, and the records already sealed stay in the journal. */
bool pchie_pet_seat_all(pchie_metacognate_system *sys, const char *pack, FILE *progress, pchie_pet_seating *out,
                        pchie_err *err);
/* The same, with the options above. The sealed source text for a cached hash is the one
 * pchie_pet seals for it. */
bool pchie_pet_seat_all_ex(pchie_metacognate_system *sys, const char *pack, FILE *progress,
                           const pchie_pet_seat_opts *opts, pchie_pet_seating *out, pchie_err *err);
#endif