# PCHIE Memory Safety Report

First pass, Phase 2. Prepared by Crew A (Memory Safety and Computational Correctness); assembled onto the audit branch by the coordinator without substantive edits.

Prepared by Crew A (Memory Safety and Computational Correctness), Phase 2 independent inspection, under the PCHIE Comprehensive Source Code Audit directive (Gizmo, 2026-12-24), authorized by JD on 2026-12-24.

Reviewed source: ~/workspace/pch-audit/work/bolt-audit at commit 3b55247 (JD Style format baseline). The audit tree HEAD is 43efaf1; git diff 3b55247..HEAD touches exactly one file, audit/PCHIE-SOURCE-AUDIT-REPORT.md (the Phase 1 inventory), and no source, so all findings cite the 3b55247 source. Compiler: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1). Disk headroom at start: 130 GB free; the 10 GB stop threshold was never approached.

This report covers Workstream A only. The full finding texts, with proposed corrections and acceptance tests, are in PCHIE-AUDIT-FINDINGS-REGISTER.md (findings A-001 to A-012). Nothing in the audit tree was modified; all builds ran on a scratch copy at ~/workspace/pch-audit/work/build-A. No remediation was performed or attempted.

## Summary, most serious first

The territory is defensively written to an unusual standard: the two GGUF readers, the MiniJson parser, the source-capture verifier and the NEML journal parser all bound-check counts, lengths and offsets against file size before allocating, check allocation results, and clean up on error paths. The baseline build is warning-free and 57 of the 58 core tests pass clean under AddressSanitizer and UndefinedBehaviorSanitizer (the 58th, test_anchor_recovery, did not complete under ASan within 600 s; see the tool pass table). The defects found are concentrated in one area: the older KV and variation-tree code in src/runtime/kv_pool.c and src/core/spine.c, where several public functions index arrays with values they do not validate, in contrast to the same files' own checked paths.

1. A-001 (High, Confirmed): the KV write path (pchie_kv_k_write / pchie_kv_v_write, src/runtime/kv_pool.c:296-309) never checks layer against the pool's layer count, although the read path in the same file does (line 313) and the header promises that contract for reads. Reproduced under ASan: writing through the pointer returned for layer 7 of a 2-layer, 1-page pool is a heap-buffer-overflow write 2560 bytes past the 1024-byte arena.
2. A-002 (Medium, Confirmed): pchie_kv_page_checksum (src/runtime/kv_pool.c:338-348) indexes the arena with an unchecked page id; page = -1 segfaults under ASan at line 346.
3. A-003 (Medium, Confirmed): pchie_kv_page_of (src/runtime/kv_pool.c:295) reads the page table with no bound check; on an empty table UBSan reports a load of a null pointer at line 295.
4. A-004 (Medium, Confirmed): pchie_kv_cow_clone (src/core/spine.c:273-290) increments reference counts for caller-supplied block ids with no range check, and does not roll the increments back if the table copy then fails, leaking references permanently.
5. A-005 (Medium, Confirmed): pchie_kv_cow_release (src/core/spine.c:328-338) indexes ref_count with an unchecked block id.
6. A-006 (Medium, Confirmed): pchie_vtree_append_child (src/core/spine.c:206-232) indexes the node array with an unchecked parent id.
7. A-007 (Medium, Suspected): pchie_puct_priors_from_logits (src/core/search.c:168-199) does not validate its temperature or logits; temp = 0 or a NaN logit puts NaN into a float-to-uint32 conversion at line 196, which is undefined behavior. Trigger depends on caller inputs.
8. A-008 (Low, Confirmed): a family of public functions (chain bytebuf string puts, pchie_is_ratchet_generation, pchie_chain_verify, GGUF find functions, mj_get) dereference string arguments with no NULL guard, where sibling functions in the same files do guard.
9. A-009 (Low, Suspected): pchie_g4_tok_load failure exits after allocation leave tokenizer allocations in place; cleanup is deferred to the caller.
10. A-010 (Low, Suspected): mj_quote's malloc size (len * 6 + 3, src/core/minijson.c:659-663) can overflow for caller-supplied len near SIZE_MAX; no reachable in-tree input was established.
11. A-011 (Low, Suspected): pchie_kv_pool_init's free-list fill truncates max_pages through an int32_t cast (src/runtime/kv_pool.c:28-29); requires max_pages > INT32_MAX.
12. A-012 (Informational, Confirmed): declare-then-memset rule leads for JD's struct initialization rule (exemplar: his hand-restructured pchie_NCM_Bind in the findings register): 32 direct declare-then-memset sites and 40 verified declare-then-init-call sites (callee memsets the struct) inside Crew A territory, each listed with exact declaration and memset/init lines in the findings file. These feed Crew F's tree-wide census. No behavioral defect is claimed for any of them.

