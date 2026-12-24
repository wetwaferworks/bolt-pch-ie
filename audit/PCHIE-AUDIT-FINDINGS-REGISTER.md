# PCHIE Audit Findings Register

**Project:** PCHIE (bolt-pch-ie), Wet Wafer Works
**Directive:** G.I.Z.M.O. Research and Engineering Directive, PCHIE Comprehensive Source Code Audit and Benchmark Readiness (2026-12-24)
**Reviewed commit:** 3b5524757472c35efa4b4f60a83ed4793d97058d
**Register opened:** 2026-12-24, Phases 1 and 2 only. No finding in this register is remediated under Phases 1 and 2; remediation is Phase 4 and requires JD's separate authorization.

Credit: Elfie, Grok Bot, Gizmo.

## How to read this register

Classifications per the directive: Critical (potential authorization, evidence-integrity or severe memory-safety failure), High (confirmed correctness, determinism or concurrency defect), Medium (bounded functional or robustness defect), Low (maintainability or defensive-programming concern), Informational (observation or improvement proposal).

Status: Confirmed means the defect or state was verified by reading the code or by a reproduced result. Suspected means a lead (tool output, pattern match, or partial reading) that has not been verified. Tool output alone never makes a finding Confirmed.

Precision standard (JD, 2026-12-24, relayed to every crew): be very precise and very detail oriented. Sloppy or approximate findings are not acceptable. Every claim carries its file, line, and evidence.

IDs: JD-Fn are JD's own Christmas-audit findings (2026-12-24), seeded by the registrar from the audit record. Lettered IDs (A-001, B-001, ...) belong to the Phase 2 workstream crews. Where a crew verifies or expands a JD seed, the crew finding cross-references the seed and the seed's status line is updated here.

## Seeded findings: JD's Christmas audit, 2026-12-24

Source of record: JD's hands-on audit of bolt-pch-ie on 2026-12-24 (GitHub and Notepad++ on the workstation, his own hand-reformatted examples), recorded in the consortium daily record for 2026-12-24. Locations below are as recorded there; Crew F verifies exact line numbers at the reviewed commit 3b55247, and Crew B verifies the err finding (JD-F3) and the ncm.c items in depth.

### JD-F1: Unnamed minimum capacity 64, three sites, three structures

- **Classification:** Low
- **Status:** Confirmed (verified in the audit record)
- **Locations:** src/core/chain.c, `size_t cap = b->cap ? b->cap : 64;` in pchie_bytes_put; src/anchor/anchor_recovery.c, twice, `2 * cap_sizes : 64`; src/harness/glimmer_process.c, `l->cap ? l->cap * 2 : 64`
- **Affected behavior:** The initial and minimum capacity floor (64) before doubling is a bare literal, defined nowhere. The three sites serve different structures, so whether the floor should be one shared constant or per-structure constants is an open scope question, JD's to settle at remediation time.
- **Proposed correction:** Introduce a named minimum capacity constant (or constants) in the appropriate header(s).
- **Acceptance test:** The literal no longer appears at the sites; behavior identical on the existing test battery.

### JD-F2: pchie_ncm_bind is a validation wall

