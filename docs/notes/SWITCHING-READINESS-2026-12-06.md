# PCHIE Recombinant Switching Readiness Audit

Date: 2026-12-06. Scope: the Dec 5, 2026 recombinant build in
`~/workspace/bolt-pchie/work-2026-12-05/` (the local twin of
github.com/wetwaferworks/bolt-pch-ie at `d22d7ec`). Read-only audit; nothing
in the repo was changed. Question put to the audit: is PCHIE ready to run two
different-architecture hemisphere packs (Glimmer .nq2 on one side, a
Nemotron-derived .nq2 on the other) with hemisphere switching, so the
recombinant can be formed from Glimmer and Nemotron in one system?

## Verdict

**Ready with named gaps.** The core of the design is architecture-blind by
construction: the .nq2 reader verifies any NTSE uniform pack from its own
header, the feed ports carry only model-independent streams, and the
composition interface passes only text and image-geometry descriptors, so
nothing in the harness itself couples the two hemispheres' vocabularies,
hidden widths, or tensor layouts. The gaps are real but bounded: the harness
keeps no per-hemisphere pack identity, its swap is an undirected poke with no
way to name a target pack, there is no live hemisphere replacement (the
design's "self persists when a hemisphere is swapped out" is not yet an
operation), and, the long pole, no NTSE-engine adapter exists yet for either
model... the interpreters in the tree today are deterministic stubs. Details
and evidence below.

## Q1. Per-hemisphere pack loading

**The .nq2 reader is fully per-pack and architecture-free.**
`src/harness/nq2_stream.c` opens a pack by parsing its own header: magic
"NQ2\0", format v3, block 128, uniform flag 8, bits 4/6/8 with entry table
1<<bits (lines 96, 142-144). The tensor directory (name, rows, cols, groups,
codes/scales offsets and byte counts) is read from the pack itself
(lines 146-163), tensor names are refused at 128 chars rather than truncated
(line 149), tensor count is capped at 100,000 (line 96), and every tensor's
byte ranges are validated wrap-safely against the body offset and the file
size (lines 165-180). The generation chain is recomputed over the pack's own
directory and bytes and compared to the identity the pack carries
(`include/pchie_c/nq2_stream.h`). A grep for Glimmer's dimensions, vocabulary,
or tensor names across `nq2_stream.c` and `recombinant.c` finds none: no
6656, no 202048, no model name literals. A Nemotron NTSE pack opens through
exactly the same path as the Glimmer U4 pack the reader was verified against
(`tests/test_nq2_stream.c`), and `tests/test_feed_pack.c` proves the same
with a synthetic two-tensor pack of unrelated shape.

**But pack identity is bound to a hemisphere nowhere in the harness.** The
only pack identity the system stores is the recombinant slot's:
`pchie_rec_pack_identity recomb_pack` (`include/pchie_c/recombinant.h`,
populated by `pchie_rec_system_load_recombinant_pack`,
`src/harness/recombinant.c`). The pack feed,
`pchie_rec_system_feed_pack`, takes no side argument at all: it streams and
verifies a pack and journals it as a system-level FEED_TENSOR record whose
source tag is the caller's path string. Which pack a hemisphere runs is
entirely inside that hemisphere's opaque adapter (`void *self` plus the ops
table, `recombinant.h`), and the journal's CONSULT record binds only the
adapter's name string. Consequence: the harness today cannot state, verify,
or journal which pack sits in the left hemisphere and which in the right.
Two different packs behind one adapter name would be indistinguishable in
the sealed history. This is provenance the design wants (the birthmark
machinery exists precisely to bind parentage) and the hemisphere slots do
not have it yet.

One precondition on the Nemotron side: the reader accepts NTSE uniform v3
packs only. The Nemotron 3 Nano Omni download is raw BF16 safetensors; it
must be converted to an .nq2 pack (NTSE-side work, outside this codebase)
before any of this applies to it.

## Q2. The swap path

Two different things are called swap in this design, and the audit keeps
them apart.

**The per-consultation swap (implemented).** Every consultation, and every
pillar sample, invokes the hemisphere's `swap` callback exactly once before
`interpret` (`src/harness/recombinant.c`, the answer loop and
`pchie_rec_system_sample_pillar`). Per the adapter contract
(`recombinant.h`, the P5 clause), that swap is the precision rebind (the
U4 pack to the U8 pack of the same model) and it carries a duty: reset the
interpreter's context, KV cache included, so interpret always starts clean
and nothing crosses between hemispheres if both slots are ever backed by
one shared engine. What resets is therefore adapter-internal state only,
and only by contract: the harness holds no KV state of its own, so it
cannot enforce the reset, a limitation the header states plainly.
`tests/test_recombinant.c` (`test_swap_isolation`) pins the expectation
with instrumented stubs over one shared context cell: with a resetting
swap, no residue crosses; with a leaky control swap, the left residue
provably appears in the right consultation. What persists across swaps is
everything harness-side: the journal, the feed port bindings and streams,
the consultation/swap counters, the recombinant slot's pack identity, and
the pillars (caller-owned, attached at the recombinant, bound to the
journal by `pchie_rec_system_attach_pillars`). The flow is symmetric for
unlike packs by construction: one loop over sides 0 and 1, identical ops
shape, fixed left-then-right consultation order, readings delivered to
compose in fixed slots.

