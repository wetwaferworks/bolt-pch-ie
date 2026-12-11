/* Bolt PCHIE (C port) - the model metacognate feeding system: JD's penultimate structure
 * for PCHIE (dictated Dec 5, 2026).
 *
 * NAMING (JD, Dec 6, 2026): the seat is the METACOGNATE seat and this is a
 * metacognition-enabled harness; the system, its type, and its journal events are
 * named for the seat. "Recombination" is reserved for one act only: the
 * self-redefinition of exchanging what sits in a hemisphere seat (the live
 * replacement, pchie_metacognate_system_replace_interpreter). It names neither the
 * seat nor the system, and appears in this tree only in that reserved sense.
 *
 * Two HEMISPHERE models sit in the harness as INTERPRETERS. A third model, the METACOGNATE
 * (formed from the two hemispheres; in the full vision they initially train it), is the
 * MAIN model: it is the one that answers. The query flow is:
 *
 *     query -> METACOGNATE -> consults LEFT hemisphere  (swap, then interpret)
 *                          -> consults RIGHT hemisphere (swap, then interpret)
 *                          -> METACOGNATE composes the answer out of both readings
 *
 * Each consultation performs the hemisphere SWAP exactly once (the precision-swap step of
 * the hemisphere design, here an explicit callback in the flow) before the hemisphere
 * interprets. The metacognate is constantly fed: vision arrives through the interleaving
 * vision streams (pchie_c/interleave_vision.h) and weight/context bytes arrive through the
 * NanoTensor feed; every feed is journaled.
 *
 * HARD INVARIANT (JD, Dec 5, 2026): the hemispheres are fed INDEPENDENTLY. The left
 * hemisphere receives ONLY the left spiral stream, the right ONLY the right. This is
 * enforced by API shape, not convention: a hemisphere is handed a pchie_rec_feed, an
 * opaque port bound to exactly one stream, and the only accessor on a port returns that
 * one stream. No function in this header gives an interpreter both streams, or the other
 * hemisphere's stream. Neither stream alone covers the field (interleave_vision.h), so
 * the FULL PICTURE CAN ONLY BE RECONSTRUCTED AT THE METACOGNATE, which is the first and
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
 * can be reassembled only through pchie_metacognate_system_rebuild_text, a metacognate-side
 * operation. WEIGHTS ride it too: pchie_metacognate_system_feed_pack streams a real NanoTensor
 * .nq2 pack into the harness with its identity verified as it flows (pchie_c/nq2_stream.h).
 *
 * THE SELF lives here too (JD, Dec 5, 2026): the metacognate is the self, so the FIVE
 * PILLARS (personality, preferences, memory, mood, emotion; pchie_c/pillars.h) attach to this
 * system, bound to its journal. Pillar content is readable only at this level. A
 * hemisphere may receive a SAMPLE of pillar content, but only when the metacognate
 * issues it (pchie_metacognate_system_sample_pillar): the metacognate extracts the sample, the
 * hemisphere swaps and interprets the sample bytes it is handed, and the event is
 * journaled. A hemisphere never reaches the pillars itself.
 *
 * THE EMOTION EXCEPTION (JD, Dec 6, 2026): one pillar is excepted from that law, by
 * JD's explicit ruling. EMOTION is a TOP-LEVEL file whose values originate from the
 * HEMISPHERE-level models: emotions well up from the hemispheres, and MOOD, which
 * stays at the metacognate, is how the metacognate interprets them. A hemisphere
 * CONTRIBUTES its own 34-category vector (pchie_metacognate_system_contribute_emotion, or
 * riding its consultation reading), the metacognate records it into the emotion file
 * with the contributing side sealed in the journal, and a hemisphere may READ the
 * integrated vector back (pchie_metacognate_system_hemisphere_emotion)... read-only: there
 * is no hemisphere write path to the emotion file, and no hemisphere access of any
 * kind to the other four pillars. The harness can verify the pair it interprets
 * (pchie_metacognate_system_verify_emotion_mood), and the metacognate may work on what wells
 * up next through a sealed, content-free directed intervention
 * (pchie_metacognate_system_intervene), which itself changes no emotion value.
 *
 * EXACT STATE lives here too (Dec 6, 2026; Gibson's pattern, Zenodo
 * 10.5281/zenodo.24850413: discover continuously, execute discretely). A STATE TABLE
 * (pchie_c/state_table.h) may be attached at the metacognate, like the pillars: a
 * finite integer transition machine whose current state is the single source of
 * truth for whatever it tracks. A hemisphere may only PROPOSE a symbol
 * (pchie_metacognate_system_state_propose); the metacognate executes the transition and seals
 * it in the journal. A symbol the table cannot answer for fails closed: the proposal
 * is refused, nothing is journaled, and the state does not move. Hemispheres never
 * touch the table itself, so tracked state cannot drift inside a hemisphere's
 * context, and its whole history replays from the chain.
 *
 * SLOTTING A REAL MODEL (the adapter contract): the models are callback interfaces (the
 * codebase's function-table style), so real models can be attached later; deterministic
 * stubs for tests live in tests/test_metacognate.c. JD intends Little Nemo and Muse
 * Glimmer as the two hemisphere interpreters. An adapter for a packed-model engine
 * (NTSE .nq2) implements:
 *   - swap: the precision swap: rebind the interpreter to its other packed precision
 *     (e.g. the U4 pack <-> the U8 pack of the same model), keeping the same slot.
 *     DUTY (P5, Dec 5, 2026 review): a swap must also reset the interpreter's context,
 *     including any KV cache or equivalent conversational state, so no context from one
 *     consultation leaks into the next, and none crosses between hemispheres if both
 *     slots are ever backed by one shared engine. interpret always starts from the
 *     context the swap left behind: a clean one. The harness cannot reach inside an
 *     adapter to enforce this; the duty is contractual, and tests/test_metacognate.c
 *     pins the expectation with instrumented stubs over a shared context;
 *   - load_pack (optional): the DIRECTED rebind: the harness names a pack and this
 *     hemisphere binds itself to it (pchie_metacognate_system_switch_hemisphere_pack). The P5
 *     reset duty applies exactly as for swap: the new pack's first consultation starts
 *     from a clean context. Where swap is the adapter's own precision pair, load_pack
 *     is how the harness seats a different pack, or a different model, into a slot;
 *   - interpret: run the model over EXACTLY the stream its feed port is bound to (the
 *     canonical serialization of the sample descriptors, or the port's character
 *     stream for text feeds) and report a reading: interpretation text plus the sample
 *     descriptors it interpreted, sealed by pchie_rec_reading_from_feed. Under the
 *     EMOTION EXCEPTION the reading may also carry the hemisphere's own emotion
 *     vector (pchie_rec_reading.has_emotion), which the system records as that side's
 *     contribution; how a real adapter derives the 34 intensities from its model's
 *     output is the adapter's business, as the derivation is for the metacognate's;
 *   - interpret_sample: the same over a metacognate-issued pillar sample (bytes only);
 *   - name / destroy: identity and teardown.
 * The metacognate adapter implements compose over both readings. To keep the journal
 * reproducible, an adapter must be deterministic for identical inputs (greedy decoding,
 * fixed seeds, no clocks): same feeds and queries must yield the same readings, or the
 * harness's replay guarantee breaks at exactly that seam.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Architecture by Jaydee Wetwork. */
