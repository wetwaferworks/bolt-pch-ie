/* Bolt PCHIE (C port) - the REST & DREAM FUNCTIONS: rest, sleep, dream and wake as
 * native harness operations (JD's design; Gizmo, Architectural Research Addendum
 * v0.3, "Native Rest & Dream Architecture", Dec 8, 2026, plus JD's amendment of
 * the same day; built by Elfie, Dec 8, 2026, on JD's pipeline rule: the C
 * interface first, the web interface ported from it).
 *
 * Dreaming here is OBSERVATIONAL, never actionable, and strictly separate from
 * Project Mjolnir's learning architecture (paper section 10): no weight
 * modification, no memory editing, no learning, no self-directed change. The
 * mechanism is Stochastic Episodic Replay (SER): a seeded, reproducible selection
 * of fragments from a READ-ONLY snapshot of the harness's own journal, recorded
 * as a ledger entry classified DREAM, categorically distinct from Experience
 * and from Ponder (paper section 7). The stochastic excitation of activations
 * (STE, the paper's section 3 formula) is the seated models' layer: this module
 * records the excitation coefficient and the excitation version, and performs
 * the selection; it does not fake a generation. Generated tokens at this layer
 * are zero, and the dream record says so in its own fields.
 *
 * THE STATE MACHINE is the harness's to enforce (paper section 11): the
 * dreamer sits AWAKE, may REST (AWAKE -> RESTING), may SLEEP from rest
 * (RESTING -> SLEEPING), may DREAM at most once inside one sleep
 * (SLEEPING -> DREAMING -> SLEEPING), and WAKES back to ordinary awareness
 * (RESTING|SLEEPING -> WAKING -> AWAKE). DREAMING and WAKING are passed
 * through inside the dream/wake calls; the resting states are the ones a
 * caller observes between calls. Every illegal transition fails closed and
 * seals nothing: dream while awake, sleep while awake or already sleeping,
 * rest while sleeping, a second dream in one sleep, wake while awake.
 *
 * SEAL DISCIPLINE matches the reflective functions: rest, sleep and wake seal
 * their ACTS; dream seals the dream's METADATA (paper section 7's list, at the
 * fidelity this layer knows: ids, model identities and hashes the caller
 * registered, RNG algorithm and seed, window, the selected fragment
 * identifiers in order, alpha, mode, budgets, zero generated tokens, zero
 * duration, termination reason). The experiential journal itself is never
 * written by a dream: dream() reads only the caller's snapshot, and when a
 * journal is bound the snapshot must describe that journal exactly (length,
 * and head where the chain carries a 32-byte head) or the dream is refused.
 * Seal first, mutate second, the pillars module's order: an act that cannot
 * be journaled does not silently succeed. (One named transaction: wake seals
 * its WAKE record and then, after a dreamt sleep, its PONDER OWED citation.
 * The wake is a recoverable transaction: once the WAKE seal lands, the
 * dreamer holds the pending operation, identified by the sleep and the dream
 * it belongs to, and a retry of wake() resumes that operation at the
 * outstanding citation instead of sealing WAKE again, so WAKE is sealed
 * exactly once per waking however many attempts completion takes. If the
 * citation seal fails the wake is reported failed and unmutated, and the
 * landed WAKE seal stands as the honest record of the attempt and of the
 * outstanding debt: the journal alone (a dreamt WAKE with no citation after
 * it, and the DREAM record it belongs to) shows exactly what is owed.)
 *
 * NO PATH FROM DREAM TO ACTION exists by construction: this module declares
 * no callback into activity execution, holds no pillar pointer, and its one
 * named attempt, pchie_dream_attempt_action, refuses always, so a test can
 * try it. A dream also cannot modify preferences or emotional state: the
 * module never sees the pillars.
 *
 * JD'S AMENDMENT (Dec 8, 2026): immediately upon waking, if a dream has
 * occurred, ponder is called with the dream's output as the input. ponder()
 * is not yet a native operation, so wake() does the honest part this layer
 * can do: after a dreamt sleep it seals a PONDER OWED record (event 31,
 * classified PONDER) citing the dream id, sequenced immediately after the
 * WAKE record, and reports the debt in the wake result. Nothing here fakes
 * a ponder execution; when a native ponder lands it discharges exactly this
 * citation. Event 31 is therefore allocated in the dream module as the first
 * ponder-family code; a future ponder module must cite this reservation.
 *
 * JOURNAL EVENT CODES (payload byte 0 of the PCHIE_REC_CUSTOM records this
 * module seals). The reflective allocation took 23..26; the next free codes
 * in the metacognate numbering are 27..31, allocated here and declared in
 * this header so metacognate.h, which another pen holds, is untouched.
 *
 * Deterministic: no clocks, no ambient randomness; the only stochastic
 * element is the caller-seeded mulberry32 stream inside dream(). Duration
 * fields are recorded as zero because this layer takes no clock readings;
 * wall-clock duration is the caller's to annotate outside the seal.
 * Pure C11, existing conventions.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Architecture by
 * Jaydee Wetwork. */
