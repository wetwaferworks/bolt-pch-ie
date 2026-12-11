# Crew BM anchor-concurrency investigation harness (2026-12-11, GZ-09 / B15)

Investigation tooling only; NOT part of the core-test suite and not wired into
any Makefile target. Build against the in-tree library, e.g.:

  gcc -Iinclude -Isrc/ternary -std=c11 -O2 anchor_conc_sign.c build/libpchie_c.a -lm -lpthread -o anchor_conc_sign

- anchor_conc_sign.c  concurrent sign_persist stress with per-message tries,
                      error strings, durations, and invariant checks.
- anchor_lock_hold.c  acquires a claim lock via the library primitive and
                      holds it (crash-injection victim).
- anchor_log_check.c  verifies record count, run-id uniqueness, prev-anchor
                      linkage, and STH coverage of a log directory.
- emit_stress.sh      concurrent CLI emit stress with per-process output
                      capture (the verifier test shares one .out path per PID).

Findings: see the Crew BM report (workspace bench-tmp/disp-bm-2026-12-11/REPORT.md).
