/* Bolt PCHIE (C port) - the FIVE PILLARS: the self files of the model inside the harness
 * (JD's PCHIE notes, Dec 3, 2026; the fifth pillar added Dec 6, 2026): PERSONALITY,
 * PREFERENCES, MEMORY, MOOD, EMOTION. Together they are the penultimate harness's self:
 * who the model is, what it prefers, what it remembers, its temperamental core (the
 * mood file, axes in [-100, 100]), and its emotional state (the emotion file: the 34
 * affective categories of the literature, each an unsigned byte 0..255).
 *
 * Placement is doctrine, not convenience (JD, Dec 5, 2026): the self is the METACOGNATE
 * model, so the pillars attach at the METACOGNATE level, never to the hemispheres. The
 * hemispheres are interpreters; the pillars belong to the self.
 *
 * ACCESS LAW (JD, Dec 5, 2026): pillar content can only be READ by the metacognate. There
 * is deliberately no hemisphere-facing read path in this API: the only way pillar content
 * reaches a hemisphere is a SAMPLE the metacognate issues through the metacognate system
 * (pchie_metacognate_system_sample_pillar in pchie_c/metacognate.h), and a hemisphere never
 * touches these files itself.
 *
 * THE ONE EXCEPTION (JD, Dec 6, 2026): the EMOTION pillar is a top-level file whose
 * values originate from the HEMISPHERE-level models. A hemisphere may CONTRIBUTE its
 * own emotion vector (recorded by the metacognate through the metacognate system, with
 * per-side provenance in the journal) and may READ the integrated vector back,
 * read-only, through pchie_metacognate_system_hemisphere_emotion. There is no hemisphere write
 * path to the emotion file, and no hemisphere access of any kind, read or write, to
 * the other four pillars: the exception is EMOTION's alone, and it is implemented in
 * the metacognate system, not here... this module's API remains metacognate-only.
 *
 * LAYERING (P6, Dec 5, 2026 review): the pillars are STATE, not authority. The harness
 * constraints (hash chain integrity, decision gating, the access law above) sit outside
 * and above the pillar state: every pillar act is journaled because the chain demands
 * it, not because a pillar asks. Pillar contents are state the metacognate reads; no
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
 * EMOTION entries are a fixed vocabulary: keys are exactly the 34 category names of
 * pchie_pillars_emotion_name, values are canonical decimal integers in [0, 255] (a U8
 * intensity per category). The parser enforces both halves on load, fail-closed: an
 * unknown category key or an out-of-range/non-canonical value refuses the whole load.
 *
 * Deterministic: no clocks, no randomness; identical operation sequences give identical
 * files and identical journal heads. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer
 * Works. Architecture by Jaydee Wetwork. */
#ifndef PCHIE_C_PILLARS_H
#define PCHIE_C_PILLARS_H
/* Largest pillar file a load accepts; a bigger file is refused (Dec 30, 2026 review). */
#define PCHIE_PILLAR_FILE_MAX (64ul * 1024ul * 1024ul)
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum
{
	PCHIE_PILLAR_PERSONALITY = 0,
	PCHIE_PILLAR_PREFERENCES = 1,
	PCHIE_PILLAR_MEMORY = 2,
	PCHIE_PILLAR_MOOD = 3,
	PCHIE_PILLAR_EMOTION = 4,
	PCHIE_PILLAR_COUNT = 5
} pchie_pillar_kind;

enum
{
	PCHIE_ENTRY_PROPOSED = 0,
	PCHIE_ENTRY_DECIDED = 1
};

/* Journal event codes for pillar records (PCHIE_REC_CUSTOM payloads sealed by this
 * module; kept clear of the metacognate flow's codes 1..9). */
enum
{
	PCHIE_PILLAR_EV_PROPOSE = 0x70, /* u8 kind | lp(key) | lp(value) */
	PCHIE_PILLAR_EV_ACCEPT = 0x71,	/* u8 kind | lp(key) */
	PCHIE_PILLAR_EV_AMEND = 0x72,	/* u8 kind | lp(key) | lp(value) */
	PCHIE_PILLAR_EV_READ = 0x73,	/* u8 kind | lp(key) */
	PCHIE_PILLAR_EV_LOAD = 0x74,	/* u8 kind | u64be entry count [| prev sitting head[32], linked loads only] */
	PCHIE_PILLAR_EV_SAVE = 0x75		/* u8 kind | u64be entry count */
};

typedef struct pchie_pillars pchie_pillars;

pchie_pillars *pchie_pillars_new(void);
void pchie_pillars_free(pchie_pillars *pp);

/* Bind the harness journal: after this, every pillar mutation (and read) seals a record
 * into the chain. The metacognate system binds its own journal on attach. */
void pchie_pillars_bind_journal(pchie_pillars *pp, pchie_hash_chain *chain);

/* The vendor/harness side: offer an entry as PROPOSED. The model has not decided it yet. */
bool pchie_pillars_propose(
	pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, pchie_err *err);
/* The model's side: accept a proposed entry, making it DECIDED. False if no such entry. */
bool pchie_pillars_accept(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, pchie_err *err);
/* The model's side: set an entry's value directly (created or replaced); it is DECIDED. */
bool pchie_pillars_amend(pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char *value, pchie_err *err);
/* Read one entry (the metacognate's operation; journaled when a chain is bound).
 * On success *value_out points into the pillar (valid until the next mutation) and
 * *state_out, when given, receives PROPOSED or DECIDED. False if absent. */
bool pchie_pillars_get(
	pchie_pillars *pp, pchie_pillar_kind kind, const char *key, const char **value_out, int *state_out);