#ifndef PCHIE_C_METACOGNATE_H
#define PCHIE_C_METACOGNATE_H
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include "pchie_c/interleave_text.h"
#include "pchie_c/interleave_vision.h"
#include "pchie_c/nq2_stream.h"
#include "pchie_c/pillars.h"
#include "pchie_c/state_table.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Journal event codes (payload byte 0 of the PCHIE_REC_CUSTOM records this module seals). */
enum {
    PCHIE_META_EV_QUERY = 1,       /* lp(query) */
    PCHIE_META_EV_FEED_VISION = 2, /* u8 side | stream digest[32] | u64be sample count */
    PCHIE_META_EV_FEED_TENSOR = 3, /* lp(source) | data digest[32] | u64be byte count */
    PCHIE_META_EV_CONSULT = 4,     /* u8 side | lp(interpreter name) */
    PCHIE_META_EV_SWAP = 5,        /* u8 side */
    PCHIE_META_EV_READING = 6,     /* u8 side | reading digest[32] */
    PCHIE_META_EV_ANSWER = 7,      /* lp(answer) */
    PCHIE_META_EV_FEED_TEXT = 8,   /* u8 side | stream digest[32] | u64be byte count */
    PCHIE_META_EV_PILLAR_SAMPLE = 9, /* u8 side | u8 pillar kind | u64be swap count | sample digest[32] | reading digest[32] */
    PCHIE_META_EV_BIRTHMARK = 10,    /* lp(lineage hash hex, 64 chars): the seated child's birthmark */
    PCHIE_META_EV_FEED_HEMI = 11, /* u8 side | lp(source) | identity digest[32] | u64be generation | u64be total bytes (tensor payload) | u32be tensors | u32be bits | u64be file bytes (whole file) */
    PCHIE_META_EV_LOAD_PACK = 12, /* u8 side | lp(pack path): a directed pack load issued to this hemisphere */
    PCHIE_META_EV_REPLACE = 13,   /* u8 side | lp(old interpreter name) | lp(new interpreter name) */
    PCHIE_META_EV_STATE_TABLE = 14, /* lp(name) | u32be states | u32be symbols | u32be initial | u32be sentinel pairs | table digest[32] */
    PCHIE_META_EV_STATE_TRANSITION = 15, /* u8 side | u32be symbol | u32be from state | u32be to state | u64be step (1-based ordinal of this transition) */
    PCHIE_META_EV_EMOTION_CONTRIB = 16, /* u8 side | u8 values[34]: a hemisphere's emotion contribution, sealed by the metacognate before it is recorded into the emotion pillar (the pillar journaling carries no side, so provenance lives here) */
    PCHIE_META_EV_SEAT_REFUSED = 18, /* u8 seat | u8 required bits | u8 found bits (0 = header unreadable) | lp(pack path): a pack was refused a seat by the seat policy */
    PCHIE_META_EV_VERIFY_REUSED = 19, /* u8 seat | u8 how (1 = streamed and verified earlier in this sitting, 2 = the verify cache) | u64be file bytes | identity digest[32] | lp(pack path) | lp(where it was verified, plain words with no date). Dec 7, 2026: the file mtime is no longer sealed, so the journal head depends only on the pack and the inputs */
    PCHIE_META_EV_READING_SHARED = 20, /* u8 from side | u8 to side | reading digest[32] | lp(why): one hemisphere's reading was given to the other instead of a second identical engine run */
    PCHIE_META_EV_LOAD_PACK_DONE = 21, /* u8 side | u8 outcome (1 = bound, 0 = failed) | lp(pack path) | identity digest[32] | u64be generation | u64be total bytes | u32be tensors | u32be bits | u64be file bytes: how a directed pack load (event 12) ended */
    PCHIE_META_EV_LINK_UNVERIFIED = 22, /* u64be previous sitting | claimed previous head[32] | lp(why): this sitting links to a previous one whose journal could not be replayed, so the link is asserted, not checked */
    PCHIE_META_EV_INTERVENTION = 17 /* u8 side | lp(intent): a mood-directed intervention issued by the metacognate to ONE hemisphere; carries an intent descriptor and nothing else, and changes no emotion value */
};

