#!/bin/bash
# Input-file race stress: small tree, many writers, several readers, RangeReduce on, all sweep_run checks.
#   stress_race.sh BIN WORK_DIR SRC_DB KEYS TAG
source $(dirname "$0")/lib.sh
BIN=$1; W2=$2; SRC=$3; KEYS=$4; T=$5
export BIN SRC KEYS
SC="-E 128 -B 8 -P 32 -T 4 --rq 1 --lb .25 --re 1 --progress 0"
# Config revised 2026-12-11 16:30: the small tree absorbs only ~1.7-1.9k writes/s (write-stopped ~97% of the time even with RR off), so
# the first config (640k/s offered) never finished. Now 1k writes/s offered, 4 readers at 20 q/s with 10k-100k scans (long holds,
# many RR commits) so RR commits land during background compactions. Time-bounded: expected wall ~ duration.
# --duration 60 plus a 600 s guard kills a run that overruns.
perl -e 'alarm shift; exec @ARGV' 600 bash $S $W2/stress_$T $SC --threads 4 --query-rate 20 --writers 4 --write-rate 1000 --scan-min 10000 --scan-max 100000 --duration 60 --rr 1 --adm_mode off --seed 77
R=$(ls -d $W2/stress_$T $W2/invalid/stress_$T 2>/dev/null | head -1)
python3 $(dirname "$0")/../eval/rr_overlap.py $R | tee $R/OVERLAP.txt