- **Classification:** Low
- **Status:** Confirmed (counts verified in the audit record: 51 lines, 15 `return false` exits; Crew F re-verifies at 3b55247)
- **Location:** src/core/ncm.c, pchie_ncm_bind
- **Affected behavior:** Roughly the first half of the function is validation guards (span length, NaN score, negative tokens, concept id range, head checks, precondition, id collisions) fused with the binding action in one block. Readability and reviewability suffer; JD's words: "just big block meh."
- **Proposed correction:** Decompose into a validation stage and a binding stage (JD's own hand-restructured version demonstrates the target shape).
- **Acceptance test:** Same acceptance and rejection behavior on every guard, demonstrated by tests over each guard case.

### JD-F3: pchie_ncm_bind writes through err unconditionally

- **Classification:** Medium
- **Status:** Confirmed (verified in the audit record; Crew B re-verifies and censuses the pattern tree-wide)
- **Location:** src/core/ncm.c, pchie_ncm_bind, first statement `*err = "";`
- **Affected behavior:** A caller passing NULL for err crashes (JD's note: "possible 0xc0000005"). The function has no in-tree callers today (declaration only, include/pchie_c/ncm.h:62 in the audit record), which bounds the exposure to future callers. Elsewhere the codebase guards with `if (err) *err = ...` (for example src/core/receipt.c), so the unguarded write breaks the house's own safer habit. Confirmed defect, latent exposure: that combination is why this is Medium and not High.
- **Proposed correction:** Guard the write the way the rest of the codebase does, and audit every err-taking function for the same pattern (Crew B's census).
- **Acceptance test:** A fixture calling the function with err = NULL completes without a crash and returns the same result as with a valid err pointer.

### JD-F4: Error strings as literals in .c files; JD's header-constants rule

- **Classification:** Low
- **Status:** Confirmed (state verified in the audit record; extent measured by Crew B)
- **Location:** Seeded from src/core/ncm.c; applies tree-wide as a rule
- **Affected behavior:** Diagnostic string constants are written as literals inside .c code. JD's settled rule (2026-12-24, confirmed by JD as a rule): string constants are #define symbolic constants with ALL-UPPERCASE names, declared in the headers, NOT static const (a static const becomes a named object in the compiled binary's data section; a define is resolved by the compiler with no per-translation-unit object). The rule also serves readability for humans and crews and cuts error rates.
- **Proposed correction:** Move string constants into headers as #define constants per the rule, starting with ncm.c.
- **Acceptance test:** No diagnostic string literals remain in the remediated files; binary behavior unchanged.

### JD-F5: Magic number 48 in ncm.c

- **Classification:** Low
- **Status:** Confirmed
- **Location:** src/core/ncm.c, `char tname[48]`
- **Affected behavior:** The 48 is unnamed; its required size is not derivable at the call site.
- **Proposed correction:** Named constant in the header.
- **Acceptance test:** Constant in place; buffer behavior unchanged.

### JD-F6: Magic number 16 in ncm.c

- **Classification:** Low
- **Status:** Confirmed
- **Location:** src/core/ncm.c, `char idbuf[16]`
- **Affected behavior:** The 16 is unnamed. JD's suggested name: MAX_ID_BUF.
- **Proposed correction:** Named constant in the header.
- **Acceptance test:** Constant in place; buffer behavior unchanged.

### JD-F7: Unexplained + 5 in ncm.c length computation

- **Classification:** Low
- **Status:** Confirmed (question answered in the audit record)
- **Location:** src/core/ncm.c, `size_t ml = strlen(nm) + 5;`
- **Affected behavior:** The 5 is the length of the prefix "ncm:" (4 chars) plus the NUL terminator. As a bare literal it can silently drift from the snprintf format that uses it.
- **Proposed correction:** `sizeof("ncm:")`, which cannot drift from the literal it measures.
- **Acceptance test:** Computed lengths identical for all inputs; the literal 5 gone.

### JD-F8: Struct declared bare, then memset, in ncm.c

- **Classification:** Low
- **Status:** Confirmed
- **Location:** src/core/ncm.c, `pchie_htn_method_desc md;` followed by `memset(&md, 0, sizeof md);`
- **Affected behavior:** JD's rule: a struct is initialized at declaration (`= {0}` or a full declared initializer), never declared bare and then memset. The memset form is equivalent here but contradicts the house rule and costs a call.
- **Proposed correction:** Initialize at declaration. Crew F samples the tree for the declare-then-memset pattern's frequency.
- **Acceptance test:** Pattern gone from remediated files; behavior unchanged.
- **Formalization (JD, 2026-12-24):** this instance is the seed of a formal tree-wide rule, stated in full under Standing rules below. Crew F owns the rule for the audit and is conducting a full census: every declare-then-memset instance in the first-party tree enters this register as a rule violation lead with exact locations. Crews A, B, and E (and Wave 2 crews C, D, G) also report every instance in their territories.

### JD-F9: Struct definitions not one field per line (htn.h)

- **Classification:** Low
- **Status:** Confirmed (verified in the audit record; Crew F re-verifies exact lines at 3b55247 and samples other headers)
- **Location:** include/pchie_c/htn.h, pchie_htn_method_desc (fields share lines: `const uint32_t *subtasks; size_t n_subtasks;` on one line, three fields on the next)
- **Affected behavior:** The neighboring pchie_htn_method struct in the same header keeps one field per line, so the file disagrees with itself. JD's rule: one field per line in definitions, as in initializers.
- **Proposed correction:** One field per line in struct definitions tree-wide.
- **Acceptance test:** Definitions conform; the format configuration or a check enforces it where expressible.

## Standing rules from JD's audit (context for Phase 4, not findings)

- Function naming: the lowercase module tag stays lowercase, the verb after it is capitalized (pchie_BytesPut, pchie_NCM_Bind). Existing names predate the rule; renaming is a Phase 4 question for JD, not an audit finding.
- String constants: #define, ALL-UPPERCASE, in headers (see JD-F4).
- Structs initialized at declaration (see JD-F8); one field per line in definitions and initializers (see JD-F9).
- **The declare-then-memset rule, formalized by JD on 2026-12-24 (workstream F owns it in this audit; all crews apply it when they encounter it):** struct initializations must NOT use memset right after the struct is declared. A struct is initialized at its declaration... either zero-initialized (= {0}) or with each field set individually to the values needed. Every declare-then-memset instance found during Phase 2 inspection goes into this register as a rule violation lead with exact locations. This formalizes the rule JD first stated in his own hand-annotation on pchie_ncm_bind during his Christmas audit (seed instance: JD-F8).
- **Reference exemplar for the rule (JD, 2026-12-24, from his own hand-restructured pchie_NCM_Bind; entered verbatim; this is the standard workstream F measures against):**

```c
pchie_htn_task_desc td =
{
	tid,
	tname,
	true,
	NULL,
	0,
	NULL,
	0
}; // all structure inits should be declared like a structure is.
```

  JD's annotation is the rule's caption: "all structure inits should be declared like a structure is." The initializer is written expanded, one field per line, in declaration order, mirroring the struct definition's own shape. Combined with the rule above: initialized at declaration (= {0} or field by field with needed values), never declare-then-memset.
- Single-statement guards ride on the if's line; a function call as an if body gets its own line (the second half is a written convention the formatter cannot express).

## Reserved

- The 2026-12-24 cross-machine training parity failure (PARITY GATE: FAIL) is preserved as a historical determinism finding. Crew C enters it in the determinism section of this register as its first item, with the quantification from the parity gate report (checkpoint hashes differ; first divergence at dream 1, weight_delta_l2 relative difference about 8e-08; trajectories and scores identical). It is not remediated, reclassified, or softened by this audit.
- The standing test limitations WF-06 (visnav extract step BLOCKED on this bench) and the mj_hemi gates (NOT RUN on this bench) are recorded in PCHIE-SOURCE-AUDIT-REPORT.md and are not findings against the code.

## Crew findings

(Appended as the Phase 2 workstream crews report: A memory safety, B API contracts, C determinism, D concurrency, E verification and authorization, F style and maintainability, G performance.)

Credit: Elfie, Grok Bot, Gizmo.