/* The bound on an intervention's intent descriptor (bytes, excluding the NUL). The
 * descriptor is a short statement of intent ("settle toward calm"), never data: it
 * discloses nothing about the target hemisphere's internals and carries no payload
 * the hemisphere must interpret beyond the intent itself. */
#define PCHIE_META_INTERVENTION_INTENT_MAX 64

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

/* ---- a reading: what a hemisphere hands up to the metacognate ----
 * The interpreter's text plus the sample descriptors it interpreted. The descriptors are
 * what let the metacognate (and only the metacognate) reconstruct the full picture. */
typedef struct {
    pchie_buf text;
    pchie_iv_sample *samples; /* owned copy */
    size_t n_samples;
    uint8_t digest[32]; /* SHA-256 of the reading's canonical bytes */
    /* The EMOTION EXCEPTION rides the reading (Dec 6, 2026): an interpreter whose
     * consultation wells up emotion sets has_emotion and fills emotion with its own
     * side's 34-category vector (vocabulary order). The system records it as that
     * side's contribution (pchie_metacognate_system_contribute_emotion's path) right after
     * the reading is sealed. The vector is NOT folded into the reading digest: it is
     * sealed by its own journal record (PCHIE_META_EV_EMOTION_CONTRIB), which carries
     * the contributing side. Set these fields AFTER building the reading (a rebuild
     * through pchie_rec_reading_from_feed resets them, like everything else here). */
    bool has_emotion;
    uint8_t emotion[PCHIE_EMOTION_COUNT];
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
    /* Interpret a SAMPLE of pillar content the metacognate issued (bytes only: the
     * hemisphere never sees the pillar itself). May be NULL if the interpreter does not
     * take pillar samples. Invoked after swap, like interpret. */
    bool (*interpret_sample)(void *self, int pillar, const uint8_t *sample, size_t len, pchie_rec_reading *out,
                             pchie_err *err);
    const char *(*name)(const void *self);
    void (*destroy)(void *self); /* may be NULL */
    /* Directed pack load (optional, may be NULL): rebind this interpreter to the named
     * pack, in place, keeping the same slot. Invoked only through
     * pchie_metacognate_system_switch_hemisphere_pack, which journals the direction before the
     * call. DUTY: the P5 reset duty of swap applies in full: the rebind must reset the
     * interpreter's context, KV cache included, so the first interpretation under the
     * new pack starts clean and nothing from the old pack's consultations crosses over.
     * FAILURE DUTY: on any failure (false), the interpreter must still hold the pack it
     * had before the call, so the harness's record of the side stays true; check
     * everything that can fail before letting go of the old pack.
     * An interpreter without this op refuses directed loads; the plain swap remains
     * the undirected rebind for adapters that manage their own pair of precisions. */
    bool (*load_pack)(void *self, const char *pack_path, pchie_err *err);
} pchie_rec_interp_ops;
typedef struct {
    const pchie_rec_interp_ops *ops;
    void *self;
} pchie_rec_interpreter;

/* ---- metacognate (main model) interface ---- */
typedef struct pchie_metacognate_ops {
    /* Compose the harness answer from the query and BOTH hemispheres' readings. This is
     * the only callback in the system that ever sees both sides at once. */
    bool (*compose)(void *self, const char *query, const pchie_rec_reading *left, const pchie_rec_reading *right,
                    pchie_buf *answer, pchie_err *err);
    const char *(*name)(const void *self);
    void (*destroy)(void *self); /* may be NULL */
} pchie_metacognate_ops;
typedef struct {
    const pchie_metacognate_ops *ops;
    void *self;
} pchie_metacognate;

