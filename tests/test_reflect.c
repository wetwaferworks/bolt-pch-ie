/* Reflective functions tests (JD's mirror / meditate / contemplate and the avatar
 * system, Dec 6, 2026; built Dec 8, 2026): mirror fails closed with no decided
 * self-image and returns exactly the decided record after a decision; mirror and
 * meditate are read-only by construction (pillar files byte-identical, the journal
 * head moves only by meditate's single act seal, whose payload carries no
 * conclusions); contemplate routes a proposal into the ordinary proposal path and
 * cannot decide it; the avatar persists across a hemisphere swap; a corrupt or
 * inconsistent avatar record fails closed. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#define _GNU_SOURCE
#include "pchie_c/metacognate.h"
#include "pchie_c/reflect.h"
#include "pchie_c/sha256.h"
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
    printf("[REFLECT] %-72s %s\n", what, ok ? "PASS" : "FAIL");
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

/* ---- whole-file snapshot for the pillar-file byte-identity pins ---- */
static uint8_t *slurp(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, n = 0;
    uint8_t *buf = malloc(cap);
    for (;;) {
        if (n == cap) {
            cap *= 2;
            buf = realloc(buf, cap);
        }
        const size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (got == 0) break;
    }
    fclose(f);
    *len_out = n;
    return buf;
}
static bool files_equal(const char *a, const char *b) {
    size_t la = 0, lb = 0;
    uint8_t *pa = slurp(a, &la), *pb = slurp(b, &lb);
    const bool eq = pa && pb && la == lb && memcmp(pa, pb, la) == 0;
    free(pa);
    free(pb);
    return eq;
}
static void path_of(char *out, size_t cap, const char *dir, const char *name) {
    snprintf(out, cap, "%s/%s", dir, name);
}
static const char *const PILLAR_FILE_NAMES[5] = {"personality.pchie", "preferences.pchie", "memory.pchie",
                                                 "mood.pchie", "emotion.pchie"};
static char g_dir[256], g_snapdir[256];
static bool pillars_unchanged(void) {
    for (int k = 0; k < 5; ++k) {
        char a[512], b[512];
        path_of(a, sizeof a, g_dir, PILLAR_FILE_NAMES[k]);
        path_of(b, sizeof b, g_snapdir, PILLAR_FILE_NAMES[k]);
        if (!files_equal(a, b)) return false;
    }
    return true;
}

/* ---- minimal metacognate stubs for the hemisphere-swap pin ---- */
typedef struct {
    char label[16];
    int swaps;
} stub;
static bool stub_swap(void *self, pchie_err *err) {
    (void)err;
    ++((stub *)self)->swaps;
    return true;
}
static bool stub_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    (void)feed;
    (void)err;
    pchie_rec_reading_init(out);
    if (!pchie_buf_printf(&out->text, "reading-%s", ((stub *)self)->label)) return false;
    pchie_sha256(out->text.data, out->text.len, out->digest);
    return true;
}
static const char *stub_name(const void *self) { return ((const stub *)self)->label; }
static void stub_destroy(void *self) { free(self); }
static const pchie_rec_interp_ops stub_ops = {stub_swap, stub_interpret, NULL, stub_name, stub_destroy, NULL};
static pchie_rec_interpreter make_interp(const char *label) {
    stub *st = calloc(1, sizeof *st);
    snprintf(st->label, sizeof st->label, "%s", label);
    pchie_rec_interpreter it = {&stub_ops, st};
    return it;
}
static bool meta_compose(void *self, const char *query, const pchie_rec_reading *l, const pchie_rec_reading *r,
                         pchie_buf *answer, pchie_err *err) {
    (void)self;
    (void)query;
    (void)l;
    (void)r;
    (void)err;
    return pchie_buf_append_str(answer, "answer");
}
static const char *meta_name(const void *self) {
    (void)self;
    return "meta";
}
static const pchie_metacognate_ops meta_ops = {meta_compose, meta_name, NULL};
static pchie_metacognate make_meta(void) {
    pchie_metacognate m = {&meta_ops, NULL};
    return m;
}

