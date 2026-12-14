#!/bin/bash
# After the final batch (chain19): apply the candidate/pause diagnostic, build bin-h, check flag-off behaviour, run A and B once each with RR_DIAG_FILE.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/diag
# diagnostic edit already applied (first attempt: compile error in imm count, fixed by hand)
( cd build-timed && cmake -DRR_BIN_DIR=$ROOT/bin-h .. >/dev/null 2>&1 && make -j7 run_concurrent > $ROOT/logs/diag/build.log 2>&1 ) || { echo "build failed" > logs/diag/failed; exit 1; }
bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-g/run_concurrent $ROOT/bin-h/run_concurrent $ROOT/logs/diag/noop_first $ROOT/logs/fix/small/base 300000 > $ROOT/logs/diag/noop_first.out 2>&1
grep -q "NOOP_VERDICT=identical" logs/diag/noop_first.out || { echo "noop not identical" > logs/diag/failed; exit 1; }
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); H=$ROOT/bin-h/run_concurrent
for m in A B; do
  x="--rr_async_tail 1"; [ $m = B ] && x="--rr_early_release 1"
  RR_DIAG_FILE=$ROOT/logs/diag/$m BIN=$H run $ROOT/logs/diag/ctd_${m}first_s198 --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed 198 $(mode_args first) $x
done
echo "diag done $(date)" > logs/diag/done
