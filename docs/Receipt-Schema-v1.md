# PCHIE Receipt Schema, version 1 (PCRC/1)

**Status:** P2 deliverable, PCH Upgrade Packet (frozen 2026-12-22), Section 4 package P2,
with Gizmo's P1-review amendments (2026-12-22): the signed object is the **completed
experiment receipt**, not the initial manifest. Implemented by
`include/pchie_c/receipt.h` and `src/core/receipt.c`. Produced by
`tools/pchie_receipt.c` (binary `pchie_receipt`). Verified offline by
`tools/pchie_verify.c` (binary `pchie_verify`). Exercised by
`tests/test_receipt.c`.

**Purpose.** P1's manifest declares what a run was configured to be, before its first
event. A receipt closes the run: it binds that declaration to what actually happened.
The receipt is a completion object, not a genesis object. It binds, in one signed
record:

- the manifest full digest (and configuration digest) of the run's P1 manifest;
- the terminal head of the run's journal chain at close;
- the journal record count at close;
- the completion status (CLEAN, ABORTED, or INCOMPLETE, the packet's terminal
  reasons);
- the result digest: the SHA-256 of the run's result artifact, named by RESULT_ID.

Signing the initial manifest establishes the declared configuration. Signing the
completed receipt binds that configuration to the resulting journal and output.
Neither replaces the other; a certified bundle carries both.

**Cryptography.** Ed25519 (RFC 8032, pure EdDSA, no pre-hash), one signature per
receipt, made once at close. The implementation is **Monocypher 4.0.2**
(`third_party/monocypher/`, vendored byte-for-byte from the original PCH repository,
which carries it under the same provenance; see `third_party/monocypher/UPSTREAM.md`
for the release-tarball SHA-512 and per-file SHA-256 manifest). No homegrown curve
code, per the packet. The anchor's hash-based signatures (transparency) are a
different scheme doing a different job and are untouched by this schema.

## 1. Wire format

Identical discipline to PCMF/1. All integers big-endian, fixed width, no implicit
padding. Canonical: a receipt has exactly one correct serialization.

```
offset  size  content
0       4     magic "PCRC"
4       2     format version, u16be, = 1
6       2     field count, u16be, 1..64
8       ...   fields, in strictly ascending tag order
```

Each field: u16be tag, u32be payload length, payload. Parser law matches PCMF:
strictly ascending tags (duplicates impossible, any repeat rejected), every tag
known to this schema version, fixed-size types carry exactly their fixed length,
variable payloads bounded (strings 1024 bytes, opaque 4096), field count bounded
at 64, all length arithmetic checked, buffer consumed exactly.

Field registry:

| Tag    | Name                    | Type   | Required |
|--------|-------------------------|--------|----------|
| 0x0001 | PROFILE                 | str    | yes      |
| 0x0002 | RUN_ID                  | str    | yes      |
| 0x0003 | BRANCH_ID               | str    | yes      |
| 0x0010 | MANIFEST_FULL_DIGEST    | sha256 | yes      |
| 0x0011 | MANIFEST_CONFIG_DIGEST  | sha256 | yes      |
| 0x0020 | JOURNAL_ID              | str    | when journal-bound |
| 0x0021 | JOURNAL_GENESIS_HEAD    | sha256 | when journal-bound |
| 0x0022 | TERMINAL_JOURNAL_HEAD   | sha256 | yes      |
| 0x0023 | RECORD_COUNT            | u64    | yes      |
| 0x0030 | COMPLETION_STATUS       | u32    | yes (1 CLEAN, 2 ABORTED, 3 INCOMPLETE) |
| 0x0031 | RESULT_DIGEST           | sha256 | yes      |
| 0x0032 | RESULT_ID               | str    | no       |
| 0x0040 | SIGNER_ROLE             | str    | yes      |
| 0x0041 | KEY_ID                  | str    | yes (16 lowercase hex) |
| 0x0042 | TRUST_POLICY_ID         | str    | yes      |
| 0x0043 | SIGNED_UNIX_SECONDS     | u64    | yes      |
| 0x0044 | TRUST_POLICY_DIGEST     | sha256 | no (C1: bound by the digest-binding producer) |
| 0x0050 | CHAIN_MODE              | str    | yes      |

