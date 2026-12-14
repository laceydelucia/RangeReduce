#!/bin/bash
# Pause removal measured: --rr_no_pause 0 vs 1 on bin-p, versions A and B, 1 slot, first-arrival, contended, seeds 191-195, shuffled.
# Pre-set predictions are in RESULTS.md (entry "Pause removal: predictions").
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/q
while [ ! -f logs/p/done_gates ]; do [ -f logs/p/failed ] && exit 1; sleep 30; done
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/q; P=$ROOT/bin-p/run_concurrent
for s in 191 192 193 194 195; do
  for m in $(python3 -c "import random; r=random.Random($s*113); o=['Ap0','Ap1','Bp0','Bp1']; r.shuffle(o); print(' '.join(o))"); do
    x="--rr_async_tail 1"; [ ${m:0:1} = B ] && x="--rr_early_release 1"
    x="$x --rr_no_pause ${m:3:1}"
    RR_DIAG_FILE=$OUT/$m.s$s BIN=$P run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "done $(date)" > $OUT/done
