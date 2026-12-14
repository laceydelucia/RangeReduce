#!/bin/bash
# Builds the pre-aged DB that E3-E8 clone (cp -c) for every run.
# Same counts as the notebook-size Fig. 10 run: 14,680,064 inserts in random
# order, then 20,971,520 uniform random updates (1.43x), so the tree reaches L4
# with obsolete versions for RangeReduce to remove. Then waits for pending
# compactions to finish (no manual compaction: that would erase the debt).
set -e
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot
BIN=$ROOT/bin-gated/run_concurrent
OUT=$ROOT/logs/preaged-L4
DB=$OUT/db
COMMON="-E 128 -B 32 -P 1024 -T 6 --rq 1 --lb $(echo 'scale=9; 1/6' | bc) --re 1 --progress 0"
mkdir -p $OUT && cd $OUT
bash $ROOT/scripts/run/env_info.sh > env.txt 2>&1 || true
echo "== load $(date)"
$BIN $COMMON --db $DB --load 14680064 --load-random 1 --value-size 112 --threads 1 \
  --query-rate 0.1 --duration 1 --rr 0 --seed 1 --out load.txt > load.log 2>&1
echo "== update round $(date)"
# 4 writers x 100k/s x 209.7152 s = 20,971,520 updates; they run behind the
# schedule (~7k/s here) but the count is fixed, so this takes ~50 min.
$BIN $COMMON --db $DB --keys 14680064 --value-size 112 --threads 1 --query-rate 0.1 \
  --writers 4 --write-rate 100000 --duration 209.7152 --rr 0 --seed 2 --out update.txt > update.log 2>&1
echo "== settle $(date)"
$BIN $COMMON --db $DB --keys 14680064 --value-size 112 --threads 1 --query-rate 0.1 \
  --duration 1 --rr 0 --seed 3 --settle 1 --out settle.txt > settle.log 2>&1
echo "== done $(date)"; du -sh $DB
python3 $ROOT/scripts/eval/preaged_check.py update.txt settle.txt