Counts: 12 findings. By classification: Critical 0, High 1, Medium 6 (A-002 to A-007), Low 4 (A-008 to A-011), Informational 1 (A-012, carrying 72 located rule-violation sites). By status: Confirmed 8 (A-001, A-002, A-003, A-004, A-005, A-006, A-008, A-012), Suspected 4 (A-007, A-009, A-010, A-011).

## Scope

Implementation files in: src/core/ (16 files), src/runtime/ (10 files), src/ternary/ (7 files), src/ternary_core/ (5 files), src/neml/ (2 files), src/maze/ (5 files); 45 .c files, 25,255 lines total across those directories as counted by wc -l at the start of the audit. Headers in include/pchie_c/ were read only as needed to establish contracts (notably kv_pool.h for A-001 and g4_kernels.h for A-007). chain.c was audited in full as instructed; the unnamed minimum capacity 64 idiom JD already found there was not duplicated (it is visible at src/core/chain.c:30, `size_t cap = b->cap ? b->cap : 64;`, seeded separately by JD).

Not in scope for Crew A and not audited here: API contract wording (Crew B), determinism (Crew C), concurrency design (Crew D; thread_pool.c and join.c were read for memory safety only), verification and authorization logic (Crew E), style beyond the one rule in A-012 (Crew F), performance (Crew G). Two one-line outside-territory notes are recorded at the end of the findings file.

## Method

1. Manual inspection of the territory against the Workstream A list: null dereferences, uninitialized memory, out-of-bounds access, buffer overflow and truncation, integer overflow and underflow, signed/unsigned conversion errors, undefined and implementation-defined behavior, allocation failure handling, leaks, double free, use-after-free, invalid floating-point values, unchecked return values, incomplete error-path cleanup. Files read in full include chain.c, gguf.c, minijson.c, kv_pool.c, thread_pool.c, spine.c, source_capture.c, pchie_gguf_reader.c, g4_tokenizer.c, gate.c; the remaining files were inspected through targeted reads of allocation, parsing, indexing and arithmetic sites, plus pattern scans (unsafe string functions: none found in territory; unchecked fread/fseek sites: all check ferror or counts).
2. Tool passes on the scratch copy (details below). Every tool lead was read back against the code before being classed; leads that did not survive reading are dispositioned in the findings file under "Tool leads examined and dispositioned as not defects" (four -fanalyzer leak warnings and one null-argument warning, all false positives, and one -O1-only format-truncation warning, false positive in context).
3. Runtime reproducers for the three kv_pool findings, compiled against the ASan library build on the scratch copy and run under ASan/UBSan; outputs quoted in the findings file.

## Tool passes

