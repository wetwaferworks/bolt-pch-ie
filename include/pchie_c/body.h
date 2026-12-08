/* Bolt PCHIE (C port) - the STRUCTURED BODY SCHEMA: the AvatarState the harness
 * holds for the seated self's body, including the harness-held AnimState (Gizmo's
 * Modular Character Body System brief v0.1, Dec 8, 2026, sections 2, 6 and 7;
 * the AnimState and its harness bootstrap are JD's direction, Dec 8, 2026: a body
 * state and an animation state of walking around, bootstrapped INSIDE the
 * harness; built by Elfie, Dec 8, 2026, Stage A of JD's C-first pipeline).
 *
 * The body is the visible representation of the self's interaction with its
 * environment: the harness determines the activity, the environment executes it,
 * the body represents it, the ledger records it. This module is the harness side
 * of that sentence: a structured, journal-aware body state. It renders nothing.
 * The web layer READS this state and represents it; it does not own it.
 *
 * Like the avatar record it extends, the body state is METACOGNATE-ONLY: it
 * lives with the metacognate self (the caller holds the pchie_body alongside the
 * pillars and the avatar), never with a hemisphere, and persists across
 * hemisphere swaps untouched. This module adds no hemisphere read path.
 *
 * THE ANIMSTATE is a first-class part of the AvatarState: current animation clip
 * id, frame index, facing direction, posture, position, and a deterministic
 * tick. The HARNESS bootstraps it: on session open (pchie_body_open), if no
 * body/animation state exists yet, the harness initializes a neutral bootstrap
 * AnimState (standing idle at the home position) and seals that bootstrap as a
 * journal event, so the body's first state is a harness fact, not a page
 * invention. Opening an already-initialized body seals nothing and changes
 * nothing. Frame advancement is driven by the harness's deterministic activity
 * execution: pchie_body_tick advances the tick, and the frame index is a pure
 * function of the ticks elapsed in the current clip (see the clip table), so
 * the same activity script always produces the same frame sequence. Walking is
 * a sequence of pchie_body_step updates (position, facing, frame) recorded at
 * the environment's tick granularity: each step seals one BODY_STATE event.
 * Frame phase alone (ticks with no position or state change) seals nothing:
 * it is derived from the tick, and the next seal's payload carries the tick,
 * anchoring replay. Inference never advances a frame; the renderer never
 * advances a frame; both only read.
 *
 * APPEARANCE AUTHORITY (brief section 6): the DECIDED avatar record (reflect.h)
 * remains the one authoritative appearance. The body state REFERENCES it: it
 * holds no appearance of its own, invents none, and caches none. Before any
 * decision exists, every appearance read through this module reports UNDECIDED
 * (the bootstrap body may be used for navigation, exactly as the brief allows,
 * but it is never represented as an engine-confirmed self-image), and the
 * mirror-grade read (pchie_body_appearance) fails closed exactly like
 * pchie_reflect_mirror. When a record is decided, the body's appearance fields
 * are populated FROM the record at read time, so a later decision (an outfit
 * change through the same Propose/Decide path) is reflected without any second
 * write. Outfit changes therefore seal through the existing AVATAR_DECIDE (26);
 * this module takes no outfit event code of its own.
 *
 * READS ARE PURE (like mirror): a snapshot takes no journal, seals nothing and
 * changes nothing. CHANGES THAT MATTER seal: a posture/activity/facing/
 * animation transition applied through pchie_body_apply, and each walking step,
 * seal one BODY_STATE event (seal first, mutate second, the pillars module's
 * order) when a journal is bound. The emotional expression is derived
 * representation (brief section 5): it is composed from the authoritative
 * emotion vector by a pure function, stored as a cache, and NEVER sealed and
 * NEVER written back: the emotion system stays authoritative and this module
 * cannot modify it (the compose function takes const arrays and has no pillar
 * handle at all).
 *
 * JOURNAL EVENT CODES: the reflective functions took 23..26 and the rest/dream
 * functions take 27..31 (27..30 plus 31 PONDER_OWED, ratified by the main desk,
 * Dec 8, 2026). This module takes the next two: 32 BODY_STATE and 33
 * BODY_BOOTSTRAP. No OUTFIT_DECIDE code is taken: outfits live in the avatar
 * record and their decisions already seal as 26.
 *
 * Deterministic: no clocks, no randomness. Pure C11, existing conventions.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Architecture by
 * Jaydee Wetwork. */
