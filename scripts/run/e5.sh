#!/bin/bash
# E5 (+E4): benefit / cost-benefit ranking vs first-arrival. 8 read clients x 2 q/s, scans 10k-100k,
# writers at 0.5 W, 120 s + 15 s warm-up. Training runs (seed 50, thresholds that admit everything the
# selector passes) give the score quantiles; the sweep (seeds 51-53) uses q25/q50/q75 of those scores.
source $(dirname "$0")/lib.sh
OUT=$ROOT/logs/e5; WR=$((W / 2))
COM="--threads 8 --query-rate 16 --writers 4 --write-rate $WR --duration 120 $SCAN"
run $OUT/train_benefit  $COM --seed 50 $(mode_args benefit:0)
run $OUT/train_cb       $COM --seed 50 $(mode_args cb:-1000000000000)
read bq25 bq50 bq75 <<< "$(python3 $ROOT/scripts/eval/quantiles.py $OUT/train_benefit/trace.csv)"
read cq25 cq50 cq75 <<< "$(python3 $ROOT/scripts/eval/quantiles.py $OUT/train_cb/trace.csv)"
echo "thresholds benefit $bq25 $bq50 $bq75 ; costbenefit $cq25 $cq50 $cq75" | tee $OUT/thresholds.txt
for seed in 51 52 53; do
  for m in first benefit:$bq25 benefit:$bq50 benefit:$bq75 cb:$cq25 cb:$cq50 cb:$cq75 scanonly; do
    run $OUT/${m//:/_}_s$seed $COM --seed $seed $(mode_args $m)
  done
done
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
python3 $ROOT/scripts/eval/e4_accuracy.py $OUT > $OUT/e4.md
echo "== E5/E4 done $(date)"
