#!/bin/bash
# Lock change measurement: --rr_unlocked_sync 0 vs 1 on bin-j, versions A and B, first-arrival, contended (32 x 128 q/s, 4 writers, write rate W/2, 240 s),
# seeds 191-195 (same query/write sequences per seed), order within a seed randomised. Starts only after the chain22 gates (logs/j/done).
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
while [ ! -f logs/j/done ]; do [ -f logs/j/failed ] && exit 1; sleep 30; done
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/j2; J=$ROOT/bin-j/run_concurrent
order() { python3 -c "import random; r=random.Random($1*71); o=['Aoff','Aon','Boff','Bon']; r.shuffle(o); print(' '.join(o))"; }
for s in 191 192 193 194 195; do
  for m in $(order $s); do
    x="--rr_async_tail 1"; [ ${m:0:1} = B ] && x="--rr_early_release 1"
    [ ${m:1} = on ] && x="$x --rr_unlocked_sync 1"
    BIN=$J run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "done $(date)" > $OUT/done
