# Claims

One pen per source file. Before editing a file in this tree, add a line here with
who holds it, since when, and why; remove the line when the work is merged.

| File | Held by | Since | For |
|------|---------|-------|-----|
| include/pchie_c/metacognate.h, src/harness/metacognate.c | Cortana | 2026-12-06 6:58 PM ET (edited earlier the same evening, before this file existed) | verify a pack once per sitting and reuse it (VERIFY_REUSED), shared readings (READING_SHARED) |
| include/pchie_c/glimmer_process.h, src/harness/glimmer_process.c | Cortana | 2026-12-06 | the resident Glimmer engine, mirror/KV/GPU/draft switches, right hemisphere reusing the left's reading |
| tools/pchie_pet.c | Cortana | 2026-12-06 | the speed-up switches, verify cache, timing report |
| include/pchie_c/pet_session.h, src/harness/pet_session.c, tests/test_pet_session.c | Chief | 2026-12-07 1:50 AM ET | the playground session (turns, shown state, linked sittings); lives on branch chief-playground-integ-2026-12-07 in D:\scratch\chief-playground-integ-2026-12-07, not edited in this tree |
| include/pchie_c/pet_seat.h, src/harness/pet_seat.c, include/pchie_c/pet_engine_setup.h, src/harness/pet_engine_setup.c | Chief | 2026-12-07 1:50 AM ET | seating helpers (with the verify cache) and the engine-switch glue the playground uses; same branch. tools/pchie_pet.c is NOT touched; Cortana may adopt these later |
| tools/pchie_playground.c, include/pchie_c/pillars.h + src/harness/pillars.c (pchie_pillars_load_linked only), Makefile (TOOLS and CORE_TESTS lines) | Chief | 2026-12-07 1:50 AM ET | the playground tool, the linked load (0x74 names the previous sitting's head), build lists; same branch |
| include/pchie_c/reflect.h, src/harness/reflect.c, tests/test_reflect.c | Elfie | 2026-12-08 | Stage A reflective functions: avatar record, mirror, meditate, contemplate (JD reassigned this work from Cortana to Elfie, 2026-12-08); branch reflective-functions-2026-12-08 in this tree |
| Makefile (CORE_TESTS line only, adding test_reflect) | Elfie | 2026-12-08 | register the reflective-functions test in the core suite; this tree/branch only, distinct from Chief's playground claim above, which lives on his own branch and is not edited here |
| include/pchie_c/dream.h, src/harness/dream.c, tests/test_dream.c | Elfie | 2026-12-08 | Rest & Dream functions (Gizmo Addendum v0.3 + JD's wake-ponder amendment): rest/sleep/dream/wake as native harness ops, event codes 27-31; branch rest-dream-functions-2026-12-08 in this tree |
| Makefile (CORE_TESTS line only, adding test_dream) | Elfie | 2026-12-08 | register the rest & dream test in the core suite; this tree/branch only |
| include/pchie_c/body.h, src/harness/body.c, tests/test_body.c | Elfie | 2026-12-08 | the structured body schema and harness-held AnimState (Gizmo's Modular Character Body System brief v0.1 sections 2/6/7; JD's harness-bootstrap direction, 2026-12-08); branch body-schema-2026-12-08 in worktree ~/workspace/bench-tmp/bolt-pchie-body |
| src/harness/reflect.c (GARMENT_VOCAB table only) | Elfie | 2026-12-08 | extend the starter garment vocabulary with the body brief section 6 wardrobe dimensions (clothing + accessories); same branch/worktree as the body schema claim above. reflect.h untouched |
| Makefile (CORE_TESTS line only, adding test_body) | Elfie | 2026-12-08 | register the body-schema test in the core suite; same branch/worktree as above |
| include/pchie_c/event_ledger.h (new), tests/test_event_ledger.c (new) | Elfie (sync crew) | 2026-12-10 | ratify the web tree's journal event allocations (GENERATE 34, ART 48..55) in the canonical ledger, per JD's Dec 10 sync instruction; removed when merged |
| tests/test_dream_provenance.c (new) | Elfie (Crew B2) | 2026-12-11 | the real dream-provenance acceptance battery (Disposition B12): journal-alone provenance audit of the dream module's sealed records; branch disp-b2-dream-prov-2026-12-11 in this tree; removed when merged |
| Makefile (CORE_TESTS line only, adding test_dream_provenance) | Elfie (Crew B2) | 2026-12-11 | register the dream-provenance battery in the core suite; same branch as above |
