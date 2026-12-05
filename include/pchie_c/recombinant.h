/* Bolt PCHIE (C port) - the model recombinant feeding system: JD's penultimate structure
 * for PCHIE (dictated Dec 5, 2026).
 *
 * Two HEMISPHERE models sit in the harness as INTERPRETERS. A third model, the RECOMBINANT
 * (formed from the two hemispheres; in the full vision they initially train it), is the
 * MAIN model: it is the one that answers. The query flow is:
 *
 *     query -> RECOMBINANT -> consults LEFT hemisphere  (swap, then interpret)
 *                          -> consults RIGHT hemisphere (swap, then interpret)
 *                          -> RECOMBINANT composes the answer out of both readings
 *
 * Each consultation performs the hemisphere SWAP exactly once (the precision-swap step of
 * the hemisphere design, here an explicit callback in the flow) before the hemisphere
 * interprets. The recombinant is constantly fed: vision arrives through the interleaving
 * vision streams (pchie_c/interleave_vision.h) and weight/context bytes arrive through the
 * NanoTensor feed; every feed is journaled.
 *
 * HARD INVARIANT (JD, Dec 5, 2026): the hemispheres are fed INDEPENDENTLY. The left
 * hemisphere receives ONLY the left spiral stream, the right ONLY the right. This is
 * enforced by API shape, not convention: a hemisphere is handed a pchie_rec_feed, an
 * opaque port bound to exactly one stream, and the only accessor on a port returns that
 * one stream. No function in this header gives an interpreter both streams, or the other
 * hemisphere's stream. Neither stream alone covers the field (interleave_vision.h), so
 * the FULL PICTURE CAN ONLY BE RECONSTRUCTED AT THE RECOMBINANT, which is the first and
 * only place the two readings meet.
 *
 * BOUNDARY OF THE INVARIANT (stated plainly, Dec 5, 2026 review): the port's opacity
 * enforces an API contract for honest code inside the harness. It is NOT a security
 * isolation boundary. An interpreter runs in the harness's own address space, and
 * adversarial code there could reach memory the API never hands it. The invariant binds
 * adapters that play by the API; it does not sandbox adapters that do not.
 *
 * Every step of the flow (query received, feed events, consultations, swap events,
 * readings, the answer emitted) is journaled into the harness hash chain
 * (pchie_c/chain.h, SHA-256 v1: h_n = SHA256(h_{n-1} || canonical record bytes)) as
 * PCHIE_REC_CUSTOM records whose payloads are tagged with the event codes below.
 * Same inputs give the same journal head and the same answer, bit for bit.
 *
 * TEXT rides the same law (pchie_c/interleave_text.h): a text feed delivers each
 * hemisphere only its alternating character stream through its port, and the full text
 * can be reassembled only through pchie_rec_system_rebuild_text, a recombinant-side
 * operation. WEIGHTS ride it too: pchie_rec_system_feed_pack streams a real NanoTensor
 * .nq2 pack into the harness with its identity verified as it flows (pchie_c/nq2_stream.h).
 *
 * THE SELF lives here too (JD, Dec 5, 2026): the recombinant is the self, so the FOUR
 * PILLARS (personality, preferences, memory, mood; pchie_c/pillars.h) attach to this
 * system, bound to its journal. Pillar content is readable only at this level. A
 * hemisphere may receive a SAMPLE of pillar content, but only when the recombinant
 * issues it (pchie_rec_system_sample_pillar): the recombinant extracts the sample, the
 * hemisphere swaps and interprets the sample bytes it is handed, and the event is
 * journaled. A hemisphere never reaches the pillars itself.
 *
 * SLOTTING A REAL MODEL (the adapter contract): the models are callback interfaces (the
 * codebase's function-table style), so real models can be attached later; deterministic
 * stubs for tests live in tests/test_recombinant.c. JD intends Little Nemo and Muse
 * Glimmer as the two hemisphere interpreters. An adapter for a packed-model engine
 * (NTSE .nq2) implements:
 *   - swap: the precision swap: rebind the interpreter to its other packed precision
 *     (e.g. the U4 pack <-> the U8 pack of the same model), keeping the same slot.
 *     DUTY (P5, Dec 5, 2026 review): a swap must also reset the interpreter's context,
 *     including any KV cache or equivalent conversational state, so no context from one
 *     consultation leaks into the next, and none crosses between hemispheres if both
 *     slots are ever backed by one shared engine. interpret always starts from the
 *     context the swap left behind: a clean one. The harness cannot reach inside an
 *     adapter to enforce this; the duty is contractual, and tests/test_recombinant.c
 *     pins the expectation with instrumented stubs over a shared context;
 *   - interpret: run the model over EXACTLY the stream its feed port is bound to (the
 *     canonical serialization of the sample descriptors, or the port's character
 *     stream for text feeds) and report a reading: interpretation text plus the sample
 *     descriptors it interpreted, sealed by pchie_rec_reading_from_feed;
 *   - interpret_sample: the same over a recombinant-issued pillar sample (bytes only);
 *   - name / destroy: identity and teardown.
 * The recombinant adapter implements compose over both readings. To keep the journal
 * reproducible, an adapter must be deterministic for identical inputs (greedy decoding,
 * fixed seeds, no clocks): same feeds and queries must yield the same readings, or the
 * harness's replay guarantee breaks at exactly that seam.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Architecture by Jaydee Wetwork. */
