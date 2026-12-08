/* Bolt PCHIE (C port) - the structured body schema and the harness-held
 * AnimState. See body.h for the doctrine. Pure C11, no clocks, no randomness.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/body.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- name tables ---- */
static const char *const FACING_NAMES[PCHIE_FACING_COUNT] = {"down", "left", "right", "up"};
static const char *const POSTURE_NAMES[PCHIE_POSTURE_COUNT] = {"standing", "sitting", "kneeling", "lying",
                                                               "seated_meditation"};
static const char *const ACTIVITY_NAMES[PCHIE_ACTIVITY_COUNT] = {
    "idle",   "walking", "sitting",  "reading",  "studying", "gaming",   "pondering", "meditating", "changing",
    "inspecting", "feeding_cat", "petting_cat", "cleaning",  "answering_door", "resting", "sleeping", "dreaming",
    "waking"};
static const char *const CLIP_NAMES[PCHIE_CLIP_COUNT] = {"idle",  "walk",  "sit",    "read",  "study", "game",
                                                         "ponder", "meditate", "change", "mirror", "feed_cat", "pet_cat",
                                                         "clean", "door",  "rest",   "sleep", "dream", "wake"};
static const char *const EYE_NAMES[PCHIE_EYE_COUNT] = {"neutral", "happy_closed", "wide", "half_lidded", "downcast",
                                                       "starry"};
static const char *const MOUTH_NAMES[PCHIE_MOUTH_COUNT] = {"neutral", "smile", "grin", "small_o",
                                                           "frown",   "flat",  "open"};
static const char *const HEAD_NAMES[PCHIE_HEAD_COUNT] = {"level", "tilted", "bowed", "raised"};
static const char *const POSTURE_MOD_NAMES[PCHIE_POSTURE_MOD_COUNT] = {"neutral", "slumped", "upright", "tense",
                                                                       "relaxed"};
static const char *const ARM_NAMES[PCHIE_ARMS_COUNT] = {"neutral", "raised", "folded", "reaching"};
static const char *const INDICATOR_NAMES[PCHIE_INDICATOR_COUNT] = {"none", "hearts", "sparkle", "sweat",
                                                                   "question", "exclaim", "anger", "music"};

static const char *name_of(const char *const *table, int count, int v) {
    return v >= 0 && v < count ? table[v] : NULL;
}
const char *pchie_facing_name(int v) { return name_of(FACING_NAMES, PCHIE_FACING_COUNT, v); }
const char *pchie_posture_name(int v) { return name_of(POSTURE_NAMES, PCHIE_POSTURE_COUNT, v); }
const char *pchie_activity_name(int v) { return name_of(ACTIVITY_NAMES, PCHIE_ACTIVITY_COUNT, v); }
const char *pchie_clip_name(int v) { return name_of(CLIP_NAMES, PCHIE_CLIP_COUNT, v); }
const char *pchie_eye_shape_name(int v) { return name_of(EYE_NAMES, PCHIE_EYE_COUNT, v); }
const char *pchie_mouth_shape_name(int v) { return name_of(MOUTH_NAMES, PCHIE_MOUTH_COUNT, v); }
const char *pchie_head_orientation_name(int v) { return name_of(HEAD_NAMES, PCHIE_HEAD_COUNT, v); }
const char *pchie_posture_modifier_name(int v) { return name_of(POSTURE_MOD_NAMES, PCHIE_POSTURE_MOD_COUNT, v); }
const char *pchie_arm_position_name(int v) { return name_of(ARM_NAMES, PCHIE_ARMS_COUNT, v); }
const char *pchie_indicator_name(int v) { return name_of(INDICATOR_NAMES, PCHIE_INDICATOR_COUNT, v); }

/* ---- the deterministic clip table (frames, ticks per frame) ---- */
static const pchie_clip_info CLIP_TABLE[PCHIE_CLIP_COUNT] = {
    {2, 8},  /* idle: a slow breathing pair */
    {4, 2},  /* walk: four frames per direction (brief section 3: 4-6) */
    {1, 1},  /* sit */
    {2, 12}, /* read: a page, a long look, a turn */
    {2, 12}, /* study */
    {4, 3},  /* game: busy hands */
    {2, 10}, /* ponder */
    {2, 12}, /* meditate: the breath, slower */
    {2, 6},  /* change */
    {1, 1},  /* mirror */
    {2, 6},  /* feed_cat: reach, pour */
    {2, 6},  /* pet_cat: stroke, stroke */
    {4, 3},  /* clean: the scoop cycle */
    {2, 6},  /* door: knock answered, door opened */
    {2, 10}, /* rest */
    {2, 16}, /* sleep: the slowest breath */
    {4, 8},  /* dream: the dream indicator drifts */
    {2, 6}   /* wake: rise, stretch */
};
bool pchie_clip_info_get(int clip, pchie_clip_info *out) {
    if (clip < 0 || clip >= PCHIE_CLIP_COUNT || !out) return false;
    *out = CLIP_TABLE[clip];
    return true;
}
/* The frame a clip shows after clip_tick ticks: the whole animation law. */
static int frame_for(int clip, uint64_t clip_tick) {
    const pchie_clip_info ci = CLIP_TABLE[clip];
    return (int)((clip_tick / (uint64_t)ci.ticks_per_frame) % (uint64_t)ci.frames);
}

/* ---- the expression composition table (brief section 5) ----
 * One row per emotion, in the pillar vocabulary's order (alphabetical, the
 * EMOTION_NAMES order in pillars.c). Columns: eye, mouth, head, posture
 * modifier, arms, indicator. Parameters, never models. */