#ifndef PCHIE_C_BODY_H
#define PCHIE_C_BODY_H
#include "pchie_c/chain.h"
#include "pchie_c/common.h"
#include "pchie_c/pillars.h"
#include "pchie_c/reflect.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    PCHIE_BODY_EV_STATE = 32,    /* u32be field mask | i32be pos_x | i32be pos_y | u8 facing | u8 posture |
                                    u8 activity | u8 animation | u64be tick: the RESULTING state after a
                                    transition or a walking step */
    PCHIE_BODY_EV_BOOTSTRAP = 33 /* i32be pos_x | i32be pos_y | u8 facing | u8 posture | u8 activity |
                                    u8 animation: the harness-bootstrapped first AnimState */
};

/* ---- the vocabularies of the schema (read-only tables, like the emotion
 * vocabulary: count and name-by-index are the whole surface) ---- */

/* FacingDirection: four-directional, brief section 3. */
typedef enum {
    PCHIE_FACING_DOWN = 0,
    PCHIE_FACING_LEFT = 1,
    PCHIE_FACING_RIGHT = 2,
    PCHIE_FACING_UP = 3,
    PCHIE_FACING_COUNT = 4
} pchie_facing;

/* Posture: the body's physical attitude. Walking is an activity/animation, not
 * a posture: a walking body stands. */
typedef enum {
    PCHIE_POSTURE_STANDING = 0,
    PCHIE_POSTURE_SITTING = 1,           /* at a desk, on a chair */
    PCHIE_POSTURE_KNEELING = 2,          /* beside the cat, at the litter box */
    PCHIE_POSTURE_LYING = 3,             /* resting or sleeping in bed */
    PCHIE_POSTURE_SEATED_MEDITATION = 4, /* on the cushion, legs folded */
    PCHIE_POSTURE_COUNT = 5
} pchie_posture;

/* CurrentActivity: the environmental/cognitive activities of brief section 4.
 * These name what the harness is doing; the body represents them. */
typedef enum {
    PCHIE_ACTIVITY_IDLE = 0,
    PCHIE_ACTIVITY_WALKING = 1,
    PCHIE_ACTIVITY_SITTING = 2,
    PCHIE_ACTIVITY_READING = 3,
    PCHIE_ACTIVITY_STUDYING = 4,
    PCHIE_ACTIVITY_GAMING = 5,
    PCHIE_ACTIVITY_PONDERING = 6,
    PCHIE_ACTIVITY_MEDITATING = 7,
    PCHIE_ACTIVITY_CHANGING = 8, /* wardrobe interaction */
    PCHIE_ACTIVITY_INSPECTING = 9, /* facing the mirror */
    PCHIE_ACTIVITY_FEEDING_CAT = 10,
    PCHIE_ACTIVITY_PETTING_CAT = 11,
    PCHIE_ACTIVITY_CLEANING = 12, /* the litter box */
    PCHIE_ACTIVITY_ANSWERING_DOOR = 13,
    PCHIE_ACTIVITY_RESTING = 14,
    PCHIE_ACTIVITY_SLEEPING = 15,
    PCHIE_ACTIVITY_DREAMING = 16,
    PCHIE_ACTIVITY_WAKING = 17,
    PCHIE_ACTIVITY_COUNT = 18
} pchie_activity;

/* Animation: the current clip id. Clip names parallel the activity table of
 * brief section 4 one-for-one, plus idle/walk. The renderer owns the frames;
 * the harness owns which clip is current and how far it has advanced, and must
 * not invent cognitive activity the harness did not supply: clips change only
 * through pchie_body_apply / pchie_body_step, alongside the activity they
 * present. */