#ifndef PCHIE_C_RECOMBINANT_H
#define PCHIE_C_RECOMBINANT_H
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include "pchie_c/interleave_text.h"
#include "pchie_c/interleave_vision.h"
#include "pchie_c/nq2_stream.h"
#include "pchie_c/pillars.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Journal event codes (payload byte 0 of the PCHIE_REC_CUSTOM records this module seals). */
enum {
    PCHIE_REC_EV_QUERY = 1,       /* lp(query) */
    PCHIE_REC_EV_FEED_VISION = 2, /* u8 side | stream digest[32] | u64be sample count */
    PCHIE_REC_EV_FEED_TENSOR = 3, /* lp(source) | data digest[32] | u64be byte count */
    PCHIE_REC_EV_CONSULT = 4,     /* u8 side | lp(interpreter name) */
    PCHIE_REC_EV_SWAP = 5,        /* u8 side */
    PCHIE_REC_EV_READING = 6,     /* u8 side | reading digest[32] */
    PCHIE_REC_EV_ANSWER = 7,      /* lp(answer) */
    PCHIE_REC_EV_FEED_TEXT = 8,   /* u8 side | stream digest[32] | u64be byte count */
    PCHIE_REC_EV_PILLAR_SAMPLE = 9, /* u8 side | u8 pillar kind | u64be swap count | sample digest[32] | reading digest[32] */
    PCHIE_REC_EV_BIRTHMARK = 10     /* lp(lineage hash hex, 64 chars): the seated child's birthmark */
};

/* ---- the feed port: one hemisphere's only window on the world ----
 * Opaque on purpose. A port is created by the system, bound to ONE interleaving-vision
 * stream, and handed to exactly one hemisphere. pchie_rec_feed_stream is the only way
 * through a port, and it can only ever return the bound stream. */
typedef struct pchie_rec_feed pchie_rec_feed;
int pchie_rec_feed_side(const pchie_rec_feed *f);                       /* PCHIE_IV_LEFT or PCHIE_IV_RIGHT */
const pchie_iv_stream *pchie_rec_feed_stream(const pchie_rec_feed *f);  /* the one bound stream, never the other */
size_t pchie_rec_feed_count(const pchie_rec_feed *f);                   /* samples in the bound stream */
/* The port's bound TEXT stream (its hemisphere's alternating characters), or NULL if no
 * text has been fed to this port. Same law as the vision stream: only its own side's. */
const pchie_it_stream *pchie_rec_feed_text(const pchie_rec_feed *f);

/* ---- a reading: what a hemisphere hands up to the recombinant ----
 * The interpreter's text plus the sample descriptors it interpreted. The descriptors are
 * what let the recombinant (and only the recombinant) reconstruct the full picture. */
typedef struct {
    pchie_buf text;
    pchie_iv_sample *samples; /* owned copy */
    size_t n_samples;
    uint8_t digest[32]; /* SHA-256 of the reading's canonical bytes */
} pchie_rec_reading;
void pchie_rec_reading_init(pchie_rec_reading *r);
void pchie_rec_reading_free(pchie_rec_reading *r);
/* Build a reading from a feed: copies the bound stream's descriptors and seals the digest
 * over (text || stream digest). The natural way for an interpreter to report its work. */
bool pchie_rec_reading_from_feed(pchie_rec_reading *r, const pchie_rec_feed *feed, const char *text);

