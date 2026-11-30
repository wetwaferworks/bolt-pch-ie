# Port notes

Working notes from the C11 port of Bolt PCHIE. They were written while the port lived
under `c/`; since the move to the repository root, the paths in these notes are root-relative.

- [REPORT.md](REPORT.md): the full port report, section by section, with parity evidence
- [FINAL.md](FINAL.md): the short summary
- [PORT_MAP.md](PORT_MAP.md): every C++ test and tool, ported, not ported (with a reason) or deferred
- [PORT_PLAN.md](PORT_PLAN.md): the plan the port followed
- [locks-and-backends.md](locks-and-backends.md): the no-mutex design and the CUDA boundary
- [LEDGER.md](LEDGER.md): the running ledger of rulings and checkpoints
- [CHANGELOG-pcmath.md](CHANGELOG-pcmath.md): the deterministic math changes
- [WORKSTATION_RUNS.md](WORKSTATION_RUNS.md): prepared (not executed) Windows runs
- [workstation-sync.md](workstation-sync.md): how the port was synced to the workstation tree
