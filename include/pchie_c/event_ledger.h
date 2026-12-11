/* The journal event-code ledger (ratified in the canonical tree, Dec 10, 2026).
 *
 * Journal event codes are the payload byte 0 of the PCHIE_REC_CUSTOM records
 * the harness modules seal. The ledger lives in the owning modules' headers:
 *
 *    1..22  metacognate   (include/pchie_c/metacognate.h, PCHIE_META_EV_*)
 *   23..26  reflective    (include/pchie_c/reflect.h,     PCHIE_REFLECT_EV_*)
 *   27..31  rest & dream  (include/pchie_c/dream.h,       PCHIE_DREAM_EV_*)
 *   32..33  body schema   (include/pchie_c/body.h,        PCHIE_BODY_EV_*)
 *
 * (The pillar events 0x70..0x75 in pillars.h are a separate code space: they
 * are the payload byte 0 of PCHIE_REC_PILLAR records, not of CUSTOM records,
 * and never enter this ledger.)
 *
 * Two allocations were first made in the TensorBeing-Web tree, whose gen and
 * art modules have no native embodiment yet. They are ratified HERE, in the
 * canonical tree, with the identical numbers, names and payload layouts the
 * web tree already seals, so web journals carrying them are first-class
 * ledger citizens and no future native allocation can collide with them:
 *
 *   34      GENERATE  the completed generation act (web gen.h:
 *                     PCHIE_GEN_EV_GENERATE; layout at pchie_gen_begin there).
 *                     One code suffices: the seal carries every produced
 *                     token id, and the intermediate tokens are the caller's
 *                     live stream, not journal facts. Treat 34 as
 *                     load-bearing: web journals with GENERATE seals exist
 *                     by design.
 *   48..55  ART block (web art.h, PCHIE_ART_EV_*): CREATE 48, OP 49,
 *                     UNDO 50, REDO 51, SAVE 52, DISPLAY 53, REMOVE 54,
 *                     ARCHIVE 55, with the payload layouts documented in the
 *                     web tree's art.h. The block was marked [PROVISIONAL,
 *                     pending ratification] there; this header is the
 *                     ratification, at the same numbers.
 *
 * Codes 35..47 are UNALLOCATED and reserved. The next allocation takes 35,
 * or a fresh block above 55, by amendment to this ledger.
 *
 * THE RULE (JD's standing rule, recorded Dec 10, 2026): new journal event
 * codes are allocated in bolt-pch-ie FIRST. Ports and embodiments take
 * numbers from this ledger; they do not mint their own. An allocation made
 * anywhere else is provisional until it is ratified here.
 *
 * A companion ratification, recorded here because this header is where the
 * canonical tree records journal conventions (Dec 11, 2026; Gizmo's Morning
 * Technical Disposition item B10, authorized by JD): the speaker tag of an
 * own-turn MEMORY entry. The canonical tag is "being: "; the historical tag
 * is "pet: ", carried by every entry sealed before the ratification.
 * Effective from the ratification: writers write "being: " only, readers
 * classify both tags as own turns, and no sealed record is rewritten. The
 * owning contract lives in include/pchie_c/pet_session.h (THE SPEAKER TAG);
 * the classification is pchie_glimmer_entry_is_own in
 * include/pchie_c/glimmer_process.h.
 *
 * The constants below are the ledger's own copy of the ratified web
 * allocations, so a native tool can name a code it meets in a web journal
 * without taking a dependency on a module it does not carry. The owning
 * headers (web gen.h, web art.h) remain the layout authorities;
 * tests/test_event_ledger.c pins every value in this header against the
 * owning headers of the codes the canonical tree itself carries.
 *
 * Deterministic: no clocks, no randomness. Pure C11, existing conventions.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Architecture by
 * Jaydee Wetwork. */
#ifndef PCHIE_C_EVENT_LEDGER_H
#define PCHIE_C_EVENT_LEDGER_H

/* Ratified Dec 10, 2026: the generation module's single code (web gen.h). */
enum {
    PCHIE_GEN_EV_GENERATE = 34 /* the completed generation act; layout at
                                  pchie_gen_begin in the web tree's gen.h */
};

/* Ratified Dec 10, 2026: the art module's block (web art.h). Payload
 * layouts are documented in the web tree's art.h and are unchanged. */
enum {
    PCHIE_ART_EV_CREATE = 48,  /* u8 w | u8 h | u8 palette count */
    PCHIE_ART_EV_OP = 49,      /* u8 op kind | u8 color | i32be x0 | i32be y0 |
                                  i32be x1 | i32be y1 | i32be r | u8 filled:
                                  one drawing op */
    PCHIE_ART_EV_UNDO = 50,    /* u32be op count after the undo */
    PCHIE_ART_EV_REDO = 51,    /* u32be op count after the redo */
    PCHIE_ART_EV_SAVE = 52,    /* u64be artwork id | hash[32] | u8 origin |
                                  lp title: the artwork record as saved */
    PCHIE_ART_EV_DISPLAY = 53, /* u64be artwork id | u8 slot (1..15) */
    PCHIE_ART_EV_REMOVE = 54,  /* u64be artwork id | u8 slot (1..15) */
    PCHIE_ART_EV_ARCHIVE = 55  /* u64be artwork id */
};

/* The ledger's bounds, for tools that scan or validate code spaces. */
enum {
    PCHIE_LEDGER_FIRST_CODE = 1,       /* metacognate QUERY */
    PCHIE_LEDGER_LAST_CODE = 55,       /* ART_ARCHIVE */
    PCHIE_LEDGER_FIRST_FREE_CODE = 35, /* 35..47 unallocated, reserved */
    PCHIE_LEDGER_LAST_FREE_CODE = 47
};

#endif /* PCHIE_C_EVENT_LEDGER_H */