#ifndef PCHIE_C_DREAM_H
#define PCHIE_C_DREAM_H
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    PCHIE_DREAM_EV_REST = 27,        /* u64be max_duration_ms: the ACT of resting, with its bound */
    PCHIE_DREAM_EV_SLEEP = 28,       /* u64be sleep id | u64be max_duration_ms: the ACT of sleeping */
    PCHIE_DREAM_EV_DREAM = 29,       /* the dream's METADATA record, layout at pchie_dreamer_dream below */
    PCHIE_DREAM_EV_WAKE = 30,        /* u64be sleep id (0 from rest) | u8 dreamt: the ACT of waking */
    PCHIE_DREAM_EV_PONDER_OWED = 31  /* u64be dream id | u64be sleep id: JD's amendment; classified PONDER */
};

/* The cognitive states (paper sections 2 and 6). DREAMING and WAKING are
 * transient inside their calls; AWAKE, RESTING and SLEEPING are the states a
 * caller observes between calls. */
enum {
    PCHIE_DREAM_STATE_AWAKE = 0,
    PCHIE_DREAM_STATE_RESTING = 1,
    PCHIE_DREAM_STATE_SLEEPING = 2,
    PCHIE_DREAM_STATE_DREAMING = 3,
    PCHIE_DREAM_STATE_WAKING = 4
};

/* The research modes (paper section 9). */
enum {
    PCHIE_DREAM_MODE_REST_ONLY = 0,     /* DREAM-00: rest without dream inference; dream() refuses in this mode */
    PCHIE_DREAM_MODE_CHRONOLOGICAL = 1, /* DREAM-01: chronological experiential replay */
    PCHIE_DREAM_MODE_RANDOM = 2,        /* DREAM-02: randomized experiential fragment replay */
    PCHIE_DREAM_MODE_RANDOM_EXCITED = 3 /* DREAM-03: randomized fragments + the recorded excitation coefficient */
};

/* Termination reasons carried in the dream record. */
enum {
    PCHIE_DREAM_TERM_COMPLETED = 0, /* the selection filled its (possibly alpha-jittered) count */
    PCHIE_DREAM_TERM_BUDGET = 1     /* the eligible pool ran out before the count was filled */
};

/* Hemisphere execution policy: recorded in the dream result and honored by
 * the engine layer above this one; the selection itself is the metacognate's. */
enum {
    PCHIE_DREAM_HEMI_METACOGNATE = 0,
    PCHIE_DREAM_HEMI_BOTH = 1,
    PCHIE_DREAM_HEMI_LEFT = 2,
    PCHIE_DREAM_HEMI_RIGHT = 3
};

/* Excitation algorithm version recorded in every dream record. Version 1 is
 * SER selection only: the coefficient is recorded and shapes the selection
 * (mode 3); STE activation excitation is not applied at this layer. */
#define PCHIE_DREAM_EXC_VERSION 1
/* The RNG algorithm recorded in every dream record, by name. */
#define PCHIE_DREAM_RNG_NAME "mulberry32"

/* The DREAM seal's layout versions. Layout 1 is the original layout
 * documented at pchie_dreamer_dream below: it carries no layout byte, and
 * a parser identifies it exactly... walking the layout-1 body lands on
 * the payload's end. It is the layout of every DREAM record sealed before
 * the layout-2 step, and those records are never rewritten. Layout 1 does
 * not record the fragment-length ceiling (Crew B2's finding F-1), so a
 * ceiling-filtered layout-1 dream's derivation cannot be re-verified from
 * the journal alone; a verifier reports that as PARTIAL derivation
 * coverage, naming the unrecorded ceiling, never as full coverage and
 * never as a forgery. Layout 2 is layout 1's byte sequence followed by
 * the derivation extension block below; new dreams are sealed in layout
 * 2, and a parser accepts both. Any other remainder after the layout-1
 * body is not a well-formed DREAM record. (The layout-2 step: Crew BL,
 * Dec 11, 2026, on Gizmo's GZ-08; the constants are allocated here in
 * bolt first, and the ports take them from bolt.) */
#define PCHIE_DREAM_LAYOUT_ORIGINAL 1
#define PCHIE_DREAM_LAYOUT_VERSION 2
/* The derivation algorithm version the extension block records: the
 * selection method a verifier replays (the mulberry32 stream and its
 * seed fold, the eligibility filter, the three modes' semantics, all as
 * documented in this header). Version 1 is the method as first sealed. A
 * record naming any other derivation version is not auditable here: its
 * method is undefined, and a verifier refuses it rather than guessing. */