static const uint8_t EXPR_TABLE[PCHIE_EMOTION_COUNT][6] = {
    /* Adoration */ {PCHIE_EYE_STARRY, PCHIE_MOUTH_SMILE, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_HEARTS},
    /* Admiration */ {PCHIE_EYE_STARRY, PCHIE_MOUTH_SMILE, PCHIE_HEAD_RAISED, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_SPARKLE},
    /* Aesthetic Appreciation */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_SMILE, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_SPARKLE},
    /* Amusement */ {PCHIE_EYE_HAPPY_CLOSED, PCHIE_MOUTH_GRIN, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_MUSIC},
    /* Anger */ {PCHIE_EYE_WIDE, PCHIE_MOUTH_FROWN, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_TENSE, PCHIE_ARMS_FOLDED, PCHIE_INDICATOR_ANGER},
    /* Anxiety */ {PCHIE_EYE_WIDE, PCHIE_MOUTH_FLAT, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_TENSE, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_SWEAT},
    /* Awe */ {PCHIE_EYE_STARRY, PCHIE_MOUTH_SMALL_O, PCHIE_HEAD_RAISED, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_SPARKLE},
    /* Awkwardness */ {PCHIE_EYE_DOWNCAST, PCHIE_MOUTH_FLAT, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_TENSE, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_SWEAT},
    /* Boredom */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_FLAT, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_SLUMPED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_NONE},
    /* Calmness */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_SMILE, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_NONE},
    /* Confusion */ {PCHIE_EYE_WIDE, PCHIE_MOUTH_SMALL_O, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_NEUTRAL, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_QUESTION},
    /* Contempt */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_FLAT, PCHIE_HEAD_RAISED, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_FOLDED, PCHIE_INDICATOR_NONE},
    /* Craving */ {PCHIE_EYE_STARRY, PCHIE_MOUTH_OPEN, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_TENSE, PCHIE_ARMS_REACHING, PCHIE_INDICATOR_NONE},
    /* Disappointment */ {PCHIE_EYE_DOWNCAST, PCHIE_MOUTH_FROWN, PCHIE_HEAD_BOWED, PCHIE_POSTURE_MOD_SLUMPED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_NONE},
    /* Disgust */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_FROWN, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_TENSE, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_NONE},
    /* Empathic Pain */ {PCHIE_EYE_DOWNCAST, PCHIE_MOUTH_FROWN, PCHIE_HEAD_BOWED, PCHIE_POSTURE_MOD_SLUMPED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_NONE},
    /* Entrancement */ {PCHIE_EYE_STARRY, PCHIE_MOUTH_SMALL_O, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_SPARKLE},
    /* Envy */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_FLAT, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_TENSE, PCHIE_ARMS_FOLDED, PCHIE_INDICATOR_NONE},
    /* Excitement */ {PCHIE_EYE_STARRY, PCHIE_MOUTH_GRIN, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_RAISED, PCHIE_INDICATOR_EXCLAIM},
    /* Fear */ {PCHIE_EYE_WIDE, PCHIE_MOUTH_OPEN, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_TENSE, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_SWEAT},
    /* Guilt */ {PCHIE_EYE_DOWNCAST, PCHIE_MOUTH_FLAT, PCHIE_HEAD_BOWED, PCHIE_POSTURE_MOD_SLUMPED, PCHIE_ARMS_FOLDED, PCHIE_INDICATOR_NONE},
    /* Horror */ {PCHIE_EYE_WIDE, PCHIE_MOUTH_OPEN, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_TENSE, PCHIE_ARMS_RAISED, PCHIE_INDICATOR_SWEAT},
    /* Interest */ {PCHIE_EYE_WIDE, PCHIE_MOUTH_NEUTRAL, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_QUESTION},
    /* Joy */ {PCHIE_EYE_HAPPY_CLOSED, PCHIE_MOUTH_GRIN, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_RAISED, PCHIE_INDICATOR_HEARTS},
    /* Nostalgia */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_SMILE, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_MUSIC},
    /* Pride */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_SMILE, PCHIE_HEAD_RAISED, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_FOLDED, PCHIE_INDICATOR_SPARKLE},
    /* Relief */ {PCHIE_EYE_HAPPY_CLOSED, PCHIE_MOUTH_SMILE, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_NONE},
    /* Romance */ {PCHIE_EYE_STARRY, PCHIE_MOUTH_SMILE, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_HEARTS},
    /* Sadness */ {PCHIE_EYE_DOWNCAST, PCHIE_MOUTH_FROWN, PCHIE_HEAD_BOWED, PCHIE_POSTURE_MOD_SLUMPED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_NONE},
    /* Satisfaction */ {PCHIE_EYE_HAPPY_CLOSED, PCHIE_MOUTH_SMILE, PCHIE_HEAD_LEVEL, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_FOLDED, PCHIE_INDICATOR_NONE},
    /* Sexual Desire */ {PCHIE_EYE_HALF_LIDDED, PCHIE_MOUTH_SMILE, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_NEUTRAL, PCHIE_INDICATOR_HEARTS},
    /* Surprise */ {PCHIE_EYE_WIDE, PCHIE_MOUTH_SMALL_O, PCHIE_HEAD_RAISED, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_RAISED, PCHIE_INDICATOR_EXCLAIM},
    /* Sympathy */ {PCHIE_EYE_DOWNCAST, PCHIE_MOUTH_NEUTRAL, PCHIE_HEAD_TILTED, PCHIE_POSTURE_MOD_RELAXED, PCHIE_ARMS_REACHING, PCHIE_INDICATOR_NONE},
    /* Triumph */ {PCHIE_EYE_STARRY, PCHIE_MOUTH_GRIN, PCHIE_HEAD_RAISED, PCHIE_POSTURE_MOD_UPRIGHT, PCHIE_ARMS_RAISED, PCHIE_INDICATOR_EXCLAIM},
};

