/* Acceptance gate 1 (Gizmo review, section 7): CRASH RECOVERY.
 * "Interrupt every persistence stage and recover a consistent checkpoint."
 *
 * B13 re-execution (Dec 11, 2026; disposition item B13, verdicts preserved under
 * B14: this is a new execution, not a substitution for the Dec 9 FAIL). The Dec 9
 * battery's standard is kept verbatim: at every interruption point, opening the
 * self either refuses, or recovers EXACTLY one completed checkpoint, a state the
 * on-disk journal chain accounts for in full. What changed is the mechanics the
 * standard is applied to: the persistence format gained a commit manifest
 * (checkpoint.pchie, written LAST in a refresh, after the journal flush and the
 * sitting record), a retained previous generation (prev-gen/), and per-process
 * staging names. The Dec 9 battery snapshotted only the nine files its format
 * knew, so on the current tree its reconstructions silently ran against a
 * checkpoint from a different generation than the files it restored. This
 * battery snapshots the complete self (pillars, retained generation, journals,
 * sitting record, checkpoint) and reconstructs the disk state a crash leaves at
 * each stage boundary of the CURRENT stage order:
 *   turn: retain prev-gen, save the five pillar files;
 *   refresh: flush the journal, write the sitting record, write the checkpoint.
 * P2 is the crash after the pillar save (journal and commit still at C2B);
 * P1 is the crash between two pillar files; P3 is the crash after the journal
 * flush, before the commit (journal and pillars at C3, commit still at C2B: the
 * completed checkpoint on disk is C2B, and the gate accepts recovering it whole
 * or recovering C3 whole, never a mixture and never an unaccounted state).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "gate_support.h"
#include <stdarg.h>
#include <unistd.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[GATE1] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void evidence(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("[GATE1]   evidence: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

#define WORK "gate1-work"
#define SELF WORK "/self"
static const char *PACK = WORK "/pack.nq2";
static const char *const SELF_FILES[] = {"personality.pchie", "preferences.pchie", "memory.pchie",
                                         "mood.pchie",      "emotion.pchie",     "sitting.pchie",
                                         "checkpoint.pchie",
                                         "journal-sitting-0001.jsonl", "journal-sitting-0002.jsonl",
                                         "journal-sitting-0003.jsonl"};
static const char *const PILLARS[] = {"personality.pchie", "preferences.pchie", "memory.pchie", "mood.pchie",
                                      "emotion.pchie"};

static void path2(char *out, size_t cap, const char *dir, const char *name) { snprintf(out, cap, "%s/%s", dir, name); }

static bool snap(const char *dst) {
    gs_mkdir(dst);
    char sub[512];
    snprintf(sub, sizeof sub, "%s/prev-gen", dst);
    gs_mkdir(sub);
    bool ok = true;
    for (size_t i = 0; i < sizeof SELF_FILES / sizeof SELF_FILES[0]; ++i) {
        char a[512], b[512];
        path2(a, sizeof a, SELF, SELF_FILES[i]);
        path2(b, sizeof b, dst, SELF_FILES[i]);
        if (gs_file_exists(a)) ok = gs_copy_file(a, b) && ok;
    }
    for (size_t i = 0; i < sizeof PILLARS / sizeof PILLARS[0]; ++i) {
        char a[512], b[512];
        snprintf(a, sizeof a, "%s/prev-gen/%s", SELF, PILLARS[i]);
        snprintf(b, sizeof b, "%s/prev-gen/%s", dst, PILLARS[i]);
        if (gs_file_exists(a)) ok = gs_copy_file(a, b) && ok;
    }
    return ok;
}
static void wipe_self(void) {
    for (size_t i = 0; i < sizeof SELF_FILES / sizeof SELF_FILES[0]; ++i) {
        char a[512];
        path2(a, sizeof a, SELF, SELF_FILES[i]);
        remove(a);
    }
    for (size_t i = 0; i < sizeof PILLARS / sizeof PILLARS[0]; ++i) {
        char a[512];
        snprintf(a, sizeof a, "%s/prev-gen/%s", SELF, PILLARS[i]);
        remove(a);
    }
    /* interrupted writes can also leave these behind */
    static const char *const tmps[] = {"journal-sitting-0002.jsonl.tmp", "sitting.pchie.tmp", "memory.pchie.tmp",
                                       "writer.lock"};
    for (size_t i = 0; i < sizeof tmps / sizeof tmps[0]; ++i) {
        char a[512];
        path2(a, sizeof a, SELF, tmps[i]);
        remove(a);
    }
}
static bool put(const char *src_dir, const char *name) {
    char a[512], b[512];
    path2(a, sizeof a, src_dir, name);
    path2(b, sizeof b, SELF, name);
    if (!gs_file_exists(a)) return true;
    return gs_copy_file(a, b);
}
static bool put_pillar(const char *src_dir, const char *name) { return put(src_dir, name); }
/* Overlay a snapshot's retained generation (prev-gen/) onto the self. A crash
 * during a turn leaves the retention that turn made at its start, which is the
 * C3 snapshot's prev-gen (the C2B pillars), not the older one the C2B snapshot
 * itself was carrying. */