**Swapping a hemisphere out for another model (not implemented).** The
design note says the self persists when a hemisphere is swapped out for
another model (`docs/notes/RECOMBINANT.md`, "The idea"), and the pillars
are indeed kept outside the interpreters so the self is not inside anything
that would be replaced. But there is no operation for it: interpreters are
bound once in `pchie_rec_system_init`, and a grep finds no set/replace/load
function for a hemisphere anywhere in `include/` or `src/`. Mechanically,
exchanging a model today means destroy and re-init, which takes the
journal with it (the chain lives in the system struct and init memsets it);
the pillars survive only because the caller owns them and can re-attach
them to a new journal. Also note the swap callback takes no argument: the
harness can poke "swap" but cannot direct a hemisphere to a named pack, so
"switch the left hemisphere to the Nemotron pack" is not expressible in
the current API even inside one adapter.

## Q3. The composition step and mismatched dimensions

**What the recombinant consumes is text plus geometry, never model-shaped
data.** A reading (`pchie_rec_reading`, `recombinant.h`) is: interpretation
text (an opaque byte buffer), a copy of the vision sample descriptors the
hemisphere interpreted, and a SHA-256 digest sealed over (text || stream
digest) in `pchie_rec_reading_from_feed`. The descriptors
(`pchie_iv_sample`, `include/pchie_c/interleave_vision.h`) are four fields
of image geometry: anchor x, y, group size, band. Compose receives the
query and the two readings, nothing else. A grep for logits, hidden, vocab,
and token across `recombinant.c`, `nq2_stream.c`, and `recombinant.h`
returns nothing: no logits, no hidden states, no vocabulary, and no
tokenization cross the hemisphere boundary anywhere in the Dec 5 build.
The feeds are likewise model-independent: vision streams are sample
descriptors, text feeds are alternating character streams, and each model
tokenizes internally, inside its own adapter, where its vocabulary is its
own business.

So Glimmer's vocab 202,048 and hidden 6656 against a Nemotron pack's
different values break **nothing at the harness interface**, and there is
no silent-corruption path there: a mismatch cannot occur because no
dimensioned quantity is ever exchanged. The places a mismatch would bite
are all inside future adapters, where it belongs: each engine adapter must
serialize its side's stream for its own model and run its own pack. Two
fail-closed properties worth noting: `pchie_rec_reading_from_feed` refuses
(returns false) when no vision stream is bound, so an adapter cannot
silently build an unsealed reading off a text-only port; and an unverified
pack is refused by both feed paths with slot identity and journal left
untouched (`tests/test_feed_pack.c`). The one soft spot is provenance, not
corruption: the reading digest seals the reading to the stream it
interpreted, but nothing seals a reading to the pack that produced it
(see Q1).

## Q4. Smallest change set for unlike-architecture seating

Scoped, not implemented, in dependency order:

1. **Per-hemisphere pack identity and load.** Add
   `pchie_rec_pack_identity pack[2]` to `pchie_rec_system` and a
   `pchie_rec_system_load_hemisphere_pack(sys, side, path)` that reuses
   the existing `stream_pack_verified` and journals a side-tagged feed
   record (extend the FEED_TENSOR payload with a side byte, or add one
   event code). Files: `include/pchie_c/recombinant.h` (~15 lines),
   `src/harness/recombinant.c` (~70 lines). This closes the Q1 provenance
   gap and gives the journal a sealed statement of which pack sits where.
2. **A directed switch.** Add an optional `load_pack(self, path)` op (or
   a target argument carried beside `swap`) to the adapter contract so
   the harness can direct a hemisphere to a named pack, with the P5
   reset duty restated for it. Files: `recombinant.h` (~25 lines of
   contract), stub updates in `tests/test_recombinant.c` (~30 lines).
3. **Live hemisphere replacement.** Add
   `pchie_rec_system_replace_interpreter(sys, side, new_interp)`:
   destroy the old adapter, install the new one, journal the exchange,
   leave pillars, journal, feeds, and the recombinant slot untouched.
   This makes the design note's persistence claim an actual operation.
   Files: `recombinant.c` (~40 lines), header (~8 lines), tests (~40).