size_t pchie_pillars_count(const pchie_pillars *pp, pchie_pillar_kind kind);

/* MOOD helpers: axes are entries with integer values in [-100, 100]. mood_set is an
 * amendment (the model's own act); mood_get reads the axis, false if unset/unparseable. */
bool pchie_pillars_mood_set(pchie_pillars *pp, const char *axis, int value, pchie_err *err);
bool pchie_pillars_mood_get(pchie_pillars *pp, const char *axis, int *value_out);

/* MEMORY helper: remember a text under the next sequential id; the id lands in id_out
 * (at least 16 bytes) when given. Remembering is an amendment (DECIDED). */
bool pchie_pillars_remember(pchie_pillars *pp, const char *text, char *id_out, size_t id_cap, pchie_err *err);

/* EMOTION: the 34 affective categories, each carried as a U8 intensity in [0, 255].
 * The vocabulary is Cowen et al.'s category set, the human-rating categories of the
 * 2,180-video affective corpus, as used by Du et al., "Bridging the behavior-neural
 * gap" (arXiv:2509.24298) and Lu et al., "Multimodal large language models converge
 * on the humanlike geometry of abstract emotion" (Nature Machine Intelligence):
 * the geometry those papers measure is organized first along these categories.
 * (The same source's 14 affective dimensions... valence, arousal, effort, safety,
 * fairness, identity, control, approach, attention, obstruction, dominance,
 * commitment, certainty, upswing... are the dimensional half of that geometry; in
 * PCHIE they inform the MOOD pillar's axes and are not a separate file.)
 * The table is read-only: count and name-by-index are the whole surface. */
enum
{
	PCHIE_EMOTION_COUNT = 34
};
size_t pchie_pillars_emotion_count(void);			  /* always PCHIE_EMOTION_COUNT */
const char *pchie_pillars_emotion_name(size_t index); /* NULL at or past the count */
int pchie_pillars_emotion_index(const char *name);	  /* -1 if not a category */

/* EMOTION typed access: set/get one category's intensity as a byte. The byte is
 * stored through the ordinary entry machinery as its canonical decimal text under
 * the category's canonical key, so the .pchie file format is unchanged. A set is a
 * PROPOSAL (the propose verb): the intensity sits PROPOSED until the model decides
 * it with pchie_pillars_accept, exactly as every other pillar entry is treated; a
 * get refuses an absent category, an unparseable stored value, or a stored value
 * outside [0, 255]. An unknown category name is refused by both. */
bool pchie_pillars_emotion_set(pchie_pillars *pp, const char *category, uint8_t value, pchie_err *err);
bool pchie_pillars_emotion_get(pchie_pillars *pp, const char *category, uint8_t *value_out);

/* Extract a SAMPLE of a pillar for a hemisphere to interpret: the canonical bytes of the
 * first max_entries entries (length-prefixed key/value pairs). This is the metacognate's
 * extraction, called by the metacognate system; the hemisphere receives only these bytes,
 * never the pillar. */
bool pchie_pillars_sample(
	const pchie_pillars *pp, pchie_pillar_kind kind, size_t max_entries, pchie_buf *out, pchie_err *err);
/* SHA-256 over a pillar's canonical serialization: its identity for journals and tests. */
void pchie_pillars_digest(const pchie_pillars *pp, pchie_pillar_kind kind, uint8_t out[32]);

/* Persistence: save all five pillars into dir as personality.pchie, preferences.pchie,
 * memory.pchie, mood.pchie, emotion.pchie; load reads them back (a missing file loads
 * as an empty pillar). Round-trip is byte-exact. */
bool pchie_pillars_save(pchie_pillars *pp, const char *dir, pchie_err *err);
bool pchie_pillars_load(pchie_pillars *pp, const char *dir, pchie_err *err);
/* Loads without consulting pillars.manifest: for the pet session, whose checkpoint
 * has already settled which generation the files on disk belong to. */
bool pchie_pillars_load_as_is(pchie_pillars *pp, const char *dir, pchie_err *err);
bool pchie_pillars_load_linked_as_is(pchie_pillars *pp, const char *dir, const uint8_t prev_head[32], pchie_err *err);
/* A LINKED load, for a new sitting of the same self (Tensor Pets, Dec 6, 2026): the same
 * parse as pchie_pillars_load, but every pillar seals its PCHIE_PILLAR_EV_LOAD record, a
 * missing file included (count 0), and each record carries the previous sitting's final
 * journal head after the count: u8 kind | u64be entry count | prev head[32]. A fresh
 * chain therefore names the chain it continues, so sittings link like blocks. Requires a
 * bound journal; a seal failure fails the load. (Since Dec 7, 2026 the plain load and the
 * save also fail on a seal failure when a journal is bound; code review M3.) */
bool pchie_pillars_load_linked(pchie_pillars *pp, const char *dir, const uint8_t prev_head[32], pchie_err *err);
/* Verify the persisted EMOTION record (the top-level emotion file in dir) against the
 * live emotion pillar: the file is parsed fail-closed into a scratch pillar (an unknown
 * category or a non-canonical value refuses, exactly as at load) and its canonical
 * digest must equal the live pillar's digest, so a tampered file fails even when the
 * tamper keeps the format valid. A missing file verifies only against a live emotion
 * pillar that is likewise empty. This is an integrity check on the RECORD; it says
 * nothing about whether the intensities are right, only that the file on disk is the
 * state the harness holds. */
bool pchie_pillars_emotion_file_verify(const pchie_pillars *pp, const char *dir, pchie_err *err);

#endif
