#!/bin/bash
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT
bash $ROOT/scripts/run/noop_check.sh $ROOT/bin-e2/run_concurrent $ROOT/bin-g/run_concurrent $ROOT/logs/g/noop_first $ROOT/logs/fix/small/base 300000 > $ROOT/logs/g/noop_first.out 2>&1
bash $ROOT/scripts/run/stress_race.sh $ROOT/bin-g-early/run_concurrent $ROOT/logs/g/stress $ROOT/logs/fix/small/base 300000 G1 > $ROOT/logs/g/stress.out 2>&1
echo "done $(date)" > $ROOT/logs/g/done