| Pass | Configuration | Result |
|---|---|---|
| (a) Baseline build | Project Makefile on the scratch copy, `make -j2 MJ_HEMI=none`, gcc 13.3, -std=c11 -Wall -Wextra -Werror -O2 | PASS. Exit 0, zero warnings, full build (library, tools, all tests) completed. |
| (b) Extra diagnostics | Per-file compile of all 45 territory .c files with -fanalyzer plus -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -Wdouble-promotion -Wcast-qual -Wundef -Wstrict-prototypes (not -Werror, so every diagnostic is visible) | COMPLETED. 110 warnings total: 72 -Wsign-conversion, 24 -Wconversion, 8 -Wcast-qual, 1 -Wfloat-conversion, 4 -Wanalyzer-malloc-leak, 1 -Wanalyzer-null-argument. All five analyzer warnings were verified as false positives by reading (see findings file). The conversion warnings concentrate in src/runtime/g4_model.c indexing over loader-validated dimensions; no confirmed defect was derived from them. |
| (c) ASan+UBSan core tests | Second build on the scratch copy (BUILD=build-asan) with -fsanitize=address,undefined -fno-sanitize-recover=all -O1 -g added and the project's other flags kept; one accommodation: -Wno-error=format-truncation, because at -O1 gcc emits a format-truncation error for src/core/receipt.c:1032 that the -O2 baseline does not emit and that is a false positive in context (findings file). All 58 CORE_TESTS binaries built, then each run with a 120 s timeout | PASS for 57 of 58, each exit 0 with no sanitizer report in any log. Two tests exceeded the first 120 s timeout (exit 124 from timeout, no sanitizer output): test_research PASSED on rerun with a 600 s timeout (its own summary: 113 passed, 0 failed; the baseline build also passes it, exit 0). test_anchor_recovery did NOT complete under ASan even at 600 s: it progressed to CASE 10 with every emitted line a PASS and no sanitizer report, and was killed by the timeout. For calibration, the baseline (unsanitized) build of test_anchor_recovery also exceeds 120 s and likewise reached CASE 10 with all PASS lines; it is a long-running child-process test, and its sanitizer completion is recorded as NOT RUN to completion, not as a pass and not as a failure. |
| (d) Targeted reproducers | Three small programs against the ASan library build exercising A-001, A-002, A-003 | All three defects reproduced (ASan heap-buffer-overflow write; ASan SEGV read; UBSan null-pointer load). Quoted in the findings file. |

Blocked or not run, kept distinct per the directive:

- Clang static analyzer (scan-build / --analyze): NOT RUN. The directive lists it as "where supported"; the gcc -fanalyzer pass covered the static-analysis role for this crew and no clang analyzer run was attempted. Recorded as NOT RUN, not as a pass.
- ThreadSanitizer: NOT RUN by Crew A; concurrency is Crew D's workstream.
- Fuzz testing of parsers: NOT RUN as a separate campaign. The tree's own fuzz-smoke targets are part of the baseline `make test` battery, which Crew A did not run end-to-end (it includes model and hemi stages outside this territory and gated on MJ_HEMI); the MiniJson and GGUF parsers were instead read in full and exercised by test_minijson_limits and test_gguf_types under ASan/UBSan in pass (c), both PASS. Recorded honestly as: fuzz campaign NOT RUN; parser test coverage under sanitizers PASS.
- Full `make test`: NOT RUN (see above). The baseline build in pass (a) built every test binary; only the CORE_TESTS set was executed, under sanitizers, in pass (c).

## What was verified clean (evidence, not assurance)

- src/runtime/gguf.c and src/ternary/pchie_gguf_reader.c (two independent GGUF readers): header counts, string lengths, array counts, tensor shapes, offsets and extents are all checked against file size before allocation; multiplication overflow is checked (mul_ok / ternary_multiply_overflows); alignment is range-checked and required to be a power of two; NaN alignment is rejected by the range test before any cast. No finding.
- src/core/minijson.c: explicit limits object with clamping, a memory ceiling charged before allocation, depth/value/item ceilings, surrogate validation, and a number parser that refuses infinities and nonzero-mantissa underflow. One Low suspected size-overflow in the separate mj_quote helper (A-010).
- src/core/chain.c: the bytebuf growth path checks the size_t addition before growing and doubles with an overflow guard; the payload-length refusal for the 32-bit record header is explicit; HKDF expand enforces its 255-block maximum. Findings here are limited to the NULL-guard family (A-008) and the A-012 census sites.
- src/core/source_capture.c: the archive verifier re-checks every entry's bounds and content hash and refuses trailing bytes; read_whole checks ferror and the size cap.
- Allocation-failure handling is consistent across the territory: malloc/calloc/realloc results are checked at essentially every site inspected; the exceptions found are the missing-validation issues in A-004/A-005/A-006, not unchecked allocations.

## Limitations of this audit

- Manual inspection was full-file for the ten files listed under Method and targeted for the rest; a defect class that only appears in an unread region of a targeted file could be missed. The -fanalyzer pass and the sanitizer test run are the compensating controls, and both were clean apart from the dispositioned false positives.
- The A-012b init-call census used a 4-line declaration-to-call window and bare single-variable declarations; its count of 40 is a verified lower bound for that pattern, stated as such in the findings file.
- In-tree reachability was not established for A-004 to A-007 and A-010/A-011; they are defects of the public functions as written, confirmed or suspected as marked, and their practical severity depends on callers outside this territory.

Credit: Elfie, Grok Bot, Gizmo.
