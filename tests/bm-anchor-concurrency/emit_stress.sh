#!/bin/bash
# Crew BM investigation driver: concurrent emit stress against the real CLI.
# Mirrors the verifier's emit protocol (retry only on "anchor busy", 2000 tries,
# 10 ms) BUT each process captures output in its OWN file (the verifier test's
# per-pid .out path is shared by all its threads; here it is per-process).
# Usage: emit_stress.sh <exe> <workdir> <procs> <per>
set -u
EXE="$1"; W="$2"; PROCS="$3"; PER="$4"
rm -rf "$W"; mkdir -p "$W"
LC_DIR="$W/log"
"$EXE" init "$LC_DIR" test-log-concurrent > "$W/init.out" 2>&1 || { echo "INIT FAILED"; cat "$W/init.out"; exit 2; }
WHEX=$(python3 -c "import hashlib;print(hashlib.sha256(b'throwaway test weights').hexdigest())")
EMIT="2026-11-13T06:00:00Z"
HEAD=$(python3 -c "import hashlib;print(hashlib.sha256(b'run-x').hexdigest())")

run_one() { # proc_idx run_id -> rc; echoes tries used
  local p="$1" id="$2"
  local out="$W/out-$p-$id.txt"
  local tries=0 rc=1
  while [ $tries -lt 2000 ]; do
    tries=$((tries+1))
    "$EXE" emit "$LC_DIR" --run-id "$id" --label Scratch --weights "$WHEX" \
      --chain-head "$HEAD" --chain-length 1 --emitted "$EMIT" > "$out" 2>&1
    rc=$?
    if [ $rc -eq 0 ]; then echo "$tries"; return 0; fi
    if ! grep -q "anchor busy" "$out"; then echo "$tries"; return $rc; fi
    sleep 0.01
  done
  echo "$tries"; return 3
}

worker() {
  local p="$1" ok=0 fails=""
  for i in $(seq 0 $((PER-1))); do
    local t rc
    t=$(run_one "$p" "run-s-$p-$i"); rc=$?
    if [ $rc -eq 0 ]; then ok=$((ok+1)); else fails="$fails run-s-$p-$i(rc=$rc,tries=$t)"; fi
  done
  if [ "$p" -lt 2 ]; then
    local t rc
    t=$(run_one "$p" "run-s-same"); rc=$?
    if [ $rc -eq 0 ]; then echo "DUP-WIN proc=$p tries=$t" >> "$W/dup.log"
    else echo "DUP-LOSE proc=$p tries=$t rc=$rc out:$(head -c 200 "$W/out-$p-run-s-same.txt")" >> "$W/dup.log"; fi
  fi
  echo "WORKER proc=$p ok=$ok fails:${fails:-none}" >> "$W/workers.log"
}

: > "$W/workers.log"; : > "$W/dup.log"
for p in $(seq 0 $((PROCS-1))); do worker "$p" & done
wait
cat "$W/workers.log"
cat "$W/dup.log"
for f in "$W"/out-*.txt; do
  if [ -s "$f" ] && ! grep -q "anchor busy" "$f"; then echo "NONBUSY-FAIL $f: $(head -c 300 "$f")"; fi
done
echo "records=$(grep -c . "$LC_DIR/anchors.log")"
