# PCHIE Run Manifest Schema, version 1 (PCMF/1)

**Status:** P1 deliverable, PCH Upgrade Packet (frozen 2026-12-22), Section 4 package P1,
with Amendment 1 (Keen alignment) fields. Implemented by `include/pchie_c/run_manifest.h`
and `src/core/run_manifest.c`. Checked offline by `tools/pchie_manifest_check.c`
(binary `pchie_manifest_check`). Exercised by `tests/test_run_manifest.c`.

**Purpose.** Every harness run carries a versioned provenance manifest, written at run
start, before the first event of the run is accepted. The manifest binds what code ran,
what it ran on, what it ran over, with which seeds and which effective configuration, and
where the run sits in the hash-chain machinery the harness already has (the ratchet
genesis and the SHA-256 v1 journal chains). P1 extends the partial provenance Bolt
already carries (ratchet genesis binds weight SHA-256, harness version, generation and
run identity; chain.c provides HMAC-SHA256 and HKDF) into a complete, mandatory,
independently checkable record. It does not replace any existing chain format, and it
serializes no secret: no signing key, no ratchet salt, no private chain state is ever a
manifest field. Signing is P2; this format is designed so P2 can sign the manifest
digest without changing a byte of it.

## 1. Wire format

All integers are big-endian, fixed width. No implicit C padding anywhere. The serialized
form is canonical: a manifest has exactly one correct serialization.

```
offset  size  content
0       4     magic "PCMF"
4       2     format version, u16be, = 1
6       2     field count, u16be, 1..128
8       ...   fields, in strictly ascending tag order
```

Each field is:

```
size  content
2     tag, u16be
4     payload length, u32be
n     payload
```

Parser law (any violation is a rejection, never a repair):

- tags are strictly ascending; a duplicate tag is therefore impossible and any
  out-of-order or repeated tag is rejected;
- every tag must be known to this schema version; unknown tags are rejected, whether a
  future version would call them mandatory or optional;
- fixed-size field types must carry exactly their fixed length;
- variable payloads are bounded per type (strings 4096 bytes, opaque bytes 65536 bytes,
  the canonical configuration 65536 bytes);
- the field count is bounded at 128 and all length arithmetic is checked;
- the buffer must be consumed exactly; trailing bytes are rejected.

## 2. Digests

Two SHA-256 digests are defined, domain separated by their framing magic:

- **Full digest**: SHA-256 over the complete serialized manifest (framing magic
  "PCMF"). Identifies this exact manifest instance, including instance fields.
- **Configuration digest**: SHA-256 over a serialization of the DETERMINISTIC fields
  only, framed with magic "PCMC" in place of "PCMF". Two runs with the same effective
  configuration produce the same configuration digest even when their instance fields
  (run id, nonce, start time, host) differ. This is the reproducible identity of a run
  configuration; the full digest is the identity of the run instance.

## 3. Field registry

Volatility classes: **D** = deterministic (part of the configuration digest),
**I** = instance (honestly time or instance specific; excluded from the configuration
digest, included in the full digest). Types: `str` (UTF-8 bytes, no NUL), `u64`, `u32`,
`u8`, `sha256` (exactly 32 bytes), `bytes` (opaque).

