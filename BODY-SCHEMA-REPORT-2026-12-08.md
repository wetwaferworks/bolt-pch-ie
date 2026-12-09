# Body Schema — Stage A Report (2026-12-08)

**Branch:** `body-schema-2026-12-08`, based on `reflective-functions-2026-12-08`, in worktree `~/workspace/bench-tmp/bolt-pchie-body`.
**Brief:** Gizmo's Modular Character Body System v0.1 (2026-12-08), sections 2, 6 and 7 governing this stage; the harness-held AnimState and its bootstrap are JD's direction of the same day.
**Files:** `include/pchie_c/body.h`, `src/harness/body.c`, `tests/test_body.c` (new); `src/harness/reflect.c` (garment vocabulary only); `Makefile` (CORE_TESTS line only); `CLAIMS.md` (claim lines).

## The schema as built

`pchie_body_state` (the brief's AvatarState) is a plain value snapshot read out of an opaque `pchie_body` holder that lives with the metacognate self, alongside the pillars and the avatar. It contains:

- **The six components** (Head, Torso, LeftArm, RightArm, LeftLeg, RightLeg), each carrying presence, a sprite anchor on the brief's 32×48 canvas, and the name of the avatar-record part it renders ("head", "body", "arm_left", ...). The body anchors parts; the record's own words describe them.
- **The AnimState** (below), **CurrentActivity** (an 18-value enum mirroring the brief section 4 activity table), and the composed **EmotionalExpression**.
- **Appearance by reference** (see below): state, the decided record's SHA-256 digest, its form name, and its garments split into **Outfit** and **Accessories**.

Vocabularies are read-only name tables in the house style (facing ×4, posture ×5, activity ×18, clip ×18, and the six expression parameter tables).

## The AnimState and the harness bootstrap (JD's direction)

The AnimState is a first-class member of the snapshot: current clip id, frame index, facing, posture, position, a deterministic `tick`, and the clip phase (`clip_tick`). The frame law is one line: `frame = (clip_tick / ticks_per_frame) % frames`, from a deterministic clip table in body.c (walk = 4 frames at 2 ticks/frame; idle = a 2-frame breath at 8 ticks/frame; sleep the slowest at 16).

- **Bootstrap:** `pchie_body_open` on a stateless body initializes the neutral AnimState (standing idle at the home position (50, 55), tick 0) and seals one **BODY_BOOTSTRAP** event. Opening an opened or restored body is a no-op that seals nothing — pinned by test.
- **Restore:** `pchie_body_restore` loads a snapshot's body fields (validated, fail-closed) and marks the body opened, so a restored body never re-bootstraps. Appearance fields in the snapshot are deliberately NOT restored: appearance always reads through the avatar binding.
- **Walking:** `pchie_body_step(dx, dy)` is the harness activity-execution verb: it advances one tick, moves, faces the dominant axis, stands in the walking activity/clip, and seals one BODY_STATE event per step (walking recorded at tick granularity). A (0,0) step refuses.
- **Ticks:** `pchie_body_tick` advances tick and frame phase and seals nothing; the next seal's payload carries the tick, anchoring replay.
- **Transitions:** `pchie_body_apply` (field-mask change: position/facing/posture/activity/animation) range-validates, restarts a changed clip's phase, and seals one BODY_STATE event carrying the resulting state, seal-first-mutate-second.
- Determinism is pinned three ways: the same step/tick script on two bodies produces identical frame traces, identical positions, and identical journal heads.

## Appearance integration (brief section 6)

- The DECIDED avatar record remains the only authority. The body holds no appearance copy: snapshots populate appearance from the bound avatar at read time, so a decision made after the bootstrap (including an outfit change through `pchie_avatar_decide_record`) appears in the body with no second write — pinned by test.
- **Fail-closed bootstrap:** before any decision, the snapshot reports `appearance_state = UNDECIDED` with a zero digest, empty form and empty garment lists; a merely PROPOSED record does not populate the body; `pchie_body_appearance` reuses `pchie_reflect_mirror` and fails closed with the same plain error. The bootstrap body can navigate; it is never passed off as a self-image.
- **Event allocation taken: exactly two new codes, 32 BODY_STATE and 33 BODY_BOOTSTRAP.** No OUTFIT_DECIDE code: outfits live in the avatar record and their decisions already seal as AVATAR_DECIDE (26).
- **Renumber note:** these codes were originally allocated as 31 BODY_STATE and 32 BODY_BOOTSTRAP and were renumbered to 32/33 because the main desk ratified 31 as PONDER_OWED for the rest-dream crew's wake-ponder citation, completing that paper's own 27..31 sequence.

## The wardrobe vocabulary

`GARMENT_VOCAB` in reflect.c grows from 10 to 24 words, covering the section 6 dimensions: shirts (shirt, hoodie, tunic), trousers (trousers, overalls), dresses and outfits (dress, robe, skirt, apron), shoes (shoes, boots, sandals), hats (hat, cap), accessories (scarf, necklace, glasses, belt, backpack, earrings, bracelet, watch), plus the existing gloves and cloak. Head shape, body shape, body color, facial appearance and hairstyle were already representable: they ride the record's existing free-text proportion/features/description fields on the head, body, face and hair parts, which remain in the part vocabulary. Garment names in a record stay free words (as in v1); the vocabulary is the starter list offered to Propose/Decide. The outfit/accessories split is a body-schema classification (`pchie_body_garment_is_accessory`: glasses, scarf, necklace, belt, backpack, earrings, bow, ribbon, bracelet, watch, pendant); the record keeps one garment list.

## The expression composer (brief section 5)

`pchie_body_compose_expression` maps the authoritative 34-emotion vector to a parameter descriptor (eye shape, mouth shape, head orientation, posture modifier, arm position, expressive indicator) through one 34-row table: parameters, never 34 models. The top set emotion wins; ties break to the lower vocabulary index; nothing set composes the neutral descriptor (top −1). The function takes const arrays and no pillar handle — it structurally cannot write back — and the tests pin input arrays byte-identical after composition and the EMOTION pillar digest unchanged after the body's cache refresh (fed from a real meditation's arrays). The descriptor is stored unsealed: it is derived representation, recomputable at any time, so it is not a journal fact.

