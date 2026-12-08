# PCHIE Rest & Dream: Implementation Report

Elfie (E.L.F.I.E.), implementation, under JD's executive direction.
2026-12-08. Built to Gizmo's Rest & Dream architecture addendum
(v0.3, Stochastic Episodic Replay) including JD's amendment filed at
the end of that paper: immediately upon waking, if a dream has
occurred, ponder is called with the dream's output as the input.

Pipeline: JD's standing rule (Dec 8, 2026) was followed exactly:
the architecture was added to the C interface first (Stage A,
native PCHIE), then converted to the web interface (Stage B,
TensorPets-Web), so the web build stays cross-compatible with the
original harness.

## Stage A: native PCHIE (wetwaferworks/bolt-pch-ie)

Branch `rest-dream-functions-2026-12-08`, based on
`reflective-functions-2026-12-08`, commit ecab57e, pushed.
New module `include/pchie_c/dream.h` + `src/harness/dream.c`,
following the reflective module's shape, seal discipline, and
fail-closed behavior throughout.

### The native API as built

A caller-held `pchie_dreamer` (avatar-style; the caller binds it to
a journal with `pchie_dreamer_bind_journal`). Four operations:

- `pchie_dreamer_rest(d, bound_ms)` — enter rest; seals REST.
- `pchie_dreamer_sleep(d, bound_ms)` — enter sleep from rest;
  seals SLEEP; returns the sleep id.
- `pchie_dreamer_dream(d, snapshot, cfg)` — run the one bounded
  dream of this sleep over a read-only journal snapshot; seals
  DREAM (metadata, below).
- `pchie_dreamer_wake(d)` — wake; seals WAKE, and after a dreamt
  sleep also seals the wake-ponder citation (below).

Model identities for the dream record are registered by the caller
(`pchie_dreamer_set_model`: name + 32-byte digest), because the
harness knows them only when a seat registers them; unregistered
slots are recorded as absent, never invented.

### Event codes

Continuing the reflective allocation (23 MEDITATE, 24 CONTEMPLATE,
25 AVATAR_PROPOSE, 26 AVATAR_DECIDE):

- 27 REST, 28 SLEEP, 29 DREAM, 30 WAKE — as directed.
- 31 PONDER_OWED — allocated by this implementation for JD's
  amendment (see the wake citation). 31 is the first code of the
  ponder family and the header reserves it as such. **This
  allocation is flagged for main-desk ratification**: the brief
  named only 27–30, and the amendment's citation record needed a
  PONDER-classified code of its own rather than squatting on WAKE.

### The state machine

AWAKE → RESTING → SLEEPING → (DREAMING) → WAKING → AWAKE, enforced
fail-closed: sleep requires RESTING and a nonzero duration bound;
dream requires SLEEPING; wake requires RESTING or SLEEPING; every
illegal transition is refused with a plain error and seals nothing.
One dream per sleep interval: a second `dream()` in the same sleep
refuses. DREAM-00 refuses outright: it is rest without dream
inference, and no dream record is made. There is no recursion path:
the module exposes no callback into activity execution, and
`pchie_dream_attempt_action` exists as a named non-path that always
refuses, so "the dream tried to act" is a testable refusal rather
than an absence.

### Fragment selection: read-only by construction

