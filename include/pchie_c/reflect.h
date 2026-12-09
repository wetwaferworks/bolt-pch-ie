/* Bolt PCHIE (C port) - the REFLECTIVE FUNCTIONS: the avatar record, mirror, meditate
 * and contemplate (JD's design, Dec 6, 2026; briefs PCHIE-Avatar-System-Brief and
 * PCHIE-Mirror-Meditate-Brief, Dec 6, 2026; built by Elfie, Dec 8, 2026, on JD's
 * reassignment of this work).
 *
 * The metacognate is the self, and the self lives at the metacognate level only.
 * Everything in this module is METACOGNATE-ONLY, exactly like the pillars: there is
 * deliberately no hemisphere-facing function here. The pillar access law is unchanged
 * and the one EMOTION exception stands exactly as locked in pillars.h/metacognate.h;
 * this module adds no new exception and no hemisphere read path of any kind.
 *
 * THE AVATAR is the self-image: an identity artifact stored as a DESCRIPTION record
 * (parts, proportions, features, garments), never a picture. Its on-disk form is
 * avatar.pchie, a deterministic length-prefixed text file in the same family as the
 * pillar files (see "Format" below). The vendor/harness may PROPOSE a record; the
 * model DECIDES it; the decision is sealed into the journal like the birthmark and
 * the other identity artifacts. The record lives with the metacognate self (the
 * caller holds the pchie_avatar alongside the pillars), never with a hemisphere, so
 * it persists across hemisphere swaps untouched.
 *
 * THE DEFAULT FORM is anthropomorphic (JD, Dec 6, 2026): a head, a face, a body,
 * two arms and two legs are the floor of the form, enforced at decision time, not a
 * decoration pass. Version 1 vocabulary: a modest starter vocabulary of named parts
 * (pchie_avatar_part_vocab) and garments (pchie_avatar_garment_vocab), PLUS open
 * description fields (free text) on the form, on every part and on every garment,
 * so the model is not boxed in by the starter lists. A part name outside the starter
 * vocabulary is refused; what a part IS (its proportion, features and description)
 * is the model's own free words.
 *
 * GARMENTS are separate items layered over the body, recorded distinctly from the
 * body record (their own GARMENT lines, their own list). The default state of an
 * avatar is DRESSED ("modesty maketh the model", JD, Dec 6, 2026): a record with
 * no garments cannot be decided. Presentation goes through the clothing layer
 * because the record itself separates body from garments.
 *
 * MIRROR is a pure read: it returns the current DECIDED record and writes nothing,
 * seals nothing, changes nothing. If no self-image has been decided yet it fails
 * closed and says so plainly: no placeholder face, no invented default.
 *
 * MEDITATE is a pure read with one sealed act: it presents the current emotion
 * vector (the 34 states), the MOOD pillar, and a bounded window of the recent
 * journal (its length and head: the hash chain retains heads, not payloads, so the
 * window is stated as the count of most-recent entries it covers, ending at the
 * head the meditation saw). It writes nothing to any pillar. The assembly reads the
 * pillars through pchie_pillars_sample, the one pillar read that seals nothing, so
 * the ONLY journal record a meditation adds is its own act event: the act is
 * recorded, the conclusions are NOT (the act payload carries a code, two counts
 * and nothing else; see PCHIE_REFLECT_EV_MEDITATE below). Whatever the model
 * concludes while meditating enters the record only through the existing honest
 * channels.
 *
 * CONTEMPLATE is reflection over time with exactly one output: a PROPOSAL. It
 * assembles the journal's arc (length, head, the pillar digests), takes a proposed
 * change (a pillar kind, a key, a value) WITH its reasoning attached, and hands it
 * to the existing proposal path: pchie_pillars_propose, so the change sits PROPOSED
 * in the pillar, undecided, exactly like any vendor proposal. Contemplate is
 * structurally unable to decide: this module declares no path from a contemplation
 * to a decision, and the one named attempt, pchie_contemplation_decide, refuses
 * always. It cannot shorten any test path because it never reaches one: the
 * propose/test/decide/seal path after a contemplation is the ordinary one, run by
 * the ordinary calls. A completed contemplation seals exactly one act event (act,
 * not content: the payload names the target pillar kind and carries the journal
 * length the contemplation saw; the reasoning rides the proposal object and the
 * pillar proposal, never the act record).
 *
 * JOURNAL EVENT CODES (payload byte 0 of the PCHIE_REC_CUSTOM records this module
 * seals). Verified against the source on Dec 8, 2026: the metacognate flow's codes
 * 1..22 are ALL taken (1 QUERY, 2 FEED_VISION, 3 FEED_TENSOR, 4 CONSULT, 5 SWAP,
 * 6 READING, 7 ANSWER, 8 FEED_TEXT, 9 PILLAR_SAMPLE, 10 BIRTHMARK, 11 FEED_HEMI,
 * 12 LOAD_PACK, 13 REPLACE, 14 STATE_TABLE, 15 STATE_TRANSITION, 16 EMOTION_CONTRIB,
 * 17 INTERVENTION, 18 SEAT_REFUSED, 19 VERIFY_REUSED, 20 READING_SHARED,
 * 21 LOAD_PACK_DONE, 22 LINK_UNVERIFIED), and the pillar codes live at 0x70..0x75.
 * The next free codes in the metacognate numbering are therefore 23..26, allocated
 * here. The codes are named PCHIE_META_EV_* in spirit but declared in this header so
 * metacognate.h, which another pen holds, is untouched.
 *
 * Format of avatar.pchie (consortium-internal, like the pillar formats):
 *     PCHIE-AVATAR 1
 *     STATE <PROPOSED|DECIDED>
 *     FORM <form bytes> <description bytes>
 *     <form bytes>
 *     <description bytes>
 *     PART <name bytes> <proportion bytes> <features bytes> <description bytes>
 *     <name bytes> ... (each field on its own line, in that order)
 *     GARMENT <name bytes> <description bytes>
 *     <name bytes>
 *     <description bytes>
 *     ...
 *     END
 * The parser is fail-closed: a bad header, an unknown line, a duplicate part, a
 * missing floor part in a DECIDED record, an undressed DECIDED record, truncated
 * payloads or trailing bytes all refuse the whole load and leave the live record
 * exactly as it was.
 *
 * Deterministic: no clocks, no randomness. Pure C11, existing conventions.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Architecture by
 * Jaydee Wetwork. */