/* ---- the system: two interpreters, one metacognate, one journal ---- */
/* The identity of a pack that has been streamed and verified into a slot. */
typedef struct {
    uint64_t generation;  /* the pack's generation hash, recomputed over the stream */
    uint64_t total_bytes; /* codes + scales bytes streamed (the tensor payload only; this feeds the identity digest) */
    uint64_t file_bytes;  /* the whole pack file on disk: payload plus header, directory and alignment padding */
    uint32_t tensors;     /* tensor count */
    int bits;             /* 4, 6, or 8 */
    bool loaded;
} pchie_metacognate_pack_identity;

/* A pack verification that later seats may reuse instead of streaming the whole pack
 * again. Valid only while the file keeps the same path, size and modification time (to
 * the nanosecond where the file system keeps it) AND its header still carries the verified
 * identity: generation hash, width, tensor count, tensor bytes, and the identity digest.
 * The memo also carries a digest of the streamed tensor BODY. Reuse inside one sitting
 * checks the header identity; trust handed in from an earlier sitting
 * (pchie_metacognate_system_trust_verified) re-streams the body and requires that digest
 * to match, so a body replaced under a preserved header is refused at that boundary
 * (B13 repair, Dec 11, 2026). */
typedef struct {
    bool valid;
    int how;                 /* 1 = streamed and verified in this sitting, 2 = taken from a verify cache */
    char path[1024];
    uint64_t file_bytes, mtime_ns;  /* mtime_ns: modification time, nanoseconds since 1970 (100 ns steps on Windows) */
    uint64_t generation, total_bytes;
    uint32_t tensors;
    int bits;
    uint8_t digest[32];      /* the identity digest the stream produced */
    uint8_t body_digest[32]; /* SHA-256 over every tensor byte the stream carried, in stream order */
    char where[200];         /* plain words: where and when it was verified */
} pchie_pack_verify_memo;

typedef struct {
    pchie_rec_interpreter interp[2]; /* [PCHIE_IV_LEFT], [PCHIE_IV_RIGHT] */
    pchie_metacognate metacognate;
    pchie_rec_feed *feed[2];         /* owned ports; feed[i] is bound to stream side i only */
    pchie_hash_chain journal;        /* the harness hash chain (SHA-256 v1) */
    uint64_t consultations[2];       /* completed consultations per hemisphere */
    uint64_t swaps[2];               /* swap invocations per hemisphere */
    uint64_t feed_events;            /* vision + text + tensor feeds journaled */
    bool fed[2];                     /* vision has been fed to this hemisphere */
    bool text_fed[2];                /* text has been fed to this hemisphere */
    pchie_pillars *pillars;          /* the five pillars, attached at the metacognate (or NULL) */
    pchie_metacognate_pack_identity metacognate_pack; /* the child pack loaded into the metacognate slot */
    pchie_metacognate_pack_identity hemi_pack[2]; /* the verified pack recorded for each hemisphere slot */
    pchie_state_table *state_table;      /* the attached exact-state table (or NULL); caller-owned, like the pillars */
    int required_pack_bits;              /* seat policy: 4, 6 or 8 = only packs of that width may take a seat; 0 = any (default) */
    bool reuse_verification;             /* seats reuse one verified stream of an unchanged pack (off by default) */
    pchie_pack_verify_memo verify_memo;  /* the verification they reuse */
} pchie_metacognate_system;

/* Wire the three models into the harness and open the journal. The system takes ownership
 * of the models (their destroy ops run in pchie_metacognate_system_destroy). */
bool pchie_metacognate_system_init(pchie_metacognate_system *s, pchie_rec_interpreter left, pchie_rec_interpreter right,
                           pchie_metacognate meta, pchie_err *err);
/* Feed the interleaving-vision streams: left_stream (side PCHIE_IV_LEFT) is bound to the
 * left hemisphere's port only, right_stream to the right's only. May be called again to
 * re-feed; every call is journaled (the metacognate is constantly fed). False if a
 * stream's side does not match its slot: the streams can never be crossed by accident.
 * LIFETIME: the ports BIND the caller's streams (they do not copy them; the text feed,
 * by contrast, copies). The caller must keep both streams alive and unmodified while
 * they are bound, and may free or regenerate them only after re-feeding or destroying
 * the system. */
bool pchie_metacognate_system_feed_vision(pchie_metacognate_system *s, const pchie_iv_stream *left_stream,
                                  const pchie_iv_stream *right_stream, pchie_err *err);
/* The NanoTensor feed: weight/context bytes delivered to the metacognate, journaled by
 * digest (the bytes themselves are the caller's to keep). */
bool pchie_metacognate_system_feed_tensor(pchie_metacognate_system *s, const char *source, const void *data, size_t n, pchie_err *err);
/* The NanoTensor PACK feed: stream a real .nq2 pack (U4/U6/U8) into the harness through
 * pchie_c/nq2_stream.h, verifying the pack's generation identity and byte counts as it
 * flows, and journal the feed (source = the pack path, digest = the verified stream's
 * identity digest, count = total bytes streamed). False if the pack fails verification:
 * an unverified stream is never fed. */