/* ---- hemisphere interpreter interface ---- */
typedef struct pchie_rec_interp_ops {
    /* The hemisphere swap step. Invoked exactly once per consultation, before interpret.
     * Contract duty (P5): the swap resets the interpreter's context, KV cache included,
     * so interpret starts clean; see the adapter contract in the header comment. */
    bool (*swap)(void *self, pchie_err *err);
    /* Interpret the stream bound to this hemisphere's own feed port, and nothing else. */
    bool (*interpret)(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err);
    /* Interpret a SAMPLE of pillar content the recombinant issued (bytes only: the
     * hemisphere never sees the pillar itself). May be NULL if the interpreter does not
     * take pillar samples. Invoked after swap, like interpret. */
    bool (*interpret_sample)(void *self, int pillar, const uint8_t *sample, size_t len, pchie_rec_reading *out,
                             pchie_err *err);
    const char *(*name)(const void *self);
    void (*destroy)(void *self); /* may be NULL */
} pchie_rec_interp_ops;
typedef struct {
    const pchie_rec_interp_ops *ops;
    void *self;
} pchie_rec_interpreter;

/* ---- recombinant (main model) interface ---- */
typedef struct pchie_rec_recomb_ops {
    /* Compose the harness answer from the query and BOTH hemispheres' readings. This is
     * the only callback in the system that ever sees both sides at once. */
    bool (*compose)(void *self, const char *query, const pchie_rec_reading *left, const pchie_rec_reading *right,
                    pchie_buf *answer, pchie_err *err);
    const char *(*name)(const void *self);
    void (*destroy)(void *self); /* may be NULL */
} pchie_rec_recomb_ops;
typedef struct {
    const pchie_rec_recomb_ops *ops;
    void *self;
} pchie_rec_recombinant;

/* ---- the system: two interpreters, one recombinant, one journal ---- */
/* The identity of a pack that has been streamed and verified into a slot. */
typedef struct {
    uint64_t generation;  /* the pack's generation hash, recomputed over the stream */
    uint64_t total_bytes; /* codes + scales bytes streamed */
    uint32_t tensors;     /* tensor count */
    int bits;             /* 4, 6, or 8 */
    bool loaded;
} pchie_rec_pack_identity;

typedef struct {
    pchie_rec_interpreter interp[2]; /* [PCHIE_IV_LEFT], [PCHIE_IV_RIGHT] */
    pchie_rec_recombinant recomb;
    pchie_rec_feed *feed[2];         /* owned ports; feed[i] is bound to stream side i only */
    pchie_hash_chain journal;        /* the harness hash chain (SHA-256 v1) */
    uint64_t consultations[2];       /* completed consultations per hemisphere */
    uint64_t swaps[2];               /* swap invocations per hemisphere */
    uint64_t feed_events;            /* vision + text + tensor feeds journaled */
    bool fed[2];                     /* vision has been fed to this hemisphere */
    bool text_fed[2];                /* text has been fed to this hemisphere */
    pchie_pillars *pillars;          /* the four pillars, attached at the recombinant (or NULL) */
    pchie_rec_pack_identity recomb_pack; /* the child pack loaded into the recombinant slot */
} pchie_rec_system;

/* Wire the three models into the harness and open the journal. The system takes ownership
 * of the models (their destroy ops run in pchie_rec_system_destroy). */
bool pchie_rec_system_init(pchie_rec_system *s, pchie_rec_interpreter left, pchie_rec_interpreter right,
                           pchie_rec_recombinant recomb, pchie_err *err);
/* Feed the interleaving-vision streams: left_stream (side PCHIE_IV_LEFT) is bound to the
 * left hemisphere's port only, right_stream to the right's only. May be called again to
 * re-feed; every call is journaled (the recombinant is constantly fed). False if a
 * stream's side does not match its slot: the streams can never be crossed by accident.
 * LIFETIME: the ports BIND the caller's streams (they do not copy them; the text feed,
 * by contrast, copies). The caller must keep both streams alive and unmodified while
 * they are bound, and may free or regenerate them only after re-feeding or destroying
 * the system. */
bool pchie_rec_system_feed_vision(pchie_rec_system *s, const pchie_iv_stream *left_stream,
                                  const pchie_iv_stream *right_stream, pchie_err *err);
/* The NanoTensor feed: weight/context bytes delivered to the recombinant, journaled by
 * digest (the bytes themselves are the caller's to keep). */
bool pchie_rec_system_feed_tensor(pchie_rec_system *s, const char *source, const void *data, size_t n, pchie_err *err);
/* The NanoTensor PACK feed: stream a real .nq2 pack (U4/U6/U8) into the harness through
 * pchie_c/nq2_stream.h, verifying the pack's generation identity and byte counts as it
 * flows, and journal the feed (source = the pack path, digest = the verified stream's
 * identity digest, count = total bytes streamed). False if the pack fails verification:
 * an unverified stream is never fed. */