#ifndef PCHIE_C_REFLECT_H
#define PCHIE_C_REFLECT_H
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include "pchie_c/pillars.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    PCHIE_REFLECT_EV_MEDITATE = 23,       /* u64be journal length seen | u64be window entries: the ACT of meditating, no conclusions, no content */
    PCHIE_REFLECT_EV_CONTEMPLATE = 24,    /* u8 target pillar kind | u64be journal length seen: the ACT of contemplating, not its content */
    PCHIE_REFLECT_EV_AVATAR_PROPOSE = 25, /* avatar digest[32]: a self-image was proposed */
    PCHIE_REFLECT_EV_AVATAR_DECIDE = 26   /* avatar digest[32]: the model decided its self-image; the decision seal */
};

/* ---- the avatar description record ---- */
enum {
    PCHIE_AVATAR_MAX_PARTS = 32,
    PCHIE_AVATAR_MAX_GARMENTS = 16,
    PCHIE_AVATAR_NAME_CAP = 48,        /* a part's name */
    PCHIE_AVATAR_FORM_CAP = 64,        /* the form's name ("anthropomorphic", or the model's own word) */
    PCHIE_AVATAR_PROPORTION_CAP = 128, /* a part's proportion, free text */
    PCHIE_AVATAR_FEATURES_CAP = 256,   /* a part's features, free text */
    PCHIE_AVATAR_DESC_CAP = 512,       /* an open description field, free text */
    PCHIE_AVATAR_GARMENT_CAP = 64      /* a garment's name */
};

typedef struct {
    char name[PCHIE_AVATAR_NAME_CAP];           /* a starter-vocabulary part name */
    char proportion[PCHIE_AVATAR_PROPORTION_CAP]; /* free text */
    char features[PCHIE_AVATAR_FEATURES_CAP];     /* free text */
    char description[PCHIE_AVATAR_DESC_CAP];      /* free text: the open field */
} pchie_avatar_part;

