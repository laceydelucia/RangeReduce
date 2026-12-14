#!/bin/bash
# Crash sweeps with --rr_slots 2 (bin-crash-k: second query thread), versions A and B. Stops at first failure (logs/k/failed).
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
[ -f logs/k/done_stage1 ] || { echo "stage1 not done" > logs/k/failed; exit 1; }
for m in A B; do
  e=RR_ASYNC_TAIL; [ $m = B ] && e=RR_EARLY_RELEASE
  env $e=1 RR_SLOTS=2 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-k $ROOT/logs/k/crash_$m > $ROOT/logs/k/crash_$m.out 2>&1
  [ "$(grep -c 'failures=0' $ROOT/logs/k/crash_$m.out)" = 11 ] && ! grep -qE 'exit=[1-9]|never fired|died before' $ROOT/logs/k/crash_$m.out || { echo "crash sweep $m (2 slots) not clean" > $ROOT/logs/k/failed; exit 1; }
done
echo "crash PASS $(date)" > $ROOT/logs/k/gate_crash
echo "done $(date)" > $ROOT/logs/k/done_crash
