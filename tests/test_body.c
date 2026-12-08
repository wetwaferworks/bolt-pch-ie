/* Body schema tests (Gizmo's Modular Character Body System brief v0.1 sections
 * 2/6/7 and JD's harness AnimState bootstrap, Dec 8, 2026; built Dec 8, 2026):
 * the harness bootstraps the AnimState on first open and never re-bootstraps;
 * appearance reads fail closed until the avatar record is DECIDED and then
 * populate from the record itself; transitions and walking steps seal exactly
 * one BODY_STATE event each; frame advancement is a deterministic function of
 * the tick (the same activity script replays to the same frames); the composed
 * expression is representation only and never writes back into emotion state;
 * snapshots round-trip byte-exactly and corrupt ones fail closed. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#define _GNU_SOURCE
#include "pchie_c/body.h"
#include "pchie_c/reflect.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[BODY] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

/* ---- journal observer: records every appended record's payload ---- */
typedef struct {
    size_t n;
    uint8_t code[64];
    size_t len[64];
    uint8_t payload[64][256];
} journal_log;
static void observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)c;
    journal_log *log = ctx;
    if (!r || log->n >= 64) return;
    const size_t n = r->payload_len < 256 ? r->payload_len : 256;
    memcpy(log->payload[log->n], r->payload, n);
    log->len[log->n] = r->payload_len;
    log->code[log->n] = r->payload_len ? r->payload[0] : 0;
    ++log->n;
}
static size_t count_code(const journal_log *log, size_t from, uint8_t code) {
    size_t n = 0;
    for (size_t i = from; i < log->n; ++i)
        if (log->code[i] == code) ++n;
    return n;
}
static pchie_hash_chain *new_chain(journal_log *log) {
    pchie_hash_chain *chain = malloc(sizeof *chain);
    pchie_chain_init_sha256(chain);
    memset(log, 0, sizeof *log);
    chain->observer = observe;
    chain->observer_ctx = log;
    return chain;
}

/* ---- the determinism script: steps and ticks, recorded after every op ---- */
typedef struct {
    int32_t x, y;
    int frame;
    int facing;
    unsigned long long tick;
} frame_rec;
static frame_rec g_trace[64];
static size_t g_trace_n;
static void trace(pchie_body *b) {
    pchie_body_state st;
    pchie_body_snapshot(b, &st);
    g_trace[g_trace_n].x = st.anim.position_x;
    g_trace[g_trace_n].y = st.anim.position_y;
    g_trace[g_trace_n].frame = st.anim.frame_index;
    g_trace[g_trace_n].facing = st.anim.facing;
    g_trace[g_trace_n].tick = (unsigned long long)st.anim.tick;
    ++g_trace_n;
}
static void run_script(pchie_body *b) {
    g_trace_n = 0;
    trace(b); /* the bootstrap state */
    pchie_err err;
    pchie_body_step(b, 2, 0, &err);
    trace(b);
    pchie_body_step(b, 2, 0, &err);
    trace(b);
    pchie_body_tick(b);
    trace(b);
    pchie_body_tick(b);
    trace(b);
    pchie_body_step(b, 0, 3, &err);
    trace(b);
    pchie_body_step(b, -1, 0, &err);
    trace(b);
    pchie_body_tick(b);
    trace(b);
}