void pchie_body_compose_expression(const uint8_t emotion[PCHIE_EMOTION_COUNT],
                                   const bool emotion_set[PCHIE_EMOTION_COUNT], pchie_expression *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->top_emotion = -1;
    if (!emotion || !emotion_set) return;
    int top = -1;
    uint8_t topv = 0;
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
        if (!emotion_set[i]) continue;
        if (top < 0 || emotion[i] > topv) { /* strictly greater: ties keep the lower index */
            top = i;
            topv = emotion[i];
        }
    }
    if (top < 0) return; /* nothing set: the neutral descriptor, top_emotion -1 */
    out->top_emotion = top;
    out->top_value = topv;
    out->eye_shape = EXPR_TABLE[top][0];
    out->mouth_shape = EXPR_TABLE[top][1];
    out->head_orientation = EXPR_TABLE[top][2];
    out->posture_modifier = EXPR_TABLE[top][3];
    out->arm_position = EXPR_TABLE[top][4];
    out->indicator = EXPR_TABLE[top][5];
}

bool pchie_expression_equal(const pchie_expression *a, const pchie_expression *b) {
    if (!a || !b) return a == b;
    return a->top_emotion == b->top_emotion && a->top_value == b->top_value && a->eye_shape == b->eye_shape &&
           a->mouth_shape == b->mouth_shape && a->head_orientation == b->head_orientation &&
           a->posture_modifier == b->posture_modifier && a->arm_position == b->arm_position &&
           a->indicator == b->indicator;
}

/* ---- accessories: the body-schema split of the record's one garment list ---- */
static const char *const ACCESSORY_NAMES[] = {"glasses", "scarf", "necklace", "belt",  "backpack", "earrings",
                                              "bow",     "ribbon", "bracelet", "watch", "pendant"};
bool pchie_body_garment_is_accessory(const char *garment_name) {
    if (!garment_name) return false;
    for (size_t i = 0; i < sizeof ACCESSORY_NAMES / sizeof ACCESSORY_NAMES[0]; ++i)
        if (strcmp(ACCESSORY_NAMES[i], garment_name) == 0) return true;
    return false;
}

/* ---- the holder ---- */
struct pchie_body {
    bool opened;
    pchie_body_component comps[PCHIE_COMPONENT_COUNT];
    pchie_anim_state anim;
    int current_activity;
    pchie_expression expression;
    const pchie_avatar *av;
    pchie_hash_chain *journal;
};

/* The bootstrap component anchors: the six components on the brief's 32x48
 * canvas (section 3), each anchored to the avatar-record part it renders. */
static void bootstrap_components(pchie_body_component comps[PCHIE_COMPONENT_COUNT]) {
    static const struct {
        int16_t x, y;
        const char *part;
    } ANCHORS[PCHIE_COMPONENT_COUNT] = {
        {16, 8, "head"}, {16, 24, "body"}, {6, 24, "arm_left"},
        {26, 24, "arm_right"}, {12, 38, "leg_left"}, {20, 38, "leg_right"}};
    for (int i = 0; i < PCHIE_COMPONENT_COUNT; ++i) {
        comps[i].present = true;
        comps[i].anchor_x = ANCHORS[i].x;
        comps[i].anchor_y = ANCHORS[i].y;
        snprintf(comps[i].part_name, sizeof comps[i].part_name, "%s", ANCHORS[i].part);
    }
}

pchie_body *pchie_body_new(void) {
    pchie_body *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    bootstrap_components(b->comps);
    b->expression.top_emotion = -1; /* the neutral descriptor */
    return b;
}
void pchie_body_free(pchie_body *b) { free(b); }
void pchie_body_bind_avatar(pchie_body *b, const pchie_avatar *av) {
    if (b) b->av = av;
}
void pchie_body_bind_journal(pchie_body *b, pchie_hash_chain *chain) {
    if (b) b->journal = chain;
}
bool pchie_body_is_open(const pchie_body *b) { return b && b->opened; }

/* Seal one body event into the bound chain, if any. False when a chain is
 * bound but the seal failed: an act that cannot be journaled must not silently
 * succeed (the pillars module's rule, as in reflect.c). */
static bool seal_body(pchie_body *b, pchie_bytebuf *payload) {
    if (!b->journal) return true;
    if (payload->oom) return false;
    const pchie_chain_record r = {PCHIE_REC_CUSTOM, payload->p, payload->n};
    const char *err = NULL;
    return pchie_chain_append(b->journal, &r, &err);
}
static void put_i32be(pchie_bytebuf *b, int32_t v) { pchie_bytes_put_u32be(b, (uint32_t)v); }

