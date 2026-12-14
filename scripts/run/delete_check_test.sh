#!/bin/bash
# Small-tree correctness tests for run_concurrent's count check and RangeReduce.
#   delete_check_test.sh BIN WORK_DIR
# Builds a 300k-key tree (small buffers so RangeReduce triggers), then runs
# through sweep_run.sh:
#   put40     updates only, RR on       -> expect VALID
#   del20_rr0 20% deletes, RR off       -> expect VALID
#   del20     20% deletes, RR on        -> VALID only once the tombstone bug is fixed
#                                          (2026-12-11 binary: INVALID, 1036/2026)
#   missing   --keys beyond the DB       -> expect INVALID (check catches loss)
# Each takes ~1-1.5 min; RR decisions depend on timing, so counts vary run to run.
set -u
BIN=$1; W=$2; mkdir -p "$W"; cd "$W"
S=$(dirname "$0")/sweep_run.sh
C="-E 128 -B 8 -P 32 -T 4 --rq 1 --lb .25 --re 1 --progress 0"
if [ ! -d base ]; then
  $BIN $C --db base --load 300000 --load-random 1 --value-size 112 --threads 1 --query-rate 0.1 --duration 1 --rr 0 --seed 1 > base_load.txt 2>&1
  $BIN $C --db base --keys 300000 --writers 2 --write-rate 20000 --duration 15 --rr 0 --seed 2 > base_update.txt 2>&1
fi
export BIN SRC=$W/base
T=$(date +%H%M%S)
KEYS=300000 bash $S sw/put40_$T     $C --threads 2 --query-rate 50 --writers 1 --write-rate 3000 --duration 40 --rr 1 --seed 8
KEYS=300000 bash $S sw/del20_rr0_$T $C --threads 2 --query-rate 50 --writers 2 --write-rate 3000 --delete-frac 0.2 --duration 40 --rr 0 --seed 8
KEYS=300000 bash $S sw/del20_$T     $C --threads 2 --query-rate 50 --writers 2 --write-rate 3000 --delete-frac 0.2 --duration 40 --rr 1 --seed 8
KEYS=310000 bash $S sw/missing_$T   $C --threads 2 --query-rate 50 --writers 2 --write-rate 3000 --delete-frac 0.2 --duration 10 --rr 1 --seed 8