| Tag | Name | Type | Vol | Meaning |
|---|---|---|---|---|
| 0x0001 | PROFILE | str | D | Profile vocabulary name: "BASE" or "KEEN-COMPAT-1" |
| 0x0002 | RUN_ID | str | I | This run's identity |
| 0x0003 | BRANCH_ID | str | D | Branch within the run's lineage |
| 0x0004 | EPOCH | u64 | D | Epoch of the run |
| 0x0005 | PARENT_RUN_ID | str | D | Parent run, when this run resumes or forks |
| 0x0006 | CHECKPOINT_ID | str | D | Checkpoint the run starts from, when any |
| 0x0007 | LOGICAL_CLOCK_START | u64 | D | Logical clock value at run start |
| 0x0008 | PRODUCER_ID | str | D | Producing program or adapter identity |
| 0x0009 | ADAPTER_BUILD_SHA256 | sha256 | D | Build digest of the calling adapter, when distinct |
| 0x0010 | CODE_TREE_SHA256 | sha256 | D | SHA-256 over the sorted per-file SHA-256 list of the source tree (see Section 5) |
| 0x0011 | CODE_COMMIT | str | D | Commit the tree was built from, or "unknown" |
| 0x0012 | CODE_DIRTY | u8 | D | 1 when the built tree differed from the commit, else 0 |
| 0x0013 | COMPILER_ID | str | D | Compiler identification string of the build |
| 0x0014 | BUILD_FLAGS | str | D | Effective compile flags of the build |
| 0x0015 | HARNESS_VERSION | str | D | Harness version vocabulary ("bolt-pchie-c11/1" at introduction) |
| 0x0016 | HARNESS_GENERATION | str | D | Harness generation stamp (KEEN-COMPAT-1 generation binding) |
| 0x0017 | EXECUTABLE_SHA256 | sha256 | D | SHA-256 of the executable artifact the run executes (C1-R01) |
| 0x0018 | BUILD_CONFIG | bytes | D | Canonical build configuration text the executable was built with (C1-R01) |
| 0x0019 | SOURCE_CAPTURE_SHA256 | sha256 | D | SHA-256 of the PCSC/1 source-capture archive (C1-R01) |
| 0x001A | SOURCE_CAPTURE_UNIX | u64 | I | When the source capture was taken, seconds since the epoch (C1-R01) |
| 0x0020 | MODEL_ID | str | D | Model identity (name or file base name) |
| 0x0021 | MODEL_SHA256 | sha256 | D | SHA-256 of the model artifact bytes |
| 0x0022 | MODEL_BYTES | u64 | D | Model artifact length in bytes |
| 0x0023 | FIXTURE_ID | str | D | Fixture identity, when a fixture distinct from the model is bound |
| 0x0024 | FIXTURE_SHA256 | sha256 | D | SHA-256 of the fixture artifact bytes |
| 0x0025 | OBSERVATION_SCHEMA | str | D | Tokenizer or observation schema identity |
| 0x0026 | QUANTIZATION | str | D | Quantization identity of the artifact |
| 0x0027 | LOADER_VERSION | str | D | Loader identity and version |
| 0x0030 | PLATFORM | str | D | Operating system and architecture, e.g. "linux/x86_64" |
| 0x0031 | BYTE_ORDER | u8 | D | 1 = little-endian host, 2 = big-endian host |
| 0x0032 | NUMERIC_MODE | str | D | Named arithmetic profile, e.g. "ieee754,sse2,fp-contract-off" |
| 0x0033 | BACKEND | str | D | Execution backend identity |
| 0x0034 | THREAD_COUNT | u32 | D | Worker thread configuration of the run |
| 0x0035 | HARDWARE_ID | str | D | Host hardware identity (CPU model string where available) |
| 0x0036 | HARDWARE_GENERATION | str | D | Hardware generation stamp, e.g. "x86_64-avx2" |
| 0x0040 | SEED_AGENT | u64 | D | Agent-side seed issuance |
| 0x0041 | SEED_ENVIRONMENT | u64 | D | Environment-side seed issuance (separate stream, Amendment 1) |
| 0x0042 | RNG_SCHEDULE | str | D | RNG algorithm and schedule, including "none consumed" honesty |
| 0x0043 | SAMPLING_ALGORITHM | str | D | Sampling or selection algorithm identity |
| 0x0050 | NOISE_TYPE | str | D | "NONE" or a stochastic profile noise model, e.g. "ACTION_REPEAT" |
| 0x0051 | NOISE_PROBABILITY_PPM | u32 | D | Sticky probability in parts per million, 0..1000000 |
| 0x0052 | NOISE_APPLICATION_LEVEL | str | D | Where noise applies, e.g. "DECISION_STEP_ENV_BOUNDARY" |
| 0x0053 | NOISE_SEED | u64 | D | Environment noise stream seed (Amendment 1 seed issuance) |
| 0x0060 | CONFIG_CANONICAL | bytes | D | The full effective configuration, canonical form (Section 4) |
| 0x0061 | CONTROL_POLICY | str | D | Control policy identity |
| 0x0062 | RESOURCE_LIMITS | str | D | Resource limits in canonical text form |
| 0x0063 | SUITE_ID | str | D | Suite membership (KEEN-COMPAT-1: a named frozen task set) |
| 0x0070 | ENV_ID | str | D | Environment identity |
| 0x0071 | ENV_BUILD | str | D | Environment build identity |
| 0x0072 | ENV_DATA_SHA256 | sha256 | D | Environment data identity |
| 0x0073 | ENV_MAP | str | D | Map or scenario identity |
| 0x0074 | ENV_DIFFICULTY | str | D | Difficulty identity |
| 0x0080 | LEARN_PARENT_SHA256 | sha256 | D | Learning runs: parent weights identity |
| 0x0081 | LEARN_CANDIDATE_SHA256 | sha256 | D | Learning runs: candidate weights identity |
| 0x0082 | LEARN_OBJECTIVE | str | D | Learning runs: objective identity |
| 0x0083 | LEARN_OPERATOR | str | D | Learning runs: update operator identity |
| 0x0084 | LEARN_RATE_TEXT | str | D | Learning runs: learning rate, canonical decimal text |
| 0x0085 | LEARN_UPDATE_NORM_TEXT | str | D | Learning runs: update norm, canonical decimal text |
| 0x0090 | CHAIN_MODE | str | D | Chain mode per evidence stream, canonical text; "none" is stated, never omitted silently |
| 0x0091 | SIGNER_ROLE | str | D | Signer role identifier (a role name only; never key material) |
| 0x0092 | TRUST_POLICY_ID | str | D | Trust policy identifier |
| 0x0093 | JOURNAL_ID | str | D | The run's journal identity, when the run is journaled |
| 0x0094 | JOURNAL_GENESIS_HEAD | sha256 | D | Head of the run's journal chain at genesis, binding manifest to journal |
| 0x00F0 | INSTANCE_NONCE | bytes | I | Per-instance nonce, 16 bytes |
| 0x00F1 | START_UNIX_SECONDS | u64 | I | Wall-clock run start, seconds since the Unix epoch |
| 0x00F2 | HOST_ID | str | I | Host name of this instance, when available |