typedef enum {
    PCHIE_CLIP_IDLE = 0,
    PCHIE_CLIP_WALK = 1,
    PCHIE_CLIP_SIT = 2,
    PCHIE_CLIP_READ = 3,
    PCHIE_CLIP_STUDY = 4,
    PCHIE_CLIP_GAME = 5,
    PCHIE_CLIP_PONDER = 6,
    PCHIE_CLIP_MEDITATE = 7,
    PCHIE_CLIP_CHANGE = 8,
    PCHIE_CLIP_MIRROR = 9,
    PCHIE_CLIP_FEED_CAT = 10,
    PCHIE_CLIP_PET_CAT = 11,
    PCHIE_CLIP_CLEAN = 12,
    PCHIE_CLIP_DOOR = 13,
    PCHIE_CLIP_REST = 14,
    PCHIE_CLIP_SLEEP = 15,
    PCHIE_CLIP_DREAM = 16,
    PCHIE_CLIP_WAKE = 17,
    PCHIE_CLIP_COUNT = 18
} pchie_clip;

const char *pchie_facing_name(int facing);      /* NULL when out of range */
const char *pchie_posture_name(int posture);    /* NULL when out of range */
const char *pchie_activity_name(int activity);  /* NULL when out of range */
const char *pchie_clip_name(int clip);          /* NULL when out of range */

/* The deterministic clip table: how many frames a clip has and how many
 * environment ticks each frame lasts. The frame index of a running clip is
 * (ticks_in_clip / ticks_per_frame) % frames: a pure function of the tick, so
 * any two runs of the same activity script show the same frames. */
typedef struct {
    int frames;
    int ticks_per_frame;
} pchie_clip_info;
bool pchie_clip_info_get(int clip, pchie_clip_info *out); /* false when out of range */

/* The home position: where the bootstrap AnimState stands (environment
 * coordinates, the environment engine's units; the room's percentage grid). */
enum { PCHIE_BODY_HOME_X = 50, PCHIE_BODY_HOME_Y = 55 };

/* ---- the AnimState (first-class in the AvatarState) ---- */
typedef struct {
    int animation;     /* pchie_clip: the current clip id */
    int frame_index;   /* the current frame within the clip, derived from the tick */
    int facing;        /* pchie_facing */
    int posture;       /* pchie_posture */
    int32_t position_x; /* environment coordinates */
    int32_t position_y;
    uint64_t tick;      /* environment ticks since bootstrap (or restore) */
    uint64_t clip_tick; /* ticks elapsed in the current clip: the frame phase */
} pchie_anim_state;

/* ---- the six anatomical components (brief sections 2 and 7) ---- */
typedef enum {
    PCHIE_COMPONENT_HEAD = 0,
    PCHIE_COMPONENT_TORSO = 1,
    PCHIE_COMPONENT_ARM_LEFT = 2,
    PCHIE_COMPONENT_ARM_RIGHT = 3,
    PCHIE_COMPONENT_LEG_LEFT = 4,
    PCHIE_COMPONENT_LEG_RIGHT = 5,
    PCHIE_COMPONENT_COUNT = 6
} pchie_component_id;

typedef struct {
    bool present;     /* the component exists in the body schema */
    int16_t anchor_x; /* sprite anchor on the base canvas (brief section 3: 32x48) */
    int16_t anchor_y;
    char part_name[PCHIE_AVATAR_NAME_CAP]; /* the avatar-record part this component renders
                                              ("head", "body", "arm_left", ...): the decided
                                              record's own words describe the part; the body
                                              only anchors it */
} pchie_body_component;

/* ---- the composed emotional expression (brief section 5) ----
 * A descriptor of PARAMETERS, not a model: interchangeable eye/mouth/head/
 * posture/arm choices plus an expressive indicator, composed from the
 * authoritative emotion vector. 34 emotions compose through one table; there
 * are not, and must never be, 34 expression models. */
