/* Bolt PCHIE (C port) - the FOUR PILLARS: the self files of the model inside the harness
 * (JD's PCHIE notes, Dec 3, 2026): PERSONALITY, PREFERENCES, MEMORY, MOOD. Together they
 * are the penultimate harness's self: who the model is, what it prefers, what it
 * remembers, and its emotional core (the mood file is emotion emulation).
 *
 * Placement is doctrine, not convenience (JD, Dec 5, 2026): the self is the RECOMBINANT
 * model, so the pillars attach at the RECOMBINANT level, never to the hemispheres. The
 * hemispheres are interpreters; the pillars belong to the self.
 *
 * ACCESS LAW (JD, Dec 5, 2026): pillar content can only be READ by the recombinant. There
 * is deliberately no hemisphere-facing read path in this API: the only way pillar content
 * reaches a hemisphere is a SAMPLE the recombinant issues through the recombinant system
 * (pchie_rec_system_sample_pillar in pchie_c/recombinant.h), and a hemisphere never
 * touches these files itself.
 *
 * LAYERING (P6, Dec 5, 2026 review): the pillars are STATE, not authority. The harness
 * constraints (hash chain integrity, decision gating, the access law above) sit outside
 * and above the pillar state: every pillar act is journaled because the chain demands
 * it, not because a pillar asks. Pillar contents are state the recombinant reads; no
 * pillar value, no personality line, preference, memory, or mood, can override a harness
 * constraint, loosen a gate, or excuse an unjournaled act. A pillar can describe who the
 * model is; it cannot rewrite the rules the model runs under.
 *
 * Identity doctrine (JD, Nov 29, 2026): identity and preferences are PROPOSED by the
 * vendor/harness but DECIDED by the model inside. Every entry therefore carries a state:
 * PROPOSED (offered from outside) or DECIDED (the model's own). The model accepts a
 * proposal (accept), amends its pillars directly (amend: the new value is DECIDED), and
 * every mutation is journaled into the harness hash chain when a chain is bound, so the
 * history of the self is replayable like everything else in PCHIE.
 *
 * Formats (consortium-internal; the self-file formats are deliberately unpublished):
 * each pillar is one file, <name>.pchie, a deterministic length-prefixed text format:
 *     PCHIE-PILLAR 1
 *     KIND PERSONALITY
 *     E <PROPOSED|DECIDED> <key bytes> <value bytes>     (one header line per entry,
 *     <key bytes>                                          then the raw key bytes, a
 *     <value bytes>                                        newline, the raw value
 *     ...                                                  bytes, a newline)
 *     END
 * Entries are stored and saved in insertion order; save/load round-trips byte-exactly.
 * MOOD entries are axes: keys name the axis, values are decimal integers in [-100, 100].
 * MEMORY entries are recollections: keys are sequential ids (mem-0001, ...) minted by
 * pchie_pillars_remember; values are the remembered text.
 *
 * Deterministic: no clocks, no randomness; identical operation sequences give identical
 * files and identical journal heads. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer
 * Works. Architecture by Jaydee Wetwork. */
#ifndef PCHIE_C_PILLARS_H
#define PCHIE_C_PILLARS_H
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    PCHIE_PILLAR_PERSONALITY = 0,
    PCHIE_PILLAR_PREFERENCES = 1,
    PCHIE_PILLAR_MEMORY = 2,
    PCHIE_PILLAR_MOOD = 3,
    PCHIE_PILLAR_COUNT = 4
} pchie_pillar_kind;

enum { PCHIE_ENTRY_PROPOSED = 0, PCHIE_ENTRY_DECIDED = 1 };

/* Journal event codes for pillar records (PCHIE_REC_CUSTOM payloads sealed by this
 * module; kept clear of the recombinant flow's codes 1..9). */
enum {
    PCHIE_PILLAR_EV_PROPOSE = 0x70, /* u8 kind | lp(key) | lp(value) */
    PCHIE_PILLAR_EV_ACCEPT = 0x71,  /* u8 kind | lp(key) */
    PCHIE_PILLAR_EV_AMEND = 0x72,   /* u8 kind | lp(key) | lp(value) */
    PCHIE_PILLAR_EV_READ = 0x73,    /* u8 kind | lp(key) */
    PCHIE_PILLAR_EV_LOAD = 0x74,    /* u8 kind | u64be entry count */
    PCHIE_PILLAR_EV_SAVE = 0x75     /* u8 kind | u64be entry count */
};

typedef struct pchie_pillars pchie_pillars;

pchie_pillars *pchie_pillars_new(void);
void pchie_pillars_free(pchie_pillars *pp);

/* Bind the harness journal: after this, every pillar mutation (and read) seals a record
 * into the chain. The recombinant system binds its own journal on attach. */
void pchie_pillars_bind_journal(pchie_pillars *pp, pchie_hash_chain *chain);

/* The vendor/harness side: offer an entry as PROPOSED. The model has not decided it yet. */
bool pchie_pillars_propose(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, pchie_err *err);
/* The model's side: accept a proposed entry, making it DECIDED. False if no such entry. */
bool pchie_pillars_accept(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, pchie_err *err);
/* The model's side: set an entry's value directly (created or replaced); it is DECIDED. */
bool pchie_pillars_amend(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, pchie_err *err);
/* Read one entry (the recombinant's operation; journaled when a chain is bound).
 * On success *value_out points into the pillar (valid until the next mutation) and
 * *state_out, when given, receives PROPOSED or DECIDED. False if absent. */
bool pchie_pillars_get(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char **value_out,
                       int *state_out);
size_t pchie_pillars_count(const pchie_pillars *pp, pchie_pillar_kind kind);

/* MOOD helpers: axes are entries with integer values in [-100, 100]. mood_set is an
 * amendment (the model's own act); mood_get reads the axis, false if unset/unparseable. */
bool pchie_pillars_mood_set(pchie_pillars *pp, const char *axis, int value, pchie_err *err);
bool pchie_pillars_mood_get(pchie_pillars *pp, const char *axis, int *value_out);

/* MEMORY helper: remember a text under the next sequential id; the id lands in id_out
 * (at least 16 bytes) when given. Remembering is an amendment (DECIDED). */
bool pchie_pillars_remember(pchie_pillars *pp, const char *text, char *id_out, size_t id_cap, pchie_err *err);

/* Extract a SAMPLE of a pillar for a hemisphere to interpret: the canonical bytes of the
 * first max_entries entries (length-prefixed key/value pairs). This is the recombinant's
 * extraction, called by the recombinant system; the hemisphere receives only these bytes,
 * never the pillar. */
bool pchie_pillars_sample(const pchie_pillars *pp, pchie_pillar_kind kind, size_t max_entries, pchie_buf *out,
                          pchie_err *err);
/* SHA-256 over a pillar's canonical serialization: its identity for journals and tests. */
void pchie_pillars_digest(const pchie_pillars *pp, pchie_pillar_kind kind, uint8_t out[32]);

/* Persistence: save all four pillars into dir as personality.pchie, preferences.pchie,
 * memory.pchie, mood.pchie; load reads them back (a missing file loads as an empty
 * pillar). Round-trip is byte-exact. */
bool pchie_pillars_save(pchie_pillars *pp, const char *dir, pchie_err *err);
bool pchie_pillars_load(pchie_pillars *pp, const char *dir, pchie_err *err);

#endif