4. **A two-pack test.** Extend `tests/test_feed_pack.c` with two
   synthetic packs of different bits, dims, and tensor names loaded one
   per side, plus a consultation run with unlike stub interpreters.
   (~60 lines of test.) Items 1-3 without this prove nothing.
5. **The long pole, outside this codebase and outside the "smallest set"
   proper: the engine adapters.** Today both interpreter slots are stubs.
   A real seating needs one NTSE-engine adapter per model family
   implementing swap/interpret over its .nq2 pack (Glimmer's forward
   engine exists on the NTSE side; no Nemotron engine exists in this
   repo), and the Nemotron pack itself (conversion of the Omni BF16
   safetensors to NTSE .nq2, including its Mamba/MoE tensor set). The
   harness work in items 1-4 is days-scale; this item is the campaign.

## Bottom line

The switching JD asked about is safe at every seam the harness owns: the
reader, the ports, the readings, and compose are all architecture-blind,
and the P5 reset duty is stated and test-pinned. What is missing is the
harness's grip on the hemispheres themselves: it cannot yet name the pack
in a slot, direct a switch, or exchange a model without losing its own
journal. Items 1-4 above close that, and item 5 is the engine work that
makes any of it real.

Audit by Elfie (E.L.F.I.E.), 2026-12-06. Architecture and design: JD
(David Rittenhouse).

## Implementation pass (2026-12-06, local working copy only; nothing pushed)

Q4 items 1-3 are implemented in `~/workspace/bolt-pchie/work-2026-12-05/`
(item 5, the engine adapters, remains the separate campaign, untouched).

1. **Per-hemisphere pack identity.** `pchie_rec_system.hemi_pack[2]` records
   each slot's verified pack identity. New
   `pchie_rec_system_load_hemisphere_pack(sys, side, path)` reuses
   `stream_pack_verified` and seals a new side-tagged event,
   `PCHIE_REC_EV_FEED_HEMI` (11): side, source path, stream identity digest,
   generation, byte total, tensor count, bits. Getter:
   `pchie_rec_system_hemisphere_pack(sys, side)` (NULL on a bad side). An
   unverified pack is refused before sealing; the slot keeps its prior
   identity and the other hemisphere is never touched.
2. **Directed switch.** The adapter contract gains an optional trailing
   `load_pack(self, pack_path, err)` op with the P5 reset duty restated for
   it. New `pchie_rec_system_switch_hemisphere_pack(sys, side, path)` seals
   `PCHIE_REC_EV_LOAD_PACK` (12) first, then invokes the op; an interpreter
   without the op refuses with nothing journaled. The undirected `swap` is
   unchanged.
   *Update, Dec 7, 2026 (code review C1/C2):* the switch is now
   transactional. It streams and verifies the pack before sealing the
   direction (12), seals how the load ended in a new event,
   `PCHIE_META_EV_LOAD_PACK_DONE` (21: side, bound or failed, path, verified
   identity), and records the side's pack identity only when the load was
   bound. The Glimmer adapter checks everything before it lets go of its
   old engine, so a failed load leaves it holding the pack it had.
3. **Live hemisphere replacement.** New
   `pchie_rec_system_replace_interpreter(sys, side, new_interp)`: validates
   the incoming interpreter (swap + interpret, as at init), seals
   `PCHIE_REC_EV_REPLACE` (13: side, old name, new name) BEFORE any mutation,
   then destroys the old adapter and installs the new one. Journal, pillars
   and their binding, feed ports and fed state, counters, and the
   recombinant slot persist untouched. The replaced side's `hemi_pack`
   identity is cleared (loaded == false): what the new interpreter runs is
   unknown to the harness until a load names it.

Tests (Q4 item 4, extended): `tests/test_feed_pack.c` gains a second
synthetic pack (U6, tensor names `n.core.weight`/`n.gate.weight`, different
dims) and a two-unlike-packs section: one pack per hemisphere, per-side
identity checks, refusal hygiene, and a consultation run with both seated.
`tests/test_recombinant.c` gains `test_directed_switch` and
`test_replace_interpreter`, each with a leaky control over the shared-context
stubs mirroring `test_swap_isolation`: a directed load that skips the reset
leaves the residue visible, and a leaky incoming adapter is caught in its
first consultation after replacement.

Results: full tree builds clean under -Werror; all core suites pass.
Baseline suites unchanged or grown, no failures added: interleave_vision
123, interleave_text 56, pillars 41 (PASS lines, as at baseline);
test_recombinant 69 -> 116, test_feed_pack 24 -> 40. test_nq2_stream still
SKIPs on this bench (no pack present; environment property).
test_anchor_verifier still fails exactly its one known bench-environment
check (36 passed / 1 failed), identical to the pristine tree. One transient
test_research segfault was observed during the first batch run after the
rebuild; it does not reproduce (repeated passes in both this tree and the
pristine clone) and test_research has no code path through the recombinant
module.