`dream()` takes a caller-built snapshot: for each journal record,
its index and payload length, plus the journal's length and 32-byte
head. The snapshot must match the bound journal's length (and head,
when supplied) exactly or the dream refuses — a stale or foreign
snapshot cannot be dreamed over. The API offers no mutation path:
selection reads indices only, and the dream's only write is its own
sealed record, appended after selection. Selection is pure and
seeded (mulberry32, the room's documented RNG): same seed + same
journal state = same selection, proven in tests. Modes: 1 =
chronological tail; 2 = seeded partial Fisher–Yates sample without
replacement; 3 = mode 2 with alpha applied the way the web room
documents it (count jitter round(α·6·(2u−1)) clamped to [1,12], and
candidate positions perturbed by up to ±α·25% of the pool). Weights
are never touched: the module holds no reference to model state.

### What the DREAM record seals (§7)

Act-sealing matches the reflective discipline; the DREAM event
seals metadata, not content: dream id, sleep id, registered model
identities and their digests, RNG name ("mulberry32") and seed,
window, snapshot length and head, the selected fragment journal
indices in order, alpha at milli precision, mode, excitation
version (1 = SER selection only), generated tokens, duration, and
termination reason. At this layer generated tokens and duration are
recorded as 0: no generation ran and the harness layer keeps no
clock. Both are named as recorded-at-this-layer values in the
header, not silently zero-filled claims.

### JD's amendment at the native layer: the wake citation

Ponder is not yet a native operation, so nothing fakes one. When
`wake()` ends a dreamt sleep, it seals WAKE, then seals a
PONDER_OWED record (event 31, classified PONDER) citing the dream
id and the sleep id: an owed/intent record stating that a ponder
over this dream is due. A dreamless wake seals WAKE only. One named
wrinkle, documented in the header: if the citation seal fails after
the WAKE seal has landed, wake reports failure without mutating
state, and a retry completes the citation rather than re-sealing
the wake.

### Native tests actually run

- `tests/test_dream.c` (registered in CORE_TESTS): **47/47 PASS** —
  state machine legal and illegal transitions, seed reproducibility
  of selection, journal immutability across a dream (chain verifies,
  experience count unchanged), one-dream-per-sleep, the wake
  citation present after a dreamt sleep and absent after a dreamless
  one, DREAM-00 producing no record, snapshot staleness refusal,
  the dream-action non-path refusal.
- Full core run: **all 44 CORE_TESTS pass**, with one exception:
  `test_anchor_verifier` 36 passed / 1 failed — the identical
  pre-existing concurrent-emit ratchet race documented on the
  pristine baseline in the reflective-functions report (the failing
  sub-checks are chain_rederive/fingerprint on a concurrently
  emitted chain; the anchor path never calls dream code). This is
  the one tolerated failure named in the brief.
- Remaining `make test` stages (logged run, exit 0): tesla stream
  71/71, anchor_unit 89/89, fuzz-smoke, g4 4/4, lane tests,
  hemi-g4 6/6, peachy 6/6, mcp 8/8, model 6/6, thread-gate 5 passed
  with 1 pre-existing warning, journal scan clean,
  test_hemispheres PASS, and the parity_hemi_dump sha256 matches
  the golden hash exactly.

## Stage B: web port (wetwaferworks/TensorPets-Web)

Branch `dream-native-port` off main, commit 98fe509, **committed
locally, not pushed** — the main desk merges.

### Vendoring and the build

`dream.h` and `dream.c` are vendored byte-identical (cmp-verified)
into `engine-wasm/src/pchie/`; the pre-existing `[TPW-DIVERGENCE]`
in `nq2_stream.c` (flag 32) is untouched and remains the only
divergence in the vendored tree. `engine-wasm/src/tpw_api.c` gains
a dream section: a session-held dreamer bound at `tpw_pet_open`,
reset at `tpw_pet_close`, its snapshot built from the session
journal capture, refusing if the capture's out-of-memory flag is
set. 18 new exports (74 total, was 56): rest, sleep (+id), dream,
dream state, dream model registration, the dream getters, wake
(+getters). A session-5 self-test battery in the same file adds 23
checks (106 `check()` calls, 100 printed PASS lines).
`engine.wasm` rebuilt with stock clang, no Emscripten, per the
standing rule: **198,170 bytes (was 178,553)**. `node test/smoke.mjs`
SMOKE: PASS; the in-wasm self-test reports ALL PASS.
`PORT-INVENTORY.md` and `BUILD-REPORT.md` updated in Stage C style.

### The bridge

`web/engine.js`: the journal event-name map gains 27 REST, 28
SLEEP, 29 DREAM, 30 WAKE, 31 PONDER_OWED; journal export entries
gain `payloadHex` (the engine's own payload bytes, needed by the
verifier below). New bridge methods: `dreamState()`, `rest(maxMs)`,
`sleep(maxMs)`, `dreamSetModel(slot, name, digestHex)`,
`dream(cfg)` (mode/window/count/max-fragment-length/alpha→milli/
seed split lo+hi; returns the getters' values including the
fragment index list), and `wake()` (returns dreamt / ponderOwed /
dreamId / sleepId — the owed ponder is reported as owed, never as
executed).

### The room wiring

`web/app.js`: the room's existing beats now call the real engine
ops alongside their page-layer records, at the seams the room slice
already had. `restBeat()` calls the engine rest; `startSleep`
calls engine rest-then-sleep (a rest refusal is tolerated if the
dreamer is already resting); `runDream`, after the page record is
built and journaled, calls the engine dream with the page's mode
(page DREAM-0X strings map to native mode ints; DREAM-00 does not
call), the sleep's seed, its alpha, and its fragment count;
`startSleep`'s wake block calls the engine wake after the page wake
records and **before** the waking-ponder block, so the engine
journal's WAKE + PONDER_OWED precede any ponder seal there too.
Page behavior and badges are unchanged; the generation claim
remains unmade. What changed is that the harness ops are real.

Two honest properties of the wiring:

- The engine dream draws from the **engine session journal** (the
  harness's own ledger), while the page dream draws from the page
  experiment log. They are cousins, not copies: same sleep, same
  seed, two ledgers. The experiment log records both dreams with
  both ids, and the dream panel names the engine seal when one
  exists.
- The wiring is fail-soft. The engine loads only when the Engine
  Room panel mounts; when it is not loaded, every helper no-ops and
  the sleep proceeds page-only with no engine seal. An engine
  refusal is recorded in the experiment log and never blocks the
  room's cycle.

### Web verification actually run

- `node --check` on app.js, engine.js, converter.js: clean.
- `node web/verify-engine.mjs`: **PASS, 42 checks** (the 22
  reflective checks plus 20 dream checks): refusals from AWAKE,
  rest/sleep seals (27/28), a mode-2 dream sealing exactly one
  event-29 record with getter values matching, second dream
  refused, wake sealing 30 then 31 with ponderOwed true and the
  dream id cited, a dreamless wake sealing no citation, DREAM-00
  refused, DREAM-01 chronological, and the final journal verifying
  live and by file replay (24 records).
- Native-vs-wasm record-shape comparison: **done, byte-level.** The
  verifier parses the sealed DREAM entry's payload against the
  native `dream.h` layout (the same layout the native test pins)
  and compares ids, mode, RNG name, seed, alpha, and the fragment
  identifier list against the bridge getters: all match.
- `node web/verify-converter.mjs`: PASS (6 formats, birthmark MATCH
  on every pack).
- The four original smoke batteries (cat 42, cat-rename 31,
  jd-spawn 36, dream 37) **could not be re-run**: they lived only in
  /tmp, which was cleared before this stage resumed, and they exist
  nowhere in the repo or workspace (searched). Rather than claim
  them, a substitute battery was written for exactly the seams this
  port touched (`/tmp/dream-wiring-smoke.mjs`, 13 checks, all
  PASS): the four call sites exist in app.js with the engine wake
  ordered before the waking ponder; with no engine loaded all four
  helpers no-op and log nothing; against a mock engine implementing
  the native state machine, sleep auto-rests then sleeps, the dream
  annotates the page record, wake reports the owed ponder, a second
  wake is skipped honestly, and DREAM-00 makes no engine dream call.
  The page-behavior coverage of the lost batteries (cat, rename,
  JD spawn, page dream cycle) is **not** re-proven by this
  substitute; those behaviors were untouched except for the additive
  fail-soft calls, but the desk should know the original batteries
  need re-creating before their counts are cited again.

## Divergences between native and web copies

- The vendored module: **none.** dream.h/dream.c are byte-identical
  to native ecab57e.
- The one port-level difference is in the adapter, not the module:
  natively the caller builds the journal snapshot; in the wasm port
  `tpw_api.c` builds it from the session's journal capture. Same
  shape, same refusal discipline.
- The pre-existing `[TPW-DIVERGENCE]` in `nq2_stream.c` (flag 32,
  UDEC) predates this port and is unchanged.

## Simplifications, named plainly

- Event code 31 (PONDER_OWED) was allocated by this implementation
  for the amendment's citation; it awaits main-desk ratification.
- Alpha is sealed at milli precision (the config carries a double;
  the record carries thousandths).
- Generated tokens and dream duration are recorded as 0 at the
  harness layer: no generation ran and the layer keeps no clock.
  The paper's §7 expenditure fields exist in the record; their
  values are this layer's honest zeros.
- Excitation version 1 means SER selection only; STE excitation of
  activations awaits the generation milestone, exactly as the room
  slice already states on its own badge.
- The wake-citation retry wrinkle: a citation-seal failure after
  the WAKE seal leaves the dreamer in WAKING; the retry completes
  the citation. Documented in dream.h rather than hidden.
- Engine-unloaded sleeps are page-only: no engine seal exists for
  them, and nothing in the page pretends otherwise.
- The four /tmp smoke batteries are lost with /tmp; see the
  verification section for what replaced them and what it does not
  cover.
