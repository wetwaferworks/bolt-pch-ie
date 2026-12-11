/* Acceptance gate 5 (Gizmo review, section 7): MODEL REPLACEMENT.
 * "Reject stale verification caches and incompatible identity changes."
 *
 * The verify cache lets a later sitting seat a pack without streaming it again. Trust
 * is granted by pchie_metacognate_system_trust_verified, which checks the file's size
 * and modification time and re-reads the pack HEADER's identity. It never re-reads the
 * body. This battery exercises the trust path three ways:
 *   control:  the same pack, untouched. Trust is legitimate and must be granted.
 *   stale:    the pack is replaced outright (new size, new mtime). Trust must refuse,
 *             and the sitting must fall back to a full, honest verification.
 *   forged:   the pack's BODY is replaced under a byte-identical header, with the size
 *             unchanged and the mtime restored to the nanosecond. Every key the trust
 *             check consults still matches, so on current code trust is granted and
 *             the sitting seats a different pack under the original's file hash,
 *             sealing VERIFY_REUSED records for a file that was never verified
 *             (Gizmo M3, demonstrated end to end). The forged pack is also offered to
 *             a full verification, which must refuse it: its header generation does
 *             not cover its body.
 * Finally, a different model is seated over an existing self: nothing refuses, and
 * the shown state carries no pack identity a caller could check even if it wanted to.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * B13 re-execution (Dec 11, 2026): this battery is Gizmo's N4 battery of Dec 9,
 * carried into bolt unchanged in its checks; it is run here as a new execution
 * under disposition items B13/B14 (the Dec 9 verdict stands as history). */
#include "gate_support.h"
#include "../tools/pet_verify_cache.h"
#include <fcntl.h>
#include <stdarg.h>
#include <sys/stat.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[GATE5] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void evidence(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("[GATE5]   evidence: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

#define WORK "gate5-work"
#define SELF WORK "/self"
static const char *PACK = WORK "/pack.nq2";
static const char *CACHE = WORK "/self/pack-verified.txt";

static void set_mtime_ns(const char *path, uint64_t mtime_ns) {
    struct timespec ts[2];
    ts[0].tv_sec = ts[1].tv_sec = (time_t)(mtime_ns / 1000000000ull);
    ts[0].tv_nsec = ts[1].tv_nsec = (long)(mtime_ns % 1000000000ull);
    (void)utimensat(AT_FDCWD, path, ts, 0);
}
static bool file_sha(const char *path, uint8_t out[32]) {
    unsigned long long bytes = 0;
    return pchie_pet_file_sha256(path, out, &bytes);
}
static size_t count_reused(const pchie_pet_session *ps) {
    size_t n = 0;
    for (size_t i = 0; i < ps->log.n; ++i)
        n += ps->log.v[i].kind == PCHIE_REC_CUSTOM && ps->log.v[i].payload[0] == PCHIE_META_EV_VERIFY_REUSED;
    return n;
}

