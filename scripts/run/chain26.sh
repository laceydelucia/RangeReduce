#!/bin/bash
# Repeated-dirtying feasibility (bin-k, 1 slot, first-arrival, seed 191, 240 s): write bursts 30 s on / 30 s off at two write rates.
# Question: do RangeReduce compactions come back in each burst cycle (trace.csv per 20 s bin)?
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/b1
source scripts/run/lib.sh; export RR_FORCE_BIN=1; K=$ROOT/bin-k/run_concurrent
for r in 10000 20000; do
  BIN=$K run $ROOT/logs/b1/burst_r${r}_s191 --threads 32 --query-rate 128 --writers 4 --write-rate $r --burst-on 30 --burst-off 30 --duration 240 $SCAN --seed 191 $(mode_args first)
done
echo "done $(date)" > $ROOT/logs/b1/done
