# TheWorkstation sync - as run 2026-11-29 (JD approved; every command was an approval card)

Facts from JD's look-only check: D:\scratch\pchie-c was a plain copied tree (409 files, Nov 21), not a git repo.
Consortium main = C:\Users\jdwetwork\.aaa.www.inc\bolt-pch-ie, main, HEAD 7227c05 (Nov 19). That stays the parity
reference. bolt-pch-ie-public and -release are ignored.
Every command ran in the foreground of the machine's own PowerShell (not wrapped), with
`PriorityClass = BelowNormal; ProcessorAffinity = 3`. No windows, no detached processes.

## Layout (why nothing collides)
- Upstream 7227c05 is checked out at the repo root exactly as-is: 523 files, LF bytes (`core.autocrlf=false`
  only for read-tree, checkout-index and the commit; global config untouched).
- The whole port lives under `c/`:
  - code
  - `c/notes/` (ledger, report, plans)
  - `c/parity/` (the repo file list and the MiniJson C++ parity check, which is not built)
  - `c/accel/` later (CUDA)
- Upstream has no `c/`. A collision check (every upstream path vs the disk) ran before checkout and found 0.
- Build outputs (`c/build*/`) are already ignored by upstream's .gitignore (`build/`, `build-*/`).
- The Nov 21 root files (stale LEDGER/REPORT/PORT_PLAN/WORKSTATION_RUNS/CHANGELOG-pcmath, parity\repo-files.txt,
  probe\, wsl/baseline logs) were moved, not deleted, into `nov21-leftovers\`. That folder is excluded locally in
  `.git\info\exclude`, not in a committed file.
- On the box, the same layout: /workspace/scratch/pchie-c/c/notes. The old root names are symlinks.

## Commands run
1. Look-only (JD, before this phase): file manifest with SHA-256, git version and config, Desktop path,
   `git ls-remote <cons> refs/heads/main`, WSL gcc.
2. CopyFromBox `pchie-sync-1129.tar` (sha256 b5c7b187...27e2) and `sync-expected.sha256` (7bcd56a2...ec25) to
   C:\Users\jdwetwork.
3. One script (stops at the first surprise):
   - Check both SHAs and that `.git` is absent.
   - Move the root leftovers to `nov21-leftovers\`.
   - `tar.exe -xf` the tarball.
   - Check all 216 port files against the box: 0 mismatched, 0 extra.
   - `git init -b main`, then `git fetch --no-tags <cons> main:refs/remotes/consortium/main` (no remote added),
     then check it is 7227c059cb62c204b72475ff73316a136efc2161.
   - `git update-ref refs/heads/main 7227c05...`
   - Collision check: 0.
   - `git -c core.autocrlf=false read-tree main` and `checkout-index -a`.
   - Exclude `nov21-leftovers`, then `git switch -c c-port`.
   - Status showed only `?? c/`. No remotes.
4. WSL `make test` + thread gate: **interrupted by the user after ~4 s; not retried.**
5. One script:
   - Copy and check the final notes.
   - `git add c`; check the staged count is 216.
   - One commit on c-port, "Start pure C port of the harness".
   - Desktop folder "PCHIE Pure C Port" and the 4 copies.

Nothing pushed. No remote. No default changed (global git config, the default branch and the Desktop location are untouched).
The consortium repo was only read by `git fetch` / `git ls-remote`. One caveat is in REPORT section 13: a
`git -C <cons> status` check ran, and that command can refresh the consortium's .git\index stat cache.