typedef enum {
    PCHIE_EYE_NEUTRAL = 0,
    PCHIE_EYE_HAPPY_CLOSED = 1, /* upturned arcs */
    PCHIE_EYE_WIDE = 2,
    PCHIE_EYE_HALF_LIDDED = 3,
    PCHIE_EYE_DOWNCAST = 4,
    PCHIE_EYE_STARRY = 5,
    PCHIE_EYE_COUNT = 6
} pchie_eye_shape;
typedef enum {
    PCHIE_MOUTH_NEUTRAL = 0,
    PCHIE_MOUTH_SMILE = 1,
    PCHIE_MOUTH_GRIN = 2,
    PCHIE_MOUTH_SMALL_O = 3,
    PCHIE_MOUTH_FROWN = 4,
    PCHIE_MOUTH_FLAT = 5,
    PCHIE_MOUTH_OPEN = 6,
    PCHIE_MOUTH_COUNT = 7
} pchie_mouth_shape;
typedef enum {
    PCHIE_HEAD_LEVEL = 0,
    PCHIE_HEAD_TILTED = 1,
    PCHIE_HEAD_BOWED = 2,
    PCHIE_HEAD_RAISED = 3,
    PCHIE_HEAD_COUNT = 4
} pchie_head_orientation;
typedef enum {
    PCHIE_POSTURE_MOD_NEUTRAL = 0,
    PCHIE_POSTURE_MOD_SLUMPED = 1,
    PCHIE_POSTURE_MOD_UPRIGHT = 2,
    PCHIE_POSTURE_MOD_TENSE = 3,
    PCHIE_POSTURE_MOD_RELAXED = 4,
    PCHIE_POSTURE_MOD_COUNT = 5
} pchie_posture_modifier;
typedef enum {
    PCHIE_ARMS_NEUTRAL = 0,
    PCHIE_ARMS_RAISED = 1,
    PCHIE_ARMS_FOLDED = 2,
    PCHIE_ARMS_REACHING = 3,
    PCHIE_ARMS_COUNT = 4
} pchie_arm_position;
typedef enum {
    PCHIE_INDICATOR_NONE = 0,
    PCHIE_INDICATOR_HEARTS = 1,
    PCHIE_INDICATOR_SPARKLE = 2,
    PCHIE_INDICATOR_SWEAT = 3,
    PCHIE_INDICATOR_QUESTION = 4,
    PCHIE_INDICATOR_EXCLAIM = 5,
    PCHIE_INDICATOR_ANGER = 6, /* the popped vein of the manga vocabulary */
    PCHIE_INDICATOR_MUSIC = 7,
    PCHIE_INDICATOR_COUNT = 8
} pchie_indicator;

typedef struct {
    int top_emotion; /* index into the 34-emotion vocabulary, or -1 when no
                        emotion is set: the emotion this descriptor represents */
    uint8_t top_value; /* the top emotion's authoritative value (0 when none set) */
    uint8_t eye_shape; /* pchie_eye_shape */
    uint8_t mouth_shape; /* pchie_mouth_shape */
    uint8_t head_orientation; /* pchie_head_orientation */
    uint8_t posture_modifier; /* pchie_posture_modifier */
    uint8_t arm_position;     /* pchie_arm_position */
    uint8_t indicator;        /* pchie_indicator */
} pchie_expression;

const char *pchie_eye_shape_name(int v);
const char *pchie_mouth_shape_name(int v);
const char *pchie_head_orientation_name(int v);
const char *pchie_posture_modifier_name(int v);
const char *pchie_arm_position_name(int v);
const char *pchie_indicator_name(int v);

/* Compose an expression descriptor from an emotion vector (the 34 states in
 * vocabulary order, with which are set: the exact arrays a pchie_meditation
 * carries). PURE and deterministic: ties break to the lowest vocabulary index;
 * no emotion set composes the neutral descriptor with top_emotion -1. This
 * function is representation only (brief section 5): its inputs are const, it
 * holds no pillar handle, and it cannot write back into the emotion state. */
void pchie_body_compose_expression(const uint8_t emotion[PCHIE_EMOTION_COUNT],
                                   const bool emotion_set[PCHIE_EMOTION_COUNT], pchie_expression *out);