bool pchie_metacognate_system_feed_pack(pchie_metacognate_system *s, const char *pack_path, pchie_err *err);
/* Populate the METACOGNATE slot from a .nq2 pack: the load-child-from-pack path.
 * The metacognate model does not exist yet as weights; JD's plan is a breed cycle
 * (the two hemisphere parents' packs streamed through NanoTensor, a child pack out,
 * then a training session). When that child pack exists, THIS is its entry point: the
 * same verified NanoTensor feed as any other slot, with the pack's identity recorded
 * on the metacognate slot (pchie_metacognate_system_metacognate_pack). The feed is journaled
 * exactly like pchie_metacognate_system_feed_pack; an unverified pack is refused and the slot
 * keeps its previous identity. Breeding and training themselves are not this harness's
 * business and are not implemented here. */
bool pchie_metacognate_system_load_metacognate_pack(pchie_metacognate_system *s, const char *pack_path, pchie_err *err);
/* The pack identity currently recorded on the metacognate slot (loaded == false until
 * a child pack has been loaded). */
const pchie_metacognate_pack_identity *pchie_metacognate_system_metacognate_pack(const pchie_metacognate_system *s);
/* Populate ONE HEMISPHERE slot's pack identity from a .nq2 pack: the same verified
 * NanoTensor stream as the metacognate slot loader, but side-addressed. The pack is
 * streamed and verified end to end, the feed is journaled as a side-tagged
 * PCHIE_META_EV_FEED_HEMI record carrying the pack's path and identity digest, and the
 * verified identity is recorded on that hemisphere's slot
 * (pchie_metacognate_system_hemisphere_pack), so the harness can state, and the journal can
 * prove, which pack sits in which hemisphere. An unverified pack is refused and the
 * slot keeps its previous identity; the other hemisphere is never touched. This is
 * the harness-side record of a seating: directing a live interpreter to bind the
 * pack is pchie_metacognate_system_switch_hemisphere_pack, below. */
bool pchie_metacognate_system_load_hemisphere_pack(pchie_metacognate_system *s, int side, const char *pack_path, pchie_err *err);
/* The pack identity currently recorded on a hemisphere slot (loaded == false until a
 * pack has been loaded into that side, or after that side's interpreter was replaced:
 * a replacement's pack is unknown to the harness until it is named again). NULL for
 * a side that is not PCHIE_IV_LEFT or PCHIE_IV_RIGHT. */
const pchie_metacognate_pack_identity *pchie_metacognate_system_hemisphere_pack(const pchie_metacognate_system *s, int side);
/* DIRECT a hemisphere to bind the named pack. The switch is transactional, in the same
 * verify-then-seal-then-record order as load_hemisphere_pack:
 *   1. the seat policy reads the header (a refusal seals PCHIE_META_EV_SEAT_REFUSED);
 *   2. the pack is streamed and verified end to end (or a verify reuse whose content
 *      check passed, sealed as PCHIE_META_EV_VERIFY_REUSED); a pack that fails here is
 *      refused before the direction is sealed or the interpreter is touched;
 *   3. the direction is sealed (PCHIE_META_EV_LOAD_PACK: side + pack path) and the
 *      interpreter's load_pack op runs; its contract carries the P5 reset duty (the new
 *      pack's first consultation starts clean) and, on failure, the duty to keep the pack
 *      it had;
 *   4. the outcome is sealed (PCHIE_META_EV_LOAD_PACK_DONE: bound or failed, with the
 *      verified identity), so the journal records what happened, not only what was asked;
 *   5. only a bound switch updates the side's recorded identity
 *      (pchie_metacognate_system_hemisphere_pack). A failed load leaves it as it was; if
 *      the outcome itself cannot be sealed the side's identity is cleared (unknown).
 * Refused, with nothing journaled, if the interpreter has no load_pack op. */
bool pchie_metacognate_system_switch_hemisphere_pack(pchie_metacognate_system *s, int side, const char *pack_path, pchie_err *err);
/* Seat policy: allow only packs of one width (4, 6 or 8; 0 lifts the rule) into the two
 * hemisphere seats and the metacognate seat. With a width set, load_hemisphere_pack,
 * load_metacognate_pack and switch_hemisphere_pack call pchie_metacognate_system_check_seat_pack
 * first: it reads the pack header, and a pack of any other width is refused with a plain
 * message and one sealed PCHIE_META_EV_SEAT_REFUSED record, before anything is streamed or bound.
 * The Tensor Pets seat sets 8 (JD, Dec 6, 2026: a U4 pack lets one pack dominate the
 * weights from the first load, so the pet runs on U8 only). False on any other value. */
bool pchie_metacognate_system_require_pack_bits(pchie_metacognate_system *s, int bits, pchie_err *err);