static bool put_prevgen(const char *src_dir) {
    bool ok = true;
    for (size_t i = 0; i < sizeof PILLARS / sizeof PILLARS[0]; ++i) {
        char a[512], b[512];
        snprintf(a, sizeof a, "%s/prev-gen/%s", src_dir, PILLARS[i]);
        snprintf(b, sizeof b, "%s/prev-gen/%s", SELF, PILLARS[i]);
        if (gs_file_exists(a)) ok = gs_copy_file(a, b) && ok;
        else remove(b);
    }
    return ok;
}
static bool restore(const char *src_dir) {
    wipe_self();
    bool ok = true;
    for (size_t i = 0; i < sizeof SELF_FILES / sizeof SELF_FILES[0]; ++i) ok = put(src_dir, SELF_FILES[i]) && ok;
    for (size_t i = 0; i < sizeof PILLARS / sizeof PILLARS[0]; ++i) {
        char a[512], b[512];
        snprintf(a, sizeof a, "%s/prev-gen/%s", src_dir, PILLARS[i]);
        snprintf(b, sizeof b, "%s/prev-gen/%s", SELF, PILLARS[i]);
        if (gs_file_exists(a)) ok = gs_copy_file(a, b) && ok;
    }
    return ok;
}

/* Open a fresh sitting on SELF and report what was recovered. Returns load success. */
static bool probe(size_t *mem, bool *emo3_set, uint8_t *emo3, bool *prev_verified, char *errbuf, size_t errcap) {
    static pchie_pet_session ps;
    pchie_err err;
    pchie_err_clear(&err);
    bool ok = gs_open_seated(&ps, PACK, &err) && pchie_pet_session_load_self(&ps, SELF, NULL, &err);
    if (errbuf) snprintf(errbuf, errcap, "%s", err.msg);
    if (ok) {
        const pchie_pet_state *st = pchie_pet_session_shown(&ps);
        *mem = st->memory_entries;
        *emo3_set = st->has_emotion[3];
        *emo3 = st->emotion[3];
        *prev_verified = st->prev_verified;
        ok = pchie_pet_session_verify(&ps);
        if (!ok && errbuf) snprintf(errbuf, errcap, "the recovered session's records do not recompute to its head");
    }
    pchie_pet_session_close(&ps);
    return ok;
}