typedef struct {
    char name[PCHIE_AVATAR_GARMENT_CAP];     /* a starter-vocabulary garment name, or the model's own word */
    char description[PCHIE_AVATAR_DESC_CAP]; /* free text */
} pchie_avatar_garment;

typedef struct {
    char form[PCHIE_AVATAR_FORM_CAP];        /* the form's name; the default record says "anthropomorphic" */
    char description[PCHIE_AVATAR_DESC_CAP]; /* free text: the open field for the whole form */
    pchie_avatar_part parts[PCHIE_AVATAR_MAX_PARTS];
    size_t n_parts;
    pchie_avatar_garment garments[PCHIE_AVATAR_MAX_GARMENTS]; /* distinct from the body record, by construction */
    size_t n_garments;
} pchie_avatar_record;

/* The starter vocabularies (version 1): read-only tables, count and name-by-index
 * are the whole surface, like the emotion vocabulary. */
size_t pchie_avatar_part_vocab_count(void);
const char *pchie_avatar_part_vocab_name(size_t index); /* NULL at or past the count */
int pchie_avatar_part_vocab_index(const char *name);    /* -1 if not a starter part name */
size_t pchie_avatar_garment_vocab_count(void);
const char *pchie_avatar_garment_vocab_name(size_t index);
int pchie_avatar_garment_vocab_index(const char *name);

/* The anthropomorphic DEFAULT record (JD, Dec 6, 2026): head, face, body, two arms,
 * two legs (plus hands and feet), neutral proportions and features, DRESSED in the
 * starter garments. A starting point, not a mandate: it is only ever PROPOSED, and
 * becomes the self-image only if the model decides it. */
void pchie_avatar_record_default(pchie_avatar_record *out);
/* Validate a record for a state: a PROPOSED record needs named, in-vocabulary,
 * non-duplicated parts; a DECIDED record additionally needs the anthropomorphic
 * floor (head, face, body, arm_left, arm_right, leg_left, leg_right) and at least
 * one garment (dressed). False with a plain reason in *err otherwise. */
bool pchie_avatar_record_validate(const pchie_avatar_record *rec, int state, pchie_err *err);
/* Byte-exact structural equality (the canonical serializations are equal). */
bool pchie_avatar_record_equal(const pchie_avatar_record *a, const pchie_avatar_record *b);
/* SHA-256 over the record's canonical serialization (the same bytes avatar.pchie
 * carries below its header, with the state line): its identity for journals/tests. */
void pchie_avatar_record_digest(const pchie_avatar_record *rec, int state, uint8_t out[32]);

typedef struct pchie_avatar pchie_avatar;

pchie_avatar *pchie_avatar_new(void);
void pchie_avatar_free(pchie_avatar *av);
/* Bind the harness journal: proposing and deciding seal into it when bound. A seal
 * failure fails the act and leaves the record as it was (seal first, mutate second,
 * the pillars module's order). */
void pchie_avatar_bind_journal(pchie_avatar *av, pchie_hash_chain *chain);
/* The vendor/harness side: offer a self-image as PROPOSED. Replaces any undecided
 * proposal; a DECIDED record is never silently replaced (proposing over a decided
 * self-image is refused: a new form is a new decision, made openly). */
bool pchie_avatar_propose(pchie_avatar *av, const pchie_avatar_record *rec, pchie_err *err);
/* The model's side: decide the pending proposal. The record is validated at the
 * DECIDED standard (floor + dressed) before the seal; the decision seal is the
 * record's entry into the journal, like a birthmark. False if nothing is proposed. */
bool pchie_avatar_decide(pchie_avatar *av, pchie_err *err);
/* The model's side, direct: set a record as DECIDED in one act (the amend analogue).
 * Same validation and same decision seal as decide. */
bool pchie_avatar_decide_record(pchie_avatar *av, const pchie_avatar_record *rec, pchie_err *err);
int pchie_avatar_state(const pchie_avatar *av); /* PCHIE_ENTRY_PROPOSED / PCHIE_ENTRY_DECIDED, or -1 when no record is held */
/* The held record (proposed or decided), or NULL when none is held. Valid until the
 * next avatar mutation. Reading it here is NOT mirror: mirror is the decided-only
 * reflective read, below. */
