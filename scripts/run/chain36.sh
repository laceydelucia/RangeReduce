#!/bin/bash
# 5 more seeds (196-200) of plain 1 vs 2 slots, pause kept (bin-k), same settings as M2, to settle the writer-stall question. Output logs/w; analysis combines with logs/s2 (seeds 191-195) -> 10 pairs.
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/w
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/w
for s in 196 197 198 199 200; do
  for m in $(python3 -c "import random; r=random.Random($s*131); o=['Sk1','Sk2s2']; r.shuffle(o); print(' '.join(o))"); do
    x=""; case $m in *s2*) x="--rr_slots 2";; esac
    RR_DIAG_FILE=$OUT/$m.s$s BIN=$ROOT/bin-k/run_concurrent run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
python3 scripts/eval/rr_metrics.py $OUT --csv $OUT/metrics.csv > $OUT/metrics.md; echo "done $(date)" > $OUT/done
