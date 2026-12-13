#!/bin/bash
# E3: serialized (--blocking 1), first-arrival (--adm_mode off), scan-only (--rr 0),
# RocksDB (--rq 0) x read clients 1,2,4,8,16 x 3 seeds. Read-only, 20 q/s per client,
# 15 s warm-up + 60 s window. Seed is the outer loop so a partial sweep covers every config.
#   e3.sh [OUT_DIR] [extra run_concurrent args, e.g. --scan-min/--scan-max]
# Stops cleanly before the next run if logs/STOP exists. Skips run dirs that already exist.
set -u
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
OUT=${1:-$ROOT/logs/e3}; shift $(( $# > 0 ? 1 : 0 ))
S=$ROOT/scripts/run/sweep_run.sh
C="-E 128 -B 32 -P 1024 -T 6 --rq 1 --lb .166666666 --re 1 --progress 0 --warmup 15"
mkdir -p "$OUT"
RATE=${RATE:-2}                      # queries/s per client (long scans: 2; default scans never trigger, see RESULTS.md)
SCAN="--scan-min 10000 --scan-max 100000"
for seed in 41 42 43; do for n in 1 2 4 8 16; do
  for mode in serialized first scanonly rocksdb; do
    [ -e $ROOT/logs/STOP ] && { echo "STOP file: halting $(date)"; exit 0; }
    R="$OUT/${mode}_c${n}_s${seed}"; [ -e "$R" ] && continue
    case $mode in
      serialized) M="--rr 1 --adm_mode off --blocking 1";;
      first)      M="--rr 1 --adm_mode off --blocking 0";;
      scanonly)   M="--rr 0";;
      rocksdb)    M="--rq 0 --rr 0";;
    esac
    bash $S "$R" $C --threads $n --query-rate $((RATE * n)) --duration 60 --seed $seed $SCAN $M "$@"
  done
done; done
echo "== E3 done $(date)"
python3 $ROOT/scripts/eval/rr_metrics.py "$OUT" --csv "$OUT/metrics.csv" > "$OUT/metrics.md"