The receipt serializes no secret: no signing key, no ratchet salt, no private chain
state. The signature is never a field of the receipt; it lives in the detached
sidecar (Section 3), so no field depends on its own hash.

**Receipt digest** (for reporting and later anchoring): SHA-256 over the
serialization, framed with the magic "PCRC" exactly as PCMF frames its full digest.

## 2. Signing payload

The signature covers a domain-separated canonical payload rebuilt from the parsed
receipt fields (never stored, never trusted from disk):

```
size  content
16    magic "PCRC-SIG/1" followed by six zero bytes
2     payload version, u16be, = 1
2     algorithm, u16be, = 1 (Ed25519)
...   lp(x) = u32be length then bytes, in this fixed order:
      lp(PROFILE), lp(RUN_ID), lp(BRANCH_ID),
      MANIFEST_FULL_DIGEST (32 raw bytes, no lp),
      TERMINAL_JOURNAL_HEAD (32 raw bytes, no lp),
      RECORD_COUNT (u64be, fixed), COMPLETION_STATUS (u32be, fixed),
      RESULT_DIGEST (32 raw bytes, no lp),
      lp(SIGNER_ROLE), lp(KEY_ID)
```

This is the packet's payload list (schema, profile, run, branch, manifest digest,
final head, role, algorithm, key ID) with Amendment 2's completion fields (record
count, completion status, result digest) bound in the same payload.

C1 addition: when the receipt carries TRUST_POLICY_DIGEST (0x0044), its 32 raw
bytes are appended to the payload after lp(KEY_ID), so the policy binding is
inside the signature. A receipt without the field produces exactly the P2
payload, byte for byte; the field's presence is what extends it.

## 3. Bundle layout and sidecar

A P2 bundle is a directory:

| File            | Content |
|-----------------|---------|
| `manifest.pcmf` | The run's P1 manifest, serialized, unchanged by P2 |
| `journal.chainfile` | The run's ratchet chain file, as written by the harness |
| `result.bin`    | The result artifact whose SHA-256 is RESULT_DIGEST (required by profile PCRC-BUNDLE/1) |
| `receipt.pcrc`  | The receipt record of Section 1 |
| `receipt.sig`   | The detached Ed25519 signature, exactly 64 raw bytes |

Publication discipline (packet): a bundle is staged, every write checked and
flushed, verified from disk, and only then published. An unsigned partial directory
is never committed evidence.

C1 (amendment C1-A02) adopts generation-directory publication as the standard
form, implemented by `pchie_bundle_publish_generation` (run_close.h) and used by
`pchie_receipt sign --bundle ROOT --generation ID`: the members are staged into
`<root>/.staging-<id>-<nonce>` by durable writes, the STAGED copy is verified
with the full verifier, every staged member is re-read and compared byte for
byte against its source, the staging directory is renamed to
`<root>/generations/<id>`, directory metadata is synchronized at each step, and
`<root>/CURRENT` records the published id. A generation id is published at most
once: a duplicate or conflicting publication under the same id is refused, and
the first generation stands. An interrupted publication leaves only an orphaned
staging directory, which is never resolvable as a completed generation;
`pchie_bundle_orphaned_staging` counts them. The bundle may carry one further
member, `source-diff.patch`, for dirty-tree runs (Section 4).

The C1 close protocol (run_close.h) ends a ratchet journal with exactly one
terminal commit record (kind 8, payload "PCLOSE/1"): the pre-close head and
length, the completion status, the manifest full digest, and the source-diff
digest (all-zero for a clean tree). The verifier checks the record against the
signed receipt and the bundle: status, manifest digest, and pre-close length
must agree, and a bundle carrying `source-diff.patch` must match the committed
digest, in both directions.