Size: recombinant.h +59 lines, recombinant.c +115 (implementation ~174,
inside the audit's scoped ~150 plus the getter and payload fields);
tests +441 (larger than the audit's ~100 estimate: both new contract tests
carry full honoring + leaky-control scenarios).

Implementation by Elfie (E.L.F.I.E.), 2026-12-06.

## Fifth pillar: EMOTION, Dec 6

JD's direction (Dec 6, 2026): the self gains a fifth pillar file carrying its
emotional state as the 34 affective categories of the emotion-geometry
literature, each an unsigned byte 0..255, the intensities "computed from the
model's output somehow" (derivation deferred to the engine adapters; the
harness-side seam is built now).

**What was built** (local working copy only; nothing committed or pushed):

1. **The pillar.** `PCHIE_PILLAR_EMOTION = 4`, file `emotion.pchie`, display
   name `EMOTION`; `PCHIE_PILLAR_COUNT` is now 5. It is an ordinary pillar in
   every respect: same entry machinery, same `.pchie` format, same atomic
   save, same seal-first journaling, same recombinant-only access law.
2. **The vocabulary.** The 34 categories are Cowen et al.'s set, the
   human-rating categories of the 2,180-video affective corpus, as used by
   Du et al., "Bridging the behavior-neural gap" (arXiv:2509.24298) and
   Lu et al., "Multimodal large language models converge on the humanlike
   geometry of abstract emotion" (Nature Machine Intelligence), whose
   measured geometry is organized first along these categories. They live in
   the pillars module as a read-only constant table (alphabetical: Adoration
   ... Triumph), exposed as `pchie_pillars_emotion_count()` (always 34),
   `pchie_pillars_emotion_name(index)`, and
   `pchie_pillars_emotion_index(name)`. The source's 14 affective dimensions
   (valence, arousal, effort, safety, fairness, identity, control, approach,
   attention, obstruction, dominance, commitment, certainty, upswing) are
   cited in the header comment as the MOOD pillar's context; they were not
   built as a separate file.
3. **U8 semantics.** `pchie_pillars_emotion_set/get` carry one category's
   intensity as a `uint8_t`. The byte is stored through the ordinary entry
   machinery as its canonical decimal text under the category's canonical
   key, so the on-disk format is unchanged (a byte 200 is the entry
   `Joy` -> `"200"`). Out-of-range is impossible through the typed setter by
   construction; the typed getter refuses an absent category, an
   unparseable stored value, or a stored value outside [0, 255] (a raw
   amendment can still store `"256"`, and the read refuses it, mirroring the
   mood range law). The parser enforces the pillar at the gate: loading an
   emotion file whose entry names a non-category key, or whose value is not
   a canonical decimal in [0, 255] (no sign, no leading zeros), refuses the
   whole load, fail closed.
4. **The proposal law, unchanged.** An emotion set is the propose verb: the
   intensity sits PROPOSED until the model decides it with the ordinary
   `pchie_pillars_accept`. This is a deliberate contrast with `mood_set`,
   which amends (DECIDED) because a mood axis is the model's own act; for
   EMOTION the directed semantics were proposal-until-decided, and no new
   state or verb was invented for it.
5. **The recombinant seam.** `pchie_rec_system_update_emotion(sys,
   values[34])` writes a full model-derived vector into the attached
   pillars through the typed API, in vocabulary order, and
   `pchie_rec_system_emotion(sys, out[34])` reads the current vector at the
   recombinant level (an unset category reads as 0). Journaling choice: the
   existing pillar journaling expresses the update exactly (one
   `PCHIE_PILLAR_EV_PROPOSE` record per category, kind EMOTION, sealed by
   the bound chain as each lands), so **no new REC event code was added**.
   Hemisphere access is unchanged: kind EMOTION works through the existing
   `pchie_rec_system_sample_pillar` path, sample-only, and there is
   deliberately no hemisphere-facing vector read.