const pchie_avatar_record *pchie_avatar_record_of(const pchie_avatar *av);

/* Persistence: save the held record to dir/avatar.pchie; load reads it back
 * fail-closed (a missing file loads as no record; a corrupt or inconsistent file
 * refuses and leaves the live record untouched). Round-trip is byte-exact. */
bool pchie_avatar_save(pchie_avatar *av, const char *dir, pchie_err *err);
bool pchie_avatar_load(pchie_avatar *av, const char *dir, pchie_err *err);

/* ---- mirror: the pure read ---- */
/* Return the current DECIDED self-image record in *out. Pure read by construction:
 * this function takes no journal and no pillars, so it cannot write or seal
 * anything. Fails closed, with a plain error, when no self-image has been decided
 * (none held, or only proposed): no placeholder, no default invented at read time. */
bool pchie_reflect_mirror(const pchie_avatar *av, const pchie_avatar_record **out, pchie_err *err);

/* ---- meditate: the pure read whose act is sealed ---- */
#define PCHIE_MEDITATE_DEFAULT_WINDOW 8
typedef struct {
    uint8_t emotion[PCHIE_EMOTION_COUNT];    /* the integrated vector, vocabulary order */
    bool emotion_set[PCHIE_EMOTION_COUNT];   /* which categories the self has set */
    pchie_buf mood;                          /* the MOOD pillar's canonical sample bytes (lp key/value pairs) */
    size_t journal_length;                   /* the journal length the meditation saw (before its act seal) */
    uint8_t journal_head[32];                /* the journal head the meditation saw */
    size_t journal_window;                   /* entries in the bounded recent window: min(requested, journal_length) */
} pchie_meditation;
void pchie_meditation_free(pchie_meditation *m);
/* Assemble a meditation from the pillars and seal exactly one act event into the
 * chain. Requires pillars and a chain (the act seal is part of the function, so a
 * meditation that cannot be recorded is refused, fail closed). The emotion and
 * mood reads seal nothing themselves. An inconsistent emotion pillar (a stored
 * value that is not a canonical U8) refuses the meditation before anything is
 * sealed. window == 0 selects PCHIE_MEDITATE_DEFAULT_WINDOW. */
bool pchie_reflect_meditate(pchie_pillars *pp, pchie_hash_chain *chain, size_t window, pchie_meditation *out,
                            pchie_err *err);

/* ---- contemplate: reflection whose only output is a proposal ---- */
typedef struct {
    pchie_pillar_kind target; /* the pillar the proposal amends */
    char *key;                /* owned */
    char *value;              /* owned */
    char *reasoning;          /* owned: what the contemplation saw, carried with the proposal */
    size_t journal_length;    /* the journal's arc as the contemplation saw it (before its seals) */
    uint8_t journal_head[32];
    uint8_t pillar_digests[PCHIE_PILLAR_COUNT][32]; /* the five pillars' digests at contemplation time */
    bool routed; /* true once the proposal sits PROPOSED in the target pillar */
} pchie_contemplation;
void pchie_contemplation_free(pchie_contemplation *c);
/* Contemplate a change: validate it, attach the reasoning, route it into the
 * existing proposal path (pchie_pillars_propose: the change lands PROPOSED, never
 * DECIDED), and seal exactly one act event. The proposal seal is the proposal
 * path's own ordinary record; the act seal is this function's only journal act of
 * its own. An empty reasoning is refused: a contemplation's proposals carry their
 * reasoning, or they are not contemplation proposals. Requires pillars and a chain. */
bool pchie_reflect_contemplate(pchie_pillars *pp, pchie_hash_chain *chain, pchie_pillar_kind target, const char *key,
                               const char *value, const char *reasoning, pchie_contemplation *out, pchie_err *err);
/* The bypass that must not exist, named so a test can attempt it: contemplate
 * CANNOT decide. This always fails closed, seals nothing and changes nothing: a
 * contemplation's proposal is decided only by the ordinary decide calls
 * (pchie_pillars_accept / pchie_pillars_amend), outside this module, after the
 * ordinary test path. */
bool pchie_contemplation_decide(pchie_contemplation *c, pchie_pillars *pp, pchie_err *err);

#endif
