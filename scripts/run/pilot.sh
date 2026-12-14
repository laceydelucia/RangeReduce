#!/bin/bash
# Pilot on the pre-aged DB: one 60 s window per read-client count (1,2,4,8,16),
# first-arrival (--adm_mode off, non-blocking), 2 q/s per client, scans 10k-100k
# keys (default scans 100-3000 never trigger on this tree: see RESULTS.md), plus
# one default-scan window (c4_short) for the record. Read-only.
#   pilot.sh [OUT_DIR]      (default logs/pilot)
set -u
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
OUT=${1:-$ROOT/logs/pilot}
S=$ROOT/scripts/run/sweep_run.sh
C="-E 128 -B 32 -P 1024 -T 6 --rq 1 --lb .166666666 --re 1 --progress 0 --warmup 15"
mkdir -p "$OUT"
for n in 1 2 4 8 16; do
  echo "== clients $n $(date)"
  bash $S "$OUT/c${n}" $C --threads $n --query-rate $((2 * n)) --duration 60 \
    --scan-min 10000 --scan-max 100000 --rr 1 --adm_mode off --blocking 0 --seed 31
done
echo "== short scans, 4 clients $(date)"
bash $S "$OUT/c4_short" $C --threads 4 --query-rate 80 --duration 60 \
  --rr 1 --adm_mode off --blocking 0 --seed 31
echo "== done $(date)"
python3 $ROOT/scripts/eval/rr_metrics.py --quartiles "$OUT"
