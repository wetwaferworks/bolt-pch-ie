/* Acceptance gate 6 (Gizmo review, section 7): EXTENDED OPERATION.
 * "Run a 72-hour simulated lifecycle without unbounded memory growth."
 *
 * The session API takes no clock (determinism forbids one), so the lifecycle is
 * simulated by cycles, not seconds: 240 complete sittings in one process stand in for
 * the sittings of a 72-hour span, each opening the same self, taking two turns, and
 * closing. Resident memory is sampled from /proc throughout. The gate's standard:
 * resident growth plateaus (the second half of the lifecycle costs no more than
 * allocator slack over the first), every sitting still verifies its link to the last,
 * and closing the final sitting returns the process to near its baseline. A second
 * battery runs one long sitting of 2000 turns to show how in-sitting memory scales:
 * the standard is that growth stays linear in the record count (the journal is the
 * sitting's memory by design) and is released at close.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * B13 re-execution (Dec 11, 2026): this battery is Gizmo's N4 battery of Dec 9,
 * carried into bolt unchanged in its checks; it is run here as a new execution
 * under disposition items B13/B14 (the Dec 9 verdict stands as history). */
#include "gate_support.h"
#include <stdarg.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[GATE6] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void evidence(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("[GATE6]   evidence: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

#define WORK "gate6-work"
#define SELF WORK "/self"
static const char *PACK = WORK "/pack.nq2";
#define SITTINGS 240
#define SLACK_KB 8192

int main(void) {
    gs_mkdir(WORK);
    gs_mkdir(SELF);
    gs_clean_self(SELF);
    check(gs_write_pack(PACK, 8, "w.weight", 13, NULL), "synthetic U8 pack written");
    pchie_err err;
    pchie_err_clear(&err);
    const long baseline = gs_rss_kb();
    evidence("baseline RSS %ld KiB", baseline);

    /* ---- the lifecycle: SITTINGS complete sittings in one process ---- */
    long rss_at_40 = 0, rss_at_end = 0;
    bool links_ok = true, turns_ok = true;
    for (int i = 1; i <= SITTINGS; ++i) {
        static pchie_pet_session ps;
        pchie_err_clear(&err);
        bool ok = gs_open_seated(&ps, PACK, &err) && pchie_pet_session_load_self(&ps, SELF, NULL, &err);
        const pchie_pet_state *st = pchie_pet_session_shown(&ps);
        if (ok && (st->sitting != (uint64_t)i || (i > 1 && !st->prev_verified))) links_ok = false;
        if (ok) {
            ok = pchie_pet_session_turn(&ps, PCHIE_IV_LEFT, "lifecycle turn one", NULL, &err) &&
                 pchie_pet_session_turn(&ps, PCHIE_IV_RIGHT, "lifecycle turn two", NULL, &err);
            if (!ok) turns_ok = false;
        } else {
            turns_ok = false;
        }
        pchie_pet_session_close(&ps);
        if (!ok) {
            evidence("sitting %d failed: %s", i, err.msg);
            break;
        }
        if (i == 40) rss_at_40 = gs_rss_kb();
        if (i == SITTINGS) rss_at_end = gs_rss_kb();
        if (i % 80 == 0) evidence("after sitting %d: RSS %ld KiB", i, gs_rss_kb());
    }
    check(turns_ok, "all 240 sittings open, turn, and close without an error");
    check(links_ok, "every sitting after the first verifies its link to the previous journal");
    evidence("RSS after sitting 40: %ld KiB; after sitting %d: %ld KiB; growth %ld KiB over 200 sittings", rss_at_40,
             SITTINGS, rss_at_end, rss_at_end - rss_at_40);
    check(rss_at_40 > 0 && rss_at_end - rss_at_40 <= SLACK_KB,
          "resident growth plateaus across the lifecycle (no unbounded growth)");
    const long after_lifecycle = gs_rss_kb();
    evidence("RSS after the final close: %ld KiB (baseline %ld KiB)", after_lifecycle, baseline);
    check(after_lifecycle - baseline <= SLACK_KB, "closing the lifecycle returns the process near its baseline");

    /* ---- one long sitting: memory against the record count ---- */
    static pchie_pet_session big;
    pchie_err_clear(&err);
    check(gs_open_seated(&big, PACK, &err) && pchie_pet_session_load_self(&big, NULL, NULL, &err),
          "a long in-memory sitting opens");
    const long rss_start = gs_rss_kb();
    size_t rec_start = pchie_pet_session_shown(&big)->records;
    long rss_mid = 0, rss_end = 0;
    size_t rec_mid = 0, rec_end = 0;
    bool ok = true;
    for (int t = 1; t <= 2000 && ok; ++t) {
        ok = pchie_pet_session_turn(&big, PCHIE_IV_LEFT, "long sitting turn", NULL, &err);
        if (t == 1000) {
            rss_mid = gs_rss_kb();
            rec_mid = pchie_pet_session_shown(&big)->records;
        }
        if (t == 2000) {
            rss_end = gs_rss_kb();
            rec_end = pchie_pet_session_shown(&big)->records;
        }
    }
    check(ok, "2000 turns complete in one sitting");
    const double first_half = rec_mid > rec_start ? (double)(rss_mid - rss_start) * 1024.0 / (double)(rec_mid - rec_start) : 0;
    const double second_half = rec_end > rec_mid ? (double)(rss_end - rss_mid) * 1024.0 / (double)(rec_end - rec_mid) : 0;
    evidence("in-sitting growth: %.1f bytes/record over the first 1000 turns, %.1f bytes/record over the second 1000",
             first_half, second_half);
    check(first_half > 0 && second_half <= first_half * 1.25 + 64.0,
          "in-sitting memory growth stays linear in the record count (no superlinear blowup)");
    pchie_pet_session_close(&big);
    const long after_close = gs_rss_kb();
    evidence("RSS after closing the long sitting: %ld KiB (it started at %ld KiB, peaked at %ld KiB)", after_close, rss_start,
             rss_end);
    check(after_close - rss_start <= SLACK_KB, "closing the long sitting releases its journal memory");

    printf("[GATE6] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