#define PCHIE_DREAM_DERIVATION_VERSION 1
/* The derivation extension block, appended by layout 2 after the
 * termination reason: u8 layout version (PCHIE_DREAM_LAYOUT_VERSION) |
 * u8 derivation version (PCHIE_DREAM_DERIVATION_VERSION) | u64be max
 * fragment length (the config's ceiling as applied; 0 = no ceiling) |
 * u64be wanted fragment count (as applied: after the 0-default and the
 * MAX_FRAGMENTS clamp, before any mode-3 alpha jitter) | u64be window
 * floor (the window's lower boundary as an absolute journal index; the
 * upper boundary is the snapshot journal length the body already
 * carries). These are the derivation inputs layout 1 never recorded;
 * with them a layout-2 dream's derivation re-verifies from the journal
 * alone, ceiling-filtered dreams included. */
enum { PCHIE_DREAM_EXT_BYTES = 26 };

enum {
    PCHIE_DREAM_MAX_FRAGMENTS = 64, /* the most fragments one dream may select */
    PCHIE_DREAM_DEFAULT_FRAGMENTS = 6,
    PCHIE_DREAM_MAX_MODELS = 3, /* left, right, metacognate */
    PCHIE_DREAM_MODEL_NAME_CAP = 64
};
enum { PCHIE_DREAM_MODEL_LEFT = 0, PCHIE_DREAM_MODEL_RIGHT = 1, PCHIE_DREAM_MODEL_META = 2 };

typedef struct {
    uint64_t max_duration_ms; /* the rest's bound, recorded in the act seal; 0 = caller-managed */
} pchie_rest_config;

typedef struct {
    uint64_t max_duration_ms; /* sleep is a BOUNDED state (paper section 2): must be nonzero */
} pchie_sleep_config;

typedef struct {
    int mode;                    /* PCHIE_DREAM_MODE_* */
    size_t window;               /* journal records back from the snapshot tip to consider; 0 = the whole snapshot */
    size_t fragment_count;       /* fragments wanted; 0 selects PCHIE_DREAM_DEFAULT_FRAGMENTS */
    size_t max_fragment_len;     /* a fragment's journal payload ceiling in bytes; 0 = no limit */
    double alpha;                /* the excitation coefficient (paper section 3); mode 3 only, >= 0 */
    size_t max_generated_tokens; /* budget, recorded; generation is the engine layer's, never this module's */
    uint64_t max_duration_ms;    /* budget, recorded; this layer takes no clock readings */
    int hemisphere_policy;       /* PCHIE_DREAM_HEMI_*, recorded */
} pchie_dream_config;

/* One experiential fragment as the caller knows it: its journal index (the
 * identifier the dream record cites) and its journal payload length (the only
 * size fact the eligibility filter needs; the chain retains heads, not
 * payloads, so contents are never handed to this module at all). */
typedef struct {
    uint64_t journal_index;
    uint32_t payload_len;
} pchie_episodic_fragment;

/* A READ-ONLY view of the journal's recent history (the paper's
 * EpisodicSnapshot). Fragments are in ascending journal order. There is no
 * non-const path from this module back into the journal: the snapshot is
 * borrowed, never stored, never written through. */
typedef struct {
    const pchie_episodic_fragment *fragments;
    size_t count;
    size_t journal_length;   /* the journal length the snapshot was taken at */
    uint8_t journal_head[32]; /* the journal head the snapshot was taken at */
} pchie_episodic_snapshot;

typedef struct {
    uint64_t max_duration_ms;
    size_t journal_length; /* the journal length after the act seal */
} pchie_rest_result;

typedef struct {
    uint64_t sleep_id;
    uint64_t max_duration_ms;
    size_t journal_length;
} pchie_sleep_result;

typedef struct {
    uint64_t dream_id;
    uint64_t sleep_id;
    int mode;
    uint64_t seed;
    double alpha;        /* the coefficient as recorded (milli precision in the seal) */
    size_t window;       /* the window as applied */
    size_t eligible;     /* fragments eligible in the snapshot under the config */
    size_t n_fragments;  /* fragments selected, in dream order */
    uint64_t fragment_index[PCHIE_DREAM_MAX_FRAGMENTS]; /* the selected journal indices, in order */
    size_t generated_tokens;                            /* always 0 at this layer, recorded honestly */
    int termination;                                    /* PCHIE_DREAM_TERM_* */
    int hemisphere_policy;
    size_t journal_length; /* the journal length after the dream seal */
} pchie_dream_result;

