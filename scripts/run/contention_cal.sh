#!/bin/bash
# Contention calibration (next round, item 1): first-arrival only, seed 90, writes at 0.5 W, 60 s + 15 s warm-up.
# Find the offered load giving ~70% slot use while achieved query rate still matches offered.
source $(dirname "$0")/lib.sh
OUT=$ROOT/logs/contention/cal; WR=$((W / 2))
for cfg in 16:32:10000:100000 16:64:10000:100000 16:96:10000:100000 32:128:10000:100000 32:192:10000:100000 16:32:100000:300000 16:64:100000:300000 32:96:100000:300000; do
  IFS=: read th qr smin smax <<< "$cfg"
  run $OUT/first_t${th}_q${qr}_s${smin}-${smax} --threads $th --query-rate $qr --writers 4 --write-rate $WR --duration 60 \
    --scan-min $smin --scan-max $smax --seed 90 $(mode_args first)
done
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "== contention cal done $(date)"