## 4. Canonical configuration

CONFIG_CANONICAL carries the full effective configuration of the run, not merely the
command line: every parameter that can change behavior, including defaults the caller
did not state. Its canonical form is `key=value` lines, keys sorted ascending, one line
per key, LF terminated, UTF-8. Producers must include resolved defaults. The checker
never parses this blob semantically; its bytes are bound by both digests, and P2/C1
consumers may parse it under their own schemas.

## 5. Code identity

CODE_TREE_SHA256 is computed at build time by the Makefile over the tree that produced
the binary: the SHA-256 of the concatenation of per-file SHA-256 lines for every `.c`
and `.h` file under `include/`, `src/`, `tests/`, `tools/`, plus the `Makefile`, in
sorted path order. CODE_COMMIT and CODE_DIRTY come from the same build step (git when
available, "unknown" and 1 otherwise: an unidentified tree is dirty by definition).
These values are compiled into the library through a generated header
(`$(BUILD)/pchie_build_id.h`) and copied into the manifest by
`pchie_manifest_fill_build_identity`. A manifest whose code identity does not match the
tree a checker computes is a mismatched-code-identity detection, exercised in the test
suite.

## 6. Completeness (what the checker requires)

A manifest is **complete** when all of the following hold:

- envelope and lineage: PROFILE, BRANCH_ID, EPOCH, PRODUCER_ID;
- code and build: CODE_TREE_SHA256, CODE_COMMIT, CODE_DIRTY, COMPILER_ID, BUILD_FLAGS,
  HARNESS_VERSION, HARNESS_GENERATION;
- artifact: MODEL_ID, MODEL_SHA256 (a run over no model artifact is out of P1 scope and
  must not claim this schema's completeness);
- platform: PLATFORM, BYTE_ORDER, NUMERIC_MODE, BACKEND, THREAD_COUNT, HARDWARE_ID,
  HARDWARE_GENERATION (the generation stamp is mandatory, per the packet's GMAtari
  addendum item 6: an unstamped score is not a comparable score);
- seeds: SEED_AGENT, SEED_ENVIRONMENT, RNG_SCHEDULE (both streams declared even when a
  stream is not consumed; non-consumption is stated in RNG_SCHEDULE);
- configuration: CONFIG_CANONICAL;
- chain placement: CHAIN_MODE;
- conditional: when NOISE_TYPE is present and not "NONE", NOISE_PROBABILITY_PPM,
  NOISE_APPLICATION_LEVEL and NOISE_SEED are required, and the probability must be in
  range; when PROFILE is "KEEN-COMPAT-1", SUITE_ID is required.
- C1-R01 (complete source provenance): when PROFILE is "KEEN-COMPAT-1" (the certified
  research profile), EXECUTABLE_SHA256, BUILD_CONFIG, and SOURCE_CAPTURE_SHA256 are
  additionally required. The source capture is a PCSC/1 archive
  (include/pchie_c/source_capture.h): the complete tracked source diff plus the full
  contents and per-entry hashes of the relevant untracked source files, written BEFORE
  execution, published with the bundle as source-capture.bin, and re-verified by the
  close protocol at completion (archive digest, internal consistency, rebuild from the
  registered inputs, and the executable digest). A run whose manifest carries
  SOURCE_CAPTURE_SHA256 under any profile must register its provenance with the run
  session or it cannot close; the bundle verifier checks the capture in both directions
  against the manifest field.

## 7. Journal binding

Two directions, both by hash, neither requiring new chain formats:

1. The manifest names the journal: JOURNAL_ID and JOURNAL_GENESIS_HEAD carry the head
   of the run's journal chain at genesis (for a ratchet chain, the genesis head derived
   from the genesis inputs the caller already binds: weights SHA-256, run id, harness
   version, generation).
2. The journal names the manifest: `pchie_manifest_bind_to_chain` appends one CUSTOM
   record (kind 255) whose payload is the manifest full digest, at run start, before
   the run's first event record. A verifier holding the journal and the manifest checks
   both directions: the genesis head matches the chain's start, and the chain contains
   the manifest digest as its first bound record.

Runs without a hash-chain journal state so in CHAIN_MODE and omit the journal fields;
they do not claim binding. (The generate tool's FNV run hash is a diagnostic, explicitly
non-evidence since T1; a generate manifest declares `journal: none`.)

## 8. What P2 needs from this format

- The full digest is the value a P2 receipt signs; it is stable, domain separated from
  the configuration digest, and computed over bytes that contain no secret and no
  self-reference.
- The manifest digest can be carried in the P2 terminal record and close payload
  without re-encoding: it is a bare 32-byte value over a self-describing file.
- Completeness and artifact-identity checks here are unsigned structural checks. P2's
  verifier adds authenticity (Ed25519), trust policy, and completeness of evidence; it
  should reuse this parser rather than grow a second one.
- Legacy journals and runs without manifests stay readable under their own schemas and
  are ineligible for manifest claims; nothing in this format is retrofitted onto sealed
  records.