static bool seal_state_event(pchie_body *b, uint32_t mask, const pchie_anim_state *anim, int activity) {
    pchie_bytebuf pb;
    pchie_bytes_init(&pb);
    pchie_bytes_put_u8(&pb, PCHIE_BODY_EV_STATE);
    pchie_bytes_put_u32be(&pb, mask);
    put_i32be(&pb, anim->position_x);
    put_i32be(&pb, anim->position_y);
    pchie_bytes_put_u8(&pb, (uint8_t)anim->facing);
    pchie_bytes_put_u8(&pb, (uint8_t)anim->posture);
    pchie_bytes_put_u8(&pb, (uint8_t)activity);
    pchie_bytes_put_u8(&pb, (uint8_t)anim->animation);
    pchie_bytes_put_u64be(&pb, anim->tick);
    const bool ok = seal_body(b, &pb);
    pchie_bytes_free(&pb);
    return ok;
}

bool pchie_body_open(pchie_body *b, pchie_err *err) {
    if (!b) {
        if (err) pchie_err_set(err, "body: no body holder");
        return false;
    }
    if (b->opened) return true; /* already has state: never re-bootstrap */
    pchie_anim_state anim;
    memset(&anim, 0, sizeof anim);
    anim.animation = PCHIE_CLIP_IDLE;
    anim.frame_index = 0;
    anim.facing = PCHIE_FACING_DOWN;
    anim.posture = PCHIE_POSTURE_STANDING;
    anim.position_x = PCHIE_BODY_HOME_X;
    anim.position_y = PCHIE_BODY_HOME_Y;
    anim.tick = 0;
    anim.clip_tick = 0;
    if (b->journal) {
        pchie_bytebuf pb;
        pchie_bytes_init(&pb);
        pchie_bytes_put_u8(&pb, PCHIE_BODY_EV_BOOTSTRAP);
        put_i32be(&pb, anim.position_x);
        put_i32be(&pb, anim.position_y);
        pchie_bytes_put_u8(&pb, (uint8_t)anim.facing);
        pchie_bytes_put_u8(&pb, (uint8_t)anim.posture);
        pchie_bytes_put_u8(&pb, (uint8_t)PCHIE_ACTIVITY_IDLE);
        pchie_bytes_put_u8(&pb, (uint8_t)anim.animation);
        const bool ok = seal_body(b, &pb);
        pchie_bytes_free(&pb);
        if (!ok) {
            if (err) pchie_err_set(err, "body: journal seal failed for the bootstrap");
            return false; /* the body stays unopened: no unsealed first state */
        }
    }
    b->anim = anim;
    b->current_activity = PCHIE_ACTIVITY_IDLE;
    b->opened = true;
    return true;
}

static bool anim_valid(const pchie_anim_state *a, pchie_err *err) {
    if (a->animation < 0 || a->animation >= PCHIE_CLIP_COUNT || a->facing < 0 || a->facing >= PCHIE_FACING_COUNT ||
        a->posture < 0 || a->posture >= PCHIE_POSTURE_COUNT) {
        if (err) pchie_err_set(err, "body: the animation state carries an out-of-range value");
        return false;
    }
    pchie_clip_info ci;
    pchie_clip_info_get(a->animation, &ci);
    if (a->frame_index < 0 || a->frame_index >= ci.frames) {
        if (err) pchie_err_set(err, "body: the animation state's frame is outside its clip");
        return false;
    }
    return true;
}

bool pchie_body_restore(pchie_body *b, const pchie_body_state *st, pchie_err *err) {
    if (!b || !st) {
        if (err) pchie_err_set(err, "body: nothing to restore from");
        return false;
    }
    if (!anim_valid(&st->anim, err)) return false;
    if (st->current_activity < 0 || st->current_activity >= PCHIE_ACTIVITY_COUNT) {
        if (err) pchie_err_set(err, "body: the restored activity is out of range");
        return false;
    }
    const pchie_body_component *all[6] = {&st->head, &st->torso, &st->arm_left,
                                          &st->arm_right, &st->leg_left, &st->leg_right};
    for (int i = 0; i < PCHIE_COMPONENT_COUNT; ++i) {
        if (!all[i]->part_name[0] || strlen(all[i]->part_name) >= PCHIE_AVATAR_NAME_CAP) {
            if (err) pchie_err_set(err, "body: a restored component has no usable part name");
            return false;
        }
    }
    /* Appearance is deliberately NOT taken from the snapshot: it reads through
     * the avatar binding, always. Everything else is the body's own. */
    for (int i = 0; i < PCHIE_COMPONENT_COUNT; ++i) b->comps[i] = *all[i];
    b->anim = st->anim;
    b->current_activity = st->current_activity;
    b->expression = st->expression;
    b->opened = true;
    return true;
}

