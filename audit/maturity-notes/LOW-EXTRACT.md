# LOW-EXTRACT: core-test used the visnav extractor without declaring it

- **Finding:** LOW-EXTRACT (Gizmo's independent Christmas audit of main at 6cabb2c), Low.
- **Defect:** The core-test Makefile target runs a visnav extract step invoking the extractor executable ($(BUILD)/pchie_visnav_extract) without declaring it as a prerequisite, so on a fresh tree the step could fail for a missing binary instead of the real reason: the src-orig C++ source (WF-06) is absent and remains BLOCKED, out of scope for this round.
- **Fix commit:** f60ecb8 "LOW-EXTRACT: declare the visnav extractor as a core-test prerequisite" (Makefile only).
- **Mechanism:** dependency declaration only. $(BUILD)/pchie_visnav_extract$(EXE) is now a prerequisite of core-test. The extract step's logic is untouched, and the step is NOT claimed to pass: its real blocker (the absent WF-06 source) stands.
- **Crew evidence:** on a fresh build directory (`make BUILD=build-fresh core-test`), the extractor was compiled and linked as a declared prerequisite before the recipe ran; every core-test step ahead of the extract step passed (the core test binaries, ternary measure, research tool, plug server, neml CLI checks); and the extract step then failed honestly with the extractor itself reporting `cannot read src-orig/vision/pchie_lk_visnav.cpp` (make Error 1). The failure now names the missing WF-06 source, not a missing binary.
- **Status:** FIXED (dependency declaration) on branch maturity/make, commit f60ecb8. The extract step itself remains BLOCKED on WF-06, as before.
