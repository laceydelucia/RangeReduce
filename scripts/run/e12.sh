#!/bin/bash
# E12: q = min(1, 1/k) rule (mergeableE ranking; k = qualifying arrival rate over 4 s x fixed slot cycle 190 ms = first-arrival hold ~0.16 s + 0.03 s dead)
# vs first-arrival. Rule fixed 2026-12-12 before running. bin-c. Points: 16x24 q/s (k ~2, ~10 arrivals/s; where fixed top-10% hurt other queries) 5 seeds, 120 s;
# contended 32x128, 5 seeds, 240 s. Light skipped: k<1 there, so the rule admits everyone (identical to first-arrival by construction).
# Success: efficiency (MB per slot-s, fewer compactions, less RR write) at contended; no significant cost to other-query p50 / read amp at 16x24.
source $(dirname "$0")/lib.sh
export BIN=$ROOT/bin-c/run_concurrent RR_FORCE_BIN=1
OUT=$ROOT/logs/e12; WR=$((W / 2))
KQ="--rr 1 --adm_mode benefit --adm_score_mode 2 --adm_kq_cycle_ms 190"
for s in 171 172 173 174 175; do
  for pt in "mod24 16 24 120" "ctd 32 128 240"; do set -- $pt; tag=$1; th=$2; qr=$3; dur=$4
    ord=$(python3 -c "import random; r=random.Random($s*41+$qr); o=['first','kq']; r.shuffle(o); print(' '.join(o))")
    for m in $ord; do
      [ $m = kq ] && args="$KQ" || args=$(mode_args first)
      run $OUT/${tag}_${m}_s$s --threads $th --query-rate $qr --writers 4 --write-rate $WR --duration $dur $SCAN --seed $s $args
    done
  done
done
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "== E12 done $(date)"
