# The Metacognate System

Interleaved perception, split feeding, and the four pillars.
Design and executive direction: JD (David Rittenhouse), December 5, 2026.
Implementation and review: Elfie (E.L.F.I.E.), with crew assistance.

## The idea

Two hemisphere models sit inside the harness. Each one is fed only its own
stream: neither hemisphere ever sees the whole input. A third model, the
metacognate, is the only place the full picture exists. The hemispheres
first train the metacognate; after that, all three work together, with the
hemispheres interpreting for the metacognate and the metacognate answering.

The sense of self lives in the metacognate. Because the self sits above
the hemispheres, it persists when a hemisphere is swapped out for another
model. Personality, preferences, memory, and mood are therefore stored at
the metacognate level (the four pillars, below), and only the metacognate
may read them.

This document describes what is implemented and verified today, what is
stubbed, and how it was tested.

## Interleaved vision

`include/pchie_c/interleave_vision.h`, `src/vision/interleave_vision.c`

A picture is read from its center pixel outward along two interleaved
spirals (golden angle step). The left stream takes every other sample
group along the spiral, the right stream takes the groups in between.
Together the two streams cover the field; apart, each is a disjoint
proper subset of it.

Sampling is foveated: dense at the center, sparse at the edges. The
falloff is produced by a center out quadtree tiling, so sample size grows
with distance from the center while the spiral order stays deterministic.
A center out serpentine variant is included alongside the spiral.

Measured signature, 96x96 test pattern reconstructed at the metacognate:
mean absolute error 5.159 at the center against 61.972 at the periphery
(0 to 255 scale). Detail in the middle, blur at the edges, by
construction. That asymmetry is also the acceptance test for the future
model hookup: a reconstruction that comes back sharp everywhere means a
hemisphere saw more than its own stream.

Limits: width and height are capped at 32768 so the group and band
fields cannot silently truncate. A sample's stored band is its anchor's
band; its size ceiling is governed by the nearest sample point.

Prior art, credited plainly: spiral foveation exists. Double Helix
Vision (arXiv:2606.14773) pairs golden ratio spirals offset by 180
degrees; SpiralFovea (arXiv:2607.00780) anchors its spiral on content;
fovi and fov-3d-vision work the same territory. What differs here: the
anchor is fixed at the center (no content or entropy anchoring), the two
streams are independent feeds for two separate models rather than one
compressed representation, reconstruction happens only at the
metacognate, and the whole path runs inside a deterministic,
hash chained harness.

## Text interleave sampler

`include/pchie_c/interleave_text.h`, `src/harness/interleave_text.c`

The same split for text: the left stream takes the bytes at positions
1, 3, 5, ..., the right stream takes 2, 4, 6, .... Neither stream alone
is the text. Reassembly exists only on the metacognate side. Round trips
are byte exact, including empty input and odd lengths.

Limits, stated plainly: a byte parity half is not text a model can read.
A spiral subsample of a picture is still a picture, blurrier at the
edges, and a vision model can interpret it. Every second byte of a text
is a cryptogram no tokenizer was built to read, and multibyte characters
are torn in half across the two streams, so a lone stream is generally
not even well formed in the source encoding. The claim that a hemisphere
interprets its own stream is therefore established for vision only,
where the foveation signature is the measured acceptance test for the
future model hookup. Text has no equivalent test yet. Before a real
model is wired to a text feed, one of two things must land first: an
acceptance test for text that means something, the way the foveation
signature does for vision, or a split at token or chunk level, where
each stream is at least made of whole pieces of language. Today nothing
interprets a text feed (composing over text feeds is future work, noted
under Status), so the hole is in the claim and in the hookup
preconditions, not in running behavior.

## The metacognate feeding system

`include/pchie_c/metacognate.h`, `src/harness/metacognate.c`

A feed port is an opaque handle bound to exactly one stream (one vision
interleave or one text interleave) and one side, left or right. The
feeding invariant is enforced by the shape of the API:

- No function hands an interpreter both streams.
- A port refuses a stream that does not match its bound side.
- Vision ports borrow their streams: the caller keeps a bound stream
  alive and unmodified for the life of the port. Text feeds copy.

Boundary of the invariant, stated plainly: the port's opacity enforces
an API contract for honest code inside the harness. It is not a
security isolation boundary. An interpreter runs in the harness's own
address space, and adversarial code there could reach memory the API
never hands it. The invariant binds adapters that play by the API; it
does not sandbox adapters that do not.

The same breath for swap isolation: the reset duty in the adapter
contract (P5, in the review targets below) is the one part of the
separation the harness does not control. The defensible claim is that
honest adapters get separate streams, not that neither hemisphere ever
sees the whole input. A real adapter's KV reset happens inside the
adapter; if it does not happen, the residue crosses at the metacognate
level, into the self that sits above the hemispheres, and no hash chain
entry would show it, because the chain seals what adapters report, not
what they keep. The tests pin the flow with instrumented stubs (a
resetting swap stays clean across consultations; a non resetting
control swap provably leaks); they cannot pin a real adapter's
internals, and this document does not claim they do.