**Open items.** (a) The derivation itself: turning a real model's outputs
into the 34 intensities belongs to the NTSE engine adapters (the same
campaign as Q4 item 5); until then the vector is written by callers and
tests. (b) A seal failure mid-update stops the update at that category: the
categories already written stand sealed, the rest are untouched (the
pillars module's accepted seal-first corner, stated rather than hidden).
(c) The vector read journals one READ record per category, like every
pillar read; if that ever proves too chatty for a hot path, a batched read
record is a future, deliberate change, not a silent one.

**Test evidence.** Baselines are the Dec 6 passes (PASS lines, summary line
included). test_pillars 41 -> 63, test_recombinant 116 -> 126; unchanged:
interleave_vision 123, interleave_text 56, test_feed_pack 40,
test_state_table 60; test_nq2_stream still SKIPs on this bench (no pack
present; environment property). New coverage: vocabulary count and all 34
canonical names in order; set/get round-trips at 0, 1, 254, 255; unknown
category refused on set and get; unset category refused on get; PROPOSED
until accepted, DECIDED after; stored "256" refused on read; full-vector
save/load round-trip; parser refusal at load of a stored 256, of a
non-category key ("Euphoria"), and of a non-canonical value ("007");
emotion set pinned in the seal-failure fault-injection block; at the
recombinant seam, refusal with no pillars attached, exactly 34 sealed
EMOTION proposal records per update, the journal verifying against its
head, byte-exact vector read-back, and an EMOTION sample reaching a
hemisphere byte-identical to the recombinant's extraction (sample, not
pillar). Count-dependent test updates, each deliberate: in
tests/test_pillars.c the round-trip file list and the hostile-file kind
list grew from 4 to PCHIE_PILLAR_COUNT entries (emotion.pchie / EMOTION
now compared and written), the temp-file scan loop likewise, and
fill_self gained two emotion sets so the determinism and fault-injection
selves carry the fifth pillar too.

test_anchor_verifier remains a bench-environment property, not a signal:
across repeated runs today it reported 36/1, 25/10, and 32/3 on the
pre-change tree and 25/10 on the post-change tree, with no code path from
the anchor module through the pillars; it was not chased and no failure in
it is attributable to this work.

The UML source and render were updated with the fifth pillar
(PCHIE-Architecture-UML-2026-12-06.dot/.png, re-rendered at 300 dpi,
12458 x 4845 px).

Implementation by Elfie (E.L.F.I.E.), 2026-12-06.

## Gibson-pattern state table, first pass (2026-12-06, local working copy only; nothing pushed)

JD's direction (Dec 6, 2026): begin applying the pattern of Gibson,
"Continuous Geometric Discovery, Discrete L2 Execution" (Zenodo,
10.5281/zenodo.24850413) — exact integer state tables, fail-closed sentinel,
zero drift over long horizons; the model front-end proposes symbols, the
discrete table holds the state truth — to PCHIE, for accuracy and drift.
This pass builds the harness-side machine; it does not touch NTSE.

**What was built:**

1. **The table module** (`include/pchie_c/state_table.h`,
   `src/harness/state_table.c`). `pchie_state_table`: states x symbols ->
   state as a flat integer cell array; a cell with no rule holds
   `PCHIE_ST_SENTINEL` (UINT32_MAX). Pair count capped at 2^20 (the pattern's
   point is a small, exact, cache-resident machine; the cap also refuses
   absurd specs). `pchie_st_digest` gives the machine a SHA-256 identity
   over its canonical bytes (shape, initial state, every cell).
2. **The compiler.** `pchie_st_build` compiles a declarative rule list
   (`pchie_st_rule` triples) with validation: indices in range, initial
   state in range, and any (from, symbol) pair ruled twice refused as an
   ambiguous spec. Coverage is stated, never silent: the build fills a
   `pchie_st_report` (total / covered / sentinel pairs) and
   `pchie_st_sentinel_pairs` enumerates exactly which pairs fail closed, in
   (state, symbol) order, reporting the full count even into a short buffer.
3. **The executor.** `pchie_st_step` fails closed: an out-of-range symbol or
   a SENTINEL cell returns a hard error and leaves state and step count
   exactly as they were. No improvisation, no default, no fallback, ever.
4. **The recombinant integration** (`recombinant.h` / `recombinant.c`). The
   table attaches at the recombinant like the pillars (caller-owned):
   `pchie_rec_system_attach_state_table` seals the machine's identity first
   (new event `PCHIE_REC_EV_STATE_TABLE`, 14: name, shape, initial state,
   sentinel-pair count, cell digest); a failed seal leaves the previous
   attachment in place. `pchie_rec_system_state_propose(sys, side, symbol,
   ...)` is the only path that moves the state: a hemisphere proposes, the
   recombinant executes, and the transition is sealed (new event
   `PCHIE_REC_EV_STATE_TRANSITION`, 15: side, symbol, from state, to state,
   1-based step ordinal), seal-first-mutate-second per the replacement
   discipline. The table's current state is the single source of truth for
   whatever it tracks; no API hands the table itself to a hemisphere.
   Fail-closed semantics at the recombinant boundary are the codebase's
   **clean refusal** (the refused pack feed, the malformed birthmark, the
   directed load an interpreter cannot take): no table attached, a bad
   side, an out-of-range symbol, or a SENTINEL cell refuses BEFORE anything
   is sealed, leaving state and journal untouched. A refused proposal is not
   an event; an executed transition always is.

