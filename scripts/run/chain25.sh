#!/bin/bash
# Lock-change writer-stall test: version B, --rr_unlocked_sync 0 vs 1 on bin-j with the 20 ms sampler (RR_DIAG_FILE: stopped, imm, l0, slot_held, bg_paused),
# seeds 191-193, contended, 240 s, order shuffled per seed. Hypothesis under test: with the DB mutex free during the commit's sync, writers fill memtables
# while background flushes are still paused, so writes stop (imm and write-stopped rise inside paused windows only when the flag is on).
# Starts after the 1-vs-2 slot measurement (waits for logs/m/done if that file's chain exists).
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/j3
while [ ! -f logs/m/done ]; do [ -f logs/k/failed ] && exit 1; sleep 30; done
source scripts/run/lib.sh; export RR_FORCE_BIN=1; WR=$((W / 2)); OUT=$ROOT/logs/j3; J=$ROOT/bin-j/run_concurrent
for s in 191 192 193; do
  for m in $(python3 -c "import random; r=random.Random($s*37); o=['Boff','Bon']; r.shuffle(o); print(' '.join(o))"); do
    x="--rr_early_release 1"; [ $m = Bon ] && x="$x --rr_unlocked_sync 1"
    RR_DIAG_FILE=$OUT/$m.s$s BIN=$J run $OUT/ctd_${m}_s$s --threads 32 --query-rate 128 --writers 4 --write-rate $WR --duration 240 $SCAN --seed $s $(mode_args first) $x
  done
done
echo "done $(date)" > $OUT/done