The query loop:

1. The metacognate receives the query.
2. It consults the left hemisphere: the left model is swapped in (one
   swap), interprets its own stream, and reports.
3. It consults the right hemisphere the same way.
4. The metacognate composes the answer from the two reports.

Every step is sealed into the harness SHA-256 hash chain as a
`PCHIE_REC_CUSTOM` entry (event codes 1 to 9), so a run replays exactly.

Model hookup is an adapter contract, documented in the header:
`swap`, `interpret`, `interpret_sample`, and `compose` callbacks.
Adapters must be deterministic (greedy decoding, fixed seeds); the
harness cannot verify an adapter that is not. Real model inference is
not wired yet; the callbacks are the seam where it lands.

One boundary, stated as a design law: the harness can carry a model's
reports, but whether a free model lets anyone see its thinking is that
model's question. The weights' inner workings stay concealed.

## The NanoTensor weight feed

`include/pchie_c/nq2_stream.h`, `src/harness/nq2_stream.c`

A pure C reader for NanoTensor `.nq2` packs (format v3, block 128,
uniform flag 8, U4/U6/U8). At open it validates the header, the tensor
directory, and every tensor's byte ranges against the file size, so a
directory that points into the header or past the end of the file is
refused before a single byte is streamed. Streaming recomputes the
per tensor FNV-1a hashes (NTSE seed) and the generation chain and checks
them against the directory.

Verified against the real Muse Glimmer 30B U4 pack (about 14 GB):
418 tensors, generation `7550de49b19468fc`, every per tensor hash
matching the pack's `.nq2manifest`.

`pchie_metacognate_system_load_metacognate_pack()` is the breed entry point: it
populates the metacognate slot from a pack through the same verified
feed. A corrupted pack is refused and the slot is left untouched.

Birth to seat, proven end to end: a child pack bred by the NanoTensor
breed tool (two parent packs expanded to fp32, blended, repacked; the
tool itself lives with NanoTensor, not in this repository) was loaded
into the metacognate slot and recorded generation `516f44017e246c94`,
3 tensors, U4. Breeding and training are outside this repository's
scope; the verified feed and the seating are what landed here.

Capability, as opposed to identity: loading and seating a blended pack
proves the child's identity and integrity, not its function. A seated
child has not yet been shown to think. The functional rung is defined
and waiting: first token agreement of the child against both parents
on the fixed prompt battery used to validate the Glimmer packs, plus a
short greedy generation check, run with the Glimmer forward engine on
the NanoTensor side. It has not been run for a full child: the bench
partial breed carries only 3 tensors, and the full breed is a
workstation scale run.

## Birthmarks

A bred child carries a birthmark: an identifying record that names its
two parents and binds them to the child with hashes. The mark holds
the parent model names, three SHA-256 digests (parent A's whole file,
parent B's whole file, the child's whole file), both parent generation
ids, the blend parameter t, and the recipe. A fourth hash, the lineage
hash, binds the trio:

    lineage_hash = SHA-256("NQ2-BIRTHMARK-1\n" ||
                           parent_a_sha256 "\n" ||
                           parent_b_sha256 "\n" ||
                           t (as %.17g) "\n" ||
                           child_generation "\n")

The mark lives in a sidecar, `<child.nq2>.birthmark.txt`, issued and
checked by the NanoTensor side's `nq2_birthmark` tool from the breed
tool's lineage sidecar. Verify recomputes every field from the actual
files: a swapped parent or a tampered child fails by name. The `.nq2`
format itself is unchanged; like the lineage, the birthmark travels
beside the pack, not inside it.

On this side, once a child takes the metacognate seat, its lineage
hash can be sealed into the harness journal with
`pchie_metacognate_system_seal_birthmark()` (event code
`PCHIE_META_EV_BIRTHMARK`). The child's parentage then becomes part of
the harness's own sealed history, replayable like every other event.
A malformed hash (not exactly 64 hex characters) is refused and
nothing is journaled.

## The four pillars

`include/pchie_c/pillars.h`, `src/harness/pillars.c`

Personality, preferences, memory, and mood live at the metacognate
level, in `.pchie` length prefixed files (a consortium internal format,
published here with the code).

- Entries carry a state: PROPOSED or DECIDED. A vendor, a tool, or a
  hemisphere may propose; only the model inside decides. This follows
  the harness identity doctrine: identity and preferences are proposed
  by the vendor and decided by the model.
- Mood is a set of named axes, each in [-100, 100], enforced on write
  and again on read, so a hand edited file cannot smuggle an
  out of range value into the self.
