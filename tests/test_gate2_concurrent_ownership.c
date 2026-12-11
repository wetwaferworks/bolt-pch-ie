/* Acceptance gate 2 (Gizmo review, section 7): CONCURRENT OWNERSHIP.
 * "Start two writers against one identity; prevent lost updates."
 *
 * B13 re-execution (Dec 11, 2026; disposition item B13, verdicts preserved under
 * B14: this is a new execution, not a substitution for the Dec 9 FAIL). The
 * gate's standard is kept verbatim: every writer's work survives, OR the second
 * writer is refused at the door. The Dec 9 battery's intermediate checks
 * narrated the defect (they asserted the second writer's admission and then
 * counted the lost update); on a tree with an ownership mechanism those checks
 * cannot be the standard, so this battery asserts the standard itself. Two
 * sessions bring the same self home at the same time: the second load must be
 * refused with the ownership error while the first holds the self; the first
 * writer's turn must then survive whole into a third sitting, whose link must
 * name the surviving writer's journal head (no orphaned chain). The interleave
 * is sequential inside one process, the mildest form of the race.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "gate_support.h"
#include <stdarg.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[GATE2] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void evidence(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("[GATE2]   evidence: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

#define WORK "gate2-work"
#define SELF WORK "/self"
static const char *PACK = WORK "/pack.nq2";

int main(void) {
    gs_mkdir(WORK);
    gs_mkdir(SELF);
    gs_clean_self(SELF);
    check(gs_write_pack(PACK, 8, "w.weight", 5, NULL), "synthetic U8 pack written");
    pchie_err err;
    pchie_err_clear(&err);

    /* Sitting 1 gives the self a history both writers will inherit. */
    static pchie_pet_session s1;
    check(gs_open_seated(&s1, PACK, &err) && pchie_pet_session_load_self(&s1, SELF, "gate two persona", &err) &&
              pchie_pet_session_turn(&s1, PCHIE_IV_LEFT, "sitting one memory", NULL, &err),
          "sitting 1 completes (2 memories on disk)");
    pchie_pet_session_close(&s1);

    /* Two writers bring the same self home. The second must be refused. */
    static pchie_pet_session a, b;
    check(gs_open_seated(&a, PACK, &err) && pchie_pet_session_load_self(&a, SELF, NULL, &err), "writer A opens the self");
    pchie_err berr;
    pchie_err_clear(&berr);
    const bool b_in = gs_open_seated(&b, PACK, &berr) && pchie_pet_session_load_self(&b, SELF, NULL, &berr);
    evidence("writer B's load: %s (%s)", b_in ? "ADMITTED" : "refused", b_in ? "" : berr.msg);
    check(!b_in && strstr(berr.msg, "another live session owns the self") != NULL,
          "writer B is refused at the door while A holds the self (ownership)");
    if (b_in) pchie_pet_session_close(&b);

    check(pchie_pet_session_turn(&a, PCHIE_IV_LEFT, "alpha from writer A", NULL, &err), "writer A takes a turn");
    uint8_t head_a[32];
    memcpy(head_a, pchie_pet_session_shown(&a)->head, 32);
    const uint64_t a_sitting = pchie_pet_session_shown(&a)->sitting;
    pchie_pet_session_close(&a);

    /* Once A has closed, the self is free again: a third sitting inherits A's work. */
    static pchie_pet_session c;
    check(gs_open_seated(&c, PACK, &err) && pchie_pet_session_load_self(&c, SELF, NULL, &err),
          "a third sitting opens the self after A closed");
    const pchie_pet_state *sc = pchie_pet_session_shown(&c);
    evidence("third sitting sees %zu memories (sitting 1 left 2; A's turn adds 2; B wrote none)", sc->memory_entries);
    evidence("third sitting is %llu, links to sitting %llu with prev_verified=%d", (unsigned long long)sc->sitting,
             (unsigned long long)(sc->sitting - 1), (int)sc->prev_verified);
    check(sc->sitting == a_sitting + 1 && sc->memory_entries == 4 && sc->prev_verified,
          "the surviving writer's work survives whole: no lost updates");
    check(memcmp(sc->prev_head, head_a, 32) == 0, "the third sitting links to writer A's journal head (no orphaned chain)");
    pchie_pet_session_close(&c);

    printf("[GATE2] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