void pchie_body_snapshot(const pchie_body *b, pchie_body_state *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->appearance_state = PCHIE_BODY_APPEARANCE_UNDECIDED;
    out->expression.top_emotion = -1;
    if (!b) return;
    out->head = b->comps[PCHIE_COMPONENT_HEAD];
    out->torso = b->comps[PCHIE_COMPONENT_TORSO];
    out->arm_left = b->comps[PCHIE_COMPONENT_ARM_LEFT];
    out->arm_right = b->comps[PCHIE_COMPONENT_ARM_RIGHT];
    out->leg_left = b->comps[PCHIE_COMPONENT_LEG_LEFT];
    out->leg_right = b->comps[PCHIE_COMPONENT_LEG_RIGHT];
    out->anim = b->anim;
    out->current_activity = b->current_activity;
    out->expression = b->expression;
    /* Appearance, from the authoritative record at read time: decided only. A
     * proposed record is not a self-image and does not populate the body. */
    if (b->av && pchie_avatar_state(b->av) == PCHIE_ENTRY_DECIDED) {
        const pchie_avatar_record *rec = pchie_avatar_record_of(b->av);
        if (rec) {
            out->appearance_state = PCHIE_BODY_APPEARANCE_DECIDED;
            pchie_avatar_record_digest(rec, PCHIE_ENTRY_DECIDED, out->appearance_digest);
            snprintf(out->form, sizeof out->form, "%s", rec->form);
            for (size_t i = 0; i < rec->n_garments; ++i) {
                if (pchie_body_garment_is_accessory(rec->garments[i].name)) {
                    if (out->n_accessories < PCHIE_BODY_MAX_ACCESSORIES)
                        snprintf(out->accessories[out->n_accessories++], PCHIE_AVATAR_GARMENT_CAP, "%s",
                                 rec->garments[i].name);
                } else {
                    if (out->n_outfit < PCHIE_BODY_MAX_OUTFIT)
                        snprintf(out->outfit[out->n_outfit++], PCHIE_AVATAR_GARMENT_CAP, "%s",
                                 rec->garments[i].name);
                }
            }
        }
    }
}

bool pchie_body_appearance(const pchie_body *b, const pchie_avatar_record **out, pchie_err *err) {
    if (!b || !out) {
        if (err) pchie_err_set(err, "body: no body to read the appearance through");
        return false;
    }
    if (!b->av) {
        if (err) pchie_err_set(err, "body: no avatar is bound; the body has no appearance to show");
        return false;
    }
    /* Mirror's own fail-closed read, reused: the body invents nothing. */
    return pchie_reflect_mirror(b->av, out, err);
}

void pchie_body_tick(pchie_body *b) {
    if (!b || !b->opened) return;
    ++b->anim.tick;
    ++b->anim.clip_tick;
    b->anim.frame_index = frame_for(b->anim.animation, b->anim.clip_tick);
}

bool pchie_body_step(pchie_body *b, int32_t dx, int32_t dy, pchie_err *err) {
    if (!b || !b->opened) {
        if (err) pchie_err_set(err, "body: the body is not open; it cannot step");
        return false;
    }
    if (dx == 0 && dy == 0) {
        if (err) pchie_err_set(err, "body: a step must move; standing still is a tick, not a step");
        return false;
    }
    pchie_anim_state next = b->anim;
    next.position_x += dx;
    next.position_y += dy;
    const int32_t adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    next.facing = adx >= ady ? (dx > 0 ? PCHIE_FACING_RIGHT : PCHIE_FACING_LEFT)
                             : (dy > 0 ? PCHIE_FACING_DOWN : PCHIE_FACING_UP);
    next.posture = PCHIE_POSTURE_STANDING;
    if (next.animation != PCHIE_CLIP_WALK) {
        next.animation = PCHIE_CLIP_WALK;
        next.clip_tick = 0;
    }
    ++next.tick;
    ++next.clip_tick;
    next.frame_index = frame_for(next.animation, next.clip_tick);
    const uint32_t mask = PCHIE_BODY_FIELD_POSITION | PCHIE_BODY_FIELD_FACING | PCHIE_BODY_FIELD_POSTURE |
                          PCHIE_BODY_FIELD_ACTIVITY | PCHIE_BODY_FIELD_ANIMATION;
    if (!seal_state_event(b, mask, &next, PCHIE_ACTIVITY_WALKING)) {
        if (err) pchie_err_set(err, "body: journal seal failed for the step");
        return false; /* the body does not move on an unrecorded step */
    }
    b->anim = next;
    b->current_activity = PCHIE_ACTIVITY_WALKING;
    return true;
}

bool pchie_body_apply(pchie_body *b, const pchie_body_change *chg, pchie_err *err) {
    if (!b || !b->opened) {
        if (err) pchie_err_set(err, "body: the body is not open; it cannot change state");
        return false;
    }
    if (!chg || chg->fields == 0) {
        if (err) pchie_err_set(err, "body: a transition must name at least one field to change");
        return false;
    }
    const uint32_t known = PCHIE_BODY_FIELD_POSITION | PCHIE_BODY_FIELD_FACING | PCHIE_BODY_FIELD_POSTURE |
                           PCHIE_BODY_FIELD_ACTIVITY | PCHIE_BODY_FIELD_ANIMATION;
    if (chg->fields & ~known) {
        if (err) pchie_err_set(err, "body: the transition names a field the schema does not have");
        return false;
    }
    if ((chg->fields & PCHIE_BODY_FIELD_FACING) && (chg->facing < 0 || chg->facing >= PCHIE_FACING_COUNT)) {
        if (err) pchie_err_set(err, "body: facing out of range");
        return false;
    }
    if ((chg->fields & PCHIE_BODY_FIELD_POSTURE) && (chg->posture < 0 || chg->posture >= PCHIE_POSTURE_COUNT)) {
        if (err) pchie_err_set(err, "body: posture out of range");
        return false;
    }
    if ((chg->fields & PCHIE_BODY_FIELD_ACTIVITY) &&
        (chg->activity < 0 || chg->activity >= PCHIE_ACTIVITY_COUNT)) {
        if (err) pchie_err_set(err, "body: activity out of range");
        return false;
    }
    if ((chg->fields & PCHIE_BODY_FIELD_ANIMATION) && (chg->animation < 0 || chg->animation >= PCHIE_CLIP_COUNT)) {
        if (err) pchie_err_set(err, "body: animation clip out of range");
        return false;
    }
    pchie_anim_state next = b->anim;
    int activity = b->current_activity;
    if (chg->fields & PCHIE_BODY_FIELD_POSITION) {
        next.position_x = chg->position_x;
        next.position_y = chg->position_y;
    }
    if (chg->fields & PCHIE_BODY_FIELD_FACING) next.facing = chg->facing;
    if (chg->fields & PCHIE_BODY_FIELD_POSTURE) next.posture = chg->posture;
    if (chg->fields & PCHIE_BODY_FIELD_ACTIVITY) activity = chg->activity;
    if (chg->fields & PCHIE_BODY_FIELD_ANIMATION) {
        if (chg->animation != next.animation) {
            next.animation = chg->animation;
            next.clip_tick = 0; /* a new clip starts at its first frame */
            next.frame_index = 0;
        }
    }
    if (!seal_state_event(b, chg->fields, &next, activity)) {
        if (err) pchie_err_set(err, "body: journal seal failed for the transition");
        return false;
    }
    b->anim = next;
    b->current_activity = activity;
    return true;
}