## Tests actually run

- **test_body: 66 checks, ALL PASS.** Bootstrap creation on first open (one code-33 event, 13-byte payload, home/idle/tick-0 state, UNDECIDED appearance); no re-bootstrap on second open; restore-then-open seals no bootstrap; appearance fail-closed pre-decision, surviving a proposal, populating at decision (digest, form, outfit), outfit/accessory split after a decided outfit change, invalid part refused; transitions seal exactly one 25-byte code-32 event carrying the resulting state, and empty/out-of-range/unknown-field transitions refuse unsealed; steps face the dominant axis and seal per step; idle frame law at ticks 7/8; two-body script determinism (trace + journal heads); snapshot serialize/parse round-trip byte-exact; truncated, trailing-byte and corrupt-digest snapshots refused; expression composition (neutral, Joy, distinctness, tie-break, no-write-back); unopened body refuses to act.
- **Full suite (`make core-test`):** every CORE_TEST passed, including test_reflect (41/41) with the extended garment vocabulary and test_body. The run then reached `test_anchor_verifier`, which failed one check ("concurrent emit: of two racing emits of one run id exactly one is accepted", 36 passed / 1 failed). This is the known pre-existing baseline race in the anchor subsystem, untouched by this branch: the same binary, re-run standalone, passed cleanly twice in a row (35 passed, 0 failed each time; the check count itself varies with the race). No anchor file is modified on this branch.

## Simplifications, named plainly

1. **Per-step sealing, per-tick silence.** Walking steps seal individually (they are position facts at tick granularity); bare ticks do not seal, because frame phase is a pure function of the tick and sealing it would flood the journal with derivable data. The tick rides the next BODY_STATE payload, so the sealed record still anchors a full replay.
2. **No posture/activity consistency rules.** The schema validates ranges, not pairings (nothing refuses SLEEPING while STANDING, for example): which postures an activity takes is the environment's execution policy, and the harness records what it is told. The step verb is the one exception: it sets standing/walking by definition.
3. **Components are always present.** The six components exist from the bootstrap, and any DECIDED record's anthropomorphic floor guarantees the parts they anchor, so `present` is never false in v1. The flag exists so a future form decision can say otherwise without a schema change.
4. **Anchors are schema defaults, not measurements.** The 32×48 anchor coordinates are reasonable placements for the web crew to refine; they are data in one table in body.c.
5. **No body.pchie persistence file.** Snapshots serialize/parse/digest in memory (the round-trip the tests pin); writing them to disk beside avatar.pchie is a small follow-on for the session layer, deliberately not invented here.
6. **Restore trusts a validated snapshot, not a journal replay.** Restoring marks the body opened without re-deriving state from the chain; reconciling a restored state against the journal is the session layer's business, as with avatar load.
7. **Expression intensity is top-emotion only.** The descriptor does not blend secondary emotions; the runner-up is not represented. Blending is a presentation refinement for the web stage, not a schema need.
