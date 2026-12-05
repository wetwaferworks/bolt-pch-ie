# The Recombinant System

Interleaved perception, split feeding, and the four pillars.
Design and executive direction: JD (David Rittenhouse), December 5, 2026.
Implementation and review: Elfie (E.L.F.I.E.), with crew assistance.

## The idea

Two hemisphere models sit inside the harness. Each one is fed only its own
stream: neither hemisphere ever sees the whole input. A third model, the
recombinant, is the only place the full picture exists. The hemispheres
first train the recombinant; after that, all three work together, with the
hemispheres interpreting for the recombinant and the recombinant answering.

The sense of self lives in the recombinant. Because the self sits above
the hemispheres, it persists when a hemisphere is swapped out for another
model. Personality, preferences, memory, and mood are therefore stored at
the recombinant level (the four pillars, below), and only the recombinant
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

Measured signature, 96x96 test pattern reconstructed at the recombinant:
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
recombinant, and the whole path runs inside a deterministic,
hash chained harness.

## Text interleave sampler

`include/pchie_c/interleave_text.h`, `src/harness/interleave_text.c`

The same split for text: the left stream takes the bytes at positions
1, 3, 5, ..., the right stream takes 2, 4, 6, .... Neither stream alone
is the text. Reassembly exists only on the recombinant side. Round trips
are byte exact, including empty input and odd lengths.

## The recombinant feeding system

`include/pchie_c/recombinant.h`, `src/harness/recombinant.c`

A feed port is an opaque handle bound to exactly one stream (one vision
interleave or one text interleave) and one side, left or right. The
feeding invariant is enforced by the shape of the API:

- No function hands an interpreter both streams.
- A port refuses a stream that does not match its bound side.
- Vision ports borrow their streams: the caller keeps a bound stream
  alive and unmodified for the life of the port. Text feeds copy.

The query loop:

1. The recombinant receives the query.
2. It consults the left hemisphere: the left model is swapped in (one
   swap), interprets its own stream, and reports.
3. It consults the right hemisphere the same way.
4. The recombinant composes the answer from the two reports.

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

`pchie_rec_system_load_recombinant_pack()` is the breed entry point: it
populates the recombinant slot from a pack through the same verified
feed. A corrupted pack is refused and the slot is left untouched.

Birth to seat, proven end to end: a child pack bred by the NanoTensor
breed tool (two parent packs expanded to fp32, blended, repacked; the
tool itself lives with NanoTensor, not in this repository) was loaded
into the recombinant slot and recorded generation `516f44017e246c94`,
3 tensors, U4. Breeding and training are outside this repository's
scope; the verified feed and the seating are what landed here.

## The four pillars

`include/pchie_c/pillars.h`, `src/harness/pillars.c`

Personality, preferences, memory, and mood live at the recombinant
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

Access law: only the recombinant reads the pillars. A hemisphere
receives a pillar value only as a recombinant issued sample, through
`pchie_rec_system_sample_pillar()`: the recombinant samples, the
hemisphere is swapped in, and it interprets the sample. The sample path
is journaled like everything else.

## Hardening review

The landing was reviewed line by line after it was built, and seven
issues were fixed before publication:

1. The pillars parser's bounds check could be wrapped by hostile
   key/value lengths. Lengths are now validated against the remaining
   input first. Proven with an adversarial file claiming a 2^64-1 byte
   key: refused cleanly.
2. Pillar mutations swallowed journal seal failures. They now fail.
3. Pillar saves were not atomic. They are now (temporary file + rename).
4. `mood_get` trusted stored values. It now range checks on read.
5. `pchie_rec_reading_from_feed` could be handed a port with no vision
   stream (a text only port) and dereference nothing. It now refuses.
6. Vision generation accepted dimensions whose group and order fields
   would truncate. Width and height are capped at 32768.
7. The nq2 reader trusted directory byte ranges. Ranges are now
   validated at open, wrap safe.

Fix 2 is structural rather than regression tested: pinning it would need
fault injection into the chain append itself. It is verified by reading.
The other six carry regression tests, listed below.

## Testing methodology

Suites (check counts at publication):

- `test_interleave_vision`: 123 checks. Covers spiral order, stream
  disjointness and union completeness, the serpentine variant, the
  dimension caps, and the foveation signature measured rather than
  asserted.
- `test_interleave_text`: byte parity split and byte exact round trips.
- `test_recombinant`: 57 checks. Port binding, crossed feed refusal,
  the query loop, the journal contents, and the missing stream refusal.
- `test_nq2_stream`: 9 checks, run against the real 14 GB Glimmer U4
  pack, not a fixture: identity, hashes, generation chain, byte counts.
- `test_feed_pack`: 18 checks. The breed entry point, including a
  fixture whose directory points into the header: refused at open even
  though the fixture is otherwise self consistent.
- `test_pillars`: 28 checks. Propose/decide flow, mood range on read,
  atomic save hygiene, and the hostile length file.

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

- Hemisphere and recombinant adapters are stubs implementing the
  documented contract. No real model inference runs through the
  recombinant yet.
- `answer()` composes over vision feeds; composing over text feeds is
  future work and is noted in the header.
- Hemisphere training of the recombinant, and weight breeding, are
  NanoTensor and workstation scale work. This repository carries the
  harness, the feeds, the verified seating, and the pillars.

## Credits

Architecture, the feeding invariant, the pillar access law, and the
sense of self thesis: JD (David Rittenhouse), Wet Wafer Works.
Implementation: Elfie (E.L.F.I.E.) and the consortium crew.
Review and hardening: Elfie.
