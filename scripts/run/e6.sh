#!/bin/bash
# E6: policy x read/write mix. 8 read clients x 2 q/s; write rate = f x W for f = 0, .1, .5, .9;
# write-only (f = 1, 0.2 q/s of reads, RangeReduce off) as one run. Thresholds: q50 from E5 training.
# 120 s + 15 s warm-up, seeds 61-63.
source $(dirname "$0")/lib.sh
OUT=$ROOT/logs/e6
read bq50 cq50 <<< "$(awk '{print $4, $9}' $ROOT/logs/e5/thresholds.txt)"
POL="first benefit:$bq50 cb:$cq50 workloadS serialized scanonly"
for seed in 61 62 63; do
  for f in 0 10 50 90; do
    for m in $POL; do
      # f = 0: no writers (the harness rejects --write-rate 0)
      if [ $f = 0 ]; then WA="--writers 0"; else WA="--writers 4 --write-rate $((W * f / 100))"; fi
      run $OUT/${m//:/_}_w${f}_s$seed --threads 8 --query-rate 16 $WA \
        --duration 120 $SCAN --seed $seed $(mode_args $m)
    done
  done
  run $OUT/writeonly_s$seed --threads 1 --query-rate 0.2 --writers 4 --write-rate $W --duration 120 $SCAN --seed $seed $(mode_args scanonly)
done
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "== E6 done $(date)"
