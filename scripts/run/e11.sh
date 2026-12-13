#!/bin/bash
# E11: adaptive top-q (mergeableE, q=0.1, cutoff applied only while qualifying candidates arrive at >=5/s over a 4 s window (a signal admission cannot change)) vs first-arrival.
# Rule fixed before running (2026-12-12): q=0.1 (E10 phase C winner), rate cutoff 5/s (replaces the busy-fraction signal, which the rule itself would flip).
# Phase 0 brk:  3 first-arrival runs at the contended point (seeds 131-133, 120 s) for the hold breakdown (new trace columns).
# Phase C ctd:  contended 32 x 128 q/s, 10 seeds (141-150), 240 s.   Phase M mod: moderate 16 x 24 q/s, 5 seeds (141-145), 120 s.
# Phase L light: 16 x 8 q/s, 5 seeds (141-145), 120 s.  Writers 4 at W/2, scans 10k-100k. Policy order shuffled per seed. All on bin-a.
source $(dirname "$0")/lib.sh
export BIN=$ROOT/bin-b/run_concurrent RR_FORCE_BIN=1
OUT=$ROOT/logs/e11; WR=$((W / 2))
go() { local tag=$1 seed=$2 th=$3 qr=$4 dur=$5; shift 5
  for m in "$@"; do run $OUT/${tag}_${m//:/_}_s$seed --threads $th --query-rate $qr --writers 4 --write-rate $WR --duration $dur $SCAN --seed $seed $(mode_args $m); done; }
for s in 131 132 133; do go brk $s 32 128 120 first; done
for s in 141 142 143 144 145 146 147 148 149 150; do
  ord=$(python3 -c "import random; r=random.Random($s*23); o=['first','adaptE:0.1']; r.shuffle(o); print(' '.join(o))"); go ctd $s 32 128 240 $ord
  if [ $s -le 145 ]; then
    ord=$(python3 -c "import random; r=random.Random($s*29); o=['first','adaptE:0.1']; r.shuffle(o); print(' '.join(o))"); go mod $s 16 24 120 $ord
    ord=$(python3 -c "import random; r=random.Random($s*31); o=['first','adaptE:0.1']; r.shuffle(o); print(' '.join(o))"); go light $s 16 8 120 $ord
  fi
done
python3 $ROOT/scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md
echo "== E11 done $(date)"
