#!/bin/bash
# E9: policies under contention (user plan 2026-12-12). Everything on bin-q (verified identical to bin-ben for first/cb/serialized).
# Contended point: 32 clients x 128 q/s, scans 10k-100k, writers 0.5 W, 120 s + 15 s warm-up, seeds 101-105 (paired across policies).
# Light contrast: 16 clients x 8 q/s, same, seeds 101-103.
# Policies (fixed before results): first, serialized, scanonly, benefit:q50 (E5 training q50, per-range estimator), cb:q50 (E5 q50),
# benefitrel:0.25 (online top-25% quantile, no training), quiet:3 (admit only if <= 3 other queries are executing).
source $(dirname "$0")/lib.sh
export BIN=$ROOT/bin-q/run_concurrent RR_FORCE_BIN=1
OUT=$ROOT/logs/e9; WR=$((W / 2))
read bq50 cq50 <<< "$(awk '{print $4, $9}' $ROOT/logs/e5/thresholds.txt)"
POL="first serialized scanonly benefit:$bq50 cb:$cq50 benefitrel:0.25 quiet:3"
# Run order: seed-major (all policies for seed 101, then 102, ...), policy order shuffled per seed with a fixed RNG (random.Random(seed*7+1) for
# contended, seed*11+3 for light) so drift over the hours (thermal, page cache) is not a policy difference. Seed 101 started in the fixed order
# first, serialized, scanonly (then restarted here with the shuffled order for the remaining policies).
mname() { case $1 in benefit) echo benefit:$bq50;; cb) echo cb:$cq50;; benefitrel) echo benefitrel:0.25;; quiet) echo quiet:3;; *) echo $1;; esac; }
cont() { local seed=$1; shift; for p in "$@"; do m=$(mname $p)
  run $OUT/contended_${m//:/_}_s$seed --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 120 $SCAN --seed $seed $(mode_args $m); done; }
light() { local seed=$1; shift; for p in "$@"; do m=$(mname $p)
  run $OUT/light_${m//:/_}_s$seed --threads 16 --query-rate 8 --writers 4 --write-rate $WR --duration 120 $SCAN --seed $seed $(mode_args $m); done; }
cont 101 first serialized scanonly benefit quiet cb benefitrel
cont 102 benefit scanonly benefitrel quiet serialized first cb
cont 103 first scanonly benefit quiet serialized benefitrel cb
cont 104 serialized benefit cb first quiet scanonly benefitrel
cont 105 quiet benefit serialized cb benefitrel first scanonly
light 101 first scanonly quiet cb benefit benefitrel
light 102 quiet first benefitrel cb benefit scanonly
light 103 benefitrel cb scanonly benefit quiet first
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
python3 $ROOT/scripts/eval/rr_metrics.py --skip 10 $OUT --csv $OUT/metrics_settled10.csv > /dev/null
echo "== E9 done $(date)"