**Test evidence** (`tests/test_state_table.c`, added to CORE_TESTS; 59
checks, 60 PASS lines including the summary, 0 failures): compiler refusals
(duplicate pair, out-of-range from/symbol/to, bad initial, zero states,
absent rules); coverage stated exactly on a 3x3 partial machine (9 total,
5 covered, sentinel set {(0,2), (1,1), (1,2), (2,2)} enumerated in order);
standalone fail-closed (state and steps provably unmoved by refusals, reset,
digest stability across identical builds); an S3 Cayley spec compiling total
(12/12, no sentinels); sealing (the identity record's fields parsed back and
matched against the table digest; a 4-step proposed walk journaled in order
with chained from/to and step ordinals 1..4; the recorded journal replayed
through `pchie_chain_verify` against the system head, and a one-bit tamper
of a transition record rejected); recombinant fail-closed (refusals leave
state, steps, and journal length exactly unchanged; detach restores
refusal). **Horizon exactness: the S3 table, driven through the recombinant
propose path for 64,000 steps against an independent reference that composes
the permutation arrays directly, matched the reference at steps 4,096 and
32,768 and at step 64,000 — zero drift — with the step count exactly 64,000
and all 64,000 transitions sealed in the journal; twin systems driven
identically for 300 steps sealed identical journal heads.**

Regression picture: the pre-change baseline was re-measured this session
(test_recombinant 116, interleave_vision 123, interleave_text 56, pillars
41, feed_pack 40 PASS lines) and the full `make core-test` loop then passed
every core suite on the changed tree, including test_state_table and a
test_nq2_stream run that found the real Glimmer U4 pack on this bench and
verified it end to end (PASS, where the audit environment SKIPs).
test_anchor_verifier remains a bench-environment property with wild
run-to-run variance under load (today: 28/9 and 18/19 on the changed tree
while two foreign verifier instances and a 14 GB pack stream ran
concurrently; 36 passed / 1 failed on the changed tree in a clean window,
the single failure being the multi-process concurrent-emit race check;
37/0 on the pristine tree in a quiet window). No code path runs from the
anchor module through the recombinant or the state table; it was not
chased, per standing instruction.

**Open items, honestly.** (a) The hemispheres are still the deterministic
stubs: no real model yet proposes symbols, so the pattern is proven at the
harness seam, not yet in a live consult loop. (b) No real tracking task is
wired: the first candidate is the maze runner (Little Nemo's position and
visited state as an exact table beside the model, zero KV growth), which
needs the NTSE engine adapters — Q4 item 5, the same campaign as the
emotion derivation. (c) There is deliberately no sealed reset operation:
resetting a seated table would move the truth, so if a reset is ever
wanted it must arrive as its own sealed event, designed, not slipped in.
(d) Gibson's compiler learns its tables from a trained continuous channel;
this pass compiles hand-declared specs. A learned-spec compiler (discover
the group/structure continuously, then compile it down) is the pattern's
other half and is future work, likely NTSE-side. (e) Nothing here needs
JD's decision to stand as built; whether the maze runner is the first real
task, and whether a sealed reset is wanted, are his calls when the adapter
campaign opens.

Implementation by Elfie (E.L.F.I.E.), 2026-12-06.

## Emotion exception: top-level file, hemisphere source, Dec 6

JD's ruling (Dec 6, 2026): EMOTION gets a minor, explicit exception to the
pillar access law. Emotions well up from the HEMISPHERE-level models; MOOD
stays at the recombinant (now: metacognate, see the rename section below), and
mood is how those emotions are interpreted. There is one top-level emotion
file (`emotion.pchie`), so the harness can verify the emotion record and the
mood as a pair.

**The amended law.** The other four pillars keep the original law untouched:
no hemisphere read or write of any kind, recombinant-issued samples only.
EMOTION alone is excepted, in exactly two directions: a hemisphere may
CONTRIBUTE its own emotion vector, and a hemisphere may READ the integrated
vector back, read-only. There is no hemisphere write path to the emotion
file; the only writes are the recombinant's, performed when it records a
contribution.

**Data flow.** Hemisphere contribution up: each side (LEFT/RIGHT) contributes
its own 34-byte vector, either directly
(`pchie_metacognate_system_contribute_emotion(sys, side, values)`) or riding
its consultation reading (`pchie_rec_reading.has_emotion` + `.emotion`,
recorded by the answer loop right after that side's reading is sealed; a
report made while no pillars are attached refuses the answer rather than
vanish unrecorded). The recombinant records: provenance is sealed FIRST as a
new event, `PCHIE_META_EV_EMOTION_CONTRIB` (16: side, the full 34 bytes),
because the existing pillar journaling (kind, key, value) cannot carry the
contributing side; the vector is then written through the typed pillar API,
one ordinary `PCHIE_PILLAR_EV_PROPOSE` record per category, exactly as
`pchie_metacognate_system_update_emotion` writes. Propose semantics are
unchanged: a contribution is that hemisphere's proposal; acceptance is the
ordinary pillar accept; a later contribution supersedes an earlier one
category by category through the same typed path. The recombinant then
interprets the integrated record into MOOD by its own ordinary acts. The
hemisphere read (`pchie_metacognate_system_hemisphere_emotion(sys, side,
out)`) returns a copy of the one integrated vector; both sides read the same
top-level record, and the read's journal footprint is EMOTION READ records
only. The sample path is unchanged: kind EMOTION (and every other kind)
still reaches a hemisphere as a recombinant-issued sample.

