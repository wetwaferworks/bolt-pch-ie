/* Event-ledger tests (Dec 10, 2026): the journal event-code ledger ratified
 * in include/pchie_c/event_ledger.h. Pins the ratified web allocations
 * (GENERATE = 34, ART block 48..55) at their exact values, pins the ledger's
 * bounds, and pins the seams against the owning headers the canonical tree
 * itself carries (metacognate ends at 22, reflect 23..26, dream 27..31, body
 * 32..33), so a future allocation that collides with a ratified code, or a
 * renumber of an owning module, fails here first. */
#include "pchie_c/event_ledger.h"
#include "pchie_c/metacognate.h"
#include "pchie_c/reflect.h"
#include "pchie_c/dream.h"
#include "pchie_c/body.h"
#include <stdio.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[LEDGER] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

int main(void) {
    /* The ratified allocations, at their exact values. */
    check(PCHIE_GEN_EV_GENERATE == 34, "GENERATE is ratified at 34");
    check(PCHIE_ART_EV_CREATE == 48, "ART_CREATE is ratified at 48");
    check(PCHIE_ART_EV_OP == 49, "ART_OP is ratified at 49");
    check(PCHIE_ART_EV_UNDO == 50, "ART_UNDO is ratified at 50");
    check(PCHIE_ART_EV_REDO == 51, "ART_REDO is ratified at 51");
    check(PCHIE_ART_EV_SAVE == 52, "ART_SAVE is ratified at 52");
    check(PCHIE_ART_EV_DISPLAY == 53, "ART_DISPLAY is ratified at 53");
    check(PCHIE_ART_EV_REMOVE == 54, "ART_REMOVE is ratified at 54");
    check(PCHIE_ART_EV_ARCHIVE == 55, "ART_ARCHIVE is ratified at 55");
    check(PCHIE_ART_EV_OP - PCHIE_ART_EV_CREATE == 1 &&
              PCHIE_ART_EV_ARCHIVE - PCHIE_ART_EV_CREATE == 7,
          "the ART block is eight consecutive codes, 48..55");

    /* The seams against the owning headers: no ratified code collides with
     * a code the canonical tree already carries, and the blocks tile the
     * space in ledger order with exactly the reserved gap between them. */
    check(PCHIE_META_EV_LINK_UNVERIFIED == 22, "metacognate ends at 22");
    check(PCHIE_REFLECT_EV_MEDITATE == 23 && PCHIE_REFLECT_EV_AVATAR_DECIDE == 26,
          "reflect spans 23..26");
    check(PCHIE_DREAM_EV_REST == 27 && PCHIE_DREAM_EV_PONDER_OWED == 31,
          "dream spans 27..31");
    check(PCHIE_BODY_EV_STATE == 32 && PCHIE_BODY_EV_BOOTSTRAP == 33,
          "body spans 32..33");
    check(PCHIE_GEN_EV_GENERATE == PCHIE_BODY_EV_BOOTSTRAP + 1,
          "GENERATE takes the next code after body, 34");
    check(PCHIE_LEDGER_FIRST_FREE_CODE == PCHIE_GEN_EV_GENERATE + 1 &&
              PCHIE_LEDGER_LAST_FREE_CODE == PCHIE_ART_EV_CREATE - 1,
          "35..47 is exactly the reserved gap between GENERATE and ART");
    check((int)PCHIE_LEDGER_FIRST_CODE == (int)PCHIE_META_EV_QUERY &&
              (int)PCHIE_LEDGER_LAST_CODE == (int)PCHIE_ART_EV_ARCHIVE,
          "ledger bounds run from metacognate QUERY (1) to ART_ARCHIVE (55)");

    printf("[LEDGER] %s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILURES", g_fail);
    return g_fail == 0 ? 0 : 1;
}
