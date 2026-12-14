#!/bin/bash
# E7: workload-aware vs cost-benefit (and first-arrival) under a rising write rate, fixed read load.
# 8 read clients x 2 q/s; writes at f x W for f = 25, 50, 75, 100 %; workload variants S (strict) / L (loose).
# 120 s + 15 s warm-up, seeds 71-73.
source $(dirname "$0")/lib.sh
OUT=$ROOT/logs/e7
read bq50 cq50 <<< "$(awk '{print $4, $9}' $ROOT/logs/e5/thresholds.txt)"
for seed in 71 72 73; do
  for f in 25 50 75 100; do
    for m in first cb:$cq50 workloadS workloadL; do
      run $OUT/${m//:/_}_w${f}_s$seed --threads 8 --query-rate 16 --writers 4 --write-rate $((W * f / 100)) \
        --duration 120 $SCAN --seed $seed $(mode_args $m)
    done
  done
done
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "== E7 done $(date)"