/* Verify once, seat many. With reuse on, the first seat streams and verifies the pack as
 * before; a later seat given the same path takes that verified identity instead of streaming
 * the whole pack again only when the file's size and nanosecond modification time are
 * unchanged AND the pack header read again carries the same identity (generation hash,
 * width, tensor count, tensor bytes, identity digest). The journal says so
 * (PCHIE_META_EV_VERIFY_REUSED, then the seat's usual record); anything else streams and
 * verifies in full. trust_verified hands in a verification from an earlier sitting (a verify
 * cache): it applies the same stamp and header checks and then re-streams the pack body,
 * requiring the streamed generation, byte counts and body digest to match the memo; it is
 * refused otherwise. Reuse within one sitting remains a header-identity check; the body
 * is re-derived at the trust boundary where a verification crosses sittings. --reverify
 * (reuse off) streams every seat. */
void pchie_metacognate_system_reuse_verification(pchie_metacognate_system *s, bool on);
bool pchie_metacognate_system_trust_verified(pchie_metacognate_system *s, const pchie_pack_verify_memo *m, pchie_err *err);
const pchie_pack_verify_memo *pchie_metacognate_system_verify_memo(const pchie_metacognate_system *s);
/* The file's size and modification time (nanoseconds since 1970), as the memo records them. */
bool pchie_pack_file_stamp(const char *path, uint64_t *bytes, uint64_t *mtime_ns);
/* Seal that the link this sitting is about to make to a previous sitting is NOT checked
 * (PCHIE_META_EV_LINK_UNVERIFIED): the previous sitting's number, the head it claims, and a
 * plain reason with no paths or clocks. Called before the linked load, so anyone reading the
 * chain sees the link is asserted rather than replayed. */
bool pchie_metacognate_system_note_unverified_link(pchie_metacognate_system *s, uint64_t prev_sitting,
                                                   const uint8_t claimed_head[32], const char *why, pchie_err *err);
/* Seal that side 'from''s reading was given to side 'to' instead of a second engine run. */
bool pchie_metacognate_system_note_shared_reading(pchie_metacognate_system *s, int from, int to, const uint8_t digest[32],
                                                  const char *why, pchie_err *err);
/* The seats, for the guard below. */
enum { PCHIE_SEAT_LEFT = PCHIE_IV_LEFT, PCHIE_SEAT_RIGHT = PCHIE_IV_RIGHT, PCHIE_SEAT_METACOGNATE = 2 };
/* Guard results: zero is allowed, anything else is a refusal. */
enum { PCHIE_SEAT_OK = 0, PCHIE_SEAT_ERR_WIDTH = 1, PCHIE_SEAT_ERR_UNREADABLE = 2, PCHIE_SEAT_ERR_BAD_SEAT = 3 };
/* The seat guard: may this pack take this seat? Returns PCHIE_SEAT_OK (0) when no width rule
 * is set or the pack's width matches it. Otherwise returns a nonzero PCHIE_SEAT_ERR_* code
 * (WIDTH: wrong width; UNREADABLE: the header cannot be read as a .nq2 pack; BAD_SEAT: seat
 * is not one of the three), sets err to a plain message, and seals one
 * PCHIE_META_EV_SEAT_REFUSED record naming the seat, the required and the found width and
 * the pack path. Nothing is streamed, seated or bound on a refusal. */
int pchie_metacognate_system_check_seat_pack(pchie_metacognate_system *s, int seat, const char *pack_path, pchie_err *err);
/* REPLACE one hemisphere's interpreter with another, live: the exchange is journaled
 * first (PCHIE_META_EV_REPLACE: side, old name, new name), then the old interpreter is
 * destroyed and the new one takes the slot. Everything metacognate-side persists
 * untouched: the journal itself (the chain continues, it does not restart), the
 * pillars and their binding, the feed ports and what was fed through them, the
 * consultation/swap counters, and the metacognate slot. The replaced side's recorded
 * pack identity is cleared (loaded == false): what the new interpreter runs is its
 * own business until a load names it. The incoming interpreter starts under the same
 * law as at init: its first consultation runs swap before interpret, and the P5 duty
 * on that swap is what guarantees it begins over a clean context. The new interpreter
 * must meet the init requirements (swap + interpret); an invalid replacement is
 * refused before anything is journaled or destroyed. The system takes ownership of
 * the new interpreter (its destroy op runs in pchie_metacognate_system_destroy). */
bool pchie_metacognate_system_replace_interpreter(pchie_metacognate_system *s, int side, pchie_rec_interpreter new_interp,
                                          pchie_err *err);
/* Seal the seated child's BIRTHMARK into the journal: lineage_hash_hex is the 64-char
 * hex lineage hash from the child's .birthmark.txt (JD's birthmarking scheme: the two
 * parents' whole-file SHA-256 digests, the child's SHA-256, and the hash binding the
 * trio; see docs/notes/METACOGNATE.md, "Birthmarks"). The hash is journaled as a
 * PCHIE_META_EV_BIRTHMARK record, so the child's parentage becomes part of the harness's
 * own sealed history, replayable like every other event. A malformed hash (not exactly
 * 64 hex characters) is refused and NOTHING is journaled. */