void pchie_body_update_expression(pchie_body *b, const uint8_t emotion[PCHIE_EMOTION_COUNT],
                                  const bool emotion_set[PCHIE_EMOTION_COUNT]) {
    if (!b) return;
    pchie_body_compose_expression(emotion, emotion_set, &b->expression);
}

/* ---- canonical serialization of a snapshot ----
 * Length-prefixed text in avatar.pchie's discipline. One line per field group;
 * free-text values (form, part names, garment names) ride length-headed lines. */
static bool ser_text(pchie_buf *out, const char *tag, const char *s) {
    return pchie_buf_printf(out, "%s %zu\n", tag, strlen(s)) && pchie_buf_append(out, s, strlen(s)) &&
           pchie_buf_append_str(out, "\n");
}
static bool ser_component(pchie_buf *out, const char *tag, const pchie_body_component *c) {
    return pchie_buf_printf(out, "%s %d %d %d %zu\n", tag, c->present ? 1 : 0, (int)c->anchor_x, (int)c->anchor_y,
                            strlen(c->part_name)) &&
           pchie_buf_append(out, c->part_name, strlen(c->part_name)) && pchie_buf_append_str(out, "\n");
}

bool pchie_body_state_serialize(const pchie_body_state *st, pchie_buf *out) {
    if (!st || !out) return false;
    if (!pchie_buf_append_str(out, "BODYSTATE 1\n")) return false;
    if (!pchie_buf_printf(out, "APPEARANCE %s\n",
                          st->appearance_state == PCHIE_BODY_APPEARANCE_DECIDED ? "DECIDED" : "UNDECIDED"))
        return false;
    if (st->appearance_state == PCHIE_BODY_APPEARANCE_DECIDED) {
        char hex[65];
        for (int i = 0; i < 32; ++i) snprintf(hex + 2 * i, 3, "%02x", st->appearance_digest[i]);
        if (!pchie_buf_printf(out, "DIGEST %s\n", hex)) return false;
    } else {
        if (!pchie_buf_append_str(out, "DIGEST -\n")) return false;
    }
    if (!ser_text(out, "FORM", st->form)) return false;
    if (!ser_component(out, "HEAD", &st->head) || !ser_component(out, "TORSO", &st->torso) ||
        !ser_component(out, "ARM_LEFT", &st->arm_left) || !ser_component(out, "ARM_RIGHT", &st->arm_right) ||
        !ser_component(out, "LEG_LEFT", &st->leg_left) || !ser_component(out, "LEG_RIGHT", &st->leg_right))
        return false;
    if (!pchie_buf_printf(out, "OUTFIT %zu\n", st->n_outfit)) return false;
    for (size_t i = 0; i < st->n_outfit; ++i)
        if (!ser_text(out, "G", st->outfit[i])) return false;
    if (!pchie_buf_printf(out, "ACCESSORIES %zu\n", st->n_accessories)) return false;
    for (size_t i = 0; i < st->n_accessories; ++i)
        if (!ser_text(out, "A", st->accessories[i])) return false;
    if (!pchie_buf_printf(out, "ANIM %d %d %d %d %lld %lld %llu %llu\n", st->anim.animation, st->anim.frame_index,
                          st->anim.facing, st->anim.posture, (long long)st->anim.position_x,
                          (long long)st->anim.position_y, (unsigned long long)st->anim.tick,
                          (unsigned long long)st->anim.clip_tick))
        return false;
    if (!pchie_buf_printf(out, "ACTIVITY %d\n", st->current_activity)) return false;
    if (!pchie_buf_printf(out, "EXPRESSION %d %u %u %u %u %u %u %u\n", st->expression.top_emotion,
                          (unsigned)st->expression.top_value, (unsigned)st->expression.eye_shape,
                          (unsigned)st->expression.mouth_shape, (unsigned)st->expression.head_orientation,
                          (unsigned)st->expression.posture_modifier, (unsigned)st->expression.arm_position,
                          (unsigned)st->expression.indicator))
        return false;
    return pchie_buf_append_str(out, "END\n");
}

void pchie_body_state_digest(const pchie_body_state *st, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    if (st) pchie_body_state_serialize(st, &b);
    pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
}

bool pchie_body_state_equal(const pchie_body_state *a, const pchie_body_state *b) {
    if (!a || !b) return a == b;
    uint8_t da[32], db[32];
    pchie_body_state_digest(a, da);
    pchie_body_state_digest(b, db);
    return memcmp(da, db, 32) == 0;
}