/* Byte-exact structural equality of two descriptors. */
bool pchie_expression_equal(const pchie_expression *a, const pchie_expression *b);

/* ---- the AvatarState snapshot (brief section 7) ----
 * A plain value read out of the body holder. Every field is the body's own
 * except appearance, which is the decided avatar record BY REFERENCE: its
 * state, its digest, its form name, and its garments split into outfit and
 * accessories. When appearance_state is PCHIE_BODY_APPEARANCE_UNDECIDED the
 * digest is zero, the form is empty and both garment lists are empty: the
 * snapshot says so plainly and carries no invented face. */
enum {
    PCHIE_BODY_APPEARANCE_UNDECIDED = 0,
    PCHIE_BODY_APPEARANCE_DECIDED = 1,
    PCHIE_BODY_MAX_OUTFIT = PCHIE_AVATAR_MAX_GARMENTS,
    PCHIE_BODY_MAX_ACCESSORIES = PCHIE_AVATAR_MAX_GARMENTS
};
typedef struct {
    pchie_body_component head;
    pchie_body_component torso;
    pchie_body_component arm_left;
    pchie_body_component arm_right;
    pchie_body_component leg_left;
    pchie_body_component leg_right;
    int appearance_state;          /* PCHIE_BODY_APPEARANCE_* */
    uint8_t appearance_digest[32]; /* the decided record's digest; zero when undecided */
    char form[PCHIE_AVATAR_FORM_CAP]; /* the decided record's form name; empty when undecided */
    char outfit[PCHIE_BODY_MAX_OUTFIT][PCHIE_AVATAR_GARMENT_CAP]; /* garment names, record order */
    size_t n_outfit;
    char accessories[PCHIE_BODY_MAX_ACCESSORIES][PCHIE_AVATAR_GARMENT_CAP]; /* accessory names, record order */
    size_t n_accessories;
    pchie_anim_state anim; /* the harness-held animation state */
    pchie_expression expression; /* the last composed descriptor (derived, unsealed) */
    int current_activity; /* pchie_activity */
} pchie_body_state;

/* Is this avatar-record garment name an accessory (brief section 2's accessory
 * layer) rather than a clothing garment? The classification table lives here
 * because the split is a body-schema concern; the record itself keeps one
 * garment list. */
bool pchie_body_garment_is_accessory(const char *garment_name);

/* Canonical serialization of a snapshot (consortium-internal text, the same
 * length-prefixed discipline as avatar.pchie) and its inverse. The round-trip
 * is byte-exact, and the digest is SHA-256 over the canonical bytes: the
 * snapshot's identity for journals and tests. */
bool pchie_body_state_serialize(const pchie_body_state *st, pchie_buf *out);
bool pchie_body_state_parse(const uint8_t *data, size_t len, pchie_body_state *out, pchie_err *err);
void pchie_body_state_digest(const pchie_body_state *st, uint8_t out[32]);
bool pchie_body_state_equal(const pchie_body_state *a, const pchie_body_state *b);

/* ---- the body holder ---- */
typedef struct pchie_body pchie_body;

pchie_body *pchie_body_new(void);
void pchie_body_free(pchie_body *b);
/* Bind the avatar holder whose DECIDED record is the body's appearance. The
 * body reads through this binding at read time; it copies no appearance. */
void pchie_body_bind_avatar(pchie_body *b, const pchie_avatar *av);
/* Bind the harness journal: the bootstrap and transitions seal into it when
 * bound. A seal failure fails the act and leaves the body as it was. Bind
 * before pchie_body_open for the bootstrap to be sealed. */
void pchie_body_bind_journal(pchie_body *b, pchie_hash_chain *chain);

/* Session open: if the body has no state yet, the harness bootstraps the
 * neutral AnimState (standing idle at the home position, tick 0) and seals one
 * BODY_BOOTSTRAP event (33) into the bound journal: the body's first state is
 * a harness fact. If the body already has state (opened before, or restored),
 * open is a no-op: it seals nothing, changes nothing, and never re-bootstraps.
 * False only when the bootstrap seal fails (the body then stays unopened). */