typedef struct {
    uint64_t sleep_id;   /* the sleep woken from; 0 when waking from rest */
    bool dreamt;         /* a dream occurred in that sleep */
    bool ponder_owed;    /* JD's amendment: a PONDER OWED citation was sealed at this wake */
    uint64_t dream_id;   /* the dream the citation names; 0 when no dream occurred */
    size_t journal_length;
} pchie_wake_result;

typedef struct pchie_dreamer pchie_dreamer;

pchie_dreamer *pchie_dreamer_new(void);
void pchie_dreamer_free(pchie_dreamer *d);
/* Bind the harness journal: the four operations seal into it when bound. A
 * seal failure fails the act and leaves the state as it was (seal first,
 * mutate second). Unbound, the operations run unsealed, the avatar module's
 * convention. */
void pchie_dreamer_bind_journal(pchie_dreamer *d, pchie_hash_chain *chain);
/* Register a seated model's identity for the dream records (paper section 7:
 * model identities and hashes, where the harness knows them). Slot is
 * PCHIE_DREAM_MODEL_LEFT/RIGHT/META; digest is the model's identity hash
 * (a pack generation hash, in the caller's terms). Registering the same
 * slot again replaces it. */
bool pchie_dreamer_set_model(pchie_dreamer *d, int slot, const char *name, const uint8_t digest[32], pchie_err *err);
int pchie_dreamer_state(const pchie_dreamer *d); /* PCHIE_DREAM_STATE_*, or -1 for no dreamer */

/* rest(): AWAKE -> RESTING. Seals one REST act event (27). */
bool pchie_dreamer_rest(pchie_dreamer *d, const pchie_rest_config *cfg, pchie_rest_result *out, pchie_err *err);
/* sleep(): RESTING -> SLEEPING. The config's bound must be nonzero. Seals
 * one SLEEP act event (28) carrying the new sleep id. One sleep interval
 * admits at most one dream. */
bool pchie_dreamer_sleep(pchie_dreamer *d, const pchie_sleep_config *cfg, pchie_sleep_result *out, pchie_err *err);
/* dream(): SLEEPING -> DREAMING -> SLEEPING, at most once per sleep. Takes
 * the read-only snapshot, the config and the caller's seed; selects the
 * fragments reproducibly (same snapshot, same config, same seed: the same
 * selection, in the same order) and seals exactly one DREAM record (29)
 * in layout 2 (PCHIE_DREAM_LAYOUT_VERSION):
 *   code | u64be dream id | u64be sleep id | u8 mode | lp rng name |
 *   u64be seed | u64be window | u64be snapshot journal length |
 *   snapshot head[32] | u32be alpha milli | u8 excitation version |
 *   u8 model count, then per model lp name | digest[32] |
 *   u16be fragment count, then per fragment u64be journal index |
 *   u64be generated tokens (0 at this layer) | u64be duration ms (0: no
 *   clock at this layer) | u8 termination reason |
 *   the derivation extension block (PCHIE_DREAM_EXT_BYTES): u8 layout
 *   version | u8 derivation version | u64be max fragment length |
 *   u64be wanted fragment count | u64be window floor.
 * Layout 1 (PCHIE_DREAM_LAYOUT_ORIGINAL) is the same record without the
 * extension block; records sealed in it stand as sealed, and parsers
 * accept both layouts.
 * Mode DREAM-00 refuses: rest without dream inference makes no dream.
 * Mode 1 takes the most recent eligible fragments chronologically; mode 2
 * draws without replacement from the seeded stream; mode 3 first jitters
 * the wanted count by round(alpha * 6 * (2u - 1)) clamped to [1, MAX], then
 * perturbs each candidate's pool position by a seeded offset of up to
 * +/- alpha * 25% of the pool before drawing, the web room's documented
 * alpha semantics carried to the native layer. The dream record is
 * terminal: nothing in this module can act on it. */
bool pchie_dreamer_dream(pchie_dreamer *d, const pchie_episodic_snapshot *history, const pchie_dream_config *cfg,
                         uint64_t seed, pchie_dream_result *out, pchie_err *err);
/* wake(): RESTING|SLEEPING -> AWAKE. Seals one WAKE act event (30). After a
 * dreamt sleep it additionally seals the PONDER OWED citation (31) naming
 * the dream, JD's amendment sequenced at the wake, and reports it in the
 * result; after a dreamless sleep or a rest it seals the WAKE record only. */
bool pchie_dreamer_wake(pchie_dreamer *d, pchie_wake_result *out, pchie_err *err);
/* The bypass that must not exist, named so a test can attempt it: a dream
 * CANNOT act. This always fails closed, seals nothing and changes nothing:
 * dream output is observationally available only, and any use of it goes
 * through the waking mind's ordinary operations (the wake citation first). */
bool pchie_dream_attempt_action(const pchie_dream_result *dream, const char *action, pchie_err *err);

#endif