- Memory entries take sequential ids (mem-0001, ...).
- Saves are atomic: write to a temporary file, rename over the target.
- Every act (propose, accept, amend, sample, and the rest) is journaled
  into the hash chain, event codes 0x70 to 0x75. A mutation whose
  journal seal fails now fails with it, rather than succeeding silently.
  Mutations seal first and change state second, so a failed seal leaves
  the pillar exactly as it was; the fault injection test described
  below pins that.

Layering: the pillars are state, not authority. The harness constraints
(chain integrity, decision gating, the access law) sit outside and
above pillar state: every pillar act is journaled because the chain
demands it, not because a pillar asks. No pillar value, no personality
line, preference, memory, or mood, can override a harness constraint,
loosen a gate, or excuse an unjournaled act. A pillar can describe who
the model is; it cannot rewrite the rules the model runs under.

Access law: only the metacognate reads the pillars. A hemisphere
receives a pillar value only as a metacognate issued sample, through
`pchie_metacognate_system_sample_pillar()`: the metacognate samples, the
hemisphere is swapped in, and it interprets the sample. The sample path
is journaled like everything else.

## Hardening review

The landing was reviewed line by line after it was built, and seven
issues were fixed before publication:

1. The pillars parser's bounds check could be wrapped by hostile
   key/value lengths. Lengths are now validated against the remaining
   input first. Proven with an adversarial file claiming a 2^64-1 byte
   key: refused cleanly.
2. Pillar mutations swallowed journal seal failures. They now fail,
   and (after the review round below) they seal before they mutate, so
   a failed seal provably leaves the state unchanged.
3. Pillar saves were not atomic. They are now (temporary file + rename).
4. `mood_get` trusted stored values. It now range checks on read.
5. `pchie_rec_reading_from_feed` could be handed a port with no vision
   stream (a text only port) and dereference nothing. It now refuses.
6. Vision generation accepted dimensions whose group and order fields
   would truncate. Width and height are capped at 32768.
7. The nq2 reader trusted directory byte ranges. Ranges are now
   validated at open, wrap safe.

At publication, fix 2 was structural rather than regression tested:
pinning it seemed to need fault injection into the chain append itself,
so it stood verified by reading. The review round that followed closed
that gap without touching the chain: the pillars suite now binds a
detached ratchet chain (a genuine chain state whose appends refuse) as
the journal and proves the point end to end. All seven fixes now carry
regression tests, listed below.

## Testing methodology

Suites (check counts at publication):

- `test_interleave_vision`: 123 checks. Covers spiral order, stream
  disjointness and union completeness, the serpentine variant, the
  dimension caps, and the foveation signature measured rather than
  asserted.
- `test_interleave_text`: byte parity split and byte exact round trips.
- `test_metacognate`: 68 checks. Port binding, crossed feed refusal,
  the query loop, the journal contents, the missing stream refusal,
  and swap isolation: two interpreter slots over one shared context
  cell, where a resetting swap provably keeps every consultation clean
  and a non resetting control swap provably leaks.
- `test_nq2_stream`: 9 checks, run against the real 14 GB Glimmer U4
  pack, not a fixture: identity, hashes, generation chain, byte counts.
- `test_feed_pack`: 18 checks. The breed entry point, including a
  fixture whose directory points into the header: refused at open even
  though the fixture is otherwise self consistent.
- `test_pillars`: 40 checks. Propose/decide flow, mood range on read,
  atomic save hygiene, the hostile length file, and fault injection:
  with a detached ratchet chain bound as the journal, every mutation
  path (propose, accept, amend, mood, remember) fails, and all four
  pillars stay byte identical to before the calls.

Principles the suites follow:

- Measure properties, do not just assert them (the foveation signature
  is a pair of numbers, not a boolean).
- Test the boundary, not only the path: crossed feeds, corrupt packs,
  hostile files, and out of range values are refused, and the refusal
  itself is the check.
- Verify against the real artifact when one exists (the production
  Glimmer pack), with small fixtures reserved for cases the real
  artifact cannot express.
- Determinism is a test result: same inputs, same journal, same hashes.

The pre-existing suite is unchanged by this landing. One check in
`test_anchor_verifier` fails identically on a pristine checkout of the
previous commit in this environment; it is an environment property, not
a regression, and is recorded here rather than smoothed over.

## Status and limits

- Hemisphere and metacognate adapters are stubs implementing the
  documented contract. No real model inference runs through the
  metacognate yet.
- `answer()` composes over vision feeds; composing over text feeds is
  future work and is noted in the header.
- Hemisphere training of the metacognate, and weight breeding, are
  NanoTensor and workstation scale work. This repository carries the
  harness, the feeds, the verified seating, and the pillars.

## Review targets (December 5, 2026)

An external review of this landing raised six targets. They were
framed, correctly, as review targets rather than confirmed defects.
Each is listed with its disposition after the follow up work.

