#!/bin/bash
# bin-d: (1) unchanged-behaviour check vs bin-c (first / cost-benefit / serialized, flag off); (2) tail-split pairs at the contended point:
# --rr_parallel_sync 0 vs 1, seeds 162-164, 120 s, first-arrival (shuffled order per seed).
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/d
for p in first cb serialized; do
  case $p in first) X="";; cb) X="--adm_mode costbenefit --adm_net_threshold=-7470040";; serialized) X="--blocking 1";; esac
  bash scripts/run/noop_check.sh $ROOT/bin-c/run_concurrent $ROOT/bin-d/run_concurrent logs/d/noop_$p logs/fix/small/base 300000 $X > logs/d/noop_$p.out 2>&1
  grep -q "NOOP_VERDICT=identical" logs/d/noop_$p.out || { echo "noop $p not identical" > logs/d/failed; exit 1; }
done
source scripts/run/lib.sh; export BIN=$ROOT/bin-d/run_concurrent RR_FORCE_BIN=1
for s in 162 163 164; do
  ord=$(python3 -c "import random; r=random.Random($s*43); o=['seq','par']; r.shuffle(o); print(' '.join(o))")
  for m in $ord; do
    x=""; [ $m = par ] && x="--rr_parallel_sync 1"
    run $ROOT/logs/e13/sync_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $((W / 2)) --duration 120 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py logs/e13 --csv logs/e13/metrics.csv > logs/e13/metrics.md
echo "== chain13 done $(date)"