bool pchie_metacognate_system_seal_birthmark(pchie_metacognate_system *sys, const char *lineage_hash_hex);
/* Feed TEXT under the interleaving law: left_text (side PCHIE_IV_LEFT) is bound to the
 * left hemisphere's port only, right_text to the right's only; crossed streams refused.
 * Every call is journaled. */
bool pchie_metacognate_system_feed_text(pchie_metacognate_system *s, const pchie_it_stream *left_text,
                                const pchie_it_stream *right_text, pchie_err *err);
/* Reassemble the full text from the two ports: the METACOGNATE's operation, the only
 * place the whole text exists in the harness. Requires text fed to both hemispheres. */
bool pchie_metacognate_system_rebuild_text(pchie_metacognate_system *s, pchie_buf *out, pchie_err *err);
/* Attach the five pillars to the metacognate (the self lives at this level) and bind
 * them to this system's journal, so every pillar act is chained here. The system does
 * not own the pillars; detach by attaching NULL. */
void pchie_metacognate_system_attach_pillars(pchie_metacognate_system *s, pchie_pillars *pp);
/* Issue a SAMPLE of one pillar to one hemisphere for interpretation: the metacognate
 * extracts up to max_entries entries of the pillar, the hemisphere swaps (exactly once,
 * journaled) and interprets the sample bytes through interpret_sample, and the returned
 * reading lands in *out. The whole event is journaled (PCHIE_META_EV_PILLAR_SAMPLE).
 * Sampling is always metacognate-initiated and metacognate-mediated: this function is
 * the only path by which pillar content reaches a hemisphere. */
bool pchie_metacognate_system_sample_pillar(pchie_metacognate_system *s, int side, pchie_pillar_kind kind, size_t max_entries,
                                    pchie_rec_reading *out, pchie_err *err);
/* Write a full EMOTION vector into the attached pillars: all 34 category intensities
 * (U8, in pchie_pillars_emotion_name order) land through the pillars' typed emotion
 * API, so each write is an ordinary pillar act, sealed by the bound journal under the
 * existing pillar journaling (one PCHIE_PILLAR_EV_PROPOSE record per category; no new
 * metacognate event code). Per JD (Dec 6, 2026) the intensities are computed from the
 * model's own output; the derivation belongs to the future engine adapters, and this
 * seam is where their vector enters the self. Like every pillar set, an intensity is
 * a proposal until the model decides it. Refused when no pillars are attached. If a
 * seal fails mid-vector the update stops there: the categories already written stand
 * (the accepted seal-first corner of the pillars module), the rest are untouched. */
bool pchie_metacognate_system_update_emotion(pchie_metacognate_system *s, const uint8_t values[PCHIE_EMOTION_COUNT],
                                     pchie_err *err);
/* Read the current EMOTION vector at the metacognate level: the 34 intensities in
 * vocabulary order; a category the self has not set reads as 0. False when no pillars
 * are attached. (Each category read is an ordinary journaled pillar read.) */
bool pchie_metacognate_system_emotion(const pchie_metacognate_system *s, uint8_t out[PCHIE_EMOTION_COUNT]);
/* Record ONE HEMISPHERE's emotion contribution into the top-level emotion file (the
 * EMOTION EXCEPTION, JD, Dec 6, 2026): the contribution is sealed FIRST as a
 * PCHIE_META_EV_EMOTION_CONTRIB record carrying the contributing side and the full
 * vector (the pillar journaling cannot carry provenance, so it lives in that record),
 * then the vector is written through the pillars' typed emotion API, one ordinary
 * PROPOSE record per category, exactly as pchie_metacognate_system_update_emotion writes.
 * Propose semantics are unchanged: a contribution is a proposal from that hemisphere;
 * the metacognate's acceptance path is the ordinary pillar accept. A contribution
 * recorded later supersedes an earlier one category by category, through the same
 * typed path. Refused for a bad side or when no pillars are attached. If a seal fails
 * mid-vector the recording stops there (the pillars module's accepted seal-first
 * corner), with the contribution record already sealed. The consultation path calls
 * this for any reading that carries a vector (pchie_rec_reading.has_emotion); if a
 * hemisphere reports emotion in a consultation while no pillars are attached, the
 * answer is refused rather than let the report vanish unrecorded. */
bool pchie_metacognate_system_contribute_emotion(pchie_metacognate_system *s, int side,
                                         const uint8_t values[PCHIE_EMOTION_COUNT], pchie_err *err);
/* The hemisphere-facing half of the exception: read the CURRENT INTEGRATED emotion
 * vector from the top-level emotion file, for the named side. Read-only by
 * construction: *out receives a copy of the recorded vector, no write path to the
 * emotion file exists on the hemisphere side of this API, and the read's journal
 * footprint is ordinary EMOTION READ records only. Both sides read the same
 * integrated record... the file is top-level, not per-hemisphere. False for a bad
 * side or when no pillars are attached. Every OTHER pillar keeps the original law:
 * this getter names EMOTION in its signature and can return nothing else. */
