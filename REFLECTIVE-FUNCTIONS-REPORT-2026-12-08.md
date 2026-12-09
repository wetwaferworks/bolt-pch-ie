# PCHIE Reflective Functions and Avatar System: Implementation Report

Date: December 8, 2026. Work reassigned by JD from Cortana to Elfie, same day.
Governing briefs: `PCHIE-Mirror-Meditate-Brief-for-Cortana-2026-12-06.md` and
`PCHIE-Avatar-System-Brief-for-Cortana-2026-12-06.md` (December 6, 2026).
Decisions applied, per JD's rulings relayed with the assignment: self-image is
metacognate-only; mirror unsealed and fail-closed; meditate and contemplate seal
the act, never the content; contemplate produces proposals only, through the
existing propose/test/decide/seal path; avatar v1 vocabulary is named parts with
a modest starter vocabulary plus open description fields; garments are separate
layered items and the default state is dressed; avatar records are
metacognate-only.

Nothing in this report was pushed. Both repos hold local commits only.

## Stage A: native PCHIE (wetwaferworks/bolt-pch-ie)

Fresh clone of the GitHub remote at cf39b50 into
`~/workspace/bolt-pchie/reflect-work-2026-12-08/`, branch
`reflective-functions-2026-12-08`. The older work-2026-12-05 tree was not
touched. Claim entries were added to CLAIMS.md before editing;
metacognate.h/metacognate.c were not edited (Cortana's claim stands), so the
feature lives in a new module working through the public pillars/chain APIs.

Event numbers were verified against the source: metacognate codes 1-22 were all
taken (1 QUERY ... 16 EMOTION_CONTRIB, 17 INTERVENTION, 18 SEAT_REFUSED,
19 VERIFY_REUSED, 20 READING_SHARED, 21 LOAD_PACK_DONE, 22 LINK_UNVERIFIED),
pillar codes sit at 0x70-0x75. Allocated, declared in `reflect.h`:

- 23 MEDITATE: act only. Payload 17 bytes (journal length seen, window).
- 24 CONTEMPLATE: act only. Payload 10 bytes (target pillar kind, journal
  length seen). Reasoning rides the proposal object, never this record.
- 25 AVATAR_PROPOSE: avatar digest.
- 26 AVATAR_DECIDE: avatar digest (the decision seal).

Files: created `include/pchie_c/reflect.h`, `src/harness/reflect.c`,
`tests/test_reflect.c`; modified `Makefile` (test_reflect in CORE_TESTS) and
`CLAIMS.md`.

Avatar record: `avatar.pchie`, in the pillar family style (header
`PCHIE-AVATAR 1`, STATE PROPOSED|DECIDED, length-headed FORM/PART/GARMENT
lines, END), fixed-capacity struct (max 32 parts, 16 garments), SHA-256 digest
over the canonical serialization, fail-closed parser (a corrupt file leaves the
live record untouched). Starter part vocabulary of 14 (head, face, body,
arm_left/right, leg_left/right, hand_left/right, foot_left/right, eye_left/right,
hair), enforced; starter garment vocabulary of 10 (shirt, tunic, trousers,
dress, robe, shoes, boots, gloves, hat, cloak) as a table, garment names
free-form; proportions, features, and descriptions are open free text. A
DECIDED record must carry the anthropomorphic floor (head, face, body, two
arms, two legs) and at least one garment: an undressed record cannot be
decided. Garments are a distinct list from body parts. Propose seals first,
mutates second. The avatar is caller-held alongside the pillars and bound to
the metacognate's journal; it sits in no hemisphere slot.

mirror takes only the avatar in its signature, so it cannot write or seal by
construction; it fails closed when nothing is held or only a proposal exists.
meditate assembles through `pchie_pillars_sample`, verified as the one pillar
read that seals nothing (the ordinary getters seal 0x73 READ records, which
would have broken the byte-identity pin); an inconsistent emotion pillar
refuses the meditation before anything is sealed. The bounded journal window
is reported as length + head + window count, because the hash chain retains
heads, not payloads; the header says so plainly rather than faking entry
contents. contemplate validates non-empty reasoning, snapshots the journal arc
(length, head, all five pillar digests) into the proposal object, routes the
change through `pchie_pillars_propose` (lands PROPOSED), then seals one act
event. `pchie_contemplation_decide` always fails closed: the bypass is named
so tests can attempt it.

Tests: new suite test_reflect, 41 checks, 41 passed, 0 failed, pinning all
seven required invariants (fail-closed mirror; mirror returns exactly the
decided record; byte-identity of pillar files and journal across mirror calls
and across meditate calls excepting the single act seal; exactly one act event
per meditate with a content-free 17-byte payload; contemplate yields a PROPOSED
proposal, the bypass attempt decides nothing, empty reasoning refused; avatar
persists across a live replace_interpreter hemisphere swap; corrupt and
inconsistent avatar files fail closed), plus byte-exact save/load round-trip.
Full suite (`make -j4 MJ_HEMI=none test`): build clean under
-Wall -Wextra -Werror (the previously seen pet_verify_cache.h
format-truncation quirk did not reproduce); all 43 CORE_TESTS pass (42
pre-existing + test_reflect); fuzz-smoke, g4-test (24/24), lane-test, peachy,
mcp-test (26/26), model-test, and thread-gate (identical at 1/4/8 threads)
pass; `make scan` passes. One failure, pre-existing and reproduced identically
on the unmodified baseline: test_anchor_verifier reports 36 passed, 1 failed
(its concurrent-emit race in the anchor tool), unrelated to this change.
hemi-g4 and test_e2e were skipped by the MJ_HEMI=none setting (environmental:
no Mjolnir gate on this bench).

Commits (local only): 9dba1de (implementation), 2528001 (tests).

## Stage B: NTSE intersection

NTSE required nothing. Examination of the NTSE tree (bench clone at a7c30b5)
found no harness, pet-layer, pillar, journal, or .pchie code in NTSE proper:
its tools are pack conversion, validation, and inference over .nq2 weights, and
the only "PCHIE" mentions in the tree are comments in littlenemo noting that
the PCHIE battery scores the engine's decoding discipline, i.e. NTSE is the
measured party, not the harness. The boundary sits exactly where the design
puts it: the reflective functions live in the harness/pet layer and consume
only harness state (pillars, journal, emotion vector, the avatar record). They
neither read nor write pack internals, and they do not touch the one real
interface between the layers, the pack-seating contract in nq2_stream.c, which
Stage A left unchanged (verified 0-line delta vs cf39b50 in Stage C). No NTSE
work was invented.

## Stage C: WebAssembly port (tensorpets-web/engine-wasm)

Vendored byte-identical (cmp-verified, no deviations): `reflect.h` and
`reflect.c` from Stage A at 9dba1de into `src/pchie/`. Stage A's full delta vs
its cf39b50 base was verified to be only the new module plus Makefile/CLAIMS.md
and the test file, none of which the port vendors; reflect's dependencies were
already vendored and unchanged upstream. The [TPW-DIVERGENCE] flag-32 change in
the port's `nq2_stream.c` was preserved exactly: the re-vendor left the file
untouched, and `nq2-stream-flag32.diff` was re-verified to apply to the
pristine upstream file and reproduce the port's file byte-for-byte.

API added, 15 exports in the port's existing style (plain -1 plus
tpw_last_error, fail closed): tpw_pet_avatar_propose_default,
tpw_pet_avatar_decide, tpw_pet_avatar_decide_default, tpw_pet_avatar_state,
tpw_pet_mirror with form/parts/garments/digest getters,
tpw_pet_meditate with journal_length/window/emotion getters,
tpw_pet_contemplate, and tpw_pet_contemplate_decide (the named bypass; the
boundary passes upstream's refusal through unchanged). Exports 41 to 56; the
module's only undefined imports remain the 2 intended host imports. The avatar
is session-held alongside the pillars, bound to the session's metacognate
journal, in no hemisphere slot; act seals land in the session journal the
existing write/verify API exports.

Smoke battery (`node test/smoke.mjs`): self-test ALL PASS, 0 failures;
SMOKE: PASS. The battery is now 83 check() calls in tpw_api.c (was 58): 77
print individual PASS lines and 6 are the libm spot checks that count into the
failure counter without printing. The reflective block adds 25 checks covering:
mirror fails closed with no avatar and with only a PROPOSED record; propose,
decide (event 26), mirror returns the decided record (form "anthropomorphic",
at least 7 parts, at least 1 garment, non-zero digest); each meditate seals
exactly one act event and the journal verifies; contemplate seals exactly 2
records (act + proposal-path propose record), the change sits PROPOSED, the
bypass refuses and leaves it PROPOSED, empty reasoning is refused; all five
pillar files and the journal head/length are byte-identical across 3 mirror
calls, and pillar files stay byte-identical across meditates. Module:
build/engine.wasm, 178,553 bytes (was 151,694). PORT-INVENTORY.md and
BUILD-REPORT.md updated. One process note: the battery's first run had 1
failure from an ordering bug in the new test block itself (a getter called
before the first mirror populated its cache), not in the vendored module or
API; the test order was fixed and the full battery passes. Noted but not wired:
avatar save/load persistence exists in the vendored module and was not given
its own API export, as the required surface was propose/decide, mirror,
meditate, contemplate.

Commits (local only, on top of 499702a): c9f8ff5 (vendor), ab457c4 (API +
self-test), f3664a4 (docs).

## Stage D: web build (tensorpets-web/web)

New `web/engine.js`: the real bridge behind window.TensorPetsEngine. It
instantiates `../engine-wasm/build/engine.wasm` with exactly the 2 host
imports and opens a session the way the smoke harness does
(tpw_pet_open("tensorpets-web-self", persona)). New `web/verify-engine.mjs`:
headless verifier driving the real wasm through the bridge. `web/app.js` and
`web/index.html` rewired: pet panel shows the avatar self-image subsection
(decided record via avatar_state + mirror getters, or the plain fail-closed
text when none is decided; no placeholder); a new Reflect panel drives Mirror,
Meditate, and Contemplate through the API (contemplate results shown as
PROPOSED pillar entries, never decisions; the bypass button displays the
engine's own refusal); the Journal panel gains a separately headed
engine-journal subsection (E# sequence numbers, live-chain and replay-verify
status, copy stating the two chains are distinct and neither is the other).
All reflect seals appear only in the engine chain. One accuracy catch from
probing the real module: the JSONL exporter labels reflect seals "other" (its
name table predates Stage C), so the bridge decodes payload byte 0 of kind-255
records (23/24/25/26 per reflect.h) and labels them from the payload itself.

Badges kept truthful: the NTSE Engine Room row went from scaffold to real,
scoped in copy to what genuinely executes in-page (session, reflective API,
engine journal). WebGPU and shard loader keep scaffold; hosted weights keep
reserved; chat keeps scripted; converter keeps demo. About and Engine Room copy
rewritten to state exactly what is wired and what is not: pack seating in-page,
WebGPU, and shards are not wired; interpret/generation still refuses upstream
(no transformer forward in wasm). The pet face remains demo-state driven and
says so. The avatar panel states the record is session-held (a reload starts
with none held).

Verification actually run: node --check on app.js, engine.js, converter.js,
verify-engine.mjs, all OK. `node web/verify-converter.mjs` PASS (all 6 formats,
birthmark MATCH, breed MATCH). `node web/verify-engine.mjs` PASS, 22 checks
against the real 178,553-byte module: mirror fails closed pre-decision with the
engine's exact error; propose, decide, mirror returns form "anthropomorphic",
11 parts, 3 garments, non-zero digest; meditate seals exactly one act (journal
8 to 9); contemplate lands as a proposal, the bypass is refused in the engine's
words, empty reasoning refused; the journal contains all four reflect seals;
live verify passes; replay verifies 11 records with head matching the last
entry. `node engine-wasm/test/smoke.mjs` still SMOKE: PASS. Code-reviewed
only, not browser-verified (no real browser on this bench): DOM rendering and
interaction of the new panels, the fetch path for engine.wasm (the headless
verifier passes bytes directly), and visual layout. Serving note: the page
must be served from the repo root, or with ../engine-wasm/ reachable, for the
default wasm URL to resolve.

Commits (local only, on top of f3664a4): 0710d0e (bridge + verifier), 6df4986
(page wiring + badges).

## What could not be built truthfully

Nothing in the four stages was left unbuilt. The honest limits are: the
Stage A full suite ran under MJ_HEMI=none (hemi-g4 and test_e2e skipped,
environmental); the pre-existing test_anchor_verifier race failure stands on
baseline and here alike; avatar save/load has no wasm API export yet (Stage C
note); and Stage D's DOM behavior is headlessly verified at the bridge level
but not browser-verified. Generation/interpret remains out of scope and still
refuses upstream, and the site copy says so.