bool pchie_rec_system_feed_pack(pchie_rec_system *s, const char *pack_path, pchie_err *err);
/* Populate the RECOMBINANT slot from a .nq2 pack: the load-child-from-pack path.
 * The recombinant model does not exist yet as weights; JD's plan is a breed cycle
 * (the two hemisphere parents' packs streamed through NanoTensor, a child pack out,
 * then a training session). When that child pack exists, THIS is its entry point: the
 * same verified NanoTensor feed as any other slot, with the pack's identity recorded
 * on the recombinant slot (pchie_rec_system_recombinant_pack). The feed is journaled
 * exactly like pchie_rec_system_feed_pack; an unverified pack is refused and the slot
 * keeps its previous identity. Breeding and training themselves are not this harness's
 * business and are not implemented here. */
bool pchie_rec_system_load_recombinant_pack(pchie_rec_system *s, const char *pack_path, pchie_err *err);
/* The pack identity currently recorded on the recombinant slot (loaded == false until
 * a child pack has been loaded). */
const pchie_rec_pack_identity *pchie_rec_system_recombinant_pack(const pchie_rec_system *s);
/* Seal the seated child's BIRTHMARK into the journal: lineage_hash_hex is the 64-char
 * hex lineage hash from the child's .birthmark.txt (JD's birthmarking scheme: the two
 * parents' whole-file SHA-256 digests, the child's SHA-256, and the hash binding the
 * trio; see docs/notes/RECOMBINANT.md, "Birthmarks"). The hash is journaled as a
 * PCHIE_REC_EV_BIRTHMARK record, so the child's parentage becomes part of the harness's
 * own sealed history, replayable like every other event. A malformed hash (not exactly
 * 64 hex characters) is refused and NOTHING is journaled. */
bool pchie_rec_system_seal_birthmark(pchie_rec_system *sys, const char *lineage_hash_hex);
/* Feed TEXT under the interleaving law: left_text (side PCHIE_IV_LEFT) is bound to the
 * left hemisphere's port only, right_text to the right's only; crossed streams refused.
 * Every call is journaled. */
bool pchie_rec_system_feed_text(pchie_rec_system *s, const pchie_it_stream *left_text,
                                const pchie_it_stream *right_text, pchie_err *err);
/* Reassemble the full text from the two ports: the RECOMBINANT's operation, the only
 * place the whole text exists in the harness. Requires text fed to both hemispheres. */
bool pchie_rec_system_rebuild_text(pchie_rec_system *s, pchie_buf *out, pchie_err *err);
/* Attach the four pillars to the recombinant (the self lives at this level) and bind
 * them to this system's journal, so every pillar act is chained here. The system does
 * not own the pillars; detach by attaching NULL. */
void pchie_rec_system_attach_pillars(pchie_rec_system *s, pchie_pillars *pp);
/* Issue a SAMPLE of one pillar to one hemisphere for interpretation: the recombinant
 * extracts up to max_entries entries of the pillar, the hemisphere swaps (exactly once,
 * journaled) and interprets the sample bytes through interpret_sample, and the returned
 * reading lands in *out. The whole event is journaled (PCHIE_REC_EV_PILLAR_SAMPLE).
 * Sampling is always recombinant-initiated and recombinant-mediated: this function is
 * the only path by which pillar content reaches a hemisphere. */
bool pchie_rec_system_sample_pillar(pchie_rec_system *s, int side, pchie_pillar_kind kind, size_t max_entries,
                                    pchie_rec_reading *out, pchie_err *err);
/* Run the query loop: query to the recombinant, both hemispheres consulted (swap, then
 * interpret their own stream), the recombinant composes the answer. Requires vision to
 * have been fed to both hemispheres. (A text-only system reassembles text through
 * pchie_rec_system_rebuild_text; composing an answer over text feeds is future work.)
 * The answer bytes land in *answer (caller frees with pchie_buf_free). Every step is
 * journaled before the answer is returned. */
bool pchie_rec_system_answer(pchie_rec_system *s, const char *query, pchie_buf *answer, pchie_err *err);
void pchie_rec_system_journal_head(const pchie_rec_system *s, uint8_t out[32]);
size_t pchie_rec_system_journal_length(const pchie_rec_system *s);
void pchie_rec_system_destroy(pchie_rec_system *s);

#endif