int main(void) {
    pchie_err err;

    /* The schema vocabularies. */
    check(pchie_facing_name(PCHIE_FACING_UP) && strcmp(pchie_facing_name(PCHIE_FACING_UP), "up") == 0 &&
              pchie_facing_name(PCHIE_FACING_COUNT) == NULL && pchie_posture_name(-1) == NULL,
          "facing/posture name tables answer in range and refuse outside it");
    check(pchie_activity_name(PCHIE_ACTIVITY_DREAMING) && pchie_clip_name(PCHIE_CLIP_DREAM) &&
              pchie_activity_name(PCHIE_ACTIVITY_COUNT) == NULL,
          "activity and clip tables cover the brief's activity list");
    pchie_clip_info ci;
    check(pchie_clip_info_get(PCHIE_CLIP_WALK, &ci) && ci.frames == 4 && ci.ticks_per_frame >= 1 &&
              !pchie_clip_info_get(PCHIE_CLIP_COUNT, &ci),
          "the walk clip has four frames (brief section 3: 4-6 per direction)");
    check(pchie_avatar_garment_vocab_index("glasses") >= 0 && pchie_avatar_garment_vocab_index("scarf") >= 0 &&
              pchie_avatar_garment_vocab_index("hoodie") >= 0 && pchie_avatar_garment_vocab_index("earrings") >= 0 &&
              pchie_avatar_part_vocab_index("hair") >= 0,
          "the wardrobe vocabulary carries section 6: accessories, hoodies, hairstyle");
    check(pchie_body_garment_is_accessory("glasses") && pchie_body_garment_is_accessory("backpack") &&
              !pchie_body_garment_is_accessory("shirt") && !pchie_body_garment_is_accessory(NULL),
          "the accessory classification splits glasses/backpack from clothing");

    /* (1) the bootstrap: first open creates and seals the neutral AnimState. */
    journal_log log;
    pchie_hash_chain *chain = new_chain(&log);
    pchie_avatar *av = pchie_avatar_new();
    pchie_avatar_bind_journal(av, chain);
    pchie_body *body = pchie_body_new();
    pchie_body_bind_avatar(body, av);
    pchie_body_bind_journal(body, chain);
    check(!pchie_body_is_open(body), "a new body is not open yet");
    check(pchie_body_open(body, &err) && pchie_body_is_open(body), "first open bootstraps the body");
    check(log.n == 1 && count_code(&log, 0, PCHIE_BODY_EV_BOOTSTRAP) == 1 && log.len[0] == 13,
          "the bootstrap sealed exactly one BODY_BOOTSTRAP event (32)");
    pchie_body_state st;
    pchie_body_snapshot(body, &st);
    check(st.anim.position_x == PCHIE_BODY_HOME_X && st.anim.position_y == PCHIE_BODY_HOME_Y &&
              st.anim.facing == PCHIE_FACING_DOWN && st.anim.posture == PCHIE_POSTURE_STANDING &&
              st.anim.animation == PCHIE_CLIP_IDLE && st.anim.frame_index == 0 && st.anim.tick == 0 &&
              st.current_activity == PCHIE_ACTIVITY_IDLE,
          "the bootstrap AnimState stands idle at the home position, tick 0");
    check(st.head.present && st.torso.present && st.arm_left.present && st.arm_right.present && st.leg_left.present &&
              st.leg_right.present && strcmp(st.head.part_name, "head") == 0 &&
              strcmp(st.torso.part_name, "body") == 0 && strcmp(st.leg_right.part_name, "leg_right") == 0,
          "all six components are present, anchored to their avatar-record parts");
    check(st.appearance_state == PCHIE_BODY_APPEARANCE_UNDECIDED && st.form[0] == '\0' && st.n_outfit == 0 &&
              st.n_accessories == 0,
          "the bootstrap appearance reports UNDECIDED: no form, no outfit, no face");

    /* (2) second open: no re-bootstrap, no seal, no change. */
    const size_t len_after_first = pchie_chain_length(chain);
    pchie_body_state before;
    pchie_body_snapshot(body, &before);
    check(pchie_body_open(body, &err) && pchie_chain_length(chain) == len_after_first && log.n == 1,
          "a second open seals nothing and does not re-bootstrap");
    pchie_body_snapshot(body, &st);
    check(pchie_body_state_equal(&before, &st), "a second open changes no state");

    /* (3) appearance fail-closed until a decision; the bootstrap flag survives
     * a mere proposal and clears only at the decision. */
    const pchie_avatar_record *seen = NULL;
    check(!pchie_body_appearance(body, &seen, &err) && seen == NULL,
          "the body's appearance read fails closed with nothing decided");
    pchie_avatar_record def;
    pchie_avatar_record_default(&def);
    check(pchie_avatar_propose(av, &def, &err), "the vendor proposes the default self-image");
    pchie_body_snapshot(body, &st);
    check(st.appearance_state == PCHIE_BODY_APPEARANCE_UNDECIDED && !pchie_body_appearance(body, &seen, &err),
          "a PROPOSED record does not populate the body: still UNDECIDED");
    check(pchie_avatar_decide(av, &err), "the model decides its self-image");
    pchie_body_snapshot(body, &st);
    uint8_t want_digest[32];
    pchie_avatar_record_digest(&def, PCHIE_ENTRY_DECIDED, want_digest);
    check(st.appearance_state == PCHIE_BODY_APPEARANCE_DECIDED &&
              memcmp(st.appearance_digest, want_digest, 32) == 0 && strcmp(st.form, "anthropomorphic") == 0 &&
              st.n_outfit == 3 && strcmp(st.outfit[0], "shirt") == 0 && strcmp(st.outfit[2], "shoes") == 0 &&
              st.n_accessories == 0,
          "after the decision the body reads its appearance FROM the record (digest, form, outfit)");
    check(pchie_body_appearance(body, &seen, &err) && seen && pchie_avatar_record_equal(seen, &def),
          "the body's appearance read now returns exactly the decided record");

    /* An outfit change through Propose/Decide is reflected with no second
     * write, and accessories split from clothing. */
    pchie_avatar_record dressed = def;
    snprintf(dressed.garments[dressed.n_garments].name, PCHIE_AVATAR_GARMENT_CAP, "%s", "glasses");
    snprintf(dressed.garments[dressed.n_garments].description, PCHIE_AVATAR_DESC_CAP, "%s", "round spectacles");
    ++dressed.n_garments;
    snprintf(dressed.garments[dressed.n_garments].name, PCHIE_AVATAR_GARMENT_CAP, "%s", "scarf");
    snprintf(dressed.garments[dressed.n_garments].description, PCHIE_AVATAR_DESC_CAP, "%s", "a green scarf");
    ++dressed.n_garments;
    check(pchie_avatar_decide_record(av, &dressed, &err), "a new outfit is decided through the ordinary path");
    pchie_body_snapshot(body, &st);
    check(st.n_outfit == 3 && st.n_accessories == 2 && strcmp(st.accessories[0], "glasses") == 0 &&
              strcmp(st.accessories[1], "scarf") == 0,
          "the body reflects the decided outfit change, accessories split from clothing");

    /* An invalid part name is refused and the appearance stays as decided. */
    pchie_avatar_record winged = dressed;
    snprintf(winged.parts[winged.n_parts].name, PCHIE_AVATAR_NAME_CAP, "%s", "wing");
    snprintf(winged.parts[winged.n_parts].proportion, PCHIE_AVATAR_PROPORTION_CAP, "%s", "broad");
    winged.parts[winged.n_parts].features[0] = '\0';
    winged.parts[winged.n_parts].description[0] = '\0';
    ++winged.n_parts;
    check(!pchie_avatar_decide_record(av, &winged, &err), "a part outside the vocabulary cannot be decided");
    pchie_body_snapshot(body, &st);
    check(st.appearance_state == PCHIE_BODY_APPEARANCE_DECIDED && st.n_accessories == 2,
          "the refused record changed nothing in the body");

    /* (4) transitions seal exactly one BODY_STATE event, carrying the result. */
    const size_t logn0 = log.n;
    pchie_body_change chg;
    memset(&chg, 0, sizeof chg);
    chg.fields = PCHIE_BODY_FIELD_POSTURE | PCHIE_BODY_FIELD_ACTIVITY | PCHIE_BODY_FIELD_ANIMATION;
    chg.posture = PCHIE_POSTURE_SITTING;
    chg.activity = PCHIE_ACTIVITY_STUDYING;
    chg.animation = PCHIE_CLIP_STUDY;
    check(pchie_body_apply(body, &chg, &err), "a transition applies (sit down to study)");
    check(log.n == logn0 + 1 && count_code(&log, logn0, PCHIE_BODY_EV_STATE) == 1 && log.len[logn0] == 25,
          "the transition sealed exactly one BODY_STATE event (31), 25 bytes");
    check(log.payload[logn0][14] == PCHIE_POSTURE_SITTING && log.payload[logn0][15] == PCHIE_ACTIVITY_STUDYING &&
              log.payload[logn0][16] == PCHIE_CLIP_STUDY,
          "the sealed event carries the resulting posture, activity and clip");
    pchie_body_snapshot(body, &st);
    check(st.anim.posture == PCHIE_POSTURE_SITTING && st.current_activity == PCHIE_ACTIVITY_STUDYING &&
              st.anim.animation == PCHIE_CLIP_STUDY && st.anim.frame_index == 0 && st.anim.clip_tick == 0,
          "the body holds the transition, the new clip at its first frame");
    memset(&chg, 0, sizeof chg);
    check(!pchie_body_apply(body, &chg, &err) && log.n == logn0 + 1, "an empty transition refuses and seals nothing");
    chg.fields = PCHIE_BODY_FIELD_POSTURE;
    chg.posture = 99;
    check(!pchie_body_apply(body, &chg, &err) && log.n == logn0 + 1,
          "an out-of-range posture refuses and seals nothing");
    chg.fields = 1u << 9;
    check(!pchie_body_apply(body, &chg, &err) && log.n == logn0 + 1,
          "an unknown field bit refuses and seals nothing");

    /* Stand back up for the walking pins. */
    memset(&chg, 0, sizeof chg);
    chg.fields = PCHIE_BODY_FIELD_POSTURE | PCHIE_BODY_FIELD_ACTIVITY | PCHIE_BODY_FIELD_ANIMATION;
    chg.posture = PCHIE_POSTURE_STANDING;
    chg.activity = PCHIE_ACTIVITY_IDLE;
    chg.animation = PCHIE_CLIP_IDLE;
    pchie_body_apply(body, &chg, &err);

    /* (5) steps: facing follows the dominant axis, each step seals one event. */
    const size_t logn1 = log.n;
    check(!pchie_body_step(body, 0, 0, &err) && log.n == logn1, "a (0,0) step refuses: standing still is a tick");
    check(pchie_body_step(body, 3, 0, &err), "a step east applies");
    pchie_body_snapshot(body, &st);
    check(st.anim.facing == PCHIE_FACING_RIGHT && st.current_activity == PCHIE_ACTIVITY_WALKING &&
              st.anim.animation == PCHIE_CLIP_WALK,
          "the step faces east and walks");
    check(pchie_body_step(body, 0, 5, &err), "a step south applies");
    pchie_body_snapshot(body, &st);
    check(st.anim.facing == PCHIE_FACING_DOWN, "the longer axis faces the step south");
    check(pchie_body_step(body, -2, 1, &err), "a step west applies");
    pchie_body_snapshot(body, &st);
    check(st.anim.facing == PCHIE_FACING_LEFT, "the longer axis faces the step west");
    check(pchie_body_step(body, 1, -4, &err), "a step north applies");
    pchie_body_snapshot(body, &st);
    check(st.anim.facing == PCHIE_FACING_UP && st.anim.position_x == PCHIE_BODY_HOME_X + 2 &&
              st.anim.position_y == PCHIE_BODY_HOME_Y + 2,
          "the longer axis faces the step north; the position accumulated every step");
    check(count_code(&log, logn1, PCHIE_BODY_EV_STATE) == 4, "four steps sealed exactly four BODY_STATE events");

    /* Idle frame law: the idle clip breathes at (tick / 8) % 2. */
    journal_log log2;
    pchie_hash_chain *chain2 = new_chain(&log2);
    pchie_body *idler = pchie_body_new();
    pchie_body_bind_journal(idler, chain2);
    pchie_body_open(idler, &err);
    for (int i = 0; i < 7; ++i) pchie_body_tick(idler);
    pchie_body_snapshot(idler, &st);
    check(st.anim.tick == 7 && st.anim.frame_index == 0, "seven idle ticks: still the first breathing frame");
    pchie_body_tick(idler);
    pchie_body_snapshot(idler, &st);
    check(st.anim.tick == 8 && st.anim.frame_index == 1, "the eighth idle tick turns the breathing frame");
    check(pchie_chain_length(chain2) == 1, "ticks seal nothing: the journal holds only the bootstrap");

    /* (6) determinism: the same activity script, two bodies, one frame trace. */
    journal_log logA, logB;
    pchie_hash_chain *chainA = new_chain(&logA), *chainB = new_chain(&logB);
    pchie_body *bodyA = pchie_body_new(), *bodyB = pchie_body_new();
    pchie_body_bind_journal(bodyA, chainA);
    pchie_body_bind_journal(bodyB, chainB);
    pchie_body_open(bodyA, &err);
    pchie_body_open(bodyB, &err);
    frame_rec traceA[64];
    size_t nA;
    run_script(bodyA);
    memcpy(traceA, g_trace, g_trace_n * sizeof g_trace[0]);
    nA = g_trace_n;
    run_script(bodyB);
    check(nA == g_trace_n && memcmp(traceA, g_trace, nA * sizeof g_trace[0]) == 0,
          "the same activity script replays to the identical frame sequence");
    check(traceA[1].frame == 0 && traceA[2].frame == 1 && traceA[4].frame == 2 && traceA[5].x == traceA[0].x + 4 &&
              traceA[5].y == traceA[0].y + 3,
          "the walk frames advance by the clip table (0,1,2) and the path lands where the steps put it");
    uint8_t headA[32], headB[32];
    pchie_chain_head(chainA, headA);
    pchie_chain_head(chainB, headB);
    check(memcmp(headA, headB, 32) == 0 && pchie_chain_length(chainA) == pchie_chain_length(chainB),
          "two runs of the script seal identical journals (head and length)");

    /* (7) restore: a snapshotted body opens without bootstrapping. */
    pchie_body_snapshot(bodyA, &before);
    journal_log log3;
    pchie_hash_chain *chain3 = new_chain(&log3);
    pchie_body *restored = pchie_body_new();
    pchie_body_bind_journal(restored, chain3);
    check(pchie_body_restore(restored, &before, &err) && pchie_body_is_open(restored),
          "a snapshot restores into a fresh holder");
    check(pchie_body_open(restored, &err) && log3.n == 0 && count_code(&log3, 0, PCHIE_BODY_EV_BOOTSTRAP) == 0,
          "opening a restored body seals no bootstrap: its first state already happened");
    pchie_body_snapshot(restored, &st);
    check(pchie_body_state_equal(&before, &st), "the restored body snapshots identically to its source");

    /* (8) the expression: composed parameters, distinct per top emotion, and
     * representation only (inputs and the emotion pillar untouched). */
    uint8_t emo[PCHIE_EMOTION_COUNT];
    bool eset[PCHIE_EMOTION_COUNT];
    memset(emo, 0, sizeof emo);
    memset(eset, 0, sizeof eset);
    pchie_expression ex;
    pchie_body_compose_expression(emo, eset, &ex);
    check(ex.top_emotion == -1 && ex.eye_shape == PCHIE_EYE_NEUTRAL && ex.indicator == PCHIE_INDICATOR_NONE,
          "no emotion set composes the neutral descriptor");
    const int joy = pchie_pillars_emotion_index("Joy"), anger = pchie_pillars_emotion_index("Anger"),
              sad = pchie_pillars_emotion_index("Sadness"), calm = pchie_pillars_emotion_index("Calmness");
    uint8_t emo_in[PCHIE_EMOTION_COUNT];
    bool eset_in[PCHIE_EMOTION_COUNT];
    memset(emo_in, 0, sizeof emo_in);
    memset(eset_in, 0, sizeof eset_in);
    emo_in[joy] = 200;
    eset_in[joy] = true;
    uint8_t emo_copy[PCHIE_EMOTION_COUNT];
    bool eset_copy[PCHIE_EMOTION_COUNT];
    memcpy(emo_copy, emo_in, sizeof emo_in);
    memcpy(eset_copy, eset_in, sizeof eset_in);
    pchie_expression joy_ex, anger_ex, sad_ex, calm_ex;
    pchie_body_compose_expression(emo_in, eset_in, &joy_ex);
    check(joy_ex.top_emotion == joy && joy_ex.top_value == 200 && joy_ex.eye_shape == PCHIE_EYE_HAPPY_CLOSED &&
              joy_ex.mouth_shape == PCHIE_MOUTH_GRIN && joy_ex.indicator == PCHIE_INDICATOR_HEARTS,
          "Joy composes its descriptor (closed happy eyes, grin, hearts)");
    check(memcmp(emo_in, emo_copy, sizeof emo_in) == 0 && memcmp(eset_in, eset_copy, sizeof eset_in) == 0,
          "composition leaves its input arrays byte-identical: representation only");
    memset(emo_in, 0, sizeof emo_in);
    memset(eset_in, 0, sizeof eset_in);
    emo_in[anger] = 180;
    eset_in[anger] = true;
    pchie_body_compose_expression(emo_in, eset_in, &anger_ex);
    emo_in[anger] = 0;
    eset_in[anger] = false;
    emo_in[sad] = 150;
    eset_in[sad] = true;
    pchie_body_compose_expression(emo_in, eset_in, &sad_ex);
    emo_in[sad] = 0;
    eset_in[sad] = false;
    emo_in[calm] = 120;
    eset_in[calm] = true;
    pchie_body_compose_expression(emo_in, eset_in, &calm_ex);
    check(!pchie_expression_equal(&joy_ex, &anger_ex) && !pchie_expression_equal(&joy_ex, &sad_ex) &&
              !pchie_expression_equal(&anger_ex, &sad_ex) && !pchie_expression_equal(&joy_ex, &calm_ex) &&
              joy_ex.eye_shape != anger_ex.eye_shape && sad_ex.head_orientation == PCHIE_HEAD_BOWED &&
              anger_ex.indicator == PCHIE_INDICATOR_ANGER,
          "distinct top emotions compose distinct descriptors");
    memset(emo_in, 0, sizeof emo_in);
    memset(eset_in, 0, sizeof eset_in);
    emo_in[joy] = 100;
    eset_in[joy] = true;
    emo_in[anger] = 100;
    eset_in[anger] = true;
    pchie_body_compose_expression(emo_in, eset_in, &ex);
    check(ex.top_emotion == anger, "a tie breaks to the lower vocabulary index (Anger before Joy)");

    /* The pillar itself is never written by composing or by the body's cache. */
    pchie_pillars *pp = pchie_pillars_new();
    pchie_pillars_bind_journal(pp, chain);
    pchie_pillars_emotion_set(pp, "Joy", 200, &err);
    pchie_pillars_emotion_set(pp, "Calmness", 90, &err);
    uint8_t dig_before[32], dig_after[32];
    pchie_pillars_digest(pp, PCHIE_PILLAR_EMOTION, dig_before);
    pchie_meditation med;
    check(pchie_reflect_meditate(pp, chain, 4, &med, &err), "a meditation assembles the vector the body composes from");
    pchie_body_update_expression(body, med.emotion, med.emotion_set);
    pchie_pillars_digest(pp, PCHIE_PILLAR_EMOTION, dig_after);
    check(memcmp(dig_before, dig_after, 32) == 0, "composing the body's expression never writes the emotion pillar");
    pchie_body_snapshot(body, &st);
    check(st.expression.top_emotion == joy && st.expression.top_value == 200,
          "the body caches the composed descriptor (Joy, from the meditation's own arrays)");
    pchie_meditation_free(&med);

    /* (9) the snapshot round-trip: serialize, parse, byte-exact; corruption
     * fails closed. */
    pchie_body_state rich;
    pchie_body_snapshot(body, &rich);
    pchie_buf bytes;
    pchie_buf_init(&bytes);
    check(pchie_body_state_serialize(&rich, &bytes), "the snapshot serializes");
    pchie_body_state back;
    check(pchie_body_state_parse(bytes.data, bytes.len, &back, &err) && pchie_body_state_equal(&rich, &back),
          "the snapshot round-trips to an equal state");
    pchie_buf bytes2;
    pchie_buf_init(&bytes2);
    pchie_body_state_serialize(&back, &bytes2);
    check(bytes.len == bytes2.len && memcmp(bytes.data, bytes2.data, bytes.len) == 0,
          "the round-trip is byte-exact");
    pchie_buf_free(&bytes2);
    check(!pchie_body_state_parse(bytes.data, bytes.len - 5, &back, &err), "a truncated snapshot refuses to parse");
    {
        pchie_buf trailed;
        pchie_buf_init(&trailed);
        pchie_buf_append(&trailed, bytes.data, bytes.len);
        pchie_buf_append_str(&trailed, "junk\n");
        check(!pchie_body_state_parse(trailed.data, trailed.len, &back, &err),
              "trailing bytes after END refuse the parse");
        pchie_buf_free(&trailed);
    }
    {
        /* Corrupt one digest hex digit into a non-hex character, same length. */
        char *copy = malloc(bytes.len + 1);
        memcpy(copy, bytes.data, bytes.len);
        copy[bytes.len] = '\0';
        char *d = strstr(copy, "DIGEST ");
        check(d != NULL, "the decided snapshot carries a digest line to corrupt");
        if (d) {
            d[7] = 'z';
            check(!pchie_body_state_parse((const uint8_t *)copy, bytes.len, &back, &err),
                  "a corrupt digest refuses the parse");
        }
        free(copy);
    }
    pchie_buf_free(&bytes);

    /* An unopened body refuses to act. */
    pchie_body *closed = pchie_body_new();
    memset(&chg, 0, sizeof chg);
    chg.fields = PCHIE_BODY_FIELD_POSTURE;
    chg.posture = PCHIE_POSTURE_SITTING;
    check(!pchie_body_apply(closed, &chg, &err) && !pchie_body_step(closed, 1, 0, &err),
          "an unopened body refuses transitions and steps");
    pchie_body_free(closed);

    pchie_body_free(restored);
    pchie_body_free(bodyA);
    pchie_body_free(bodyB);
    pchie_body_free(idler);
    pchie_body_free(body);
    pchie_avatar_free(av);
    pchie_pillars_free(pp);
    pchie_chain_destroy(chain);
    pchie_chain_destroy(chain2);
    pchie_chain_destroy(chainA);
    pchie_chain_destroy(chainB);
    pchie_chain_destroy(chain3);
    free(chain);
    free(chain2);
    free(chainA);
    free(chainB);
    free(chain3);
    printf("[BODY] %s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILURES", g_fail);
    return g_fail == 0 ? 0 : 1;
}