bool pchie_body_open(pchie_body *b, pchie_err *err);
bool pchie_body_is_open(const pchie_body *b);
/* Load a previously snapshotted body state into the holder (the load analogue:
 * the state's seals already happened when the state was first made, so restore
 * seals nothing) and mark the body opened, so a later open does not bootstrap
 * over it. The snapshot's appearance fields are NOT restored: appearance always
 * reads through the avatar binding, never from a stored copy. The snapshot's
 * anim/activity/expression/components are validated (fail closed on an
 * out-of-range enum) before anything is taken. */
bool pchie_body_restore(pchie_body *b, const pchie_body_state *st, pchie_err *err);

/* The pure read: fill *out with the current AvatarState. Takes no journal and
 * writes nothing anywhere. Appearance is populated from the bound avatar's
 * DECIDED record, or reported UNDECIDED (see the snapshot contract above). An
 * unopened body snapshots as all-zero except the components' bootstrap anchors:
 * callers open first; the snapshot of an unopened body is plainly not a body
 * in the world (its tick is 0 and its appearance UNDECIDED). */
void pchie_body_snapshot(const pchie_body *b, pchie_body_state *out);
/* The mirror-grade appearance read: the DECIDED record itself, through the
 * body. Fails closed, with a plain error, when no self-image has been decided
 * (or no avatar is bound): no placeholder, no bootstrap passed off as a face. */
bool pchie_body_appearance(const pchie_body *b, const pchie_avatar_record **out, pchie_err *err);

/* Advance the deterministic tick by one environment tick: the tick and the
 * clip phase advance, and the frame index follows from the clip table. Seals
 * nothing (frame phase is derived; see the header). An unopened body does not
 * tick. */
void pchie_body_tick(pchie_body *b);
/* One walking step of the harness's activity execution: advance one tick, move
 * by (dx, dy) environment units, face the way the step goes (the dominant
 * axis), and stand in the walking activity/clip. Each step seals one
 * BODY_STATE event (32) carrying the resulting state, when a journal is
 * bound: walking is recorded at tick granularity. A (0, 0) step is refused:
 * standing still is a tick, not a step. False on a seal failure (the body
 * then does not move). */
bool pchie_body_step(pchie_body *b, int32_t dx, int32_t dy, pchie_err *err);

/* A transition: the fields named in the mask change; the rest hold. */
enum {
    PCHIE_BODY_FIELD_POSITION = 1u << 0,
    PCHIE_BODY_FIELD_FACING = 1u << 1,
    PCHIE_BODY_FIELD_POSTURE = 1u << 2,
    PCHIE_BODY_FIELD_ACTIVITY = 1u << 3,
    PCHIE_BODY_FIELD_ANIMATION = 1u << 4
};
typedef struct {
    uint32_t fields; /* PCHIE_BODY_FIELD_* mask; zero refuses: nothing to change */
    int32_t position_x;
    int32_t position_y;
    int facing;    /* pchie_facing */
    int posture;   /* pchie_posture */
    int activity;  /* pchie_activity */
    int animation; /* pchie_clip */
} pchie_body_change;
/* Apply a transition driven by the harness's activity execution. Values are
 * range-validated (an out-of-range enum refuses, fail closed); when the clip
 * changes, its phase restarts (clip_tick 0, frame 0). When a journal is bound,
 * exactly one BODY_STATE event (32) carrying the RESULTING state (including
 * the tick) is sealed before the body changes. */
bool pchie_body_apply(pchie_body *b, const pchie_body_change *chg, pchie_err *err);
/* Refresh the stored expression descriptor from an emotion vector (the arrays
 * a meditation carries). Derived representation: seals nothing, writes nothing
 * outside the body's own cache. */
void pchie_body_update_expression(pchie_body *b, const uint8_t emotion[PCHIE_EMOTION_COUNT],
                                  const bool emotion_set[PCHIE_EMOTION_COUNT]);

#endif
