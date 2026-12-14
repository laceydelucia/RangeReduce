#!/bin/bash
# One E3-E8 run on a clone of the pre-aged DB, with the correctness checks.
#   sweep_run.sh RUN_DIR [run_concurrent args...]
# Clones logs/preaged-L4/db (cp -c), runs run_concurrent with the given args
# plus --trace/--qlog/--out into RUN_DIR, then checks:
#   1. the returned-count check (run_concurrent exits 3 on any mismatch)
#   2. no "Corruption" in the clone's RocksDB LOG
#   3. exit code 0 (2 = iterator errors)
# A run that fails any check is moved to <parent>/invalid/ with REASON; it is
# kept, never deleted, and analysis scripts read only valid run dirs.
# RangeReduce install failures that our fork discards safely are counted, not
# fatal. The clone is always deleted; the LOG is kept (gzipped).
set -u
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
BIN=${BIN:-$ROOT/bin-gated/run_concurrent}
SRC=${SRC:-$ROOT/logs/preaged-L4/db}
KEYS=${KEYS:-14680064}
RUN=$1; shift
[ -e "$RUN" ] && { echo "run dir exists: $RUN"; exit 1; }
# Disk guard: stop the whole chain cleanly (logs/STOP + a note) when free space on the data volume is
# below DISK_MIN_GB (default 5). A run's clone only pays for the blocks it changes.
freekb() { df -k /System/Volumes/Data | awk 'NR==2{print $4}'; }
MINKB=$(( ${DISK_MIN_GB:-5} * 1048576 ))
if [ "$(freekb)" -lt "$MINKB" ]; then
  echo "$(date): free $(( $(freekb) / 1048576 )) GB < ${DISK_MIN_GB:-5} GB before $RUN; halting (STOP written)" >> "$ROOT/logs/DISK_LOW.txt"
  touch "$ROOT/logs/STOP"; echo "DISK LOW: halting"; exit 5
fi
mkdir -p "$RUN"
CL="$RUN/clone"
cleanup() { [ -n "${MF:-}" ] && kill $MF 2>/dev/null; rm -rf -- "$CL"; }
trap cleanup EXIT INT TERM
cp -c -R "$SRC" "$CL" && chmod -R u+w "$CL" || { echo "clone failed"; exit 1; }
FREE0=$(freekb)
# Hard floor during the run (DISK_ABORT_GB, default 2): kill this run, write STOP and a note. The run is then
# moved to invalid/ (nonzero exit) with its LOG kept; the clone is deleted by the trap.
( m=$FREE0; while :; do f=$(freekb); [ "$f" -lt "$m" ] && m=$f; echo $m > "$RUN/.minfree"
  if [ "$f" -lt $(( ${DISK_ABORT_GB:-2} * 1048576 )) ]; then
    echo "$(date): free $(( f / 1048576 )) GB during $RUN: run aborted, STOP written" >> "$ROOT/logs/DISK_LOW.txt"
    touch "$ROOT/logs/STOP"; pkill -f -- "--db $CL"; echo "disk_abort" > "$RUN/DISK_ABORT"; break
  fi; sleep 3; done ) &
MF=$!
printf '%q ' "$BIN" "$@" > "$RUN/cmd.txt"; echo >> "$RUN/cmd.txt"
"$BIN" --db "$CL" --keys "$KEYS" --value-size 112 --check-counts 1 "$@" \
  --trace "$RUN/trace.csv" --qlog "$RUN/qlog.csv" --out "$RUN/report.txt" \
  > "$RUN/stdout.log" 2>&1
rc=$?
corr=$(grep -c "Corruption" "$CL/LOG" 2>/dev/null); corr=${corr:-0}
rrfail=$(grep -c "Failed to install RangeReduce output\|RangeReduce output failed" "$CL/LOG" 2>/dev/null); rrfail=${rrfail:-0}
gzip -c "$CL/LOG" > "$RUN/LOG.gz"
rm -rf -- "$CL"
kill $MF 2>/dev/null; MF=
MINF=$(cat "$RUN/.minfree" 2>/dev/null || echo $FREE0); rm -f "$RUN/.minfree"
cc=$(grep -o "count_mismatches=[0-9]*" "$RUN/report.txt" 2>/dev/null | cut -d= -f2)
reason=""
[ "$rc" = 3 ] && reason="$reason count_mismatch($cc)"
[ "$corr" -gt 0 ] && reason="$reason corruption_in_LOG($corr)"
[ "$rc" != 0 ] && [ "$rc" != 3 ] && reason="$reason exit_$rc"
[ -e "$RUN/DISK_ABORT" ] && reason="$reason disk_abort(free<${DISK_ABORT_GB:-2}GB)"
[ -s "$RUN/report.txt" ] || reason="$reason no_report"
echo "exit=$rc count_mismatches=${cc:-?} corruption_lines=$corr rr_install_failures=$rrfail free_gb_start=$(( FREE0 / 1048576 )) free_gb_min=$(( MINF / 1048576 )) used_gb_peak=$(( (FREE0 - MINF) / 1048576 ))" > "$RUN/CHECK"
if [ -n "$reason" ]; then
  echo "INVALID:$reason" >> "$RUN/CHECK"
  P=$(dirname "$RUN"); mkdir -p "$P/invalid"
  mv "$RUN" "$P/invalid/"
  echo "INVALID $(basename "$RUN"):$reason"
  exit 4
fi
echo "VALID" >> "$RUN/CHECK"
echo "VALID $(basename "$RUN") rr_install_failures=$rrfail"
