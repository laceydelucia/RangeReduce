#!/bin/bash
# Diagnostic 2 (per-level counts per candidate): build bin-i, check flag-off behaviour, run A and B once each with RR_DIAG_FILE.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/diag2
( cd build-timed && cmake -DRR_BIN_DIR=$ROOT/bin-i .. >/dev/null 2>&1 && make -j7 run_concurrent > $ROOT/logs/diag2/build.log 2>&1 ) || { echo "build failed" > logs/diag2/failed; exit 1; }
bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-g/run_concurrent $ROOT/bin-i/run_concurrent $ROOT/logs/diag2/noop_first $ROOT/logs/fix/small/base 300000 > $ROOT/logs/diag2/noop_first.out 2>&1
grep -q "NOOP_VERDICT=identical" logs/diag2/noop_first.out || { echo "noop not identical" > logs/diag2/failed; exit 1; }
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); H=$ROOT/bin-i/run_concurrent
for m in A B; do
  x="--rr_async_tail 1"; [ $m = B ] && x="--rr_early_release 1"
  RR_DIAG_FILE=$ROOT/logs/diag2/$m BIN=$H run $ROOT/logs/diag2/ctd_${m}first_s198 --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed 198 $(mode_args first) $x
done
echo "diag done $(date)" > logs/diag2/done
