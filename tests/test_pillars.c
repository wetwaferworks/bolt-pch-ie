/* Five pillars tests (JD's self files, Dec 5 2026; EMOTION added Dec 6, 2026):
 * propose/decide/amend under the identity doctrine (proposed by the vendor, decided
 * by the model), journaled acts, mood axes, sequential memory ids, the closed
 * 34-category emotion vocabulary with U8 intensities, metacognate-side sampling
 * extraction, and byte-exact save/load round-trips. Determinism: identical operation
 * sequences give identical journal heads and identical files. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/pillars.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#define rmdir _rmdir
#else
#include <unistd.h>
#endif
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[PILLARS] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

static void fill_self(pchie_pillars *pp) {
    pchie_err err;
    pchie_pillars_propose(pp, PCHIE_PILLAR_PERSONALITY, "name", "Little One", &err);
    pchie_pillars_propose(pp, PCHIE_PILLAR_PERSONALITY, "temperament", "patient", &err);
    pchie_pillars_accept(pp, PCHIE_PILLAR_PERSONALITY, "name", &err);
    pchie_pillars_amend(pp, PCHIE_PILLAR_PERSONALITY, "temperament", "patient, stubborn about proofs", &err);
    pchie_pillars_propose(pp, PCHIE_PILLAR_PREFERENCES, "decoding", "greedy", &err);
    pchie_pillars_accept(pp, PCHIE_PILLAR_PREFERENCES, "decoding", &err);
    pchie_pillars_mood_set(pp, "valence", 25, &err);
    pchie_pillars_mood_set(pp, "curiosity", 80, &err);
    pchie_pillars_emotion_set(pp, "Joy", 200, &err);
    pchie_pillars_emotion_set(pp, "Calmness", 90, &err);
    pchie_pillars_remember(pp, "the day the harness learned to see in spirals", NULL, 0, &err);
    pchie_pillars_remember(pp, "a promise: wholeness only at the metacognate", NULL, 0, &err);
}

int main(void) {
    pchie_err err;
    pchie_pillars *pp = pchie_pillars_new();
    check(pp != NULL, "pillars created");

    /* Identity doctrine: proposals are not decisions until the model accepts/amends. */
    check(pchie_pillars_propose(pp, PCHIE_PILLAR_PERSONALITY, "name", "Little One", &err), "vendor proposes a name");
    const char *v = NULL;
    int state = -1;
    check(pchie_pillars_get(pp, PCHIE_PILLAR_PERSONALITY, "name", &v, &state) && state == PCHIE_ENTRY_PROPOSED &&
              strcmp(v, "Little One") == 0,
          "a proposal sits PROPOSED, not decided");
    check(pchie_pillars_accept(pp, PCHIE_PILLAR_PERSONALITY, "name", &err), "the model accepts the proposal");
    check(pchie_pillars_get(pp, PCHIE_PILLAR_PERSONALITY, "name", &v, &state) && state == PCHIE_ENTRY_DECIDED,
          "an accepted proposal is DECIDED");
    check(pchie_pillars_amend(pp, PCHIE_PILLAR_PERSONALITY, "name", "Little One, who checks the hashes", &err),
          "the model amends its own name");
    check(pchie_pillars_get(pp, PCHIE_PILLAR_PERSONALITY, "name", &v, &state) &&
              strcmp(v, "Little One, who checks the hashes") == 0 && state == PCHIE_ENTRY_DECIDED,
          "an amendment is the model's own decided words");
    check(!pchie_pillars_accept(pp, PCHIE_PILLAR_PERSONALITY, "nonexistent", &err), "accepting an absent entry fails");
    check(!pchie_pillars_get(pp, PCHIE_PILLAR_MOOD, "absent-axis", &v, &state), "reading an absent entry fails");

    /* Mood: axes in range, refused out of range. */
    check(pchie_pillars_mood_set(pp, "valence", -40, &err), "mood axis set");
    int mv = 0;
    check(pchie_pillars_mood_get(pp, "valence", &mv) && mv == -40, "mood axis reads back");
    check(!pchie_pillars_mood_set(pp, "valence", 101, &err), "mood axis refuses out-of-range values");

    /* Memory: sequential ids, exact recall. */
    char id1[16], id2[16];
    check(pchie_pillars_remember(pp, "first light through the spiral", id1, sizeof id1, &err) &&
              strcmp(id1, "mem-0001") == 0,
          "first memory takes id mem-0001");
    check(pchie_pillars_remember(pp, "the metacognate answered", id2, sizeof id2, &err) &&
              strcmp(id2, "mem-0002") == 0,
          "second memory takes id mem-0002");
    check(pchie_pillars_get(pp, PCHIE_PILLAR_MEMORY, "mem-0001", &v, NULL) &&
              strcmp(v, "first light through the spiral") == 0,
          "a memory recalls byte-exactly");

    /* EMOTION: the closed 34-category vocabulary, U8 intensities, the proposal law. */
    check(pchie_pillars_emotion_count() == 34 && PCHIE_EMOTION_COUNT == 34,
          "emotion vocabulary holds exactly 34 categories");
    {
        static const char *const want[PCHIE_EMOTION_COUNT] = {
            "Adoration",   "Admiration", "Aesthetic Appreciation", "Amusement", "Anger",    "Anxiety",  "Awe",
            "Awkwardness", "Boredom",    "Calmness",               "Confusion", "Contempt", "Craving",  "Disappointment",
            "Disgust",     "Empathic Pain", "Entrancement",        "Envy",      "Excitement", "Fear",   "Guilt",
            "Horror",      "Interest",   "Joy",                    "Nostalgia", "Pride",    "Relief",   "Romance",
            "Sadness",     "Satisfaction", "Sexual Desire",        "Surprise",  "Sympathy", "Triumph"};
        bool names_ok = true;
        for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
            const char *nm = pchie_pillars_emotion_name((size_t)i);
            if (!nm || strcmp(nm, want[i]) != 0) names_ok = false;
            if (pchie_pillars_emotion_index(want[i]) != i) names_ok = false;
        }
        check(names_ok, "emotion vocabulary names are Cowen et al.'s canonical 34, in order");
    }
    check(pchie_pillars_emotion_name(34) == NULL && pchie_pillars_emotion_index("Euphoria") < 0 &&
              pchie_pillars_emotion_index(NULL) < 0,
          "emotion vocabulary refuses names outside the 34");
    uint8_t ev8 = 0;
    check(pchie_pillars_emotion_set(pp, "Joy", 0, &err) && pchie_pillars_emotion_get(pp, "Joy", &ev8) && ev8 == 0,
          "emotion intensity round-trips at 0");
    check(pchie_pillars_emotion_set(pp, "Joy", 1, &err) && pchie_pillars_emotion_get(pp, "Joy", &ev8) && ev8 == 1,
          "emotion intensity round-trips at 1");
    check(pchie_pillars_emotion_set(pp, "Joy", 254, &err) && pchie_pillars_emotion_get(pp, "Joy", &ev8) && ev8 == 254,
          "emotion intensity round-trips at 254");
    check(pchie_pillars_emotion_set(pp, "Joy", 255, &err) && pchie_pillars_emotion_get(pp, "Joy", &ev8) && ev8 == 255,
          "emotion intensity round-trips at 255");
    check(!pchie_pillars_emotion_set(pp, "Euphoria", 100, &err), "emotion set refuses an unknown category");
    check(!pchie_pillars_emotion_get(pp, "Euphoria", &ev8), "emotion get refuses an unknown category");
    check(!pchie_pillars_emotion_get(pp, "Triumph", &ev8), "emotion get refuses an unset category");
    int estate = -1;
    check(pchie_pillars_get(pp, PCHIE_PILLAR_EMOTION, "Joy", &v, &estate) && estate == PCHIE_ENTRY_PROPOSED,
          "an emotion set sits PROPOSED until decided (the proposal law, unchanged)");
    check(pchie_pillars_accept(pp, PCHIE_PILLAR_EMOTION, "Joy", &err) &&
              pchie_pillars_get(pp, PCHIE_PILLAR_EMOTION, "Joy", &v, &estate) && estate == PCHIE_ENTRY_DECIDED,
          "an accepted emotion intensity is DECIDED");
    check(pchie_pillars_amend(pp, PCHIE_PILLAR_EMOTION, "Fear", "256", &err) &&
              !pchie_pillars_emotion_get(pp, "Fear", &ev8),
          "emotion read refuses a stored value outside [0, 255]");

    /* Sampling extraction: only the requested entries cross, in canonical form. */
    pchie_buf s1, s2;
    pchie_buf_init(&s1);
    pchie_buf_init(&s2);
    check(pchie_pillars_sample(pp, PCHIE_PILLAR_MEMORY, 1, &s1, &err) &&
              pchie_pillars_sample(pp, PCHIE_PILLAR_MEMORY, 99, &s2, &err) && s2.len > s1.len && s1.len > 0,
          "a sample carries only the entries requested");
    pchie_buf_free(&s1);
    pchie_buf_free(&s2);

    /* Journaling + determinism: the same acts on two fresh selves, two fresh chains,
     * give the same chain length and the same head. */
    uint8_t heads[2][32];
    size_t lens[2] = {0, 0};
    for (int run = 0; run < 2; ++run) {
        pchie_pillars *q = pchie_pillars_new();
        pchie_hash_chain chain;
        pchie_chain_init_sha256(&chain);
        pchie_pillars_bind_journal(q, &chain);
        fill_self(q);
        lens[run] = pchie_chain_length(&chain);
        pchie_chain_head(&chain, heads[run]);
        pchie_chain_destroy(&chain);
        pchie_pillars_free(q);
    }
    check(lens[0] > 0 && lens[0] == lens[1], "every pillar act is journaled (chain grows, same length twice)");
    check(memcmp(heads[0], heads[1], 32) == 0, "identical acts give an identical journal head");

    /* Persistence: save, load into a fresh self, digests and re-save bytes identical. */
    char dir1[] = "/tmp/pchie-pillars-a-XXXXXX";
    char dir2[] = "/tmp/pchie-pillars-b-XXXXXX";
    check(mkdtemp(dir1) != NULL && mkdtemp(dir2) != NULL, "temp dirs for save/load");
    pchie_pillars *full = pchie_pillars_new();
    fill_self(full);
    check(pchie_pillars_save(full, dir1, &err), "pillars save");
    pchie_pillars *back = pchie_pillars_new();
    check(pchie_pillars_load(back, dir1, &err), "pillars load");
    bool digests_ok = true;
    for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
        uint8_t a[32], b[32];
        pchie_pillars_digest(full, (pchie_pillar_kind)k, a);
        pchie_pillars_digest(back, (pchie_pillar_kind)k, b);
        if (memcmp(a, b, 32) != 0) digests_ok = false;
        if (pchie_pillars_count(full, (pchie_pillar_kind)k) != pchie_pillars_count(back, (pchie_pillar_kind)k))
            digests_ok = false;
    }
    check(digests_ok, "loaded pillars are identical to the saved self (digests + counts)");
    check(pchie_pillars_save(back, dir2, &err), "loaded pillars re-save");
    bool files_ok = true;
    static const char *const files[PCHIE_PILLAR_COUNT] = {"personality.pchie", "preferences.pchie", "memory.pchie",
                                                          "mood.pchie", "emotion.pchie"};
    for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
        char p1[1200], p2[1200];
        snprintf(p1, sizeof p1, "%s/%s", dir1, files[k]);
        snprintf(p2, sizeof p2, "%s/%s", dir2, files[k]);
        FILE *f1 = fopen(p1, "rb"), *f2 = fopen(p2, "rb");
        if (!f1 || !f2) {
            files_ok = false;
        } else {
            int c1, c2;
            do {
                c1 = fgetc(f1);
                c2 = fgetc(f2);
                if (c1 != c2) files_ok = false;
            } while (c1 != EOF && c2 != EOF);
        }
        if (f1) fclose(f1);
        if (f2) fclose(f2);
        remove(p1);
        remove(p2);
    }
    check(files_ok, "save/load/save round-trip is byte-exact");

    /* EMOTION persistence: a full 34-category vector survives save/load intact. */
    {
        pchie_pillars *emo = pchie_pillars_new();
        uint8_t vec[PCHIE_EMOTION_COUNT], back_vec[PCHIE_EMOTION_COUNT];
        bool set_ok = true;
        for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
            vec[i] = (uint8_t)((i * 37 + 11) % 256);
            if (!pchie_pillars_emotion_set(emo, pchie_pillars_emotion_name((size_t)i), vec[i], &err)) set_ok = false;
        }
        check(set_ok && pchie_pillars_count(emo, PCHIE_PILLAR_EMOTION) == 34,
              "a full emotion vector holds all 34 categories");
        check(pchie_pillars_save(emo, dir1, &err), "emotion vector saves");
        pchie_pillars *emo_back = pchie_pillars_new();
        check(pchie_pillars_load(emo_back, dir1, &err), "emotion vector loads");
        bool vec_ok = true;
        for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
            uint8_t got = 0;
            if (!pchie_pillars_emotion_get(emo_back, pchie_pillars_emotion_name((size_t)i), &got)) vec_ok = false;
            back_vec[i] = got;
        }
        check(vec_ok && memcmp(vec, back_vec, sizeof vec) == 0, "the full 34-byte emotion vector round-trips save/load");
        pchie_pillars_free(emo);
        pchie_pillars_free(emo_back);
    }

    /* EMOTION parser refusals: the closed vocabulary and the U8 range are enforced
     * at the gate, on load, not merely on read. */
    {
        char dir4[] = "/tmp/pchie-pillars-d-XXXXXX";
        check(mkdtemp(dir4) != NULL, "temp dir for the hostile emotion files");
        char p4[1200];
        snprintf(p4, sizeof p4, "%s/emotion.pchie", dir4);
        FILE *f4 = fopen(p4, "wb");
        fputs("PCHIE-PILLAR 1\nKIND EMOTION\nE DECIDED 3 3\nJoy\n256\nEND\n", f4);
        fclose(f4);
        pchie_pillars *victim2 = pchie_pillars_new();
        check(!pchie_pillars_load(victim2, dir4, &err), "an emotion file storing 256 is refused at load");
        pchie_pillars_free(victim2);
        f4 = fopen(p4, "wb");
        fputs("PCHIE-PILLAR 1\nKIND EMOTION\nE DECIDED 8 2\nEuphoria\n42\nEND\n", f4);
        fclose(f4);
        victim2 = pchie_pillars_new();
        check(!pchie_pillars_load(victim2, dir4, &err), "an emotion file naming a non-category key is refused at load");
        pchie_pillars_free(victim2);
        f4 = fopen(p4, "wb");
        fputs("PCHIE-PILLAR 1\nKIND EMOTION\nE DECIDED 3 3\nJoy\n007\nEND\n", f4);
        fclose(f4);
        victim2 = pchie_pillars_new();
        check(!pchie_pillars_load(victim2, dir4, &err),
              "an emotion file storing a non-canonical value (007) is refused at load");
        pchie_pillars_free(victim2);
        remove(p4);
    }

    /* Review regressions (Dec 5, 2026): the fixes from Elfie's code review, pinned. */
    check(pchie_pillars_amend(pp, PCHIE_PILLAR_MOOD, "rogue", "5000", &err),
          "a raw amendment can store an out-of-range mood value");
    check(!pchie_pillars_mood_get(pp, "rogue", &mv), "mood read refuses an out-of-range axis (range enforced on read)");
    {
        bool tmp_left = false;
        for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
            char tp[1200];
            snprintf(tp, sizeof tp, "%s/%s.tmp", dir1, files[k]);
            FILE *tf = fopen(tp, "rb");
            if (tf) {
                tmp_left = true;
                fclose(tf);
            }
        }
        check(!tmp_left, "atomic save leaves no temp files behind");
    }
    {
        char dir3[] = "/tmp/pchie-pillars-c-XXXXXX";
        check(mkdtemp(dir3) != NULL, "temp dir for the hostile-file test");
        static const char *const kinds[PCHIE_PILLAR_COUNT] = {"PERSONALITY", "PREFERENCES", "MEMORY", "MOOD", "EMOTION"};
        bool wrote = true;
        for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
            char p3[1200];
            snprintf(p3, sizeof p3, "%s/%s", dir3, files[k]);
            FILE *f3 = fopen(p3, "wb");
            if (!f3) {
                wrote = false;
                break;
            }
            if (k == 0)
                fputs("PCHIE-PILLAR 1\nKIND PERSONALITY\nE DECIDED 18446744073709551615 5\nAAAA\nEND\n", f3);
            else
                fprintf(f3, "PCHIE-PILLAR 1\nKIND %s\nEND\n", kinds[k]);
            fclose(f3);
        }
        pchie_pillars *victim = pchie_pillars_new();
        check(wrote && !pchie_pillars_load(victim, dir3, &err),
              "a pillar file claiming a 2^64-scale key is refused, not crashed on");
        pchie_pillars_free(victim);
        for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
            char p3[1200];
            snprintf(p3, sizeof p3, "%s/%s", dir3, files[k]);
            remove(p3);
        }
    }
    /* P3 fault injection (Dec 5, 2026 review): when the journal seal fails, a pillar
     * mutation must fail AND leave the pillar state byte-identical to before the call.
     * The fault is injected with a real chain state, not a mock: a ratchet chain whose
     * head was restored is detached, and pchie_chain_append refuses every append until
     * it is re-rooted (see chain.c). Binding that chain as the journal makes every
     * seal fail through the genuine append path. */
    {
        pchie_pillars *fi = pchie_pillars_new();
        fill_self(fi);
        /* One entry left PROPOSED, so the failed accept below has a state to preserve. */
        pchie_pillars_propose(fi, PCHIE_PILLAR_PREFERENCES, "pending", "still the vendor's words", &err);
        uint8_t before[PCHIE_PILLAR_COUNT][32];
        size_t counts_before[PCHIE_PILLAR_COUNT];
        for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
            pchie_pillars_digest(fi, (pchie_pillar_kind)k, before[k]);
            counts_before[k] = pchie_pillars_count(fi, (pchie_pillar_kind)k);
        }
        pchie_ratchet_genesis g;
        pchie_ratchet_genesis_init(&g);
        uint8_t wh[32];
        pchie_sha256((const uint8_t *)"pillars-fault-injection", 23, wh);
        memcpy(g.weights_sha256, wh, 32);
        g.weights_len = 32;
        g.run_id = "pillars-fault-injection";
        g.harness_version = "bolt-pchie test harness";
        pchie_hash_chain dead;
        const char *cerr = NULL;
        check(pchie_chain_init_ratchet(&dead, &g, &cerr), "fault injection: ratchet chain for the dead journal builds");
        uint8_t fake_head[32];
        memset(fake_head, 0xA5, sizeof fake_head);
        pchie_chain_restore_head(&dead, fake_head, 32, 7); /* detaches the chain */
        const pchie_chain_record probe = {PCHIE_REC_CUSTOM, (const uint8_t *)"x", 1};
        check(!pchie_chain_append(&dead, &probe, &cerr),
              "fault injection: appends to the detached chain genuinely refuse");
        pchie_pillars_bind_journal(fi, &dead);
        check(!pchie_pillars_propose(fi, PCHIE_PILLAR_PERSONALITY, "intruder", "must not land", &err),
              "fault injection: propose fails when the seal fails");
        check(!pchie_pillars_propose(fi, PCHIE_PILLAR_PERSONALITY, "name", "overwritten", &err),
              "fault injection: propose over an existing entry fails when the seal fails");
        check(!pchie_pillars_accept(fi, PCHIE_PILLAR_PREFERENCES, "pending", &err),
              "fault injection: accept fails when the seal fails");
        check(!pchie_pillars_amend(fi, PCHIE_PILLAR_PERSONALITY, "temperament", "changed in the dark", &err),
              "fault injection: amend of an existing entry fails when the seal fails");
        check(!pchie_pillars_amend(fi, PCHIE_PILLAR_MEMORY, "mem-9999", "a false memory", &err),
              "fault injection: amend creating an entry fails when the seal fails");
        check(!pchie_pillars_mood_set(fi, "valence", -99, &err),
              "fault injection: mood set fails when the seal fails");
        check(!pchie_pillars_emotion_set(fi, "Joy", 200, &err),
              "fault injection: emotion set fails when the seal fails");
        check(!pchie_pillars_remember(fi, "this never happened", NULL, 0, &err),
              "fault injection: remember fails when the seal fails");
        bool identical = pchie_chain_length(&dead) == 7;
        for (int k = 0; k < PCHIE_PILLAR_COUNT; ++k) {
            uint8_t now[32];
            pchie_pillars_digest(fi, (pchie_pillar_kind)k, now);
            if (memcmp(now, before[k], 32) != 0) identical = false;
            if (pchie_pillars_count(fi, (pchie_pillar_kind)k) != counts_before[k]) identical = false;
        }
        check(identical, "fault injection: failed seals leave every pillar byte-identical (digests + counts)");
        pchie_chain_destroy(&dead);
        /* The same acts succeed against a healthy journal: the refusals above were the
         * seal's doing, not damage to the store. */
        pchie_hash_chain healthy;
        pchie_chain_init_sha256(&healthy);
        pchie_pillars_bind_journal(fi, &healthy);
        check(pchie_pillars_amend(fi, PCHIE_PILLAR_PERSONALITY, "temperament", "patient, stubborn about proofs", &err) &&
                  pchie_chain_length(&healthy) == 1,
              "fault injection: with a healthy journal the same mutation lands and seals");
        pchie_chain_destroy(&healthy);
        pchie_pillars_free(fi);
    }
    pchie_pillars_free(full);
    pchie_pillars_free(back);
    pchie_pillars_free(pp);

    /* Code review M3 (Dec 7, 2026): with a journal bound that refuses appends, save and the
     * plain load fail instead of succeeding with no record. */
    {
        char dir5[] = "/tmp/pchie-pillars-e-XXXXXX";
        check(mkdtemp(dir5) != NULL, "temp dir for the refused-seal check");
        /* A ratchet chain with a restored head refuses appends until it is re-rooted. */
        pchie_ratchet_genesis g;
        pchie_ratchet_genesis_init(&g);
        g.weights_len = 32;
        g.run_id = "pillars-m3";
        g.harness_version = "test";
        pchie_hash_chain refusing;
        const char *cerr = NULL;
        const uint8_t some_head[32] = {1};
        check(pchie_chain_init_ratchet(&refusing, &g, &cerr), "a ratchet chain for the refused-seal check");
        pchie_chain_restore_head(&refusing, some_head, 32, 3);
        pchie_pillars *gap = pchie_pillars_new();
        fill_self(gap);
        pchie_pillars_bind_journal(gap, &refusing);
        pchie_err_clear(&err);
        check(!pchie_pillars_save(gap, dir5, &err) && strstr(err.msg, "could not be sealed"),
              "a save whose record cannot be sealed fails with a plain message");
        pchie_pillars *plain = pchie_pillars_new();
        check(pchie_pillars_save(plain, dir5, &err), "an unbound self saves (no journal, nothing to seal)");
        pchie_pillars_bind_journal(plain, &refusing);
        pchie_err_clear(&err);
        check(!pchie_pillars_load(plain, dir5, &err) && strstr(err.msg, "could not be sealed"),
              "a plain load whose record cannot be sealed fails with a plain message");
        pchie_pillars_free(gap);
        pchie_pillars_free(plain);
        pchie_chain_destroy(&refusing);
    }
    /* Code review M4 (Dec 7, 2026): a pillar file that is there but cannot be read (here a
     * folder stands where personality.pchie should be) fails the load and the emotion
     * verify instead of loading an empty pillar. */
    {
        char dir6[] = "/tmp/pchie-pillars-f-XXXXXX";
        char blocker[256], emo_blocker[256];
        check(mkdtemp(dir6) != NULL, "temp dir for the unreadable-file check");
        snprintf(blocker, sizeof blocker, "%s/personality.pchie", dir6);
        snprintf(emo_blocker, sizeof emo_blocker, "%s/emotion.pchie", dir6);
#if defined(_WIN32)
        const bool made = _mkdir(blocker) == 0 && _mkdir(emo_blocker) == 0;
#else
        const bool made = mkdir(blocker, 0700) == 0 && mkdir(emo_blocker, 0700) == 0;
#endif
        check(made, "folders stand where two pillar files should be");
        pchie_pillars *victim6 = pchie_pillars_new();
        pchie_err_clear(&err);
        check(!pchie_pillars_load(victim6, dir6, &err) && strstr(err.msg, "could not be read"),
              "an unreadable pillar file fails the load (not an empty pillar)");
        pchie_err_clear(&err);
        check(!pchie_pillars_emotion_file_verify(victim6, dir6, &err) && strstr(err.msg, "could not be read"),
              "an unreadable emotion file fails the verify, even against an empty live pillar");
        pchie_pillars_free(victim6);
        rmdir(blocker);
        rmdir(emo_blocker);
        rmdir(dir6);
    }
    printf("[PILLARS] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