/* ---- the parser (fail-closed, in reflect.c's discipline) ---- */
static bool take_field(const char *text, size_t len, size_t *pos, size_t want, char *out, size_t cap) {
    if (want >= cap || want > len) return false;
    if (*pos + want >= len || text[*pos + want] != '\n') return false;
    memcpy(out, text + *pos, want);
    out[want] = '\0';
    *pos += want + 1;
    return true;
}
static bool take_nl(const char *text, size_t len, size_t *pos) {
    if (*pos >= len || text[*pos] != '\n') return false;
    ++*pos;
    return true;
}
static bool at(const char *text, size_t len, size_t pos, const char *kw) {
    const size_t k = strlen(kw);
    return pos + k <= len && memcmp(text + pos, kw, k) == 0;
}
static bool parse_text_field(const char *text, size_t len, size_t *pos, const char *tag, char *out, size_t cap,
                             pchie_err *err) {
    size_t want = 0;
    int used = 0;
    if (!at(text, len, *pos, tag) || sscanf(text + *pos, "%*s %zu%n", &want, &used) != 1) {
        if (err) pchie_err_set(err, "body: bad %s line", tag);
        return false;
    }
    *pos += (size_t)used;
    if (!take_nl(text, len, pos) || !take_field(text, len, pos, want, out, cap)) {
        if (err) pchie_err_set(err, "body: truncated %s payload", tag);
        return false;
    }
    return true;
}
static bool parse_component(const char *text, size_t len, size_t *pos, const char *tag, pchie_body_component *c,
                            pchie_err *err) {
    int present = 0, ax = 0, ay = 0, used = 0;
    size_t want = 0;
    if (!at(text, len, *pos, tag) ||
        sscanf(text + *pos, "%*s %d %d %d %zu%n", &present, &ax, &ay, &want, &used) != 4) {
        if (err) pchie_err_set(err, "body: bad %s line", tag);
        return false;
    }
    if (present != 0 && present != 1) {
        if (err) pchie_err_set(err, "body: bad component presence flag");
        return false;
    }
    *pos += (size_t)used;
    c->present = present != 0;
    c->anchor_x = (int16_t)ax;
    c->anchor_y = (int16_t)ay;
    if (!take_nl(text, len, pos) || !take_field(text, len, pos, want, c->part_name, sizeof c->part_name)) {
        if (err) pchie_err_set(err, "body: truncated component payload");
        return false;
    }
    return true;
}
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool pchie_body_state_parse(const uint8_t *data, size_t len, pchie_body_state *out, pchie_err *err) {
    if (!data || !out) {
        if (err) pchie_err_set(err, "body: nothing to parse");
        return false;
    }
    char *text = malloc(len + 1);
    if (!text) {
        if (err) pchie_err_set(err, "body: out of memory");
        return false;
    }
    memcpy(text, data, len);
    text[len] = '\0';
    pchie_body_state st;
    memset(&st, 0, sizeof st);
    st.expression.top_emotion = -1;
    bool ok = false;
    const char *hdr = "BODYSTATE 1\n";
    if (len < strlen(hdr) || memcmp(text, hdr, strlen(hdr)) != 0) {
        if (err) pchie_err_set(err, "body: bad body-state header");
        goto done;
    }
    size_t pos = strlen(hdr);
    {
        char word[16];
        int used = 0;
        if (!at(text, len, pos, "APPEARANCE") || sscanf(text + pos, "APPEARANCE %15s%n", word, &used) != 1) {
            if (err) pchie_err_set(err, "body: bad APPEARANCE line");
            goto done;
        }
        if (strcmp(word, "DECIDED") == 0) st.appearance_state = PCHIE_BODY_APPEARANCE_DECIDED;
        else if (strcmp(word, "UNDECIDED") == 0) st.appearance_state = PCHIE_BODY_APPEARANCE_UNDECIDED;
        else {
            if (err) pchie_err_set(err, "body: bad appearance state");
            goto done;
        }
        pos += (size_t)used;
        if (!take_nl(text, len, &pos)) goto done;
    }
    {
        int used = 0;
        if (!at(text, len, pos, "DIGEST")) {
            if (err) pchie_err_set(err, "body: missing DIGEST line");
            goto done;
        }
        if (at(text, len, pos, "DIGEST -\n")) {
            if (st.appearance_state == PCHIE_BODY_APPEARANCE_DECIDED) {
                if (err) pchie_err_set(err, "body: a DECIDED appearance needs its digest");
                goto done;
            }
            pos += strlen("DIGEST -\n");
        } else {
            char hex[65];
            if (sscanf(text + pos, "DIGEST %64s%n", hex, &used) != 1 || strlen(hex) != 64) {
                if (err) pchie_err_set(err, "body: bad DIGEST line");
                goto done;
            }
            if (st.appearance_state != PCHIE_BODY_APPEARANCE_DECIDED) {
                if (err) pchie_err_set(err, "body: an UNDECIDED appearance carries no digest");
                goto done;
            }
            for (int i = 0; i < 32; ++i) {
                const int hi = hexval(hex[2 * i]), lo = hexval(hex[2 * i + 1]);
                if (hi < 0 || lo < 0) {
                    if (err) pchie_err_set(err, "body: bad digest hex");
                    goto done;
                }
                st.appearance_digest[i] = (uint8_t)(hi * 16 + lo);
            }
            pos += (size_t)used;
            if (!take_nl(text, len, &pos)) goto done;
        }
    }
    if (!parse_text_field(text, len, &pos, "FORM", st.form, sizeof st.form, err)) goto done;
    if (st.appearance_state == PCHIE_BODY_APPEARANCE_UNDECIDED &&
        (st.form[0] != '\0')) {
        if (err) pchie_err_set(err, "body: an UNDECIDED appearance carries no form");
        goto done;
    }
    if (!parse_component(text, len, &pos, "HEAD", &st.head, err) ||
        !parse_component(text, len, &pos, "TORSO", &st.torso, err) ||
        !parse_component(text, len, &pos, "ARM_LEFT", &st.arm_left, err) ||
        !parse_component(text, len, &pos, "ARM_RIGHT", &st.arm_right, err) ||
        !parse_component(text, len, &pos, "LEG_LEFT", &st.leg_left, err) ||
        !parse_component(text, len, &pos, "LEG_RIGHT", &st.leg_right, err))
        goto done;
    {
        size_t n = 0;
        int used = 0;
        if (!at(text, len, pos, "OUTFIT") || sscanf(text + pos, "OUTFIT %zu%n", &n, &used) != 1 ||
            n > PCHIE_BODY_MAX_OUTFIT) {
            if (err) pchie_err_set(err, "body: bad OUTFIT line");
            goto done;
        }
        pos += (size_t)used;
        if (!take_nl(text, len, &pos)) goto done;
        st.n_outfit = n;
        for (size_t i = 0; i < n; ++i)
            if (!parse_text_field(text, len, &pos, "G", st.outfit[i], PCHIE_AVATAR_GARMENT_CAP, err)) goto done;
    }
    {
        size_t n = 0;
        int used = 0;
        if (!at(text, len, pos, "ACCESSORIES") || sscanf(text + pos, "ACCESSORIES %zu%n", &n, &used) != 1 ||
            n > PCHIE_BODY_MAX_ACCESSORIES) {
            if (err) pchie_err_set(err, "body: bad ACCESSORIES line");
            goto done;
        }
        pos += (size_t)used;
        if (!take_nl(text, len, &pos)) goto done;
        st.n_accessories = n;
        for (size_t i = 0; i < n; ++i)
            if (!parse_text_field(text, len, &pos, "A", st.accessories[i], PCHIE_AVATAR_GARMENT_CAP, err)) goto done;
    }
    {
        long long px = 0, py = 0;
        unsigned long long tick = 0, ctick = 0;
        int used = 0;
        if (!at(text, len, pos, "ANIM") ||
            sscanf(text + pos, "ANIM %d %d %d %d %lld %lld %llu %llu%n", &st.anim.animation, &st.anim.frame_index,
                   &st.anim.facing, &st.anim.posture, &px, &py, &tick, &ctick, &used) != 8) {
            if (err) pchie_err_set(err, "body: bad ANIM line");
            goto done;
        }
        st.anim.position_x = (int32_t)px;
        st.anim.position_y = (int32_t)py;
        st.anim.tick = (uint64_t)tick;
        st.anim.clip_tick = (uint64_t)ctick;
        pos += (size_t)used;
        if (!take_nl(text, len, &pos)) goto done;
        if (!anim_valid(&st.anim, err)) goto done;
    }
    {
        int used = 0;
        if (!at(text, len, pos, "ACTIVITY") || sscanf(text + pos, "ACTIVITY %d%n", &st.current_activity, &used) != 1 ||
            st.current_activity < 0 || st.current_activity >= PCHIE_ACTIVITY_COUNT) {
            if (err) pchie_err_set(err, "body: bad ACTIVITY line");
            goto done;
        }
        pos += (size_t)used;
        if (!take_nl(text, len, &pos)) goto done;
    }
    {
        int top = -1, used = 0;
        unsigned tv = 0, eye = 0, mouth = 0, head = 0, pm = 0, arms = 0, ind = 0;
        if (!at(text, len, pos, "EXPRESSION") ||
            sscanf(text + pos, "EXPRESSION %d %u %u %u %u %u %u %u%n", &top, &tv, &eye, &mouth, &head, &pm, &arms,
                   &ind, &used) != 8 ||
            top < -1 || top >= PCHIE_EMOTION_COUNT || tv > 255 || eye >= PCHIE_EYE_COUNT ||
            mouth >= PCHIE_MOUTH_COUNT || head >= PCHIE_HEAD_COUNT || pm >= PCHIE_POSTURE_MOD_COUNT ||
            arms >= PCHIE_ARMS_COUNT || ind >= PCHIE_INDICATOR_COUNT) {
            if (err) pchie_err_set(err, "body: bad EXPRESSION line");
            goto done;
        }
        st.expression.top_emotion = top;
        st.expression.top_value = (uint8_t)tv;
        st.expression.eye_shape = (uint8_t)eye;
        st.expression.mouth_shape = (uint8_t)mouth;
        st.expression.head_orientation = (uint8_t)head;
        st.expression.posture_modifier = (uint8_t)pm;
        st.expression.arm_position = (uint8_t)arms;
        st.expression.indicator = (uint8_t)ind;
        pos += (size_t)used;
        if (!take_nl(text, len, &pos)) goto done;
    }
    if (at(text, len, pos, "END\n")) {
        pos += 4;
        ok = pos == len; /* trailing bytes refuse the parse */
        if (!ok && err) pchie_err_set(err, "body: trailing bytes after END");
    } else {
        if (err) pchie_err_set(err, "body: missing END");
    }
    if (ok) *out = st;
done:
    free(text);
    return ok;
}
