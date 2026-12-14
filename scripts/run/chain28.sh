#!/bin/bash
# 1 vs 2 slots (bin-k), versions A and B, first-arrival, contended (32 x 128 q/s, 4 writers, write rate W/2, 240 s), seeds 191-195, shuffled order.
# Original workload: the aged tree is cleaned in the first ~70 s, so the primary metric is the early clean-up (see trace.csv per time bin), not steady state.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/m
while [ ! -f logs/k/done_crash ]; do [ -f logs/k/failed ] && exit 1; sleep 30; done
touch logs/m/running
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/m; K=$ROOT/bin-k/run_concurrent
for s in 191 192 193 194 195; do
  for m in $(python3 -c "import random; r=random.Random($s*91); o=['A1','A2','B1','B2']; r.shuffle(o); print(' '.join(o))"); do
    x="--rr_async_tail 1"; [ ${m:0:1} = B ] && x="--rr_early_release 1"
    x="$x --rr_slots ${m:1:1}"
    BIN=$K run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "done $(date)" > $OUT/done