int main(void) {
    pchie_err err;
    char dir[] = "/tmp/pchie-reflect-XXXXXX";
    check(mkdtemp(dir) != NULL, "temp dir created");

    /* The starter vocabularies and the default form. */
    pchie_avatar_record def;
    pchie_avatar_record_default(&def);
    check(pchie_avatar_record_validate(&def, PCHIE_ENTRY_DECIDED, &err), "the default record validates as decidable");
    check(strcmp(def.form, "anthropomorphic") == 0 && def.n_garments >= 1,
          "the default form is anthropomorphic and dressed");
    check(pchie_avatar_part_vocab_index("head") >= 0 && pchie_avatar_part_vocab_index("tail") < 0,
          "part vocabulary holds the starter parts and refuses others");

    /* (1) mirror fails closed with no avatar decided. */
    pchie_hash_chain chain;
    pchie_chain_init_sha256(&chain);
    journal_log log;
    memset(&log, 0, sizeof log);
    chain.observer = observe;
    chain.observer_ctx = &log;
    pchie_avatar *av = pchie_avatar_new();
    pchie_avatar_bind_journal(av, &chain);
    const pchie_avatar_record *seen = NULL;
    check(!pchie_reflect_mirror(av, &seen, &err) && seen == NULL && err.msg[0],
          "mirror fails closed (plain error) when nothing is held");
    check(pchie_avatar_propose(av, &def, &err), "the vendor proposes the default self-image");
    check(!pchie_reflect_mirror(av, &seen, &err) && seen == NULL,
          "mirror still fails closed when the record is only PROPOSED");

    /* (2) after a decision, mirror returns exactly the decided record, and a
     * sequence of mirror calls moves nothing: journal head/length identical. */
    check(pchie_avatar_decide(av, &err), "the model decides its self-image");
    check(count_code(&log, 0, PCHIE_REFLECT_EV_AVATAR_DECIDE) == 1, "the decision sealed exactly one avatar event (26)");
    uint8_t head0[32];
    pchie_chain_head(&chain, head0);
    const size_t len0 = pchie_chain_length(&chain);
    check(pchie_reflect_mirror(av, &seen, &err) && seen && pchie_avatar_record_equal(seen, &def),
          "mirror returns exactly the decided record");
    for (int i = 0; i < 3; ++i) pchie_reflect_mirror(av, &seen, &err);
    uint8_t head1[32];
    pchie_chain_head(&chain, head1);
    check(pchie_chain_length(&chain) == len0 && memcmp(head0, head1, 32) == 0,
          "mirror is a pure read: journal head and length identical across mirror calls");

    /* A self to meditate on: emotion + mood in the pillars, saved to files. */
    pchie_pillars *pp = pchie_pillars_new();
    pchie_pillars_bind_journal(pp, &chain);
    pchie_pillars_emotion_set(pp, "Joy", 200, &err);
    pchie_pillars_emotion_set(pp, "Calmness", 90, &err);
    pchie_pillars_mood_set(pp, "valence", 25, &err);
    pchie_pillars_mood_set(pp, "curiosity", 80, &err);
    check(pchie_pillars_save(pp, dir, &err), "pillars saved for the byte-identity pins");
    char snapdir[256];
    snprintf(snapdir, sizeof snapdir, "%s-snap", dir);
    mkdir(snapdir, 0700);
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    snprintf(g_snapdir, sizeof g_snapdir, "%s", snapdir);
    for (int k = 0; k < 5; ++k) {
        char a[512], b[512];
        path_of(a, sizeof a, dir, PILLAR_FILE_NAMES[k]);
        path_of(b, sizeof b, snapdir, PILLAR_FILE_NAMES[k]);
        size_t n = 0;
        uint8_t *bytes = slurp(a, &n);
        FILE *f = fopen(b, "wb");
        if (f) {
            fwrite(bytes, 1, n, f);
            fclose(f);
        }
        free(bytes);
    }

    /* (3)+(4) meditate: content, purity, exactly one act event per call, and the
     * act payload carries no conclusions (code + two counts, 17 bytes, exactly). */
    pchie_chain_head(&chain, head0);
    const size_t jlen0 = pchie_chain_length(&chain), logn0 = log.n;
    pchie_meditation med;
    check(pchie_reflect_meditate(pp, &chain, 3, &med, &err), "meditate assembles a meditation");
    check(med.emotion_set[pchie_pillars_emotion_index("Joy")] &&
              med.emotion[pchie_pillars_emotion_index("Joy")] == 200 &&
              med.emotion[pchie_pillars_emotion_index("Calmness")] == 90,
          "meditate presents the emotion vector (34 states, vocabulary order)");
    check(med.mood.len > 0 && memmem(med.mood.data, med.mood.len, "valence", 7) != NULL &&
              memmem(med.mood.data, med.mood.len, "curiosity", 9) != NULL,
          "meditate presents the mood pillar");
    check(med.journal_length == jlen0 && memcmp(med.journal_head, head0, 32) == 0 && med.journal_window == 3,
          "meditate presents a bounded window of the journal it saw");
    check(pchie_chain_length(&chain) == jlen0 + 1 && log.n == logn0 + 1 &&
              count_code(&log, logn0, PCHIE_REFLECT_EV_MEDITATE) == 1,
          "meditate seals exactly one act event (23) per call");
    check(log.len[logn0] == 17, "the meditate act payload is code + two counts only: no conclusions, no content");
    check(pillars_unchanged(), "pillar files byte-identical after a meditate (excepting the act seal)");
    pchie_meditation_free(&med);
    const size_t jlen1 = pchie_chain_length(&chain), logn1 = log.n;
    check(pchie_reflect_meditate(pp, &chain, 3, &med, &err) && pchie_chain_length(&chain) == jlen1 + 1 &&
              log.n == logn1 + 1 && count_code(&log, logn1, PCHIE_REFLECT_EV_MEDITATE) == 1 && pillars_unchanged(),
          "a second meditate again seals exactly one act event and touches no pillar file");
    pchie_meditation_free(&med);
    /* Mirror across the meditations: still a pure read. */
    pchie_chain_head(&chain, head0);
    const size_t jlen2 = pchie_chain_length(&chain);
    pchie_reflect_mirror(av, &seen, &err);
    pchie_chain_head(&chain, head1);
    check(pchie_chain_length(&chain) == jlen2 && memcmp(head0, head1, 32) == 0 && pillars_unchanged(),
          "mirror after meditate: journal and pillar files still byte-identical");

    /* (5) contemplate: a proposal in the proposal path, never a decision. */
    const size_t logn2 = log.n, jlen3 = pchie_chain_length(&chain);
    pchie_contemplation con;
    check(pchie_reflect_contemplate(pp, &chain, PCHIE_PILLAR_PREFERENCES, "focus", "proofs before speed",
                                    "the journal's arc shows haste costing rework twice", &con, &err) &&
              con.routed,
          "contemplate completes and routes its proposal");
    check(log.n == logn2 + 2 && count_code(&log, logn2, PCHIE_REFLECT_EV_CONTEMPLATE) == 1 &&
              count_code(&log, logn2, PCHIE_PILLAR_EV_PROPOSE) == 1 &&
              pchie_chain_length(&chain) == jlen3 + 2,
          "contemplate seals its act (24) plus only the proposal path's own propose record");
    {
        /* The act payload is 10 bytes (code | kind | length): the reasoning text
         * appears nowhere in it. */
        bool act_clean = false;
        for (size_t i = logn2; i < log.n; ++i)
            if (log.code[i] == PCHIE_REFLECT_EV_CONTEMPLATE)
                act_clean = log.len[i] == 10 &&
                            memmem(log.payload[i], log.len[i], "haste", 5) == NULL;
        check(act_clean, "the contemplate act payload carries act, not content (no reasoning bytes)");
    }
    check(con.reasoning && strstr(con.reasoning, "haste") != NULL,
          "the proposal object carries its reasoning, attached");
    const char *pv = NULL;
    int pstate = -1;
    check(pchie_pillars_get(pp, PCHIE_PILLAR_PREFERENCES, "focus", &pv, &pstate) && pstate == PCHIE_ENTRY_PROPOSED &&
              strcmp(pv, "proofs before speed") == 0,
          "the contemplated change sits PROPOSED in the pillar, undecided");
    check(!pchie_contemplation_decide(&con, pp, &err),
          "attempting to decide through the contemplation itself fails closed");
    pchie_pillars_get(pp, PCHIE_PILLAR_PREFERENCES, "focus", &pv, &pstate);
    check(pstate == PCHIE_ENTRY_PROPOSED, "the bypass attempt decided nothing: still PROPOSED");
    check(!pchie_reflect_contemplate(pp, &chain, PCHIE_PILLAR_PREFERENCES, "x", "y", "", &con, &err),
          "contemplate refuses a proposal with no reasoning");
    pchie_contemplation_free(&con);

    /* Avatar persistence: save / load round-trip, byte-exact. */
    check(pchie_avatar_save(av, dir, &err), "avatar saved");
    pchie_avatar *av2 = pchie_avatar_new();
    check(pchie_avatar_load(av2, dir, &err) && pchie_avatar_state(av2) == PCHIE_ENTRY_DECIDED &&
              pchie_reflect_mirror(av2, &seen, &err) && pchie_avatar_record_equal(seen, &def),
          "avatar loads back and mirror returns the same decided record");
    {
        char a[512], b[512];
        path_of(a, sizeof a, dir, "avatar.pchie");
        check(pchie_avatar_save(av2, snapdir, &err), "avatar re-saved from the loaded copy");
        path_of(b, sizeof b, snapdir, "avatar.pchie");
        check(files_equal(a, b), "avatar save/load round-trips byte-exactly");
    }

    /* (7) corrupt / inconsistent avatar records fail closed. */
    {
        char p[512];
        path_of(p, sizeof p, snapdir, "avatar.pchie");
        FILE *f = fopen(p, "wb");
        fputs("PCHIE-AVATAR 1\nSTATE DECIDED\nFORM 4 0\nform\n\nEND\n", f); /* no floor parts, no garments */
        fclose(f);
        pchie_avatar *av3 = pchie_avatar_new();
        pchie_avatar_decide_record(av3, &def, &err);
        check(!pchie_avatar_load(av3, snapdir, &err) && pchie_avatar_state(av3) == PCHIE_ENTRY_DECIDED &&
                  pchie_reflect_mirror(av3, &seen, &err) && pchie_avatar_record_equal(seen, &def),
              "an inconsistent avatar file refuses the load and leaves the live record untouched");
        pchie_avatar_free(av3);
        f = fopen(p, "wb");
        fputs("not an avatar file at all\n", f);
        fclose(f);
        check(!pchie_avatar_load(av2, snapdir, &err) && pchie_avatar_state(av2) == PCHIE_ENTRY_DECIDED,
              "a corrupt avatar file fails closed and leaves the live record untouched");
        /* An undressed or floor-less record cannot be decided in memory either. */
        pchie_avatar_record bare = def;
        bare.n_garments = 0;
        check(!pchie_avatar_decide_record(av2, &bare, &err), "an undressed record cannot be decided (modesty law)");
        pchie_avatar_record legless = def;
        for (size_t i = 0; i < legless.n_parts; ++i)
            if (strcmp(legless.parts[i].name, "leg_right") == 0) {
                memmove(&legless.parts[i], &legless.parts[i + 1],
                        (legless.n_parts - i - 1) * sizeof legless.parts[0]);
                --legless.n_parts;
                break;
            }
        check(!pchie_avatar_decide_record(av2, &legless, &err),
              "a record missing a floor part cannot be decided (anthropomorphic floor)");
    }
    pchie_avatar_free(av2);

    /* (6) the avatar persists across a hemisphere swap: it lives with the
     * metacognate (its journal, its pillars), not with a hemisphere. */
    {
        pchie_metacognate_system sys;
        pchie_err merr;
        check(pchie_metacognate_system_init(&sys, make_interp("left"), make_interp("right"), make_meta(), &merr),
              "metacognate system init for the swap pin");
        pchie_pillars *spp = pchie_pillars_new();
        pchie_metacognate_system_attach_pillars(&sys, spp);
        pchie_avatar *sav = pchie_avatar_new();
        pchie_avatar_bind_journal(sav, &sys.journal);
        check(pchie_avatar_decide_record(sav, &def, &merr), "avatar decided at the metacognate");
        uint8_t d_before[32];
        pchie_avatar_record_digest(&def, PCHIE_ENTRY_DECIDED, d_before);
        check(pchie_metacognate_system_replace_interpreter(&sys, PCHIE_IV_LEFT, make_interp("left-new"), &merr),
              "left hemisphere swapped (replaced) live");
        const pchie_avatar_record *after = NULL;
        check(pchie_reflect_mirror(sav, &after, &merr) && after && pchie_avatar_record_equal(after, &def),
              "mirror returns the same decided avatar after the hemisphere swap");
        pchie_avatar_free(sav);
        pchie_pillars_free(spp);
        pchie_metacognate_system_destroy(&sys);
    }

    pchie_avatar_free(av);
    pchie_pillars_free(pp);
    pchie_chain_destroy(&chain);
    printf("[REFLECT] %s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILURES", g_fail);
    return g_fail == 0 ? 0 : 1;
}