int main(void) {
    gs_mkdir(WORK);
    gs_mkdir(SELF);
    wipe_self();
    check(gs_write_pack(PACK, 8, "w.weight", 3, NULL), "synthetic U8 pack written");
    pchie_err err;
    pchie_err_clear(&err);

    /* ---- build the checkpoints ---- */
    static pchie_pet_session s1;
    check(gs_open_seated(&s1, PACK, &err) && pchie_pet_session_load_self(&s1, SELF, "gate one persona", &err) &&
              pchie_pet_session_turn(&s1, PCHIE_IV_LEFT, "checkpoint alpha", NULL, &err),
          "sitting 1 completes a turn (checkpoint C1)");
    pchie_pet_session_close(&s1);
    check(snap(WORK "/c1"), "checkpoint C1 snapshotted");

    static pchie_pet_session s2;
    check(gs_open_seated(&s2, PACK, &err) && pchie_pet_session_load_self(&s2, SELF, NULL, &err), "sitting 2 loads");
    const pchie_pet_state *st = pchie_pet_session_shown(&s2);
    check(st->sitting == 2 && st->linked && st->prev_verified && st->memory_entries == 2,
          "sitting 2 is linked and verified, with sitting 1's two memories");
    check(snap(WORK "/c2a"), "checkpoint C2A snapshotted (post-load)");
    uint8_t emo[PCHIE_EMOTION_COUNT] = {0};
    emo[3] = 42;
    check(pchie_metacognate_system_update_emotion(&s2.sys, emo, &err) && pchie_pet_session_refresh(&s2, &err),
          "sitting 2 writes an emotion (a non-memory pillar changes)");
    check(snap(WORK "/c2b"), "checkpoint C2B snapshotted (post-emotion)");
    check(pchie_pet_session_turn(&s2, PCHIE_IV_LEFT, "crashed beta", NULL, &err), "sitting 2 completes a turn");
    st = pchie_pet_session_shown(&s2);
    check(st->memory_entries == 4 && st->has_emotion[3] && st->emotion[3] == 42, "checkpoint C3 state: 4 memories, emotion set");
    pchie_pet_session_close(&s2);
    check(snap(WORK "/c3"), "checkpoint C3 snapshotted (post-turn)");

    size_t mem = 0;
    bool emo3_set = false, pv = false;
    uint8_t emo3 = 0;
    char eb[PCHIE_ERR_CAP + 64] = "";

    /* ---- control: the untouched C3 state recovers as C3 ---- */
    check(restore(WORK "/c3") && probe(&mem, &emo3_set, &emo3, &pv, eb, sizeof eb) && mem == 4 && emo3_set && emo3 == 42 && pv,
          "control: an uninterrupted self recovers exactly checkpoint C3");

    /* ---- P2: crash after the pillar save, before the journal flush ----
     * Disk: pillars at C3 (retained generation still C2B), journal, sitting record
     * and checkpoint all at C2B. The only completed, journal-accounted checkpoint
     * is C2B; the C3 pillar state was never committed and must not be adopted. */
    check(restore(WORK "/c2b") && put_pillar(WORK "/c3", "memory.pchie") && put_pillar(WORK "/c3", "personality.pchie") &&
              put_pillar(WORK "/c3", "preferences.pchie") && put_pillar(WORK "/c3", "mood.pchie") &&
              put_pillar(WORK "/c3", "emotion.pchie") && put_prevgen(WORK "/c3"),
          "P2 disk state reconstructed (pillars C3, journal/sitting/checkpoint C2B)");
    {
        const bool loaded = probe(&mem, &emo3_set, &emo3, &pv, eb, sizeof eb);
        evidence("P2 recovered: loaded=%d memories=%zu emotion3=%s prev_verified=%d (committed checkpoint is C2B: 2 memories)",
                 (int)loaded, mem, emo3_set ? "42" : "unset", (int)pv);
        check(!loaded || (mem == 2 && emo3_set && emo3 == 42 && pv),
              "P2: crash after the pillar save recovers the committed checkpoint or refuses");
    }

    /* ---- P1: crash between two pillar files ----
     * Disk: memory at C3, emotion still at C2A, the rest at C2B. No completed
     * checkpoint has (4 memories, emotion unset): C2A is (2, unset), C2B is
     * (2, 42), C3 is (4, 42). A mixture must never be adopted. */
    check(restore(WORK "/c2b") && put_pillar(WORK "/c3", "memory.pchie") && put_pillar(WORK "/c2a", "emotion.pchie") &&
              put_prevgen(WORK "/c3"),
          "P1 disk state reconstructed (memory C3, emotion C2A, commit C2B)");
    {
        const bool loaded = probe(&mem, &emo3_set, &emo3, &pv, eb, sizeof eb);
        evidence("P1 recovered: loaded=%d memories=%zu emotion3=%s (checkpoints: (2,unset) (2,42) (4,42))", (int)loaded, mem,
                 emo3_set ? "42" : "unset");
        const bool one_checkpoint = (mem == 2 && !emo3_set) || (mem == 2 && emo3_set && emo3 == 42) ||
                                    (mem == 4 && emo3_set && emo3 == 42);
        check(!loaded || one_checkpoint, "P1: crash between pillar files recovers exactly one checkpoint or refuses");
    }

    /* ---- P3: crash after the journal flush, before the commit ----
     * Disk: journal and pillars at C3, sitting record and checkpoint at C2B. The
     * turn's journal is complete and verifies in full, but its generation was
     * never committed; the completed checkpoint on disk is C2B. The gate asks
     * that recovery land on exactly one whole checkpoint, C2B or C3, with the
     * link verified: stranding the self, or adopting a mixture, fails. */
    check(restore(WORK "/c2b") && put(WORK "/c3", "journal-sitting-0002.jsonl") &&
              put_pillar(WORK "/c3", "memory.pchie") && put_pillar(WORK "/c3", "personality.pchie") &&
              put_pillar(WORK "/c3", "preferences.pchie") && put_pillar(WORK "/c3", "mood.pchie") &&
              put_pillar(WORK "/c3", "emotion.pchie") && put_prevgen(WORK "/c3"),
          "P3 disk state reconstructed (journal and pillars C3, commit C2B)");
    {
        const bool loaded = probe(&mem, &emo3_set, &emo3, &pv, eb, sizeof eb);
        evidence("P3 recovered: loaded=%d memories=%zu emotion3=%s prev_verified=%d error=%s", (int)loaded, mem,
                 emo3_set ? "42" : "unset", (int)pv, loaded ? "(none)" : eb);
        check(loaded && pv && emo3_set && emo3 == 42 && (mem == 2 || mem == 4),
              "P3: crash after the journal flush recovers one whole checkpoint (C2B or C3)");
    }

    /* ---- P4: interrupted writes leave stray temp files behind ---- */
    check(restore(WORK "/c3"), "P4 disk state reconstructed (clean C3)");
    {
        char p[512];
        path2(p, sizeof p, SELF, "journal-sitting-0002.jsonl.tmp");
        const bool t1 = gs_write_all(p, "partial journal", 15);
        path2(p, sizeof p, SELF, "sitting.pchie.tmp");
        const bool t2 = gs_write_all(p, "partial sitting", 15);
        path2(p, sizeof p, SELF, "memory.pchie.tmp");
        const bool t3 = gs_write_all(p, "partial pillar", 14);
        check(t1 && t2 && t3, "P4 stray temp files planted");
        const bool loaded = probe(&mem, &emo3_set, &emo3, &pv, eb, sizeof eb);
        check(loaded && mem == 4 && emo3_set && emo3 == 42 && pv, "P4: stray temp files are ignored; C3 recovers intact");
    }

    printf("[GATE1] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