## 4. Keys and trust policy

Key discipline follows the original PCH's KEY-MANAGEMENT.md, adapted to Bolt:

- A signing key is a 32-byte Ed25519 seed. The key file (`<name>.key`) holds the
  seed as hex with the derived public key and key ID, is mode 0600, and lives
  **outside models and repositories**: `pchie_receipt keygen` refuses to write a
  secret key anywhere under a directory tree that contains a `.git` entry at or
  above the target path. Tests use throwaway keys in temp directories.
- **Key ID** = first 16 hex characters of SHA-256 over the raw 32-byte public key
  (the original's rule).
- Roles are distinct and authorized per key: `producer`, `engine`, `promotion`,
  `anchor`. A receipt's SIGNER_ROLE must equal the role the trust policy assigns
  to its key.
- **Trust policy** is a strict text format (`pchie-trust/1`): a `policy-id` line,
  one `key:` line per authorized key (id, role, public key hex, status
  active|revoked, optional validity window), and `require:` lines binding
  profiles to roles. Unknown lines, duplicate key IDs, and malformed fields are
  parse errors. Rotation is a new key line; the old key stays listed (active for
  its era, or revoked). Revocation is all-or-nothing per key: the sidecar
  timestamp is signer-chosen and cannot prove when a receipt was really signed,
  so no "valid before date X" semantics are claimed (the original's stated limit,
  carried over honestly).
- **Policy digest (C1, amendment C1-A04).** A policy identifier alone does not
  identify a policy: the same id can be reissued over different keys and rules.
  The digest-binding producer (`pchie_receipt_close_and_sign2`) computes a
  canonical digest of the parsed policy (framed "pchie-trust-digest/1": the
  policy id, then keys sorted by key id with role, public key, status, and
  validity window, then requirements sorted by profile) and binds it into the
  receipt as TRUST_POLICY_DIGEST, inside the signature. File formatting cannot
  change the digest; any semantic change does. The verifier recomputes the
  digest from the policy it was given and fails authorization when it differs
  from the bound value.
- **Policy versioning follows from the digest.** A receipt is verified against
  the policy version whose digest it binds. Rotation therefore archives prior
  policy versions, identified by their digests: a pre-rotation receipt is
  verified with its era's archived policy (historical verification), a
  post-rotation receipt with the current one, and handing the verifier the
  wrong version fails on the digest binding and says so. Revocation is judged
  under the policy the verifier is given: under the current policy a revoked
  signer's receipts fail authorization, which is the operator's present-tense
  judgment, distinct from the historical one.
- **Source diffs for dirty-tree runs (P2-PROV-DIRTYTREE).** When a run's
  manifest declares CODE_DIRTY, the run close protocol refuses to close unless
  the actual source diff is supplied; its SHA-256 is committed in the terminal
  close record and the diff is published as the bundle member
  `source-diff.patch`. A flag alone never reconstructs a run; the diff is the
  evidence. Supplying a diff for a clean-tree run is refused as inconsistent
  provenance.
- **Salt custody.** Salts for salted ratchet journals are held by the signing
  and verifying operator, outside models and outside repositories, and are
  passed by path or memory at sign and verify time only. A salt is never
  serialized into any bundle member (this schema carries no salt field by
  construction), never committed, and never stored next to the bundle it
  protects.

## 5. The verifier

`pchie_verify --bundle DIR --trust POLICY --require PROFILE --json`

Options: `--bundle DIR`, `--trust POLICY`, `--require PROFILE`, `--json`,
`--journal-salt-file FILE` (for salted ratchet journals), `--legacy` (opt-in:
a bundle without a receipt is checked as legacy input, labeled with its original
schema, authenticity UNVERIFIED, and is ineligible for signed claims).

Checks, reported as separate fields:

| Field | What it establishes |
|-------|---------------------|
| structure | Manifest and receipt parse strictly; sidecar present, exactly 64 bytes; journal file present and well-formed |
| completeness | Manifest complete under P1 rules; receipt carries every required field; the bundle carries every member the required profile demands |
| authorization | KEY_ID resolves in the trust policy; key status active; key role equals receipt role; the profile's required role matches; signing time inside the key's validity window |
| authenticity | Ed25519 signature verifies over the rebuilt payload; receipt's manifest digests equal the bundle manifest's recomputed digests |
| inner_chain_coverage | The journal's genesis head equals the manifest's JOURNAL_GENESIS_HEAD, and the journal contains the kind-255 manifest binding record carrying the manifest full digest |
| replay | The journal re-derives from its genesis to exactly the receipt's TERMINAL_JOURNAL_HEAD with exactly RECORD_COUNT records; first mismatching record reported |
| evaluation | RESULT_DIGEST equals the SHA-256 of the bundle's result artifact; COMPLETION_STATUS is a valid terminal value consistent with the journal's close |
| close record (C1, under replay/evaluation) | When the journal ends in a PCLOSE/1 terminal record: its status, manifest digest, and pre-close length agree with the receipt and the re-derived journal, and the bundle's `source-diff.patch` matches the committed diff digest in both directions |

A secret-dependent check that cannot be performed with what the verifier was
given (a salted journal and no `--journal-salt-file`) reports **UNVERIFIED**,
never PASS and never a guessed FAIL.

Exit codes (extending the P1 check-path conventions):

| Code | Meaning |
|------|---------|
| 0 | Every required check PASS |
| 2 | Invalid evidence (structure, authenticity, replay, or evaluation failure; also an UNVERIFIED verdict) |
| 3 | Untrusted identity (unknown key, revoked key, wrong role, outside validity window) |
| 4 | Incomplete evidence (missing bundle member, incomplete manifest or receipt) |
| 5 | Unsupported profile |
| 6 | Usage or verifier I/O error |

With `--json`, one JSON object is printed: bundle, profile, trust policy id,
verdict, the seven check fields, the first failed check, the first failed record
where a record is implicated, and the identifying digests. Without `--json`, the
same content prints as plain lines.

**Verification levels (C1, amendment C1-A03).** The seven checks establish four
different accomplishments, and the verifier reports them separately, in text and
in JSON, because they are not interchangeable:

| Level | Meaning | This tool's verdict |
|-------|---------|---------------------|
| Authenticity | An authorized signing key signed this receipt | PASS when authorization and authenticity both pass |
| Evidence integrity | The supplied artifacts match the signed record | PASS when structure, completeness, inner chain, replay, and evaluation all pass |
| Execution reproducibility | The experiment can be independently reconstructed and rerun | UNVERIFIED by construction: the verifier checks a record, it does not re-execute the experiment; an independent rerun under the manifest's declared configuration is a separate act |
| Scientific validity | The reported conclusions are supported by methodology and results | UNVERIFIED by construction: no signature or chain check can establish it; it is the evaluator's judgment |

A valid signature over a reported score does not prove the score was correctly
calculated, and replaying a journal's cryptographic chain is not replaying the
environment that produced it. The verifier also states, whenever it examines a
receipt, that SIGNED_UNIX_SECONDS is signer-provided and is not independently
verified chronological evidence; the validity-window authorization check trusts
the signer's value, and the output says so rather than letting the check imply
more than it establishes.

## 6. What this schema does not do

- C1 wires the close protocol into the harness as a library (run_close.h) and
  into the receipt producer tool (generation publication). It does not
  transplant the pet-session or hemispheres journals onto ratchet chainfiles:
  those journals are not ratchet chains today, receipts refuse non-ratchet
  journals by design, and unifying them is E1 work in the packet's delivery
  map. The generate call site's manifest emission (P1) is likewise unchanged.
- It does not change the anchor, the manifest format, or any chain format.
- A CLEAN receipt over a journal whose chain mode is FNV or "none" is not
  issuable under this schema's producer: the producer refuses to sign a
  completion over a non-evidence journal. Diagnostic runs stay unsigned, as P1
  established.

## 7. Relationship to the anchor (C1-A05 reconciliation)

The P2 report's inheritance section said the receipt machinery "signs over the
anchor's tree heads." Measured against the implementation, that statement was
wrong, and C1 corrects it here rather than adding a field to make it true:

- The receipt signs the run journal's TERMINAL_JOURNAL_HEAD: the head of the
  run's own ratchet chain. No PCRC/1 field names an anchor tree head, and none
  is added. A receipt cannot bind the tree head of an anchor log entry that
  only exists after the receipt is emitted (the binding would be
  self-referential), and binding a prior STH would conflate the two layers.
- The anchor is a separate system with a separate job: it commits to
  published records. An anchor record for a run carries that run's
  `chain_head_sha256`, which is the same journal head value the receipt
  signed. The two systems therefore bind the same journal head independently,
  from opposite sides: the Ed25519 receipt authenticates the individual
  completed experiment, the hash-based transparency anchor commits to the
  published record of it, and a scientific evaluator establishes performance.
  The three complement one another; none substitutes for another.
- The intended direction is anchor-commits-to-receipt, as the packet's P2 text
  already had it: a later anchor leaf may commit the closed receipt and
  sidecar digests, with its inclusion proof kept external to the receipt.

## 8. C1-R addendum (Gizmo's C1 review refinements)

- **Source capture member (C1-R01).** A bundle may carry one further member,
  `source-capture.bin`: the PCSC/1 source-capture archive the run's manifest
  commits to in SOURCE_CAPTURE_SHA256 (see the Run Manifest Schema). Publication
  stages and re-read-compares it like every other member; the verifier checks it
  in both directions against the manifest field and verifies the archive's
  internal consistency under evaluation.
- **Historical trust vs current authorization (C1-R03).** `pchie_verify` gains
  `--current-trust POLICY` (library: `pchie_verify_bundle2`). `--trust` remains
  the ARCHIVED policy the receipt was signed under; historical verification,
  including the trust-policy digest binding, runs against it and is reported as
  `historical_authorization`. When a current policy is supplied, present-day
  authorization is judged under it alone (key presence, revocation, role, and
  the validity window at signing time; never the digest binding, which names
  the archived policy by design) and is reported as `current_authorization`. A
  failure of the current check fails the verdict with exit code 3: an archived
  policy cannot restore authorization a current policy has withdrawn. For the
  certified research profile (manifest PROFILE "KEEN-COMPAT-1", which the
  verifier accepts as a required profile alongside PCRC-BUNDLE/1), the
  trust-policy digest binding is mandatory: a receipt without it fails
  authorization however valid its signature. Legacy receipts under other
  profiles keep the legacy path.
- **Exact receipt binding at the anchor (C1-R05).** The anchor record gains a
  v3 canonical form realizing the direction Section 7 intended: when a record
  carries `receipt_sha256` and/or `receipt_sig_sha256` (the SHA-256 of the
  published bundle's receipt.pcrc and receipt.sig), the leaf commits to those
  digests in addition to the journal head, so two receipts sharing a journal
  head but differing in any field produce distinct leaves. The inclusion proof
  remains external, and nothing in the receipt names the anchor, so there is
  no circular dependency. v1 and v2 records are byte-unchanged. The anchor CLI
  emits v3 records with `emit --receipt FILE --receipt-sig FILE`.
- **Publication recovery (C1-R06).** `pchie_bundle_resolve_current` validates
  CURRENT (well-formed id, generation present on disk), and
  `pchie_bundle_adopt_generation` is the recovery path for a complete
  generation that reached disk but never became the incumbent: it refuses
  unless the generation verifies PASS, and it never displaces a generation
  that CURRENT already names and that verifies PASS. An incomplete generation
  can never be adopted, so it can never become the incumbent through recovery.