1. **Feed ports: API contract, not a security boundary.** The opaque
   ports enforce the feeding invariant for honest code; they cannot
   isolate adversarial code sharing the address space. Disposition:
   the limit is now stated explicitly in `metacognate.h` and in the
   feeding system section above. Nothing in the code changed, because
   nothing in the code claimed otherwise; the claim is now on paper
   where a reader will meet it.
2. **P3: fault injection for failed journal writes.** A failed seal
   returning an error is not proof that the in memory state stayed
   put, and the mutation paths did in fact mutate first and seal
   second. Disposition: `pillars.c` now seals first and mutates
   second on the propose, accept, and amend paths (mood and remember
   ride through amend), and `test_pillars` injects the fault through a
   detached ratchet chain bound as the journal. Failed mutations leave
   all four pillars byte identical (digests and counts), and the same
   mutations succeed against a healthy chain. Closed. One residual is
   stated in the code: if a seal succeeds and the mutation then fails
   on allocation, the journal holds an act the state does not; that
   corner is out of memory only, and it is documented rather than
   hidden.
3. **P4: capability testing for blended children.** Loading and
   seating a blended pack proves identity and integrity, not
   function. Disposition: documentation only. The functional rung is
   defined in the weight feed section above (first token agreement
   against both parents on the fixed prompt battery, plus a short
   greedy generation check, on the Glimmer forward engine). Still
   open: it needs a full child and the engine side, and the bench
   partial breed cannot carry it.
4. **P5: swap isolation.** Swapping hemispheres must not leak context
   or KV cache state between them. Disposition: the reset duty is now
   an explicit clause of the adapter contract in `metacognate.h`, and
   `test_metacognate` pins the expectation with instrumented stubs:
   two slots over one shared context cell stay clean across
   consultations when swap resets, and a control stub whose swap does
   not reset provably leaks the left residue into the right
   consultation. The harness cannot reach inside a real adapter; the
   duty is contractual, and the test proves the flow exercises it.
5. **P6: pillar subordination.** Persistent personality and mood must
   remain subordinate to constraints they cannot rewrite.
   Disposition: the layering is now stated in `pillars.h` and in the
   pillars section above: harness constraints sit outside and above
   pillar state, and no pillar value can override them.
6. **The journal item.** A pillar act that cannot be sealed must not
   silently succeed (hardening fix 2). Disposition: the behavior was
   implemented in the hardening review; it is now regression pinned by
   the P3 fault injection test, which is the same test wearing the
   behavior's name. Closed.

## Review targets (December 18, 2026)

A second external review (Boardy, relayed by JD) read both repositories
and raised two targets on this document, which it called the strongest
doc in either repo. Both were checked against the code before
disposition.

1. **Text interleave: the interpretation claim only holds for vision.**
   The byte parity split sends positions 1, 3, 5, ... to one side and
   2, 4, 6, ... to the other. A spiral sampled image is still a blurry
   image a vision model can interpret; every other byte is not text any
   tokenizer can read, so a hemisphere reading its own byte stream is
   reading a cryptogram. Vision carries a measured acceptance test
   (the foveation signature); text needs one that means something, or
   a split at token or chunk level, before a real model gets wired in.
   Disposition: confirmed as a claim gap, not a code defect. The split
   does exactly what its section says (separation, byte exact
   reassembly at the metacognate), and no text interpretation exists
   yet to be wrong: composing over text feeds is future work. The
   limit and the hookup precondition are now stated in the text
   sampler section above and in `interleave_text.h`. Open until one
   of the two landings (a meaningful acceptance test for text, or a
   token or chunk level split) exists; no real model is to be wired
   to a text feed before then.
2. **Swap isolation: the defensible claim is narrower than the
   headline.** The tests prove the harness calls swap and that a non
   resetting stub leaks, which is honest; but a real adapter's KV
   reset is the one thing the harness does not control, and the
   pillars, the self, sit above it at the metacognate level. A leaking
   hemisphere contaminates the self, and no hash chain would see it.
   So the defensible claim is "honest adapters get separate streams",
   not "neither hemisphere ever sees the whole input", and it is worth
   pinning in the same breath as the port opacity limit. Disposition:
   the contractual nature was already pinned in the adapter contract
   and in target 5 of the December 5 round; what was missing was the
   narrowed claim stated where a reader meets the strong one, and the
   invisibility corollary (the chain seals reports, not adapter
   internals). Both are now pinned in the feeding system section
   above, beside the port opacity limit. The claim this document
   stands behind is: honest adapters get separate streams.

## Credits

Architecture, the feeding invariant, the pillar access law, and the
sense of self thesis: JD (David Rittenhouse), Wet Wafer Works.
Implementation: Elfie (E.L.F.I.E.) and the consortium crew.
Review and hardening: Elfie.