**Verification boundary.** The new top-level entry point,
`pchie_metacognate_system_verify_emotion_mood(sys, dir, emotion_out,
mood_out)`, does two things and no more: (a) it verifies the emotion
record's integrity... the persisted `emotion.pchie` in dir is parsed
fail-closed into a scratch pillar (`pchie_pillars_emotion_file_verify`) and
its canonical digest must equal the live emotion pillar's digest, so a
tampered file fails even when the tamper (a stored 200 edited to 201) keeps
the canonical format; a missing file verifies only against an empty live
pillar; and (b) on success it returns the current emotion vector together
with the current mood axes (the MOOD pillar's canonical entry bytes) in one
call, so the interpretation step always sees emotion and mood as a pair.
Verification means record integrity plus paired presentation. It does NOT
judge whether the mood fits the emotion, and no congruence or consistency
score is computed anywhere in the harness: that judgment is the model's
interpretation, not a harness arithmetic. (MOOD has no fixed axis vocabulary
in this codebase, so the paired presentation is the vector plus the mood
pillar's canonical entries; that is the honest form of "the mood axes".)

**The mood-directed intervention (its own item, JD, Dec 6, 2026).** After
the recombinant sets or decides mood, it may issue a directed intervention
to ONE chosen hemisphere: `pchie_metacognate_system_intervene(sys, side,
intent)`, one sealed record, `PCHIE_META_EV_INTERVENTION` (17: side,
lp(intent)), where the intent is a caller-supplied descriptor bounded at
`PCHIE_META_INTERVENTION_INTENT_MAX` 64 bytes (the stated choice: bounded
text, not a code... a short statement of intent, carrying nothing about the
hemisphere's internals). HARD BOUNDARY: the intervention writes NOTHING to
the emotion file and changes no emotion value; the emotion record changes
only when that hemisphere's next contribution arrives through the
contribution path. The intervention is recombinant-only (no
hemisphere-facing form exists) and requires pillars attached, since it is
issued from mood. Pinned by test: an intervention seals exactly one record,
the emotion vector is byte-identical and the emotion pillar's digest
unchanged across it, and a fresh contribution from the directed side then
lands with its provenance and moves the record.

**Test evidence.** Baselines are the Dec 6 passes (PASS lines, summary line
included). test_recombinant (renamed test_metacognate by the pass below)
126 -> 176 on this work, then 177 with the rename pin; unchanged:
test_pillars 63, interleave_vision 123, interleave_text 56, test_feed_pack
40, test_state_table 60. test_nq2_stream PASSed this run (it found a real
pack on this bench and streamed it end to end; on a packless bench it
SKIPs... an environment property either way). New coverage (50 checks):
unattached refusals for all four new entry points; LEFT and RIGHT
contributions sealed with correct provenance (side + full vector in the
event-16 record, followed by exactly 34 EMOTION proposals each) and the
journal replayed through `pchie_chain_verify` against its head; the
integrated record holding the latest contribution; both sides reading the
same integrated vector through the hemisphere getter, bad side refused; the
no-write-path pin (a hemisphere read journals only EMOTION READ records,
and scribbling on the returned copy leaves the pillar digest and the record
unchanged); MOOD still reaching a hemisphere only as a recombinant-issued,
sealed sample; the intervention battery above, including its refusals (bad
side, missing intent, over-long intent, nothing sealed); the paired verify
returning the current vector and the exact current mood entries; a
value-level tamper of the saved emotion file failing verification and the
restored file verifying again; and the consultation-path battery (both
readings' contributions recorded with provenance during `answer`, the
no-self refusal). The full core-test loop (all 34 CORE_TESTS suites) passes
on the changed tree under -Werror. test_anchor_verifier remains the known
bench-environment flake (the multi-process concurrent-emit race), not
chased, per standing instruction; no code path runs from the anchor module
through the metacognate or the pillars.

**Open items.** (a) The derivation of the 34 intensities from a real
model's outputs remains the engine adapters' work (the same campaign as Q4
item 5); the stubs report fixed vectors. (b) Integration semantics are the
typed path's own: last recorded contribution wins per category. No
blending, averaging, or weighting of the two sides' vectors is computed by
the harness... if JD wants the recombinant to integrate the two sides'
feelings into something other than the latest record, that is a designed
decision for the model side, not a harness default to invent. (c)
`pchie_metacognate_system_update_emotion` remains for the recombinant's own
use, unchanged; its contract and tests are untouched.

Implementation by Elfie (E.L.F.I.E.), 2026-12-06.

## Rename: recombinant -> metacognate, Dec 6

JD's ruling (Dec 6, 2026): the seat is the metacognate seat and the system
is a metacognition-enabled harness; "recombination" survives only as the
name of the self-redefinition act (exchanging what sits in a hemisphere
seat), never as the name of the seat or the system. The rename was applied
throughout the local working copy the same day. Nothing was committed or
pushed; the push clone was not touched. (Sections of this memo above this
one are the dated record of their day and keep the names then in use; the
emotion section above was written after the rename and uses the new names.)

**Mapping (main identifiers).** `pchie_rec_system` ->
`pchie_metacognate_system` (and every `pchie_rec_system_*` function
likewise); the seat type `pchie_rec_recombinant` -> `pchie_metacognate`,
its ops `pchie_rec_recomb_ops` -> `pchie_metacognate_ops`; the pack-identity
type `pchie_rec_pack_identity` -> `pchie_metacognate_pack_identity`; the
seat's pack functions `..._load_recombinant_pack` / `..._recombinant_pack`
-> `..._load_metacognate_pack` / `..._metacognate_pack`; event macros
`PCHIE_REC_EV_*` -> `PCHIE_META_EV_*` (the shorter META prefix chosen over
METACOGNATE for the event family); `PCHIE_REC_INTERVENTION_INTENT_MAX` ->
`PCHIE_META_INTERVENTION_INTENT_MAX`. Files:
`include/pchie_c/recombinant.h` -> `include/pchie_c/metacognate.h`,
`src/harness/recombinant.c` -> `src/harness/metacognate.c`,
`tests/test_recombinant.c` -> `tests/test_metacognate.c` (CORE_TESTS
updated), `docs/notes/RECOMBINANT.md` -> `docs/notes/METACOGNATE.md`. Kept,
deliberately: the hemisphere-side names `pchie_rec_feed`,
`pchie_rec_reading`, `pchie_rec_interpreter`, `pchie_rec_interp_ops` (the
brief's exception... hemisphere-side names keep theirs except where "rec"
named the seat), and the chain's own record-kind vocabulary
(`PCHIE_REC_CUSTOM` and family in chain.h: there REC means record, the
chain's word, not the seat's).

**Event-code values are unchanged.** The rename touched identifiers and
prose only: codes 1..15 keep their numbers and payload layouts, and this
pass's 16 (emotion contribution) and 17 (intervention) stand as assigned.
Proof, kept as a test: the reference scenario's journal head under the
renamed build is byte-identical to the head the pre-rename build sealed for
the same scenario (`22247d30894d3c9775cb5d0e5c3a871e20a3c66a2aade33778b536cbd048464f`),
pinned in test_metacognate's determinism test... so a chain sealed before
the rename verifies under the renamed code. The tree was rebuilt from clean
so no stale object survives in the archive.

**Judgment calls.** (1) "Recombination" appeared nowhere in the tree as the
name of the act; the act is denoted by the replace/swap operations. JD's
reservation of the word is now recorded in metacognate.h's header (it names
only `pchie_metacognate_system_replace_interpreter`'s act) rather than
retrofitted into identifiers. (2) The design note (docs/notes/METACOGNATE.md)
is a dated Dec 5 landing record: its system-name prose and code references
were renamed, but its historical passages (the four pillars of that landing,
publication check counts) stand as written. (3) Two remembered-text fixture
strings in test_pillars ("wholeness only at the recombinant", "the
recombinant answered") were renamed with everything else: no golden pinned
the old strings, and the suites' determinism surfaces are intra-build.
(4) The README's pillar count was corrected four -> five in the renamed
section (it predated the EMOTION pillar), with the exception noted.
(5) Local test variables named `rec` (a metacognate value in the feed-pack
and state-table stubs) were left as locals: they are not API identifiers.

**Suites after the rename** (PASS lines): test_metacognate 177 (176 + the
rename pin), test_pillars 63, test_state_table 60, test_feed_pack 40,
test_interleave_vision 123, test_interleave_text 56; the full core-test
loop passes under -Werror. The UML (PCHIE-Architecture-UML-2026-12-06.dot /
.png, re-rendered at 300 dpi, 13508 x 5618 px) now draws the metacognate
level, the top-level emotion file with contribution arrows up from both
hemispheres and dashed read-only arrows back, the verify pairing, and the
directed-intervention arrow (ev 17) to one chosen hemisphere.

Rename by Elfie (E.L.F.I.E.), 2026-12-06.
