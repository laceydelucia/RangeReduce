#!/bin/bash
# E14 rerun on bin-e2 (fixed wait): version A flag off vs on, contended, first-arrival, seeds 181-185, 240 s.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/e14b
source scripts/run/lib.sh; export BIN=$ROOT/bin-e2/run_concurrent RR_FORCE_BIN=1
for s in 181 182 183 184 185; do
  ord=$(python3 -c "import random; r=random.Random($s*47); o=['sync','async']; r.shuffle(o); print(' '.join(o))")
  for m in $ord; do
    x=""; [ $m = async ] && x="--rr_async_tail 1"
    run $ROOT/logs/e14b/${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $((W / 2)) --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py logs/e14b --csv logs/e14b/metrics.csv > logs/e14b/metrics.md
echo "== chain16 done $(date)" > logs/e14b/done