bool pchie_metacognate_system_hemisphere_emotion(const pchie_metacognate_system *s, int side,
                                         uint8_t out[PCHIE_EMOTION_COUNT]);
/* Verify the emotion record and present the interpretation pair in one call: the
 * persisted top-level emotion file in dir is verified against the live emotion
 * pillar (fail-closed parse, canonical digest equality; see
 * pchie_pillars_emotion_file_verify), and on success *emotion_out receives the
 * current vector and *mood_out (the caller's buffer, appended to) receives the MOOD
 * pillar's canonical entry bytes, so the metacognate's interpretation step always
 * sees the welled-up emotion and its own mood together, as a pair.
 * VERIFICATION BOUNDARY, stated plainly: verification here means RECORD INTEGRITY
 * plus PAIRED PRESENTATION, nothing more. This function does NOT judge whether the
 * mood and the emotion agree, and no congruence or consistency score is computed
 * anywhere in the harness: whether a mood fits an emotion is the metacognate model's
 * interpretation to make, not a harness arithmetic to fake. */
bool pchie_metacognate_system_verify_emotion_mood(pchie_metacognate_system *s, const char *dir,
                                          uint8_t emotion_out[PCHIE_EMOTION_COUNT], pchie_buf *mood_out,
                                          pchie_err *err);
/* Issue a MOOD-DIRECTED INTERVENTION to ONE chosen hemisphere (JD, Dec 6, 2026):
 * after the metacognate sets or decides mood, it may direct one side to change what
 * wells up next. The whole act is one sealed record (PCHIE_META_EV_INTERVENTION:
 * side, intent), where intent is a caller-supplied descriptor of at most
 * PCHIE_META_INTERVENTION_INTENT_MAX bytes. HARD BOUNDARY: the intervention writes
 * NOTHING to the emotion file and changes no emotion value; the emotion record
 * changes only when that hemisphere's next contribution arrives and is recorded
 * through the contribution path. The intervention is metacognate-only (no
 * hemisphere-facing form exists) and discloses nothing about the hemisphere's
 * internals: it names a side and states an intent, and that is all it carries.
 * Refused for a bad side, a missing or over-long intent, or when no pillars are
 * attached (an intervention is an act of the self, issued from its mood). */
bool pchie_metacognate_system_intervene(pchie_metacognate_system *s, int side, const char *intent, pchie_err *err);
/* Attach a STATE TABLE to the metacognate (the exact-state machine lives at this
 * level, like the pillars; the system does not own it). Attaching seals the table's
 * identity into the journal (PCHIE_META_EV_STATE_TABLE: name, shape, initial state,
 * sentinel-pair count, and the digest of its cells), so the sealed history states
 * which machine its transitions ran on. If the seal fails the table is NOT attached
 * and false is returned. Detach by attaching NULL (no record: detachment proposes no
 * transition). Re-attaching seals a fresh identity record. */
bool pchie_metacognate_system_attach_state_table(pchie_metacognate_system *s, pchie_state_table *t, pchie_err *err);
/* The attached state table (or NULL). Its current state is the truth for whatever it
 * tracks; read it here, at the metacognate, never inside a hemisphere. */
const pchie_state_table *pchie_metacognate_system_state_table(const pchie_metacognate_system *s);
/* A hemisphere PROPOSES a symbol; the metacognate executes it on the attached state
 * table. This is the only path by which the table's state moves: the proposal names
 * the proposing side, the transition is sealed (PCHIE_META_EV_STATE_TRANSITION: side,
 * symbol, the states crossed, the transition's step ordinal), and *to_out (if given)
 * receives the new state. FAIL CLOSED, under the codebase's clean-refusal semantics
 * (the semantics of the refused pack feed, the malformed birthmark, and the directed
 * load an interpreter cannot take): no table attached, a bad side, an out-of-range
 * symbol, or a SENTINEL cell refuses the proposal BEFORE anything is sealed, leaving
 * the table's state and the journal exactly as they were. A refused proposal is not
 * an event; an executed transition always is. */
bool pchie_metacognate_system_state_propose(pchie_metacognate_system *s, int side, uint32_t symbol, uint32_t *to_out,
                                    pchie_err *err);
/* Run the query loop: query to the metacognate, both hemispheres consulted (swap, then
 * interpret their own stream), the metacognate composes the answer. Requires vision to
 * have been fed to both hemispheres. (A text-only system reassembles text through
 * pchie_metacognate_system_rebuild_text; composing an answer over text feeds is future work.)
 * The answer bytes land in *answer (caller frees with pchie_buf_free). Every step is
 * journaled before the answer is returned. */
bool pchie_metacognate_system_answer(pchie_metacognate_system *s, const char *query, pchie_buf *answer, pchie_err *err);
void pchie_metacognate_system_journal_head(const pchie_metacognate_system *s, uint8_t out[32]);
size_t pchie_metacognate_system_journal_length(const pchie_metacognate_system *s);
void pchie_metacognate_system_destroy(pchie_metacognate_system *s);

#endif
