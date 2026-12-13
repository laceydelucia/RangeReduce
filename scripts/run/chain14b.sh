#!/bin/bash
# re-run of the version-A correctness tests that failed because of relative paths (crash sweep, delete tests)
ROOT=/Users/laceydelucia/RangeReduce/.claude/worktrees/rr-single-slot; cd $ROOT; mkdir -p logs/f2
bash $ROOT/scripts/run/delete_check_test.sh $ROOT/bin-e-async/run_concurrent $ROOT/logs/f2/del > $ROOT/logs/f2/del.out 2>&1
RR_ASYNC_TAIL=1 bash $ROOT/scripts/run/crash_sweep.sh $ROOT/bin-crash-e $ROOT/logs/f2/crash > $ROOT/logs/f2/crash.out 2>&1
echo "done $(date)" > $ROOT/logs/f2/done