int main(void) {
    gs_mkdir(WORK);
    gs_mkdir(SELF);
    gs_clean_self(SELF);
    pchie_err err;
    pchie_err_clear(&err);
    gs_pack_layout lay;
    check(gs_write_pack(PACK, 8, "w.weight", 3, &lay), "pack A written (the model that will be verified)");

    /* Sitting 1: full verification, and the cache is written as the tool writes it. */
    static pchie_pet_session s1;
    pchie_pet_seating seat1;
    bool ok = pchie_pet_session_open(&s1, gs_make_stub("left", NULL), gs_make_stub("right", NULL),
                                     (pchie_metacognate){&gs_meta_ops, NULL}, 8, &err);
    if (ok) {
        pchie_metacognate_system_reuse_verification(&s1.sys, true);
        ok = pchie_pet_session_seat(&s1, PACK, NULL, &seat1, &err);
    }
    check(ok && !seat1.sha_from_cache, "sitting 1 streams and verifies pack A in full");
    pchie_pack_verify_memo memo;
    memset(&memo, 0, sizeof memo);
    const pchie_pack_verify_memo *live = ok ? pchie_metacognate_system_verify_memo(&s1.sys) : NULL;
    check(live != NULL, "sitting 1 leaves a verification memo");
    if (live) memo = *live;
    uint8_t sha_a[32];
    check(file_sha(PACK, sha_a) && memcmp(sha_a, seat1.file_sha256, 32) == 0, "pack A's file hash is recorded");
    check(cache_write(CACHE, &memo, seat1.file_hex), "the verify cache is written into the self folder");
    pchie_pet_session_close(&s1);

    /* Control: the untouched pack is trusted, legitimately. */
    {
        static pchie_pet_session s2;
        pchie_pack_verify_memo m2;
        uint8_t fsha[32];
        char when[64];
        pchie_pet_seating seat2;
        bool okc = cache_read(CACHE, &m2, fsha, when, sizeof when);
        okc = okc && pchie_pet_session_open(&s2, gs_make_stub("left", NULL), gs_make_stub("right", NULL),
                                            (pchie_metacognate){&gs_meta_ops, NULL}, 8, &err) &&
              pchie_metacognate_system_trust_verified(&s2.sys, &m2, &err);
        const pchie_pet_seat_opts opts = {fsha, CACHE};
        okc = okc && pchie_pet_session_seat_ex(&s2, PACK, NULL, &opts, &seat2, &err);
        check(okc && seat2.sha_from_cache && memcmp(seat2.file_sha256, sha_a, 32) == 0,
              "control: the untouched pack is seated from the cache, hash matching the file");
        pchie_pet_session_close(&s2);
    }

    /* Stale: the pack is replaced outright. Trust must refuse; full verification of the
     * replacement must still work and report the replacement's own hash. */
    check(gs_write_pack(PACK, 8, "w2.weight", 21, NULL), "the pack file is replaced outright (pack C)");
    uint8_t sha_c[32];
    check(file_sha(PACK, sha_c) && memcmp(sha_c, sha_a, 32) != 0, "pack C's hash differs from pack A's");
    {
        static pchie_pet_session s3;
        pchie_pack_verify_memo m3;
        uint8_t fsha[32];
        char when[64];
        bool okc = cache_read(CACHE, &m3, fsha, when, sizeof when);
        okc = okc && pchie_pet_session_open(&s3, gs_make_stub("left", NULL), gs_make_stub("right", NULL),
                                            (pchie_metacognate){&gs_meta_ops, NULL}, 8, &err);
        pchie_err terr;
        pchie_err_clear(&terr);
        const bool trusted = okc && pchie_metacognate_system_trust_verified(&s3.sys, &m3, &terr);
        evidence("stale cache: trust says %s (%s)", trusted ? "yes" : "no", trusted ? "" : terr.msg);
        check(okc && !trusted, "stale: a replaced pack is refused by the trust check");
        pchie_pet_seating seat3;
        const bool seated = okc && pchie_pet_session_seat(&s3, PACK, NULL, &seat3, &err);
        check(seated && !seat3.sha_from_cache && memcmp(seat3.file_sha256, sha_c, 32) == 0,
              "stale: the sitting falls back to full verification and reports pack C's own hash");
        pchie_pet_session_close(&s3);
    }

    /* Forged: pack B keeps pack A's header byte for byte (identity, generation, sizes)
     * but carries different tensor bytes; its mtime is restored to the verified value. */
    check(gs_write_pack(PACK, 8, "w.weight", 3, &lay), "pack A restored (the forgery starts from a clean copy)");
    {
        size_t n = 0;
        char *a_bytes = gs_read_all(PACK, &n);
        check(gs_write_pack(PACK, 8, "w.weight", 99, NULL), "a body variant is written (same layout, different tensor bytes)");
        size_t nb = 0;
        char *b_bytes = gs_read_all(PACK, &nb);
        bool forged = a_bytes && b_bytes && nb == n;
        if (forged) {
            memcpy(b_bytes, a_bytes, (size_t)lay.coff); /* header and directory: pack A's, exactly */
            forged = gs_write_all(PACK, b_bytes, nb);
        }
        free(a_bytes);
        free(b_bytes);
        check(forged, "pack B forged: pack A's header over a different body");
    }
    set_mtime_ns(PACK, memo.mtime_ns);
    uint8_t sha_b[32];
    check(file_sha(PACK, sha_b) && memcmp(sha_b, sha_a, 32) != 0, "pack B's real file hash differs from pack A's");
    {
        uint64_t sz = 0, mt = 0;
        const bool stamp = pchie_pack_file_stamp(PACK, &sz, &mt);
        evidence("forged pack stamp: size matches memo=%d, mtime matches memo=%d", (int)(stamp && sz == memo.file_bytes),
                 (int)(stamp && mt == memo.mtime_ns));
    }
    {
        static pchie_pet_session s4;
        pchie_pack_verify_memo m4;
        uint8_t fsha[32];
        char when[64];
        bool okc = cache_read(CACHE, &m4, fsha, when, sizeof when);
        okc = okc && pchie_pet_session_open(&s4, gs_make_stub("left", NULL), gs_make_stub("right", NULL),
                                            (pchie_metacognate){&gs_meta_ops, NULL}, 8, &err);
        pchie_err terr;
        pchie_err_clear(&terr);
        const bool trusted = okc && pchie_metacognate_system_trust_verified(&s4.sys, &m4, &terr);
        if (trusted) evidence("forged pack: trust says YES (every key it consults still matches)");
        else evidence("forged pack: trust says no (%s)", terr.msg);
        check(okc && !trusted, "forged: a body-changed pack under a preserved header is refused by the trust check");
        if (trusted) {
            const pchie_pet_seat_opts opts = {fsha, CACHE};
            pchie_pet_seating seat4;
            const bool seated = pchie_pet_session_seat_ex(&s4, PACK, NULL, &opts, &seat4, &err);
            evidence("forged pack seated from cache=%d, under pack A's hash, with %zu VERIFY_REUSED records sealed",
                     (int)(seated && seat4.sha_from_cache), seated ? count_reused(&s4) : 0);
            check(seated && !seat4.sha_from_cache, "forged: the sitting does not seat the forged pack on trust");
        }
        pchie_pet_session_close(&s4);
    }
    {
        static pchie_pet_session s5;
        pchie_err ferr;
        pchie_err_clear(&ferr);
        const bool opened = pchie_pet_session_open(&s5, gs_make_stub("left", NULL), gs_make_stub("right", NULL),
                                                   (pchie_metacognate){&gs_meta_ops, NULL}, 8, &ferr);
        const bool seated = opened && pchie_pet_session_seat(&s5, PACK, NULL, NULL, &ferr);
        evidence("forged pack, full verification: %s (%s)", seated ? "SEATED" : "refused", seated ? "" : ferr.msg);
        check(opened && !seated, "forged: full verification refuses the forged pack (header does not cover its body)");
        pchie_pet_session_close(&s5);
    }

    /* Identity change: a different model is seated over an existing self. */
    check(gs_write_pack(PACK, 8, "w.weight", 3, NULL), "pack A restored for the identity-change scenario");
    static pchie_pet_session t1, t2;
    pchie_pet_seating tseat;
    const bool built = pchie_pet_session_open(&t1, gs_make_stub("left", NULL), gs_make_stub("right", NULL),
                                              (pchie_metacognate){&gs_meta_ops, NULL}, 8, &err) &&
                       pchie_pet_session_seat(&t1, PACK, NULL, &tseat, &err) &&
                       pchie_pet_session_load_self(&t1, SELF, "gate five persona", &err) &&
                       pchie_pet_session_turn(&t1, PCHIE_IV_LEFT, "I know this pet", NULL, &err);
    check(built, "the self is built under pack A");
    const uint64_t gen_self = tseat.left ? tseat.left->generation : 0;
    pchie_pet_session_close(&t1);
    check(gs_write_pack(WORK "/pack-d.nq2", 8, "w9.weight", 77, NULL), "pack D written (a different model)");
    const bool opened_d = pchie_pet_session_open(&t2, gs_make_stub("left", NULL), gs_make_stub("right", NULL),
                                                 (pchie_metacognate){&gs_meta_ops, NULL}, 8, &err);
    const bool seated_d = opened_d && pchie_pet_session_seat(&t2, WORK "/pack-d.nq2", NULL, &tseat, &err);
    const uint64_t gen_d = tseat.left ? tseat.left->generation : 0;
    const bool loaded_d = seated_d && pchie_pet_session_load_self(&t2, SELF, NULL, &err);
    evidence("the self was built under generation %016llx; pack D is generation %016llx", (unsigned long long)gen_self,
             (unsigned long long)gen_d);
    evidence("pack D over pack A's self: seated=%d loaded=%d, no refusal, and the shown state has no pack identity field",
             (int)seated_d, (int)loaded_d);
    check(gen_self != 0 && gen_d != 0 && gen_self != gen_d && !loaded_d,
          "identity change: a different model over an existing self is refused or surfaced");
    pchie_pet_session_close(&t2);

    printf("[GATE5] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
