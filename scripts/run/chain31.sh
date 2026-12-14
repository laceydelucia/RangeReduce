#!/bin/bash
# Pause removal ON with 2 slots (bin-p), versions A and B, seeds 191-195. Baseline = 1 slot with --rr_no_pause 1 from chain30 (same binary, logs/q arms Ap1/Bp1).
# Waits for chain30 (logs/q/done). Stops if logs/p/failed exists.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/r
while [ ! -f logs/q/done ]; do [ -f logs/p/failed ] && exit 1; sleep 30; done
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/r; P=$ROOT/bin-p/run_concurrent
for s in 191 192 193 194 195; do
  for m in $(python3 -c "import random; r=random.Random($s*127); o=['Ap1s2','Bp1s2']; r.shuffle(o); print(' '.join(o))"); do
    x="--rr_async_tail 1"; [ ${m:0:1} = B ] && x="--rr_early_release 1"
    x="$x --rr_no_pause 1 --rr_slots 2"
    RR_DIAG_FILE=$OUT/$m.s$s BIN=$P run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "done $(date)" > $OUT/done
