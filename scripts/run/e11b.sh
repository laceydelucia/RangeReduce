#!/bin/bash
# E11b: follow-up to E11 (rule fixed 2026-12-12 before running): adaptive top-q (mergeableE q=0.1) with arrival-rate cutoff R=10/s
# (E11 with R=5 was on 91-94% at 16x24 q/s [10-11 arrivals/s] and 21-29% at light [3.5-4/s]) vs first-arrival, bin-b.
# Points: light 16x8 (~3.5/s), moderate 16x12 (~5/s expected), upper-moderate 16x24 (~10/s, borderline). 5 seeds (151-155), 120 s. Order shuffled per seed.
source $(dirname "$0")/lib.sh
export BIN=$ROOT/bin-b/run_concurrent RR_FORCE_BIN=1
OUT=$ROOT/logs/e11b; WR=$((W / 2))
for s in 151 152 153 154 155; do
  for pt in "light 16 8" "mod12 16 12" "mod24 16 24"; do set -- $pt; tag=$1; th=$2; qr=$3
    ord=$(python3 -c "import random; r=random.Random($s*37+$qr); o=['first','adapt10']; r.shuffle(o); print(' '.join(o))")
    for m in $ord; do
      if [ $m = adapt10 ]; then args="--rr 1 --adm_mode benefit --adm_score_mode 2 --adm_benefit_topq 0.1 --adm_adaptive_rate 10"; else args=$(mode_args first); fi
      run $OUT/${tag}_${m}_s$s --threads $th --query-rate $qr --writers 4 --write-rate $WR --duration 120 $SCAN --seed $s $args
    done
  done
done
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "== E11b done $(date)"
